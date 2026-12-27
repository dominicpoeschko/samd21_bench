// samd21_bench register_forms: two forms of the register layer the SAM chip package uses, on silicon. No wiring.
//
// - Register::fromReset<R>(literal writes of R's fields): ONE store, no read, every bit no action names at R's reset
//   value. chip_atsam_common EIC.hpp writes each EXTINT line's SENSEn/FILTENn (CONFIGn) and EXTINTEOn (EVCTRL) that
//   way, so the lines of one register from several Startup entries are one store in Startup's merged init step. Here
//   two lines share CONFIG0 (line A PA02 = EXTINT2: both edges, filtered, event output on; line B PA06 = EXTINT6:
//   rising, no filter): CONFIG0 must read exactly their nibbles, CONFIG1 and every other line at reset (0), EVCTRL
//   exactly EXTINTEO2. Then, at run time, the contrast: other lines' nibbles are written (lines 0 and 7, which no
//   entry owns), the two lines' writes repeated as a plain apply() - a read-modify-write that keeps those nibbles -
//   and once more under fromReset<CONFIG0>, which drops them. CONFIGn is Write-Protected only (PAC), not
//   enable-protected (DS40001882L 21.8.10, md l.15532), so it is written with the EIC on. Afterwards both lines still
//   count their own edges, made by the pins' pulls (PORT.OUT picks the pull direction, Table 23-2).
// - Kvasir::Memory::loadPlain<T>(address): an aligned, non-volatile load of memory that never changes. The serial
//   number's four words (DS40001882L 10.3.3, md l.1718-1724; chip/Serial_Number_Traits.hpp) read with it, with the
//   volatile Memory::load, and through Kvasir::serialNumber() (which uses loadPlain) must agree.
//
// -DSAMD21_BENCH_FROM_RESET_FAIL=1 on its compile command must fail: a fromReset<CONFIG0> write next to a plain write
// of CONFIG0 in one apply() ("a Register::fromReset write and a plain write of the same register").
// Judges itself: `REGFORMS|CHECK|...|ok` lines, then `REGFORMS|DONE|ok=..|fail=..`.
#include "HWConfig.hpp"
//
#include <array>
#include <atomic>
#include <chip/atsam_common/EIC.hpp>
#include <chip/atsam_common/Serial_Number.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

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

using LineA = Kvasir::EIC::ExtInt<PinA,
                                  Kvasir::EIC::InterruptType::edgeBoth,
                                  &onA,
                                  eicPriority,
                                  Kvasir::Io::PullConfiguration::pullUp,
                                  true,    // FILTEN2
                                  true>;   // EXTINTEO2
using LineB = Kvasir::EIC::ExtInt<PinB,
                                  Kvasir::EIC::InterruptType::edgeRise,
                                  &onB,
                                  eicPriority,
                                  Kvasir::Io::PullConfiguration::pullUp,
                                  false>;

// GCLK_EIC (DS40001882L 21.5.3: edge detection and the filter need it): DFLL48M / 512 on generator 3, as eic_main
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
                                         LineA,
                                         LineB,
                                         HW::LedPinConfig>;

namespace {
namespace Reg = Kvasir::Register;
using Eic     = Kvasir::Peripheral::EIC::Registers<>;
using Cfg0    = Eic::CONFIG<0>;
using Cfg1    = Eic::CONFIG<1>;
using Evctrl  = Eic::EVCTRL;

static_assert(LineA::line == 2 && LineB::line == 6,
              "PA02 / PA06 drive EXTINT2 / EXTINT6 (DS40001882L Table 7-1)");

// what Startup's one store left in CONFIG0: the two lines' nibbles, nothing else
constexpr std::uint32_t linesWord
  = Reg::deposit(Cfg0::sense2, static_cast<std::uint32_t>(Cfg0::SENSE2Val::both))
  | Reg::deposit(Cfg0::filten2, 1U)
  | Reg::deposit(Cfg0::sense6, static_cast<std::uint32_t>(Cfg0::SENSE6Val::rise));
// the lines nobody owns, written at run time: line 0 falling and filtered, line 7 rising
constexpr std::uint32_t othersWord
  = Reg::deposit(Cfg0::sense0, static_cast<std::uint32_t>(Cfg0::SENSE0Val::fall))
  | Reg::deposit(Cfg0::filten0, 1U)
  | Reg::deposit(Cfg0::sense7, static_cast<std::uint32_t>(Cfg0::SENSE7Val::rise));
static_assert(linesWord == 0x0100'0B00U && othersWord == 0x1000'000AU);
static_assert(Cfg0::resetValue == 0U && Cfg1::resetValue == 0U && Evctrl::resetValue == 0U);

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("REGFORMS|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("REGFORMS|CHECK|{}|FAIL", what);
    }
}

// a snapshot: the whole word
std::uint32_t config0() { return Reg::readWhole(Cfg0::FULLREGISTER); }

// lets the pull move the pad and the EIC (GCLK_EIC at 93.75 kHz, filter: 3 samples) take the edge
void settle() {
    auto const until = Clock::now() + std::chrono::microseconds{200};
    while(Clock::now() < until) {}
}

void fromResetPart() {
    auto const c0 = config0();
    auto const c1 = Reg::readWhole(Cfg1::FULLREGISTER);
    auto const ev = Reg::readWhole(Evctrl::FULLREGISTER);
    UC_LOG_I("REGFORMS|EIC|startup|CONFIG0={:#010x}|CONFIG1={:#010x}|EVCTRL={:#010x}", c0, c1, ev);
    judge(c0 == linesWord, "CONFIG0 after Startup: lines 2 and 6 only, the rest at reset");
    judge(c1 == Cfg1::resetValue, "CONFIG1 after Startup: at reset (no line there)");
    judge(ev == Reg::deposit(Evctrl::extinteo2, 1U), "EVCTRL after Startup: EXTINTEO2 only");

    // other lines' nibbles, as a bootloader or an earlier image could have left them (a plain RMW: lines 2/6 kept)
    apply(write(Cfg0::SENSE0ValC::fall), set(Cfg0::filten0), write(Cfg0::SENSE7ValC::rise));
    judge(config0() == (linesWord | othersWord), "lines 0 and 7 written beside them");

    // the two lines' writes as a plain apply(): a read-modify-write, the other nibbles stay
    apply(write(Cfg0::SENSE2ValC::both), set(Cfg0::filten2), write(Cfg0::SENSE6ValC::rise));
    auto const plain = config0();
    UC_LOG_I("REGFORMS|EIC|plain|CONFIG0={:#010x}", plain);
    judge(plain == (linesWord | othersWord),
          "plain write of lines 2 and 6: lines 0 and 7 kept (RMW)");

    // the same writes under fromReset<CONFIG0>: one store, the unnamed bits at CONFIG0's reset value
    apply(Reg::fromReset<Cfg0>(write(Cfg0::SENSE2ValC::both),
                               set(Cfg0::filten2),
                               write(Cfg0::SENSE6ValC::rise)));
    auto const fresh = config0();
    UC_LOG_I("REGFORMS|EIC|fromReset|CONFIG0={:#010x}", fresh);
    judge(fresh == linesWord, "fromReset write of lines 2 and 6: lines 0 and 7 back at reset");

#if defined(SAMD21_BENCH_FROM_RESET_FAIL) && SAMD21_BENCH_FROM_RESET_FAIL == 1
    // must not compile: the fill of the fromReset store would undo the plain write of sense7
    apply(Reg::fromReset<Cfg0>(set(Cfg0::filten2)), write(Cfg0::SENSE7ValC::fall));
#endif

    // the lines still work: a flag a stray edge of line 0/7 may have left has no INTEN bit and is never dispatched
    settle();
    edgesA = 0;
    edgesB = 0;
    // both pins start high (pull-up): B rises on every second toggle
    constexpr std::uint32_t toggles = 20;
    for(std::uint32_t i = 0; i != toggles; ++i) {
        apply(toggle(PinA{}));
        settle();
        apply(toggle(PinB{}));
        settle();
    }
    auto const a = edgesA.load();
    auto const b = edgesB.load();
    UC_LOG_I("REGFORMS|EIC|edges|A={}/{}|B={}/{}", a, toggles, b, toggles / 2);
    judge(a == toggles && b == toggles / 2, "EXTINT2 counts both edges, EXTINT6 rising ones");
}

void loadPlainPart() {
    constexpr auto&              addresses = Kvasir::SerialNumber::Traits::addresses;
    std::array<std::uint32_t, 4> plain{};
    std::array<std::uint32_t, 4> vol{};
    for(std::size_t i = 0; i != addresses.size(); ++i) {
        plain[i] = Kvasir::Memory::loadPlain<std::uint32_t>(addresses[i]);
        vol[i]   = Kvasir::Memory::load<std::uint32_t>(addresses[i]);
    }
    UC_LOG_I("REGFORMS|SERIAL|{:#010x}|{:#010x}|{:#010x}|{:#010x}",
             plain[0],
             plain[1],
             plain[2],
             plain[3]);
    judge(plain == vol, "serial number: loadPlain equals the volatile Memory::load, word by word");

    auto const sn = Kvasir::serialNumber();
    judge(std::memcmp(sn.data(), plain.data(), sn.size()) == 0,
          "Kvasir::serialNumber(): the four words in memory byte order");
    auto const snText  = Kvasir::serialNumberString();
    bool       textHex = snText.size() == 2 * sn.size();
    for(auto const c : std::string_view{snText}) {
        textHex = textHex && ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'));
    }
    judge(textHex
            && std::string_view{snText}[0]
                 == "0123456789ABCDEF"[std::to_integer<unsigned>(sn[0]) >> 4U],
          "Kvasir::serialNumberString(): 32 upper-case hex digits, the bytes' order");

    bool allZero = true;
    bool allOnes = true;
    for(auto const w : plain) {
        allZero = allZero && w == 0U;
        allOnes = allOnes && w == 0xFFFF'FFFFU;
    }
    judge(!allZero && !allOnes, "serial number neither all zeros nor all ones");
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("samd21_bench register_forms on {}", HW::Board::name);
    fromResetPart();
    loadPlainPart();
    UC_LOG_I("REGFORMS|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector
    }
}

template struct Kvasir::Startup::Start<Startup>;
