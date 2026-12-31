// samd21_bench tone: Kvasir::Tcc::Tone (chip_atsam_common TccTone.hpp) on TCC0 WO[7] = PA21. No wiring: the pin's
// input buffer (PINCFG.INEN) reads what the pad drives, so the image measures its own tone by polling PORT IN - rising
// edges and the share of high samples over 100 ms of SysTick. Judges itself: TONE|DONE|ok=..|fail=..
//
// What it shows
//   - silent from the start and after off(): the pin low, no edge
//   - the tone at 4 kHz / 50 %, changed while it sounds (the buffer registers) to 1 kHz / 10 %, 200 Hz, 10 kHz: the
//     frequency and duty measured each time; a frequency above the range plays 10 kHz, a duty above it 50 %
//   - a duty of 0 is off()
//   - safeActions (PORT writes only) silence the pin with the TCC still counting; the next on() takes the pin back
//   - GCLK_TCC0_TCC1 routed by this main's ClockSettings and claimed by the driver (Clocks::ClkTcc<0>)
// Afterwards a 100 ms beep every second (a passive buzzer on PA21 is heard).
#include "HWConfig.hpp"
//
#include <chip/atsam_common/TccTone.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Devices/Quantities.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

namespace {
using BuzzerPin = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin21));

struct BuzzerConfig {
    static constexpr unsigned instance    = 0;   // TCC0
    static constexpr unsigned output      = 7;   // WO[7] (PA21, peripheral function F): CC3
    static constexpr auto     pinLocation = BuzzerPin{};
    static constexpr auto     clockSpeed  = 48 * mp_units::si::mega<mp_units::si::hertz>;
};

using Buzzer = Kvasir::Tcc::Tone<BuzzerConfig>;
static_assert(Buzzer::channel == 3 && Buzzer::prescaler.divisor == 1);

// GCLK_TCC0_TCC1 (CLKCTRL.ID 0x1A, DS40001882L 15.8.3) from generator 0, the DFLL's 48 MHz
struct ClockSettings : HW::ClockSettings {
    using Provides = brigand::append<
      HW::ClockSettings::Provides,
      brigand::list<Kvasir::Hal::Clk<Kvasir::Clocks::ClkTcc<0>, Buzzer::clockHz>>>;

    static void peripheryClockInit() {
        using namespace Kvasir::GCLK;
        HW::ClockSettings::peripheryClockInit();
        apply(PeripheralChannelController<0, Peripheral::tcc0_tcc1>::enable());
    }
};
}   // namespace

using Startup = Kvasir::Startup::Startup<ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Buzzer>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

struct Measured {
    std::uint32_t hz;        // rising edges a second
    std::uint32_t percent;   // share of the samples that read high
};

bool level() { return get<0>(apply(read(BuzzerPin{}))); }

// 100 ms of SysTick: an edge more or less is 10 Hz
Measured measure() {
    auto const    until = Clock::now() + 100ms;
    std::uint32_t edges{};
    std::uint32_t high{};
    std::uint32_t samples{};
    bool          last = level();
    while(Clock::now() < until) {
        bool const now = level();
        if(now && !last) { ++edges; }
        if(now) { ++high; }
        ++samples;
        last = now;
    }
    return {edges * 10, (high * 100 + samples / 2) / samples};
}

// the tone runs on the clock SysTick counts, so only the window's edges and the sampling are uncertain
void judge(std::string_view what,
           std::uint32_t    hz,
           std::uint32_t    percent) {
    Measured const m = measure();
    // silence is no edge and never high
    std::uint32_t const slack = hz == 0 ? 0 : 20 + hz / 100;
    std::uint32_t const duty  = hz == 0 ? 0 : 3;
    bool const good = m.hz + slack >= hz && m.hz <= hz + slack && m.percent + duty >= percent
                   && m.percent <= percent + duty;
    if(good) {
        ++ok;
        UC_LOG_I("TONE|CHECK|{}|{} Hz|{} %|ok", what, m.hz, m.percent);
    } else {
        ++fail;
        UC_LOG_E("TONE|CHECK|{}|{} Hz|{} %|FAIL, wanted {} Hz {} %",
                 what,
                 m.hz,
                 m.percent,
                 hz,
                 percent);
    }
}

void tone(std::uint32_t hz,
          std::uint32_t percent) {
    Buzzer::on(Kvasir::Units::hertz(hz), Kvasir::Units::percent(percent));
}

void check() {
    judge("silent from the start", 0, 0);
    tone(4'000, 50);
    judge("4 kHz at 50 %", 4'000, 50);
    tone(1'000, 10);
    judge("changed while sounding", 1'000, 10);
    tone(200, 25);
    judge("the lowest tone", 200, 25);
    tone(20'000, 100);
    judge("above the range: clamped", 10'000, 50);
    for(std::uint32_t i = 0; i != 1'000; ++i) { tone(200 + (i * 7'919) % 9'800, 1 + i % 50); }
    tone(2'000, 30);
    judge("after 1000 changes back to back", 2'000, 30);
    Buzzer::off();
    judge("off", 0, 0);
    tone(4'000, 50);
    judge("on again", 4'000, 50);
    tone(4'000, 0);
    judge("a duty of 0", 0, 0);
    tone(4'000, 50);
    apply(Buzzer::safeActions);
    judge("safeActions, the TCC still counting", 0, 0);
    tone(3'000, 40);
    judge("on after safeActions", 3'000, 40);
    Buzzer::off();
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench tone on {}", HW::Board::name);
    check();
    UC_LOG_I("TONE|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> second{1s};
    Kvasir::Every<Clock> step{100ms};
    bool                 beeping = false;
    while(true) {
        if(second.due()) {
            apply(toggle(HW::Board::led{}));
            tone(4'000, 50);
            beeping = true;
            step.skipTo(Clock::now());   // due 100 ms from here
        }
        if(beeping && step.due()) {
            Buzzer::off();
            beeping = false;
        }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector
    }
}

template struct Kvasir::Startup::Start<Startup>;
