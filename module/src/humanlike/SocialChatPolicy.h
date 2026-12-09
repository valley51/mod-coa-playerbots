#ifndef COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_POLICY_H
#define COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_POLICY_H

#include "humanlike/SocialDialogueRequest.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <limits>

namespace HumanLike
{
    enum class HumanChatIntent : std::uint8_t
    {
        Ignore = 0,
        Greeting,
        Question,
        Thanks,
        HelpRequest
    };

    inline HumanChatIntent ClassifyHumanChat(std::string_view message)
    {
        if (message.empty() || message.size() > 512)
            return HumanChatIntent::Ignore;

        std::string lower;
        lower.reserve(message.size());
        for (unsigned char ch : message)
            lower.push_back(static_cast<char>(std::tolower(ch)));

        // Deterministic local classification only. Raw player text is never added
        // to SocialDialogueContext or sent to the model.
        static constexpr std::string_view greetings[] = {
            "hello", "hi", "hey", "greetings", "你好", "嗨", "大家好"
        };
        static constexpr std::string_view thanks[] = {
            "thanks", "thank you", "thx", "ty", "谢谢", "多谢"
        };
        static constexpr std::string_view help[] = {
            "help", "救命", "帮忙", "帮我", "需要帮助"
        };

        auto containsAny = [&](auto const& words)
        {
            return std::any_of(std::begin(words), std::end(words),
                [&](std::string_view word)
                {
                    if (word.empty())
                        return false;
                    if (static_cast<unsigned char>(word.front()) >= 0x80)
                        return message.find(word) != std::string_view::npos;

                    std::size_t pos = lower.find(word);
                    while (pos != std::string::npos)
                    {
                        bool const leftBoundary = pos == 0 ||
                            !std::isalnum(static_cast<unsigned char>(lower[pos - 1]));
                        std::size_t const after = pos + word.size();
                        bool const rightBoundary = after >= lower.size() ||
                            !std::isalnum(static_cast<unsigned char>(lower[after]));
                        if (leftBoundary && rightBoundary)
                            return true;
                        pos = lower.find(word, pos + 1);
                    }
                    return false;
                });
        };

        if (containsAny(thanks))
            return HumanChatIntent::Thanks;
        if (containsAny(help))
            return HumanChatIntent::HelpRequest;
        if (containsAny(greetings))
            return HumanChatIntent::Greeting;
        if (message.find('?') != std::string_view::npos ||
            message.find("？") != std::string_view::npos ||
            lower.find("how ") != std::string::npos ||
            lower.find("what ") != std::string::npos ||
            lower.find("where ") != std::string::npos ||
            lower.find("怎么") != std::string::npos ||
            lower.find("什么") != std::string::npos ||
            lower.find("哪里") != std::string::npos)
            return HumanChatIntent::Question;

        return HumanChatIntent::Ignore;
    }

    inline ModelLocale DetectHumanChatLocale(std::string_view message)
    {
        // Only a coarse local script hint is retained; message content itself is
        // never queued or sent to the model.
        for (unsigned char ch : message)
            if (ch >= 0xE4 && ch <= 0xE9)
                return ModelLocale::ZhCN;
        return ModelLocale::EnUS;
    }

    inline bool ShouldBotRespondToHumanChat(
        HumanChatIntent intent, std::uint8_t sociability)
    {
        if (sociability < 20)
            return false;
        switch (intent)
        {
            case HumanChatIntent::Greeting:
            case HumanChatIntent::Question:
            case HumanChatIntent::Thanks:
            case HumanChatIntent::HelpRequest:
                return true;
            case HumanChatIntent::Ignore:
                return false;
        }
        return false;
    }

    inline SocialInteractionKind ToSocialInteraction(HumanChatIntent intent)
    {
        switch (intent)
        {
            case HumanChatIntent::Greeting: return SocialInteractionKind::Greeting;
            case HumanChatIntent::Question: return SocialInteractionKind::Question;
            case HumanChatIntent::Thanks: return SocialInteractionKind::BotHelpedPlayer;
            case HumanChatIntent::HelpRequest: return SocialInteractionKind::PlayerAskedForHelp;
            case HumanChatIntent::Ignore: break;
        }
        return SocialInteractionKind::Greeting;
    }

    class SocialChatRequestGate
    {
    public:
        static constexpr std::uint64_t DEFAULT_COOLDOWN_MS = 30000;
        static constexpr std::size_t MAX_PAIRS = 4096;

        explicit SocialChatRequestGate(std::uint64_t cooldownMs = DEFAULT_COOLDOWN_MS)
            : _cooldownMs(std::max<std::uint64_t>(1000, cooldownMs))
        {
        }

        bool TryAcquire(std::uint64_t botGuid, std::uint64_t playerGuid, std::uint64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!botGuid || !playerGuid || botGuid == playerGuid || !nowMs)
                return false;
            PairKey key{botGuid, playerGuid};
            auto found = _lastSubmitted.find(key);
            if (found != _lastSubmitted.end() &&
                (nowMs < found->second || nowMs - found->second < _cooldownMs))
                return false;

            if (_lastSubmitted.size() >= MAX_PAIRS &&
                _lastSubmitted.find(key) == _lastSubmitted.end())
            {
                auto oldest = _lastSubmitted.begin();
                for (auto it = _lastSubmitted.begin(); it != _lastSubmitted.end(); ++it)
                    if (it->second < oldest->second)
                        oldest = it;
                _lastSubmitted.erase(oldest);
            }
            _lastSubmitted[key] = nowMs;
            return true;
        }

        bool TryAcquireIncoming(std::uint64_t playerGuid, std::uint64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!playerGuid || !nowMs)
                return false;
            auto found = _lastIncomingAt.find(playerGuid);
            if (found != _lastIncomingAt.end() &&
                (nowMs < found->second || nowMs - found->second < 3000))
                return false;
            if (_lastIncomingAt.size() >= MAX_PAIRS &&
                _lastIncomingAt.find(playerGuid) == _lastIncomingAt.end())
            {
                auto oldest = _lastIncomingAt.begin();
                for (auto it = _lastIncomingAt.begin(); it != _lastIncomingAt.end(); ++it)
                    if (it->second < oldest->second)
                        oldest = it;
                _lastIncomingAt.erase(oldest);
            }
            _lastIncomingAt[playerGuid] = nowMs;
            return true;
        }

        bool TryAcquireGroupEvent(std::uint64_t groupGuid, std::uint64_t nowMs)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!groupGuid || !nowMs)
                return false;
            auto found = _lastGroupEventAt.find(groupGuid);
            if (found != _lastGroupEventAt.end() &&
                (nowMs < found->second || nowMs - found->second < 5000))
                return false;
            if (_lastGroupEventAt.size() >= MAX_PAIRS &&
                _lastGroupEventAt.find(groupGuid) == _lastGroupEventAt.end())
            {
                auto oldest = _lastGroupEventAt.begin();
                for (auto it = _lastGroupEventAt.begin(); it != _lastGroupEventAt.end(); ++it)
                    if (it->second < oldest->second)
                        oldest = it;
                _lastGroupEventAt.erase(oldest);
            }
            _lastGroupEventAt[groupGuid] = nowMs;
            return true;
        }

        void Forget(std::uint64_t guid)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto it = _lastSubmitted.begin(); it != _lastSubmitted.end();)
            {
                if (it->first.bot == guid || it->first.player == guid)
                    it = _lastSubmitted.erase(it);
                else
                    ++it;
            }
            _lastIncomingAt.erase(guid);
        }

        void Clear()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _lastSubmitted.clear();
            _lastIncomingAt.clear();
            _lastGroupEventAt.clear();
        }

    private:
        struct PairKey
        {
            std::uint64_t bot = 0;
            std::uint64_t player = 0;
            bool operator==(PairKey const& other) const
            {
                return bot == other.bot && player == other.player;
            }
        };
        struct PairHash
        {
            std::size_t operator()(PairKey const& key) const
            {
                std::uint64_t value = key.bot ^ (key.player * 0x9e3779b97f4a7c15ULL);
                return static_cast<std::size_t>(value ^ (value >> 32));
            }
        };
        const std::uint64_t _cooldownMs;
        std::mutex _mutex;
        std::unordered_map<PairKey, std::uint64_t, PairHash> _lastSubmitted;
        std::unordered_map<std::uint64_t, std::uint64_t> _lastIncomingAt;
        std::unordered_map<std::uint64_t, std::uint64_t> _lastGroupEventAt;
    };

    inline SocialChatRequestGate& GlobalSocialChatRequestGate()
    {
        static SocialChatRequestGate gate;
        return gate;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_POLICY_H
