#include "humanlike/LocalModelProvider.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>

namespace
{
    class FakeTransport final : public HumanLike::ILocalModelHttpTransport
    {
    public:
        HumanLike::LocalHttpStatus status = HumanLike::LocalHttpStatus::Success;
        std::string response = R"({"model":"test","response":"A concise suggestion.","done":true})";
        std::string seenUrl;
        std::string seenBody;
        std::uint32_t seenTimeout = 0;

        HumanLike::LocalHttpStatus Post(
            std::string const& url, std::string const& body, std::uint32_t timeout,
            HumanLike::ModelCancellation const& cancellation, std::string& out) override
        {
            seenUrl = url;
            seenBody = body;
            seenTimeout = timeout;
            if (cancellation.IsCancelled())
                return HumanLike::LocalHttpStatus::Cancelled;
            out = response;
            return status;
        }
    };

    HumanLike::ModelRequest MakeRequest()
    {
        HumanLike::ModelRequest request;
        request.requestId = 7;
        request.botGuid = 42;
        request.contextKey = 99;
        request.createdAtMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        request.deadlineAtMs = request.createdAtMs + 6000;
        request.maxResponseBytes = 240;
        request.contextJson = R"({"event":"quest_completed","zone":"Durotar"})";
        return request;
    }
}

int main()
{
    using namespace HumanLike;
    FakeTransport transport;
    LocalModelConfig config;
    config.enabled = true;
    LocalModelProvider provider(config, transport);

    ModelRequest request = MakeRequest();
    ModelResult result;
    assert(provider.Generate(request, result) == ModelProviderStatus::Success);
    assert(result.requestId == request.requestId);
    assert(result.text == "A concise suggestion.");
    assert(transport.seenTimeout == 5000);
    assert(transport.seenUrl == config.endpoint);
    assert(transport.seenBody.find("\"stream\":false") != std::string::npos);

    LocalModelConfig custom = config;
    custom.model = "qwen2.5:3b";
    custom.endpoint = "http://localhost:11434/api/generate";
    LocalModelProvider customProvider(custom, transport);
    ModelRequest familiar = MakeRequest();
    familiar.contextJson = R"({"interaction_label":"greeting","social_tone":"friendly","relationship_tier":"friend","conversation_stage":"familiar","conversation_count":7})";
    assert(customProvider.Generate(familiar, result) == ModelProviderStatus::Success);
    assert(transport.seenUrl == custom.endpoint);
    assert(transport.seenBody.find("\"model\":\"qwen2.5:3b\"") != std::string::npos);
    assert(transport.seenBody.find("conversation_stage") != std::string::npos);
    assert(transport.seenBody.find("regular_companion") != std::string::npos);
    assert(transport.seenBody.find("Do not invent a character identity or venue") != std::string::npos);

    ModelRequest chinese = MakeRequest();
    chinese.locale = ModelLocale::ZhCN;
    assert(provider.Generate(chinese, result) == ModelProviderStatus::Success);
    assert(transport.seenBody.find("zh-CN") != std::string::npos);

    LocalModelConfig disabled = config;
    disabled.enabled = false;
    LocalModelProvider disabledProvider(disabled, transport);
    assert(disabledProvider.Generate(request, result) == ModelProviderStatus::InvalidRequest);

    LocalModelConfig external = config;
    external.endpoint = "https://example.com/api/generate";
    LocalModelProvider externalProvider(external, transport);
    assert(externalProvider.Generate(request, result) == ModelProviderStatus::InvalidRequest);

    ModelRequest sensitive = MakeRequest();
    sensitive.contextJson = R"({"event":"login","email":"player@example.com"})";
    assert(provider.Generate(sensitive, result) == ModelProviderStatus::InvalidRequest);

    ModelRequest expired = MakeRequest();
    expired.deadlineAtMs = expired.createdAtMs;
    assert(provider.Generate(expired, result) == ModelProviderStatus::InvalidRequest);

    transport.status = LocalHttpStatus::Timeout;
    assert(provider.Generate(request, result) == ModelProviderStatus::Timeout);
    transport.status = LocalHttpStatus::Unavailable;
    assert(provider.Generate(request, result) == ModelProviderStatus::Unavailable);
    transport.status = LocalHttpStatus::Cancelled;
    assert(provider.Generate(request, result) == ModelProviderStatus::Cancelled);

    transport.status = LocalHttpStatus::Success;
    transport.response = R"({"response":"<script>alert(1)</script>"})";
    assert(provider.Generate(request, result) == ModelProviderStatus::InvalidRequest);

    request.maxResponseBytes = 64;
    transport.response = R"({"response":"This is a very long response that should not be accepted because the request only allows a short response."})";
    assert(provider.Generate(request, result) == ModelProviderStatus::InvalidRequest);

    std::cout << "Local model provider tests passed\n";
    return 0;
}
