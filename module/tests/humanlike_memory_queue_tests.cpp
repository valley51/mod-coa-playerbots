#include "humanlike/MemoryEventQueue.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main()
{
    using namespace HumanLike;
    MemoryEventQueue queue(5, 3);

    MemoryEvent a;
    a.botGuid = 1; a.type = MemoryEventType::BossAttempt; a.subjectId = 77;
    a.occurredAtMs = 100; a.value = 1; a.importance = MemoryImportance::High;
    assert(queue.Push(a) == MemoryPushResult::Inserted);

    MemoryEvent duplicate = a;
    duplicate.occurredAtMs = 200; duplicate.value = 2;
    assert(queue.Push(duplicate) == MemoryPushResult::Coalesced);
    assert(queue.Size() == 1);
    assert(queue.Metrics().coalesced == 1);
    auto merged = queue.Drain(1);
    assert(merged.size() == 1);
    assert(merged.front().value == 2); // payload keeps the latest value, not a sum
    assert(merged.front().occurrences == 2); // occurrence count is tracked separately
    assert(queue.Push(a) == MemoryPushResult::Inserted);

    MemoryEvent b = a;
    b.botGuid = 2; b.type = MemoryEventType::PlayerHelped; b.otherGuid = 900;
    assert(queue.Push(b) == MemoryPushResult::Inserted);
    MemoryEvent c = a;
    c.botGuid = 3; c.type = MemoryEventType::QuestCompleted; c.subjectId = 42;
    assert(queue.Push(c) == MemoryPushResult::Inserted);

    auto batch = queue.Drain(2);
    assert(batch.size() == 2);
    assert(batch[0].botGuid != batch[1].botGuid); // round-robin across bots
    assert(queue.Size() == 1);

    // Per-bot cap: low importance is dropped rather than growing unbounded.
    MemoryEvent low = a;
    low.botGuid = 4; low.importance = MemoryImportance::Low; low.subjectId = 1;
    assert(queue.Push(low) == MemoryPushResult::Inserted);
    low.subjectId = 2; assert(queue.Push(low) == MemoryPushResult::Inserted);
    low.subjectId = 3; assert(queue.Push(low) == MemoryPushResult::Inserted);
    low.subjectId = 4; assert(queue.Push(low) == MemoryPushResult::DroppedLowPriority);

    // A critical event can evict the oldest low-priority event.
    MemoryEvent critical = low;
    critical.importance = MemoryImportance::Critical;
    critical.type = MemoryEventType::Death;
    critical.subjectId = 999;
    assert(queue.Push(critical) == MemoryPushResult::Inserted);
    assert(queue.Size() <= queue.Capacity());

    // A queue containing only high/critical events refuses overflow instead of evicting them.
    MemoryEventQueue strict(2, 2);
    MemoryEvent high = a; high.botGuid = 10;
    assert(strict.Push(high) == MemoryPushResult::Inserted);
    high.botGuid = 11; assert(strict.Push(high) == MemoryPushResult::Inserted);
    high.botGuid = 12; assert(strict.Push(high) == MemoryPushResult::Full);

    // Logout removes queued events for that bot.
    queue.ForgetBot(4);
    auto remaining = queue.Drain(20);
    for (auto const& event : remaining)
        assert(event.botGuid != 4);
    assert(queue.Size() == 0);

    // Invalid GUIDs are rejected.
    MemoryEvent invalid = a; invalid.botGuid = 0;
    assert(queue.Push(invalid) == MemoryPushResult::InvalidBot);

    std::cout << "HumanLike memory event queue tests passed\n";
}
