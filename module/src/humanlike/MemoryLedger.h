#ifndef COA_PLAYERBOTS_HUMANLIKE_MEMORY_LEDGER_H
#define COA_PLAYERBOTS_HUMANLIKE_MEMORY_LEDGER_H

#include "humanlike/MemoryEventQueue.h"
#include "humanlike/RelationshipStore.h"

#include "Config.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Log.h"
#include "QueryResult.h"
#include "StringFormat.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <limits>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace HumanLike
{
    struct MemorySummary
    {
        std::uint64_t eventCount = 0;
        std::uint64_t firstOccurredAtMs = 0;
        std::uint64_t lastOccurredAtMs = 0;
        std::uint32_t lastValue = 0;
    };

    struct MemorySummaryKey
    {
        std::uint64_t botGuid = 0;
        std::uint64_t otherGuid = 0;
        std::uint32_t subjectId = 0;
        MemoryEventType type = MemoryEventType::TaskStarted;

        bool operator==(MemorySummaryKey const& other) const
        {
            return botGuid == other.botGuid && otherGuid == other.otherGuid &&
                subjectId == other.subjectId && type == other.type;
        }
    };

    struct MemorySummaryKeyHash
    {
        std::size_t operator()(MemorySummaryKey const& key) const
        {
            std::uint64_t value = key.botGuid ^ (key.otherGuid * 0x9e3779b97f4a7c15ULL);
            value ^= (std::uint64_t(key.subjectId) << 17);
            value ^= (std::uint64_t(key.type) << 57);
            value ^= value >> 30;
            value *= 0xbf58476d1ce4e5b9ULL;
            value ^= value >> 27;
            return static_cast<std::size_t>(value ^ (value >> 31));
        }
    };

    struct MemoryLedgerMetrics
    {
        std::uint64_t recorded = 0;
        std::uint64_t persisted = 0;
        std::uint64_t persistenceFailures = 0;
        std::uint64_t retryExhausted = 0;
        std::uint64_t loadedRecent = 0;
        std::uint64_t loadedSummaries = 0;
        std::size_t pendingTransactions = 0;
        std::size_t queueDepth = 0;
    };

    // World-thread owned persistence pump; Record() and the bounded event queue are thread-safe
    // so map-thread PlayerScript hooks can publish compact events without touching the DB.
    class MemoryLedger
    {
        static constexpr std::size_t RECENT_PER_BOT = 32;
        static constexpr std::size_t LOAD_RECENT_LIMIT = 163840;
        static constexpr std::size_t LOAD_SUMMARY_LIMIT = 262144;
        static constexpr std::size_t LOAD_RELATIONSHIP_LIMIT = 65536;
        static constexpr std::size_t BATCH_SIZE = 128;
        static constexpr std::size_t MAX_PENDING_TRANSACTIONS = 4;
        static constexpr std::uint8_t MAX_RETRIES = 5;

        struct PendingCommit
        {
            TransactionCallback callback;
            explicit PendingCommit(TransactionCallback&& value) : callback(std::move(value)) { }
            PendingCommit(PendingCommit&&) noexcept = default;
            PendingCommit& operator=(PendingCommit&&) noexcept = default;
            PendingCommit(PendingCommit const&) = delete;
            PendingCommit& operator=(PendingCommit const&) = delete;
        };

    public:
        static MemoryLedger& Instance()
        {
            static MemoryLedger ledger;
            return ledger;
        }

        void Initialize()
        {
            if (_initialized)
                return;

            _enabled = sConfigMgr->GetOption<bool>("CoaBots.HumanLike.Memory.Enable", false);
            if (!_enabled)
            {
                _initialized = true;
                LOG_INFO("module.coa-playerbots", "HumanLike memory ledger disabled; apply both 2026_12_02_01_humanlike_memory_ledger.sql and 2026_12_02_02_humanlike_relationship_store.sql, then enable CoaBots.HumanLike.Memory.Enable to activate persistence.");
                return;
            }

            _eventRetentionDays = std::clamp<uint32>(
                sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.Memory.EventRetentionDays", 30), 1, 365);
            _summaryRetentionDays = std::clamp<uint32>(
                sConfigMgr->GetOption<uint32>("CoaBots.HumanLike.Memory.SummaryRetentionDays", 365), 30, 3650);

            LoadRecentEvents();
            LoadLongTermSummaries();
            LoadRelationships();
            _initialized = true;
            LOG_INFO("module.coa-playerbots", "HumanLike memory ledger initialized: {} recent events, {} long-term summaries.",
                _metrics.loadedRecent, _metrics.loadedSummaries);
        }

        void Record(
            std::uint64_t botGuid,
            MemoryEventType type,
            std::uint32_t subjectId = 0,
            std::uint64_t otherGuid = 0,
            std::uint32_t value = 1,
            MemoryImportance importance = MemoryImportance::Normal)
        {
            if (!_enabled || !botGuid)
                return;

            MemoryEvent event;
            event.botGuid = botGuid;
            event.otherGuid = otherGuid;
            event.occurredAtMs = NowUnixMs();
            event.subjectId = subjectId;
            event.value = value;
            event.type = type;
            event.importance = importance;

            MemoryPushResult const result = _queue.Push(event);
            if (result != MemoryPushResult::Inserted && result != MemoryPushResult::Coalesced)
                return;

            _relationships.Apply(event);
            {
                std::lock_guard<std::mutex> lock(_memoryMutex);
                auto& recent = _recent[botGuid];
                if (result == MemoryPushResult::Inserted)
                    recent.push_back(event);
                else
                {
                    auto existing = std::find_if(recent.rbegin(), recent.rend(),
                        [&](MemoryEvent const& item)
                        {
                            return item.type == type && item.subjectId == subjectId && item.otherGuid == otherGuid;
                        });
                    if (existing != recent.rend())
                    {
                        existing->value = event.value;
                        existing->occurrences = SaturatingAdd(existing->occurrences, event.occurrences);
                        existing->occurredAtMs = event.occurredAtMs;
                    }
                    else
                        recent.push_back(event);
                }
                while (recent.size() > RECENT_PER_BOT)
                    recent.pop_front();
                ++_metrics.recorded;
            }
        }

        // Called from WorldScript::OnUpdate. DB work is enqueued to CharacterDatabase workers;
        // no query, transaction commit or wait is executed synchronously on the world thread.
        void Update(std::uint32_t diff)
        {
            if (!_initialized || !_enabled)
                return;

            PollPending();
            _flushAgeMs += diff;
            _maintenanceAgeMs += diff;
            _relationshipDecayAgeMs += diff;
            if (_relationshipDecayAgeMs >= 60000u)
            {
                _relationshipDecayAgeMs = 0;
                _relationships.DecayBatch(NowUnixMs(), 128);
            }

            if (_flushAgeMs >= 1000)
            {
                _flushAgeMs %= 1000;
                FlushOneBatch();
            }

            if (_maintenanceAgeMs >= 60u * 60u * IN_MILLISECONDS)
            {
                _maintenanceAgeMs = 0;
                EnqueueRetentionMaintenance();
            }

            {
                std::lock_guard<std::mutex> lock(_memoryMutex);
                _metrics.queueDepth = _queue.Size();
                _metrics.pendingTransactions = _pending.size();
            }
        }

        void Shutdown()
        {
            if (!_initialized || !_enabled)
                return;

            // Shutdown is the only place where we wait, and only for already-asynchronous DB
            // worker transactions. Normal world ticks never wait on the database.
            auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while ((_queue.Size() > 0 || !_pending.empty()) &&
                std::chrono::steady_clock::now() < deadline)
            {
                while (_pending.size() < MAX_PENDING_TRANSACTIONS && _queue.Size() > 0)
                    FlushOneBatch();
                PollPending();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }

            if (_queue.Size() > 0 || !_pending.empty())
                LOG_ERROR("module.coa-playerbots", "HumanLike memory shutdown deadline reached: {} queued events, {} pending transactions.",
                    _queue.Size(), _pending.size());
        }

        std::vector<MemoryEvent> Recent(std::uint64_t botGuid) const
        {
            std::lock_guard<std::mutex> lock(_memoryMutex);
            std::vector<MemoryEvent> result;
            auto found = _recent.find(botGuid);
            if (found == _recent.end())
                return result;
            result.assign(found->second.begin(), found->second.end());
            return result;
        }

        MemorySummary Summary(
            std::uint64_t botGuid,
            MemoryEventType type,
            std::uint32_t subjectId = 0,
            std::uint64_t otherGuid = 0) const
        {
            std::lock_guard<std::mutex> lock(_memoryMutex);
            auto found = _summaries.find(MemorySummaryKey{botGuid, otherGuid, subjectId, type});
            return found == _summaries.end() ? MemorySummary{} : found->second;
        }

        std::uint64_t ConversationCount(std::uint64_t botGuid, std::uint64_t otherGuid) const
        {
            if (!botGuid || !otherGuid)
                return 0;
            std::lock_guard<std::mutex> lock(_memoryMutex);
            std::uint64_t total = 0;
            for (auto const& entry : _summaries)
            {
                MemorySummaryKey const& key = entry.first;
                if (key.botGuid != botGuid || key.otherGuid != otherGuid ||
                    key.type != MemoryEventType::DialogueInteraction)
                    continue;
                std::uint64_t const count = entry.second.eventCount;
                total = total > UINT64_MAX - count ? UINT64_MAX : total + count;
            }

            // Include the live recent cache so a just-finished conversation affects
            // tone immediately, before its asynchronous summary transaction commits.
            std::uint64_t recentCount = 0;
            auto recent = _recent.find(botGuid);
            if (recent != _recent.end())
                for (MemoryEvent const& event : recent->second)
                    if (event.type == MemoryEventType::DialogueInteraction &&
                        event.otherGuid == otherGuid)
                    {
                        std::uint64_t const count = std::max<std::uint32_t>(1, event.occurrences);
                        recentCount = recentCount > UINT64_MAX - count
                            ? UINT64_MAX : recentCount + count;
                    }
            return std::max(total, recentCount);
        }

        std::vector<RelationshipRecord> TopRelationships(std::uint64_t botGuid, std::size_t limit = 16) const
        {
            return _relationships.Top(botGuid, limit, NowUnixMs());
        }

        bool Relationship(std::uint64_t botGuid, std::uint64_t otherGuid, RelationshipRecord& out) const
        {
            return _relationships.Get(botGuid, otherGuid, out, NowUnixMs());
        }

        RelationshipStoreMetrics RelationshipMetrics() const
        {
            return _relationships.Metrics();
        }

        MemoryLedgerMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_memoryMutex);
            MemoryLedgerMetrics result = _metrics;
            result.queueDepth = _queue.Size();
            result.pendingTransactions = _pending.size();
            return result;
        }

    private:
        MemoryLedger() = default;

        static std::uint64_t NowUnixMs()
        {
            return static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
        }

        static std::uint32_t SaturatingAdd(std::uint32_t a, std::uint32_t b)
        {
            std::uint64_t const sum = std::uint64_t(a) + std::uint64_t(b);
            return static_cast<std::uint32_t>(std::min<std::uint64_t>(
                sum, std::numeric_limits<std::uint32_t>::max()));
        }

        void LoadRecentEvents()
        {
            QueryResult result = CharacterDatabase.Query(Acore::StringFormat(
                "SELECT bot_guid, other_guid, occurred_at_ms, subject_id, event_value, occurrences, event_type, importance "
                "FROM mod_coa_bot_memory_event WHERE occurred_at_ms >= {} "
                "ORDER BY occurred_at_ms DESC, id DESC LIMIT {}",
                NowUnixMs() - std::uint64_t(_eventRetentionDays) * 24ULL * 60ULL * 60ULL * 1000ULL,
                LOAD_RECENT_LIMIT));
            if (!result)
                return;

            std::unordered_map<std::uint64_t, std::deque<MemoryEvent>> loaded;
            do
            {
                Field* fields = result->Fetch();
                MemoryEvent event;
                event.botGuid = fields[0].Get<std::uint64_t>();
                event.otherGuid = fields[1].Get<std::uint64_t>();
                event.occurredAtMs = fields[2].Get<std::uint64_t>();
                event.subjectId = fields[3].Get<std::uint32_t>();
                event.value = fields[4].Get<std::uint32_t>();
                event.occurrences = fields[5].Get<std::uint32_t>();
                event.type = static_cast<MemoryEventType>(fields[6].Get<std::uint8_t>());
                event.importance = static_cast<MemoryImportance>(fields[7].Get<std::uint8_t>());
                auto& recent = loaded[event.botGuid];
                if (recent.size() < RECENT_PER_BOT)
                    recent.push_back(event);
            } while (result->NextRow());

            std::lock_guard<std::mutex> lock(_memoryMutex);
            for (auto& [guid, events] : loaded)
            {
                auto& destination = _recent[guid];
                while (!events.empty())
                {
                    destination.push_front(events.back());
                    events.pop_back();
                }
                while (destination.size() > RECENT_PER_BOT)
                    destination.pop_front();
                _metrics.loadedRecent += destination.size();
            }
        }

        void LoadLongTermSummaries()
        {
            QueryResult result = CharacterDatabase.Query(Acore::StringFormat(
                "SELECT bot_guid, event_type, other_guid, subject_id, event_count, "
                "first_occurred_at_ms, last_occurred_at_ms, last_value "
                "FROM mod_coa_bot_memory_summary WHERE last_occurred_at_ms >= {} "
                "ORDER BY last_occurred_at_ms DESC LIMIT {}",
                NowUnixMs() - std::uint64_t(_summaryRetentionDays) * 24ULL * 60ULL * 60ULL * 1000ULL,
                LOAD_SUMMARY_LIMIT));
            if (!result)
                return;

            std::lock_guard<std::mutex> lock(_memoryMutex);
            do
            {
                Field* fields = result->Fetch();
                MemorySummaryKey key;
                key.botGuid = fields[0].Get<std::uint64_t>();
                key.type = static_cast<MemoryEventType>(fields[1].Get<std::uint8_t>());
                key.otherGuid = fields[2].Get<std::uint64_t>();
                key.subjectId = fields[3].Get<std::uint32_t>();
                MemorySummary summary;
                summary.eventCount = fields[4].Get<std::uint64_t>();
                summary.firstOccurredAtMs = fields[5].Get<std::uint64_t>();
                summary.lastOccurredAtMs = fields[6].Get<std::uint64_t>();
                summary.lastValue = fields[7].Get<std::uint32_t>();
                _summaries.emplace(key, summary);
                ++_metrics.loadedSummaries;
            } while (result->NextRow());
        }

        void LoadRelationships()
        {
            QueryResult result = CharacterDatabase.Query(Acore::StringFormat(
                "SELECT bot_guid, other_guid, affinity_score, trust_score, conflict_score, interaction_count, "
                "positive_interaction_count, negative_interaction_count, first_interaction_at_ms, "
                "last_interaction_at_ms, last_decay_at_ms, last_event_type "
                "FROM mod_coa_bot_relationship ORDER BY last_interaction_at_ms DESC LIMIT {}",
                LOAD_RELATIONSHIP_LIMIT));
            if (!result)
                return;

            do
            {
                Field* fields = result->Fetch();
                RelationshipRecord record;
                record.key.botGuid = fields[0].Get<std::uint64_t>();
                record.key.otherGuid = fields[1].Get<std::uint64_t>();
                record.scores.affinity = fields[2].Get<std::int32_t>();
                record.scores.trust = fields[3].Get<std::int32_t>();
                record.scores.conflict = fields[4].Get<std::int32_t>();
                record.scores.interactions = fields[5].Get<std::uint64_t>();
                record.scores.positiveInteractions = fields[6].Get<std::uint64_t>();
                record.scores.negativeInteractions = fields[7].Get<std::uint64_t>();
                record.firstInteractionAtMs = fields[8].Get<std::uint64_t>();
                record.lastInteractionAtMs = fields[9].Get<std::uint64_t>();
                record.lastDecayAtMs = fields[10].Get<std::uint64_t>();
                record.lastEventType = static_cast<MemoryEventType>(fields[11].Get<std::uint8_t>());
                _relationships.Restore(std::move(record));
            } while (result->NextRow());
        }

        void FlushOneBatch()
        {
            if (_pending.size() >= MAX_PENDING_TRANSACTIONS)
                return;

            std::vector<MemoryEvent> batch = _queue.Drain(BATCH_SIZE);
            if (batch.empty())
                return;

            CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
            for (MemoryEvent const& event : batch)
            {
                transaction->Append(
                    "INSERT INTO mod_coa_bot_memory_event "
                    "(bot_guid, other_guid, occurred_at_ms, subject_id, event_value, occurrences, event_type, importance) "
                    "VALUES ({}, {}, {}, {}, {}, {}, {}, {})",
                    event.botGuid, event.otherGuid, event.occurredAtMs, event.subjectId,
                    event.value, event.occurrences, uint32(event.type), uint32(event.importance));

                RelationshipDelta const relationDelta = DeltaFor(event.type, event.occurrences);
                if (event.otherGuid && event.botGuid != event.otherGuid && relationDelta.interactions)
                {
                    transaction->Append(
                        "INSERT INTO mod_coa_bot_relationship "
                        "(bot_guid, other_guid, affinity_score, trust_score, conflict_score, interaction_count, "
                        "positive_interaction_count, negative_interaction_count, first_interaction_at_ms, "
                        "last_interaction_at_ms, last_decay_at_ms, last_event_type) "
                        "VALUES ({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}) "
                        "ON DUPLICATE KEY UPDATE "
                        "affinity_score = LEAST(100, GREATEST(0, CAST(affinity_score AS SIGNED) - IF(VALUES(last_interaction_at_ms) > last_decay_at_ms, FLOOR((VALUES(last_interaction_at_ms) - last_decay_at_ms) / {}), 0)) + VALUES(affinity_score)), "
                        "trust_score = LEAST(100, GREATEST(0, CAST(trust_score AS SIGNED) - IF(VALUES(last_interaction_at_ms) > last_decay_at_ms, FLOOR((VALUES(last_interaction_at_ms) - last_decay_at_ms) / {}), 0)) + VALUES(trust_score)), "
                        "conflict_score = LEAST(100, GREATEST(0, CAST(conflict_score AS SIGNED) - IF(VALUES(last_interaction_at_ms) > last_decay_at_ms, FLOOR((VALUES(last_interaction_at_ms) - last_decay_at_ms) / {}), 0)) + VALUES(conflict_score)), "
                        "interaction_count = interaction_count + VALUES(interaction_count), "
                        "positive_interaction_count = positive_interaction_count + VALUES(positive_interaction_count), "
                        "negative_interaction_count = negative_interaction_count + VALUES(negative_interaction_count), "
                        "first_interaction_at_ms = LEAST(first_interaction_at_ms, VALUES(first_interaction_at_ms)), "
                        "last_event_type = IF(VALUES(last_interaction_at_ms) >= last_interaction_at_ms, VALUES(last_event_type), last_event_type), "
                        "last_interaction_at_ms = GREATEST(last_interaction_at_ms, VALUES(last_interaction_at_ms)), "
                        "last_decay_at_ms = last_decay_at_ms + IF(VALUES(last_interaction_at_ms) > last_decay_at_ms, FLOOR((VALUES(last_interaction_at_ms) - last_decay_at_ms) / {}), 0) * {}",
                        event.botGuid, event.otherGuid,
                        std::max<std::int64_t>(0, std::int64_t(relationDelta.affinity) * relationDelta.interactions),
                        std::max<std::int64_t>(0, std::int64_t(relationDelta.trust) * relationDelta.interactions),
                        std::max<std::int64_t>(0, std::int64_t(relationDelta.conflict) * relationDelta.interactions),
                        relationDelta.interactions, relationDelta.positiveInteractions, relationDelta.negativeInteractions,
                        event.occurredAtMs, event.occurredAtMs, event.occurredAtMs, uint32(event.type),
                        RELATIONSHIP_DECAY_INTERVAL_MS, RELATIONSHIP_DECAY_INTERVAL_MS, RELATIONSHIP_DECAY_INTERVAL_MS,
                        RELATIONSHIP_DECAY_INTERVAL_MS, RELATIONSHIP_DECAY_INTERVAL_MS);
                }

                transaction->Append(
                    "INSERT INTO mod_coa_bot_memory_summary "
                    "(bot_guid, event_type, other_guid, subject_id, event_count, first_occurred_at_ms, last_occurred_at_ms, last_value) "
                    "VALUES ({}, {}, {}, {}, {}, {}, {}, {}) "
                    "ON DUPLICATE KEY UPDATE event_count = event_count + VALUES(event_count), "
                    "first_occurred_at_ms = LEAST(first_occurred_at_ms, VALUES(first_occurred_at_ms)), "
                    "last_value = IF(VALUES(last_occurred_at_ms) >= last_occurred_at_ms, VALUES(last_value), last_value), "
                    "last_occurred_at_ms = GREATEST(last_occurred_at_ms, VALUES(last_occurred_at_ms))",
                    event.botGuid, uint32(event.type), event.otherGuid, event.subjectId,
                    event.occurrences, event.occurredAtMs, event.occurredAtMs, event.value);
            }

            std::vector<MemoryEvent> retryBatch = std::move(batch);
            TransactionCallback callback = CharacterDatabase.AsyncCommitTransaction(std::move(transaction));
            callback.AfterComplete([this, events = std::move(retryBatch)](bool success) mutable
            {
                if (success)
                {
                    std::lock_guard<std::mutex> lock(_memoryMutex);
                    for (MemoryEvent const& event : events)
                    {
                        MemorySummaryKey key{event.botGuid, event.otherGuid, event.subjectId, event.type};
                        MemorySummary& summary = _summaries[key];
                        if (!summary.eventCount)
                            summary.firstOccurredAtMs = event.occurredAtMs;
                        else
                            summary.firstOccurredAtMs = std::min(summary.firstOccurredAtMs, event.occurredAtMs);
                        summary.eventCount += event.occurrences;
                        if (event.occurredAtMs >= summary.lastOccurredAtMs)
                            summary.lastValue = event.value;
                        summary.lastOccurredAtMs = std::max(summary.lastOccurredAtMs, event.occurredAtMs);
                        ++_metrics.persisted;
                    }
                }
                else
                {
                    {
                        std::lock_guard<std::mutex> lock(_memoryMutex);
                        ++_metrics.persistenceFailures;
                    }
                    for (MemoryEvent& event : events)
                    {
                        if (++event.retryCount > MAX_RETRIES)
                        {
                            std::lock_guard<std::mutex> lock(_memoryMutex);
                            ++_metrics.retryExhausted;
                            continue;
                        }
                        _queue.Push(event);
                    }
                    LOG_ERROR("module.coa-playerbots", "HumanLike memory transaction failed; {} events returned to bounded retry queue.", events.size());
                }
            });
            _pending.emplace_back(std::move(callback));
        }

        void PollPending()
        {
            for (auto it = _pending.begin(); it != _pending.end();)
            {
                if (it->callback.InvokeIfReady())
                    it = _pending.erase(it);
                else
                    ++it;
            }
        }

        void EnqueueRetentionMaintenance()
        {
            CharacterDatabaseTransaction transaction = CharacterDatabase.BeginTransaction();
            std::uint64_t const now = NowUnixMs();
            std::uint64_t const eventCutoff =
                now - std::uint64_t(_eventRetentionDays) * 24ULL * 60ULL * 60ULL * 1000ULL;
            std::uint64_t const summaryCutoff =
                now - std::uint64_t(_summaryRetentionDays) * 24ULL * 60ULL * 60ULL * 1000ULL;
            transaction->Append("DELETE FROM mod_coa_bot_memory_event WHERE occurred_at_ms < {}", eventCutoff);
            transaction->Append("DELETE FROM mod_coa_bot_memory_summary WHERE last_occurred_at_ms < {}", summaryCutoff);
            transaction->Append(
                "DELETE FROM mod_coa_bot_relationship WHERE last_interaction_at_ms < {} "
                "AND affinity_score = 0 AND trust_score = 0 AND conflict_score = 0",
                now - 730ULL * 24ULL * 60ULL * 60ULL * 1000ULL);
            transaction->Append(
                "UPDATE mod_coa_bot_relationship SET "
                "affinity_score = GREATEST(0, CAST(affinity_score AS SIGNED) - FLOOR(({} - last_decay_at_ms) / {})), "
                "trust_score = GREATEST(0, CAST(trust_score AS SIGNED) - FLOOR(({} - last_decay_at_ms) / {})), "
                "conflict_score = GREATEST(0, CAST(conflict_score AS SIGNED) - FLOOR(({} - last_decay_at_ms) / {})), "
                "last_decay_at_ms = last_decay_at_ms + FLOOR(({} - last_decay_at_ms) / {}) * {} "
                "WHERE last_decay_at_ms <= {} - {}",
                now, RELATIONSHIP_DECAY_INTERVAL_MS, now, RELATIONSHIP_DECAY_INTERVAL_MS,
                now, RELATIONSHIP_DECAY_INTERVAL_MS, now, RELATIONSHIP_DECAY_INTERVAL_MS,
                RELATIONSHIP_DECAY_INTERVAL_MS, now, RELATIONSHIP_DECAY_INTERVAL_MS);
            CharacterDatabase.CommitTransaction(std::move(transaction));
        }

        bool _initialized = false;
        bool _enabled = false;
        std::uint32_t _eventRetentionDays = 30;
        std::uint32_t _summaryRetentionDays = 365;
        std::uint32_t _flushAgeMs = 0;
        std::uint32_t _maintenanceAgeMs = 0;
        std::uint32_t _relationshipDecayAgeMs = 0;
        mutable std::mutex _memoryMutex;
        MemoryEventQueue _queue;
        RelationshipStore _relationships;
        std::unordered_map<std::uint64_t, std::deque<MemoryEvent>> _recent;
        std::unordered_map<MemorySummaryKey, MemorySummary, MemorySummaryKeyHash> _summaries;
        std::vector<PendingCommit> _pending;
        MemoryLedgerMetrics _metrics;
    };

    inline MemoryLedger& GlobalMemoryLedger()
    {
        return MemoryLedger::Instance();
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MEMORY_LEDGER_H
