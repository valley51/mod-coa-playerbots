#include "humanlike/AdaptiveBudget.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>

int main()
{
    using namespace HumanLike;

    AdaptiveBudgetController controller(8, 64, 1500);
    assert(controller.CurrentBudget(64) == 64);

    // Sustained overload reduces only the optional-work budget, never below its floor.
    for (int i = 0; i < 20; ++i)
        controller.Observe(5000, 1000);
    auto overloaded = controller.Snapshot();
    assert(overloaded.currentBudget < 64);
    assert(overloaded.currentBudget >= 8);
    assert(overloaded.throttledSamples > 0);
    assert(controller.CurrentBudget(16) <= 16);

    // Sustained low-cost backlog recovers gradually, not in one sudden jump.
    std::size_t beforeRecovery = overloaded.currentBudget;
    for (int i = 0; i < 80; ++i)
        controller.Observe(100, 1000);
    auto recovered = controller.Snapshot();
    assert(recovered.currentBudget >= beforeRecovery);
    assert(recovered.currentBudget <= 64);
    assert(recovered.recoveredSamples > 0);

    // No backlog means no reason to ramp budget upward.
    AdaptiveBudgetController idle(8, 64, 1500);
    for (int i = 0; i < 100; ++i)
        idle.Observe(100, 0);
    assert(idle.CurrentBudget(64) == 64);
    assert(idle.Snapshot().recoveredSamples == 0);

    // Runtime configuration clamps to a safe nonzero range.
    idle.Configure(0, 4, 0);
    auto configured = idle.Snapshot();
    assert(configured.minBudget == 1);
    assert(configured.maxBudget == 4);
    assert(configured.targetWorkTimeUs == 100);
    assert(idle.CurrentBudget(4) >= 1 && idle.CurrentBudget(4) <= 4);

    std::cout << "HumanLike adaptive budget tests passed\n";
}
