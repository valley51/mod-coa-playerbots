#ifndef COA_PLAYERBOTS_STARTER_RECOVERY_H
#define COA_PLAYERBOTS_STARTER_RECOVERY_H

#include "WorldTask.h"
#include <optional>

namespace StarterRecovery
{
    inline constexpr uint8 MaxLevel = 10;
    inline constexpr uint32 RouteWindowMs = 15 * 60 * 1000;
    inline constexpr uint32 DeathWindowMs = 5 * 60 * 1000;
    inline constexpr uint8 RouteLimit = 2;
    inline constexpr uint8 DeathLimit = 3;
    inline constexpr uint32 RetryMs = 30 * 1000;
    inline constexpr uint32 CooldownMs = 10 * 60 * 1000;

    inline bool IsRouteFailure(WorldTaskType task, TaskPhase phase, FailureReason reason)
    {
        if (reason != FailureReason::Timeout && reason != FailureReason::Unreachable)
            return false;
        if (task == WorldTaskType::Travel || task == WorldTaskType::QuestAccept || task == WorldTaskType::QuestTurnIn)
            return true;
        return task == WorldTaskType::QuestObjective && (phase == TaskPhase::TravelToArea || phase == TaskPhase::Approach);
    }

    inline bool IsDangerousDeath(uint8 level, uint8 creatureLevel, uint32 maxMobLevelAbove)
    {
        return level <= MaxLevel && creatureLevel > level && uint32(creatureLevel - level) > maxMobLevelAbove;
    }

    struct Failures
    {
        uint32 firstMs = 0;
        uint32 map = 0;
        uint32 zone = 0;
        uint8 count = 0;

        bool InWindow(uint32 now, uint32 mapId, uint32 zoneId, uint32 window) const
        {
            return count && map == mapId && zone == zoneId && now - firstMs <= window;
        }

        bool Reached(uint32 now, uint32 mapId, uint32 zoneId, uint32 window, uint8 limit) const
        {
            return InWindow(now, mapId, zoneId, window) && count >= limit;
        }

        void Record(uint32 now, uint32 mapId, uint32 zoneId, uint32 window, uint8 limit)
        {
            if (!InWindow(now, mapId, zoneId, window))
                *this = { now, mapId, zoneId, 0 };
            if (count < limit)
                ++count;
        }
    };

    struct Attempt
    {
        std::optional<uint32> lastMs;
        bool succeeded = false;

        bool Ready(uint32 now) const
        {
            return !lastMs || now - *lastMs >= (succeeded ? CooldownMs : RetryMs);
        }
    };
}

#endif // COA_PLAYERBOTS_STARTER_RECOVERY_H
