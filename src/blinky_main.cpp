// samd21_bench blinky: the ATSAMD21G18A variant of chip_atsamd21 on its own - linker script, the
// 48 MHz clock tree, SysTick, one pin, the RTT log. No USB.
#include "HWConfig.hpp"
//
#include <chrono>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig>;

int main() {
    UC_LOG_I("samd21_bench blinky on {}", HW::Board::name);
    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) {
            apply(toggle(HW::Board::led{}));
            UC_LOG_I("tick");
        }
        Startup::run<Kvasir::Hook::MainLoop>();   // StackProtector and whoever else extends it
    }
}

template struct Kvasir::Startup::Start<Startup>;
