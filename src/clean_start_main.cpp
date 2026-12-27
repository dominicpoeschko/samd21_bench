// samd21_bench clean_start: the SAM D21 image started the way a bootloader starts it - a jump into its own reset
// vector, no reset - with core and clock state a reset would have cleared (test_examples 127_clean_start is the RP
// twin). The start after each jump checks from main that Startup put everything back. Judges itself:
// SAMCLEAN|DONE|ok=..|failed=..
//
// What it shows
//   - Kvasir::Startup::Sam::restartIfNotFromReset() (chip_atsam_common StartUp.hpp, FirstInitStep): this image sits
//     at flash address 0, so a start that is no reset can only be a jump - it resets the chip once (SysResetReq) and
//     the next start reports `restartedAfterJump()`. Every check below therefore runs after that restart: the jump's
//     marker in the NVIC is gone (a reset clears it), the tour record in .noInit is not
//   - the naked reset entry (Kvasir_SDK StartUp.hpp): `cpsid i`, CONTROL = 0, MSP from word 0 before any compiled
//     instruction; Detail::cleanCore(): SysTick stopped, PendSV/SysTick pending cleared, VTOR
//   - Kvasir::Startup::Sam::StartTraits::parkMainClock() (chip_atsamd21 Start.hpp, called by FirstInitStep): GCLK0 moved off the DFLL to
//     OSC8M (ONDEMAND set on the DFLL first, DS40001882 15.6.2.6) before this board's clock tree rewrites the DFLL
//     (`DFLL::enableUsbRecovery`) - every jump here leaves GCLK0 on the DFLL, so every step takes that path
//
// Steps: 0 SysTick running with TICKINT and a 100-cycle reload, PRIMASK clear; 1 PendSV pending (no handler: the
// unhandled-interrupt panic if taken); 2 CONTROL.SPSEL = 1 with PSP in a buffer of its own; 3 PRIMASK set and IRQ 26
// (PTC, unused here; DS40001882 Table 11-3) enabled and pending.
#include "HWConfig.hpp"
//
#include <array>
#include <chrono>
#include <cstdint>
#include <kvasir/Register/Register.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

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
constexpr std::uint32_t spareIrq = 26;   // PTC (DS40001882 Table 11-3): in no Startup list here

// Armv6-M ARM DDI0419E B3.2, B3.3, B3.4: the core package's generated registers
using SystCsr = Kvasir::Peripheral::SYSTICK::Registers<>::CSR;
using SystRvr = Kvasir::Peripheral::SYSTICK::Registers<>::RVR;
using SystCvr = Kvasir::Peripheral::SYSTICK::Registers<>::CVR;
using Icsr    = Kvasir::Peripheral::SCB::Registers<>::ICSR;
using Iser    = Kvasir::Peripheral::NVIC::Registers<>::ISER<0>;
using Ispr    = Kvasir::Peripheral::NVIC::Registers<>::ISPR<0>;
// the jump's marker: IRQ 26's priority, 0 after any reset (DDI0419E B3.4.7, Table B3-18), word access only
using MarkerIpr = Kvasir::Peripheral::NVIC::Registers<>::IPR<spareIrq / 4U>;
using MarkerPri = MarkerIpr::PRI<spareIrq % 4U>;
// 0x80 in the byte: PRI is bits 7:6 on the M0+
constexpr std::uint32_t markerLevel = 2U;

// a register's whole word (Register::readWhole / writeWhole): the values, not the fields
template<typename Reg>
std::uint32_t rd() {
    return Kvasir::Register::readWhole(Reg::FULLREGISTER);
}

template<typename Reg>
void wr(std::uint32_t v) {
    Kvasir::Register::writeWhole(Reg::FULLREGISTER, v);
}

std::uint32_t addressOf(void (*f)()) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(f));
}

std::uint32_t control() {
    std::uint32_t v{};
    asm volatile("mrs %0, control" : "=r"(v));
    return v;
}

// a one-bit field reads 1 (enum-typed fields included)
template<typename Field>
bool readsOne(Field f) {
    return static_cast<std::uint32_t>(get<0>(apply(read(f)))) != 0;
}

bool jumpMarked() { return get<0>(apply(read(MarkerPri::pri))) == markerLevel; }

// a field write of the word: the word access NVIC_IPR needs, a read-modify-write
void markJump(bool on) { apply(write(MarkerPri::pri, on ? markerLevel : 0U)); }

// GCLK GENCTRL of generator 0: indirect, an 8-bit write of the ID then a read (DS40001882 15.6.4.1); SRC 12:8
std::uint32_t gclk0Source() {
    using GenCtrl = Kvasir::Peripheral::GCLK::Registers<>::GENCTRL;
    Kvasir::Register::writeLane<std::uint8_t, 0>(GenCtrl::FULLREGISTER, std::uint8_t{0});
    return static_cast<std::uint32_t>(get<0>(apply(read(GenCtrl::src))));
}

constexpr std::array<std::string_view, 4> stepName{"SysTick running, PRIMASK clear",
                                                   "PendSV pending",
                                                   "CONTROL.SPSEL = 1",
                                                   "PRIMASK, IRQ 26 pending"};

struct Tour {
    static constexpr std::uint32_t magicValue  = 0xC1EA'5D21U;
    static constexpr std::uint32_t expectValue = 0x5E1F'0D21U;
    std::uint32_t                  magic;
    std::uint32_t                  expect;
    std::uint32_t                  step;
    std::uint32_t                  ok;
    std::uint32_t                  failed;
    std::uint32_t                  sourceBefore;   // GCLK0's source right before the jump
};

[[gnu::section(".noInit")]] Tour volatile tour;
[[gnu::section(".noInit")]] alignas(8) std::array<std::uint32_t,
                                                  256> processStack;

[[noreturn]] void jumpToSelf(std::uint32_t control,
                             std::uint32_t psp) {
    auto const* v = reinterpret_cast<std::uint32_t const*>(addressOf(&_LINKER_vectors_start_));
    asm volatile(
      ".syntax unified   \n"
      "msr psp, %[psp]   \n"
      "msr control, %[c] \n"
      "isb               \n"
      "msr msp, %[sp]    \n"
      "bx %[entry]       \n"
      :
      : [psp] "r"(psp), [c] "r"(control), [sp] "r"(v[0]), [entry] "r"(v[1])
      : "memory");
    __builtin_unreachable();
}

[[noreturn]] void dirtyAndJump(unsigned step) {
    std::uint32_t ctrl = 0;
    std::uint32_t psp  = 0;
    asm volatile("cpsid i" ::: "memory");
    switch(step) {
    case 0:
        wr<SystRvr>(100);
        wr<SystCvr>(0);
        apply(set(SystCsr::enable), set(SystCsr::tickint), set(SystCsr::clksource));
        asm volatile("cpsie i" ::: "memory");
        break;
    case 1: apply(set(Icsr::pendsvset)); break;
    case 2:
        ctrl = 1U << 1;
        psp  = static_cast<std::uint32_t>(
          reinterpret_cast<std::uintptr_t>(processStack.data() + processStack.size()));
        break;
    case 3:
        apply(set(Iser::SETENA<spareIrq>::setena));
        apply(set(Ispr::SETPEND<spareIrq>::setpend));
        break;
    default: break;
    }
    jumpToSelf(ctrl, psp);
}

void check(unsigned step) {
    std::uint32_t const c         = control();
    std::uint32_t const src       = gclk0Source();
    bool const          restarted = Kvasir::Startup::Sam::restartedAfterJump();
    bool const          core      = restarted && c == 0 && tour.sourceBefore == 7U
                                 && src == 7U;   // 0x07 DFLL48M (15.8.4): on it before and again after
    bool                good      = core;
    switch(step) {
    case 0:
        good = good && readsOne(SystCsr::enable) && readsOne(SystCsr::tickint)
            && readsOne(SystCsr::clksource) && rd<SystRvr>() != 100U;
        break;
    case 1: good = good && !readsOne(Icsr::pendsvset); break;
    case 3:
        good = good && !readsOne(Ispr::SETPEND<spareIrq>::setpend)
            && !readsOne(Iser::SETENA<spareIrq>::setena);
        break;
    default: break;
    }
    if(good) {
        tour.ok = tour.ok + 1;
    } else {
        tour.failed = tour.failed + 1;
    }
    UC_LOG_I(
      "SAMCLEAN|CHECK|{}|{}|reached main|restarted={} CONTROL={:#x} GCLK0 source before {:#x} now "
      "{:#x}|{}",
      step,
      stepName[step],
      restarted,
      c,
      tour.sourceBefore,
      src,
      std::string_view{good ? "ok" : "FAIL"});
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    // the jump's own marker, or - the image restarts after a jump (above) - the restart's
    bool const tourStart = tour.magic == Tour::magicValue && tour.expect == Tour::expectValue
                        && (jumpMarked() || Kvasir::Startup::Sam::restartedAfterJump());
    tour.expect          = 0;
    markJump(false);
    if(!tourStart) {
        tour.magic  = Tour::magicValue;
        tour.ok     = 0;
        tour.failed = 0;
        tour.step   = 0;
        UC_LOG_I("samd21_bench clean_start on {}: {} steps, each a jump into the reset vector",
                 HW::Board::name,
                 stepName.size());
    } else {
        check(tour.step);
        tour.step = tour.step + 1;
    }
    if(tour.step < stepName.size()) {
        UC_LOG_I("SAMCLEAN|STEP|{}|{} -> jump", tour.step, stepName[tour.step]);
        auto const until = Clock::now() + std::chrono::milliseconds{100};
        while(Clock::now() < until) {}
        tour.sourceBefore = gclk0Source();
        tour.expect       = Tour::expectValue;
        markJump(true);
        dirtyAndJump(tour.step);
    }
    UC_LOG_I("SAMCLEAN|DONE|ok={}|failed={}", tour.ok, tour.failed);

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
