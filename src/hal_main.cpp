// samd21_bench hal: the SDK's HAL vocabulary (Kvasir_SDK kvasir/Hal/) on the SAM - a SERCOM USART that claims its core
// clock (Clocks::ClkSercomCore<0>) and a DMA channel (Hal::DmaChannel), with clock settings that route the clock and
// say so, used only through the Hal::Uart::ByteSink / ByteSource concepts. SERCOM0 on PA10 (TX, PAD[2]) / PA11 (RX,
// PAD[3]), function C (DS40001882 table 7-1); a TX -> RX jumper loops the frame back. One HAL|... line a check, then
// HAL|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/Sercom_Usart.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Hal/Clocks.hpp>
#include <kvasir/Hal/Dma.hpp>
#include <kvasir/Hal/Owns.hpp>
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

static_assert(Kvasir::Hal::Uart::ByteSource<Uart> && Kvasir::Hal::Uart::ByteSink<Uart>,
              "the SAM USART is a byte stream in the shared shape");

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
    UC_LOG_I("HAL|{}|{}", what, good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}

template<Kvasir::Hal::Uart::ByteSink S>
bool sendAll(std::span<std::byte const> bytes,
             Clock::duration            timeout) {
    auto const end = Clock::now() + timeout;
    while(!bytes.empty()) {
        bytes = bytes.subspan(S::send(bytes));
        if(Clock::now() > end) { return false; }
    }
    while(!S::txIdle()) {
        if(Clock::now() > end) { return false; }
    }
    return true;
}

template<Kvasir::Hal::Uart::ByteSource S>
std::size_t receiveFor(std::span<std::byte> out,
                       Clock::duration      timeout,
                       std::uint32_t&       marks) {
    auto const               end = Clock::now() + timeout;
    std::size_t              n   = 0;
    std::optional<std::byte> b;
    while(n < out.size() && Clock::now() < end) {
        if(!S::receive(b)) { continue; }
        if(b) {
            out[n++] = *b;
        } else {
            ++marks;
        }
    }
    return n;
}

template<typename R, typename List>
inline constexpr bool listHas = false;

template<typename R, typename... Rs>
inline constexpr bool listHas<R, brigand::list<Rs...>> = (std::is_same_v<R, Rs> || ...);

using DmacRegs = Kvasir::Peripheral::DMAC::Registers<>;
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I("samd21_bench hal on {}: SERCOM0 USART on PA10/PA11 through Hal::Uart, DMA channel 0",
             HW::Board::name);

    constexpr auto coreHz
      = Kvasir::Hal::hzOf<Kvasir::Clocks::ClkSercomCore<0>, ClockSettings::Provides>();
    UC_LOG_I("HAL|GCLK_SERCOM0_CORE {} Hz provided, the USART claims {} Hz",
             static_cast<std::uint32_t>(coreHz),
             static_cast<std::uint32_t>(UartConfig::clockSpeed));
    judge(coreHz == UartConfig::clockSpeed, "the USART claims the rate the clock settings provide");
    judge(listHas<Kvasir::Hal::Owns<Uart::Regs>, Uart::Provides>
            && listHas<Kvasir::Hal::Owns<DmacRegs>, Dma::Provides>
            && listHas<Kvasir::Hal::DmaChannel<DmacRegs, 0>, Dma::Provides>
            && listHas<Kvasir::Hal::DmaChannel<DmacRegs, 0>, Uart::Claims>,
          "SERCOM0 and the DMAC owned, channel 0 provided by the DmaBase and claimed by the USART");

    static constexpr std::array<std::byte, 8> frame{std::byte{'H'},
                                                    std::byte{'A'},
                                                    std::byte{'L'},
                                                    std::byte{'-'},
                                                    std::byte{'D'},
                                                    std::byte{'2'},
                                                    std::byte{'1'},
                                                    std::byte{0xA5}};
    std::uint32_t                             marks = 0;
    std::array<std::byte, 32>                 stale{};
    static_cast<void>(receiveFor<Uart>(stale, 1ms, marks));
    marks = 0;

    bool const sent = sendAll<Uart>(frame, 10ms);
    judge(sent && Uart::txIdle(),
          "ByteSink: the frame taken, txIdle() once INTFLAG.TXC says it is out");
    std::array<std::byte, frame.size()> back{};
    auto const                          n = receiveFor<Uart>(back, 10ms, marks);
    UC_LOG_I("HAL|loopback: {} of {} bytes back, {} marks", n, frame.size(), marks);
    judge(n == frame.size() && back == frame && marks == 0,
          "ByteSource: the frame back over the PA10 -> PA11 jumper, byte for byte");
    judge(Uart::send(std::span<std::byte const>{}) == 0, "an empty send takes nothing");

    UC_LOG_I("HAL|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
