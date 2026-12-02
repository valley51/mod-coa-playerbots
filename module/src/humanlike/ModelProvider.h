#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_PROVIDER_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_PROVIDER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace HumanLike
{
    enum class ModelTask : std::uint8_t
    {
        DialogueCandidate,
        PersonaSummary,
        EncounterFlavor,
        OutcomeSummary
    };

    enum class ModelLocale : std::uint8_t
    {
        EnUS,
        ZhCN,
        ZhTW,
        FrFR,
        DeDE,
        EsES,
        PtBR,
        RuRU,
        KoKR
    };

    enum class ModelPriority : std::uint8_t
    {
        Background = 0,
        Normal = 1,
        Interactive = 2
    };

    enum class ModelProviderStatus : std::uint8_t
    {
        Success,
        Unavailable,
        Timeout,
        Cancelled,
        InvalidRequest,
        InternalError
    };

    struct ModelCancellation
    {
        std::shared_ptr<std::atomic_bool> flag = std::make_shared<std::atomic_bool>(false);

        bool IsCancelled() const
        {
            return !flag || flag->load(std::memory_order_relaxed);
        }

        void Cancel() const
        {
            if (flag)
                flag->store(true, std::memory_order_relaxed);
        }
    };

    // Built by trusted C++ code from allow-listed game state. Never place raw SQL,
    // executable commands, secrets, session pointers or unrestricted chat history here.
    struct ModelRequest
    {
        std::uint64_t requestId = 0;
        std::uint64_t botGuid = 0;
        std::uint64_t contextKey = 0;
        std::uint64_t createdAtMs = 0;
        std::uint64_t deadlineAtMs = 0;
        ModelTask task = ModelTask::DialogueCandidate;
        ModelLocale locale = ModelLocale::EnUS;
        ModelPriority priority = ModelPriority::Background;
        std::uint16_t maxResponseChars = 240;
        std::string contextJson;
        ModelCancellation cancellation;
    };

    // Deliberately text-only. There are no action, spell, movement, SQL, command,
    // target-selection or permission fields in a model result.
    struct ModelResult
    {
        std::uint64_t requestId = 0;
        ModelTask task = ModelTask::DialogueCandidate;
        ModelLocale locale = ModelLocale::EnUS;
        std::uint64_t generatedAtMs = 0;
        std::uint64_t expiresAtMs = 0;
        std::uint8_t confidence = 0;
        std::string text;
    };

    class IModelProvider
    {
    public:
        virtual ~IModelProvider() = default;

        // Implementations may block while talking to a local or remote model.
        // MUST be called only by a dedicated worker thread, never from World,
        // Map, BotAI, WorldBrain or PlayerScript callbacks.
        virtual ModelProviderStatus Generate(
            ModelRequest const& request,
            ModelResult& result) = 0;

        virtual char const* Name() const = 0;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_PROVIDER_H
