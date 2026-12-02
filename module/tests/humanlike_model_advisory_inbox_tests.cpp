#include "humanlike/ModelAdvisoryInbox.h"

#include <cassert>
#include <cstdint>
#include <iostream>

namespace
{
    HumanLike::ModelCompletion MakeCompletion(
        std::uint64_t bot, std::uint64_t context, std::uint64_t request,
        std::uint64_t expiry)
    {
        HumanLike::ModelCompletion value;
        value.requestId = request;
        value.botGuid = bot;
        value.contextKey = context;
        value.task = HumanLike::ModelTask::DialogueCandidate;
        value.locale = HumanLike::ModelLocale::EnUS;
        value.status = HumanLike::ModelProviderStatus::Success;
        value.maxResponseBytes = 240;
        value.result.requestId = request;
        value.result.task = value.task;
        value.result.locale = value.locale;
        value.result.expiresAtMs = expiry;
        value.result.text = "A harmless advisory suggestion.";
        return value;
    }
}

int main()
{
    using namespace HumanLike;
    ModelAdvisoryInbox inbox(2);
    ModelResult result;

    ModelCompletion first = MakeCompletion(10, 100, 1, 5000);
    assert(inbox.Store(first, 1000));
    assert(!inbox.Take(10, 101, first.task, first.locale, 1001, result));
    assert(inbox.Take(10, 100, first.task, first.locale, 1001, result));
    assert(result.requestId == 1);

    assert(inbox.Store(MakeCompletion(10, 100, 2, 5000), 1000));
    assert(inbox.Store(MakeCompletion(10, 100, 3, 5000), 1000));
    assert(inbox.Metrics().depth == 1);
    assert(inbox.Metrics().replaced == 1);
    assert(inbox.Take(10, 100, ModelTask::DialogueCandidate, ModelLocale::EnUS, 1001, result));
    assert(result.requestId == 3);

    assert(inbox.Store(MakeCompletion(20, 200, 4, 5000), 1000));
    assert(inbox.Store(MakeCompletion(21, 201, 5, 5000), 1000));
    assert(!inbox.Store(MakeCompletion(22, 202, 6, 5000), 1000));
    assert(inbox.Metrics().droppedFull == 1);
    assert(inbox.CancelBot(20) == 1);
    assert(!inbox.Take(20, 200, ModelTask::DialogueCandidate, ModelLocale::EnUS, 1001, result));

    assert(inbox.Store(MakeCompletion(30, 300, 7, 1500), 1000));
    assert(!inbox.Take(30, 300, ModelTask::DialogueCandidate, ModelLocale::EnUS, 1500, result));
    assert(inbox.Metrics().droppedExpired >= 1);

    ModelCompletion failed = MakeCompletion(40, 400, 8, 5000);
    failed.status = ModelProviderStatus::Unavailable;
    assert(!inbox.Store(failed, 1000));

    ModelCompletion cancelled = MakeCompletion(41, 410, 9, 5000);
    cancelled.cancellation.Cancel();
    assert(!inbox.Store(cancelled, 1000));

    inbox.Clear();
    assert(inbox.Metrics().depth == 0);
    std::cout << "HumanLike advisory inbox tests passed\n";
}
