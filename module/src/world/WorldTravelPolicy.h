#ifndef COA_PLAYERBOTS_WORLD_TRAVEL_POLICY_H
#define COA_PLAYERBOTS_WORLD_TRAVEL_POLICY_H

#include "BotMovementPrimitives.h"
#include <optional>

namespace WorldTravelPolicy
{
    inline constexpr uint32 BlockedTimeoutMs = 4000;

    inline bool ReachedWaypoint(NavStatus status, bool withinRadius)
    {
        return status == NavStatus::Arrived || (status == NavStatus::Superseded && withinRadius);
    }

    inline NavStatus CheckBlocked(NavStatus status, uint32 now, std::optional<uint32>& blockedSince)
    {
        if (status != NavStatus::Blocked)
        {
            blockedSince.reset();
            return status;
        }
        if (!blockedSince)
            blockedSince = now;
        return now - *blockedSince >= BlockedTimeoutMs ? NavStatus::Stuck : status;
    }
}

#endif // COA_PLAYERBOTS_WORLD_TRAVEL_POLICY_H
