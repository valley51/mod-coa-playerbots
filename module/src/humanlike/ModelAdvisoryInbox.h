#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_ADVISORY_INBOX_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_ADVISORY_INBOX_H

#include "humanlike/ModelResultMailbox.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

namespace HumanLike
{
    struct ModelAdvisoryInboxMetrics
    {
        std::uint64_t stored = 0;
        std::uint64_t consumed = 0;
        std::uint64_t replaced = 0;
        std::uint64_t droppedFull = 0;
        std::uint64_t droppedExpired = 0;
        std::uint64_t rejected = 0;
        std::size_t depth = 0;
    };

    // World-thread-owned advisory handoff. This is deliberately not a gameplay
    // command queue: consumers receive validated text only and must make their
    // own current-context checks before displaying or using it.
    class ModelAdvisoryInbox
    {
    public:
        explicit ModelAdvisoryInbox(std::size_t capacity = 1024)
            : _capacity(std::max<std::size_t>(1, capacity))
        {
        }

        bool Store(ModelCompletion const& completion, std::uint64_t nowMs)
        {
            if (completion.status != ModelProviderStatus::Success ||
                completion.cancellation.IsCancelled() ||
                !completion.botGuid ||
                completion.result.requestId != completion.requestId ||
                completion.result.text.empty() ||
                completion.result.expiresAtMs <= nowMs ||
                completion.result.text.size() > completion.maxResponseBytes)
            {
                std::lock_guard<std::mutex> lock(_mutex);
                ++_metrics.rejected;
                return false;
            }

            std::lock_guard<std::mutex> lock(_mutex);
            PruneExpiredLocked(nowMs);
            for (auto it = _items.begin(); it != _items.end(); ++it)
            {
                if (it->botGuid == completion.botGuid &&
                    it->contextKey == completion.contextKey &&
                    it->task == completion.task &&
                    it->locale == completion.locale)
                {
                    it->cancellation.Cancel();
                    *it = completion;
                    ++_metrics.replaced;
                    ++_metrics.stored;
                    _metrics.depth = _items.size();
                    return true;
                }
            }

            if (_items.size() >= _capacity)
            {
                ++_metrics.droppedFull;
                return false;
            }

            _items.push_back(completion);
            ++_metrics.stored;
            _metrics.depth = _items.size();
            return true;
        }

        bool Take(std::uint64_t botGuid, std::uint64_t contextKey,
            ModelTask task, ModelLocale locale, std::uint64_t nowMs,
            ModelResult& out)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            PruneExpiredLocked(nowMs);
            for (auto it = _items.begin(); it != _items.end(); ++it)
            {
                if (it->botGuid != botGuid || it->contextKey != contextKey ||
                    it->task != task || it->locale != locale ||
                    it->cancellation.IsCancelled())
                    continue;
                out = it->result;
                _items.erase(it);
                ++_metrics.consumed;
                _metrics.depth = _items.size();
                return true;
            }
            _metrics.depth = _items.size();
            return false;
        }

        std::size_t CancelBot(std::uint64_t botGuid)
        {
            if (!botGuid)
                return 0;
            std::lock_guard<std::mutex> lock(_mutex);
            std::size_t removed = 0;
            for (auto it = _items.begin(); it != _items.end();)
            {
                if (it->botGuid == botGuid)
                {
                    it->cancellation.Cancel();
                    it = _items.erase(it);
                    ++removed;
                }
                else
                    ++it;
            }
            _metrics.depth = _items.size();
            return removed;
        }

        void Clear()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (ModelCompletion& item : _items)
                item.cancellation.Cancel();
            _items.clear();
            _metrics.depth = 0;
        }

        ModelAdvisoryInboxMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            ModelAdvisoryInboxMetrics result = _metrics;
            result.depth = _items.size();
            return result;
        }

    private:
        void PruneExpiredLocked(std::uint64_t nowMs)
        {
            for (auto it = _items.begin(); it != _items.end();)
            {
                if (it->result.expiresAtMs <= nowMs ||
                    it->cancellation.IsCancelled())
                {
                    it = _items.erase(it);
                    ++_metrics.droppedExpired;
                }
                else
                    ++it;
            }
        }

        const std::size_t _capacity;
        mutable std::mutex _mutex;
        std::deque<ModelCompletion> _items;
        ModelAdvisoryInboxMetrics _metrics;
    };

    inline ModelAdvisoryInbox& GlobalModelAdvisoryInbox()
    {
        static ModelAdvisoryInbox inbox;
        return inbox;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_ADVISORY_INBOX_H
