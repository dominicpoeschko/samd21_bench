// samd21_bench dma_handoff: Kvasir::Hal::handToHardware() / takeFromHardware() / loadHardwareField()
// (Kvasir_SDK kvasir/Hal/DmaHandoff.hpp) around a DMAC transfer that needs no wiring - RAM to RAM on channel 0,
// started by software triggers. The descriptor and both buffers are plain memory: filled by the core, handed to the
// DMAC before the channel enable, taken back after TCMPL, then compared. Three rounds with other patterns, so a
// stale buffer cannot pass. One HANDOFF|... line a check, then HANDOFF|DONE|ok=..|fail=..
#include "HWConfig.hpp"
//
#include <array>
#include <chip/atsam_common/DMAC.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <kvasir/Hal/DmaHandoff.hpp>
#include <kvasir/Runtime/BootReport.hpp>
#include <kvasir/Runtime/FaultHandler.hpp>
#include <kvasir/Runtime/StackProtector.hpp>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using StackProtector = Kvasir::StackProtector<>;
using FaultHandler   = Kvasir::Fault::HandlerFor<>;

struct DmacConfig {
    static constexpr auto numberOfChannels = 1;
};

using Dma                   = Kvasir::DMAC::DmaBase<DmacConfig>;
using Descriptor            = Kvasir::DMAC::DmacDescriptor;
constexpr auto     channel  = Kvasir::DMAC::DMAChannel::ch0;
constexpr unsigned channelN = 0;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         FaultHandler,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         StackProtector,
                                         HW::LedPinConfig,
                                         Dma>;

namespace {
int ok   = 0;
int fail = 0;

void judge(bool             good,
           std::string_view what) {
    (good ? ok : fail) += 1;
    UC_LOG_I("HANDOFF|{}|{}", what, good ? std::string_view{"ok"} : std::string_view{"FAIL"});
}

constexpr std::size_t bytes = 64;
alignas(4) std::array<std::uint8_t,
                      bytes> source{};
alignas(4) std::array<std::uint8_t,
                      bytes> sink{};

std::uint8_t patternOf(std::size_t round,
                       std::size_t i) {
    return static_cast<std::uint8_t>(i * 37U + round * 101U + 5U);
}

// One RAM-to-RAM block: the core's memory until the channel enable, the DMAC's until TCMPL. TRIGACT is BEAT (start()),
// TRIGSRC DISABLE: each software trigger moves one byte, a trigger while one is pending is lost (D21 DS40001882L
// 20.6.2.6, SWTRIGCTRL 20.8.8), so the loop triggers until the block is done; a single descriptor disables the channel
// at the block's end (20.6.2.6). Returns the triggers it took, 0 without TCMPL.
std::size_t copyByDma(std::size_t round) {
    using Regs = Dma::Regs;
    for(std::size_t i = 0; i != bytes; ++i) {
        source[i] = patternOf(round, i);
        sink[i]   = 0;
    }
    // incrementing addresses point past the block's end (20.10.3, 20.10.4)
    Dma::rd<channel>() = Descriptor{
      {.dstInc = Descriptor::Dstinc::increment,
       .srcInc = Descriptor::Srcinc::increment,
       .count  = static_cast<std::uint16_t>(bytes),
       .src    = source.data() + bytes,
       .dst    = sink.data() + bytes}
    };
    static_cast<void>(Dma::takeEvent<channel>());
    Kvasir::Hal::handToHardware();
    apply(
      Dma::start<channel, Kvasir::DMAC::DMAPriority::p0, Kvasir::DMAC::TriggerSource::disable>());

    std::size_t triggers = 0;
    auto const  end      = Clock::now() + 10ms;
    auto        event    = Dma::ChannelEvent::none;
    while(event == Dma::ChannelEvent::none && Clock::now() < end) {
        apply(set(Regs::SWTRIGCTRL::swtrig0));
        ++triggers;
        event = Dma::takeEvent<channel>();
    }
    Kvasir::Hal::takeFromHardware();
    UC_LOG_I("HANDOFF|round {}: {}, {} software triggers, write-back VALID {}",
             round,
             event == Dma::ChannelEvent::complete ? std::string_view{"complete"}
             : event == Dma::ChannelEvent::error  ? std::string_view{"error"}
                                                  : std::string_view{"no event"},
             triggers,
             Dma::wd<channel>().isValid() ? 1 : 0);
    return event == Dma::ChannelEvent::complete ? triggers : 0;
}

std::size_t matching(std::size_t round) {
    std::size_t n = 0;
    for(std::size_t i = 0; i != bytes; ++i) {
        if(sink[i] == patternOf(round, i)) { ++n; }
    }
    return n;
}
}   // namespace

int main() {
    // the boot line (version, reset cause, what the run before ended in) came from Boot::Report before main
    UC_LOG_I(
      "samd21_bench dma_handoff on {}: DMAC channel {} RAM to RAM, {} bytes, software triggers",
      HW::Board::name,
      channelN,
      bytes);

    for(std::size_t round = 0; round != 3; ++round) {
        std::size_t const triggers = copyByDma(round);
        judge(triggers >= bytes, "the block completed (TCMPL), at least one trigger a byte");
        std::size_t const same = matching(round);
        UC_LOG_I("HANDOFF|round {}: {} of {} bytes as written", round, same, bytes);
        judge(same == bytes, "the DMAC's copy, read after takeFromHardware()");
    }
    judge(Dma::stopAndWait<channel>(), "the channel is off at the end");

    UC_LOG_I("HANDOFF|DONE|ok={}|fail={}", ok, fail);
    while(true) { Startup::run<Kvasir::Hook::MainLoop>(); }
}

template struct Kvasir::Startup::Start<Startup>;
