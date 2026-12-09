#include "humanlike/PersonaProfile.h"

#include <cassert>
#include <iostream>

int main()
{
    using namespace HumanLike;

    LegacyProfileSlots legacy;
    legacy.version = LEGACY_PROFILE_VERSION;
    legacy.archetype = 4;
    legacy.questing = 37;
    legacy.gathering = 81;
    legacy.fishing = 19;
    legacy.grinding = 73;
    legacy.patience = 92;
    legacy.sociability = 44;
    legacy.seed = 0x12345678U;

    PersonaProfile a;
    assert(FromLegacy(legacy, a));
    assert(a.schemaVersion == PERSONA_SCHEMA_VERSION);
    assert(a.archetype == Archetype::Grinder);
    assert(a.questing == 37 && a.gathering == 81 && a.fishing == 19);
    assert(a.grinding == 73 && a.patience == 92 && a.sociability == 44);
    assert(a.seed == legacy.seed);

    PersonaProfile b;
    assert(FromLegacy(legacy, b));
    assert(a.combatProficiency == b.combatProficiency);
    assert(a.riskTolerance == b.riskTolerance);
    assert(a.socialInitiative == b.socialInitiative);
    assert(a.economyPreference == b.economyPreference);
    assert(a.exploration == b.exploration);
    assert(a.crafting == b.crafting);
    assert(a.groupPreference == b.groupPreference);
    assert(a.restPreference == b.restPreference);
    assert(a.aggression == b.aggression);
    assert(a.resourceConservation == b.resourceConservation);
    assert(a.formationDiscipline == b.formationDiscipline);
    assert(a.interruptDiscipline == b.interruptDiscipline);

    // All generated new traits are in the documented inclusive [5, 95] range.
    const std::uint8_t traits[] = {
        a.combatProficiency, a.riskTolerance, a.socialInitiative, a.economyPreference,
        a.exploration, a.crafting, a.groupPreference, a.restPreference, a.aggression,
        a.resourceConservation, a.formationDiscipline, a.interruptDiscipline
    };
    for (std::uint8_t value : traits)
        assert(value >= 5 && value <= 95);

    // New traits vary with the existing per-character seed.
    legacy.seed++;
    PersonaProfile c;
    assert(FromLegacy(legacy, c));
    assert(a.combatProficiency != c.combatProficiency || a.riskTolerance != c.riskTolerance ||
           a.socialInitiative != c.socialInitiative || a.economyPreference != c.economyPreference);

    // Archetype is safely bounded, while all legacy trait values remain untouched.
    legacy.seed = 0x12345678U;
    legacy.archetype = 999;
    legacy.questing = 255;
    PersonaProfile d;
    assert(FromLegacy(legacy, d));
    assert(d.archetype == Archetype::Explorer);
    assert(d.questing == 255);

    // Unknown or missing legacy versions are not silently interpreted as v1.
    legacy.version = 0;
    PersonaProfile untouched;
    untouched.seed = 987;
    assert(!FromLegacy(legacy, untouched));
    assert(untouched.seed == 987);

    legacy.version = 99;
    assert(!FromLegacy(legacy, untouched));
    std::cout << "HumanLike persona adapter tests passed\n";
}
