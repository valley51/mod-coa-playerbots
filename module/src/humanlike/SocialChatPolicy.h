#ifndef COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_POLICY_H
#define COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_POLICY_H

#include "humanlike/SocialDialogueRequest.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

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
                [&](std::string_view word) { return lower.find(word) != std::string::npos; });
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
            case HumanChatIntent::HelpRequest: return SocialInteractionKind::Question;
            case HumanChatIntent::Ignore: break;
        }
        return SocialInteractionKind::Greeting;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_POLICY_H
