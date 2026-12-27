// samd21_bench clock_tree_open_loop / clock_tree_usb_recovery: Kvasir::Clocks::Sam::Tree with a DFLL48M kind on a
// board without a crystal, the kind chosen per image (SAMD21_BENCH_TREE_KIND, CMakeLists.txt). Judges itself:
// TREE|DONE|ok=..|fail=..
//
// What it shows
//   - the Tree's kinds dfllOpenLoop (DFLL::enableOpenLoop, factory coarse value) and dfllUsbRecovery
//     (DFLL::enableUsbRecovery, locked to the USB SOF; generator 0 also routed to GCLK_USB): RWS from the 48 MHz
//     row (Table 37-42), generator 0 on the DFLL undivided (GENDIV.DIV 1, 15.8.4)
//   - its Provides: Hal::Clk<ClkMain, 48 MHz> and Startup::ProcessorClock<48 MHz>, the clock SysTick claims at
//     its clockSpeed - a DFLL firmware's ClockSettings provides it now (USB recovery: also ClkUsb)
//   - the read-back of what the Tree wrote: GENCTRL0 (SRC 7 = DFLL48M), GENDIV0, NVMCTRL.CTRLB.RWS, PCLKSR's DFLL bits
//   - the CPU clock against the printer's: a TREE|TICK line every 10 s of SysTick (48 MHz counted as 48 MHz); the
//     printer's receive times of the ticks over 60 s give the real f_CPU (open loop 45..49 MHz, Table 37-52; USB
//     recovery with a host 48 MHz +-0.25 %, 32.5.3)
//
// The closed-loop kind is samd21_bench dfll_closed_loop; the crystal kind (xoscFdpll) needs a crystal this board does
// not have (jbc_solder_station_fw uses it).
//
// SAMD21_BENCH_TREE_REFUSE=1..3 make the Tree refuse a closed-loop reference at compile time (README "clock_tree").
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

namespace {
namespace CS = Kvasir::Clocks::Sam;

#ifndef SAMD21_BENCH_TREE_KIND
    #define SAMD21_BENCH_TREE_KIND dfllOpenLoop
#endif
inline constexpr CS::Source       kind = CS::Source::SAMD21_BENCH_TREE_KIND;
inline constexpr std::string_view kindName
  = kind == CS::Source::dfllUsbRecovery ? "dfllUsbRecovery" : "dfllOpenLoop";
}   // namespace

// The clock tree of this main only (HW::ClockSettings stays for the other mains).
struct TreeClockSettings {
    using Tree     = Kvasir::Clocks::Sam::Tree<{.cpu = HW::clockSpeedValue, .kind = kind}>;
    using Provides = Tree::Provides;

    static void coreClockInit() { Tree::coreClockInit(); }

    static void peripheryClockInit() {}
};

static_assert(TreeClockSettings::Tree::waitStates == 1,
              "48 MHz at 2.7-3.63 V: 1 wait state (Table 37-42)");

#ifndef SAMD21_BENCH_TREE_REFUSE
#elif SAMD21_BENCH_TREE_REFUSE == 1
// no accuracy stated for the reference
using Refused
  = Kvasir::Clocks::Sam::Tree<{.cpu = HW::clockSpeedValue, .kind = CS::Source::dfllClosedLoop}>;
#elif SAMD21_BENCH_TREE_REFUSE == 2
// OSCULP32K's accuracy (Table 37-56: -4.5..+5.5 %), outside the 2 % of note 1 under Table 37-54
using Refused = Kvasir::Clocks::Sam::Tree<{.cpu       = HW::clockSpeedValue,
                                           .kind      = CS::Source::dfllClosedLoop,
                                           .reference = {.accuracyPpm = 45'000}}>;
#elif SAMD21_BENCH_TREE_REFUSE == 3
// OSC8M / 16 = 62.5 kHz, above f_REF max 33 kHz (Table 37-54)
using Refused = Kvasir::Clocks::Sam::Tree<{
  .cpu       = HW::clockSpeedValue,
  .kind      = CS::Source::dfllClosedLoop,
  .reference = {.div = 16, .accuracyPpm = 19'500}
}>;
#endif
#ifdef SAMD21_BENCH_TREE_REFUSE
inline void refused() { Refused::coreClockInit(); }
#endif

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<TreeClockSettings,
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
    UC_LOG_I("TREE|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// GENCTRL and GENDIV are indirect: an 8-bit write of the ID selects the generator, the next read is its (15.6.4.1);
// the whole word is the snapshot logged
std::uint32_t genctrl(std::uint8_t id) {
    Kvasir::Register::writeLane<std::uint8_t, 0>(Gclk::GENCTRL::FULLREGISTER, id);
    return Kvasir::Register::readWhole(Gclk::GENCTRL::FULLREGISTER);
}

std::uint32_t gendiv(std::uint8_t id) {
    Kvasir::Register::writeLane<std::uint8_t, 0>(Gclk::GENDIV::FULLREGISTER, id);
    return Kvasir::Register::readWhole(Gclk::GENDIV::FULLREGISTER);
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("samd21_bench clock_tree on {}: Tree kind {}, {} Hz, {} wait state(s)",
             HW::Board::name,
             kindName,
             HW::clockSpeedValue,
             TreeClockSettings::Tree::waitStates);

    auto const g0 = genctrl(0);
    auto const d0 = gendiv(0);
    UC_LOG_I("TREE|GCLK0|genctrl={:#010x}|gendiv={:#010x}", g0, d0);
    using Kvasir::Register::extract;
    judge(static_cast<unsigned>(extract(Gclk::GENCTRL::src, g0)) == 7U,
          "GENCTRL0.SRC = 7 (DFLL48M, 15.8.4)");
    judge(extract(Gclk::GENCTRL::genen, g0) != 0, "GENCTRL0.GENEN");
    judge(static_cast<unsigned>(extract(Gclk::GENDIV::div, d0)) <= 1U,
          "GENDIV0.DIV 0 or 1: undivided (15.8.4)");

    auto const rws = static_cast<unsigned>(get<0>(apply(read(Nvmc::CTRLB::rws))));
    UC_LOG_I("TREE|RWS|{}", rws);
    judge(rws == TreeClockSettings::Tree::waitStates, "NVMCTRL.CTRLB.RWS = the Tree's WaitStates");

    auto const pclk
      = apply(read(KSR::PCLKSR::dfllrdy), read(KSR::PCLKSR::dflllckf), read(KSR::PCLKSR::dflllckc));
    UC_LOG_I("TREE|PCLKSR|rdy={}|lckf={}|lckc={}",
             static_cast<unsigned>(get<0>(pclk)),
             static_cast<unsigned>(get<1>(pclk)),
             static_cast<unsigned>(get<2>(pclk)));
    judge(get<0>(pclk) != 0, "PCLKSR.DFLLRDY");
    UC_LOG_I("TREE|DONE|ok={}|fail={}", ok, fail);

    // the CPU clock against the printer's: one line per 10 s of SysTick
    Kvasir::Every<Clock> blink{500ms};
    Kvasir::Every<Clock> tick{10s};
    std::uint32_t        ticks = 0;
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        if(tick.due()) { UC_LOG_I("TREE|TICK|{}", ++ticks); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
