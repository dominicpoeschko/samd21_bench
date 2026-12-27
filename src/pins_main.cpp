// samd21_bench pins: the SAM pin actions on the generated PORT registers (chip/atsam_common/Io.hpp over the chip's
// Sam::PortGroup) and pin ownership in the Startup list. No wiring.
//
// - Ownership: a pin's configuration in a Startup list (its PINCFG.PMUXEN write) provides `Io::PinResource<port,
//   pin>`. Here three entries configure four pins of PORTA - the LED (HW::LedPinConfig), PA06 as an output and PA02 as
//   a pulled-up input (Pins) - and a fourth entry claims PA02 without configuring it (Watcher, `Io::PinClaims`): it
//   builds. With -DSAMD21_BENCH_PIN_FAIL=1 a second entry configures the LED pin again and the build fails: "... Io
//   pin 0.17 ... provided by two ...".
// - The actions: OUTSET/OUTCLR/OUTTGL and DIRSET/DIRCLR are one-to-set/-clear/-toggle in the SVD, so a pin's
//   set/clear/toggle is one store and two pins of one port in one apply() are one store too. PA06 is an output with
//   its input buffer on (INEN): IN reads the level it drives. PA02's pull-up (PULLEN, OUT = 1: DS40001882L Table
//   23-2) reads 1 with nothing attached.
// - One level per pin and list: one apply() (one Startup phase) goes out highest address first, so `makeOutput(pin)`
//   (OUTCLR) with `set(pin)` (OUTSET, +4) left the pin low; such a list is a compile error naming the pin since
//   chip_atsam_common RegisterSeam.hpp. PA07 is `makeOutputInitHigh` in Pins and must read 1 from the first round on,
//   nothing else drives it. With -DSAMD21_BENCH_PIN_FAIL=2 Pins says `makeOutput(PA07), set(PA07)` instead and the
//   build fails: "... SAM PORT PA7, its level: ...".
// Every second `PINS|CHECK|...|ok` lines, then `PINS|DONE|ok=..|fail=..`.
#include "HWConfig.hpp"
//
#include <chrono>
#include <cstdint>
#include <kvasir/Io/Claims.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

namespace {
using PinIn   = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin2));
using PinOut  = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin6));
using PinHigh = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin7));

// three pins of PORTA in one entry; PA07 high from its first store
struct Pins {
#if defined(SAMD21_BENCH_PIN_FAIL) && SAMD21_BENCH_PIN_FAIL == 2
    // the level a second time beside makeOutput's: refused (one hardware state through two registers)
    static constexpr auto initStepPinConfig = list(makeOutput(PinOut{}),
                                                   action(Kvasir::Io::Action::inputPU, PinIn{}),
                                                   makeOutput(PinHigh{}),
                                                   set(PinHigh{}));
#else
    static constexpr auto initStepPinConfig = list(makeOutput(PinOut{}),
                                                   action(Kvasir::Io::Action::inputPU, PinIn{}),
                                                   makeOutputInitHigh(PinHigh{}));
#endif
};

// reads PA02 but does not configure it: claims it (configured by Pins)
struct Watcher {
    using Claims = Kvasir::Io::PinClaims<PinIn>;
};

#if defined(SAMD21_BENCH_PIN_FAIL) && SAMD21_BENCH_PIN_FAIL == 1
// the LED pin a second time: two entries own one pin
struct LedAgain {
    static constexpr auto initStepPinConfig = list(makeOutput(HW::Board::led{}));
};
#endif
}   // namespace

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Pins,
#if defined(SAMD21_BENCH_PIN_FAIL) && SAMD21_BENCH_PIN_FAIL == 1
                                         LedAgain,
#endif
                                         Watcher>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
        UC_LOG_I("PINS|CHECK|{}|ok", what);
    } else {
        ++fail;
        UC_LOG_E("PINS|CHECK|{}|FAIL", what);
    }
}

bool level(auto pin) { return get<0>(apply(read(pin))); }

// a few cycles for the pad and the input synchroniser ("will delay the read operation by two cycles", DS40001882L
// 23.6.2.2, md l.16724)
void settle() {
    for(int volatile n = 0; n < 20; n = n + 1) {}
}

void round() {
    judge(level(PinHigh{}), "PA07 makeOutputInitHigh: IN reads 1");
    apply(set(PinOut{}), set(HW::Board::led{}));   // one OUTSET store for both
    settle();
    judge(level(PinOut{}), "PA06 set: IN reads 1");
    apply(clear(PinOut{}));
    settle();
    judge(!level(PinOut{}), "PA06 cleared: IN reads 0");
    apply(toggle(PinOut{}));
    settle();
    judge(level(PinOut{}), "PA06 toggled: IN reads 1");
    apply(clear(PinOut{}), clear(HW::Board::led{}));
    judge(level(PinIn{}), "PA02 pulled up: IN reads 1");
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench pins on {}", HW::Board::name);
    Kvasir::Every<Clock> tick{std::chrono::seconds{1}};
    while(true) {
        if(tick.due()) {
            round();
            UC_LOG_I("PINS|DONE|ok={}|fail={}", ok, fail);
        }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector
    }
}

template struct Kvasir::Startup::Start<Startup>;
