#ifndef COA_PLAYERBOTS_HUMANLIKE_RELATIONSHIP_STORE_H
#define COA_PLAYERBOTS_HUMANLIKE_RELATIONSHIP_STORE_H

#include "humanlike/RelationshipPolicy.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace HumanLike
{
    struct RelationshipKey
    {
        std::uint64_t botGuid = 0;
        std::uint64_t otherGuid = 0;

        bool operator==(RelationshipKey const& other) const
        {
            return botGuid == other.botGuid && otherGuid == other.otherGuid;
        }
    };

    struct RelationshipKeyHash
    {
        std::size_t operator()(RelationshipKey const& key) const
        {
            std::uint64_t value = key.botGuid ^ (key.otherGuid * 0x9e3779b97f4a7c15ULL);
            value ^= value >> 30;
            value *= 0xbf58476d1ce4e5b9ULL;
            value ^= value >> 27;
            return static_cast<std::size_t>(value ^ (value >> 31));
        }
    };

    struct RelationshipRecord
    {
        RelationshipKey key;
        RelationshipScores scores;
        std::uint64_t firstInteractionAtMs = 0;
        std::uint64_t lastInteractionAtMs = 0;
        std::uint64_t lastDecayAtMs = 0;
        MemoryEventType lastEventType = MemoryEventType::PlayerHelped;
        std::uint64_t cacheGeneration = 0; // runtime-only identity for eviction queue entries

        RelationshipTier Tier(std::uint64_t nowMs) const
        {
            RelationshipScores effective = scores;
            std::uint64_t decayAt = lastDecayAtMs;
            Decay(effective, decayAt, nowMs);
            return Classify(effective);
        }

        std::int64_t EffectiveWeight(std::uint64_t nowMs) const
        {
            RelationshipScores effective = scores;
            std::uint64_t decayAt = lastDecayAtMs;
            Decay(effective, decayAt, nowMs);
            return std::int64_t(effective.affinity) + effective.trust -
                std::int64_t(effective.conflict) * 2;
        }
    };

    struct RelationshipStoreMetrics
    {
        std::uint64_t inserted = 0;
        std::uint64_t updated = 0;
        std::uint64_t restored = 0;
        std::uint64_t evicted = 0;
        std::uint64_t ignoredEvents = 0;
        std::uint64_t decayed = 0;
        std::size_t size = 0;
    };

    // Bounded directed relationship cache. It stores bot -> player edges; reciprocal edges are
    // created only when a second real event is observed from the other bot's perspective.
    class RelationshipStore
    {
        struct RelationshipOrderEntry
        {
            RelationshipKey key;
            std::uint64_t generation = 0;
        };

    public:
        explicit RelationshipStore(std::size_t globalCapacity = 65536, std::size_t perBotCapacity = 64)
            : _globalCapacity(std::max<std::size_t>(1, globalCapacity)),
              _perBotCapacity(std::max<std::size_t>(1, perBotCapacity))
        {
        }

        bool Apply(MemoryEvent const& event)
        {
            RelationshipDelta const delta = DeltaFor(event.type, event.occurrences);
            if (!event.botGuid || !event.otherGuid || event.botGuid == event.otherGuid || !delta.interactions)
            {
                std::lock_guard<std::mutex> lock(_mutex);
                ++_metrics.ignoredEvents;
                return false;
            }

            std::lock_guard<std::mutex> lock(_mutex);
            RelationshipKey const key{event.botGuid, event.otherGuid};
            auto found = _records.find(key);
            bool const inserted = found == _records.end();
            if (inserted)
            {
                EnsureCapacity(event.botGuid);
                RelationshipRecord record;
                record.key = key;
                record.firstInteractionAtMs = event.occurredAtMs;
                record.lastInteractionAtMs = event.occurredAtMs;
                record.lastDecayAtMs = event.occurredAtMs;
                record.lastEventType = event.type;
                record.cacheGeneration = ++_nextGeneration;
                found = _records.emplace(key, record).first;
                _byBot[event.botGuid].push_back(key);
                _insertionOrder.push_back(RelationshipOrderEntry{key, record.cacheGeneration});
                _decayOrder.push_back(RelationshipOrderEntry{key, record.cacheGeneration});
                ++_metrics.inserted;
            }
            else
            {
                Decay(found->second.scores, found->second.lastDecayAtMs, event.occurredAtMs);
                ++_metrics.updated;
            }

            RelationshipRecord& record = found->second;
            ApplyDelta(record.scores, delta);
            record.firstInteractionAtMs = std::min(record.firstInteractionAtMs, event.occurredAtMs);
            record.lastInteractionAtMs = std::max(record.lastInteractionAtMs, event.occurredAtMs);
            record.lastEventType = event.type;
            _metrics.size = _records.size();
            return true;
        }

        void Restore(RelationshipRecord record)
        {
            if (!record.key.botGuid || !record.key.otherGuid || record.key.botGuid == record.key.otherGuid)
                return;

            std::lock_guard<std::mutex> lock(_mutex);
            if (_records.find(record.key) != _records.end())
                return;
            EnsureCapacity(record.key.botGuid);
            RelationshipKey const key = record.key;
            record.cacheGeneration = ++_nextGeneration;
            std::uint64_t const generation = record.cacheGeneration;
            _records.emplace(key, std::move(record));
            _byBot[key.botGuid].push_back(key);
            _insertionOrder.push_back(RelationshipOrderEntry{key, generation});
            _decayOrder.push_back(RelationshipOrderEntry{key, generation});
            ++_metrics.restored;
            _metrics.size = _records.size();
        }

        bool Get(std::uint64_t botGuid, std::uint64_t otherGuid, RelationshipRecord& out,
            std::uint64_t nowMs) const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            auto found = _records.find(RelationshipKey{botGuid, otherGuid});
            if (found == _records.end())
                return false;
            out = found->second;
            Decay(out.scores, out.lastDecayAtMs, nowMs);
            return true;
        }

        std::vector<RelationshipRecord> Top(std::uint64_t botGuid, std::size_t limit,
            std::uint64_t nowMs) const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            std::vector<RelationshipRecord> result;
            auto bot = _byBot.find(botGuid);
            if (bot == _byBot.end() || !limit)
                return result;

            result.reserve(std::min(limit, bot->second.size()));
            for (RelationshipKey const& key : bot->second)
            {
                auto found = _records.find(key);
                if (found == _records.end())
                    continue;
                RelationshipRecord record = found->second;
                Decay(record.scores, record.lastDecayAtMs, nowMs);
                if (Classify(record.scores) == RelationshipTier::Unknown)
                    continue;
                result.push_back(std::move(record));
            }
            std::sort(result.begin(), result.end(), [nowMs](RelationshipRecord const& a, RelationshipRecord const& b)
            {
                std::int64_t const aw = a.EffectiveWeight(nowMs);
                std::int64_t const bw = b.EffectiveWeight(nowMs);
                if (aw != bw)
                    return aw > bw;
                return a.lastInteractionAtMs > b.lastInteractionAtMs;
            });
            if (result.size() > limit)
                result.resize(limit);
            return result;
        }

        // Background decay is incremental and bounded. Persistent decay is performed by the
        // MemoryLedger's hourly CharacterDatabase worker transaction.
        std::size_t DecayBatch(std::uint64_t nowMs, std::size_t limit)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            std::size_t processed = 0;
            std::size_t inspected = 0;
            while (inspected < limit && !_decayOrder.empty())
            {
                RelationshipOrderEntry const entry = _decayOrder.front();
                _decayOrder.pop_front();
                ++inspected;
                auto found = _records.find(entry.key);
                if (found == _records.end() || found->second.cacheGeneration != entry.generation)
                    continue;
                std::uint64_t const before = found->second.lastDecayAtMs;
                Decay(found->second.scores, found->second.lastDecayAtMs, nowMs);
                if (found->second.lastDecayAtMs != before)
                    ++_metrics.decayed;
                _decayOrder.push_back(entry);
                ++processed;
            }
            return processed;
        }

        RelationshipStoreMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            RelationshipStoreMetrics result = _metrics;
            result.size = _records.size();
            return result;
        }

    private:
        void EnsureCapacity(std::uint64_t botGuid)
        {
            auto& perBot = _byBot[botGuid];
            while (perBot.size() >= _perBotCapacity)
            {
                RelationshipKey const oldest = perBot.front();
                perBot.pop_front();
                auto found = _records.find(oldest);
                if (found != _records.end())
                {
                    _records.erase(found);
                    ++_metrics.evicted;
                    break;
                }
            }

            if (_insertionOrder.size() > std::max<std::size_t>(1024, _records.size() * 2))
            {
                std::deque<RelationshipOrderEntry> compacted;
                for (RelationshipOrderEntry const& entry : _insertionOrder)
                {
                    auto found = _records.find(entry.key);
                    if (found != _records.end() && found->second.cacheGeneration == entry.generation)
                        compacted.push_back(entry);
                }
                _insertionOrder.swap(compacted);
            }

            while (_records.size() >= _globalCapacity && !_insertionOrder.empty())
            {
                RelationshipOrderEntry const oldest = _insertionOrder.front();
                _insertionOrder.pop_front();
                auto found = _records.find(oldest.key);
                if (found != _records.end() && found->second.cacheGeneration == oldest.generation)
                {
                    auto bot = _byBot.find(oldest.key.botGuid);
                    if (bot != _byBot.end())
                    {
                        auto& keys = bot->second;
                        keys.erase(std::remove(keys.begin(), keys.end(), oldest.key), keys.end());
                        if (keys.empty())
                            _byBot.erase(bot);
                    }
                    _records.erase(found);
                    ++_metrics.evicted;
                }
            }

        }

        const std::size_t _globalCapacity;
        const std::size_t _perBotCapacity;
        mutable std::mutex _mutex;
        std::unordered_map<RelationshipKey, RelationshipRecord, RelationshipKeyHash> _records;
        std::unordered_map<std::uint64_t, std::deque<RelationshipKey>> _byBot;
        std::deque<RelationshipOrderEntry> _insertionOrder;
        std::deque<RelationshipOrderEntry> _decayOrder;
        std::uint64_t _nextGeneration = 0;
        RelationshipStoreMetrics _metrics;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_RELATIONSHIP_STORE_H
