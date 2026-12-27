// samd21_bench wdt: the SAM chip runtime contract - Kvasir::Watchdog<Config> (chip_atsam_common Wdt.hpp) ungated and
// gated under Health::Supervisor, Kvasir::Chip::reboot(), Kvasir::Chip::debuggerPresent() - each step ending in a reset
// whose cause the next boot checks. A tour across boots kept in .noInit. Judges itself: WDT|DONE|ok=..|fail=..
//
// What it shows
//   - the boot report first (Kvasir::Boot::Report<>, before main), with PM::resetCause() over the generated RCAUSE fields and the
//     `unknown` a reset with no bit or several bits set would read as
//   - Chip::debuggerPresent(): DSU STATUSB.DBGPRES, "a probe was seen since the last power-on or external reset"
//   - step 1, the ungated watchdog: Kvasir::Watchdog<{clockSpeed 1024, overrunTime 1 s}> armed by hand, fed for 3 s,
//     then not -> the next boot reads `wdt` / watchdogTimeout
//   - step 2, Chip::reboot() (announced to the printer, then SYSRESETREQ) -> `syst` / softwareRequest
//   - step 3, a gated watchdog (gatedFeed) that only Health::Supervisor arms and feeds, with one check that stops
//     checking in -> `wdt`, and the supervisor's starvation record names the check
//   - step 4, Watchdog::trigger() (a CLEAR value other than 0xA5: "an immediate system reset", DS40001882L 18.6.2.4)
//     -> what RCAUSE then says is not in the datasheet: logged, `wdt` expected (unchecked until the board run)
//
// GCLK_WDT: generator 4 = OSCULP32K / 32 = 1.024 kHz (this main's ClockSettings, as water_mix routes it). The two
// watchdogs are not Startup entries here: one image has one watchdog in its lists (WatchdogTag), and the tour needs
// both - each is armed where its step starts (a firmware lists the ungated one, which then arms in runtimeInit()).
#include "HWConfig.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Health/Health.hpp>
#include <kvasir/Runtime/AnnouncedReset.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

// the bench's clocks plus GCLK_WDT: generator 4 = OSCULP32K / 32 = 1.024 kHz, to the WDT (GCLK channel wdt)
struct ClockSettings : HW::ClockSettings {
    static constexpr auto wdtClockSpeed = 32'768 / 32;

    static void peripheryClockInit() {
        HW::ClockSettings::peripheryClockInit();
        using namespace Kvasir::GCLK;
        apply(GenericClockGenerator<4, GeneratorSource::osculp32k, 32>::enable(),
              PeripheralChannelController<4, Peripheral::wdt>::enable());
    }
};

struct UngatedConfig {
    static constexpr auto clockSpeed  = ClockSettings::wdtClockSpeed;
    static constexpr auto overrunTime = 1s;
};

struct GatedConfig {
    static constexpr auto clockSpeed  = ClockSettings::wdtClockSpeed;
    static constexpr auto overrunTime = 1s;
    static constexpr bool gatedFeed   = true;
};

using Ungated = Kvasir::Watchdog<UngatedConfig>;
using Gated   = Kvasir::Watchdog<GatedConfig>;
static_assert(Ungated::setting.per == 7 && Ungated::timeout == 1s,
              "1024 cycles of 1.024 kHz: CONFIG.PER 0x7");

namespace {
// step 3's check stops checking in when this is set
bool volatile starveBeat = false;
}   // namespace

struct BeatHealth {
    static constexpr std::string_view name        = "beat";
    static constexpr auto             maxInterval = 200ms;
};

// a main-loop turn that checks in every 20 ms until step 3 starves it
struct Beat {
    static inline Kvasir::Every<Clock> every{20ms, Clock::time_point{}};

    static void turn() {
        if(every.due() && !starveBeat) { Kvasir::Health::checkIn<BeatHealth>(); }
    }

    using Extends = brigand::list<Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &turn>,
                                  Kvasir::Health::Check<BeatHealth>>;
};

using Startup = Kvasir::Startup::Startup<ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Beat>;

using Health = Kvasir::Health::Supervisor<Startup, Gated, Clock>;

namespace {
using Cause = Kvasir::PM::ResetCause;

struct Step {
    std::string_view what;
    Cause            expected;
};

// what each step sets off, and the cause the boot after it must read
constexpr Step steps[] = {
  {         "the ungated watchdog, fed 3 s, then not",  Cause::wdt},
  {                                  "Chip::reboot()", Cause::syst},
  {"a gated watchdog under Health, one check starved",  Cause::wdt},
  {                             "Watchdog::trigger()",  Cause::wdt},
};
constexpr std::uint32_t stepCount = sizeof(steps) / sizeof(steps[0]);

struct Tour {
    static constexpr std::uint32_t magicValue  = 0x5D21'0D06U;
    static constexpr std::uint32_t expectValue = 0xE7EC'7ED6U;   // a reset of ours is under way
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  next;   // the step the next boot checks (1-based), 0 = none
    std::uint32_t                  ok;
    std::uint32_t                  fail;
};

// volatile: uninitialised and read back after a reset
[[gnu::section(".noInit")]] Tour volatile tour;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.fail = tour.fail + 1;
    }
    UC_LOG_I("WDT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}

void waitFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

// mark the reset that follows as ours, after the step's line has left
void expectReset(std::uint32_t step) {
    tour.next   = step;
    tour.expect = Tour::expectValue;
    waitFor(50ms);
}

[[noreturn]] void stepFailed(std::uint32_t step) {
    tour.expect = 0;
    tour.next   = 0;
    tour.fail   = tour.fail + 1;
    UC_LOG_E("WDT|CHECK|{}|{}|no reset|FAIL", step, steps[step - 1].what);
    UC_LOG_I("WDT|DONE|ok={}|fail={}", tour.ok, tour.fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

[[noreturn]] void setOff(std::uint32_t step) {
    UC_LOG_I("WDT|STEP|{}|{}|expecting {}", step, steps[step - 1].what, steps[step - 1].expected);
    switch(step) {
    case 1:
        {
            Ungated::arm();
            auto const until = Clock::now() + 3s;
            while(Clock::now() < until) {
                Ungated::feed();
                waitFor(100ms);
            }
            expectReset(step);
            // the bite comes within the timeout: the printer stays away that long and a second more
            (void)Kvasir::AnnouncedReset::announce(1s + 1s);
            waitFor(3s);   // 1 s of timeout, three times
            break;
        }
    case 2: expectReset(step); Kvasir::Chip::reboot();
    case 3:
        {
            Health::holdOff();
            expectReset(step);
            auto const starveAt = Clock::now() + 1s;
            auto const until    = Clock::now() + 5s;
            while(Clock::now() < until) {
                if(Clock::now() > starveAt) { starveBeat = true; }
                Startup::run<Kvasir::Hook::MainLoop>();
                Health::service();
            }
            break;
        }
    case 4:  expectReset(step); Gated::trigger();
    default: break;
    }
    stepFailed(step);
}
}   // namespace

int main() {
    auto const cause = Kvasir::PM::resetCause();
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    Health::logReport();

    UC_LOG_I("WDT|DEBUGGER|present={}|functor={}",
             Kvasir::Chip::debuggerPresent(),
             Kvasir::Chip::DebuggerPresent{}());
    UC_LOG_I("WDT|SETTING|ungated PER={}|Timeout={}ms|gated PER={}|Timeout={}ms|alwaysOn={}",
             Ungated::setting.per,
             std::chrono::duration_cast<std::chrono::milliseconds>(Ungated::timeout).count(),
             Gated::setting.per,
             std::chrono::duration_cast<std::chrono::milliseconds>(Gated::timeout).count(),
             Ungated::alwaysOn());

    bool const tourBoot
      = tour.magic == Tour::magicValue && tour.next != 0 && tour.expect == Tour::expectValue;
    tour.expect = 0;
    if(!tourBoot) {
        UC_LOG_I("WDT|START|reset cause {}: the tour starts ({} steps)", cause, stepCount);
        tour.magic = Tour::magicValue;
        tour.ok    = 0;
        tour.fail  = 0;
        tour.next  = 0;
        // a flash or reset by the printer: its J-Link may still be reconnecting
        (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
        setOff(1);
    }

    auto const done = tour.next;
    judge(cause == steps[done - 1].expected, steps[done - 1].what);
    UC_LOG_I("WDT|CAUSE|{}|{}|kind={}|causedReset={}",
             done,
             cause,
             Kvasir::PM::resetKind(),
             Ungated::causedReset());
    // the printer heard the last reset and reconnects: the next one must not fall into that
    (void)Kvasir::AnnouncedReset::waitForPrinter(3s);
    if(done < stepCount) { setOff(done + 1); }

    tour.next = 0;
    UC_LOG_I("WDT|DONE|ok={}|fail={}", tour.ok, tour.fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
