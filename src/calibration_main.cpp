// samd21_bench calibration: Kvasir::Nvm::calibration() on a real die, against the decoders it replaced. Judges itself:
// CAL|DONE|ok=..|fail=..
//
// What it shows
//   - Kvasir::Nvm::calibration() (chip_atsam_common NvmCalibration.hpp over chip_atsamd21's layout trait,
//     chip/NvmCalibration_Traits.hpp): the NVM software calibration area at 0x806020, every field of SAM D21
//     DS40001882L 10.3.2 Table 10-8 decoded by name, read with two Kvasir::Memory word loads
//   - the DFLL's factory trim (DFLL::factoryTrim) is the area's DFLL48M COARSE CAL where that field is programmed
//   - the USB pad calibration (USB::Sam::Traits::padCalibration) is the area's TRANSN / TRANSP / TRIM where programmed
//   - the old firmware path - Kvasir::BitField<34, 27> / <37, 35> over the same 8 bytes - gives the same ADC LINEARITY
//     (the field that straddles the two words) and ADC BIASCAL as the new decode
#include "HWConfig.hpp"

#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Register/BitField.hpp>
#include <kvasir/Register/Memory.hpp>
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

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig>;

namespace {
std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("CAL|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main

    auto const cal = Kvasir::Nvm::calibration();
    UC_LOG_I(
      "CAL|FIELDS|adcLinearity={:#04x}|adcBiasCal={}|osc32kCal={:#04x}|usbTransn={}|usbTransp={}|"
      "usbTrim={}|"
      "dfllCoarse={}",
      cal.adcLinearity,
      cal.adcBiasCal,
      cal.osc32kCal,
      cal.usbTransn,
      cal.usbTransp,
      cal.usbTrim,
      cal.dfllCoarse);

    auto const trim = Kvasir::DFLL::factoryTrim();
    judge(cal.dfllCoarse == 0x3FU ? trim == Kvasir::DFLL::midRange : trim.coarse == cal.dfllCoarse,
          "DFLL::factoryTrim is DFLL48M COARSE CAL (63:58)");

#if __has_include( \
  <kvasir/Devices/USB/Device.hpp>)   // the image links kvasir_devices: HWConfig.hpp has the USB traits
    auto const pad = Kvasir::USB::Sam::Traits::padCalibration();
    judge((cal.usbTransn == 0x1FU || pad.transn == cal.usbTransn)
            && (cal.usbTransp == 0x1FU || pad.transp == cal.usbTransp)
            && (cal.usbTrim == 0x7U || pad.trim == cal.usbTrim),
          "USB padCalibration is TRANSN/TRANSP/TRIM (49:45, 54:50, 57:55)");
#else
    judge(false, "USB padCalibration: no USB traits in this image");
#endif

    // the path the firmwares had: the two words as 8 bytes (little endian) through BitField
    std::array<std::uint32_t, 2> words{};
    Kvasir::Memory::loadWords(Kvasir::Nvm::CalibrationLayout::address, words.data(), words.size());
    auto const                     bytes = std::bit_cast<std::array<std::byte, 8>>(words);
    Kvasir::BitField<34, 27> const linearity(bytes);
    Kvasir::BitField<37, 35> const bias(bytes);
    UC_LOG_I("CAL|WORDS|{:#010x}|{:#010x}|bitfield|linearity={:#04x}|bias={}",
             words[0],
             words[1],
             linearity.asValue(),
             bias.asValue());
    judge(linearity.asValue() == cal.adcLinearity && bias.asValue() == cal.adcBiasCal,
          "ADC LINEARITY (34:27, two words) and BIASCAL (37:35) equal the BitField path");

    UC_LOG_I("CAL|DONE|ok={}|fail={}", ok, fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
