#include "humanlike/MemoryLedger.h"

#include <cassert>
#include <cstdint>
#include <iostream>

ConfigMgr config;
ConfigMgr* sConfigMgr = &config;
TestCharacterDatabase CharacterDatabase;

int main()
{
    using namespace HumanLike;
    MemoryLedger& ledger = GlobalMemoryLedger();
    ledger.Initialize();

    ledger.Record(1001, MemoryEventType::TaskStarted, 77, 0, 3, MemoryImportance::Normal);
    ledger.Record(1001, MemoryEventType::TaskCompleted, 77, 0, 42, MemoryImportance::High);
    ledger.Record(1001, MemoryEventType::PlayerHelped, 0, 2002, 1, MemoryImportance::High);

    auto recent = ledger.Recent(1001);
    assert(recent.size() == 3);
    assert(recent[0].type == MemoryEventType::TaskStarted);
    assert(recent[1].type == MemoryEventType::TaskCompleted);
    assert(recent[2].type == MemoryEventType::PlayerHelped);

    // First update submits a non-blocking async transaction; the next update polls its callback.
    ledger.Update(1000);
    ledger.Update(1);

    MemorySummary summary = ledger.Summary(1001, MemoryEventType::TaskCompleted, 77);
    assert(summary.eventCount == 1);
    assert(summary.lastValue == 42);

    auto relationships = ledger.TopRelationships(1001, 8);
    assert(relationships.size() == 1);
    assert(relationships.front().key.otherGuid == 2002);
    assert(relationships.front().scores.trust == 5);
    assert(relationships.front().Tier(relationships.front().lastInteractionAtMs) == RelationshipTier::Acquaintance);

    ledger.Shutdown();
    std::cout << "HumanLike memory ledger stub integration tests passed\n";
}
