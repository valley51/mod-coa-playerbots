#ifndef COA_PLAYERBOTS_HUMANLIKE_ADAPTIVE_BUDGET_H
#define COA_PLAYERBOTS_HUMANLIKE_ADAPTIVE_BUDGET_H

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace HumanLike
{
    struct AdaptiveBudgetSnapshot
    {
        std::size_t currentBudget = 0;
        std::size_t minBudget = 0;
        std::size_t maxBudget = 0;
        std::uint64_t averageWorkTimeUs = 0;
        std::uint64_t targetWorkTimeUs = 0;
        std::uint64_t samples = 0;
        std::uint64_t throttledSamples = 0;
        std::uint64_t recoveredSamples = 0;
        std::size_t lastQueueDepth = 0;
    };

    // Controls only the number of low-priority ambient jobs promoted to ready per world tick.
    // It must never be used to throttle combat, active movement, emergency healing or task execution.
    class AdaptiveBudgetController
    {
    public:
        AdaptiveBudgetController(
            std::size_t minBudget = 8,
            std::size_t maxBudget = 64,
            std::uint64_t targetWorkTimeUs = 1500)
        {
            Configure(minBudget, maxBudget, targetWorkTimeUs);
        }

        void Configure(
            std::size_t minBudget,
            std::size_t maxBudget,
            std::uint64_t targetWorkTimeUs)
        {
            _minBudget = std::max<std::size_t>(1, minBudget);
            _maxBudget = std::max(_minBudget, maxBudget);
            _targetWorkTimeUs = std::max<std::uint64_t>(100, targetWorkTimeUs);
            _currentBudget = std::clamp(_currentBudget ? _currentBudget : _maxBudget, _minBudget, _maxBudget);
        }

        void Observe(std::uint64_t workTimeUs, std::size_t queueDepth)
        {
            ++_samples;
            _lastQueueDepth = queueDepth;
            if (!_hasAverage)
            {
                _averageWorkTimeUs = workTimeUs;
                _hasAverage = true;
            }
            else
            {
                // Integer EWMA (7/8 previous + 1/8 newest) avoids floating-point drift.
                _averageWorkTimeUs = (_averageWorkTimeUs * 7 + workTimeUs) / 8;
            }

            if (queueDepth == 0)
                return;

            bool const overloaded = _averageWorkTimeUs > (_targetWorkTimeUs * 5) / 4;
            bool const comfortablyBelow = _averageWorkTimeUs < (_targetWorkTimeUs * 3) / 5;
            if (overloaded)
            {
                std::size_t const step = std::max<std::size_t>(1, _currentBudget / 8);
                std::size_t const next = _currentBudget > _minBudget + step
                    ? _currentBudget - step : _minBudget;
                if (next < _currentBudget)
                {
                    _currentBudget = next;
                    ++_throttledSamples;
                }
                _recoveryStreak = 0;
                return;
            }

            if (comfortablyBelow)
            {
                if (++_recoveryStreak >= 8)
                {
                    std::size_t const step = std::max<std::size_t>(1, _maxBudget / 16);
                    _currentBudget = std::min(_maxBudget, _currentBudget + step);
                    ++_recoveredSamples;
                    _recoveryStreak = 0;
                }
            }
            else
                _recoveryStreak = 0;
        }

        std::size_t CurrentBudget(std::size_t configuredMax) const
        {
            return std::min(_currentBudget, std::max<std::size_t>(1, configuredMax));
        }

        AdaptiveBudgetSnapshot Snapshot() const
        {
            return {
                _currentBudget, _minBudget, _maxBudget, _averageWorkTimeUs,
                _targetWorkTimeUs, _samples, _throttledSamples, _recoveredSamples, _lastQueueDepth
            };
        }

    private:
        std::size_t _minBudget = 8;
        std::size_t _maxBudget = 64;
        std::size_t _currentBudget = 64;
        std::uint64_t _targetWorkTimeUs = 1500;
        std::uint64_t _averageWorkTimeUs = 0;
        std::uint64_t _samples = 0;
        std::uint64_t _throttledSamples = 0;
        std::uint64_t _recoveredSamples = 0;
        std::size_t _lastQueueDepth = 0;
        std::uint32_t _recoveryStreak = 0;
        bool _hasAverage = false;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_ADAPTIVE_BUDGET_H
