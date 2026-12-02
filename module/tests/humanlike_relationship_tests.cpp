#include "humanlike/RelationshipStore.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main()
{
    using namespace HumanLike;

    RelationshipScores scores;
    ApplyDelta(scores, DeltaFor(MemoryEventType::PlayerHelped, 2));
    assert(scores.affinity == 8);
    assert(scores.trust == 10);
    assert(scores.interactions == 2);
    assert(Classify(scores) == RelationshipTier::Familiar);

    ApplyDelta(scores, DeltaFor(MemoryEventType::PartyFormed, 5));
    assert(scores.affinity == 23);
    assert(scores.trust == 20);
    assert(Classify(scores) == RelationshipTier::Friend);
    assert(SocialInitiativeModifier(scores) > 0);
    assert(PartyAffinityModifier(scores) > 0);

    RelationshipScores hostile;
    hostile.conflict = 500;
    assert(SocialInitiativeModifier(hostile) == -15);
    assert(PartyAffinityModifier(hostile) == -12);

    RelationshipScores rival;
    for (int i = 0; i < 6; ++i)
        ApplyDelta(rival, DeltaFor(MemoryEventType::PvPConflict));
    assert(rival.conflict == 30);
    assert(Classify(rival) == RelationshipTier::Rival);

    RelationshipScores saturated;
    ApplyDelta(saturated, DeltaFor(MemoryEventType::PlayerHelped, 1000));
    assert(saturated.affinity == RELATIONSHIP_SCORE_MAX);
    assert(saturated.trust == RELATIONSHIP_SCORE_MAX);

    std::uint64_t decayAt = 1000;
    Decay(scores, decayAt, decayAt + RELATIONSHIP_DECAY_INTERVAL_MS * 3);
    assert(scores.affinity == 20);
    assert(scores.trust == 17);
    assert(decayAt == 1000 + RELATIONSHIP_DECAY_INTERVAL_MS * 3);

    RelationshipStore store(8, 3);
    MemoryEvent helped;
    helped.botGuid = 100;
    helped.otherGuid = 200;
    helped.type = MemoryEventType::PlayerHelped;
    helped.occurredAtMs = 100000;
    assert(store.Apply(helped));

    RelationshipRecord record;
    assert(store.Get(100, 200, record, helped.occurredAtMs));
    assert(record.scores.trust == 5);
    assert(!store.Get(200, 100, record, helped.occurredAtMs)); // directed edge; no inferred reciprocity

    MemoryEvent party = helped;
    party.type = MemoryEventType::PartyFormed;
    party.occurredAtMs += 1000;
    assert(store.Apply(party));
    auto top = store.Top(100, 5, party.occurredAtMs);
    assert(top.size() == 1);
    assert(top.front().key.otherGuid == 200);
    assert(top.front().Tier(party.occurredAtMs) == RelationshipTier::Acquaintance);

    MemoryEvent disband = party;
    disband.type = MemoryEventType::PartyDisbanded;
    disband.occurredAtMs += 1000;
    assert(store.Apply(disband));
    assert(store.Get(100, 200, record, disband.occurredAtMs));
    assert(record.scores.conflict == 0); // ordinary party ending is not treated as betrayal

    MemoryEvent pvp = helped;
    pvp.type = MemoryEventType::PvPConflict;
    pvp.otherGuid = 202;
    pvp.occurredAtMs += 1000;
    assert(store.Apply(pvp));
    assert(store.Get(100, 202, record, pvp.occurredAtMs));
    assert(record.scores.conflict == 5);
    assert(record.scores.negativeInteractions == 1);
    assert(record.Tier(pvp.occurredAtMs) == RelationshipTier::Acquaintance);

    MemoryEvent proximity = helped;
    proximity.otherGuid = 201;
    proximity.type = MemoryEventType::DungeonEntered;
    assert(!store.Apply(proximity));
    assert(!store.Get(100, 201, record, proximity.occurredAtMs));

    RelationshipStore bounded(4, 2);
    for (std::uint64_t other = 1; other <= 3; ++other)
    {
        MemoryEvent event = helped;
        event.botGuid = 500;
        event.otherGuid = other;
        event.occurredAtMs = other * 1000;
        assert(bounded.Apply(event));
    }
    auto boundedTop = bounded.Top(500, 10, 10000);
    assert(boundedTop.size() == 2);
    assert(bounded.Metrics().evicted == 1);

    auto staleTop = store.Top(100, 10,
        disband.occurredAtMs + RELATIONSHIP_DECAY_INTERVAL_MS * 10);
    assert(staleTop.empty()); // fully decayed edges no longer influence social recommendations

    std::cout << "HumanLike relationship policy/store tests passed\n";
}
