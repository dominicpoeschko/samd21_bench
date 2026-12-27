// samd21_bench clock_fallback: Kvasir::Clocks::Sam::Tree's kind xoscFdpllElseDfll (chip_atsamd21 ClockTree.hpp) on a
// board without the 8 MHz crystal the tree asks for. Judges itself: FALLBACK|DONE|ok=..|fail=..
//
// What it shows
//   - the kind's start in coreClockInit: XOSC (8 MHz crystal, STARTUP 15) and the FDPLL96M, each wait bounded at
//     1 000 000 polls with OnTimeout::Report whatever the image's WaitPolicy; on a timeout XOSC and FDPLL off again
//     and generator 0 on the DFLL48M in open loop (45..49 MHz, DS40001882 Table 37-52) - the start a board with a dead
//     crystal gets instead of a wait for ever before main()
//   - Tree::onCrystal(), read from the registers (SYSCTRL.DPLLCTRLA.ENABLE): 0 on this board
//   - that the registers say the same: GENCTRL0.SRC 7 (DFLL48M, 15.8.4) and DPLLCTRLA.ENABLE / XOSC.ENABLE 0 on the
//     fallback (8 = FDPLL96M on the crystal), NVMCTRL.CTRLB.RWS the Tree's WaitStates (the 48 MHz row: the worse branch)
//   - the CPU clock against the printer's: a FALLBACK|TICK line every 10 s of SysTick (48 MHz counted as 48 MHz); the
//     printer's receive times of the ticks over 60 s give the DFLL's real frequency
#include "HWConfig.hpp"
//
#include <chip/ClockTree.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

// The clock tree of this main only (HW::ClockSettings stays for the other mains): the crystal tree suntrace_pro runs,
// on a board that has no crystal
struct FallbackClockSettings {
    using Tree = Kvasir::Clocks::Sam::Tree<{.cpu  = HW::clockSpeedValue,
                                            .kind = Kvasir::Clocks::Sam::Source::xoscFdpllElseDfll,
                                            .source = {.hz = 8'000'000}}>;
    using Provides = Tree::Provides;

    static void coreClockInit() { Tree::coreClockInit(); }

    static void peripheryClockInit() {}
};

static_assert(FallbackClockSettings::Tree::dpll.div == 3
                && FallbackClockSettings::Tree::dpll.ldr == 47
                && FallbackClockSettings::Tree::waitStates == 1,
              "8 MHz / (2 x 4) = 1 MHz x 48; the 48 MHz row of Table 37-42 on either branch");

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<FallbackClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using KSR  = Kvasir::Peripheral::SYSCTRL::Registers<>;
using Gclk = Kvasir::Peripheral::GCLK::Registers<>;
using Nvmc = Kvasir::Peripheral::NVMCTRL::Registers<>;

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("FALLBACK|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// GENCTRL is indirect: an 8-bit write of the ID selects the generator, the next read is its (15.6.4.1)
std::uint32_t genctrl(std::uint8_t id) {
    Kvasir::Register::writeLane<std::uint8_t, 0>(Gclk::GENCTRL::FULLREGISTER, id);
    return Kvasir::Register::readWhole(Gclk::GENCTRL::FULLREGISTER);
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    using Tree           = FallbackClockSettings::Tree;
    bool const onCrystal = Tree::onCrystal();
    UC_LOG_I(
      "samd21_bench clock_fallback on {}: Tree xoscFdpllElseDfll, onCrystal()={}, {} wait state(s)",
      HW::Board::name,
      onCrystal,
      Tree::waitStates);

    auto const g0   = genctrl(0);
    auto const src  = static_cast<unsigned>(Kvasir::Register::extract(Gclk::GENCTRL::src, g0));
    auto const dpll = static_cast<unsigned>(get<0>(apply(read(KSR::DPLLCTRLA::enable))));
    auto const xosc = static_cast<unsigned>(get<0>(apply(read(KSR::XOSC::enable))));
    UC_LOG_I("FALLBACK|REGS|genctrl0={:#010x}|src={}|dpllctrla.enable={}|xosc.enable={}",
             g0,
             src,
             dpll,
             xosc);
    judge(!onCrystal, "onCrystal() = 0: no 8 MHz crystal on this board, the DFLL48M took over");
    judge(onCrystal ? src == 8U : (src == 7U && dpll == 0U && xosc == 0U),
          "GENCTRL0.SRC and the XOSC/FDPLL enables agree with onCrystal()");

    auto const rws = static_cast<unsigned>(get<0>(apply(read(Nvmc::CTRLB::rws))));
    judge(rws == Tree::waitStates, "NVMCTRL.CTRLB.RWS = the Tree's WaitStates");
    if(!onCrystal) { judge(get<0>(apply(read(KSR::PCLKSR::dfllrdy))) != 0, "PCLKSR.DFLLRDY"); }
    UC_LOG_I("FALLBACK|DONE|ok={}|fail={}", ok, fail);

    // the CPU clock against the printer's: one line per 10 s of SysTick
    Kvasir::Every<Clock> blink{500ms};
    Kvasir::Every<Clock> tick{10s};
    std::uint32_t        ticks = 0;
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        if(tick.due()) { UC_LOG_I("FALLBACK|TICK|{}", ++ticks); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
