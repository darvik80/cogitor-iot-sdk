#include <variant>

#include "cogitor/core/state_machine.hpp"
#include "harness.hpp"

namespace tests {

namespace {

struct Start {};
struct Stop {};
struct Tick {};
struct Bump {};

struct Idle;
struct Running;
struct Paused;

struct Idle : cogitor::State<cogitor::On<Start, Running>, cogitor::On<Tick, Idle>> {};

struct Running : cogitor::State<cogitor::On<Stop, Idle>> {
    using Base = cogitor::State<cogitor::On<Stop, Idle>>;
    using Base::handle;
    cogitor::Nothing handle(const Tick&) const noexcept { return {}; }
    cogitor::Nothing handle(const Bump&) const noexcept { return {}; }
};

struct Paused : cogitor::State<cogitor::On<Start, Running>> {
    using Base = cogitor::State<cogitor::On<Start, Running>>;
    using Base::handle;
    cogitor::TransitionTo<Running> handle(const Tick&) const noexcept { return {}; }
};

struct Machine : cogitor::StateMachine<Machine, Idle, Running, Paused> {
    int changes = 0;
    int ctx_total = 0;
    int last_ctx_signal = 0;

    template <typename Transition>
    void onStateChanged(const Transition&) noexcept
    {
        ++changes;
    }

    template <typename Transition>
    void onStateChanged(const Transition&, int ctx) noexcept
    {
        ++changes;
        ctx_total += ctx;
        last_ctx_signal = ctx;
    }
};

struct PlainIdle {
    cogitor::Nothing handle(const Start&) const noexcept { return {}; }
};

struct PlainRunning {
    cogitor::TransitionTo<PlainIdle> handle(const Stop&) const noexcept { return {}; }
};

struct PlainMachine : cogitor::StateMachine<PlainMachine, PlainIdle, PlainRunning> {
    int changes = 0;
    template <typename Transition>
    void onStateChanged(const Transition&) noexcept
    {
        ++changes;
    }
};

} // namespace

void state_machine()
{
    Machine m;
    CHECK(std::holds_alternative<Idle*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Idle*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 0);

    // Unhandled event in Idle is ignored.
    m.handle(Stop{});
    CHECK(std::holds_alternative<Idle*>(m.getCurrentState()));
    CHECK_EQ_INT(m.changes, 0);

    m.handle(Start{});
    CHECK(std::holds_alternative<Running*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Idle*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 1);

    // Custom handle returning Nothing keeps state and still notifies onStateChanged.
    m.handle(Tick{});
    CHECK(std::holds_alternative<Running*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Idle*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 2);

    m.handle(Bump{});
    CHECK(std::holds_alternative<Running*>(m.getCurrentState()));
    CHECK_EQ_INT(m.changes, 3);

    // Transition to another state with explicit context.
    m.handle(Stop{}, 7);
    CHECK(std::holds_alternative<Idle*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Running*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 4);
    CHECK_EQ_INT(m.ctx_total, 7);
    CHECK_EQ_INT(m.last_ctx_signal, 7);

    // Self-transition via On<Tick, Idle> sets prev equal to current.
    m.handle(Tick{});
    CHECK(std::holds_alternative<Idle*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Idle*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 5);

    // Direct transitionTo.
    m.transitionTo<Paused>();
    CHECK(std::holds_alternative<Paused*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Idle*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 5);
    m.handle(Start{});
    CHECK(std::holds_alternative<Running*>(m.getCurrentState()));
    CHECK_EQ_INT(m.changes, 6);
    m.transitionTo<Paused>();
    m.handle(Tick{});
    CHECK(std::holds_alternative<Running*>(m.getCurrentState()));
    CHECK(std::holds_alternative<Paused*>(m.getPrevState()));
    CHECK_EQ_INT(m.changes, 7);

    // Plain states with manually defined handle methods.
    PlainMachine pm;
    CHECK(std::holds_alternative<PlainIdle*>(pm.getCurrentState()));
    pm.handle(Stop{});
    CHECK(std::holds_alternative<PlainIdle*>(pm.getCurrentState()));
    CHECK_EQ_INT(pm.changes, 0);
    pm.handle(Start{});
    CHECK(std::holds_alternative<PlainIdle*>(pm.getCurrentState()));
    CHECK_EQ_INT(pm.changes, 1);
    pm.transitionTo<PlainRunning>();
    pm.handle(Stop{});
    CHECK(std::holds_alternative<PlainIdle*>(pm.getCurrentState()));
    CHECK(std::holds_alternative<PlainRunning*>(pm.getPrevState()));
    CHECK_EQ_INT(pm.changes, 2);
}

} // namespace tests
