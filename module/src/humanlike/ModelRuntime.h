#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_RUNTIME_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_RUNTIME_H

#include "humanlike/ModelWorkerPool.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace HumanLike
{
    struct ModelRuntimeMetrics
    {
        ModelQueueMetrics queue;
        ModelMailboxMetrics mailbox;
        ModelWorkerPoolMetrics workers;
        std::size_t queueCapacity = 0;
        std::size_t mailboxCapacity = 0;
        std::uint64_t delivered = 0;
        std::uint64_t invalidated = 0;
        std::uint64_t handlerExceptions = 0;
        bool initialized = false;
        bool enabled = false;
    };

    // World-thread integration boundary. Workers only post DTOs; the registered
    // completion handler is invoked by Update() on the caller's (world) thread.
    class ModelRuntime
    {
    public:
        static constexpr std::size_t MAX_COMPLETIONS_PER_UPDATE = 32;

        using CompletionHandler = std::function<void(ModelCompletion const&)>;

        ModelRuntime() = default;
        ~ModelRuntime()
        {
            Shutdown();
        }

        ModelRuntime(ModelRuntime const&) = delete;
        ModelRuntime& operator=(ModelRuntime const&) = delete;

        void Initialize()
        {
            std::lock_guard<std::mutex> lock(_lifecycleMutex);
            _initialized = true;
        }

        bool Start(
            std::vector<std::unique_ptr<IModelProvider>> providers,
            CompletionHandler handler)
        {
            std::lock_guard<std::mutex> lock(_lifecycleMutex);
            if (!_initialized || _shutdown || _pool || providers.empty() || !handler)
                return false;

            auto pool = std::make_unique<ModelWorkerPool>(_requests, _results, std::move(providers));
            if (!pool->Start())
                return false;

            _handler = std::move(handler);
            _pool = std::move(pool);
            _enabled.store(true, std::memory_order_release);
            return true;
        }

        ModelEnqueueResult Submit(ModelRequest request, std::uint64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(_lifecycleMutex);
            if (!_enabled.load(std::memory_order_acquire) || !_pool || _shutdown)
                return ModelEnqueueResult::Invalid;
            return _pool->Submit(std::move(request), nowMs);
        }

        std::size_t CancelBot(std::uint64_t botGuid)
        {
            std::lock_guard<std::mutex> lock(_lifecycleMutex);
            std::size_t cancelled = _requests.CancelBot(botGuid);
            cancelled += _results.CancelBot(botGuid);
            return cancelled;
        }

        // Call only from WorldScript::OnUpdate. Both inspection and callback
        // counts are bounded; callbacks run after the mailbox lock is released.
        std::size_t Update(std::uint64_t nowMs, std::size_t maxCompletions = 32)
        {
            if (!_enabled.load(std::memory_order_acquire) || !maxCompletions)
                return 0;
            maxCompletions = std::min(maxCompletions, MAX_COMPLETIONS_PER_UPDATE);

            std::vector<ModelCompletion> completions;
            completions.reserve(maxCompletions);
            _results.Drain(maxCompletions, nowMs, completions);

            CompletionHandler handler;
            {
                std::lock_guard<std::mutex> lock(_lifecycleMutex);
                if (_shutdown || !_enabled.load(std::memory_order_acquire))
                    return 0;
                handler = _handler;
            }

            if (!handler)
                return 0;

            std::size_t delivered = 0;
            for (ModelCompletion& completion : completions)
            {
                if (completion.cancellation.IsCancelled())
                {
                    _invalidated.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }

                if (completion.status == ModelProviderStatus::Success)
                {
                    ModelRequest validationRequest;
                    validationRequest.requestId = completion.requestId;
                    validationRequest.botGuid = completion.botGuid;
                    validationRequest.contextKey = completion.contextKey;
                    validationRequest.createdAtMs = completion.createdAtMs;
                    validationRequest.deadlineAtMs = completion.deadlineAtMs;
                    validationRequest.task = completion.task;
                    validationRequest.locale = completion.locale;
                    validationRequest.maxResponseBytes = completion.maxResponseBytes;
                    validationRequest.cancellation = completion.cancellation;

                    if (!ValidateModelResult(validationRequest, completion.result, nowMs))
                    {
                        _invalidated.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                }

                // The handler must resolve botGuid again, compare contextKey to
                // the bot's current context, and re-check cancellation immediately
                // before consuming any text. Never capture a Player* in the handler.
                try
                {
                    handler(completion);
                    ++delivered;
                }
                catch (...)
                {
                    _handlerExceptions.fetch_add(1, std::memory_order_relaxed);
                }
            }
            _delivered.fetch_add(delivered, std::memory_order_relaxed);
            return delivered;
        }

        void Shutdown()
        {
            std::unique_ptr<ModelWorkerPool> pool;
            {
                std::lock_guard<std::mutex> lock(_lifecycleMutex);
                if (_shutdown)
                    return;
                _shutdown = true;
                _enabled.store(false, std::memory_order_release);
                pool = std::move(_pool);
            }

            // Stop/join providers before clearing the mailbox or destroying queues.
            if (pool)
                pool->Stop();
            _results.Clear();
            _requests.CancelAll();

            std::lock_guard<std::mutex> lock(_lifecycleMutex);
            _handler = {};
        }

        bool IsEnabled() const
        {
            return _enabled.load(std::memory_order_acquire);
        }

        ModelRuntimeMetrics Metrics() const
        {
            ModelRuntimeMetrics result;
            {
                std::lock_guard<std::mutex> lock(_lifecycleMutex);
                result.initialized = _initialized;
                result.enabled = _enabled.load(std::memory_order_acquire);
                if (_pool)
                    result.workers = _pool->Metrics();
            }
            result.queue = _requests.Metrics();
            result.mailbox = _results.Metrics();
            result.queueCapacity = _requests.Capacity();
            result.mailboxCapacity = _results.Capacity();
            result.delivered = _delivered.load(std::memory_order_relaxed);
            result.invalidated = _invalidated.load(std::memory_order_relaxed);
            result.handlerExceptions = _handlerExceptions.load(std::memory_order_relaxed);
            return result;
        }

        ModelRequestQueue& RequestsForTesting() { return _requests; }
        ModelResultMailbox& ResultsForTesting() { return _results; }

    private:
        mutable std::mutex _lifecycleMutex;
        ModelRequestQueue _requests{1024, 2048};
        ModelResultMailbox _results{2048};
        std::unique_ptr<ModelWorkerPool> _pool;
        CompletionHandler _handler;
        std::atomic_bool _enabled{false};
        std::atomic_uint64_t _delivered{0};
        std::atomic_uint64_t _invalidated{0};
        std::atomic_uint64_t _handlerExceptions{0};
        bool _initialized = false;
        bool _shutdown = false;
    };

    inline ModelRuntime& GlobalModelRuntime()
    {
        static ModelRuntime runtime;
        return runtime;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_RUNTIME_H
