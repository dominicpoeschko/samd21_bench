#pragma once

// uc_log.hpp reads kvasir_config.hpp (log sink, log clock) before anything else; every other header in
// any order.
#include "boards/Generic.hpp"
#include "chip/chip.hpp"
#include "uc_log/uc_log.hpp"
#ifdef KVASIR_DEVICES
    // the USB backend: only in an image that links kvasir_devices (usb_tty, ...; kvasir::bus defines KVASIR_DEVICES)
    #include "chip/Usb_Traits.hpp"
    #include "chip/atsam_common/usb/Backend.hpp"
#endif

using Clock = HW::SystickClock;

namespace HW {
using ComBackend = uc_log::ComBackend<uc_log::Tag::User>;

// 48 MHz for the CPU and for the USB out of the one DFLL48M, with no crystal on the board: the
// DFLL in USB clock recovery mode (chip/DFLL.hpp), locked to the host's start-of-frame. Without a
// host it runs on the factory's coarse value, as in open loop. Through chip_atsamd21's Tree
// (chip/ClockTree.hpp): generator 0 undivided (GENDIV.DIV 1, DS40001882 15.8.4: 0 and 1 both "not
// divided"); the flash wait states for 48 MHz at 2.7 V to 3.63 V (SAM D21 Table 37-42,
// chip/ClockLimits.hpp): 1, set before the CPU is switched over; GCLK_USB routed from generator 0
// (the 48 MHz the USB module needs, 32.5.3) only in a main with the USB backend (kvasir_devices).
#ifdef KVASIR_DEVICES
inline constexpr bool usbMain = true;
#else
inline constexpr bool usbMain = false;
#endif
struct ClockSettings {
    using Tree = Kvasir::Clocks::Sam::Tree<{.cpu  = clockSpeedValue,
                                            .kind = Kvasir::Clocks::Sam::Source::dfllUsbRecovery,
                                            .usbClock = usbMain}>;
    static_assert(Tree::waitStates == 1,
                  "the expected wait states");

    // What SysTick and the USB backend claim (chip/atsam_common/Clocks.hpp): the CPU's clock and, in
    // a USB main, GCLK_USB at 48 MHz, both from the Tree.
    using Provides = Tree::Provides;

    static void coreClockInit() { Tree::coreClockInit(); }

    // nothing beyond the core clock; the mains that route more (cancel, eic, hal, wdt, ...) call it first
    static void peripheryClockInit() {}
};

struct LedPinConfig {
    static constexpr auto initStepPinConfig = list(makeOutput(Board::led{}));
};

#ifdef KVASIR_DEVICES
// The chip's half of the USB device (kvasir/Devices/USB).
template<typename Clock, typename Config>
using UsbBackend = Kvasir::USB::Sam::Backend<Clock, Config>;
#endif

#ifdef SAMD21_BENCH_CLOCK_TOO_FAST
// Fails on purpose (README "The SAM clock messages"): Table 37-42 has no wait-state count above 48 MHz, and the
// message names the frequency, the supply and the table.
inline constexpr unsigned tooFastWaitStates
  = Kvasir::Nvm::waitStates<49'000'000, Kvasir::Nvm::Supply::from2V7>();
#endif
}   // namespace HW
