// samd21_bench write_only: the two kinds of write-only field svd_converter classifies (the write-only guard).
// Judges itself: WRITEONLY|DONE|ok=..|fail=..
//
// What it shows
//   - a strobe: TC3 CTRLA.SWRST is `oneToSet` in the D21 SVDs ("Writing a '0' to this bit has no effect",
//     DS40001882L §30.8.1 md l.27031). A later field write of CTRLA (mode + enable) writes SWRST as 0 instead of
//     reading it back - while a reset runs it reads 1 (l.27039-27040), and a read-modify-write would write it again.
//   - a register with no readable field: EVSYS CTRL (SWRST, GCLKREQ - both write-only) is a write-only register
//     (Register::Semantics::writeOnlyRegister):
//     `set(CTRL::gclkreq)` is one store of exactly that bit, no read. The listing shows it (README).
//   - the converter's guard: chip.cmake converts with WRITE_ONLY_GUARD error, so an unclassified write-only field in
//     a new SVD stops the build (chip_atsamd21/tests: svd_write_only_guard_*).
#include "HWConfig.hpp"
//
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

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
using Tc = Kvasir::Peripheral::TC_COUNT16::Registers<
  3>;   // TC3 at 0x42002C00 (DS40001882L memory map, md l.1470)
using Ev = Kvasir::Peripheral::EVSYS::Registers<>;   // EVSYS at 0x42000400 (md l.2774)

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("WRITEONLY|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

// TC writes synchronise into the TC's clock domain: STATUS.SYNCBUSY (DS40001882L §30.8.11, md l.27508), bounded
bool waitSync() {
    auto const until = Clock::now() + 10ms;
    while(apply(read(Tc::STATUS::syncbusy))) {
        if(Clock::now() > until) { return false; }
    }
    return true;
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench write_only on {}", HW::Board::name);

    // TC3's bus clock and its generic clock (generator 0) before anything else touches it
    apply(typename Kvasir::PM::Enable<Tc::baseAddr>::action{});
    apply(
      Kvasir::GCLK::PeripheralChannelController<0, Kvasir::GCLK::Peripheral::tcc2_tc3>::enable());

    apply(set(Tc::CTRLA::swrst));
    judge(waitSync(), "TC3 software reset synchronised");
    // a partial write of CTRLA: mode and enable; SWRST is a strobe, written 0, not read back
    apply(write(Tc::CTRLA::MODEValC::count16), set(Tc::CTRLA::enable));
    judge(waitSync(), "TC3 enable synchronised");
    auto const ctrla = static_cast<std::uint32_t>(apply(read(Tc::CTRLA::FULLREGISTER)));
    UC_LOG_I("TC3 CTRLA after configure: {:#06x}", ctrla);
    // COUNT16 = MODE 0x0 (bits 3:2), ENABLE bit 1, SWRST bit 0 cleared once the reset completed (§30.8.1)
    judge(ctrla == 0x0002, "TC3 CTRLA = COUNT16 | ENABLE, SWRST 0");

    // a register with no readable field: one store, nothing read
    apply(set(Ev::CTRL::gclkreq));
    UC_LOG_I("EVSYS CTRL.GCLKREQ set with one store");

    UC_LOG_I("WRITEONLY|DONE|ok={}|fail={}", ok, fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
