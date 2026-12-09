#include "humanlike/SocialDialogueConsumer.h"

#include <cassert>
#include <cstdint>
#include <iostream>

namespace
{
    HumanLike::ModelCompletion MakeCompletion(
        HumanLike::SocialDialogueContext const& context,
        std::uint64_t nowMs)
    {
        HumanLike::ModelRequest request;
        assert(HumanLike::BuildSocialDialogueRequest(context, request));
        HumanLike::ModelCompletion completion;
        completion.requestId = 17;
        completion.botGuid = request.botGuid;
        completion.contextKey = request.contextKey;
        completion.createdAtMs = request.createdAtMs;
        completion.deadlineAtMs = request.deadlineAtMs;
        completion.completedAtMs = nowMs;
        completion.task = request.task;
        completion.locale = request.locale;
        completion.maxResponseBytes = request.maxResponseBytes;
        completion.status = HumanLike::ModelProviderStatus::Success;
        completion.result.requestId = completion.requestId;
        completion.result.task = request.task;
        completion.result.locale = request.locale;
        completion.result.generatedAtMs = request.createdAtMs;
        completion.result.expiresAtMs = request.deadlineAtMs;
        completion.result.confidence = 80;
        completion.result.text = "Good to have you on the team.";
        return completion;
    }
}

int main()
{
    using namespace HumanLike;
    ModelAdvisoryInbox inbox(8);
    SocialDialogueConsumer consumer(30000);

    SocialDialogueContext live;
    live.botGuid = 101;
    live.counterpartyGuid = 202;
    live.nowMs = 10000;
    live.mapId = 1;
    live.zoneId = 12;
    live.botLevel = 40;
    live.sociability = 80;
    live.interaction = SocialInteractionKind::PartyFormed;
    live.counterparty = SocialCounterpartyKind::CompanionBot;
    live.locale = ModelLocale::EnUS;

    ModelCompletion completion = MakeCompletion(live, live.nowMs + 100);
    assert(inbox.Store(completion, live.nowMs + 100));
    ModelResult out;
    assert(consumer.TryConsume(inbox, live, out));
    assert(out.requestId == 17);
    assert(consumer.Metrics().consumed == 1);

    // Same pair cannot emit another line inside the cooldown.
    assert(inbox.Store(MakeCompletion(live, live.nowMs + 200), live.nowMs + 200));
    live.nowMs += 1000;
    assert(!consumer.TryConsume(inbox, live, out));
    assert(consumer.Metrics().rateLimited == 1);
    assert(inbox.Metrics().depth == 1);

    // A changed live context must not consume the previous candidate.
    SocialDialogueContext changed = live;
    changed.mapId = 2;
    changed.nowMs += 31000;
    assert(!consumer.TryConsume(inbox, changed, out));
    assert(consumer.Metrics().staleOrMissing == 1);
    // Take() prunes the expired old-context candidate instead of retaining stale text.
    assert(inbox.Metrics().depth == 0);
    assert(inbox.Metrics().droppedExpired >= 1);

    // The old candidate expires. A fresh result for the still-current context
    // can be consumed after the pair cooldown has elapsed.
    live.nowMs += 31000;
    assert(inbox.Store(MakeCompletion(live, live.nowMs + 100), live.nowMs));
    assert(consumer.TryConsume(inbox, live, out));

    // Counterparty-specific cooldowns are independent.
    SocialDialogueContext otherPair = live;
    otherPair.counterpartyGuid = 303;
    assert(inbox.Store(MakeCompletion(otherPair, live.nowMs + 100), live.nowMs));
    assert(consumer.TryConsume(inbox, otherPair, out));

    consumer.ForgetBot(101);
    assert(consumer.Metrics().trackedPairs == 0);
    consumer.Clear();

    std::cout << "HumanLike social dialogue consumer tests passed\n";
}
