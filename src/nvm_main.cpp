// samd21_bench nvm: the SAM NVM driver's page writes (chip/atsam_common/NVMCTRL.hpp, the path the EEPROM
// emulator and the flash journal take) on the last row of the main flash, round after round: erase the row,
// write its four pages, read them back. The G18A has no RWWEE section, so main flash it is.
//
// With NVMCTRL.CTRLB.MANW = 0 the last page-buffer word starts an automatic page write (DS40001882L
// 22.6.4.3.2) and the driver's WP command writes the page a second time; with MANW = 1 only the WP writes.
// The log says which mode the chip is in, how long a page write took, and whether any NVM error
// (the driver's Nvm::Result: STATUS.PROGE/LOCKE/NVME, a timeout, a word that did not read back) came up.
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/NVMCTRL.hpp>
#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <kvasir/Register/Memory.hpp>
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

namespace {
using Flash = Kvasir::Nvm::Flash;
using NVM   = Kvasir::Peripheral::NVMCTRL::Registers<>;

// The last row of the G18A's 256 KB: far above the image (about 40 KB).
constexpr std::uint32_t flashSize = 256 * 1024;
constexpr std::uint32_t row       = flashSize - Flash::rowSize;
constexpr std::size_t   pages     = Flash::rowSize / Flash::pageSize;
constexpr std::size_t   words     = Flash::pageSize / 4;
constexpr int           rounds    = 50;

constexpr std::uint32_t word(std::uint32_t round,
                             std::size_t   page,
                             std::size_t   i) {
    return (round << 16U) ^ (static_cast<std::uint32_t>(page) << 8U) ^ static_cast<std::uint32_t>(i)
         ^ 0xA5A50000U;
}

std::uint32_t readWord(std::uint32_t address) {
    return Kvasir::Memory::load<std::uint32_t>(address);
}

struct Result {
    int                       badWords{};
    int                       nvmErrors{};
    std::chrono::microseconds slowestPage{};
};

Result round(std::uint32_t r) {
    Result res{};
    if(auto const e = Kvasir::Nvm::eraseRow<Kvasir::Nvm::Array::main>(row); !e) {
        ++res.nvmErrors;
        UC_LOG_W("round {}: erase: {}", r, e.error());
    }
    for(std::size_t p = 0; p != pages; ++p) {
        std::array<std::uint32_t, words> data{};
        for(std::size_t i = 0; i != words; ++i) { data[i] = word(r, p, i); }
        auto const start   = Clock::now();
        auto const written = Flash::writePage<Kvasir::Nvm::Array::main>(
          row + static_cast<std::uint32_t>(p * Flash::pageSize),
          data.begin(),
          data.end());
        auto const took
          = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
        if(took > res.slowestPage) { res.slowestPage = took; }
        if(!written) {
            ++res.nvmErrors;
            UC_LOG_W("round {} page {}: {}", r, p, written.error());
        }
    }
    for(std::size_t p = 0; p != pages; ++p) {
        for(std::size_t i = 0; i != words; ++i) {
            if(readWord(row + static_cast<std::uint32_t>(p * Flash::pageSize + i * 4))
               != word(r, p, i))
            {
                ++res.badWords;
            }
        }
    }
    return res;
}
}   // namespace

int main() {
    std::uint32_t const ctrlb = get<0>(apply(read(NVM::CTRLB::FULLREGISTER)));
    UC_LOG_I(
      "samd21_bench nvm on {}: CTRLB {:#010x} (MANW {}, RWS {}), row {:#x}, {} pages of {} bytes",
      HW::Board::name,
      ctrlb,
      Kvasir::Register::extract(NVM::CTRLB::manw, ctrlb),
      Kvasir::Register::extract(NVM::CTRLB::rws, ctrlb),
      row,
      pages,
      Flash::pageSize);

    // The same rounds in the CTRLB the firmware has, then with MANW cleared for comparison; CTRLB is
    // put back afterwards.
    for(std::uint32_t const manw :
        std::initializer_list<std::uint32_t>{Kvasir::Register::extract(NVM::CTRLB::manw, ctrlb),
                                             0U})
    {
        apply(write(NVM::CTRLB::manw, manw));
        int        bad    = 0;
        int        errors = 0;
        auto       worst  = std::chrono::microseconds{};
        auto const start  = Clock::now();
        for(int r = 0; r != rounds; ++r) {
            auto const res = round(static_cast<std::uint32_t>(r));
            bad += res.badWords;
            errors += res.nvmErrors;
            if(res.slowestPage > worst) { worst = res.slowestPage; }
            Startup::run<Kvasir::Hook::MainLoop>();
        }
        auto const took
          = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
        static_cast<void>(Kvasir::Nvm::eraseRow<Kvasir::Nvm::Array::main>(row));
        UC_LOG_I("NVM|MANW{}|{}|{}|{}|{}|{}", manw, rounds, bad, errors, worst, took);
    }
    apply(write(NVM::CTRLB::FULLREGISTER, ctrlb));
    UC_LOG_I("NVM|DONE");

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
