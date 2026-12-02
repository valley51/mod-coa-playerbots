#include "training/TrainingArenaManager.h"
#include "BotAI.h"
#include "BotMgr.h"
#include "BotTalentBuilds.h"
#include "BotWorldBehavior.h"
#include "WorldBrain.h"
#include "humanlike/MemoryLedger.h"
#include "humanlike/ModelRuntime.h"
#include "humanlike/LocalModelHttpTransport.h"
#include "humanlike/LocalModelProvider.h"
#include "humanlike/ModelAdvisoryInbox.h"
#include "humanlike/SocialDialogueConsumer.h"
#include "humanlike/SocialChatPolicy.h"
#include "humanlike/SocialChatPendingQueue.h"
#include "humanlike/SocialDialogueRequest.h"
#include "world/WorldBrainState.h"
#include "DangerMap.h"
#include "world/encounters/WorldEncounterDirector.h"
#include "Config.h"
#include "Creature.h"
#include "Map.h"
#include "Unit.h"
#include "KillRewarder.h"
#include "Log.h"
#include "Group.h"
#include "Chat.h"
#include "ObjectAccessor.h"
#include "WorldPacket.h"
#include "Player.h"
#include "QuestDef.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "StringFormat.h"
#include "WorldScript.h"
#include "engine/SpecStrategyRegistry.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace
{
    void StartHumanLikeLocalModelIfEnabled()
    {
        if (!sConfigMgr->GetOption<bool>("CoaBots.HumanLike.Model.Enable", false))
            return;

        // Process-lifetime transport: worker providers retain a reference and are
        // joined by Runtime::Shutdown before worldserver teardown.
        static auto* transport = new HumanLike::LoopbackLocalModelHttpTransport();

        HumanLike::LocalModelConfig config;
        config.enabled = true;
        config.endpoint = "http://127.0.0.1:11434/api/generate";
        config.model = "llama3.2:3b";
        config.timeoutMs = std::min<std::uint32_t>(
            30000, std::max<std::uint32_t>(250,
                sConfigMgr->GetOption<std::uint32_t>(
                    "CoaBots.HumanLike.Model.TimeoutMs", 5000)));

        std::uint32_t const configuredWorkers =
            sConfigMgr->GetOption<std::uint32_t>(
                "CoaBots.HumanLike.Model.Workers", 1);
        std::size_t const workerCount = std::min<std::size_t>(
            HumanLike::ModelWorkerPool::MAX_WORKERS,
            std::max<std::uint32_t>(1, std::min<std::uint32_t>(configuredWorkers, 4)));

        std::vector<std::unique_ptr<HumanLike::IModelProvider>> providers;
        providers.reserve(workerCount);
        for (std::size_t i = 0; i < workerCount; ++i)
            providers.emplace_back(
                std::make_unique<HumanLike::LocalModelProvider>(config, *transport));

        bool const started = HumanLike::GlobalModelRuntime().Start(
            std::move(providers),
            [](HumanLike::ModelCompletion const& completion)
            {
                // This is a bounded text-only inbox. No Player/Map pointers are
                // captured, and no game state is mutated by model output.
                HumanLike::GlobalModelAdvisoryInbox().Store(
                    completion, HumanLike::ModelWorkerPool::NowMs());
            });

        if (!started)
            LOG_WARN("module.coa-playerbots",
                "HumanLike local model was enabled in config but its worker runtime failed to start.");
        else
            LOG_INFO("module.coa-playerbots",
                "HumanLike local model advisory runtime started with {} worker(s).",
                workerCount);
    }
}


namespace
{
    void ProcessPendingHumanChatResponses()
    {
        if (!HumanLike::GlobalModelRuntime().IsEnabled() ||
            !sConfigMgr->GetOption<bool>("CoaBots.HumanLike.SocialChat.Enable", false))
            return;

        std::uint64_t const nowMs = HumanLike::ModelWorkerPool::NowMs();
        for (std::size_t processed = 0; processed < 16; ++processed)
        {
            HumanLike::PendingHumanChatResponse pending;
            if (!HumanLike::GlobalSocialChatPendingQueue().Pop(pending))
                break;
            if (pending.expiresAtMs <= nowMs)
                continue;

            Player* human = ObjectAccessor::FindPlayer(pending.playerGuid);
            if (!human || !human->IsInWorld() || !human->IsAlive() ||
                human->IsInCombat() || !human->GetSession() ||
                BotMgr::IsBotAccountId(human->GetSession()->GetAccountId()) ||
                !human->GetGroup())
            {
                HumanLike::GlobalSocialChatPendingQueue().Forget(pending.playerGuid);
                HumanLike::GlobalSocialChatRequestGate().Forget(pending.playerGuid.GetCounter());
                continue;
            }

            Group* group = human->GetGroup();
            Player* bot = nullptr;
            WorldBrainInternal::BrainState* brain = nullptr;

            if (!pending.requestSubmitted)
            {
                std::uint8_t selectedSociability = 0;
                for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
                {
                    Player* candidate = itr->GetSource();
                    if (!candidate || candidate == human || !candidate->IsInWorld() ||
                        !candidate->IsAlive() || candidate->IsInCombat() ||
                        candidate->GetMap() != human->GetMap() ||
                        group->GetMemberGroup(candidate->GetGUID()) !=
                            group->GetMemberGroup(human->GetGUID()) ||
                        !candidate->GetSession() ||
                        !BotMgr::IsBotAccountId(candidate->GetSession()->GetAccountId()))
                        continue;

                    WorldBrainInternal::BrainState* candidateBrain =
                        WorldBrainInternal::FindState(candidate->GetGUID());
                    if (!candidateBrain)
                        continue;
                    std::uint8_t const sociability = static_cast<std::uint8_t>(
                        std::min<unsigned>(100, candidateBrain->persona.sociability));
                    if (!HumanLike::ShouldBotRespondToHumanChat(
                        HumanLike::HumanChatIntent::Question, sociability))
                    {
                        // Thanks/greeting/help intent is already captured in pending;
                        // the common eligibility threshold is the same for each intent.
                        if (sociability < 20)
                            continue;
                    }

                    if (!bot || sociability > selectedSociability ||
                        (sociability == selectedSociability &&
                            candidate->GetGUID() < bot->GetGUID()))
                    {
                        bot = candidate;
                        brain = candidateBrain;
                        selectedSociability = sociability;
                    }
                }

                if (!bot || !brain)
                {
                    HumanLike::GlobalSocialChatPendingQueue().Requeue(pending);
                    continue;
                }

                std::uint64_t const botGuid = bot->GetGUID().GetCounter();
                std::uint64_t const playerGuid = human->GetGUID().GetCounter();
                if (!HumanLike::GlobalSocialChatRequestGate().TryAcquire(
                    botGuid, playerGuid, nowMs))
                    continue;

                HumanLike::SocialDialogueContext context;
                context.botGuid = botGuid;
                context.counterpartyGuid = playerGuid;
                context.nowMs = nowMs;
                context.mapId = bot->GetMapId();
                context.zoneId = bot->GetZoneId();
                context.botLevel = bot->GetLevel();
                context.sociability = selectedSociability;
                context.interaction = pending.interaction;
                context.counterparty = HumanLike::SocialCounterpartyKind::RealPlayer;
                context.locale = HumanLike::ModelLocale::EnUS;

                HumanLike::RelationshipRecord relationship;
                if (HumanLike::GlobalMemoryLedger().Relationship(
                    botGuid, playerGuid, relationship))
                {
                    context.relationshipAffinity = static_cast<std::uint16_t>(
                        std::clamp(relationship.scores.affinity, 0, 100));
                    context.relationshipTrust = static_cast<std::uint16_t>(
                        std::clamp(relationship.scores.trust, 0, 100));
                    context.relationshipConflict = static_cast<std::uint16_t>(
                        std::clamp(relationship.scores.conflict, 0, 100));
                }

                HumanLike::ModelRequest request;
                if (!HumanLike::BuildSocialDialogueRequest(context, request))
                    continue;
                HumanLike::ModelEnqueueResult const enqueueResult =
                    HumanLike::GlobalModelRuntime().Submit(std::move(request), nowMs);
                if (enqueueResult != HumanLike::ModelEnqueueResult::Queued &&
                    enqueueResult != HumanLike::ModelEnqueueResult::Coalesced)
                    continue;

                pending.botGuid = bot->GetGUID();
                pending.requestSubmitted = true;
                pending.expiresAtMs = context.nowMs + 4000;
                HumanLike::GlobalSocialChatPendingQueue().Requeue(pending);
                continue;
            }

            bot = ObjectAccessor::FindPlayer(pending.botGuid);
            if (!bot || !bot->IsInWorld() || !bot->IsAlive() ||
                bot->IsInCombat() || !bot->GetSession() ||
                !BotMgr::IsBotAccountId(bot->GetSession()->GetAccountId()) ||
                bot->GetGroup() != group || bot->GetMap() != human->GetMap() ||
                group->GetMemberGroup(bot->GetGUID()) !=
                    group->GetMemberGroup(human->GetGUID()))
            {
                HumanLike::GlobalSocialChatPendingQueue().Forget(pending.botGuid);
                HumanLike::GlobalSocialChatPendingQueue().Forget(pending.playerGuid);
                continue;
            }

            brain = WorldBrainInternal::FindState(bot->GetGUID());
            if (!brain)
                continue;

            HumanLike::SocialDialogueContext context;
            context.botGuid = bot->GetGUID().GetCounter();
            context.counterpartyGuid = human->GetGUID().GetCounter();
            context.nowMs = nowMs;
            context.mapId = bot->GetMapId();
            context.zoneId = bot->GetZoneId();
            context.botLevel = bot->GetLevel();
            context.sociability = static_cast<std::uint8_t>(
                std::min<unsigned>(100, brain->persona.sociability));
            context.interaction = pending.interaction;
            context.counterparty = HumanLike::SocialCounterpartyKind::RealPlayer;
            context.locale = HumanLike::ModelLocale::EnUS;

            HumanLike::RelationshipRecord relationship;
            if (HumanLike::GlobalMemoryLedger().Relationship(
                context.botGuid, context.counterpartyGuid, relationship))
            {
                context.relationshipAffinity = static_cast<std::uint16_t>(
                    std::clamp(relationship.scores.affinity, 0, 100));
                context.relationshipTrust = static_cast<std::uint16_t>(
                    std::clamp(relationship.scores.trust, 0, 100));
                context.relationshipConflict = static_cast<std::uint16_t>(
                    std::clamp(relationship.scores.conflict, 0, 100));
            }

            HumanLike::ModelResult result;
            if (!HumanLike::GlobalSocialDialogueConsumer().TryConsume(
                HumanLike::GlobalModelAdvisoryInbox(), context, result))
            {
                HumanLike::GlobalSocialChatPendingQueue().Requeue(pending);
                continue;
            }

            std::string message = result.text;
            if (!sScriptMgr->OnPlayerCanUseChat(
                bot, CHAT_MSG_PARTY, LANG_UNIVERSAL, message, group) ||
                message.empty() || message.size() > 240)
                continue;

            WorldPacket packet;
            ChatHandler::BuildChatPacket(
                packet, CHAT_MSG_PARTY, LANG_UNIVERSAL, bot, nullptr, message);
            group->BroadcastPacket(
                &packet, false, group->GetMemberGroup(bot->GetGUID()));
            sScriptMgr->OnPlayerAfterChat(
                bot, CHAT_MSG_PARTY, LANG_UNIVERSAL, message, group);

            WorldBrainInternal::NoteEvent(*brain, Acore::StringFormat("replied to {}", human->GetName()));
            HumanLike::GlobalMemoryLedger().Record(
                context.botGuid, HumanLike::MemoryEventType::DialogueInteraction,
                static_cast<std::uint32_t>(pending.interaction),
                context.counterpartyGuid, 1, HumanLike::MemoryImportance::Normal);
        }
    }
}
class coa_playerbots_worldscript : public WorldScript
{
public:
    coa_playerbots_worldscript() : WorldScript("coa_playerbots_worldscript", { WORLDHOOK_ON_UPDATE, WORLDHOOK_ON_STARTUP, WORLDHOOK_ON_SHUTDOWN }) { }

    void OnUpdate(uint32 diff) override
    {
        CoaTraining::Update(diff);
        sBotMgr->Update(diff);
        HumanLike::GlobalModelRuntime().Update(HumanLike::ModelWorkerPool::NowMs(), 32);
        ProcessPendingHumanChatResponses();
        HumanLike::GlobalMemoryLedger().Update(diff);
    }

    // Called by the world server's main function as soon as the world loop has ended, while the databases are still
    // open and the maps still exist: the one moment every companion can be saved and taken out of the world. (The
    // core also has a "log the bots out" call in its kick-all-players pass, but that one is compiled in only for the
    // upstream playerbots module, which brings a database of its own that this server does not use.)
    void OnShutdown() override
    {
        CoaTraining::Shutdown();
        HumanLike::GlobalModelRuntime().Shutdown();
        HumanLike::GlobalModelAdvisoryInbox().Clear();
        HumanLike::GlobalSocialDialogueConsumer().Clear();
        HumanLike::GlobalSocialChatRequestGate().Clear();
        HumanLike::GlobalSocialChatPendingQueue().Clear();
        if (!sBotMgr->BotsEnabled())
            return;
        WorldEncounterDirector::ResetAll();
        HumanLike::GlobalMemoryLedger().Shutdown();
        sBotMgr->LogoutAllBots();
    }

    // User-requested standing behavior: every known bot character logs itself back in on
    // worldserver startup instead of needing a manual `.botcmd spawnbot`/`spawnrandom`/
    // `spawnleveled` after every restart. Gated behind CoaBots.AutoLoginOnStartup so a
    // dev/test session can still boot clean (no bots) when that's what's actually wanted.
    void OnStartup() override
    {
        CoaTraining::Initialize();
        HumanLike::GlobalModelRuntime().Initialize();
        if (!sBotMgr->BotsEnabled())
            return;

        BotTalentBuilds::Initialize();
        BotAI::SpecStrategyRegistry::Validate();
        sBotMgr->LoadGuildGatherOrders();
        BotAI::LoadGatherLootData();
        BotWorldBehavior::LoadConfig();
        // Quest knowledge base, objective handlers' config: built once, after the world loaded.
        WorldBrain::Initialize();
        DangerMap::Initialize();
        WorldEncounterDirector::LoadConfig();
        HumanLike::GlobalMemoryLedger().Initialize();
        StartHumanLikeLocalModelIfEnabled();

        if (sConfigMgr->GetOption<bool>("CoaBots.AutoLoginOnStartup", false))
            sBotMgr->QueueAllBotsForAutoLogin();
    }
};

class coa_playerbots_playerscript : public PlayerScript
{
public:
    coa_playerbots_playerscript() : PlayerScript("coa_playerbots_playerscript", {
        PLAYERHOOK_ON_REWARD_KILL_REWARDER, PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_PLAYER_KILLED_BY_CREATURE, PLAYERHOOK_ON_PLAYER_JUST_DIED,
        PLAYERHOOK_ON_MAP_CHANGED, PLAYERHOOK_ON_PLAYER_ENTER_COMBAT,
        PLAYERHOOK_ON_PLAYER_QUEST_ACCEPT, PLAYERHOOK_ON_PLAYER_COMPLETE_QUEST,
        PLAYERHOOK_ON_QUEST_ABANDON,
        PLAYERHOOK_ON_PLAYER_RESURRECT, PLAYERHOOK_ON_AFTER_GROUP_CHAT
    }) { }

    void OnPlayerAfterChat(
        Player* player, uint32 type, uint32 /*language*/,
        std::string const& message, Group* group) override
    {
        if (!player || !group || !player->GetSession() ||
            !sBotMgr->BotsEnabled() ||
            !HumanLike::GlobalModelRuntime().IsEnabled() ||
            !sConfigMgr->GetOption<bool>("CoaBots.HumanLike.SocialChat.Enable", false))
            return;

        if (type != CHAT_MSG_PARTY && type != CHAT_MSG_PARTY_LEADER)
            return;
        if (BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;

        HumanLike::HumanChatIntent const intent =
            HumanLike::ClassifyHumanChat(message);
        if (intent == HumanLike::HumanChatIntent::Ignore)
            return;

        Player* selectedBot = nullptr;
        WorldBrainInternal::BrainState* selectedBrain = nullptr;
        std::uint8_t selectedSociability = 0;
        uint64 const playerGuid = player->GetGUID().GetCounter();

        // At most one companion answers a human message. Prefer the most sociable
        // eligible bot in the sender's subgroup; ties are resolved by GUID.
        for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
        {
            Player* candidate = itr->GetSource();
            if (!candidate || candidate == player || !candidate->IsInWorld() ||
                !candidate->IsAlive() || candidate->IsInCombat() ||
                candidate->GetMap() != player->GetMap() ||
                group->GetMemberGroup(candidate->GetGUID()) !=
                    group->GetMemberGroup(player->GetGUID()) ||
                !candidate->GetSession() ||
                !BotMgr::IsBotAccountId(candidate->GetSession()->GetAccountId()))
                continue;

            WorldBrainInternal::BrainState* brain =
                WorldBrainInternal::FindState(candidate->GetGUID());
            if (!brain)
                continue;

            std::uint8_t const sociability = static_cast<std::uint8_t>(
                std::min<unsigned>(100, brain->persona.sociability));
            if (!HumanLike::ShouldBotRespondToHumanChat(intent, sociability))
                continue;

            if (!selectedBot || sociability > selectedSociability ||
                (sociability == selectedSociability &&
                    candidate->GetGUID() < selectedBot->GetGUID()))
            {
                selectedBot = candidate;
                selectedBrain = brain;
                selectedSociability = sociability;
            }
        }

        if (!selectedBot || !selectedBrain)
            return;

        std::uint64_t const nowMs = HumanLike::ModelWorkerPool::NowMs();
        std::uint64_t const botGuid = selectedBot->GetGUID().GetCounter();
        if (!HumanLike::GlobalSocialChatRequestGate().TryAcquire(
            botGuid, playerGuid, nowMs))
            return;

        HumanLike::SocialDialogueContext context;
        context.botGuid = botGuid;
        context.counterpartyGuid = playerGuid;
        context.nowMs = nowMs;
        context.mapId = selectedBot->GetMapId();
        context.zoneId = selectedBot->GetZoneId();
        context.botLevel = selectedBot->GetLevel();
        context.sociability = selectedSociability;
        context.interaction = HumanLike::ToSocialInteraction(intent);
        context.counterparty = HumanLike::SocialCounterpartyKind::RealPlayer;
        context.locale = HumanLike::ModelLocale::EnUS;

        HumanLike::RelationshipRecord relationship;
        if (HumanLike::GlobalMemoryLedger().Relationship(
            botGuid, playerGuid, relationship))
        {
            context.relationshipAffinity = static_cast<std::uint16_t>(
                std::clamp(relationship.scores.affinity, 0, 100));
            context.relationshipTrust = static_cast<std::uint16_t>(
                std::clamp(relationship.scores.trust, 0, 100));
            context.relationshipConflict = static_cast<std::uint16_t>(
                std::clamp(relationship.scores.conflict, 0, 100));
        }

        HumanLike::ModelRequest request;
        if (!HumanLike::BuildSocialDialogueRequest(context, request))
            return;

        // The raw human message is deliberately not copied into the model request.
        // Only the locally classified intent and bounded relationship/game context
        // are submitted to the worker pool.
        HumanLike::ModelEnqueueResult const enqueueResult =
            HumanLike::GlobalModelRuntime().Submit(std::move(request), nowMs);
        if (enqueueResult != HumanLike::ModelEnqueueResult::Queued &&
            enqueueResult != HumanLike::ModelEnqueueResult::Coalesced)
            return;

        HumanLike::PendingHumanChatResponse pending;
        pending.botGuid = selectedBot->GetGUID();
        pending.playerGuid = player->GetGUID();
        pending.interaction = context.interaction;
        pending.expiresAtMs = context.nowMs + 4000;
        HumanLike::GlobalSocialChatPendingQueue().Push(pending);

    }

    void OnPlayerLogout(Player* player) override
    {
        if (!sBotMgr->BotsEnabled() || !player)
            return;
        HumanLike::GlobalSocialChatPendingQueue().Forget(player->GetGUID());
        HumanLike::GlobalSocialChatRequestGate().Forget(player->GetGUID().GetCounter());
        if (BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
        {
            uint64 const botGuid = player->GetGUID().GetCounter();
            HumanLike::GlobalModelRuntime().CancelBot(botGuid);
            HumanLike::GlobalModelAdvisoryInbox().CancelBot(botGuid);
            HumanLike::GlobalSocialDialogueConsumer().ForgetBot(botGuid);
        }
        WorldEncounterDirector::OnPlayerLogout(player->GetGUID());
    }

    // One line per bot death, so what kills the open-world bots can be counted instead of guessed: the killer, its level
    // against the bot's, how many creatures were on the bot, where. Runs on a map thread and only reads and logs.
    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        if (!killer || !killed || !BotMgr::IsBotAccountId(killed->GetSession()->GetAccountId()))
            return;

        CreatureTemplate const* cinfo = killer->GetCreatureTemplate();
        Group const* group = killed->GetGroup();
        LOG_INFO("module.coa-playerbots", "BotDeath: '{}' (class {}, level {}, {} max hp) killed by '{}' (entry {}, level {}, rank {}, {} attackers) on map {} zone {} at ({:.0f} {:.0f} {:.0f}), group of {}, in combat {}.",
            killed->GetName(), uint32(killed->getClass()), uint32(killed->GetLevel()), killed->GetMaxHealth(), killer->GetName(), killer->GetEntry(),
            uint32(killer->GetLevel()), cinfo ? uint32(cinfo->rank) : 0u, killed->getAttackers().size(), killed->GetMapId(), killed->GetZoneId(),
            killed->GetPositionX(), killed->GetPositionY(), killed->GetPositionZ(), group ? group->GetMembersCount() : 1u, killed->IsInCombat());
    }

    void OnPlayerJustDied(Player* player) override
    {
        if (!player)
            return;
        HumanLike::GlobalSocialChatPendingQueue().Forget(player->GetGUID());
        HumanLike::GlobalSocialChatRequestGate().Forget(player->GetGUID().GetCounter());
        if (!BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;

        uint64 const botGuid = player->GetGUID().GetCounter();
        HumanLike::GlobalModelRuntime().CancelBot(botGuid);
        HumanLike::GlobalModelAdvisoryInbox().CancelBot(botGuid);
        HumanLike::GlobalSocialDialogueConsumer().ForgetBot(botGuid);
        DangerMap::NoteDeath(player->GetMapId(), player->GetPositionX(), player->GetPositionY());
        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::Death, player->GetMapId(), 0, 1,
            HumanLike::MemoryImportance::Critical);
        LOG_INFO("module.coa-playerbots", "BotDeath: '{}' (class {}, level {}) died on map {} zone {} at ({:.0f} {:.0f} {:.0f}), underwater {}, attackers {}, in combat {}.",
            player->GetName(), uint32(player->getClass()), uint32(player->GetLevel()), player->GetMapId(), player->GetZoneId(),
            player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->IsUnderWater(), player->getAttackers().size(), player->IsInCombat());
    }

    void OnPlayerQuestAccept(Player* player, Quest const* quest) override
    {
        if (!player || !quest || !BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;
        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::QuestAccepted, quest->GetQuestId(), 0, 1,
            HumanLike::MemoryImportance::Normal);
    }

    void OnPlayerQuestAbandon(Player* player, uint32 questId) override
    {
        if (!player || !BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;
        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::QuestAbandoned, questId, 0, 1,
            HumanLike::MemoryImportance::Normal);
    }

    void OnPlayerCompleteQuest(Player* player, Quest const* quest) override
    {
        if (!player || !quest || !BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;
        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::QuestCompleted, quest->GetQuestId(), 0, 1,
            HumanLike::MemoryImportance::High);
    }

    void OnPlayerResurrect(Player* player, float /*restorePercent*/, bool& /*applySickness*/) override
    {
        if (!player || !BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;
        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::Resurrected, 0, 0, 1,
            HumanLike::MemoryImportance::High);
        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::PlayerWasHelped, 0, 0, 1,
            HumanLike::MemoryImportance::High);
    }

    void OnPlayerMapChanged(Player* player) override
    {
        if (!player)
            return;
        HumanLike::GlobalSocialChatPendingQueue().Forget(player->GetGUID());
        HumanLike::GlobalSocialChatRequestGate().Forget(player->GetGUID().GetCounter());
        if (!BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;

        // A result based on the previous map/context must never be applied after a transfer.
        uint64 const botGuid = player->GetGUID().GetCounter();
        HumanLike::GlobalModelRuntime().CancelBot(botGuid);
        HumanLike::GlobalModelAdvisoryInbox().CancelBot(botGuid);
        HumanLike::GlobalSocialDialogueConsumer().ForgetBot(botGuid);

        Map* map = player->GetMap();
        if (!map || !(map->IsDungeon() || map->IsRaid()))
            return;

        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::DungeonEntered, map->GetId(), 0, 1,
            HumanLike::MemoryImportance::Normal);
    }

    void OnPlayerEnterCombat(Player* player, Unit* enemy) override
    {
        if (!player || !enemy || !BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
            return;

        Map* map = player->GetMap();
        Creature* creature = enemy->ToCreature();
        if (!map || !(map->IsDungeon() || map->IsRaid()) || !creature)
            return;

        CreatureTemplate const* info = creature->GetCreatureTemplate();
        if (!info || !(info->HasFlagsExtra(CREATURE_FLAG_EXTRA_DUNGEON_BOSS) || info->rank == CREATURE_ELITE_WORLDBOSS))
            return;

        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
            HumanLike::MemoryEventType::BossAttempt, info->Entry, 0, 1,
            HumanLike::MemoryImportance::High);
    }

    void OnPlayerRewardKillRewarder(Player* player, KillRewarder* rewarder, bool isDungeon, float& /*rate*/) override
    {
        if (!sBotMgr->BotsEnabled() || !player || !rewarder)
            return;

        Unit* victim = rewarder->GetVictim();
        if (!victim)
            return;

        if (Player* victimPlayer = victim->ToPlayer())
        {
            bool const killerIsBot = BotMgr::IsBotAccountId(player->GetSession()->GetAccountId());
            bool const victimIsBot = BotMgr::IsBotAccountId(victimPlayer->GetSession()->GetAccountId());
            if (killerIsBot)
                HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
                    HumanLike::MemoryEventType::PvPConflict, 0, victimPlayer->GetGUID().GetCounter(), 1,
                    HumanLike::MemoryImportance::Critical);
            if (victimIsBot)
                HumanLike::GlobalMemoryLedger().Record(victimPlayer->GetGUID().GetCounter(),
                    HumanLike::MemoryEventType::PvPConflict, 0, player->GetGUID().GetCounter(), 1,
                    HumanLike::MemoryImportance::Critical);

            BotMgr::KillEvent pvpEvent;
            pvpEvent.killer = player->GetGUID();
            pvpEvent.victim = victimPlayer->GetGUID();
            sBotMgr->PostKillEvent(pvpEvent);
            return;
        }

        Creature* creature = victim->ToCreature();
        if (!creature)
            return;

        // This hook runs on a map thread. Only read what belongs to this creature's own map here and
        // hand the rest to the world thread through the bot manager's locked queue.
        BotMgr::KillEvent event;
        event.killer = player->GetGUID();
        event.victim = creature->GetGUID();

        // In auto-dungeon mode, if this creature was a dungeon boss, record it as cleared
        if (creature->GetMap() && (creature->GetMap()->IsDungeon() || creature->GetMap()->IsRaid()))
        {
            if (CreatureTemplate const* cinfo = creature->GetCreatureTemplate())
            {
                if (cinfo->HasFlagsExtra(CREATURE_FLAG_EXTRA_DUNGEON_BOSS) || cinfo->rank == CREATURE_ELITE_WORLDBOSS)
                {
                    if (BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
                        HumanLike::GlobalMemoryLedger().Record(player->GetGUID().GetCounter(),
                            HumanLike::MemoryEventType::BossCleared, cinfo->Entry, 0, isDungeon ? 2u : 1u,
                            HumanLike::MemoryImportance::Critical);
                    Group* group = player->GetGroup();
                    event.bossLeader = group ? group->GetLeaderGUID() : player->GetGUID();
                    event.bossEntry = cinfo->Entry;
                }
            }
        }

        sBotMgr->PostKillEvent(event);
    }
};

void AddSC_coa_playerbots_worldscript()
{
    new coa_playerbots_worldscript();
    new coa_playerbots_playerscript();
}
