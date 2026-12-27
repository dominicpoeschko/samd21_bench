#pragma once
// A bare ATSAMD21G18A: nothing but the USB pins (which the backend knows) and one LED. A real
// board gets a header of its own next to this one once it is on the bench.
#include "chip/atsam_common/Io.hpp"

#include <string_view>

namespace HW { namespace Board {
    inline constexpr std::string_view name = "generic ATSAMD21G18A";

    // PA17: the LED of the Arduino Zero / Feather M0 family ("D13"). PLACEHOLDER until the board
    // is known.
    using led = decltype(makePinLocation(Kvasir::Io::portA, Kvasir::Io::pin17));
}}   // namespace HW::Board
