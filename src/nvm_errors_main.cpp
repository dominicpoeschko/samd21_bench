// samd21_bench nvm_errors: the SAM NVM driver's error results (chip/atsam_common/NVMCTRL.hpp, Kvasir::Nvm::Result)
// on the last rows of the G18A's 256 KB, region 15 of 16 (16 KB regions, DS40001882L Table 22-1).
//
// Each refusal the D21 can be made to give on purpose is made once: a bad key and an invalid command (PROGE, 22.8.1),
// a command while busy (PROGE, "also set if a previously written command is not completed yet"), an erase and a write
// in a region locked with the Lock Region command (LOCKE, 22.6.4.5 / 22.8.7), and a page written without its erase
// (no flag at all: only the read-back sees it). The log says what STATUS and INTFLAG held right after the command and
// how many polls READY stayed low. Then a store (CellEeprom on Nvm::Region) whose write the lock refused keeps the
// value pending and gets it into the flash by itself once Unlock Region lifts the lock.
//
// Not BOOTPROT: setting it needs a user-row write and a reset and makes the next J-Link flash fail; LR/UR lock "until
// the next Reset, or until the setting is changed again" (22.6.3) - nothing survives the run.
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/NVMCTRL.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Register/Memory.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <optional>
#include <string_view>

namespace {
using Flash = Kvasir::Nvm::Flash;
using NVM   = Kvasir::Peripheral::NVMCTRL::Registers<>;
using Kvasir::Nvm::Error;

constexpr std::uint32_t flashSize = 256 * 1024;
constexpr std::uint32_t row       = flashSize - Flash::rowSize;   // the raw cases' row
// the store's two rows just below it, in the same lock region
constexpr std::uint32_t storeBase = flashSize - 3 * Flash::rowSize;

using Region = Kvasir::Nvm::Region<storeBase, 2>;
using Store  = Kvasir::Flash::CellStore<Region, std::uint32_t>;
using Saved  = Kvasir::Flash::CellEeprom<Store, Clock>;
// case 8: rows 0-1, the image's own
using OverImageRegion = Kvasir::Nvm::Region<0, 2>;
using OverImage       = Kvasir::Flash::CellStore<OverImageRegion, std::uint32_t>;
}   // namespace

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Saved>;

namespace {
// CTRLA.CMD values (22.8.1): ER 0x02, LR 0x40, UR 0x41, PBC 0x44; CMDEX 0xA5
constexpr std::uint16_t key = 0xA5U << 8U;
constexpr std::uint16_t er  = 0x02;
constexpr std::uint16_t pbc = 0x44;

std::string_view name(std::optional<Error> e) {
    if(!e) { return "none"; }
    switch(*e) {
    case Error::lock:    return "lock";
    case Error::program: return "program";
    case Error::nvm:     return "nvm";
    case Error::timeout: return "timeout";
    case Error::verify:  return "verify";
    }
    return "?";
}

std::string_view okFail(bool pass) { return pass ? "ok" : "FAIL"; }

std::optional<Error> errorOf(Kvasir::Nvm::Result<> const& r) {
    if(r) { return std::nullopt; }
    return r.error();
}

std::uint32_t readWord(std::uint32_t address) {
    return Kvasir::Memory::load<std::uint32_t>(address);
}

struct Raw {
    std::uint16_t        status;   // right after the command write
    std::uint8_t         intflag;
    std::uint32_t        readyLowPolls;
    std::optional<Error> got;
};

// A command written by hand, around the driver: what the controller says at once, how long READY stays low, and the
// driver's reading of the flags afterwards (takeErrors, as Nvm::command does it).
Raw raw(std::uint16_t ctrla,
        std::uint32_t address,
        std::uint16_t second = 0) {
    while(!Kvasir::NVMCTRL::Traits::ready()) {}
    static_cast<void>(Kvasir::NVMCTRL::Traits::takeErrors());
    Kvasir::NVMCTRL::Traits::setAddr(address);
    apply(write(NVM::CTRLA::FULLREGISTER, ctrla));
    if(second != 0) { apply(write(NVM::CTRLA::FULLREGISTER, second)); }
    Raw r{};
    r.status  = get<0>(apply(read(NVM::STATUS::FULLREGISTER)));
    r.intflag = get<0>(apply(read(NVM::INTFLAG::FULLREGISTER)));
    while(!Kvasir::NVMCTRL::Traits::ready()) { ++r.readyLowPolls; }
    r.got = errorOf(Kvasir::Nvm::ErrorBits::fromBits(Kvasir::NVMCTRL::Traits::takeErrors()));
    return r;
}

// the lock commands through the driver's checked path
template<typename Cmd>
Kvasir::Nvm::Result<> lockRegion(Cmd           cmd,
                                 std::uint32_t address) {
    return Kvasir::Nvm::command<Kvasir::NVMCTRL::Traits::WriteBound>([=] {
        Kvasir::NVMCTRL::Traits::setAddr(address);
        apply(write(cmd),
              write(NVM::CTRLA::CMDEXValC::key));   // one store: CMD and CMDEX are the register
    });
}

constexpr std::uint32_t word(std::size_t i) { return 0xC0DE'0000U | static_cast<std::uint32_t>(i); }

std::array<std::uint32_t,
           Flash::pageSize / 4>
pageData() {
    std::array<std::uint32_t, Flash::pageSize / 4> d{};
    for(std::size_t i = 0; i != d.size(); ++i) { d[i] = word(i); }
    return d;
}

bool rowHoldsBase() {
    for(std::size_t i = 0; i != Flash::pageSize / 4; ++i) {
        if(readWord(row + static_cast<std::uint32_t>(i * 4)) != word(i)) { return false; }
    }
    return true;
}

bool rowBlank(std::uint32_t rowAddress) {
    for(std::uint32_t i = 0; i != Flash::rowSize; i += 4) {
        if(readWord(rowAddress + i) != 0xFFFF'FFFFU) { return false; }
    }
    return true;
}

int ok{};
int failed{};

void verdict(std::string_view     what,
             std::optional<Error> expected,
             std::optional<Error> got,
             Raw const*           r,
             bool                 extra = true) {
    bool const pass = expected == got && extra;
    (pass ? ok : failed) += 1;
    if(r != nullptr) {
        UC_LOG_I(
          "NVMERR|{}|expected {}|got {}|STATUS {:#06x}|INTFLAG {:#04x}|ready_low_polls={}|{}",
          what,
          name(expected),
          name(got),
          r->status,
          r->intflag,
          r->readyLowPolls,
          okFail(pass));
    } else {
        UC_LOG_I("NVMERR|{}|expected {}|got {}|{}", what, name(expected), name(got), okFail(pass));
    }
}

void run() {
    auto const data = pageData();

    // 0 base: erase, one page, read back
    {
        auto const erased = Kvasir::Nvm::eraseRow<Kvasir::Nvm::Array::main>(row);
        auto const written
          = erased ? Flash::writePage<Kvasir::Nvm::Array::main>(row, data.begin(), data.end())
                   : erased;
        verdict("base", std::nullopt, errorOf(written), nullptr, rowHoldsBase());
    }
    // 1 bad key: PBC with CMDEX 0x5A
    {
        auto const r = raw(static_cast<std::uint16_t>(pbc | (0x5AU << 8U)), row);
        verdict("bad_key", Error::program, r.got, &r);
    }
    // 2 invalid command: 0x03 is none of the CMD values
    {
        auto const r = raw(static_cast<std::uint16_t>(0x03U | key), row);
        verdict("invalid", Error::program, r.got, &r);
    }
    // 3 busy: ER, then PBC at once; the erase still completes. Two answers are both the part's: PROGE ("a previously
    // written command is not completed yet", 22.8.1; G17L rev G) or no error at all, the CTRLA write waiting the erase
    // out behind the main-array AHB stall (22.6.4.3.1; G18A rev D). The line names which one this part gave.
    {
        auto const r
          = raw(static_cast<std::uint16_t>(er | key), row, static_cast<std::uint16_t>(pbc | key));
        bool const progE = r.got == Error::program;
        verdict(progE ? "busy (PROGE)" : "busy (waited out)",
                progE ? r.got : std::nullopt,
                r.got,
                &r,
                rowBlank(row));
        static_cast<void>(
          Flash::writePage<Kvasir::Nvm::Array::main>(row,
                                                     data.begin(),
                                                     data.end()));   // case 0's data again
    }
    // 4, 5: the region locked with LR
    bool const locked = lockRegion(NVM::CTRLA::CMDValC::lr, row).has_value()
                     && (get<0>(apply(read(NVM::LOCK::FULLREGISTER))) & (1U << 15U)) == 0;
    UC_LOG_I("NVMERR|lock region 15: LOCK {:#06x}", get<0>(apply(read(NVM::LOCK::FULLREGISTER))));
    {
        auto const e = errorOf(Kvasir::Nvm::eraseRow<Kvasir::Nvm::Array::main>(row));
        verdict("lock_erase", Error::lock, e, nullptr, locked && rowHoldsBase());
    }
    {
        auto const e = errorOf(Flash::writePage<Kvasir::Nvm::Array::main>(row + Flash::pageSize,
                                                                          data.begin(),
                                                                          data.end()));
        verdict("lock_write", Error::lock, e, nullptr, locked);
    }
    static_cast<void>(lockRegion(NVM::CTRLA::CMDValC::ur, row));
    // 6 a page written over without its erase: one word asks for a 0 -> 1 that flash cannot do
    {
        auto changed = data;
        changed[3]   = data[3] | 0x0000'FFFFU;
        auto const e = errorOf(
          Flash::writePage<Kvasir::Nvm::Array::main>(row, changed.begin(), changed.end()));
        int bad{};
        for(std::size_t i = 0; i != changed.size(); ++i) {
            if(readWord(row + static_cast<std::uint32_t>(i * 4)) != changed[i]) { ++bad; }
        }
        verdict("no_erase", Error::verify, e, nullptr, bad == 1);
        UC_LOG_I("NVMERR|no_erase|bad words {}", bad);
    }
    // 7 a store that recovers by itself: its first write is refused (the region locked), turn() retries each turn
    // it is due, Unlock Region after 2.5 s, the retry after that gets it in
    {
        static_cast<void>(Kvasir::Nvm::eraseRows<Kvasir::Nvm::Array::main>(storeBase, 2));
        static_cast<void>(lockRegion(NVM::CTRLA::CMDValC::lr, storeBase));
        Saved::value()   = 0x1234'5678U;
        auto const first = Saved::writeValue();
        auto const start = Clock::now();
        bool       unlocked{};
        auto       stored = std::optional<std::chrono::milliseconds>{};
        while(Clock::now() - start < std::chrono::seconds{10}) {
            if(!unlocked && Clock::now() - start >= std::chrono::milliseconds{2'500}) {
                unlocked = lockRegion(NVM::CTRLA::CMDValC::ur, storeBase).has_value();
            }
            Startup::run<Kvasir::Hook::MainLoop>();
            if(!Saved::pending()) {
                stored
                  = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
                break;
            }
        }
        Store::forget();
        bool const in   = Store::load() == std::optional<std::uint32_t>{0x1234'5678U};
        bool const pass = !first && unlocked && stored && in;
        (pass ? ok : failed) += 1;
        UC_LOG_I(
          "NVMERR|recover|first write refused {}|stored after {}|failures before {}|loaded back "
          "{}|{}",
          !first,
          stored.value_or(std::chrono::milliseconds{-1}),
          Saved::retry().failures,
          in,
          okFail(pass));
    }

    // 8 a store over the image's own first rows: refused before the controller sees anything (FlashRegionBase's
    // outsideImage() against _LINKER_image_end_flash_), the rows unchanged
    {
        std::array<std::uint32_t, 8> before{};
        for(std::size_t i = 0; i != before.size(); ++i) {
            before[i] = readWord(static_cast<std::uint32_t>(i * 4));
        }
        auto const r = OverImage::store(1);
        bool       same{true};
        for(std::size_t i = 0; i != before.size(); ++i) {
            same = same && readWord(static_cast<std::uint32_t>(i * 4)) == before[i];
        }
        bool const refused = !r && r.error() == Kvasir::Flash::CellError::overlapsImage;
        bool const pass    = refused && same && !OverImageRegion::outsideImage();
        (pass ? ok : failed) += 1;
        UC_LOG_I("NVMERR|overlaps_image|expected overlapsImage|got {}|{}",
                 refused ? std::string_view{"overlapsImage"} : std::string_view{"something else"},
                 okFail(pass));
    }

    static_cast<void>(Kvasir::Nvm::eraseRows<Kvasir::Nvm::Array::main>(storeBase, 3));
    UC_LOG_I("NVMERR|DONE|ok={}|fail={}|stale flags {}|STATUS {:#06x}|LOCK {:#06x}",
             ok,
             failed,
             Kvasir::Nvm::staleFlags,
             get<0>(apply(read(NVM::STATUS::FULLREGISTER))),
             get<0>(apply(read(NVM::LOCK::FULLREGISTER))));
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    // user row word 0: EEPROM[2:0] = bits 6:4 (Table 10-7). "The EEPROM Emulation rows can be written regardless of the
    // region lock status" (22.6.2): with an EEPROM section the last rows would ignore LR, so the run needs none (7).
    std::uint32_t const user   = readWord(0x0080'4000U);
    std::uint32_t const eeprom = (user >> 4U) & 0x7U;
    UC_LOG_I(
      "samd21_bench nvm_errors on {}: row {:#x}, store rows {:#x}, LOCK {:#06x}, user row EEPROM "
      "{}",
      HW::Board::name,
      row,
      storeBase,
      get<0>(apply(read(NVM::LOCK::FULLREGISTER))),
      eeprom);
    if(eeprom != 7) {
        UC_LOG_W(
          "NVMERR|SKIP|the user row reserves an EEPROM section: the lock cases cannot be made");
    } else {
        run();
    }

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
