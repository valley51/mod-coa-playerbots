#ifndef COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_PENDING_QUEUE_H
#define COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_PENDING_QUEUE_H

#include "humanlike/SocialDialogueRequest.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>

namespace HumanLike
{
    struct PendingHumanChatResponse
    {
        std::uint64_t botGuid = 0;
        std::uint64_t playerGuid = 0;
        SocialInteractionKind interaction = SocialInteractionKind::Question;
        ModelLocale locale = ModelLocale::EnUS;
        std::uint64_t expiresAtMs = 0;
        bool requestSubmitted = false;
    };

    class SocialChatPendingQueue
    {
    public:
        static constexpr std::size_t MAX_PENDING = 1024;

        bool Push(PendingHumanChatResponse const& item)
        {
            if (!item.playerGuid ||
                (item.requestSubmitted && !item.botGuid) ||
                (item.botGuid && item.botGuid == item.playerGuid) ||
                !item.expiresAtMs)
                return false;
            std::lock_guard<std::mutex> lock(_mutex);
            if (_items.size() >= MAX_PENDING)
            {
                ++_droppedFull;
                return false;
            }
            _items.push_back(item);
            return true;
        }

        bool Pop(PendingHumanChatResponse& out)
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (_items.empty())
                return false;
            out = _items.front();
            _items.pop_front();
            return true;
        }

        bool Requeue(PendingHumanChatResponse const& item)
        {
            return Push(item);
        }

        void Forget(std::uint64_t guid)
        {
            if (!guid)
                return;
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto it = _items.begin(); it != _items.end();)
            {
                if (it->botGuid == guid || it->playerGuid == guid)
                    it = _items.erase(it);
                else
                    ++it;
            }
        }

        void Clear()
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _items.clear();
        }

        std::size_t Size() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            return _items.size();
        }

        std::uint64_t DroppedFull() const
        {
            std::lock_guard<std::mutex> lock(_mutex);
            return _droppedFull;
        }

    private:
        mutable std::mutex _mutex;
        std::deque<PendingHumanChatResponse> _items;
        std::uint64_t _droppedFull = 0;
    };

    inline SocialChatPendingQueue& GlobalSocialChatPendingQueue()
    {
        static SocialChatPendingQueue queue;
        return queue;
    }
}

#endif // COA_PLAYERBOTS_HUMANLIKE_SOCIAL_CHAT_PENDING_QUEUE_H
