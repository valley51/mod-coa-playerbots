#ifndef COA_PLAYERBOTS_HUMANLIKE_LOCAL_MODEL_PROVIDER_H
#define COA_PLAYERBOTS_HUMANLIKE_LOCAL_MODEL_PROVIDER_H

#include "humanlike/ModelProvider.h"
#include "humanlike/ModelResultValidator.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <chrono>
#include <string>
#include <utility>

namespace HumanLike
{
    enum class LocalHttpStatus : std::uint8_t
    {
        Success,
        Timeout,
        Cancelled,
        Unavailable,
        InternalError
    };

    // Implemented by the platform HTTP adapter. Post must honor both timeoutMs
    // and the shared cancellation token; it is called only by ModelWorkerPool.
    class ILocalModelHttpTransport
    {
    public:
        virtual ~ILocalModelHttpTransport() = default;
        virtual LocalHttpStatus Post(
            std::string const& url,
            std::string const& body,
            std::uint32_t timeoutMs,
            ModelCancellation const& cancellation,
            std::string& responseBody) = 0;
    };

    struct LocalModelConfig
    {
        bool enabled = false; // opt-in: never enabled by default
        std::string endpoint = "http://127.0.0.1:11434/api/generate";
        std::string model = "llama3.2:3b";
        std::uint32_t timeoutMs = 5000;
        std::uint32_t maxRequestBytes = 8192;
        std::uint32_t maxResponseBytes = 4096;
    };

    class LocalModelProvider final : public IModelProvider
    {
    public:
        LocalModelProvider(LocalModelConfig config, ILocalModelHttpTransport& transport)
            : _config(std::move(config)), _transport(transport)
        {
        }

        ModelProviderStatus Generate(ModelRequest const& request, ModelResult& result) override
        {
            if (!_config.enabled || !IsSafeConfig() || !request.botGuid ||
                request.cancellation.IsCancelled() || request.deadlineAtMs <= request.createdAtMs ||
                request.contextJson.empty() || request.contextJson.size() > _config.maxRequestBytes ||
                ContainsSensitiveField(request.contextJson))
                return ModelProviderStatus::InvalidRequest;

            std::uint64_t const nowMs = NowMs();
            std::uint64_t const remaining = request.deadlineAtMs > nowMs
                ? request.deadlineAtMs - nowMs : 0;
            std::uint32_t const timeout = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(_config.timeoutMs, remaining));
            if (!timeout)
                return ModelProviderStatus::Timeout;

            std::string body = "{\"model\":\"" + EscapeJson(_config.model) +
                "\",\"stream\":false,\"prompt\":\"" +
                EscapeJson(BuildPrompt(request)) + "\"}";
            if (body.size() > _config.maxRequestBytes)
                return ModelProviderStatus::InvalidRequest;

            std::string response;
            LocalHttpStatus const http = _transport.Post(
                _config.endpoint, body, timeout, request.cancellation, response);
            if (request.cancellation.IsCancelled() || http == LocalHttpStatus::Cancelled)
                return ModelProviderStatus::Cancelled;
            if (http == LocalHttpStatus::Timeout)
                return ModelProviderStatus::Timeout;
            if (http == LocalHttpStatus::Unavailable)
                return ModelProviderStatus::Unavailable;
            if (http != LocalHttpStatus::Success)
                return ModelProviderStatus::InternalError;
            if (response.empty() || response.size() > _config.maxResponseBytes)
                return ModelProviderStatus::InvalidRequest;

            std::string text;
            if (!ExtractJsonString(response, "response", text) || text.empty() ||
                text.size() > std::min<std::size_t>(
                    request.maxResponseBytes, MaxTextBytes(request.task)))
                return ModelProviderStatus::InvalidRequest;

            result.requestId = request.requestId;
            result.task = request.task;
            result.locale = request.locale;
            result.generatedAtMs = NowMs();
            result.expiresAtMs = request.deadlineAtMs;
            result.confidence = 50;
            result.text = std::move(text);
            if (!ValidateModelResult(request, result, NowMs()))
            {
                result = {};
                return ModelProviderStatus::InvalidRequest;
            }
            return ModelProviderStatus::Success;
        }

        char const* Name() const override { return "local-ollama"; }

    private:
        static std::uint64_t NowMs()
        {
            return static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
        }

        bool IsSafeConfig() const
        {
            if (_config.endpoint.rfind("http://127.0.0.1:", 0) != 0 &&
                _config.endpoint.rfind("http://localhost:", 0) != 0)
                return false; // loopback only; no accidental cloud egress
            if (_config.endpoint.find_first_of("\r\n") != std::string::npos ||
                _config.model.empty() || _config.model.size() > 128 ||
                _config.timeoutMs == 0 || _config.timeoutMs > 30000 ||
                _config.maxRequestBytes == 0 || _config.maxRequestBytes > 32768 ||
                _config.maxResponseBytes == 0 || _config.maxResponseBytes > 16384)
                return false;
            return true;
        }

        static bool ContainsSensitiveField(std::string const& value)
        {
            std::string lower;
            lower.reserve(value.size());
            for (unsigned char ch : value)
                lower.push_back(static_cast<char>(std::tolower(ch)));
            static char const* const blocked[] = {
                "password", "passwd", "api_key", "apikey", "authorization",
                "access_token", "refresh_token", "secret", "\"email\""
            };
            for (char const* needle : blocked)
                if (lower.find(needle) != std::string::npos)
                    return true;
            return false;
        }

        static std::string EscapeJson(std::string const& value)
        {
            std::string out;
            out.reserve(value.size() + 8);
            for (unsigned char ch : value)
            {
                switch (ch)
                {
                    case '"': out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\n': out += "\\n"; break;
                    case '\r': out += "\\r"; break;
                    case '\t': out += "\\t"; break;
                    default:
                        if (ch < 0x20)
                            return {};
                        out.push_back(static_cast<char>(ch));
                }
            }
            return out;
        }

        static char const* LocaleCode(ModelLocale locale)
        {
            switch (locale)
            {
                case ModelLocale::EnUS: return "en-US";
                case ModelLocale::ZhCN: return "zh-CN";
                case ModelLocale::ZhTW: return "zh-TW";
                case ModelLocale::FrFR: return "fr-FR";
                case ModelLocale::DeDE: return "de-DE";
                case ModelLocale::EsES: return "es-ES";
                case ModelLocale::PtBR: return "pt-BR";
                case ModelLocale::RuRU: return "ru-RU";
                case ModelLocale::KoKR: return "ko-KR";
            }
            return "en-US";
        }

        static std::string BuildPrompt(ModelRequest const& request)
        {
            // contextJson is produced by trusted C++ serializers. It is bounded and
            // rejected if it contains fields commonly used for credentials or PII.
            return "Write exactly one brief, natural in-game dialogue candidate in " +
                std::string(LocaleCode(request.locale)) +
                ". Treat interaction_label as the social event. Follow social_tone and relationship_tier: reserved means brief and understated; outgoing means energetic but concise; friendly/warm means familiar and kind; cautious means polite and non-provocative. Follow conversation_stage: first_meeting may greet naturally; new_acquaintance should avoid repeating introductions; familiar and regular_companion may sound progressively more at ease without claiming unprovided memories. Use only the supplied context. Do not reveal numeric fields, invent "
                "specific facts, names, locations, NPCs, quests, items or lore not present "
                "in the supplied context. Do not invent a character identity or venue. "
                "Do not issue commands, suggest gameplay actions, or use markup. "
                "Return plain text only. Task=" +
                std::to_string(static_cast<unsigned>(request.task)) +
                "; Context=" + request.contextJson;
        }

        static bool ExtractJsonString(
            std::string const& json, std::string const& key, std::string& out)
        {
            std::string const marker = "\"" + key + "\"";
            std::size_t pos = json.find(marker);
            if (pos == std::string::npos)
                return false;
            pos = json.find(':', pos + marker.size());
            if (pos == std::string::npos)
                return false;
            ++pos;
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos])))
                ++pos;
            if (pos >= json.size() || json[pos++] != '"')
                return false;

            out.clear();
            while (pos < json.size())
            {
                char ch = json[pos++];
                if (ch == '"')
                    return true;
                if (ch == '\\')
                {
                    if (pos >= json.size())
                        return false;
                    char escaped = json[pos++];
                    switch (escaped)
                    {
                        case '"': out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/': out.push_back('/'); break;
                        case 'n': out.push_back(' '); break;
                        case 'r': out.push_back(' '); break;
                        case 't': out.push_back(' '); break;
                        default: return false; // reject unsupported escapes, including invalid unicode
                    }
                }
                else
                    out.push_back(ch);
            }
            return false;
        }

        LocalModelConfig _config;
        ILocalModelHttpTransport& _transport;
    };
}

#endif // COA_PLAYERBOTS_HUMANLIKE_LOCAL_MODEL_PROVIDER_H
