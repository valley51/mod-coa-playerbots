#include "humanlike/TickLatencyWindow.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main()
{
    using namespace HumanLike;
    TickLatencyWindow window;
    assert(window.Size() == 0);
    TickLatencySnapshot empty = window.Snapshot();
    assert(empty.samples == 0);

    for (std::uint64_t value = 1; value <= 100; ++value)
        window.Add(value * 100);
    assert(window.Size() == 100);

    TickLatencySnapshot snapshot = window.Snapshot();
    assert(snapshot.samples == 100);
    assert(snapshot.minUs == 100);
    assert(snapshot.p50Us == 5000);
    assert(snapshot.p95Us == 9500);
    assert(snapshot.p99Us == 9900);
    assert(snapshot.maxUs == 10000);

    // Ring wraps at fixed capacity and retains only the newest 256 samples.
    for (std::uint64_t value = 101; value <= 400; ++value)
        window.Add(value * 100);
    assert(window.Size() == TickLatencyWindow::CAPACITY);

    snapshot = window.Snapshot();
    assert(snapshot.samples == TickLatencyWindow::CAPACITY);
    assert(snapshot.minUs == 14500);  // sample 145 is the oldest retained
    assert(snapshot.maxUs == 40000);
    assert(snapshot.p99Us <= snapshot.maxUs);
    assert(snapshot.p50Us >= snapshot.minUs);

    window.Clear();
    assert(window.Size() == 0);
    assert(window.Snapshot().samples == 0);

    std::cout << "HumanLike world tick latency window tests passed\n";
}
