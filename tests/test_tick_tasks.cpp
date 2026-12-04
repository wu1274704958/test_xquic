#include <mqas/io/context.h>
#include <mqas/io/timer.h>
#include <iostream>
#include <vector>

using mqas::io::Context;
using mqas::io::detail::TickPriority;
using mqas::io::detail::TickTask;

namespace {
enum class Event { WriteFirst, WriteSecond, WriteFromEngine, MainEngine, OtherEngine };

struct Fixture {
    Context io;
    std::vector<Event> events;
    bool resubmit = true;

    TickTask engine{TickPriority::ProcessConnections, this, [](void* owner) {
        auto& f = *static_cast<Fixture*>(owner);
        f.events.push_back(Event::MainEngine);
        if (f.resubmit) {
            f.resubmit = false;
            f.io.queue_tick(f.other_engine);
            f.io.queue_tick(f.write_from_engine);
            f.io.queue_tick(f.engine);
            f.io.queue_tick(f.engine);
        }
    }};
    TickTask other_engine{TickPriority::ProcessConnections, this, [](void* owner) {
        static_cast<Fixture*>(owner)->events.push_back(Event::OtherEngine);
    }};
    TickTask write_first{TickPriority::ApplyWantWrite, this, [](void* owner) {
        auto& f = *static_cast<Fixture*>(owner);
        f.events.push_back(Event::WriteFirst);
        f.io.queue_tick(f.engine);
    }};
    TickTask write_second{TickPriority::ApplyWantWrite, this, [](void* owner) {
        auto& f = *static_cast<Fixture*>(owner);
        f.events.push_back(Event::WriteSecond);
        f.io.queue_tick(f.engine);
    }};
    TickTask write_from_engine{TickPriority::ApplyWantWrite, this, [](void* owner) {
        auto& f = *static_cast<Fixture*>(owner);
        f.events.push_back(Event::WriteFromEngine);
        f.io.queue_tick(f.engine);
    }};
};

bool checks_priority_and_coalescing()
{
    Fixture f;
    f.io.queue_tick(f.engine);
    f.io.queue_tick(f.write_first);
    f.io.queue_tick(f.write_first);
    f.io.queue_tick(f.write_second);
    f.io.queue_tick(f.other_engine);
    {
        TickTask closing{TickPriority::ApplyWantWrite, &f, [](void* owner) {
            static_cast<Fixture*>(owner)->events.push_back(Event::WriteFromEngine);
        }};
        f.io.queue_tick(closing);
    }
    f.io.run(Context::RunMode::ONCE);
    if (f.events != std::vector{Event::WriteFirst, Event::WriteSecond,
                                Event::MainEngine, Event::OtherEngine})
        return false;

    f.io.run(Context::RunMode::ONCE);
    f.io.close_loop();
    return !f.io.get_loop() &&
           f.events == std::vector{Event::WriteFirst, Event::WriteSecond,
                                   Event::MainEngine, Event::OtherEngine,
                                   Event::WriteFromEngine, Event::MainEngine};
}

bool checks_timer_with_no_other_io()
{
    Fixture f;
    f.resubmit = false;
    auto* timer = f.io.make_handle<mqas::io::Timer>();
    timer->start([&f](mqas::io::Timer*) {
        f.io.queue_tick(f.write_first);
    }, 1, 0);
    f.io.run();
    return f.events == std::vector{Event::WriteFirst, Event::MainEngine};
}
}

int main()
{
    if (!checks_priority_and_coalescing()) {
        std::cerr << "Unexpected order or duplicate task across tick boundaries\n";
        return 1;
    }
    if (!checks_timer_with_no_other_io()) {
        std::cerr << "Timer did not drive tick work without I/O\n";
        return 1;
    }
    return 0;
}
