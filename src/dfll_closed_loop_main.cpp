// samd21_bench dfll_closed_loop: Kvasir::DFLL::enableClosedLoop on a board without a crystal, through the clock
// tree's dfllClosedLoop kind (Kvasir::Clocks::Sam::Tree) - the DFLL48M locked to OSC8M / 32 on GCLK generator 1, the
// CPU on it. Judges itself: DFLL|DONE|ok=..|fail=..
//
// What it shows
//   - the reference: OSC8M runs at reset with PRESC = /8 = 1 MHz (SYSCTRL OSC8M reset 0x0382, bits 9:8 = 3,
//     DS40001882L 17.8.9 md l.8842 / l.8885); generator 1 divides it by 32 (DIVSEL 0: "divided by GENDIV.DIV",
//     15.8.4 md l.5282) = 31.25 kHz, inside f_REF 0.732..33 kHz (Table 37-54, md l.42158). MUL = 48 MHz / 31.25 kHz
//     = 1536, exact.
//   - the 2 % rule (note 1 under Table 37-54): OSC8M at VDD = 3.3 V is 7.94..8.06 MHz (+-0.75 %), TempCo -1.2..+1 %
//     (Table 37-57, md l.42216): 1.95 % = 19 500 ppm, passed as ReferenceAccuracyPpm. Over the whole supply range
//     (7.8..8.16 MHz, the table's first row) it would be 2.5 % and not allowed: the board runs at 3.3 V.
//   - the lock: PCLKSR.DFLLLCKF (17.6.7.1.3), the bit enableClosedLoop waited for, and DFLLVAL as it stands.
//   - the ratio: TC3 counts the reference (generator 1 on GCLK channel 27, TCC2_TC3) over 1 s of SysTick, which
//     counts the CPU clock (the DFLL). 31 250 +- 0.25 % says the loop holds MUL against its own reference. It cannot
//     say the reference itself is right: the board has no better clock.
#include "HWConfig.hpp"
//
#include <chip/ClockTree.hpp>
#include <chip/GCLK.hpp>
#include <chip/PM.hpp>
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
inline constexpr std::uint64_t refHz = 1'000'000 / 32;   // OSC8M (/8 at reset) / 32 on generator 1
// Table 37-57 at VDD = 3.3 V: +-0.75 % calibration plus -1.2 % TempCo
inline constexpr std::uint64_t refAccuracyPpm = 19'500;
}   // namespace

// The clock tree of this main only: HW::ClockSettings (USB recovery) stays for the other mains. The Tree's
// closed-loop kind (chip/ClockTree.hpp) does what this main wrote by hand before: generator 1 from OSC8M / 32
// (its default reference), generator 1 on GCLK_DFLL48M_REF, DFLL::enableClosedLoop<RefHz, RefAccuracyPpm>, then
// 1 wait state (48 MHz at 2.7-3.63 V, Table 37-42) and generator 0 on the DFLL (GENDIV.DIV 1, undivided).
// Registers only, no variables (it runs before the memory init).
struct DfllClosedLoopClockSettings {
    using Tree     = Kvasir::Clocks::Sam::Tree<{.cpu  = HW::clockSpeedValue,
                                                .kind = Kvasir::Clocks::Sam::Source::dfllClosedLoop,
                                                .reference = {.accuracyPpm = refAccuracyPpm}}>;
    using Provides = Tree::Provides;   // ClkMain and ProcessorClock at 48 MHz, which SysTick claims
    static_assert(Tree::refHz == refHz);

    static void coreClockInit() { Tree::coreClockInit(); }

    static void peripheryClockInit() {}
};

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<DfllClosedLoopClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using KSR = Kvasir::Peripheral::SYSCTRL::Registers<>;
using Tc
  = Kvasir::Peripheral::TC_COUNT16::Registers<3>;   // TC3 at 0x42002C00 (DS40001882L memory map)

inline constexpr std::uint32_t expected = 31'250;   // RefHz over 1 s
inline constexpr std::uint32_t tolerance
  = 78;   // 0.25 %: enableClosedLoop's 2000 ppm + reading the count

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("DFLL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// TC writes and read requests synchronise into the TC's clock domain: STATUS.SYNCBUSY (30.6.6, 30.8.11), bounded
bool waitSync() {
    auto const until = Clock::now() + 10ms;
    while(apply(read(Tc::STATUS::syncbusy))) {
        if(Clock::now() > until) { return false; }
    }
    return true;
}

// COUNT through a read request (READREQ.RREQ with ADDR = COUNT's offset 0x10, 30.8.2; 14.3.1.5 "Basic Read
// Request"); a counter value, so the whole field
std::uint16_t readCount() {
    apply(Tc::READREQ::overrideDefaults(
      write(Tc::READREQ::addr, Kvasir::Register::value<std::uint16_t, 0x10>()),
      set(Tc::READREQ::rreq)));
    (void)waitSync();
    return static_cast<std::uint16_t>(get<0>(apply(read(Tc::COUNT::count))));
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I(
      "samd21_bench dfll_closed_loop on {}: DFLL48M locked to OSC8M/32 (31.25 kHz), MUL 1536",
      HW::Board::name);

    // 1. the lock
    auto const lock
      = apply(read(KSR::PCLKSR::dflllckf), read(KSR::PCLKSR::dflllckc), read(KSR::PCLKSR::dfllrdy));
    UC_LOG_I("DFLL|PCLKSR|lckf={}|lckc={}|rdy={}",
             static_cast<unsigned>(get<0>(lock)),
             static_cast<unsigned>(get<1>(lock)),
             static_cast<unsigned>(get<2>(lock)));
    judge(get<0>(lock) != 0, "fine lock (PCLKSR.DFLLLCKF)");
    auto const val
      = apply(read(KSR::DFLLVAL::coarse), read(KSR::DFLLVAL::fine), read(KSR::DFLLVAL::diff));
    UC_LOG_I("DFLL|DFLLVAL|coarse={}|fine={}|diff={}",
             static_cast<unsigned>(get<0>(val)),
             static_cast<unsigned>(get<1>(val)),
             static_cast<unsigned>(get<2>(val)));

    // 2. the ratio: TC3 on generator 1 (the reference), its APB clock first (PM APBCMASK, chip/PM.hpp)
    apply(typename Kvasir::PM::Enable<Tc::baseAddr>::action{});
    apply(
      Kvasir::GCLK::PeripheralChannelController<1, Kvasir::GCLK::Peripheral::tcc2_tc3>::enable());
    apply(set(Tc::CTRLA::swrst));
    bool const reset = waitSync();
    apply(write(Tc::CTRLA::MODEValC::count16), set(Tc::CTRLA::enable));
    bool const enabled = waitSync();
    judge(reset && enabled, "TC3 reset and enable synchronised");

    auto const start = readCount();
    auto const t0    = Clock::now();
    while(Clock::now() - t0 < 1s) {}
    auto const          end     = readCount();
    std::uint32_t const counted = static_cast<std::uint16_t>(end - start);
    UC_LOG_I("DFLL|TC3|counted={}|expected={}", counted, expected);
    judge(counted + tolerance >= expected && counted <= expected + tolerance,
          "TC3 on the reference over 1 s of the 48 MHz SysTick: 31250 +-78");

    UC_LOG_I("DFLL|DONE|ok={}|fail={}", ok, fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
