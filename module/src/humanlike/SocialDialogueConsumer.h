#ifndef COA_PLAYERBOTS_HUMANLIKE_SOCIAL_DIALOGUE_CONSUMER_H
#define COA_PLAYERBOTS_HUMANLIKE_SOCIAL_DIALOGUE_CONSUMER_H

#include "humanlike/ModelAdvisoryInbox.h"
#include "humanlike/SocialDialogueRequest.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace HumanLike
{
    struct SocialDialogueConsumerMetrics
    {
        std::uint64_t consumed = 0;
        std::uint64_t rateLimited = 0;
        std::uint64_t staleOrMissing = 0;
        std::size_t trackedPairs = 0;
    };

    // World-thread consumer gate. It reconstructs the request key from the live,
    // allow-listed context before taking a candidate. A changed map/zone/relationship
    // therefore cannot consume a response generated for the previous context.
    class SocialDialogueConsumer
    {
    public:
        static constexpr std::uint64_t DEFAULT_PAIR_COOLDOWN_MS = 30000;
        static constexpr std::size_t MAX_TRACKED_PAIRS = 4096;

        explicit SocialDialogueConsumer(
            std::uint64_t cooldownMs = DEFAULT_PAIR_COOLDOWN_MS)
            : _cooldownMs(std::max<std::uint64_t>(1000, cooldownMs))
        {
        }

        bool TryConsume(
            ModelAdvisoryInbox& inbox,
            SocialDialogueContext const& liveContext,
            ModelResult& out)
        {
            ModelRequest expected;
            if (!BuildSocialDialogueRequest(liveContext, expected))
                return false;

            PairKey const key{liveContext.botGuid, liveContext.counterpartyGuid};
            auto found = _lastConsumedAt.find(key);
            if (found != _lastConsumedAt.end())
            {
                if (liveContext.nowMs < found->second ||
                    liveContext.nowMs - found->second < _cooldownMs)
                {
                    ++_metrics.rateLimited;
                    return false;
                }
            }

            if (!inbox.Take(expected.botGuid, expected.contextKey,
                expected.task, expected.locale, liveContext.nowMs, out))
            {
                ++_metrics.staleOrMissing;
                return false;
            }

            if (_lastConsumedAt.size() >= MAX_TRACKED_PAIRS &&
                _lastConsumedAt.find(key) == _lastConsumedAt.end())
            {
                auto oldest = _lastConsumedAt.begin();
                for (auto it = _lastConsumedAt.begin(); it != _lastConsumedAt.end(); ++it)
                    if (it->second < oldest->second)
                        oldest = it;
                _lastConsumedAt.erase(oldest);
            }

            _lastConsumedAt[key] = liveContext.nowMs;
            ++_metrics.consumed;
            return true;
        }

        void ForgetBot(std::uint64_t botGuid)
        {
            if (!botGuid)
                return;
            for (auto it = _lastConsumedAt.begin(); it != _lastConsumedAt.end();)
            {
                if (it->first.botGuid == botGuid || it->first.counterpartyGuid == botGuid)
                    it = _lastConsumedAt.erase(it);
                else
                    ++it;
            }
        }

        void Clear()
        {
            _lastConsumedAt.clear();
        }

        SocialDialogueConsumerMetrics Metrics() const
        {
            SocialDialogueConsumerMetrics result = _metrics;
            result.trackedPairs = _lastConsumedAt.size();
            return result;
        }

    private:
        struct PairKey
        {
            std::uint64_t botGuid = 0;
            std::uint64_t counterpartyGuid = 0;

            bool operator==(PairKey const& other) const
            {
                return botGuid == other.botGuid &&
                    counterpartyGuid == other.counterpartyGuid;
            }
        };

        struct PairKeyHash
        {
            std::size_t operator()(PairKey const& key) const
            {
                std::uint64_t value = key.botGuid ^
                    (key.counterpartyGuid * 0x9e3779b97f4a7c15ULL);
                value ^= value >> 30;
                value *= 0xbf58476d1ce4e5b9ULL;
                value ^= value >> 27;
                return static_cast<std::size_t>(value ^ (value >> 31));
            }
        };

        const std::uint64_t _cooldownMs;
        std::unordered_map<PairKey, std::uint64_t, PairKeyHash> _lastConsumedAt;
        SocialDialogueConsumerMetrics _metrics;
    };

    inline SocialDialogueConsumer& GlobalSocialDialogueConsumer()
    {
        static SocialDialogueConsumer consumer;
        return consumer;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_SOCIAL_DIALOGUE_CONSUMER_H
