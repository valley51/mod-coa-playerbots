#include "humanlike/DecisionScheduler.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main()
{
    using namespace HumanLike;

    DecisionScheduler scheduler(16);
    assert(scheduler.Schedule(1, WorkKind::ReconsiderTask, WorkPriority::ActiveTask, 100) == ScheduleResult::Inserted);
    assert(scheduler.Schedule(2, WorkKind::SocialCheck, WorkPriority::Social, 100) == ScheduleResult::Inserted);
    assert(scheduler.Schedule(3, WorkKind::AmbientActivity, WorkPriority::AmbientLife, 100) == ScheduleResult::Inserted);
    assert(scheduler.Size() == 3);

    // Future work is not dispatched early.
    SchedulerBudget budget;
    budget.total = 8;
    budget.perPriority = {8, 8, 8, 8, 8};
    assert(scheduler.TakeDue(99, budget).empty());

    // Coalescing updates the same (bot, kind) key rather than growing the queue.
    assert(scheduler.Schedule(1, WorkKind::ReconsiderTask, WorkPriority::ActiveTask, 250, 7) == ScheduleResult::Coalesced);
    assert(scheduler.Size() == 3);
    auto due = scheduler.TakeDue(100, budget);
    assert(due.size() == 2);
    assert(scheduler.Size() == 1);
    auto last = scheduler.TakeDue(250, budget);
    assert(last.size() == 1);
    assert(last.front().botGuid == 1 && last.front().revision == 7);
    assert(scheduler.Empty());

    // Per-priority budgets are enforced even when one class has a large backlog.
    for (std::uint64_t bot = 10; bot < 16; ++bot)
        assert(scheduler.Schedule(bot, WorkKind::ReconsiderTask, WorkPriority::ActiveTask, 0) == ScheduleResult::Inserted);
    for (std::uint64_t bot = 20; bot < 24; ++bot)
        assert(scheduler.Schedule(bot, WorkKind::SocialCheck, WorkPriority::Social, 0) == ScheduleResult::Inserted);
    budget.total = 6;
    budget.perPriority = {2, 2, 1, 1, 1};
    due = scheduler.TakeDue(0, budget);
    assert(due.size() == 4);
    std::size_t active = 0, social = 0;
    for (auto const& job : due)
    {
        active += job.priority == WorkPriority::ActiveTask;
        social += job.priority == WorkPriority::Social;
    }
    assert(active == 2 && social == 2);

    // Cancel one job or every job belonging to a bot.
    scheduler.Cancel(10, WorkKind::ReconsiderTask);
    scheduler.CancelBot(11);
    for (auto const& job : scheduler.TakeDue(0, budget))
        assert(job.botGuid != 10 && job.botGuid != 11);

    // Capacity is bounded; overflow is rejected without evicting already accepted work.
    DecisionScheduler small(2);
    assert(small.Schedule(1, WorkKind::SocialCheck, WorkPriority::Social, 0) == ScheduleResult::Inserted);
    assert(small.Schedule(2, WorkKind::SocialCheck, WorkPriority::Social, 0) == ScheduleResult::Inserted);
    assert(small.Schedule(3, WorkKind::SocialCheck, WorkPriority::Social, 0) == ScheduleResult::QueueFull);
    assert(small.Size() == 2 && small.Metrics().rejectedFull == 1);

    // Invalid identities are rejected.
    assert(small.Schedule(0, WorkKind::SocialCheck, WorkPriority::Social, 0) == ScheduleResult::InvalidBot);
    assert(small.Metrics().rejectedInvalid == 1);

    // A due job can be marked ready and consumed only once by the BotAI cadence.
    DecisionScheduler readyLifecycle(4);
    assert(readyLifecycle.Schedule(88, WorkKind::AmbientActivity, WorkPriority::AmbientLife, 0) == ScheduleResult::Inserted);
    auto readyJobs = readyLifecycle.TakeDue(0, budget);
    assert(readyJobs.size() == 1);
    readyLifecycle.MarkReady(readyJobs.front());
    assert(readyLifecycle.IsReady(88, WorkKind::AmbientActivity));
    assert(readyLifecycle.ConsumeReady(88, WorkKind::AmbientActivity));
    assert(!readyLifecycle.ConsumeReady(88, WorkKind::AmbientActivity));
    assert(readyLifecycle.Schedule(88, WorkKind::AmbientActivity, WorkPriority::AmbientLife, 100) == ScheduleResult::Inserted);
    auto staleJobs = readyLifecycle.TakeDue(100, budget);
    assert(staleJobs.size() == 1);
    readyLifecycle.MarkReady(staleJobs.front());
    readyLifecycle.CancelBot(88);
    assert(!readyLifecycle.IsReady(88, WorkKind::AmbientActivity));
    assert(readyLifecycle.Empty());

    // Different work kinds for the same bot are independent coalescing keys.
    DecisionScheduler independent(4);
    assert(independent.Schedule(77, WorkKind::SocialCheck, WorkPriority::Social, 10) == ScheduleResult::Inserted);
    assert(independent.Schedule(77, WorkKind::PersistProfile, WorkPriority::Persistence, 10) == ScheduleResult::Inserted);
    assert(independent.Size() == 2);
    independent.CancelBot(77);
    assert(independent.Empty());

    std::cout << "HumanLike decision scheduler tests passed\n";
}
