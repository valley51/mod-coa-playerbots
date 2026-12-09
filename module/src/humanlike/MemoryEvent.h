#ifndef COA_PLAYERBOTS_HUMANLIKE_MEMORY_EVENT_H
#define COA_PLAYERBOTS_HUMANLIKE_MEMORY_EVENT_H

#include <cstdint>

namespace HumanLike
{
    enum class MemoryEventType : std::uint8_t
    {
        TaskStarted,
        TaskCompleted,
        TaskFailed,
        QuestAccepted,
        QuestCompleted,
        QuestAbandoned,
        DungeonEntered,
        BossAttempt,
        BossCleared,
        EncounterStarted,
        EncounterResolved,
        PartyFormed,
        PartyDisbanded,
        PlayerHelped,
        PlayerWasHelped,
        PvPConflict,
        ResurrectionAttempted,
        Resurrected,
        TradeMilestone,
        Death,
        Retreat,
        StuckRecovery,
        DialogueInteraction
    };

    enum class MemoryImportance : std::uint8_t
    {
        Low,
        Normal,
        High,
        Critical
    };

    // Compact, pointer-free event DTO. Payload is deliberately numeric and bounded;
    // text generation and serialization happen outside event producers.
    struct MemoryEvent
    {
        std::uint64_t botGuid = 0;
        std::uint64_t otherGuid = 0;
        std::uint64_t occurredAtMs = 0;
        std::uint32_t subjectId = 0; // quest, dungeon, boss, item or encounter id
        std::uint32_t value = 0;     // result code or compact numeric context
        std::uint32_t occurrences = 1; // number of coalesced source events
        MemoryEventType type = MemoryEventType::TaskStarted;
        MemoryImportance importance = MemoryImportance::Normal;
        std::uint8_t retryCount = 0; // transient in-memory retry budget; never persisted
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MEMORY_EVENT_H
