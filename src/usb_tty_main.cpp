// samd21_bench usb_tty: a USB serial port that echoes what it receives. kvasir_devices' USB device
// (the same code the RP2040 / RP2350 firmwares run) on the SAM controller's backend
// (chip_atsam_common/usb/Backend.hpp): the first thing to run when that backend meets hardware.
#include "HWConfig.hpp"
//
#include <array>
#include <chrono>
#include <cstddef>
#include <kvasir/Devices/USB/CdcAcm.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/Runtime/StackUsage.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <span>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

struct UsbConfig {
    static constexpr auto manufacturerString = "Kvasir samd21_bench";
    static constexpr auto productString      = "samd21_bench usb_tty";
    static constexpr auto serialNumberString = "0001";
    static constexpr auto productVersionBcd  = 0x0100;
    // pid.codes' test VID/PID: for the bench only, never for a product.
    static constexpr auto vendorId  = 0x1209;
    static constexpr auto productId = 0x0001;
    // 32 KB of RAM: the default 4 KiB buffers each way are a quarter of it.
    static constexpr std::size_t sendBufferSize = 1024;
    static constexpr std::size_t recvBufferSize = 1024;
};

using Usb = Kvasir::USB::CdcAcm<HW::UsbBackend, Clock, UsbConfig>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         Kvasir::StackUsage,
                                         HW::LedPinConfig,
                                         Usb>;

int main() {
    UC_LOG_I("samd21_bench usb_tty on {}", HW::Board::name);
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    // First contact with this board: what the controller can check about itself, a line each,
    // so that "it does not enumerate" comes with the assumption that was wrong.
    static_cast<void>(Usb::selfTest());

    bool                      connected = false;
    std::array<std::byte, 64> chunk{};
    std::size_t               held = 0;
    Kvasir::Every<Clock>      blink{std::chrono::milliseconds{500}};

    while(true) {
        if(bool const now = Usb::isConnected(); now != connected) {
            connected = now;
            UC_LOG_I("usb: host {} the port", connected ? "opened" : "closed");
        }

        // Echo: read what fits into one packet, and hold it until the send side takes it.
        if(held == 0) {
            std::byte b{};
            while(held != chunk.size() && Usb::getRecvBuffer().popInto(b)) { chunk[held++] = b; }
        }
        if(held != 0 && Usb::isSendReady() && Usb::send(std::span{chunk}.first(held))) { held = 0; }

        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector and whoever else extends it
    }
}

template struct Kvasir::Startup::Start<Startup>;
