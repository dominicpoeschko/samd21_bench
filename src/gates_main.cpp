// samd21_bench gates: the SAM clock gates as the block-gate table has them (chip_atsamd21 chip/Blocks.hpp over
// chip_atsam_common ClockGate.hpp). Judges itself: GATES|DONE|ok=..|fail=..
//
// What it shows
//   - PM::isEnabled<Base>(): every PM mask bit of a block read back - the listed SERCOM (the Startup list's TC3 entry
//     below opens TC3), the EIC and the DMAC (open out of reset: AHBMASK, APBAMASK and APBBMASK reset to 0x7F,
//     DS40001882L 16.8.7-16.8.9; the DMAC's two gates, AHBMASK bit 5 and APBBMASK bit 4, are both read) and on the
//     G18A the USB, whose two gates (AHBMASK bit 6, APBBMASK bit 5) are both read
//   - PM::disable<TC3>: clears APBCMASK bit 11 (16.8.10), isEnabled says so; enable<> sets it again
//   - the gate check: TcUser writes TC3 in its periphery step and lists the opener in powerClockEnable; without it the
//     image does not compile ("a peripheral writes a block that no listed powerClockEnable opens"), with no switch
//     to turn the check off. The static_asserts show the derived claim and provide
#include "HWConfig.hpp"
//
#include <chip/PM.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Hal/Block.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/Resources.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

namespace {
using Tc   = Kvasir::Peripheral::TC_COUNT16::Registers<3>;   // TC3 at 0x42002C00
using Eic  = Kvasir::Peripheral::EIC::Registers<>;
using Dmac = Kvasir::Peripheral::DMAC::Registers<>;
using Pm   = Kvasir::Peripheral::PM::Registers<>;
}   // namespace

// A Startup entry that writes TC3 in a later phase (INTENCLR: not in the list of write-synchronised
// registers, DS40001882 30.6.6, so no generic clock is needed): the gate check wants its opener listed.
struct TcUser {
    static constexpr auto powerClockEnable
      = Kvasir::MPL::list(typename Kvasir::PM::Enable<Tc::baseAddr>::action{});
    static constexpr auto initStepPeripheryConfig = Kvasir::MPL::list(set(Tc::INTENCLR::ovf));
};

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         TcUser>;

namespace {
template<typename... Ts>
using tlist = brigand::list<Ts...>;
using Table = Kvasir::Chip::Blocks::Table;

// TC3's gate: APBCMASK (0x20) bit 11, counted from PM's base
inline constexpr unsigned tcGate = 0x20 * 8 + 11;
static_assert(Table::gateAt(Tc::baseAddr) == tcGate);
static_assert(
  std::is_same_v<Kvasir::Startup::ResourceOfAction<Kvasir::PM::Enable<Tc::baseAddr>::action>::type,
                 tlist<Kvasir::Hal::Gate<tcGate>>>);
static_assert(std::is_same_v<Kvasir::Startup::ClaimOfAction<decltype(set(Tc::INTENCLR::ovf))>::type,
                             tlist<Kvasir::Hal::Gate<tcGate>>>);

struct TcWithoutOpener {   // refused: TC3's APBCMASK bit is 0 out of reset (16.8.10)
    static constexpr auto initStepPeripheryConfig = Kvasir::MPL::list(set(Tc::INTENCLR::ovf));
};

static_assert(!Kvasir::Startup::ResourceCheck<tlist<TcWithoutOpener>>::claimsProvided);
static_assert(Kvasir::Startup::ResourceCheck<tlist<TcUser>>::value);
// EIC is open at boot (APBAMASK resets to 0x7F): its writes claim nothing
static_assert(Table::claimsAt(Eic::baseAddr) == 0);

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("GATES|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench gates on {}", HW::Board::name);

    judge(Kvasir::PM::isEnabled<Tc::baseAddr>(), "TC3 clocked: TcUser's listed PM::enable");
    judge(Kvasir::PM::isEnabled<Eic::baseAddr>() && Kvasir::PM::isEnabled<Dmac::baseAddr>(),
          "EIC and DMAC clocked out of reset");
#ifdef KVASIR_CHIP_ATSAMD21G18A
    using Usb = Kvasir::Peripheral::USB_DEVICE::Registers<>;
    judge(Kvasir::PM::isEnabled<Usb::baseAddr>() && Kvasir::PM::isEnabled(Usb::baseAddr),
          "USB: both of its gates (AHBMASK.USB, APBBMASK.USB) set");
#endif

    apply(typename Kvasir::PM::Disable<Tc::baseAddr>::action{});
    judge(!Kvasir::PM::isEnabled<Tc::baseAddr>() && apply(read(Pm::APBCMASK::tc3_)) == 0U,
          "PM::disable<TC3> clears APBCMASK.TC3");
    apply(typename Kvasir::PM::Enable<Tc::baseAddr>::action{});
    judge(Kvasir::PM::isEnabled(Tc::baseAddr), "PM::enable<TC3> sets it again");

    UC_LOG_I("GATES|DONE|ok={}|fail={}", ok, fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
