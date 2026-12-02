#ifndef COA_PLAYERBOTS_HUMANLIKE_MODEL_RESULT_VALIDATOR_H
#define COA_PLAYERBOTS_HUMANLIKE_MODEL_RESULT_VALIDATOR_H

#include "humanlike/ModelProvider.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace HumanLike
{
    enum class ModelValidationError : std::uint8_t
    {
        None,
        RequestMismatch,
        TaskMismatch,
        LocaleMismatch,
        Expired,
        InvalidLifetime,
        EmptyText,
        TextTooLong,
        InvalidControlCharacter,
        MarkupNotAllowed,
        InvalidConfidence
    };

    struct ModelValidationResult
    {
        ModelValidationError error = ModelValidationError::None;
        explicit operator bool() const { return error == ModelValidationError::None; }
    };

    inline std::size_t MaxTextBytes(ModelTask task)
    {
        switch (task)
        {
            case ModelTask::DialogueCandidate:
            case ModelTask::EncounterFlavor:
                return 240;
            case ModelTask::PersonaSummary:
            case ModelTask::OutcomeSummary:
                return 1024;
        }
        return 0;
    }

    inline ModelValidationResult ValidateModelResult(
        ModelRequest const& request,
        ModelResult const& result,
        std::uint64_t nowMs)
    {
        if (!request.requestId || request.requestId != result.requestId)
            return {ModelValidationError::RequestMismatch};
        if (request.task != result.task)
            return {ModelValidationError::TaskMismatch};
        if (request.locale != result.locale)
            return {ModelValidationError::LocaleMismatch};
        if (request.cancellation.IsCancelled())
            return {ModelValidationError::Expired};
        if (request.deadlineAtMs <= nowMs || result.expiresAtMs <= nowMs)
            return {ModelValidationError::Expired};
        if (result.expiresAtMs <= result.generatedAtMs ||
            result.expiresAtMs > request.deadlineAtMs ||
            result.generatedAtMs < request.createdAtMs ||
            result.generatedAtMs > nowMs)
            return {ModelValidationError::InvalidLifetime};
        if (result.text.empty())
            return {ModelValidationError::EmptyText};

        std::size_t const taskLimit = MaxTextBytes(request.task);
        std::size_t const requestedLimit = std::min<std::size_t>(request.maxResponseBytes, taskLimit);
        if (!requestedLimit || result.text.size() > requestedLimit)
            return {ModelValidationError::TextTooLong};

        for (unsigned char ch : result.text)
        {
            if (ch < 0x20 || ch == 0x7f)
                return {ModelValidationError::InvalidControlCharacter};
            if (ch == '<' || ch == '>' || ch == '`')
                return {ModelValidationError::MarkupNotAllowed};
        }

        if (result.confidence > 100)
            return {ModelValidationError::InvalidConfidence};
        return {};
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_MODEL_RESULT_VALIDATOR_H
