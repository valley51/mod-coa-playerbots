#include "humanlike/ModelProvider.h"
#include "humanlike/ModelRequestQueue.h"
#include "humanlike/ModelResultValidator.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

namespace
{
    class FakeModelProvider final : public HumanLike::IModelProvider
    {
    public:
        HumanLike::ModelProviderStatus nextStatus = HumanLike::ModelProviderStatus::Success;

        HumanLike::ModelProviderStatus Generate(
            HumanLike::ModelRequest const& request,
            HumanLike::ModelResult& result) override
        {
            if (request.cancellation.IsCancelled())
                return HumanLike::ModelProviderStatus::Cancelled;
            if (nextStatus != HumanLike::ModelProviderStatus::Success)
                return nextStatus;
            result.requestId = request.requestId;
            result.task = request.task;
            result.locale = request.locale;
            result.generatedAtMs = request.createdAtMs;
            result.expiresAtMs = request.deadlineAtMs;
            result.confidence = 90;
            result.text = "A trusted provider returned an advisory line.";
            return HumanLike::ModelProviderStatus::Success;
        }

        char const* Name() const override { return "fake"; }
    };

    HumanLike::ModelRequest MakeRequest(
        std::uint64_t botGuid,
        std::uint64_t contextKey,
        HumanLike::ModelTask task = HumanLike::ModelTask::DialogueCandidate,
        HumanLike::ModelPriority priority = HumanLike::ModelPriority::Normal,
        std::uint64_t deadline = 10000)
    {
        HumanLike::ModelRequest request;
        request.botGuid = botGuid;
        request.contextKey = contextKey;
        request.task = task;
        request.priority = priority;
        request.deadlineAtMs = deadline;
        request.contextJson = R"({"zone":12,"role":"healer","recent_event":"helped"})";
        request.maxResponseBytes = 240;
        return request;
    }

    HumanLike::ModelResult MakeResult(HumanLike::ModelRequest const& request)
    {
        HumanLike::ModelResult result;
        result.requestId = request.requestId;
        result.task = request.task;
        result.locale = request.locale;
        result.generatedAtMs = request.createdAtMs;
        result.expiresAtMs = 9000;
        result.confidence = 80;
        result.text = "I remember you helped me in the dungeon.";
        return result;
    }
}

int main()
{
    using namespace HumanLike;

    // Bounded queue, duplicate coalescing, priority order and cancellation.
    ModelRequestQueue queue(2, 2, 2, 3000);
    ModelRequest low = MakeRequest(100, 1, ModelTask::DialogueCandidate, ModelPriority::Background);
    assert(queue.Enqueue(low, 100) == ModelEnqueueResult::Queued);
    ModelRequest duplicate = MakeRequest(100, 1, ModelTask::DialogueCandidate, ModelPriority::Interactive);
    assert(queue.Enqueue(duplicate, 110) == ModelEnqueueResult::Coalesced);
    assert(queue.Metrics().depth == 1);

    ModelRequest other = MakeRequest(200, 2, ModelTask::PersonaSummary);
    assert(queue.Enqueue(other, 120) == ModelEnqueueResult::Queued);
    ModelRequest full = MakeRequest(300, 3);
    assert(queue.Enqueue(full, 130) == ModelEnqueueResult::QueueFull);

    ModelRequest taken;
    assert(queue.TakeNext(140, taken));
    assert(taken.botGuid == 100);
    assert(taken.priority == ModelPriority::Interactive);
    assert(taken.requestId != 0);
    ModelRequest inFlightDuplicate = MakeRequest(100, 1);
    assert(queue.Enqueue(inFlightDuplicate, 141) == ModelEnqueueResult::Coalesced);

    FakeModelProvider provider;
    ModelResult providerResult;
    assert(provider.Generate(taken, providerResult) == ModelProviderStatus::Success);
    assert(ValidateModelResult(taken, providerResult, 200));

    // Strict result validation: request/task/locale, expiry, lifetime, text, markup and confidence.
    ModelResult good = MakeResult(taken);
    assert(ValidateModelResult(taken, good, 200));

    ModelResult mismatch = good;
    mismatch.requestId += 1;
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::RequestMismatch);

    mismatch = good;
    mismatch.task = ModelTask::OutcomeSummary;
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::TaskMismatch);

    mismatch = good;
    mismatch.locale = ModelLocale::ZhCN;
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::LocaleMismatch);

    mismatch = good;
    mismatch.expiresAtMs = 200;
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::Expired);

    mismatch = good;
    mismatch.expiresAtMs = taken.deadlineAtMs + 1;
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::InvalidLifetime);

    mismatch = good;
    mismatch.text = std::string(241, 'x');
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::TextTooLong);

    mismatch = good;
    mismatch.text = "bad\nline";
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::InvalidControlCharacter);

    mismatch = good;
    mismatch.text = "<script>run</script>";
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::MarkupNotAllowed);

    mismatch = good;
    mismatch.confidence = 101;
    assert(ValidateModelResult(taken, mismatch, 200).error == ModelValidationError::InvalidConfidence);

    // A result from a cancelled bot/request must not be accepted.
    assert(queue.Cancel(taken.requestId)); // cancellation reaches an already-running provider token
    assert(taken.cancellation.IsCancelled());
    assert(provider.Generate(taken, providerResult) == ModelProviderStatus::Cancelled);
    assert(ValidateModelResult(taken, good, 200).error == ModelValidationError::Expired);
    ModelRequest discarded;
    assert(queue.TakeNext(200, discarded));
    assert(discarded.botGuid == 200);

    // Cache key includes context/task/locale; TTL is bounded by result expiry.
    ModelRequest cacheRequest = MakeRequest(400, 444);
    assert(queue.Enqueue(cacheRequest, 300) == ModelEnqueueResult::Queued);
    ModelRequest cacheTaken;
    assert(queue.TakeNext(301, cacheTaken));
    ModelResult cacheResult = MakeResult(cacheTaken);
    cacheResult.expiresAtMs = 1200;
    assert(cacheTaken.requestId != 0);
    assert(cacheTaken.createdAtMs == 300);
    assert(cacheResult.generatedAtMs == 300);
    assert(ValidateModelResult(cacheTaken, cacheResult, 400));
    assert(queue.CachePutForContext(cacheTaken, cacheResult, 400, 500));
    queue.Complete(cacheTaken.requestId);
    ModelResult cached;
    assert(queue.CacheGet(cacheTaken.botGuid, cacheTaken.task, cacheTaken.locale, 444, 500, cached));
    assert(cached.text == cacheResult.text);
    assert(!queue.CacheGet(cacheTaken.botGuid, cacheTaken.task, cacheTaken.locale, 444, 1000, cached));

    // Cache keys are bot-scoped, and invalid provider output can never enter the cache.
    assert(!queue.CacheGet(9999, cacheTaken.task, cacheTaken.locale, 444, 500, cached));
    ModelResult invalidCache = cacheResult;
    invalidCache.text = "<unsafe>";
    assert(!queue.CachePutForContext(cacheTaken, invalidCache, 500, 100));

    // Expired and cancelled requests are discarded before dispatch.
    ModelRequest expired = MakeRequest(500, 5, ModelTask::DialogueCandidate, ModelPriority::Normal, 600);
    assert(queue.Enqueue(expired, 500) == ModelEnqueueResult::Queued);
    assert(!queue.TakeNext(600, taken));
    assert(queue.Metrics().expired == 1);

    ModelRequest cancelA = MakeRequest(600, 6);
    ModelRequest cancelB = MakeRequest(600, 7);
    assert(queue.Enqueue(cancelA, 700) == ModelEnqueueResult::Queued);
    assert(queue.Enqueue(cancelB, 700) == ModelEnqueueResult::Queued);
    assert(queue.CancelBot(600) == 2);
    assert(!queue.TakeNext(701, taken));
    ModelRequest inFlightCancel = MakeRequest(601, 61);
    assert(queue.Enqueue(inFlightCancel, 702) == ModelEnqueueResult::Queued);
    ModelRequest inFlightTaken;
    assert(queue.TakeNext(703, inFlightTaken));
    assert(queue.CancelBot(601) == 1);
    assert(inFlightTaken.cancellation.IsCancelled());
    assert(queue.Metrics().cancelled == 4);

    // Circuit breaker opens after repeated provider failures and allows one half-open probe.
    ModelRequestQueue circuit(8, 8, 2, 3000);
    assert(circuit.ProviderAllowed(100));
    circuit.ReportProviderFailure(100);
    assert(circuit.ProviderAllowed(101));
    circuit.ReportProviderFailure(101);
    assert(!circuit.ProviderAllowed(102));

    ModelRequest circuitRequest = MakeRequest(700, 70);
    assert(circuit.Enqueue(circuitRequest, 103) == ModelEnqueueResult::Queued);
    assert(!circuit.TakeNext(2000, taken));
    assert(circuit.TakeNext(3101, taken)); // one half-open probe
    ModelRequest secondProbe = MakeRequest(701, 71);
    assert(circuit.Enqueue(secondProbe, 3102) == ModelEnqueueResult::Queued);
    assert(!circuit.TakeNext(3102, cacheTaken)); // no concurrent half-open probe
    circuit.ReportProviderSuccess();
    circuit.Complete(taken.requestId);
    assert(circuit.ProviderAllowed(3103));
    assert(circuit.TakeNext(3104, cacheTaken));
    circuit.Complete(cacheTaken.requestId);

    FakeModelProvider failingProvider;
    failingProvider.nextStatus = ModelProviderStatus::Timeout;
    assert(failingProvider.Generate(cacheTaken, providerResult) == ModelProviderStatus::Timeout);
    failingProvider.nextStatus = ModelProviderStatus::Unavailable;
    assert(failingProvider.Generate(cacheTaken, providerResult) == ModelProviderStatus::Unavailable);

    // Input bounds and task-specific response length caps.
    ModelRequest invalid = MakeRequest(0, 1);
    assert(queue.Enqueue(invalid, 800) == ModelEnqueueResult::Invalid);
    invalid = MakeRequest(800, 8);
    invalid.contextJson.assign(4097, 'x');
    assert(queue.Enqueue(invalid, 800) == ModelEnqueueResult::Invalid);
    invalid = MakeRequest(800, 8, ModelTask::DialogueCandidate, ModelPriority::Normal, 800 + 120001);
    assert(queue.Enqueue(invalid, 800) == ModelEnqueueResult::Invalid);

    std::cout << "HumanLike model contract tests passed\n";
}
