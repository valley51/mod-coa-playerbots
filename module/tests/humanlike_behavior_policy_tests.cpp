#include "humanlike/BehaviorPolicy.h"

#include <cassert>
#include <cmath>
#include <iostream>

namespace
{
    bool Near(float a, float b) { return std::fabs(a - b) < 0.0001f; }
}

int main()
{
    using namespace HumanLike;

    PersonaProfile neutral;
    neutral.questing = neutral.gathering = neutral.fishing = neutral.grinding = 50;
    neutral.exploration = neutral.crafting = neutral.economyPreference = 50;
    neutral.riskTolerance = neutral.resourceConservation = neutral.interruptDiscipline = 50;
    neutral.formationDiscipline = neutral.aggression = 50;
    neutral.socialInitiative = neutral.groupPreference = neutral.restPreference = 50;

    BehaviorContext context;
    auto baseline = EvaluateBehaviorPolicy(neutral, context);
    assert(Near(baseline.activity.quest, 1.0f));
    assert(Near(baseline.activity.gather, 1.0f));
    assert(Near(baseline.combat.riskMultiplier, 1.0f));
    assert(Near(baseline.social.initiative, 1.0f));
    assert(Near(baseline.restPreference, 1.0f));

    PersonaProfile explorer = neutral;
    explorer.exploration = 95;
    explorer.socialInitiative = 5;
    auto explorerResult = EvaluateBehaviorPolicy(explorer, context);
    assert(explorerResult.activity.explore > baseline.activity.explore);
    assert(explorerResult.social.initiative < baseline.social.initiative);

    PersonaProfile cautious = neutral;
    cautious.riskTolerance = 5;
    cautious.resourceConservation = 95;
    auto cautiousResult = EvaluateBehaviorPolicy(cautious, context);
    assert(cautiousResult.combat.riskMultiplier < 1.0f);
    assert(cautiousResult.combat.resourceReserveMultiplier > 1.0f);

    BehaviorContext combat;
    combat.inCombat = true;
    auto combatResult = EvaluateBehaviorPolicy(neutral, combat);
    assert(combatResult.activity.gather < baseline.activity.gather);
    assert(combatResult.activity.fish < baseline.activity.fish);
    // Policy outputs remain multipliers only; emergency and action validity are not represented here.

    BehaviorContext dungeon;
    dungeon.inDungeon = true;
    auto dungeonResult = EvaluateBehaviorPolicy(neutral, dungeon);
    assert(dungeonResult.activity.fish < baseline.activity.fish);
    assert(dungeonResult.activity.quest == baseline.activity.quest);

    PersonaProfile corrupt = neutral;
    corrupt.questing = 999;
    corrupt.riskTolerance = 0;
    auto bounded = EvaluateBehaviorPolicy(corrupt, context);
    assert(bounded.activity.quest <= 1.30f && bounded.activity.quest >= 0.70f);
    assert(bounded.combat.riskMultiplier <= 1.30f && bounded.combat.riskMultiplier >= 0.70f);

    std::cout << "HumanLike behavior policy tests passed\n";
}
