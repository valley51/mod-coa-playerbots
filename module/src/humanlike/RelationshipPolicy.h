#ifndef COA_PLAYERBOTS_HUMANLIKE_RELATIONSHIP_POLICY_H
#define COA_PLAYERBOTS_HUMANLIKE_RELATIONSHIP_POLICY_H

#include "humanlike/MemoryEvent.h"

#include <algorithm>
#include <cstdint>

namespace HumanLike
{
    enum class RelationshipTier : std::uint8_t
    {
        Unknown,
        Acquaintance,
        Familiar,
        Friend,
        Trusted,
        Rival
    };

    struct RelationshipDelta
    {
        std::int32_t affinity = 0;
        std::int32_t trust = 0;
        std::int32_t conflict = 0;
        std::uint32_t interactions = 1;
        std::uint32_t positiveInteractions = 0;
        std::uint32_t negativeInteractions = 0;
    };

    struct RelationshipScores
    {
        std::int32_t affinity = 0;
        std::int32_t trust = 0;
        std::int32_t conflict = 0;
        std::uint64_t interactions = 0;
        std::uint64_t positiveInteractions = 0;
        std::uint64_t negativeInteractions = 0;
    };

    constexpr std::uint64_t RELATIONSHIP_DECAY_INTERVAL_MS = 7ULL * 24ULL * 60ULL * 60ULL * 1000ULL;
    constexpr std::int32_t RELATIONSHIP_SCORE_MAX = 100;

    inline std::int32_t ClampScore(std::int64_t value)
    {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(value, 0, RELATIONSHIP_SCORE_MAX));
    }

    inline std::uint64_t SaturatingCount(std::uint64_t current, std::uint64_t add)
    {
        return current > UINT64_MAX - add ? UINT64_MAX : current + add;
    }

    // Only confirmed social/cooperative events affect relationship scores. Encounter targeting,
    // proximity, quest overlap and a normal party ending are not evidence of friendship/conflict.
    inline RelationshipDelta DeltaFor(MemoryEventType type, std::uint32_t occurrences = 1)
    {
        RelationshipDelta delta;
        delta.interactions = std::max<std::uint32_t>(1, occurrences);
        switch (type)
        {
            case MemoryEventType::PlayerHelped:
                delta.affinity = 4;
                delta.trust = 5;
                delta.positiveInteractions = delta.interactions;
                break;
            case MemoryEventType::PlayerWasHelped:
                delta.affinity = 3;
                delta.trust = 4;
                delta.positiveInteractions = delta.interactions;
                break;
            case MemoryEventType::PartyFormed:
                delta.affinity = 3;
                delta.trust = 2;
                delta.positiveInteractions = delta.interactions;
                break;
            case MemoryEventType::ResurrectionAttempted:
                delta.affinity = 1;
                delta.trust = 1;
                delta.positiveInteractions = delta.interactions;
                break;
            case MemoryEventType::PartyDisbanded:
                // Party end reasons include successful completion and expiry. Record familiarity,
                // but do not treat an ordinary breakup as betrayal or conflict.
                delta.affinity = 1;
                break;
            case MemoryEventType::PvPConflict:
                delta.conflict = 5;
                delta.negativeInteractions = delta.interactions;
                break;
            default:
                delta.interactions = 0;
                break;
        }
        return delta;
    }

    inline void ApplyDelta(RelationshipScores& scores, RelationshipDelta const& delta)
    {
        if (!delta.interactions)
            return;
        scores.affinity = ClampScore(std::int64_t(scores.affinity) +
            std::int64_t(delta.affinity) * delta.interactions);
        scores.trust = ClampScore(std::int64_t(scores.trust) +
            std::int64_t(delta.trust) * delta.interactions);
        scores.conflict = ClampScore(std::int64_t(scores.conflict) +
            std::int64_t(delta.conflict) * delta.interactions);
        scores.interactions = SaturatingCount(scores.interactions, delta.interactions);
        scores.positiveInteractions = SaturatingCount(scores.positiveInteractions, delta.positiveInteractions);
        scores.negativeInteractions = SaturatingCount(scores.negativeInteractions, delta.negativeInteractions);
    }

    inline void Decay(RelationshipScores& scores, std::uint64_t& lastDecayAtMs, std::uint64_t nowMs)
    {
        if (!lastDecayAtMs)
            lastDecayAtMs = nowMs;
        if (nowMs <= lastDecayAtMs)
            return;

        std::uint64_t const steps = (nowMs - lastDecayAtMs) / RELATIONSHIP_DECAY_INTERVAL_MS;
        if (!steps)
            return;

        auto decayTowardZero = [steps](std::int32_t value)
        {
            if (value > 0)
                return static_cast<std::int32_t>(std::max<std::int64_t>(0, std::int64_t(value) - static_cast<std::int64_t>(steps)));
            if (value < 0)
                return static_cast<std::int32_t>(std::min<std::int64_t>(0, std::int64_t(value) + static_cast<std::int64_t>(steps)));
            return value;
        };
        scores.affinity = decayTowardZero(scores.affinity);
        scores.trust = decayTowardZero(scores.trust);
        scores.conflict = decayTowardZero(scores.conflict);
        lastDecayAtMs += steps * RELATIONSHIP_DECAY_INTERVAL_MS;
    }

    inline int SocialInitiativeModifier(RelationshipScores const& scores)
    {
        std::int64_t const value = std::int64_t(scores.affinity) + scores.trust -
            std::int64_t(scores.conflict) * 2;
        return static_cast<int>(std::clamp<std::int64_t>(value / 10, -15, 15));
    }

    inline float PartyAffinityModifier(RelationshipScores const& scores)
    {
        std::int64_t const value = std::int64_t(scores.affinity) + scores.trust -
            std::int64_t(scores.conflict) * 2;
        return static_cast<float>(std::clamp<std::int64_t>(value / 8, -12, 12));
    }

    inline RelationshipTier Classify(RelationshipScores const& scores)
    {
        if (scores.conflict >= 30 && scores.conflict > scores.trust)
            return RelationshipTier::Rival;
        if (scores.trust >= 40 && scores.affinity >= 30)
            return RelationshipTier::Trusted;
        if (scores.trust >= 15 && scores.affinity >= 15)
            return RelationshipTier::Friend;
        if (scores.affinity >= 8)
            return RelationshipTier::Familiar;
        if (scores.affinity > 0 || scores.trust > 0 || scores.conflict > 0)
            return RelationshipTier::Acquaintance;
        return RelationshipTier::Unknown;
    }

    inline char const* TierName(RelationshipTier tier)
    {
        switch (tier)
        {
            case RelationshipTier::Unknown: return "unknown";
            case RelationshipTier::Acquaintance: return "acquaintance";
            case RelationshipTier::Familiar: return "familiar";
            case RelationshipTier::Friend: return "friend";
            case RelationshipTier::Trusted: return "trusted";
            case RelationshipTier::Rival: return "rival";
        }
        return "unknown";
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_RELATIONSHIP_POLICY_H
