// samd21_bench quadrature: Kvasir::SamQuadratureEncoder (chip/atsam_common/SamQuadratureEncoder.hpp) - a
// rotary encoder decoded from both of its lines, A and B each an EXTINT line on both edges - on a board with
// nothing wired to them.
//
// The knob is played by the pins' own pulls, as in the eic main: an input with PINCFG.PULLEN takes its pull
// direction from PORT.OUT (DS40001882L Table 23-2, 23.8.8), so writing OUT moves the level and the EIC sees
// the edge. A is PA02 (EXTINT2), B is PA06 (EXTINT6); both rest high (pull-up), so the detent is
// restState 0b11. One detent forward is 11 -> 01 -> 00 -> 10 -> 11 (A leads B: A falls first).
//
// What is played, and what the decoder must make of it:
//   - 50 clean detents forward, 20 back                                     +30
//   - 20 detents forward with every change bouncing three times               +20
//   - 30 times half a detent forward and back, 30 times rocked on the detent    0
//   - one detent with both lines changed at once (a lost edge)                 +1, skipped 1
// `QUAD|DONE|<count>|<expected>|<skipped>|<expected skipped>`.
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/EIC.hpp>
#include <chip/atsam_common/SamQuadratureEncoder.hpp>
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

struct EncoderConfig {
    static constexpr unsigned stepsPerDetent = 4;
    static constexpr unsigned restState      = 0b11;   // both pulled up
    static constexpr int      eicPriority    = 2;
    static constexpr auto     pull           = Kvasir::Io::PullConfiguration::pullUp;
};

using Encoder = Kvasir::SamQuadratureEncoder<PinA, PinB, std::int32_t, EncoderConfig>;

// GCLK_EIC (DS40001882L 21.5.3: needed for edge detection): DFLL48M / 512 on generator 3, as the eic main
struct ClockSettings : HW::ClockSettings {
    static void peripheryClockInit() {
        using namespace Kvasir::GCLK;
        HW::ClockSettings::peripheryClockInit();
        apply(GenericClockGenerator<3, GeneratorSource::dfll48m, 512>::enable(),
              PeripheralChannelController<3, Peripheral::eic>::enable());
    }
};
}   // namespace

using Startup = Kvasir::Startup::Startup<ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         Kvasir::EIC::EicBase,
                                         Encoder,
                                         HW::LedPinConfig>;

namespace {
// lets the pull move the pad and the EIC (GCLK_EIC at 93.75 kHz) take the edge
void settle() {
    auto const until = Clock::now() + std::chrono::microseconds{200};
    while(Clock::now() < until) {}
}

// (A << 1) | B, one detent forward from the rest state
constexpr std::array<unsigned, 4> forward{0b01, 0b00, 0b10, 0b11};
constexpr std::array<unsigned, 4> back{0b10, 0b00, 0b01, 0b11};

unsigned levels{0b11};

void lines(unsigned state) {
    if(((state ^ levels) & 2U) != 0) { apply(toggle(PinA{})); }
    if(((state ^ levels) & 1U) != 0) { apply(toggle(PinB{})); }
    levels = state;
    settle();
}

// the change to `state` chatters `times` times before it stays
void bouncing(unsigned state,
              int      times) {
    auto const from = levels;
    for(int i = 0; i < times; ++i) {
        lines(state);
        lines(from);
    }
    lines(state);
}

void detents(std::array<unsigned,
                        4> const& states,
             int                  n,
             int                  bounce = 0) {
    for(int i = 0; i < n; ++i) {
        for(auto const s : states) { bouncing(s, bounce); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench quadrature on {}: A EXTINT{}, B EXTINT{}",
             HW::Board::name,
             Encoder::LineA::line,
             Encoder::LineB::line);
    settle();

    detents(forward, 50);
    detents(back, 20);
    UC_LOG_I("clean: {} (expected 30)", Encoder::cnt.load());

    detents(forward, 20, 3);
    UC_LOG_I("bouncing: {} (expected 50)", Encoder::cnt.load());

    for(int i = 0; i < 30; ++i) {
        lines(0b01);
        lines(0b00);
        lines(0b01);
        lines(0b11);   // half way and back
        lines(0b10);
        lines(0b11);   // rocked on the detent
    }
    UC_LOG_I("half turns: {} (expected 50)", Encoder::cnt.load());

    // 01 -> 10 changes both lines in one write: the EIC sees both edges in one sample
    lines(0b01);
    lines(0b10);
    lines(0b11);

    auto const count   = Encoder::cnt.load();
    auto const skipped = Encoder::skipped.load();
    UC_LOG_I("QUAD|DONE|{}|{}|{}|{}", count, 51, skipped, 1);

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
