// samd21_bench eic: the SAM EIC lines as Startup sub-interrupts (chip/atsam_common/EIC.hpp ExtInt, the
// generated EIC dispatcher of kvasir/StartUp/SharedIsr.hpp) on a board with nothing wired to them.
//
// The edges come from the pins' own pulls: an input with PINCFG.PULLEN takes its pull direction from
// PORT.OUT (DS40001882L Table 23-2, 23.8.8), so toggling OUT moves the level and the EIC sees an edge.
// Line A (PA02, EXTINT2) counts both edges, line B (PA06, EXTINT6) rising edges only; both share the EIC
// vector. Each line must count exactly its own edges: `EIC|DONE|<a>|<a expected>|<b>|<b expected>`.
//
// Afterwards the main loop serves a panic request (for the D21 panic path): write 1 (assert) to
// `panicRequest` through the printer's control socket, then `kvasir_bench.py crash`.
#include "HWConfig.hpp"
//
#include <atomic>
#include <chip/atsam_common/EIC.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

namespace {
using PinA = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin2));
using PinB = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin6));

std::atomic<std::uint32_t> edgesA{};
std::atomic<std::uint32_t> edgesB{};

void onA() { edgesA.fetch_add(1, std::memory_order_relaxed); }

void onB() { edgesB.fetch_add(1, std::memory_order_relaxed); }

constexpr int eicPriority = 2;

// filter off: the majority filter would only add GCLK_EIC periods of latency
using LineA = Kvasir::EIC::ExtInt<PinA,
                                  Kvasir::EIC::InterruptType::edgeBoth,
                                  &onA,
                                  eicPriority,
                                  Kvasir::Io::PullConfiguration::pullUp,
                                  false>;
using LineB = Kvasir::EIC::ExtInt<PinB,
                                  Kvasir::EIC::InterruptType::edgeRise,
                                  &onB,
                                  eicPriority,
                                  Kvasir::Io::PullConfiguration::pullUp,
                                  false>;

// GCLK_EIC (DS40001882L 21.5.3: needed for edge detection): DFLL48M / 512 on generator 3, as water_mix
struct ClockSettings : HW::ClockSettings {
    static void peripheryClockInit() {
        using namespace Kvasir::GCLK;
        HW::ClockSettings::peripheryClockInit();
        apply(GenericClockGenerator<3, GeneratorSource::dfll48m, 512>::enable(),
              PeripheralChannelController<3, Peripheral::eic>::enable());
    }
};

// written over the probe: 1 = assert(false)
[[gnu::used]] std::uint32_t volatile panicRequest{};
}   // namespace

using Startup = Kvasir::Startup::Startup<ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         Kvasir::EIC::EicBase,
                                         LineA,
                                         LineB,
                                         HW::LedPinConfig>;

namespace {
// lets the pull move the pad and the EIC (GCLK_EIC at 93.75 kHz) take the edge
void settle() {
    auto const until = Clock::now() + std::chrono::microseconds{200};
    while(Clock::now() < until) {}
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench eic on {}: EXTINT{} both edges, EXTINT{} rising",
             HW::Board::name,
             LineA::line,
             LineB::line);
    settle();
    edgesA = 0;
    edgesB = 0;

    constexpr std::uint32_t togglesA = 1000;
    constexpr std::uint32_t togglesB = 600;   // starts high (pull-up): every second toggle rises
    for(std::uint32_t i = 0; i != togglesA; ++i) {
        apply(toggle(PinA{}));
        settle();
        if(i < togglesB) {
            apply(toggle(PinB{}));
            settle();
        }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
    auto const a = edgesA.load();
    auto const b = edgesB.load();
    UC_LOG_I("EIC|DONE|{}|{}|{}|{}", a, togglesA, b, togglesB / 2);

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        if(panicRequest == 1) { assert(false && "panic requested over the probe"); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
