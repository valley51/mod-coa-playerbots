#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_WORKER_POOL_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_WORKER_POOL_H

#include "humanlike/ModelRequestQueue.h"
#include "humanlike/ModelResultMailbox.h"
#include "humanlike/TickLatencyWindow.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace HumanLike
{
    struct ModelWorkerPoolMetrics
    {
        std::uint64_t started = 0;
        std::uint64_t stopped = 0;
        std::uint64_t completed = 0;
        std::uint64_t providerSuccess = 0;
        std::uint64_t providerFailures = 0;
        std::uint64_t invalidResults = 0;
        std::uint64_t cancelled = 0;
        std::uint64_t mailboxDrops = 0;
        std::uint64_t providerExceptions = 0;
        TickLatencySnapshot queueWaitLatency;
        TickLatencySnapshot providerLatency;
        TickLatencySnapshot endToEndLatency;
        std::size_t workerCount = 0;
        std::size_t activeWorkers = 0;
        bool running = false;
    };

    // Fixed-size worker pool. Each worker owns exactly one provider instance;
    // provider SDKs are not assumed thread-safe. No worker is created per bot.
    class ModelWorkerPool
    {
    public:
        static constexpr std::size_t MAX_WORKERS = 16;
        static constexpr std::uint32_t IDLE_WAIT_MS = 50;

        ModelWorkerPool(
            ModelRequestQueue& requests,
            ModelResultMailbox& results,
            std::vector<std::unique_ptr<IModelProvider>> providers)
            : _requests(requests), _results(results), _providers(std::move(providers))
        {
        }

        ~ModelWorkerPool()
        {
            Stop();
        }

        ModelWorkerPool(ModelWorkerPool const&) = delete;
        ModelWorkerPool& operator=(ModelWorkerPool const&) = delete;

        bool Start()
        {
            std::lock_guard<std::mutex> lifecycle(_lifecycleMutex);
            if (_started.load(std::memory_order_acquire))
                return true;
            if (_everStarted || _providers.empty() || _providers.size() > MAX_WORKERS)
                return false;

            _everStarted = true; // provider instances are moved into worker ownership; pool is one-shot.
            _stopping.store(false, std::memory_order_release);
            try
            {
                for (auto& provider : _providers)
                {
                    if (!provider)
                        throw std::invalid_argument("Model worker provider is null");
                    _threads.emplace_back(
                        [this, ownedProvider = std::move(provider)]() mutable
                        {
                            WorkerLoop(std::move(ownedProvider));
                        });
                }
            }
            catch (...)
            {
                _stopping.store(true, std::memory_order_release);
                _workAvailable.notify_all();
                for (std::thread& thread : _threads)
                    if (thread.joinable())
                        thread.join();
                _threads.clear();
                return false;
            }

            _workerCount.store(_threads.size(), std::memory_order_release);
            _started.store(true, std::memory_order_release);
            return true;
        }

        ModelEnqueueResult Submit(ModelRequest request, std::uint64_t nowMs)
        {
            if (!_started.load(std::memory_order_acquire) ||
                _stopping.load(std::memory_order_acquire))
                return ModelEnqueueResult::Invalid;

            ModelEnqueueResult const result = _requests.Enqueue(std::move(request), nowMs);
            if (result == ModelEnqueueResult::Queued)
                _workAvailable.notify_one();
            return result;
        }

        // Cancels queued and in-flight requests, then joins the fixed worker set.
        // Provider adapters MUST enforce request.deadlineAtMs and cooperate with
        // ModelCancellation; C++ cannot safely kill a thread blocked in an SDK.
        void Stop()
        {
            std::lock_guard<std::mutex> lifecycle(_lifecycleMutex);
            if (!_started.load(std::memory_order_acquire) && _threads.empty())
                return;

            _stopping.store(true, std::memory_order_release);
            _requests.CancelAll();
            _workAvailable.notify_all();

            for (std::thread& thread : _threads)
                if (thread.joinable())
                    thread.join();
            _threads.clear();
            _workerCount.store(0, std::memory_order_release);
            _started.store(false, std::memory_order_release);
        }

        bool IsRunning() const
        {
            return _started.load(std::memory_order_acquire) &&
                !_stopping.load(std::memory_order_acquire);
        }

        std::size_t WorkerCount() const { return _workerCount.load(std::memory_order_acquire); }

        ModelWorkerPoolMetrics Metrics() const
        {
            std::lock_guard<std::mutex> lock(_metricsMutex);
            ModelWorkerPoolMetrics result = _metrics;
            result.workerCount = _workerCount.load(std::memory_order_acquire);
            result.activeWorkers = _activeWorkers.load(std::memory_order_relaxed);
            result.queueWaitLatency = _queueWaitLatency.Snapshot();
            result.providerLatency = _providerLatency.Snapshot();
            result.endToEndLatency = _endToEndLatency.Snapshot();
            result.running = IsRunning();
            return result;
        }

        static std::uint64_t NowMs()
        {
            using namespace std::chrono;
            return static_cast<std::uint64_t>(
                duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
        }

    private:
        void WorkerLoop(std::unique_ptr<IModelProvider> provider)
        {
            {
                std::lock_guard<std::mutex> lock(_metricsMutex);
                ++_metrics.started;
            }

            while (!_stopping.load(std::memory_order_acquire))
            {
                ModelRequest request;
                if (!_requests.TakeNext(NowMs(), request))
                {
                    std::unique_lock<std::mutex> lock(_waitMutex);
                    _workAvailable.wait_for(lock, std::chrono::milliseconds(IDLE_WAIT_MS));
                    continue;
                }

                _activeWorkers.fetch_add(1, std::memory_order_relaxed);
                std::uint64_t const providerStartedAtMs = NowMs();
                std::uint64_t const queueWaitUs = providerStartedAtMs >= request.createdAtMs
                    ? (providerStartedAtMs - request.createdAtMs) * 1000 : 0;
                auto const providerStarted = std::chrono::steady_clock::now();
                ModelResult result;
                ModelProviderStatus status = ModelProviderStatus::InternalError;
                bool providerException = false;
                try
                {
                    status = provider->Generate(request, result);
                }
                catch (...)
                {
                    status = ModelProviderStatus::InternalError;
                    providerException = true;
                }

                auto const providerElapsedUs =
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - providerStarted).count();
                std::uint64_t const completedAt = NowMs();
                std::uint64_t const endToEndUs = completedAt >= request.createdAtMs
                    ? (completedAt - request.createdAtMs) * 1000 : 0;
                {
                    std::lock_guard<std::mutex> lock(_metricsMutex);
                    _queueWaitLatency.Add(queueWaitUs);
                    _providerLatency.Add(static_cast<std::uint64_t>(
                        std::max<std::int64_t>(0, providerElapsedUs)));
                    _endToEndLatency.Add(endToEndUs);
                }
                bool const cancelled = request.cancellation.IsCancelled() ||
                    status == ModelProviderStatus::Cancelled ||
                    _stopping.load(std::memory_order_acquire);

                if (cancelled)
                {
                    status = ModelProviderStatus::Cancelled;
                    std::lock_guard<std::mutex> lock(_metricsMutex);
                    ++_metrics.cancelled;
                }
                else if (status == ModelProviderStatus::Success)
                {
                    ModelValidationResult const validation =
                        ValidateModelResult(request, result, completedAt);
                    if (!validation)
                    {
                        status = ModelProviderStatus::InvalidRequest;
                        std::lock_guard<std::mutex> lock(_metricsMutex);
                        ++_metrics.invalidResults;
                    }
                }

                if (!cancelled)
                {
                    ModelCompletion completion;
                    completion.requestId = request.requestId;
                    completion.botGuid = request.botGuid;
                    completion.contextKey = request.contextKey;
                    completion.createdAtMs = request.createdAtMs;
                    completion.deadlineAtMs = request.deadlineAtMs;
                    completion.completedAtMs = completedAt;
                    completion.task = request.task;
                    completion.locale = request.locale;
                    completion.maxResponseBytes = request.maxResponseBytes;
                    completion.status = status;
                    completion.cancellation = request.cancellation;
                    if (status == ModelProviderStatus::Success)
                        completion.result = result;

                    bool const posted = _results.TryPost(std::move(completion));
                    {
                        std::lock_guard<std::mutex> lock(_metricsMutex);
                        if (posted)
                            ++_metrics.completed;
                        else
                            ++_metrics.mailboxDrops;
                        if (providerException)
                            ++_metrics.providerExceptions;
                    }

                    if (status == ModelProviderStatus::Success)
                    {
                        _requests.ReportProviderSuccess();
                        if (posted)
                            _requests.CachePutForContext(request, std::move(result),
                                completedAt, DEFAULT_RESULT_CACHE_TTL_MS);
                        std::lock_guard<std::mutex> lock(_metricsMutex);
                        ++_metrics.providerSuccess;
                    }
                    else if (status != ModelProviderStatus::Cancelled)
                    {
                        _requests.ReportProviderFailure(completedAt);
                        std::lock_guard<std::mutex> lock(_metricsMutex);
                        ++_metrics.providerFailures;
                    }
                }

                _requests.Complete(request.requestId);
                _activeWorkers.fetch_sub(1, std::memory_order_relaxed);
            }

            {
                std::lock_guard<std::mutex> lock(_metricsMutex);
                ++_metrics.stopped;
            }
        }

        static constexpr std::uint64_t DEFAULT_RESULT_CACHE_TTL_MS = 30000;

        ModelRequestQueue& _requests;
        ModelResultMailbox& _results;
        std::vector<std::unique_ptr<IModelProvider>> _providers;
        std::vector<std::thread> _threads;
        std::atomic_bool _stopping{false};
        std::atomic_bool _started{false};
        std::atomic_size_t _activeWorkers{0};
        std::atomic_size_t _workerCount{0};
        bool _everStarted = false;
        mutable std::mutex _lifecycleMutex;
        mutable std::mutex _metricsMutex;
        std::mutex _waitMutex;
        std::condition_variable _workAvailable;
        ModelWorkerPoolMetrics _metrics;
        TickLatencyWindow _queueWaitLatency;
        TickLatencyWindow _providerLatency;
        TickLatencyWindow _endToEndLatency;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_WORKER_POOL_H
