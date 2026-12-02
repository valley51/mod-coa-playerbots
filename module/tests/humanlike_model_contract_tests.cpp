#include "humanlike/ModelProvider.h"
#include "humanlike/ModelRequestQueue.h"
#include "humanlike/ModelResultValidator.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

namespace
{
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
        result.generatedAtMs = 100;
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
    taken.cancellation.Cancel();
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
    assert(queue.CachePutForContext(cacheTaken, cacheResult, 400, 500));
    ModelResult cached;
    assert(queue.CacheGet(cacheTaken.botGuid, cacheTaken.task, cacheTaken.locale, 444, 500, cached));
    assert(cached.text == cacheResult.text);
    assert(!queue.CacheGet(cacheTaken.botGuid, cacheTaken.task, cacheTaken.locale, 444, 1000, cached));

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
    assert(queue.Metrics().cancelled == 2);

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
    assert(circuit.ProviderAllowed(3103));

    // Input bounds and task-specific response length caps.
    ModelRequest invalid = MakeRequest(0, 1);
    assert(queue.Enqueue(invalid, 800) == ModelEnqueueResult::Invalid);
    invalid = MakeRequest(800, 8);
    invalid.contextJson.assign(4097, 'x');
    assert(queue.Enqueue(invalid, 800) == ModelEnqueueResult::Invalid);

    std::cout << "HumanLike model contract tests passed\n";
}
