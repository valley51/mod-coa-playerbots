#include "humanlike/LocalModelHttpTransport.h"
#include "humanlike/LocalModelProvider.h"
#include "humanlike/ModelAdvisoryInbox.h"
#include "humanlike/ModelRuntime.h"
#include "humanlike/SocialDialogueRequest.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
    std::uint64_t NowMs()
    {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
    }
}

int main(int argc, char** argv)
{
    using namespace HumanLike;
    if (argc < 3 || argc > 4)
    {
        std::cerr << "usage: live_smoke <loopback-endpoint> <model-tag> [timeout-ms]\n";
        return 2;
    }

    std::uint32_t timeoutMs = 10000;
    if (argc == 4)
    {
        try
        {
            timeoutMs = static_cast<std::uint32_t>(std::stoul(argv[3]));
        }
        catch (...)
        {
            std::cerr << "invalid timeout-ms\n";
            return 2;
        }
    }
    if (timeoutMs < 1000 || timeoutMs > 10000)
    {
        std::cerr << "timeout-ms must be between 1000 and 10000\n";
        return 2;
    }

    // Entire test uses synthetic IDs/context; no live Player, account, or chat data.
    SocialDialogueContext context;
    context.botGuid = 101;
    context.counterpartyGuid = 202;
    context.nowMs = NowMs();
    context.mapId = 1;
    context.zoneId = 1;
    context.botLevel = 20;
    context.sociability = 75;
    context.interaction = SocialInteractionKind::Greeting;
    context.counterparty = SocialCounterpartyKind::RealPlayer;
    context.locale = ModelLocale::EnUS;

    ModelRequest request;
    if (!BuildSocialDialogueRequest(context, request, timeoutMs))
    {
        std::cerr << "failed to build synthetic social request\n";
        return 1;
    }
    std::uint64_t const contextKey = request.contextKey;

    LocalModelConfig config;
    config.enabled = true;
    config.endpoint = argv[1];
    config.model = argv[2];
    config.timeoutMs = timeoutMs;
    config.maxRequestBytes = 8192;
    config.maxResponseBytes = 4096;

    LoopbackLocalModelHttpTransport transport;
    ModelRuntime runtime;
    ModelAdvisoryInbox inbox;
    std::atomic_bool completionSeen{false};
    std::atomic_bool inboxStored{false};
    std::atomic<unsigned> completionStatus{
        static_cast<unsigned>(ModelProviderStatus::InternalError)};

    runtime.Initialize();
    std::vector<std::unique_ptr<IModelProvider>> providers;
    providers.push_back(std::make_unique<LocalModelProvider>(config, transport));
    if (!runtime.Start(std::move(providers),
        [&](ModelCompletion const& completion)
        {
            completionStatus.store(static_cast<unsigned>(completion.status),
                std::memory_order_release);
            if (completion.status == ModelProviderStatus::Success)
                inboxStored.store(inbox.Store(completion, NowMs()), std::memory_order_release);
            completionSeen.store(true, std::memory_order_release);
        }))
    {
        std::cerr << "ModelRuntime failed to start\n";
        return 1;
    }

    ModelEnqueueResult const enqueue = runtime.Submit(std::move(request), NowMs());
    if (enqueue != ModelEnqueueResult::Queued &&
        enqueue != ModelEnqueueResult::Coalesced)
    {
        runtime.Shutdown();
        std::cerr << "ModelRuntime rejected synthetic request: "
                  << static_cast<unsigned>(enqueue) << "\n";
        return 1;
    }

    ModelResult result;
    bool consumed = false;
    auto const deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(timeoutMs + 3000);
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::uint64_t const now = NowMs();
        runtime.Update(now, 32);
        if (inboxStored.load(std::memory_order_acquire))
        {
            consumed = inbox.Take(context.botGuid, contextKey,
                ModelTask::DialogueCandidate, ModelLocale::EnUS, now, result);
            if (consumed)
                break;
        }
        if (completionSeen.load(std::memory_order_acquire) &&
            !inboxStored.load(std::memory_order_acquire))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    auto const metricsDeadline = std::chrono::steady_clock::now() +
        std::chrono::seconds(1);
    ModelRuntimeMetrics runtimeMetrics;
    while (std::chrono::steady_clock::now() < metricsDeadline)
    {
        runtimeMetrics = runtime.Metrics();
        if (runtimeMetrics.workers.providerSuccess > 0 &&
            runtimeMetrics.workers.activeWorkers == 0)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ModelAdvisoryInboxMetrics const inboxMetrics = inbox.Metrics();
    runtime.Shutdown();

    if (!consumed || result.text.empty() ||
        runtimeMetrics.workers.providerSuccess != 1 ||
        runtimeMetrics.delivered != 1 ||
        inboxMetrics.stored != 1 || inboxMetrics.consumed != 1 ||
        runtimeMetrics.handlerExceptions != 0 ||
        runtimeMetrics.queue.depth != 0 || runtimeMetrics.mailbox.depth != 0)
    {
        std::cerr << "LIVE_CPP_OLLAMA_SMOKE=FAIL"
                  << " completion_seen=" << completionSeen.load()
                  << " completion_status=" << completionStatus.load()
                  << " provider_success=" << runtimeMetrics.workers.providerSuccess
                  << " provider_failures=" << runtimeMetrics.workers.providerFailures
                  << " runtime_delivered=" << runtimeMetrics.delivered
                  << " handler_exceptions=" << runtimeMetrics.handlerExceptions
                  << " queue_depth=" << runtimeMetrics.queue.depth
                  << " result_mailbox_depth=" << runtimeMetrics.mailbox.depth
                  << " inbox_stored=" << inboxMetrics.stored
                  << " inbox_consumed=" << inboxMetrics.consumed
                  << " inbox_rejected=" << inboxMetrics.rejected
                  << " inbox_dropped_full=" << inboxMetrics.droppedFull
                  << "\n";
        return 1;
    }

    std::cout << "LIVE_CPP_OLLAMA_SMOKE=PASS\n"
              << "model=" << argv[2] << "\n"
              << "provider_success=" << runtimeMetrics.workers.providerSuccess << "\n"
              << "runtime_delivered=" << runtimeMetrics.delivered << "\n"
              << "inbox_stored=" << inboxMetrics.stored << "\n"
              << "inbox_consumed=" << inboxMetrics.consumed << "\n"
              << "queue_depth=" << runtimeMetrics.queue.depth << "\n"
              << "result_mailbox_depth=" << runtimeMetrics.mailbox.depth << "\n"
              << "handler_exceptions=" << runtimeMetrics.handlerExceptions << "\n"
              << "response=" << result.text << "\n"
              << "privacy=synthetic_context_only\n";
    return 0;
}
