#include "humanlike/SocialChatPolicy.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main()
{
    using namespace HumanLike;

    assert(ClassifyHumanChat("Hello team!") == HumanChatIntent::Greeting);
    assert(ClassifyHumanChat("你好，大家好") == HumanChatIntent::Greeting);
    assert(DetectHumanChatLocale("你好") == ModelLocale::ZhCN);
    assert(DetectHumanChatLocale("Hello there") == ModelLocale::EnUS);
    assert(ClassifyHumanChat("Thanks for the heal") == HumanChatIntent::Thanks);
    assert(ClassifyHumanChat("谢谢你") == HumanChatIntent::Thanks);
    assert(ClassifyHumanChat("Where is the dungeon entrance?") == HumanChatIntent::Question);
    assert(ClassifyHumanChat("这个任务怎么做？") == HumanChatIntent::Question);
    assert(ClassifyHumanChat("Help me please") == HumanChatIntent::HelpRequest);
    assert(ClassifyHumanChat("帮我一下") == HumanChatIntent::HelpRequest);
    assert(ClassifyHumanChat("I will go north now") == HumanChatIntent::Ignore);
    assert(ClassifyHumanChat("This is a normal update") == HumanChatIntent::Ignore);
    assert(ClassifyHumanChat("") == HumanChatIntent::Ignore);

    assert(ShouldBotRespondToHumanChat(HumanChatIntent::Greeting, 20));
    assert(!ShouldBotRespondToHumanChat(HumanChatIntent::Greeting, 19));
    assert(!ShouldBotRespondToHumanChat(HumanChatIntent::Ignore, 100));

    assert(ToSocialInteraction(HumanChatIntent::Thanks) ==
        SocialInteractionKind::BotHelpedPlayer);
    assert(ToSocialInteraction(HumanChatIntent::Question) ==
        SocialInteractionKind::Question);
    assert(ToSocialInteraction(HumanChatIntent::HelpRequest) ==
        SocialInteractionKind::PlayerAskedForHelp);

    SocialChatRequestGate gate(15000);
    assert(gate.TryAcquire(1, 2, 1000));
    assert(!gate.TryAcquire(1, 2, 2000));
    assert(gate.TryAcquire(1, 3, 2000));
    assert(gate.TryAcquire(1, 2, 16000));
    gate.Forget(1);
    assert(gate.TryAcquire(1, 2, 17000));
    assert(!gate.TryAcquire(1, 2, 16000)); // clock rollback fails closed

    assert(gate.TryAcquireIncoming(900, 1000));
    assert(!gate.TryAcquireIncoming(900, 2000));
    assert(gate.TryAcquireIncoming(900, 4000));
    gate.Forget(900);
    assert(gate.TryAcquireIncoming(900, 5000));
    assert(gate.TryAcquireGroupEvent(77, 1000));
    assert(!gate.TryAcquireGroupEvent(77, 2000));
    assert(gate.TryAcquireGroupEvent(77, 6000));
    assert(gate.TryAcquireGroupEvent(78, 2000));

    std::cout << "HumanLike social chat policy tests passed\n";
}
