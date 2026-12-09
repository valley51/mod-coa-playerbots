#ifndef COA_PLAYERBOTS_HUMANLIKE_MEMORY_EVENT_QUEUE_H
#define COA_PLAYERBOTS_HUMANLIKE_MEMORY_EVENT_QUEUE_H

#include "humanlike/MemoryEvent.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace HumanLike
{
    enum class MemoryPushResult : std::uint8_t
    {
        Inserted,
        Coalesced,
        InvalidBot,
        DroppedLowPriority,
        Full
    };

    struct MemoryQueueMetrics
    {
        std::uint64_t inserted = 0;
        std::uint64_t coalesced = 0;
        std::uint64_t droppedLowPriority = 0;
        std::uint64_t rejectedFull = 0;
        std::uint64_t drained = 0;
        std::size_t maxDepth = 0;
    };

    class MemoryEventQueue
    {
    public:
        explicit MemoryEventQueue(std::size_t capacity = 16384, std::size_t perBotCapacity = 32)
            : _capacity(std::max<std::size_t>(1, capacity)),
              _perBotCapacity(std::max<std::size_t>(1, perBotCapacity))
        {
        }

        MemoryPushResult Push(MemoryEvent const& event)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!event.botGuid)
                return MemoryPushResult::InvalidBot;

            auto botIt = _byBot.find(event.botGuid);
            if (botIt != _byBot.end())
            {
                for (MemoryEvent& queued : botIt->second)
                {
                    if (queued.type == event.type && queued.otherGuid == event.otherGuid &&
                        queued.subjectId == event.subjectId)
                    {
                        queued.occurredAtMs = std::max(queued.occurredAtMs, event.occurredAtMs);
                        queued.value = event.value;
                        queued.occurrences = SaturatingAdd(queued.occurrences, event.occurrences);
                        if (event.importance > queued.importance)
                            queued.importance = event.importance;
                        ++_metrics.coalesced;
                        return MemoryPushResult::Coalesced;
                    }
                }
            }

            std::size_t const botDepth = botIt == _byBot.end() ? 0 : botIt->second.size();
            if (_size >= _capacity || botDepth >= _perBotCapacity)
            {
                if (event.importance == MemoryImportance::Low)
                {
                    ++_metrics.droppedLowPriority;
                    return MemoryPushResult::DroppedLowPriority;
                }

                // First respect the per-bot cap, then the global cap. Never evict a high,
                // critical or another bot's event merely to bypass this bot's own quota.
                if (botDepth >= _perBotCapacity && !EvictOldestLow(event.botGuid))
                {
                    ++_metrics.rejectedFull;
                    return MemoryPushResult::Full;
                }
                if (_size >= _capacity && !EvictOldestLow())
                {
                    ++_metrics.rejectedFull;
                    return MemoryPushResult::Full;
                }
            }

            auto [destination, isNewBot] = _byBot.try_emplace(event.botGuid);
            if (isNewBot)
                _roundRobin.push_back(event.botGuid);
            destination->second.push_back(event);
            ++_size;
            ++_metrics.inserted;
            _metrics.maxDepth = std::max(_metrics.maxDepth, _size);
            return MemoryPushResult::Inserted;
        }

        std::vector<MemoryEvent> Drain(std::size_t limit)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            std::vector<MemoryEvent> result;
            if (!limit || !_size)
                return result;
            result.reserve(std::min(limit, _size));

            // Round-robin bots to prevent one highly active character from monopolizing
            // the memory worker's entire batch.
            while (result.size() < limit && !_roundRobin.empty())
            {
                if (_roundRobinCursor >= _roundRobin.size())
                    _roundRobinCursor = 0;
                std::uint64_t const guid = _roundRobin[_roundRobinCursor];
                auto found = _byBot.find(guid);
                if (found == _byBot.end() || found->second.empty())
                {
                    RemoveRoundRobinAt(_roundRobinCursor);
                    continue;
                }

                result.push_back(found->second.front());
                found->second.pop_front();
                --_size;
                ++_metrics.drained;

                if (found->second.empty())
                {
                    _byBot.erase(found);
                    RemoveRoundRobinAt(_roundRobinCursor);
                }
                else
                    ++_roundRobinCursor;
            }
            return result;
        }

        void ForgetBot(std::uint64_t botGuid)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            auto found = _byBot.find(botGuid);
            if (found != _byBot.end())
            {
                _size -= found->second.size();
                _byBot.erase(found);
            }
            for (std::size_t i = 0; i < _roundRobin.size();)
            {
                if (_roundRobin[i] == botGuid)
                    RemoveRoundRobinAt(i);
                else
                    ++i;
            }
        }

        void Clear()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _byBot.clear();
            _roundRobin.clear();
            _roundRobinCursor = 0;
            _size = 0;
        }

        std::size_t Size() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            return _size;
        }
        std::size_t Capacity() const { return _capacity; }
        std::size_t PerBotCapacity() const { return _perBotCapacity; }
        MemoryQueueMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            return _metrics;
        }

    private:
        static std::uint32_t SaturatingAdd(std::uint32_t a, std::uint32_t b)
        {
            std::uint64_t const sum = std::uint64_t(a) + std::uint64_t(b);
            return static_cast<std::uint32_t>(std::min<std::uint64_t>(sum, std::numeric_limits<std::uint32_t>::max()));
        }

        bool EvictOldestLow(std::uint64_t onlyBotGuid = 0)
        {
            std::uint64_t oldestAt = UINT64_MAX;
            std::uint64_t oldestBot = 0;
            for (auto const& [guid, events] : _byBot)
            {
                if (onlyBotGuid && guid != onlyBotGuid)
                    continue;
                for (MemoryEvent const& event : events)
                {
                    if (event.importance == MemoryImportance::Low && event.occurredAtMs < oldestAt)
                    {
                        oldestAt = event.occurredAtMs;
                        oldestBot = guid;
                    }
                }
            }
            if (!oldestBot)
                return false;

            auto found = _byBot.find(oldestBot);
            auto event = std::find_if(found->second.begin(), found->second.end(),
                [oldestAt](MemoryEvent const& item)
                {
                    return item.importance == MemoryImportance::Low && item.occurredAtMs == oldestAt;
                });
            if (event == found->second.end())
                return false;
            found->second.erase(event);
            --_size;
            if (found->second.empty())
            {
                _byBot.erase(found);
                for (std::size_t i = 0; i < _roundRobin.size();)
                {
                    if (_roundRobin[i] == oldestBot)
                        RemoveRoundRobinAt(i);
                    else
                        ++i;
                }
            }
            return true;
        }

        void RemoveRoundRobinAt(std::size_t index)
        {
            if (index >= _roundRobin.size())
                return;
            _roundRobin.erase(_roundRobin.begin() + static_cast<std::ptrdiff_t>(index));
            if (_roundRobin.empty())
                _roundRobinCursor = 0;
            else if (index < _roundRobinCursor && _roundRobinCursor > 0)
                --_roundRobinCursor;
            else if (_roundRobinCursor >= _roundRobin.size())
                _roundRobinCursor = 0;
        }

        mutable std::mutex _mutex;
        std::size_t _capacity;
        std::size_t _perBotCapacity;
        std::size_t _size = 0;
        std::unordered_map<std::uint64_t, std::deque<MemoryEvent>> _byBot;
        std::vector<std::uint64_t> _roundRobin;
        std::size_t _roundRobinCursor = 0;
        MemoryQueueMetrics _metrics;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MEMORY_EVENT_QUEUE_H
