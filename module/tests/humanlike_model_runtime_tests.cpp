#include "humanlike/ModelRuntime.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
    class RuntimeFakeProvider final : public HumanLike::IModelProvider
    {
    public:
        HumanLike::ModelProviderStatus Generate(
            HumanLike::ModelRequest const& request,
            HumanLike::ModelResult& result) override
        {
            if (request.cancellation.IsCancelled())
                return HumanLike::ModelProviderStatus::Cancelled;

            result.requestId = request.requestId;
            result.task = request.task;
            result.locale = request.locale;
            result.generatedAtMs = request.createdAtMs;
            result.expiresAtMs = request.deadlineAtMs;
            result.confidence = 95;
            result.text = "Validated advisory response.";
            return HumanLike::ModelProviderStatus::Success;
        }

        char const* Name() const override { return "runtime-fake"; }
    };

    std::vector<std::unique_ptr<HumanLike::IModelProvider>> MakeProviders(std::size_t count)
    {
        std::vector<std::unique_ptr<HumanLike::IModelProvider>> providers;
        for (std::size_t i = 0; i < count; ++i)
            providers.emplace_back(std::make_unique<RuntimeFakeProvider>());
        return providers;
    }

    HumanLike::ModelRequest MakeRequest(std::uint64_t bot, std::uint64_t context, std::uint64_t now)
    {
        HumanLike::ModelRequest request;
        request.botGuid = bot;
        request.contextKey = context;
        request.task = HumanLike::ModelTask::DialogueCandidate;
        request.locale = HumanLike::ModelLocale::EnUS;
        request.priority = HumanLike::ModelPriority::Interactive;
        request.deadlineAtMs = now + 10000;
        request.maxResponseBytes = 240;
        request.contextJson = R"({"zone":1,"recent":"quest_complete"})";
        return request;
    }
}

int main()
{
    using namespace HumanLike;

    ModelRuntime disabled;
    disabled.Initialize();
    assert(!disabled.IsEnabled());
    assert(disabled.Submit(MakeRequest(1, 1, ModelWorkerPool::NowMs()),
        ModelWorkerPool::NowMs()) == ModelEnqueueResult::Invalid);
    disabled.Shutdown();

    ModelRuntime runtime;
    runtime.Initialize();

    std::thread::id const worldThread = std::this_thread::get_id();
    std::atomic<std::size_t> callbacks{0};
    std::atomic_bool callbackOnWorldThread{true};
    std::atomic_bool callbackSawValidRequest{true};

    bool const started = runtime.Start(MakeProviders(2),
        [&](ModelCompletion const& completion)
        {
            if (std::this_thread::get_id() != worldThread)
                callbackOnWorldThread.store(false, std::memory_order_relaxed);
            if (!completion.botGuid || !completion.requestId ||
                !completion.result.requestId ||
                !ValidateModelResult(
                    ModelRequest{
                        completion.requestId, completion.botGuid, completion.contextKey,
                        completion.createdAtMs, completion.deadlineAtMs, completion.task,
                        completion.locale, ModelPriority::Interactive,
                        completion.maxResponseBytes, {}, completion.cancellation
                    },
                    completion.result, ModelWorkerPool::NowMs()))
                callbackSawValidRequest.store(false, std::memory_order_relaxed);
            callbacks.fetch_add(1, std::memory_order_relaxed);
        });
    assert(started);
    assert(runtime.IsEnabled());

    std::uint64_t const now = ModelWorkerPool::NowMs();
    constexpr std::size_t REQUESTS = 100;
    for (std::uint64_t i = 1; i <= REQUESTS; ++i)
        assert(runtime.Submit(MakeRequest(i, i * 3, now), now) == ModelEnqueueResult::Queued);

    auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (callbacks.load(std::memory_order_relaxed) < REQUESTS &&
        std::chrono::steady_clock::now() < deadline)
    {
        runtime.Update(ModelWorkerPool::NowMs(), 7);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    assert(callbacks.load(std::memory_order_relaxed) == REQUESTS);
    assert(callbackOnWorldThread.load(std::memory_order_relaxed));
    assert(callbackSawValidRequest.load(std::memory_order_relaxed));
    assert(runtime.Metrics().mailbox.depth == 0);
    assert(runtime.Metrics().delivered == REQUESTS);
    assert(runtime.Metrics().handlerExceptions == 0);

    // A bot logout/map transfer cancels both queued and already-posted results.
    assert(runtime.Submit(MakeRequest(5000, 5, ModelWorkerPool::NowMs()),
        ModelWorkerPool::NowMs()) == ModelEnqueueResult::Queued);
    auto const postedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (runtime.Metrics().mailbox.depth == 0 &&
        std::chrono::steady_clock::now() < postedDeadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    assert(runtime.Metrics().mailbox.depth == 1);
    assert(runtime.CancelBot(5000) >= 1);
    assert(runtime.Update(ModelWorkerPool::NowMs(), 32) == 0);

    runtime.Shutdown();
    assert(!runtime.IsEnabled());
    assert(runtime.Metrics().mailbox.depth == 0);

    std::cout << "HumanLike model runtime world-thread dispatch tests passed\n";
}
