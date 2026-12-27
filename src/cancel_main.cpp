// samd21_bench cancel: the SAM SERCOM I2C master with tickets and deadlines (chip/atsam_common Sercom_I2CQueued.hpp,
// I2CConfig::queueFeatures{.cancel, .deadlines}; kvasir_devices BusTypes.hpp). SERCOM3 on PA22 (SDA) / PA23 (SCL), the
// ItsyBitsy M0's header (i2c_testing boards/ItsyBitsy.hpp, DS40001882 Table 7-1). A queued probe is cancelled before
// it starts (removed, its callback at once), one with a deadline behind a long read times out without going out, a
// read on the wire is cancelled (stopping: NACK + STOP at the next byte boundary - the SERCOM takes a command only
// while MB or SB is set, D21 md l.23999). Every request gets one callback. Two more checks read the bus's NVIC enable
// bit from inside a callback that runs in one of the driver's masked sections (cancel() removing a request, and a
// deadline dropped before the start) after that callback has itself submitted: the line has to stay masked there
// until the outer section ends. One CANCEL|... line a check, then CANCEL|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/Sercom_I2CQueued.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Devices/BusTypes.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <span>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

struct I2cConfig {
    static constexpr auto clockSpeed     = HW::clockSpeedValue;
    static constexpr auto instance       = 3;
    static constexpr auto sdaPinLocation = makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin22);
    static constexpr auto sclPinLocation = makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin23);
    static constexpr auto baudRate       = 100'000;
    static constexpr auto isrPriority
      = 0;   // the level SysTick logs from: this bench's log backend keeps one ISR context
    static constexpr Kvasir::Bus::QueueFeatures queueFeatures{.cancel = true, .deadlines = true};
};

using I2c = Kvasir::Sercom::I2C::I2CBehaviorQueued<I2cConfig, Clock, 8, 16>;

// The bench's clock settings plus SERCOM3's core clock: generator 0 (48 MHz, HW::ClockSpeed) to
// GCLK_SERCOM3_CORE. HW::ClockSettings routes only GCLK_USB, and a SERCOM's CLKCTRL comes out of
// every reset with CLKEN = 0 (DS40001882 15.8.3, tables 15-3 and 15-4): until the clock claim
// refused this main (plan 3.14), its I2C master ran on a clock nobody enabled.
struct ClockSettings : HW::ClockSettings {
    using Provides = brigand::append<
      HW::ClockSettings::Provides,
      brigand::list<Kvasir::Hal::Clk<Kvasir::Clocks::ClkSercomCore<3>, HW::clockSpeedValue>>>;

    static void peripheryClockInit() {
        using namespace Kvasir::GCLK;
        HW::ClockSettings::peripheryClockInit();
        apply(PeripheralChannelController<0, Peripheral::sercom3_core>::enable());
    }
};

using Startup = Kvasir::Startup::Startup<ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         I2c>;

namespace {
using Kvasir::Bus::Cancel;
using Result = I2c::Result;

std::array<int volatile, 8> results{};
std::array<int volatile, 8> calls{};

template<int Slot>
I2c::Request read(std::uint8_t         address,
                  std::span<std::byte> into) {
    I2c::Request r{};
    r.address     = address;
    r.receiveData = into;
    r.callback    = [](Result res) {
        results[Slot] = static_cast<int>(res);
        calls[Slot]   = calls[Slot] + 1;
    };
    return r;
}

// The bus's interrupt line as the NVIC has it right now: 1 enabled, 0 masked.
int lineEnabled() {
    return static_cast<int>(
      get<0>(apply(Kvasir::Nvic::makeRead(typename I2c::base::InterruptIndexs{}))));
}

// What a callback that runs inside a masked section saw: the line after its own submit(), -1 = never ran.
std::array<int volatile, 2>             enabledInside{-1, -1};
std::array<std::array<std::byte, 1>, 2> probeInto{};

// A tracked request whose callback submits a probe (counted in Slot + 1) and then reads the line.
template<int Slot,
         int Check>
I2c::Request submitsFromCallback(std::uint8_t         address,
                                 std::span<std::byte> into) {
    I2c::Request r{};
    r.address     = address;
    r.receiveData = into;
    r.callback    = [](Result res) {
        results[Slot] = static_cast<int>(res);
        calls[Slot]   = calls[Slot] + 1;
        (void)I2c::submit(read<Slot + 1>(0x5F, probeInto[Check]));
        enabledInside[Check] = lineEnabled();
    };
    return r;
}

void turnFor(std::chrono::milliseconds d) {
    auto const until = Clock::now() + d;
    while(Clock::now() < until) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

int ok   = 0;
int fail = 0;

void judge(bool             good,
           std::string_view what) {
    (good ? ok : fail) += 1;
    UC_LOG_I("CANCEL|{}|{}", what, good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("samd21_bench cancel on {}: SERCOM3 I2C with tickets and deadlines", HW::Board::name);
    std::array<std::array<std::byte, 1>, 5> one{};
    std::array<std::byte, 64>               longRead{};

    (void)I2c::submitTracked(read<0>(0x50, longRead));
    auto const queued = I2c::submitTracked(read<1>(0x5F, one[0]));
    auto       late   = read<2>(0x5F, one[1]);
    late.deadline     = Clock::now() + 1ms;
    (void)I2c::submitTracked(late);
    auto const c = I2c::cancel(queued);
    judge(c == Cancel::removed && calls[1] == 1
            && results[1] == static_cast<int>(Result::cancelled),
          "a queued request: removed, cancelled at once");
    turnFor(100ms);
    judge(calls[2] == 1
            && (results[2] == static_cast<int>(Result::timedOut)
                || results[2] == static_cast<int>(Result::nack)),
          "a deadline behind a long read: timedOut (or answered in time)");
    auto const wire = I2c::submitTracked(read<3>(0x50, longRead));
    auto const w    = I2c::cancel(wire);
    turnFor(100ms);
    judge(calls[3] == 1 && (w != Cancel::stopping || results[3] != static_cast<int>(Result::ok)),
          "a read on the wire: stopping -> cancelled or the NAK that came first, one callback");
    judge(I2c::cancel(wire) == Cancel::tooLate, "a completed request: tooLate");

    // cancel() runs the removed request's callback with the line masked; a submit() from that callback must not
    // open it (a nested section), and cancel() must open it again at its end.
    (void)I2c::submitTracked(read<0>(0x50, longRead));
    auto const nested  = I2c::submitTracked(submitsFromCallback<4, 0>(0x5F, one[3]));
    auto const removed = I2c::cancel(nested);
    int const  after   = lineEnabled();
    turnFor(100ms);
    judge(removed == Cancel::removed && calls[4] == 1 && enabledInside[0] == 0 && after == 1,
          "a callback that submits inside cancel(): the line stays masked, enabled after it");

    // A request out of time before it starts is dropped (timedOut) inside submit()'s masked section, or by the
    // handler's deadline sweep if it cannot start yet: the same rule for a callback that submits from there.
    auto expired     = submitsFromCallback<6, 1>(0x5F, one[4]);
    expired.deadline = Clock::now() - 1ms;
    (void)I2c::submitTracked(expired);
    turnFor(100ms);
    judge(calls[6] == 1 && results[6] == static_cast<int>(Result::timedOut) && enabledInside[1] == 0
            && lineEnabled() == 1,
          "a callback that submits from a deadline drop: the line stays masked, enabled after it");

    int total = 0;
    for(auto const n : calls) { total += n; }
    judge(total == 9, "exactly one callback per request");
    UC_LOG_I("CANCEL|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
