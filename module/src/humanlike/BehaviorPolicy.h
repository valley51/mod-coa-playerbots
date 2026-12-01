#ifndef COA_PLAYERBOTS_HUMANLIKE_BEHAVIOR_POLICY_H
#define COA_PLAYERBOTS_HUMANLIKE_BEHAVIOR_POLICY_H

#include "humanlike/BehaviorContext.h"
#include "humanlike/PersonaProfile.h"
#include <algorithm>
#include <cstdint>

namespace HumanLike
{
    struct ActivityBias
    {
        float quest = 1.0f;
        float gather = 1.0f;
        float fish = 1.0f;
        float grind = 1.0f;
        float explore = 1.0f;
        float craft = 1.0f;
        float economy = 1.0f;
    };

    struct CombatStyle
    {
        float riskMultiplier = 1.0f;
        float resourceReserveMultiplier = 1.0f;
        float interruptPriorityMultiplier = 1.0f;
        float formationCohesionMultiplier = 1.0f;
        float aggressionMultiplier = 1.0f;
    };

    struct SocialStyle
    {
        float initiative = 1.0f;
        float groupPreference = 1.0f;
        float trustPropensity = 1.0f;
    };

    struct BehaviorPolicyResult
    {
        ActivityBias activity;
        CombatStyle combat;
        SocialStyle social;
        float restPreference = 1.0f;
    };

    namespace PolicyDetail
    {
        inline float TraitScale(std::uint32_t value, float strength = 0.30f)
        {
            // Neutral 50 => 1.0. Clamp inputs even if an old/corrupt setting is out of range.
            float const normalized = (float(std::min<std::uint32_t>(100, value)) - 50.0f) / 50.0f;
            return std::clamp(1.0f + normalized * strength, 0.70f, 1.30f);
        }

        inline float ContextScale(bool active, float factor)
        {
            return active ? factor : 1.0f;
        }
    }

    // Pure policy only. It does not choose targets, cast spells, move, invite, trade or
    // override safety/validity checks in BotAI, WorldBrain, WorldSocial or BotEconomy.
    inline BehaviorPolicyResult EvaluateBehaviorPolicy(
        PersonaProfile const& persona,
        BehaviorContext const& context)
    {
        BehaviorPolicyResult out;

        out.activity.quest = PolicyDetail::TraitScale(persona.questing);
        out.activity.gather = PolicyDetail::TraitScale(persona.gathering);
        out.activity.fish = PolicyDetail::TraitScale(persona.fishing);
        out.activity.grind = PolicyDetail::TraitScale(persona.grinding);
        out.activity.explore = PolicyDetail::TraitScale(persona.exploration);
        out.activity.craft = PolicyDetail::TraitScale(persona.crafting);
        out.activity.economy = PolicyDetail::TraitScale(persona.economyPreference);

        out.combat.riskMultiplier = PolicyDetail::TraitScale(persona.riskTolerance, 0.25f);
        out.combat.resourceReserveMultiplier = PolicyDetail::TraitScale(persona.resourceConservation, 0.25f);
        out.combat.interruptPriorityMultiplier = PolicyDetail::TraitScale(persona.interruptDiscipline, 0.20f);
        out.combat.formationCohesionMultiplier = PolicyDetail::TraitScale(persona.formationDiscipline, 0.20f);
        out.combat.aggressionMultiplier = PolicyDetail::TraitScale(persona.aggression, 0.20f);

        out.social.initiative = PolicyDetail::TraitScale(persona.socialInitiative, 0.30f);
        out.social.groupPreference = PolicyDetail::TraitScale(persona.groupPreference, 0.30f);
        out.social.trustPropensity = PolicyDetail::TraitScale(persona.socialInitiative, 0.15f);
        out.restPreference = PolicyDetail::TraitScale(persona.restPreference, 0.25f);

        // Context can dampen optional preferences, never safety. These are multipliers for
        // upstream utility scores only; they cannot suppress emergency healing or survival.
        if (context.inBattleground || context.inDungeon)
        {
            out.activity.fish *= 0.70f;
            out.activity.explore *= 0.85f;
        }
        if (context.inCombat)
        {
            out.activity.quest *= 0.90f;
            out.activity.gather *= 0.70f;
            out.activity.fish *= 0.50f;
            out.activity.grind *= 0.90f;
            out.activity.explore *= 0.65f;
            out.activity.craft *= 0.50f;
            out.activity.economy *= 0.50f;
        }
        if (context.hasActiveTask)
        {
            out.activity.quest *= 1.05f;
            out.activity.gather *= 0.95f;
            out.activity.fish *= 0.90f;
            out.activity.explore *= 0.95f;
        }
        if (context.hasSocialOpportunity && !context.inCombat)
            out.social.initiative = std::min(1.30f, out.social.initiative * 1.05f);

        auto bound = [](float value) { return std::clamp(value, 0.50f, 1.50f); };
        out.activity.quest = bound(out.activity.quest);
        out.activity.gather = bound(out.activity.gather);
        out.activity.fish = bound(out.activity.fish);
        out.activity.grind = bound(out.activity.grind);
        out.activity.explore = bound(out.activity.explore);
        out.activity.craft = bound(out.activity.craft);
        out.activity.economy = bound(out.activity.economy);
        out.combat.riskMultiplier = bound(out.combat.riskMultiplier);
        out.combat.resourceReserveMultiplier = bound(out.combat.resourceReserveMultiplier);
        out.combat.interruptPriorityMultiplier = bound(out.combat.interruptPriorityMultiplier);
        out.combat.formationCohesionMultiplier = bound(out.combat.formationCohesionMultiplier);
        out.combat.aggressionMultiplier = bound(out.combat.aggressionMultiplier);
        out.social.initiative = bound(out.social.initiative);
        out.social.groupPreference = bound(out.social.groupPreference);
        out.social.trustPropensity = bound(out.social.trustPropensity);
        out.restPreference = bound(out.restPreference);
        return out;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_BEHAVIOR_POLICY_H
