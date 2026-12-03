#ifndef COA_PLAYERBOTS_HUMANLIKE_TICK_LATENCY_WINDOW_H
#define COA_PLAYERBOTS_HUMANLIKE_TICK_LATENCY_WINDOW_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace HumanLike
{
    struct TickLatencySnapshot
    {
        std::size_t samples = 0;
        std::uint64_t overwritten = 0;
        std::uint64_t minUs = 0;
        std::uint64_t p50Us = 0;
        std::uint64_t p95Us = 0;
        std::uint64_t p99Us = 0;
        std::uint64_t maxUs = 0;
    };

    // Fixed-memory, allocation-free sample window. Add() is O(1); percentile
    // sorting happens only when Snapshot() is requested (once per diagnostics
    // interval), never on every world tick.
    class TickLatencyWindow
    {
    public:
        static constexpr std::size_t CAPACITY = 8192;

        void Add(std::uint64_t durationUs)
        {
            _samples[_next] = durationUs;
            _next = (_next + 1) % CAPACITY;
            if (_count < CAPACITY)
                ++_count;
            else
                ++_overwritten;
        }

        void Clear()
        {
            _next = 0;
            _count = 0;
            _overwritten = 0;
            _samples.fill(0);
        }

        std::size_t Size() const { return _count; }

        TickLatencySnapshot Snapshot() const
        {
            TickLatencySnapshot result;
            result.samples = _count;
            result.overwritten = _overwritten;
            if (!_count)
                return result;

            std::array<std::uint64_t, CAPACITY> sorted = _samples;
            std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(_count));
            result.minUs = sorted[0];
            result.maxUs = sorted[_count - 1];
            result.p50Us = Percentile(sorted, _count, 50);
            result.p95Us = Percentile(sorted, _count, 95);
            result.p99Us = Percentile(sorted, _count, 99);
            return result;
        }

    private:
        static std::uint64_t Percentile(
            std::array<std::uint64_t, CAPACITY> const& values,
            std::size_t count, std::size_t percentile)
        {
            std::size_t rank = (count * percentile + 99) / 100;
            if (!rank)
                rank = 1;
            return values[std::min(count - 1, rank - 1)];
        }

        std::array<std::uint64_t, CAPACITY> _samples{};
        std::size_t _next = 0;
        std::size_t _count = 0;
        std::uint64_t _overwritten = 0;
    };
}

#endif
