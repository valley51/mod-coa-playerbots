#ifndef COA_PLAYERBOTS_HUMANLIKE_DECISION_SCHEDULER_H
#define COA_PLAYERBOTS_HUMANLIKE_DECISION_SCHEDULER_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace HumanLike
{
    // Only low/medium-frequency humanlike work belongs here. Combat, movement safety,
    // cast validation, death handling and emergency healing stay on their existing paths.
    enum class WorkPriority : std::uint8_t
    {
        ActiveTask = 0,
        Social = 1,
        AmbientLife = 2,
        Persistence = 3,
        ModelAssist = 4,
        Count
    };

    enum class WorkKind : std::uint8_t
    {
        ReconsiderTask = 0,
        SocialCheck,
        AmbientActivity,
        PersistProfile,
        CompactMemory,
        GenerateDialogue,
        AnalyzeExperience
    };

    enum class ScheduleResult : std::uint8_t
    {
        Inserted,
        Coalesced,
        InvalidBot,
        QueueFull
    };

    struct ScheduledWork
    {
        std::uint64_t botGuid = 0;
        WorkKind kind = WorkKind::ReconsiderTask;
        WorkPriority priority = WorkPriority::ActiveTask;
        std::uint64_t dueAtMs = 0;
        std::uint64_t sequence = 0;
        std::uint32_t revision = 0;
    };

    struct SchedulerBudget
    {
        std::size_t total = 64;
        std::array<std::size_t, static_cast<std::size_t>(WorkPriority::Count)> perPriority{
            16, 16, 16, 8, 8
        };
    };

    struct SchedulerMetrics
    {
        std::uint64_t inserted = 0;
        std::uint64_t coalesced = 0;
        std::uint64_t rejectedInvalid = 0;
        std::uint64_t rejectedFull = 0;
        std::uint64_t dispatched = 0;
        std::size_t maxDepth = 0;
    };

    class DecisionScheduler
    {
        static constexpr std::size_t PriorityCount =
            static_cast<std::size_t>(WorkPriority::Count);

        struct JobKey
        {
            std::uint64_t botGuid = 0;
            WorkKind kind = WorkKind::ReconsiderTask;

            bool operator==(JobKey const& other) const
            {
                return botGuid == other.botGuid && kind == other.kind;
            }
        };

        struct JobKeyHash
        {
            std::size_t operator()(JobKey const& key) const
            {
                std::uint64_t value = key.botGuid ^
                    (static_cast<std::uint64_t>(key.kind) * 0x9e3779b97f4a7c15ULL);
                value ^= value >> 30;
                value *= 0xbf58476d1ce4e5b9ULL;
                value ^= value >> 27;
                value *= 0x94d049bb133111ebULL;
                value ^= value >> 31;
                return static_cast<std::size_t>(value);
            }
        };

        using OrderKey = std::pair<std::uint64_t, std::uint64_t>;
        using Queue = std::multimap<OrderKey, ScheduledWork>;

        struct Locator
        {
            std::size_t priority = 0;
            Queue::iterator iterator;
        };

    public:
        explicit DecisionScheduler(std::size_t capacity = 8192)
            : _capacity(std::max<std::size_t>(1, capacity))
        {
        }

        ScheduleResult Schedule(
            std::uint64_t botGuid,
            WorkKind kind,
            WorkPriority priority,
            std::uint64_t dueAtMs,
            std::uint32_t revision = 0)
        {
            if (botGuid == 0 || !IsValidPriority(priority))
            {
                ++_metrics.rejectedInvalid;
                return ScheduleResult::InvalidBot;
            }

            JobKey const key{botGuid, kind};
            auto existing = _index.find(key);
            if (existing != _index.end())
            {
                Locator& locator = existing->second;
                _queues[locator.priority].erase(locator.iterator);
                ScheduledWork job{botGuid, kind, priority, dueAtMs, ++_sequence, revision};
                std::size_t const newPriority = ToIndex(priority);
                auto inserted = _queues[newPriority].emplace(
                    OrderKey{dueAtMs, job.sequence}, job);
                locator.priority = newPriority;
                locator.iterator = inserted;
                ++_metrics.coalesced;
                return ScheduleResult::Coalesced;
            }

            if (_size >= _capacity)
            {
                ++_metrics.rejectedFull;
                return ScheduleResult::QueueFull;
            }

            ScheduledWork job{botGuid, kind, priority, dueAtMs, ++_sequence, revision};
            std::size_t const index = ToIndex(priority);
            auto inserted = _queues[index].emplace(OrderKey{dueAtMs, job.sequence}, job);
            _index.emplace(key, Locator{index, inserted});
            ++_size;
            ++_metrics.inserted;
            _metrics.maxDepth = std::max(_metrics.maxDepth, _size);
            return ScheduleResult::Inserted;
        }

        // Dispatch is pull-based. The caller executes returned jobs on the owning world thread
        // after revalidating the bot/session and current state. No callbacks or core pointers
        // are stored in the scheduler.
        std::vector<ScheduledWork> TakeDue(std::uint64_t nowMs, SchedulerBudget const& budget)
        {
            std::vector<ScheduledWork> result;
            if (_size == 0 || budget.total == 0)
                return result;

            result.reserve(std::min(budget.total, _size));
            std::array<std::size_t, PriorityCount> used{};
            std::size_t const start = _priorityCursor;

            bool madeProgress = true;
            while (result.size() < budget.total && madeProgress)
            {
                madeProgress = false;
                for (std::size_t offset = 0; offset < PriorityCount && result.size() < budget.total; ++offset)
                {
                    std::size_t const priority = (start + offset) % PriorityCount;
                    if (used[priority] >= budget.perPriority[priority])
                        continue;

                    Queue& queue = _queues[priority];
                    if (queue.empty() || queue.begin()->first.first > nowMs)
                        continue;

                    auto first = queue.begin();
                    ScheduledWork const job = first->second;
                    _index.erase(JobKey{job.botGuid, job.kind});
                    queue.erase(first);
                    --_size;
                    ++used[priority];
                    result.push_back(job);
                    ++_metrics.dispatched;
                    madeProgress = true;
                }
            }

            _priorityCursor = (_priorityCursor + 1) % PriorityCount;
            return result;
        }

        bool HasPending(std::uint64_t botGuid, WorkKind kind) const
        {
            return _index.find(JobKey{botGuid, kind}) != _index.end();
        }

        std::size_t DueCount(std::uint64_t nowMs, std::size_t limit = 1024) const
        {
            std::size_t count = 0;
            for (Queue const& queue : _queues)
            {
                for (auto it = queue.begin(); it != queue.end() && it->first.first <= nowMs; ++it)
                {
                    if (++count >= limit)
                        return count;
                }
            }
            return count;
        }

        void MarkReady(ScheduledWork const& job)
        {
            if (job.botGuid)
                _ready.insert(JobKey{job.botGuid, job.kind});
        }

        bool IsReady(std::uint64_t botGuid, WorkKind kind) const
        {
            return _ready.find(JobKey{botGuid, kind}) != _ready.end();
        }

        bool ConsumeReady(std::uint64_t botGuid, WorkKind kind)
        {
            return _ready.erase(JobKey{botGuid, kind}) != 0;
        }

        void Cancel(std::uint64_t botGuid, WorkKind kind)
        {
            _ready.erase(JobKey{botGuid, kind});
            auto found = _index.find(JobKey{botGuid, kind});
            if (found == _index.end())
                return;
            _queues[found->second.priority].erase(found->second.iterator);
            _index.erase(found);
            --_size;
        }

        void CancelBot(std::uint64_t botGuid)
        {
            for (auto it = _ready.begin(); it != _ready.end();)
            {
                if (it->botGuid == botGuid)
                    it = _ready.erase(it);
                else
                    ++it;
            }

            for (auto it = _index.begin(); it != _index.end();)
            {
                if (it->first.botGuid != botGuid)
                {
                    ++it;
                    continue;
                }

                _queues[it->second.priority].erase(it->second.iterator);
                it = _index.erase(it);
                --_size;
            }
        }

        void Clear()
        {
            for (Queue& queue : _queues)
                queue.clear();
            _index.clear();
            _ready.clear();
            _size = 0;
            _priorityCursor = 0;
        }

        std::size_t Size() const { return _size; }
        std::size_t Capacity() const { return _capacity; }
        bool Empty() const { return _size == 0; }
        SchedulerMetrics const& Metrics() const { return _metrics; }

    private:
        static std::size_t ToIndex(WorkPriority priority)
        {
            return static_cast<std::size_t>(priority);
        }

        static bool IsValidPriority(WorkPriority priority)
        {
            return ToIndex(priority) < PriorityCount;
        }

        std::size_t _capacity;
        std::size_t _size = 0;
        std::uint64_t _sequence = 0;
        std::size_t _priorityCursor = 0;
        std::array<Queue, PriorityCount> _queues;
        std::unordered_map<JobKey, Locator, JobKeyHash> _index;
        std::unordered_set<JobKey, JobKeyHash> _ready;
        SchedulerMetrics _metrics;
    };
    inline DecisionScheduler& GlobalDecisionScheduler()
    {
        static DecisionScheduler scheduler(8192);
        return scheduler;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_DECISION_SCHEDULER_H
