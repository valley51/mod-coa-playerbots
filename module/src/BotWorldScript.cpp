#include "training/TrainingArenaManager.h"
#include "BotAI.h"
#include "BotMgr.h"
#include "BotTalentBuilds.h"
#include "BotWorldBehavior.h"
#include "WorldBrain.h"
#include "humanlike/MemoryLedger.h"
#include "humanlike/TickLatencyWindow.h"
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
#include "DatabaseEnv.h"
#include "DatabaseScript.h"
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
#include <chrono>
#include <memory>
#include <string>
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
        config.endpoint = sConfigMgr->GetOption<std::string>(
            "CoaBots.HumanLike.Model.Endpoint",
            "http://127.0.0.1:11434/api/generate");
        config.model = sConfigMgr->GetOption<std::string>(
            "CoaBots.HumanLike.Model.Name", "llama3.2:3b");
        config.timeoutMs = std::min<std::uint32_t>(
            30000, std::max<std::uint32_t>(250,
                sConfigMgr->GetOption<std::uint32_t>(
                    "CoaBots.HumanLike.Model.TimeoutMs", 10000)));
        config.maxRequestBytes = std::min<std::uint32_t>(
            32768, std::max<std::uint32_t>(1024,
                sConfigMgr->GetOption<std::uint32_t>(
                    "CoaBots.HumanLike.Model.MaxRequestBytes", 8192)));
        config.maxResponseBytes = std::min<std::uint32_t>(
            16384, std::max<std::uint32_t>(256,
                sConfigMgr->GetOption<std::uint32_t>(
                    "CoaBots.HumanLike.Model.MaxResponseBytes", 4096)));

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
                bool const stored = HumanLike::GlobalModelAdvisoryInbox().Store(
                    completion, HumanLike::ModelWorkerPool::NowMs());
                if (!stored && completion.status == HumanLike::ModelProviderStatus::Success)
                    LOG_WARN("module.coa-playerbots",
                        "HumanLike model completion was not retained by the advisory inbox.");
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
    std::uint32_t HumanLikeDialogueRequestLifetimeMs()
    {
        // Dialogue requests are capped at 10s by the request builder. Match the
        // request deadline to the configured provider timeout so a valid slow
        // local inference is not discarded by a shorter hard-coded pending TTL.
        return std::min<std::uint32_t>(10000, std::max<std::uint32_t>(
            500, sConfigMgr->GetOption<std::uint32_t>(
                "CoaBots.HumanLike.Model.TimeoutMs", 10000)));
    }

    void ProcessPendingHumanChatResponses()
    {
        if (!HumanLike::GlobalModelRuntime().IsEnabled() ||
            !sConfigMgr->GetOption<bool>("CoaBots.HumanLike.SocialChat.Enable", false))
            return;

        std::uint64_t const nowMs = HumanLike::ModelWorkerPool::NowMs();
        // Process only events that were already queued at tick entry. Items
        // requeued while waiting for a model result must not be popped repeatedly
        // in the same World update.
        std::size_t const pendingAtStart = std::min<std::size_t>(
            16, HumanLike::GlobalSocialChatPendingQueue().Size());
        for (std::size_t processed = 0; processed < pendingAtStart; ++processed)
        {
            HumanLike::PendingHumanChatResponse pending;
            if (!HumanLike::GlobalSocialChatPendingQueue().Pop(pending))
                break;
            if (pending.expiresAtMs <= nowMs)
                continue;

            Player* human = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(static_cast<ObjectGuid::LowType>(pending.playerGuid)));
            if (!human || !human->IsInWorld() || !human->IsAlive() ||
                human->IsInCombat() || !human->GetSession() ||
                BotMgr::IsBotAccountId(human->GetSession()->GetAccountId()) ||
                !human->GetGroup())
            {
                HumanLike::GlobalSocialChatPendingQueue().Forget(pending.playerGuid);
                HumanLike::GlobalSocialChatRequestGate().Forget(pending.playerGuid);
                continue;
            }

            Group* group = human->GetGroup();
            Player* bot = nullptr;
            BrainState* brain = nullptr;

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

                    BrainState* candidateBrain =
                        WorldBrainInternal::FindState(candidate->GetGUID());
                    if (!candidateBrain)
                        continue;
                    std::uint8_t const sociability = static_cast<std::uint8_t>(
                        std::min<unsigned>(100, candidateBrain->persona.sociability));
                    if (sociability < 20)
                        continue;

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
                context.locale = pending.locale;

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
                    context.relationshipTier = HumanLike::Classify(relationship.scores);
                }
                std::uint64_t const historyCount =
                    HumanLike::GlobalMemoryLedger().ConversationCount(
                        context.botGuid, context.counterpartyGuid);
                context.conversationCount = static_cast<std::uint16_t>(
                    std::min<std::uint64_t>(1000, historyCount));

                HumanLike::ModelRequest request;
                if (!HumanLike::BuildSocialDialogueRequest(
                    context, request, HumanLikeDialogueRequestLifetimeMs()))
                    continue;
                std::uint64_t const requestDeadlineMs = request.deadlineAtMs;
                HumanLike::ModelEnqueueResult const enqueueResult =
                    HumanLike::GlobalModelRuntime().Submit(std::move(request), nowMs);
                if (enqueueResult != HumanLike::ModelEnqueueResult::Queued &&
                    enqueueResult != HumanLike::ModelEnqueueResult::Coalesced)
                    continue;

                pending.botGuid = bot->GetGUID().GetCounter();
                pending.requestSubmitted = true;
                // Keep the waiter alive through the exact model request deadline,
                // plus a small world-thread delivery grace period.
                pending.expiresAtMs = requestDeadlineMs > UINT64_MAX - 1000
                    ? UINT64_MAX : requestDeadlineMs + 1000;
                HumanLike::GlobalSocialChatPendingQueue().Requeue(pending);
                continue;
            }

            bot = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(static_cast<ObjectGuid::LowType>(pending.botGuid)));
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
            context.locale = pending.locale;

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
                context.relationshipTier = HumanLike::Classify(relationship.scores);
            }
            std::uint64_t const historyCount =
                    HumanLike::GlobalMemoryLedger().ConversationCount(
                        context.botGuid, context.counterpartyGuid);
                context.conversationCount = static_cast<std::uint16_t>(
                    std::min<std::uint64_t>(1000, historyCount));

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
        auto const tickStarted = std::chrono::steady_clock::now();
        CoaTraining::Update(diff);
        sBotMgr->Update(diff);
        HumanLike::GlobalModelRuntime().Update(HumanLike::ModelWorkerPool::NowMs(), 32);
        ProcessPendingHumanChatResponses();
        HumanLike::GlobalMemoryLedger().Update(diff);

        auto const tickElapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - tickStarted).count();
        _worldTickLatency.Add(static_cast<std::uint64_t>(
            std::max<std::int64_t>(0, tickElapsedUs)));
        UpdateHumanLikeModelDiagnostics(diff);
    }

private:
    void UpdateHumanLikeModelDiagnostics(uint32 diff)
    {
        constexpr uint32 DIAGNOSTICS_INTERVAL_MS = 60000;
        _modelDiagnosticsElapsedMs = std::min<uint32>(
            DIAGNOSTICS_INTERVAL_MS,
            _modelDiagnosticsElapsedMs + std::min<uint32>(diff, DIAGNOSTICS_INTERVAL_MS));
        if (_modelDiagnosticsElapsedMs < DIAGNOSTICS_INTERVAL_MS)
            return;
        _modelDiagnosticsElapsedMs = 0;

        uint32 const onlineBotCount = sBotMgr ? sBotMgr->GetOnlineBotCount() : 0;
        HumanLike::TickLatencySnapshot const tick = _worldTickLatency.Snapshot();
        LOG_INFO("module.coa-playerbots",
            "Bot WorldScript update latency (last {} samples, overwritten={}): min={}us p50={}us p95={}us p99={}us max={}us online_bots={}",
            tick.samples, tick.overwritten, tick.minUs, tick.p50Us, tick.p95Us, tick.p99Us, tick.maxUs,
            onlineBotCount);
        _worldTickLatency.Clear();

        if (!HumanLike::GlobalModelRuntime().IsEnabled())
            return;

        HumanLike::ModelRuntimeMetrics const metrics =
            HumanLike::GlobalModelRuntime().Metrics();
        HumanLike::ModelAdvisoryInboxMetrics const inboxMetrics =
            HumanLike::GlobalModelAdvisoryInbox().Metrics();
        LOG_INFO("module.coa-playerbots",
            "HumanLike model metrics: workers={}/{} active={}, queue_depth={}, "
            "queued={}, coalesced={}, rejected_full={}, expired={}, queue_max_depth={}, queue_capacity={}, "
            "cache_hits={}, completed={}, success={}, "
            "failures={}, invalid={}, provider_exceptions={}, cancelled={}, result_mailbox_depth={}, "
            "result_mailbox_dropped={}, delivered={}, invalidated={}, handler_exceptions={}, "
            "advisory_depth={}, advisory_stored={}, advisory_consumed={}, "
            "advisory_replaced={}, advisory_dropped_full={}, advisory_expired={}, advisory_rejected={}, "
            "mailbox_capacity={}, "
            "queue_wait_samples={}, queue_wait_overwritten={}, queue_wait_p50_us={}, queue_wait_p95_us={}, queue_wait_p99_us={}, "
            "provider_latency_samples={}, provider_latency_overwritten={}, provider_latency_p50_us={}, provider_latency_p95_us={}, provider_latency_p99_us={}, "
            "end_to_end_samples={}, end_to_end_overwritten={}, end_to_end_p50_us={}, end_to_end_p95_us={}, end_to_end_p99_us={}",
            metrics.workers.activeWorkers, metrics.workers.workerCount,
            metrics.workers.running, metrics.queue.depth, metrics.queue.queued,
            metrics.queue.coalesced, metrics.queue.rejectedFull, metrics.queue.expired,
            metrics.queue.maxDepth, metrics.queueCapacity, metrics.queue.cacheHits,
            metrics.workers.completed, metrics.workers.providerSuccess,
            metrics.workers.providerFailures, metrics.workers.invalidResults,
            metrics.workers.providerExceptions, metrics.workers.cancelled, metrics.mailbox.depth,
            metrics.workers.mailboxDrops, metrics.delivered,
            metrics.invalidated, metrics.handlerExceptions,
            inboxMetrics.depth, inboxMetrics.stored, inboxMetrics.consumed,
            inboxMetrics.replaced, inboxMetrics.droppedFull,
            inboxMetrics.droppedExpired, inboxMetrics.rejected,
            metrics.mailboxCapacity,
            metrics.workers.queueWaitLatency.samples,
            metrics.workers.queueWaitLatency.overwritten,
            metrics.workers.queueWaitLatency.p50Us,
            metrics.workers.queueWaitLatency.p95Us,
            metrics.workers.queueWaitLatency.p99Us,
            metrics.workers.providerLatency.samples,
            metrics.workers.providerLatency.overwritten,
            metrics.workers.providerLatency.p50Us,
            metrics.workers.providerLatency.p95Us,
            metrics.workers.providerLatency.p99Us,
            metrics.workers.endToEndLatency.samples,
            metrics.workers.endToEndLatency.overwritten,
            metrics.workers.endToEndLatency.p50Us,
            metrics.workers.endToEndLatency.p95Us,
            metrics.workers.endToEndLatency.p99Us);
    }

    uint32 _modelDiagnosticsElapsedMs = 0;
    HumanLike::TickLatencyWindow _worldTickLatency;

public:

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

        std::uint64_t const nowMs = HumanLike::ModelWorkerPool::NowMs();
        std::uint64_t const playerGuid = player->GetGUID().GetCounter();
        if (!HumanLike::GlobalSocialChatRequestGate().TryAcquireIncoming(
            playerGuid, nowMs) ||
            !HumanLike::GlobalSocialChatRequestGate().TryAcquireGroupEvent(
                group->GetGUID().GetCounter(), nowMs))
            return;

        // Capture only GUID + locally classified intent. No Player/Group pointer and
        // no raw chat text crosses into the world-thread queue or model prompt.
        HumanLike::PendingHumanChatResponse pending;
        pending.playerGuid = player->GetGUID().GetCounter();
        pending.interaction = HumanLike::ToSocialInteraction(intent);
        pending.locale = HumanLike::DetectHumanChatLocale(message);
        pending.expiresAtMs = nowMs + 15000;
        HumanLike::GlobalSocialChatPendingQueue().Push(pending);
    }

    void OnPlayerLogout(Player* player) override
    {
        if (!sBotMgr->BotsEnabled() || !player)
            return;
        HumanLike::GlobalSocialChatPendingQueue().Forget(player->GetGUID().GetCounter());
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
    // against the bot's, how many creatures were on the bot, where.
    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        if (!killer || !killed || !BotMgr::IsBotAccountId(killed->GetSession()->GetAccountId()))
            return;

        if (!killer->GetCharmerOrOwnerPlayerOrPlayerItself())
            WorldBrain::NoteCreatureDeath(killed, killer->GetLevel());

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
        HumanLike::GlobalSocialChatPendingQueue().Forget(player->GetGUID().GetCounter());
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
        HumanLike::GlobalSocialChatPendingQueue().Forget(player->GetGUID().GetCounter());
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

class coa_playerbots_databasescript : public DatabaseScript
{
public:
    coa_playerbots_databasescript() : DatabaseScript("coa_playerbots_databasescript") { }

    void OnDatabaseSelectIndexLogout(Player* player, uint32& statementIndex, uint32& statementParam) override
    {
        if (!player || statementIndex != CHAR_UPD_ACCOUNT_ONLINE)
            return;
        ObjectGuid::LowType const guid = player->GetGUID().GetCounter();
        if (sBotMgr->FindBotPlayer(guid) == player)
        {
            statementIndex = CHAR_UPD_CHAR_OFFLINE;
            statementParam = guid;
        }
    }
};

void AddSC_coa_playerbots_worldscript()
{
    new coa_playerbots_worldscript();
    new coa_playerbots_playerscript();
    new coa_playerbots_databasescript();
}
