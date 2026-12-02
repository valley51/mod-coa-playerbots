#include "humanlike/SocialDialogueRequest.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

int main()
{
    using namespace HumanLike;
    SocialDialogueContext context;
    context.botGuid = 1001;
    context.counterpartyGuid = 2002;
    context.nowMs = 10000;
    context.mapId = 1;
    context.zoneId = 12;
    context.botLevel = 255;
    context.socialInitiative = 150;
    context.sociability = 75;
    context.relationshipAffinity = 5000;
    context.relationshipTrust = 450;
    context.relationshipConflict = 20;
    context.relationshipTier = RelationshipTier::Friend;
    context.conversationCount = 7;
    context.interaction = SocialInteractionKind::PlayerHelpedBot;
    context.counterparty = SocialCounterpartyKind::RealPlayer;
    context.locale = ModelLocale::ZhCN;

    ModelRequest request;
    assert(BuildSocialDialogueRequest(context, request, 4000));
    ModelRequest timeoutAligned;
    assert(BuildSocialDialogueRequest(context, timeoutAligned, 9000));
    assert(timeoutAligned.deadlineAtMs == context.nowMs + 9000);
    ModelRequest maxLifetime;
    assert(BuildSocialDialogueRequest(context, maxLifetime, 30000));
    assert(maxLifetime.deadlineAtMs == context.nowMs + 10000);
    ModelRequest minLifetime;
    assert(BuildSocialDialogueRequest(context, minLifetime, 100));
    assert(minLifetime.deadlineAtMs == context.nowMs + 500);
    assert(request.botGuid == context.botGuid);
    assert(request.contextKey != 0);
    assert(request.task == ModelTask::DialogueCandidate);
    assert(request.locale == ModelLocale::ZhCN);
    assert(request.priority == ModelPriority::Normal);
    assert(request.createdAtMs == 10000);
    assert(request.deadlineAtMs == 14000);
    assert(request.maxResponseBytes == 240);
    assert(request.contextJson.find("\"interaction\":2") != std::string::npos);
    assert(request.contextJson.find("\"interaction_label\":\"player_helped_bot\"") != std::string::npos);
    assert(request.contextJson.find("\"level\":80") != std::string::npos);
    assert(request.contextJson.find("\"social_initiative\":100") != std::string::npos);
    assert(request.contextJson.find("\"affinity\":1000") != std::string::npos);
    assert(request.contextJson.find("\"relationship_tier\":\"friend\"") != std::string::npos);
    assert(request.contextJson.find("\"social_tone\":\"friendly\"") != std::string::npos);
    assert(request.contextJson.find("\"conversation_count\":7") != std::string::npos);
    assert(request.contextJson.find("\"conversation_stage\":\"familiar\"") != std::string::npos);

    SocialDialogueContext reserved = context;
    reserved.sociability = 20;
    reserved.relationshipTier = RelationshipTier::Unknown;
    reserved.conversationCount = 0;
    ModelRequest reservedRequest;
    assert(BuildSocialDialogueRequest(reserved, reservedRequest));
    assert(reservedRequest.contextJson.find("\"social_tone\":\"reserved\"") != std::string::npos);
    assert(reservedRequest.contextJson.find("\"conversation_stage\":\"first_meeting\"") != std::string::npos);

    SocialDialogueContext rival = context;
    rival.relationshipTier = RelationshipTier::Rival;
    ModelRequest rivalRequest;
    assert(BuildSocialDialogueRequest(rival, rivalRequest));
    assert(rivalRequest.contextJson.find("\"social_tone\":\"cautious\"") != std::string::npos);

    SocialDialogueContext trusted = context;
    trusted.relationshipTier = RelationshipTier::Trusted;
    ModelRequest trustedRequest;
    assert(BuildSocialDialogueRequest(trusted, trustedRequest));
    assert(trustedRequest.contextJson.find("\"social_tone\":\"warm\"") != std::string::npos);
    assert(request.contextJson.find("1001") == std::string::npos);
    assert(request.contextJson.find("2002") == std::string::npos);
    assert(request.contextJson.find("name") == std::string::npos);
    assert(request.contextJson.find("chat") == std::string::npos);

    ModelRequest same;
    assert(BuildSocialDialogueRequest(context, same, 100));
    assert(same.deadlineAtMs == 10500); // lifetime is clamped to the 500ms minimum
    assert(same.contextKey == request.contextKey);

    SocialDialogueContext invalid = context;
    invalid.counterpartyGuid = invalid.botGuid;
    assert(!BuildSocialDialogueRequest(invalid, same));

    invalid = context;
    invalid.nowMs = std::numeric_limits<std::uint64_t>::max() - 10;
    assert(!BuildSocialDialogueRequest(invalid, same, 4000));

    invalid = context;
    invalid.interaction = static_cast<SocialInteractionKind>(255);
    assert(!BuildSocialDialogueRequest(invalid, same));

    std::cout << "HumanLike social dialogue request tests passed\n";
}
