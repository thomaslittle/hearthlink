#pragma once

#include "core/reconnect_policy.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace hearthlink {

struct BgraFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // width * height * 4 (BGRA)
};

// Renders a crisp, readable dark status slate in BGRA format using a built-in pixel font.
// Used when the TV is disconnected, unauthorized, asleep, or showing protected (FLAG_SECURE) video.
BgraFrame render_status_slate(const TvStatusSnapshot &snapshot, uint32_t width = 1280, uint32_t height = 720);

} // namespace hearthlink
