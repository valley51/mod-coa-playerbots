#include "humanlike/SocialChatPendingQueue.h"

#include <cassert>
#include <iostream>

int main()
{
    using namespace HumanLike;
    SocialChatPendingQueue queue;
    PendingHumanChatResponse intake;
    intake.playerGuid = 300;
    intake.interaction = SocialInteractionKind::Question;
    intake.locale = ModelLocale::ZhCN;
    intake.expiresAtMs = 6000;
    assert(queue.Push(intake));
    PendingHumanChatResponse intakePopped;
    assert(queue.Pop(intakePopped));
    assert(intakePopped.playerGuid == intake.playerGuid);
    assert(intakePopped.locale == ModelLocale::ZhCN);
    assert(!intakePopped.requestSubmitted);
    assert(intakePopped.botGuid == 0);

    PendingHumanChatResponse item;
    item.botGuid = 100;
    item.playerGuid = 200;
    item.interaction = SocialInteractionKind::Greeting;
    item.expiresAtMs = 5000;

    assert(queue.Push(item));
    assert(queue.Size() == 1);

    PendingHumanChatResponse popped;
    assert(queue.Pop(popped));
    assert(popped.botGuid == item.botGuid);
    assert(popped.playerGuid == item.playerGuid);
    assert(popped.interaction == SocialInteractionKind::Greeting);
    assert(queue.Size() == 0);

    assert(queue.Push(item));
    queue.Forget(item.playerGuid);
    assert(queue.Size() == 0);

    assert(queue.Push(item));
    queue.Clear();
    assert(queue.Size() == 0);

    // Capacity must remain bounded under a burst larger than the intake limit.
    SocialChatPendingQueue burstQueue;
    for (std::size_t i = 1; i <= SocialChatPendingQueue::MAX_PENDING; ++i)
    {
        PendingHumanChatResponse burst;
        burst.playerGuid = 10000 + i;
        burst.interaction = SocialInteractionKind::Greeting;
        burst.expiresAtMs = 9000;
        assert(burstQueue.Push(burst));
    }
    PendingHumanChatResponse overflow;
    overflow.playerGuid = 999999;
    overflow.expiresAtMs = 9000;
    assert(!burstQueue.Push(overflow));
    assert(burstQueue.Size() == SocialChatPendingQueue::MAX_PENDING);
    assert(burstQueue.DroppedFull() == 1);

    burstQueue.Forget(10001);
    assert(burstQueue.Size() == SocialChatPendingQueue::MAX_PENDING - 1);
    burstQueue.Clear();
    assert(burstQueue.Size() == 0);

    std::cout << "HumanLike pending social chat queue tests passed\n";
}
