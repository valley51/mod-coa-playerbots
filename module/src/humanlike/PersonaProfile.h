#ifndef COA_PLAYERBOTS_HUMANLIKE_PERSONA_PROFILE_H
#define COA_PLAYERBOTS_HUMANLIKE_PERSONA_PROFILE_H

#include <algorithm>
#include <cstdint>

namespace HumanLike
{
    // Values intentionally match BotAI.cpp's existing private BotArchetype enum.
    // Do not reorder: these values are already persisted in coa.bot_profile slot 1.
    enum class Archetype : std::uint8_t
    {
        Balanced = 0,
        Quester = 1,
        Gatherer = 2,
        Angler = 3,
        Grinder = 4,
        Explorer = 5
    };

    constexpr std::uint32_t LEGACY_PROFILE_VERSION = 1;
    constexpr std::uint32_t PERSONA_SCHEMA_VERSION = 2;

    struct LegacyProfileSlots
    {
        std::uint32_t version = 0;       // coa.bot_profile slot 0
        std::uint32_t archetype = 0;     // slot 1
        std::uint32_t questing = 50;     // slot 2
        std::uint32_t gathering = 50;    // slot 3
        std::uint32_t fishing = 25;      // slot 4
        std::uint32_t grinding = 50;     // slot 5
        std::uint32_t patience = 50;     // slot 6
        std::uint32_t sociability = 50;  // slot 7
        std::uint32_t seed = 0;          // slot 8
    };

    struct PersonaProfile
    {
        std::uint32_t schemaVersion = PERSONA_SCHEMA_VERSION;
        Archetype archetype = Archetype::Balanced;
        std::uint32_t seed = 0;

        // Legacy traits: copied without reinterpretation to preserve existing profiles.
        std::uint32_t questing = 50;
        std::uint32_t gathering = 50;
        std::uint32_t fishing = 25;
        std::uint32_t grinding = 50;
        std::uint32_t patience = 50;
        std::uint32_t sociability = 50;

        // New traits are derived deterministically from the existing seed. They are not
        // persisted by this DTO and must not be written into PlayerSettings until the
        // target core's slot limits and a versioned write migration have been verified.
        std::uint8_t combatProficiency = 50;
        std::uint8_t riskTolerance = 50;
        std::uint8_t socialInitiative = 50;
        std::uint8_t economyPreference = 50;
        std::uint8_t exploration = 50;
        std::uint8_t crafting = 50;
        std::uint8_t groupPreference = 50;
        std::uint8_t restPreference = 50;
        std::uint8_t aggression = 50;
        std::uint8_t resourceConservation = 50;
        std::uint8_t formationDiscipline = 50;
        std::uint8_t interruptDiscipline = 50;
    };

    namespace Detail
    {
        constexpr std::uint32_t Mix(std::uint32_t x)
        {
            x ^= x >> 16;
            x *= 0x7feb352dU;
            x ^= x >> 15;
            x *= 0x846ca68bU;
            x ^= x >> 16;
            return x;
        }

        constexpr std::uint8_t Trait(std::uint32_t seed, std::uint32_t salt)
        {
            // Stable, per-bot and per-trait variation. No shared RNG and no tick-time RNG.
            return static_cast<std::uint8_t>(5U + (Mix(seed ^ (salt * 0x9e3779b9U)) % 91U));
        }
    }

    // Adapts an existing v1 profile. Returns false for absent/unknown versions so the
    // caller can retain the existing EnsurePersonality creation path unchanged.
    inline bool FromLegacy(const LegacyProfileSlots& legacy, PersonaProfile& out)
    {
        if (legacy.version != LEGACY_PROFILE_VERSION)
            return false;

        out = PersonaProfile{};
        out.schemaVersion = PERSONA_SCHEMA_VERSION;
        out.archetype = static_cast<Archetype>(std::min<std::uint32_t>(5U, legacy.archetype));
        out.seed = legacy.seed;

        // Do not clamp, regenerate, or otherwise alter the values already stored for players.
        out.questing = legacy.questing;
        out.gathering = legacy.gathering;
        out.fishing = legacy.fishing;
        out.grinding = legacy.grinding;
        out.patience = legacy.patience;
        out.sociability = legacy.sociability;

        // Each new trait gets its own stable salt; adding a future trait must use a new salt.
        const std::uint32_t seed = legacy.seed;
        out.combatProficiency = Detail::Trait(seed, 1);
        out.riskTolerance = Detail::Trait(seed, 2);
        out.socialInitiative = Detail::Trait(seed, 3);
        out.economyPreference = Detail::Trait(seed, 4);
        out.exploration = Detail::Trait(seed, 5);
        out.crafting = Detail::Trait(seed, 6);
        out.groupPreference = Detail::Trait(seed, 7);
        out.restPreference = Detail::Trait(seed, 8);
        out.aggression = Detail::Trait(seed, 9);
        out.resourceConservation = Detail::Trait(seed, 10);
        out.formationDiscipline = Detail::Trait(seed, 11);
        out.interruptDiscipline = Detail::Trait(seed, 12);
        return true;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_PERSONA_PROFILE_H
