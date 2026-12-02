#include "humanlike/SocialChatPendingQueue.h"

#include <cassert>
#include <iostream>

int main()
{
    using namespace HumanLike;
    SocialChatPendingQueue queue;
    PendingHumanChatResponse intake;
    intake.playerGuid = ObjectGuid::Create<HighGuid::Player>(300);
    intake.interaction = SocialInteractionKind::Question;
    intake.expiresAtMs = 6000;
    assert(queue.Push(intake));
    PendingHumanChatResponse intakePopped;
    assert(queue.Pop(intakePopped));
    assert(intakePopped.playerGuid == intake.playerGuid);
    assert(!intakePopped.requestSubmitted);
    assert(intakePopped.botGuid.IsEmpty());

    PendingHumanChatResponse item;
    item.botGuid = ObjectGuid::Create<HighGuid::Player>(100);
    item.playerGuid = ObjectGuid::Create<HighGuid::Player>(200);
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

    std::cout << "HumanLike pending social chat queue tests passed\n";
}
