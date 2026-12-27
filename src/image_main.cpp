// samd21_bench image: the flash self-check (Kvasir::ImageCheck, kvasir/Runtime/ImageCheck.hpp) on the SAM D21. The build
// writes the image's segments and CRC-32 into a descriptor (IMAGE_CRC); the DSU's CRC32 command (chip/atsam_common
// ImageCheck.hpp, SamDsu) and the CPU (Software) each compute it, a whole pass and one paced 2 KiB chunk a turn;
// both must equal the descriptor. One IMAGE|... line a comparison, then IMAGE|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <chip/atsam_common/ImageCheck.hpp>
#include <chrono>
#include <cstdint>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/ImageCheck.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <kvasir/Util/Periodic.hpp>
#include <string_view>

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

namespace IC = Kvasir::ImageCheck;

// the DSU paced by the main loop: one 2 KiB chunk a turn
using DsuCheck      = IC::Checker<IC::SamDsu<>, IC::EveryTurn<2048>>;
using SoftwareCheck = IC::Checker<IC::Software<>>;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         DsuCheck>;

namespace {
int ok   = 0;
int fail = 0;

void judge(bool                      good,
           std::string_view          what,
           std::uint32_t             crc,
           std::chrono::microseconds took) {
    (good ? ok : fail) += 1;
    UC_LOG_I("IMAGE|{}|crc={:#010x}|{}|{}",
             what,
             crc,
             took,
             good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}

template<typename F>
std::chrono::microseconds timed(F&& f) {
    auto const start = Clock::now();
    f();
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
}
}   // namespace

int main() {
    UC_LOG_I("samd21_bench image on {}: DSU CRC32 vs software vs the build's descriptor",
             HW::Board::name);
    std::uint32_t const want = DsuCheck::descriptor().crc;

    auto const sw = timed([] { (void)SoftwareCheck::runPass(); });
    judge(SoftwareCheck::lastResult() == IC::Result::ok,
          "software pass",
          SoftwareCheck::lastCrc(),
          sw);

    std::uint32_t turns = 0;
    auto const    paced = timed([&] {
        while(DsuCheck::passes() == 0 && turns < 10'000) {
            Startup::run<Kvasir::Hook::MainLoop>();
            ++turns;
        }
    });
    judge(DsuCheck::lastResult() == IC::Result::ok && DsuCheck::lastCrc() == want,
          "dsu paced pass",
          DsuCheck::lastCrc(),
          paced);
    UC_LOG_I("IMAGE|dsu turns={}", turns);

    auto const whole = timed([] { (void)DsuCheck::runPass(); });
    judge(DsuCheck::lastResult() == IC::Result::ok && DsuCheck::dropped() == 0,
          "dsu whole pass",
          DsuCheck::lastCrc(),
          whole);
    UC_LOG_I("IMAGE|DONE|ok={}|fail={}", ok, fail);

    Kvasir::Every<Clock> blink{std::chrono::milliseconds{500}};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Board::led{})); }
        Startup::run<Kvasir::Hook::MainLoop>();
    }
}

template struct Kvasir::Startup::Start<Startup>;
