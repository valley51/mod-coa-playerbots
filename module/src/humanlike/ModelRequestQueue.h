#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_REQUEST_QUEUE_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_REQUEST_QUEUE_H

#include "humanlike/ModelProvider.h"
#include "humanlike/ModelResultValidator.h"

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
    enum class ModelEnqueueResult : std::uint8_t
    {
        Queued,
        Coalesced,
        Invalid,
        QueueFull
    };

    struct ModelQueueMetrics
    {
        std::uint64_t queued = 0;
        std::uint64_t coalesced = 0;
        std::uint64_t rejectedInvalid = 0;
        std::uint64_t rejectedFull = 0;
        std::uint64_t expired = 0;
        std::uint64_t cancelled = 0;
        std::uint64_t cacheHits = 0;
        std::uint64_t providerFailures = 0;
        std::uint64_t circuitOpens = 0;
        std::size_t depth = 0;
        std::size_t maxDepth = 0;
    };

    class ModelRequestQueue
    {
        struct RequestKey
        {
            std::uint64_t botGuid = 0;
            std::uint64_t contextKey = 0;
            ModelTask task = ModelTask::DialogueCandidate;
            ModelLocale locale = ModelLocale::EnUS;

            bool operator==(RequestKey const& other) const
            {
                return botGuid == other.botGuid && contextKey == other.contextKey &&
                    task == other.task && locale == other.locale;
            }
        };

        struct RequestKeyHash
        {
            std::size_t operator()(RequestKey const& key) const
            {
                std::uint64_t value = key.botGuid ^ (key.contextKey * 0x9e3779b97f4a7c15ULL);
                value ^= (std::uint64_t(key.task) << 53) ^ (std::uint64_t(key.locale) << 59);
                value ^= value >> 30;
                value *= 0xbf58476d1ce4e5b9ULL;
                value ^= value >> 27;
                return static_cast<std::size_t>(value ^ (value >> 31));
            }
        };

        struct CacheKey
        {
            std::uint64_t botGuid = 0;
            std::uint64_t contextKey = 0;
            ModelTask task = ModelTask::DialogueCandidate;
            ModelLocale locale = ModelLocale::EnUS;

            bool operator==(CacheKey const& other) const
            {
                return botGuid == other.botGuid && contextKey == other.contextKey &&
                    task == other.task && locale == other.locale;
            }
        };

        struct CacheKeyHash
        {
            std::size_t operator()(CacheKey const& key) const
            {
                std::uint64_t value = key.botGuid ^
                    (key.contextKey * 0x9e3779b97f4a7c15ULL) ^
                    (std::uint64_t(key.task) << 53) ^ (std::uint64_t(key.locale) << 59);
                value ^= value >> 30;
                value *= 0xbf58476d1ce4e5b9ULL;
                value ^= value >> 27;
                return static_cast<std::size_t>(value ^ (value >> 31));
            }
        };

        struct CacheEntry
        {
            ModelResult result;
            std::uint64_t expiresAtMs = 0;
        };

        struct InFlightRequest
        {
            RequestKey key;
            std::uint64_t botGuid = 0;
            ModelCancellation cancellation;
        };

    public:
        explicit ModelRequestQueue(
            std::size_t capacity = 1024,
            std::size_t cacheCapacity = 2048,
            std::uint8_t failureThreshold = 3,
            std::uint64_t circuitCooldownMs = 30000)
            : _capacity(std::max<std::size_t>(1, capacity)),
              _cacheCapacity(std::max<std::size_t>(1, cacheCapacity)),
              _failureThreshold(std::max<std::uint8_t>(1, failureThreshold)),
              _circuitCooldownMs(std::max<std::uint64_t>(1000, circuitCooldownMs))
        {
        }

        ModelEnqueueResult Enqueue(ModelRequest request, std::uint64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!request.botGuid || !request.deadlineAtMs || request.deadlineAtMs <= nowMs ||
                request.contextJson.size() > MAX_CONTEXT_BYTES ||
                request.maxResponseBytes == 0 || request.maxResponseBytes > MAX_RESPONSE_BYTES ||
                request.deadlineAtMs - nowMs > MAX_REQUEST_LIFETIME_MS ||
                !IsValidTask(request.task) || !IsValidLocale(request.locale) ||
                !IsValidPriority(request.priority))
            {
                ++_metrics.rejectedInvalid;
                return ModelEnqueueResult::Invalid;
            }

            RequestKey const key{request.botGuid, request.contextKey, request.task, request.locale};
            auto existing = _dedupe.find(key);
            if (existing != _dedupe.end())
            {
                for (ModelRequest& queued : _queue)
                {
                    if (queued.requestId == existing->second)
                    {
                        queued.deadlineAtMs = std::max(queued.deadlineAtMs, request.deadlineAtMs);
                        queued.priority = std::max(queued.priority, request.priority);
                        ++_metrics.coalesced;
                        return ModelEnqueueResult::Coalesced;
                    }
                }
                if (_inFlight.find(existing->second) != _inFlight.end())
                {
                    ++_metrics.coalesced;
                    return ModelEnqueueResult::Coalesced;
                }
                _dedupe.erase(existing);
            }

            if (_queue.size() >= _capacity)
            {
                ++_metrics.rejectedFull;
                return ModelEnqueueResult::QueueFull;
            }

            request.requestId = ++_nextRequestId;
            request.createdAtMs = nowMs;
            _dedupe.emplace(key, request.requestId);
            _queue.push_back(std::move(request));
            ++_metrics.queued;
            _metrics.depth = _queue.size();
            _metrics.maxDepth = std::max(_metrics.maxDepth, _queue.size());
            return ModelEnqueueResult::Queued;
        }

        bool TakeNext(std::uint64_t nowMs, ModelRequest& out)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto it = _queue.begin(); it != _queue.end();)
            {
                if (it->cancellation.IsCancelled())
                {
                    EraseDedupe(*it);
                    it = _queue.erase(it);
                    ++_metrics.cancelled;
                    continue;
                }
                if (it->deadlineAtMs <= nowMs)
                {
                    EraseDedupe(*it);
                    it = _queue.erase(it);
                    ++_metrics.expired;
                    continue;
                }
                ++it;
            }

            if (_queue.empty())
            {
                _metrics.depth = 0;
                return false;
            }
            // Reserve the single half-open probe only when a worker is about to take work,
            // never when a producer merely enqueues a request.
            if (!ProviderAllowedLocked(nowMs))
            {
                _metrics.depth = _queue.size();
                return false;
            }

            auto selected = std::max_element(_queue.begin(), _queue.end(),
                [](ModelRequest const& a, ModelRequest const& b)
                {
                    if (a.priority != b.priority)
                        return a.priority < b.priority;
                    return a.createdAtMs > b.createdAtMs;
                });

            out = std::move(*selected);
            RequestKey const key{out.botGuid, out.contextKey, out.task, out.locale};
            _inFlight.emplace(out.requestId, InFlightRequest{key, out.botGuid, out.cancellation});
            _queue.erase(selected);
            _metrics.depth = _queue.size();
            return true;
        }

        bool Cancel(std::uint64_t requestId)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto it = _queue.begin(); it != _queue.end(); ++it)
            {
                if (it->requestId != requestId)
                    continue;
                it->cancellation.Cancel();
                EraseDedupe(*it);
                _queue.erase(it);
                ++_metrics.cancelled;
                _metrics.depth = _queue.size();
                return true;
            }

            auto active = _inFlight.find(requestId);
            if (active == _inFlight.end())
                return false;
            active->second.cancellation.Cancel();
            EraseDedupe(active->second.key, requestId);
            _inFlight.erase(active);
            ++_metrics.cancelled;
            return true;
        }

        // Called by the worker after success, timeout, provider failure or validation rejection.
        void Complete(std::uint64_t requestId)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            auto active = _inFlight.find(requestId);
            if (active == _inFlight.end())
                return;
            EraseDedupe(active->second.key, requestId);
            _inFlight.erase(active);
        }

        std::size_t CancelAll()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            std::size_t cancelled = _queue.size() + _inFlight.size();
            for (ModelRequest& request : _queue)
                request.cancellation.Cancel();
            for (auto& [requestId, active] : _inFlight)
            {
                (void)requestId;
                active.cancellation.Cancel();
            }
            _queue.clear();
            _inFlight.clear();
            _dedupe.clear();
            _metrics.cancelled += cancelled;
            _metrics.depth = 0;
            return cancelled;
        }

        std::size_t CancelBot(std::uint64_t botGuid)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            std::size_t cancelled = 0;
            for (auto it = _queue.begin(); it != _queue.end();)
            {
                if (it->botGuid != botGuid)
                {
                    ++it;
                    continue;
                }
                it->cancellation.Cancel();
                EraseDedupe(*it);
                it = _queue.erase(it);
                ++cancelled;
            }
            for (auto it = _inFlight.begin(); it != _inFlight.end();)
            {
                if (it->second.botGuid != botGuid)
                {
                    ++it;
                    continue;
                }
                it->second.cancellation.Cancel();
                EraseDedupe(it->second.key, it->first);
                it = _inFlight.erase(it);
                ++cancelled;
            }
            _metrics.cancelled += cancelled;
            _metrics.depth = _queue.size();
            return cancelled;
        }

        bool CacheGet(std::uint64_t botGuid, ModelTask task, ModelLocale locale,
            std::uint64_t contextKey, std::uint64_t nowMs, ModelResult& out)
        {
            if (!botGuid)
                return false;
            std::lock_guard<std::mutex> lock(_mutex);
            CacheKey const key{botGuid, contextKey, task, locale};
            auto found = _cache.find(key);
            if (found == _cache.end())
                return false;
            if (found->second.expiresAtMs <= nowMs)
            {
                _cache.erase(found);
                EraseCacheOrder(key);
                return false;
            }
            out = found->second.result;
            ++_metrics.cacheHits;
            return true;
        }

        bool CachePutForContext(ModelRequest const& request, ModelResult result,
            std::uint64_t nowMs, std::uint64_t ttlMs)
        {
            if (!request.botGuid || !ttlMs || ttlMs > MAX_CACHE_TTL_MS ||
                !ValidateModelResult(request, result, nowMs))
                return false;
            std::lock_guard<std::mutex> lock(_mutex);
            CacheKey const key{request.botGuid, request.contextKey, request.task, request.locale};
            PutCacheLocked(key, std::move(result), nowMs, ttlMs);
            return true;
        }

        // Informational check only. TakeNext() reserves the single half-open probe.
        bool ProviderAllowed(std::uint64_t nowMs) const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!_circuitOpenUntilMs)
                return true;
            return nowMs >= _circuitOpenUntilMs && !_halfOpenProbeInFlight;
        }

        void ReportProviderSuccess()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _consecutiveFailures = 0;
            _circuitOpenUntilMs = 0;
            _halfOpenProbeInFlight = false;
        }

        void ReportProviderFailure(std::uint64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            ++_metrics.providerFailures;
            if (_consecutiveFailures < UINT8_MAX)
                ++_consecutiveFailures;
            if (_consecutiveFailures >= _failureThreshold)
            {
                _circuitOpenUntilMs = nowMs + _circuitCooldownMs;
                _halfOpenProbeInFlight = false;
                ++_metrics.circuitOpens;
            }
        }

        ModelQueueMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            ModelQueueMetrics result = _metrics;
            result.depth = _queue.size();
            return result;
        }

        std::size_t Capacity() const { return _capacity; }
        std::size_t CacheCapacity() const { return _cacheCapacity; }

    private:
        static constexpr std::size_t MAX_CONTEXT_BYTES = 4096;
        static constexpr std::uint16_t MAX_RESPONSE_BYTES = 2048;
        static constexpr std::uint64_t MAX_REQUEST_LIFETIME_MS = 120000;
        static constexpr std::uint64_t MAX_CACHE_TTL_MS = 60ULL * 60ULL * 1000ULL;

        static bool IsValidTask(ModelTask task)
        {
            return task <= ModelTask::OutcomeSummary;
        }

        static bool IsValidLocale(ModelLocale locale)
        {
            return locale <= ModelLocale::KoKR;
        }

        static bool IsValidPriority(ModelPriority priority)
        {
            return priority <= ModelPriority::Interactive;
        }

        bool ProviderAllowedLocked(std::uint64_t nowMs)
        {
            if (!_circuitOpenUntilMs)
                return true;
            if (nowMs < _circuitOpenUntilMs)
                return false;
            if (_halfOpenProbeInFlight)
                return false;
            _halfOpenProbeInFlight = true;
            return true;
        }

        void EraseDedupe(RequestKey const& key, std::uint64_t requestId)
        {
            auto found = _dedupe.find(key);
            if (found != _dedupe.end() && found->second == requestId)
                _dedupe.erase(found);
        }

        void EraseDedupe(ModelRequest const& request)
        {
            RequestKey const key{request.botGuid, request.contextKey, request.task, request.locale};
            EraseDedupe(key, request.requestId);
        }

        void EraseCacheOrder(CacheKey const& key)
        {
            _cacheOrder.erase(std::remove(_cacheOrder.begin(), _cacheOrder.end(), key), _cacheOrder.end());
        }

        void PutCacheLocked(CacheKey const& key, ModelResult result,
            std::uint64_t nowMs, std::uint64_t ttlMs)
        {
            auto existing = _cache.find(key);
            if (existing != _cache.end())
            {
                _cache.erase(existing);
                EraseCacheOrder(key);
            }

            while (_cache.size() >= _cacheCapacity && !_cacheOrder.empty())
            {
                CacheKey const oldest = _cacheOrder.front();
                _cacheOrder.pop_front();
                _cache.erase(oldest);
            }

            std::uint64_t const ttlExpiry =
                nowMs > UINT64_MAX - ttlMs ? UINT64_MAX : nowMs + ttlMs;
            std::uint64_t const expiry = std::min(result.expiresAtMs, ttlExpiry);
            result.expiresAtMs = expiry;
            _cache.emplace(key, CacheEntry{std::move(result), expiry});
            _cacheOrder.push_back(key);
        }

        const std::size_t _capacity;
        const std::size_t _cacheCapacity;
        const std::uint8_t _failureThreshold;
        const std::uint64_t _circuitCooldownMs;
        mutable std::mutex _mutex;
        std::deque<ModelRequest> _queue;
        std::unordered_map<RequestKey, std::uint64_t, RequestKeyHash> _dedupe;
        std::unordered_map<std::uint64_t, InFlightRequest> _inFlight;
        std::unordered_map<CacheKey, CacheEntry, CacheKeyHash> _cache;
        std::deque<CacheKey> _cacheOrder;
        std::uint64_t _nextRequestId = 0;
        std::uint8_t _consecutiveFailures = 0;
        std::uint64_t _circuitOpenUntilMs = 0;
        bool _halfOpenProbeInFlight = false;
        ModelQueueMetrics _metrics;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_REQUEST_QUEUE_H
