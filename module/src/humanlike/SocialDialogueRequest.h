#ifndef COA_PLAYERBOTS_HUMANLIKE_SOCIAL_DIALOGUE_REQUEST_H
#define COA_PLAYERBOTS_HUMANLIKE_SOCIAL_DIALOGUE_REQUEST_H

#include "humanlike/ModelProvider.h"
#include "humanlike/RelationshipPolicy.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace HumanLike
{
    enum class SocialInteractionKind : std::uint8_t
    {
        Greeting = 0,
        Question = 1,
        PlayerHelpedBot = 2,
        BotHelpedPlayer = 3,
        PartyFormed = 4,
        PartyDisbanded = 5,
        TradeCompleted = 6,
        SharedEncounter = 7,
        PlayerAskedForHelp = 8
    };

    enum class SocialCounterpartyKind : std::uint8_t
    {
        RealPlayer = 0,
        CompanionBot = 1,
        Unknown = 2
    };

    struct SocialDialogueContext
    {
        std::uint64_t botGuid = 0;
        std::uint64_t counterpartyGuid = 0;
        std::uint64_t nowMs = 0;
        std::uint32_t mapId = 0;
        std::uint32_t zoneId = 0;
        std::uint16_t relationshipAffinity = 0;
        std::uint16_t relationshipTrust = 0;
        std::uint16_t relationshipConflict = 0;
        std::uint16_t conversationCount = 0;
        RelationshipTier relationshipTier = RelationshipTier::Unknown;
        std::uint8_t botLevel = 1;
        std::uint8_t socialInitiative = 50;
        std::uint8_t sociability = 50;
        SocialInteractionKind interaction = SocialInteractionKind::Greeting;
        SocialCounterpartyKind counterparty = SocialCounterpartyKind::Unknown;
        ModelLocale locale = ModelLocale::EnUS;
    };

    namespace Detail
    {
        inline char const* InteractionLabel(SocialInteractionKind value)
        {
            switch (value)
            {
                case SocialInteractionKind::Greeting: return "greeting";
                case SocialInteractionKind::Question: return "question";
                case SocialInteractionKind::PlayerHelpedBot: return "player_helped_bot";
                case SocialInteractionKind::BotHelpedPlayer: return "bot_helped_player";
                case SocialInteractionKind::PartyFormed: return "party_formed";
                case SocialInteractionKind::PartyDisbanded: return "party_disbanded";
                case SocialInteractionKind::TradeCompleted: return "trade_completed";
                case SocialInteractionKind::SharedEncounter: return "shared_encounter";
                case SocialInteractionKind::PlayerAskedForHelp: return "player_asked_for_help";
            }
            return "unknown";
        }

        inline char const* RelationshipTierLabel(RelationshipTier value)
        {
            return TierName(value);
        }

        inline char const* ConversationStageLabel(std::uint16_t count)
        {
            if (!count)
                return "first_meeting";
            if (count <= 2)
                return "new_acquaintance";
            if (count <= 10)
                return "familiar";
            return "regular_companion";
        }

        inline char const* SocialToneLabel(SocialDialogueContext const& context)
        {
            if (context.relationshipTier == RelationshipTier::Rival)
                return "cautious";
            if (context.relationshipTier == RelationshipTier::Trusted)
                return "warm";
            if (context.relationshipTier == RelationshipTier::Friend)
                return "friendly";
            if (context.sociability < 35)
                return "reserved";
            if (context.sociability >= 80)
                return "outgoing";
            return "polite";
        }

        inline std::uint64_t SocialContextHash(std::string const& value)
        {
            std::uint64_t hash = 14695981039346656037ULL;
            for (unsigned char byte : value)
            {
                hash ^= byte;
                hash *= 1099511628211ULL;
            }
            return hash ? hash : 1;
        }

        inline bool ValidSocialInteraction(SocialInteractionKind value)
        {
            return value <= SocialInteractionKind::PlayerAskedForHelp;
        }

        inline bool ValidCounterparty(SocialCounterpartyKind value)
        {
            return value <= SocialCounterpartyKind::Unknown;
        }
    }

    // Builds a privacy-minimized request from allow-listed numeric game context.
    // Raw player chat, names, account data, GUIDs, coordinates and arbitrary strings
    // are never serialized into the model prompt.
    inline bool BuildSocialDialogueRequest(
        SocialDialogueContext const& context,
        ModelRequest& out,
        std::uint32_t requestLifetimeMs = 4000)
    {
        if (!context.botGuid || !context.counterpartyGuid ||
            context.botGuid == context.counterpartyGuid || !context.nowMs ||
            !Detail::ValidSocialInteraction(context.interaction) ||
            !Detail::ValidCounterparty(context.counterparty) ||
            context.locale > ModelLocale::KoKR)
            return false;

        requestLifetimeMs = std::clamp<std::uint32_t>(requestLifetimeMs, 500, 10000);
        if (context.nowMs > UINT64_MAX - requestLifetimeMs)
            return false;

        // Fixed schema and integer-only values: safe to concatenate without accepting
        // untrusted strings. Relationship scores are clamped to the store's 0..1000 range.
        std::string json = "{";
        json += "\"schema\":1";
        json += ",\"interaction\":" + std::to_string(static_cast<unsigned>(context.interaction));
        json += ",\"interaction_label\":\"" +
            std::string(Detail::InteractionLabel(context.interaction)) + "\"";
        json += ",\"counterparty\":" + std::to_string(static_cast<unsigned>(context.counterparty));
        json += ",\"map\":" + std::to_string(context.mapId);
        json += ",\"zone\":" + std::to_string(context.zoneId);
        json += ",\"level\":" + std::to_string(std::clamp<unsigned>(context.botLevel, 1, 80));
        json += ",\"social_initiative\":" + std::to_string(std::min<unsigned>(100, context.socialInitiative));
        json += ",\"sociability\":" + std::to_string(std::min<unsigned>(100, context.sociability));
        json += ",\"affinity\":" + std::to_string(std::min<unsigned>(1000, context.relationshipAffinity));
        json += ",\"trust\":" + std::to_string(std::min<unsigned>(1000, context.relationshipTrust));
        json += ",\"conflict\":" + std::to_string(std::min<unsigned>(1000, context.relationshipConflict));
        json += ",\"relationship_tier\":\"" +
            std::string(Detail::RelationshipTierLabel(context.relationshipTier)) + "\"";
        json += ",\"social_tone\":\"" +
            std::string(Detail::SocialToneLabel(context)) + "\"";
        json += ",\"conversation_stage\":\"" +
            std::string(Detail::ConversationStageLabel(context.conversationCount)) + "\"";
        json += ",\"conversation_count\":" +
            std::to_string(std::min<unsigned>(1000, context.conversationCount));
        json += "}";

        out = ModelRequest{};
        out.botGuid = context.botGuid;
        out.contextKey = Detail::SocialContextHash(json) ^
            (context.counterpartyGuid * 0x9e3779b97f4a7c15ULL);
        if (!out.contextKey)
            out.contextKey = 1;
        out.createdAtMs = context.nowMs;
        out.deadlineAtMs = context.nowMs + requestLifetimeMs;
        out.task = ModelTask::DialogueCandidate;
        out.locale = context.locale;
        out.priority = ModelPriority::Normal;
        out.maxResponseBytes = 240;
        out.contextJson = std::move(json);
        return true;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_SOCIAL_DIALOGUE_REQUEST_H
