// samd21_bench usart: the SERCOM USART's receive interrupt and its "nothing to do" entries. An interrupt entry that
// finds neither ERROR nor RXC set (a spurious or late one) is counted - Uart::spuriousInterrupts() - and goes on: an
// environmental event (class E, Kvasir_SDK Runtime/Check.hpp), not a programming error, so no assert and no panic. The
// example sends a frame over a PA10 -> PA11 jumper (as `hal`), then pends SERCOM0's interrupt by hand three times: three
// entries with nothing to do, three counted, the receive path unharmed. Then the transmit's recovery: a SERCOM reset
// (CTRLA.SWRST) right after a 32-byte send starts leaves the DMA without a trigger for ever; the driver gives the
// transfer up after its timeout (twice its time on the wire + 1 ms), says `failed` once, sets the SERCOM up again,
// and the next frame goes over the jumper byte for byte. One USART|... line a check, then USART|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/Sercom_Usart.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Hal/Clocks.hpp>
#include <kvasir/Hal/Uart.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

// The bench's clock settings plus SERCOM0's core clock: generator 0 (48 MHz, HW::ClockSpeed) to GCLK_SERCOM0_CORE,
// and the same as a Startup resource. A SERCOM's CLKCTRL comes out of every reset with CLKEN = 0 (DS40001882 15.8.3,
// tables 15-3 and 15-4), so a SAM firmware routes every SERCOM clock it uses - and since plan 3.14 its ClockSettings
// must provide it at the rate the driver's clockSpeed says, or the image does not build.
struct ClockSettings : HW::ClockSettings {
    using Provides = brigand::append<
      HW::ClockSettings::Provides,
      brigand::list<Kvasir::Hal::Clk<Kvasir::Clocks::ClkSercomCore<0>, HW::clockSpeedValue>>>;

    static void peripheryClockInit() {
        using namespace Kvasir::GCLK;
        HW::ClockSettings::peripheryClockInit();
        apply(PeripheralChannelController<0, Peripheral::sercom0_core>::enable());
    }
};

struct UartConfig {
    static constexpr auto clockSpeed
      = HW::clockSpeedValue;   // claims ClkSercomCore<0> at this rate
    static constexpr auto instance      = 0;
    static constexpr auto txPinLocation = makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin10);
    static constexpr auto rxPinLocation = makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin11);
    static constexpr auto baudRate      = 115'200;
    static constexpr auto dataBits      = Kvasir::Hal::Uart::DataBits::bits8;
    static constexpr auto parity        = Kvasir::Hal::Uart::Parity::none;
    static constexpr auto stopBits      = Kvasir::Hal::Uart::StopBits::stop1;
    static constexpr auto isrPriority
      = 0;   // the level SysTick logs from: this bench's log backend keeps one ISR context
};

struct DmacConfig {
    static constexpr auto numberOfChannels = 1;
};

using Dma  = Kvasir::DMAC::DmaBase<DmacConfig>;
using Uart = Kvasir::Sercom::Usart::UartBehavior<UartConfig,
                                                 Clock,
                                                 Dma,
                                                 Kvasir::DMAC::DMAChannel::ch0,
                                                 Kvasir::DMAC::DMAPriority::p0,
                                                 32>;

using Startup = Kvasir::Startup::Startup<ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma,
                                         Uart>;

namespace {
int ok   = 0;
int fail = 0;

void judge(bool             good,
           std::string_view what) {
    (good ? ok : fail) += 1;
    UC_LOG_I("USART|{}|{}", what, good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}

// the bytes that came back within `timeout`; a frame error counts as a mark
std::size_t receiveFor(std::span<std::byte> out,
                       Clock::duration      timeout,
                       std::uint32_t&       marks) {
    auto const               end = Clock::now() + timeout;
    std::size_t              n   = 0;
    std::optional<std::byte> b;
    while(n < out.size() && Clock::now() < end) {
        if(!Uart::receive(b)) { continue; }
        if(b) {
            out[n++] = *b;
        } else {
            ++marks;
        }
    }
    return n;
}

bool loopback(std::span<std::byte const> frame) {
    std::uint32_t             marks = 0;
    std::array<std::byte, 32> back{};
    auto const                end = Clock::now() + 10ms;
    if(Uart::send(frame) != frame.size()) { return false; }
    while(!Uart::txIdle() && Clock::now() < end) {}
    auto const n = receiveFor(std::span{back}.first(frame.size()), 10ms, marks);
    UC_LOG_I("USART|loopback: {} of {} bytes back, {} marks", n, frame.size(), marks);
    return n == frame.size() && marks == 0 && std::ranges::equal(std::span{back}.first(n), frame);
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("samd21_bench usart on {}: SERCOM0 USART on PA10/PA11, receive interrupt",
             HW::Board::name);

    static constexpr std::array<std::byte, 6> frame{std::byte{'U'},
                                                    std::byte{'S'},
                                                    std::byte{'A'},
                                                    std::byte{'R'},
                                                    std::byte{'T'},
                                                    std::byte{0x5A}};
    std::array<std::byte, 32>                 stale{};
    std::uint32_t                             marks = 0;
    static_cast<void>(receiveFor(stale, 1ms, marks));

    judge(Uart::spuriousInterrupts() == 0, "no entry without a flag so far");
    judge(loopback(frame), "a frame over the PA10 -> PA11 jumper, byte for byte");

    // SERCOM0's line pended by hand: the interrupt runs with neither ERROR nor RXC set
    for(int i = 0; i != 3; ++i) {
        apply(Kvasir::Nvic::makeSetPending(Kvasir::Interrupt::sercom0));
        auto const until = Clock::now() + 1ms;
        while(Clock::now() < until) {}
    }
    UC_LOG_I("USART|spurious interrupts: {}", Uart::spuriousInterrupts());
    judge(Uart::spuriousInterrupts() == 3, "three entries with nothing to do: counted, no panic");
    judge(loopback(frame), "the receive path works on after them");

    // a SERCOM reset under a transfer: the DMA's beats wait for a TX trigger that never comes
    static constexpr std::array<std::byte, 32> longFrame{};
    judge(Uart::send(longFrame) == longFrame.size(), "a 32-byte send starts");
    apply(set(Uart::Regs::CTRLA::swrst));
    auto const giveUp = Clock::now() + 50ms;
    while(!Uart::txIdle() && Clock::now() < giveUp) {}
    UC_LOG_I("USART|tx timeout {} us, given up: {}, state failed: {}, tx timeouts {}",
             std::chrono::microseconds{Uart::txTimeout(longFrame.size())}.count(),
             Uart::txIdle(),
             Uart::operationState() == Uart::OperationState::failed,
             Uart::txTimeouts());
    judge(Uart::txIdle() && Uart::operationState() == Uart::OperationState::failed
            && Uart::txTimeouts() == 1,
          "a transfer under a SERCOM reset: given up after its timeout, failed once");
    static_cast<void>(receiveFor(stale, 2ms, marks));
    judge(loopback(frame), "the SERCOM set up again: the next frame byte for byte");

    UC_LOG_I("USART|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
