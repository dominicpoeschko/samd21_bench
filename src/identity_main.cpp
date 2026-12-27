// samd21_bench identity: which SAM D21 this image is for, as the chip package states it, against what the silicon
// says in DSU.DID. Judges itself: IDENT|DONE|ok=..|fail=..
//
// What it shows
//   - the chip package's identity: Kvasir::Chip::part / partName (chip_atsamd21 src/chip/Variant.hpp), from the part's
//     define in cmake/variants/<part>.cmake (KVASIR_CHIP_ATSAMD21G18A or KVASIR_CHIP_ATSAMD21G17L, with
//     KVASIR_CHIP_ATSAMD21 and KVASIR_CHIP_FAMILY_SAM; every part has one, the default G17L too)
//   - which KVASIR_CHIP_* macros the TU sees, each tested with `defined()` (gcc -Wundef), judged against Chip::part
//   - DSU.DID read through the field API (SAM D21 datasheet DS40001882L 13.13.9 "Device Identification"): PROCESSOR
//     0x1 (Cortex-M0+), FAMILY 0x0 (SAM D), SERIES 0x01, and DIE / DEVSEL against the part - SAM D21/DA1 errata
//     Table 1 "SAM D21 Family Silicon Device Identification": ATSAMD21G18A 0x10010x05, ATSAMD21G17L 0x10012x96
//     (x = the die revision, logged only). The CPU reads the DSU without any unlock: "There are no restrictions when
//     accessing DSU registers from the CPU" (13.11.2.3); the PAC only write-protects (11.6.1), and the DSU's APB
//     clock is on at reset (PM.APBBMASK reset 0x0000007F, bit 1 DSU, 16.8.9)
#include "HWConfig.hpp"

#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/Panic.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <peripherals/DSU.hpp>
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
using Kvasir::Chip::Part;
using Did = Kvasir::Peripheral::DSU::Registers<>::DID;

#ifdef KVASIR_CHIP_ATSAMD21G18A
constexpr bool macroG18A = true;
#else
constexpr bool macroG18A = false;
#endif
#ifdef KVASIR_CHIP_ATSAMD21G17L
constexpr bool macroG17L = true;
#else
constexpr bool macroG17L = false;
#endif
#if defined(KVASIR_CHIP_ATSAMD21) && defined(KVASIR_CHIP_FAMILY_SAM)
constexpr bool macroSeriesFamily = true;
#else
constexpr bool macroSeriesFamily = false;
#endif

// errata Table 1: DIE and DEVSEL of the part (DID = 0x1001'D'x'SS: D = die, x = revision, SS = DEVSEL)
constexpr std::uint32_t expectedDie(Part p) { return p == Part::atsamd21g18a ? 0x0U : 0x2U; }

constexpr std::uint32_t expectedDevsel(Part p) { return p == Part::atsamd21g18a ? 0x05U : 0x96U; }

std::uint32_t ok   = 0;
std::uint32_t fail = 0;

void judge(bool             good,
           std::string_view what) {
    if(good) {
        ++ok;
    } else {
        ++fail;
    }
    UC_LOG_I("IDENT|CHECK|{}|{}", what, std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main

    UC_LOG_I("IDENT|part={}|macros|G18A={}|G17L={}|ATSAMD21+FAMILY_SAM={}",
             Kvasir::Chip::partName,
             macroG18A,
             macroG17L,
             macroSeriesFamily);
    judge(macroG18A == (Kvasir::Chip::part == Part::atsamd21g18a),
          "KVASIR_CHIP_ATSAMD21G18A exactly on the G18A");
    judge(macroG17L == (Kvasir::Chip::part == Part::atsamd21g17l),
          "KVASIR_CHIP_ATSAMD21G17L exactly on the G17L");
    judge(macroSeriesFamily, "KVASIR_CHIP_ATSAMD21 and KVASIR_CHIP_FAMILY_SAM set");

    auto const did       = apply(read(Did::processor),
                                 read(Did::family),
                                 read(Did::series),
                                 read(Did::die),
                                 read(Did::revision),
                                 read(Did::devsel));
    auto const processor = static_cast<std::uint32_t>(get<0>(did));
    auto const family    = static_cast<std::uint32_t>(get<1>(did));
    auto const series    = static_cast<std::uint32_t>(get<2>(did));
    auto const die       = static_cast<std::uint32_t>(get<3>(did));
    auto const revision  = static_cast<std::uint32_t>(get<4>(did));
    auto const devsel    = static_cast<std::uint32_t>(get<5>(did));
    UC_LOG_I(
      "IDENT|DID|processor={:#x}|family={:#x}|series={:#04x}|die={:#x}|revision={:#x}|devsel={:#"
      "04x}",
      processor,
      family,
      series,
      die,
      revision,
      devsel);
    judge(processor == 0x1U && family == 0x0U && series == 0x01U,
          "DID: a Cortex-M0+ SAM D, series 0x01 (DS40001882L 13.13.9)");
    judge(die == expectedDie(Kvasir::Chip::part) && devsel == expectedDevsel(Kvasir::Chip::part),
          "DID.DIE and DID.DEVSEL are Chip::part's (errata Table 1)");

    UC_LOG_I("IDENT|DONE|ok={}|fail={}", ok, fail);
    Kvasir::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
