#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_RESULT_MAILBOX_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_RESULT_MAILBOX_H

#include "humanlike/ModelProvider.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace HumanLike
{
    struct ModelCompletion
    {
        std::uint64_t requestId = 0;
        std::uint64_t botGuid = 0;
        std::uint64_t contextKey = 0;
        std::uint64_t createdAtMs = 0;
        std::uint64_t deadlineAtMs = 0;
        std::uint64_t completedAtMs = 0;
        ModelTask task = ModelTask::DialogueCandidate;
        ModelLocale locale = ModelLocale::EnUS;
        std::uint16_t maxResponseBytes = 240;
        ModelProviderStatus status = ModelProviderStatus::InternalError;
        ModelCancellation cancellation;
        ModelResult result;
    };

    struct ModelMailboxMetrics
    {
        std::uint64_t posted = 0;
        std::uint64_t drained = 0;
        std::uint64_t droppedFull = 0;
        std::uint64_t droppedExpired = 0;
        std::uint64_t cancelled = 0;
        std::size_t depth = 0;
        std::size_t maxDepth = 0;
    };

    // Bounded worker -> world handoff. Producers never retain Player/Map/Session
    // pointers. The world thread drains compact DTOs and resolves bot GUIDs again.
    class ModelResultMailbox
    {
    public:
        explicit ModelResultMailbox(std::size_t capacity = 2048)
            : _capacity(std::max<std::size_t>(1, capacity))
        {
        }

        bool TryPost(ModelCompletion completion)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (_items.size() >= _capacity)
            {
                ++_metrics.droppedFull;
                return false;
            }

            _items.push_back(std::move(completion));
            ++_metrics.posted;
            _metrics.depth = _items.size();
            _metrics.maxDepth = std::max(_metrics.maxDepth, _items.size());
            return true;
        }

        std::size_t Drain(std::size_t limit, std::uint64_t nowMs,
            std::vector<ModelCompletion>& out)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            std::size_t drained = 0;
            std::size_t inspected = 0;
            while (!_items.empty() && inspected < limit)
            {
                ++inspected;
                ModelCompletion item = std::move(_items.front());
                _items.pop_front();
                if (item.cancellation.IsCancelled())
                {
                    ++_metrics.cancelled;
                    continue;
                }

                std::uint64_t const failureExpiry =
                    item.completedAtMs > UINT64_MAX - FAILURE_RESULT_TTL_MS
                        ? UINT64_MAX : item.completedAtMs + FAILURE_RESULT_TTL_MS;
                std::uint64_t const expiry = item.status == ModelProviderStatus::Success
                    ? item.result.expiresAtMs : failureExpiry;
                if (expiry <= nowMs)
                {
                    ++_metrics.droppedExpired;
                    continue;
                }

                out.push_back(std::move(item));
                ++drained;
            }

            _metrics.drained += drained;
            _metrics.depth = _items.size();
            return drained;
        }

        std::size_t CancelBot(std::uint64_t botGuid)
        {
            if (!botGuid)
                return 0;

            std::lock_guard<std::mutex> lock(_mutex);
            std::size_t removed = 0;
            for (auto it = _items.begin(); it != _items.end();)
            {
                if (it->botGuid != botGuid)
                {
                    ++it;
                    continue;
                }
                it->cancellation.Cancel();
                it = _items.erase(it);
                ++removed;
            }
            _metrics.cancelled += removed;
            _metrics.depth = _items.size();
            return removed;
        }

        void Clear()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (ModelCompletion& item : _items)
                item.cancellation.Cancel();
            _metrics.cancelled += _items.size();
            _items.clear();
            _metrics.depth = 0;
        }

        std::size_t Size() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            return _items.size();
        }

        std::size_t Capacity() const { return _capacity; }

        ModelMailboxMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            ModelMailboxMetrics result = _metrics;
            result.depth = _items.size();
            return result;
        }

    private:
        static constexpr std::uint64_t FAILURE_RESULT_TTL_MS = 5000;

        const std::size_t _capacity;
        mutable std::mutex _mutex;
        std::deque<ModelCompletion> _items;
        ModelMailboxMetrics _metrics;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_RESULT_MAILBOX_H
