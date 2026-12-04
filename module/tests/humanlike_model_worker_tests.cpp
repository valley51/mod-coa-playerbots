#include "humanlike/ModelWorkerPool.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace
{
    class CountingProvider final : public HumanLike::IModelProvider
    {
    public:
        CountingProvider(std::atomic<int>& active, std::atomic<int>& maxActive,
            std::uint32_t delayMs)
            : _active(active), _maxActive(maxActive), _delayMs(delayMs)
        {
        }

        HumanLike::ModelProviderStatus Generate(
            HumanLike::ModelRequest const& request,
            HumanLike::ModelResult& result) override
        {
            int const active = _active.fetch_add(1, std::memory_order_relaxed) + 1;
            int previous = _maxActive.load(std::memory_order_relaxed);
            while (active > previous &&
                !_maxActive.compare_exchange_weak(previous, active, std::memory_order_relaxed))
            {
            }

            auto finish = [this]()
            {
                _active.fetch_sub(1, std::memory_order_relaxed);
            };

            auto const end = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(_delayMs);
            while (std::chrono::steady_clock::now() < end)
            {
                if (request.cancellation.IsCancelled())
                {
                    finish();
                    return HumanLike::ModelProviderStatus::Cancelled;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }

            if (request.cancellation.IsCancelled())
            {
                finish();
                return HumanLike::ModelProviderStatus::Cancelled;
            }

            result.requestId = request.requestId;
            result.task = request.task;
            result.locale = request.locale;
            result.generatedAtMs = request.createdAtMs;
            result.expiresAtMs = request.deadlineAtMs;
            result.confidence = 90;
            result.text = "A short, validated model suggestion.";
            finish();
            return HumanLike::ModelProviderStatus::Success;
        }

        char const* Name() const override { return "counting-fake"; }

    private:
        std::atomic<int>& _active;
        std::atomic<int>& _maxActive;
        std::uint32_t _delayMs;
    };

    HumanLike::ModelRequest MakeRequest(
        std::uint64_t botGuid, std::uint64_t contextKey, std::uint64_t nowMs)
    {
        HumanLike::ModelRequest request;
        request.botGuid = botGuid;
        request.contextKey = contextKey;
        request.task = HumanLike::ModelTask::DialogueCandidate;
        request.locale = HumanLike::ModelLocale::EnUS;
        request.priority = HumanLike::ModelPriority::Normal;
        request.deadlineAtMs = nowMs + 30000;
        request.maxResponseBytes = 240;
        request.contextJson = R"({"role":"support","event":"quest_completed"})";
        return request;
    }

    std::vector<std::unique_ptr<HumanLike::IModelProvider>> MakeProviders(
        std::size_t count, std::atomic<int>& active, std::atomic<int>& maxActive,
        std::uint32_t delayMs)
    {
        std::vector<std::unique_ptr<HumanLike::IModelProvider>> providers;
        for (std::size_t i = 0; i < count; ++i)
            providers.emplace_back(std::make_unique<CountingProvider>(active, maxActive, delayMs));
        return providers;
    }
}

int main()
{
    using namespace HumanLike;

    // The mailbox is independently bounded and drains at most the requested number of
    // inspected entries, including expired entries.
    ModelResultMailbox smallMailbox(2);
    ModelCompletion expired;
    expired.botGuid = 1;
    expired.status = ModelProviderStatus::Success;
    expired.result.expiresAtMs = 100;
    assert(smallMailbox.TryPost(expired));

    ModelCompletion first;
    first.botGuid = 2;
    first.status = ModelProviderStatus::Unavailable;
    first.completedAtMs = 200;
    assert(smallMailbox.TryPost(first));

    ModelCompletion second = first;
    second.botGuid = 3;
    assert(!smallMailbox.TryPost(second));
    assert(smallMailbox.Metrics().droppedFull == 1);

    std::vector<ModelCompletion> drained;
    assert(smallMailbox.Drain(1, 300, drained) == 0);
    assert(smallMailbox.Metrics().droppedExpired == 1);
    assert(smallMailbox.Drain(1, 300, drained) == 1);
    assert(drained.size() == 1 && drained.front().botGuid == 2);

    ModelResultMailbox staleMailbox(4);
    ModelCompletion stale;
    stale.botGuid = 77;
    stale.status = ModelProviderStatus::Success;
    stale.result.expiresAtMs = 10000;
    ModelCancellation mailboxBotToken;
    stale.cancellation = mailboxBotToken;
    assert(staleMailbox.TryPost(stale));
    assert(staleMailbox.CancelBot(77) == 1);
    assert(mailboxBotToken.IsCancelled());
    std::vector<ModelCompletion> staleDrain;
    assert(staleMailbox.Drain(4, 100, staleDrain) == 0);

    ModelResultMailbox cancellationMailbox(4);
    ModelCancellation cancellationToken;
    ModelCompletion cancelled;
    cancelled.botGuid = 78;
    cancelled.status = ModelProviderStatus::Success;
    cancelled.result.expiresAtMs = 10000;
    cancelled.cancellation = cancellationToken;
    assert(cancellationMailbox.TryPost(cancelled));
    cancellationToken.Cancel();
    std::vector<ModelCompletion> cancelledDrain;
    assert(cancellationMailbox.Drain(4, 100, cancelledDrain) == 0);
    assert(cancelledDrain.empty());
    assert(cancellationMailbox.Metrics().cancelled == 1);

    // Fixed worker count handles 1,000 unique bot requests without creating one
    // thread per bot. Provider instances are isolated one-per-worker.
    constexpr std::size_t BOT_COUNT = 1000;
    constexpr std::size_t WORKER_COUNT = 4;
    std::atomic<int> active{0};
    std::atomic<int> maxActive{0};

    ModelRequestQueue requests(1024, 1024);
    ModelResultMailbox results(1024);
    ModelWorkerPool pool(requests, results,
        MakeProviders(WORKER_COUNT, active, maxActive, 1));

    assert(pool.Start());
    assert(pool.IsRunning());
    assert(pool.WorkerCount() == WORKER_COUNT);

    std::uint64_t const now = ModelWorkerPool::NowMs();
    for (std::uint64_t bot = 1; bot <= BOT_COUNT; ++bot)
    {
        ModelRequest request = MakeRequest(bot, bot * 17, now);
        assert(pool.Submit(std::move(request), now) == ModelEnqueueResult::Queued);
    }

    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (results.Size() < BOT_COUNT && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));

    assert(results.Size() == BOT_COUNT);
    assert(active.load(std::memory_order_relaxed) == 0);
    assert(maxActive.load(std::memory_order_relaxed) <= int(WORKER_COUNT));
    assert(maxActive.load(std::memory_order_relaxed) > 0);

    std::vector<ModelCompletion> completions;
    assert(results.Drain(BOT_COUNT, ModelWorkerPool::NowMs(), completions) == BOT_COUNT);
    assert(completions.size() == BOT_COUNT);
    for (ModelCompletion const& completion : completions)
    {
        assert(completion.status == ModelProviderStatus::Success);
        assert(completion.botGuid != 0);
        assert(completion.result.requestId != 0);
    }

    ModelWorkerPoolMetrics const beforeStop = pool.Metrics();
    assert(beforeStop.providerSuccess == BOT_COUNT);
    assert(beforeStop.completed == BOT_COUNT);
    assert(beforeStop.activeWorkers == 0);
    assert(beforeStop.queueWaitLatency.samples == BOT_COUNT);
    assert(beforeStop.providerLatency.samples == BOT_COUNT);
    assert(beforeStop.endToEndLatency.samples == BOT_COUNT);
    assert(beforeStop.providerLatency.p95Us >= 500);
    assert(beforeStop.endToEndLatency.p95Us >= beforeStop.providerLatency.p50Us);

    pool.Stop();
    assert(!pool.IsRunning());
    assert(pool.WorkerCount() == 0);
    ModelWorkerPoolMetrics const afterStop = pool.Metrics();
    assert(afterStop.started == WORKER_COUNT);
    assert(afterStop.stopped == WORKER_COUNT);

    // In-flight cancellation propagates to the provider token and suppresses stale results.
    std::atomic<int> cancelActive{0};
    std::atomic<int> cancelMax{0};
    ModelRequestQueue cancelRequests(8, 8);
    ModelResultMailbox cancelResults(8);
    ModelWorkerPool cancelPool(cancelRequests, cancelResults,
        MakeProviders(1, cancelActive, cancelMax, 100));

    assert(cancelPool.Start());
    std::uint64_t const cancelNow = ModelWorkerPool::NowMs();
    assert(cancelPool.Submit(MakeRequest(9001, 1, cancelNow), cancelNow) == ModelEnqueueResult::Queued);

    auto const activeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (cancelActive.load(std::memory_order_relaxed) == 0 &&
        std::chrono::steady_clock::now() < activeDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    assert(cancelActive.load(std::memory_order_relaxed) == 1);
    assert(cancelRequests.CancelBot(9001) == 1);

    auto const cancelDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (cancelActive.load(std::memory_order_relaxed) != 0 &&
        std::chrono::steady_clock::now() < cancelDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    assert(cancelActive.load(std::memory_order_relaxed) == 0);
    assert(cancelResults.Size() == 0);
    cancelPool.Stop();

    std::cout << "HumanLike model worker/mailbox tests passed\n";
}
