#ifndef COA_PLAYERBOTS_HUMANLIKE_BEHAVIOR_CONTEXT_H
#define COA_PLAYERBOTS_HUMANLIKE_BEHAVIOR_CONTEXT_H

#include <cstdint>

namespace HumanLike
{
    // Immutable, pointer-free snapshot. Never store Player/Unit/Map/Group pointers here:
    // this value may later be copied into bounded async analytics/model requests.
    struct BehaviorContext
    {
        std::uint8_t level = 1;
        std::uint8_t healthPct = 100;
        std::uint8_t primaryResourcePct = 100;
        std::uint8_t nearbyPlayerCount = 0;
        std::uint8_t groupSize = 1;
        bool inCombat = false;
        bool inGroup = false;
        bool inBattleground = false;
        bool inDungeon = false;
        bool isBossEncounter = false;
        bool hasActiveTask = false;
        bool hasSocialOpportunity = false;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_BEHAVIOR_CONTEXT_H
