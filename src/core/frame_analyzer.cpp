#include "core/frame_analyzer.hpp"

#include <algorithm>

namespace hearthlink {

bool is_luma_plane_black(const uint8_t *y_plane, uint32_t width, uint32_t height,
                         uint32_t stride, uint8_t max_luma) {
    if (!y_plane || width == 0 || height == 0 || stride < width) {
        return false;
    }
    const uint32_t step_x = std::max<uint32_t>(1, width / 24);
    const uint32_t step_y = std::max<uint32_t>(1, height / 16);
    for (uint32_t y = step_y / 2; y < height; y += step_y) {
        const uint8_t *row = y_plane + static_cast<size_t>(y) * stride;
        for (uint32_t x = step_x / 2; x < width; x += step_x) {
            if (row[x] > max_luma) {
                return false;
            }
        }
    }
    return true;
}

bool is_bgra_frame_black(const uint8_t *bgra, uint32_t width, uint32_t height,
                         uint32_t stride, uint8_t max_channel) {
    if (!bgra || width == 0 || height == 0 || stride < width * 4u) {
        return false;
    }
    const uint32_t step_x = std::max<uint32_t>(1, width / 24);
    const uint32_t step_y = std::max<uint32_t>(1, height / 16);
    for (uint32_t y = step_y / 2; y < height; y += step_y) {
        const uint8_t *row = bgra + static_cast<size_t>(y) * stride;
        for (uint32_t x = step_x / 2; x < width; x += step_x) {
            const uint8_t *px = row + static_cast<size_t>(x) * 4u;
            if (px[0] > max_channel || px[1] > max_channel || px[2] > max_channel) {
                return false;
            }
        }
    }
    return true;
}

ProtectedVideoTracker::ProtectedVideoTracker(uint64_t black_threshold_ms)
    : black_threshold_ms_(black_threshold_ms) {}

void ProtectedVideoTracker::reset() {
    black_streak_ = false;
    black_since_ms_ = 0;
    last_probe_ms_ = 0;
    sustained_black_ = false;
    flag_secure_seen_ = false;
    protected_active_ = false;
}

bool ProtectedVideoTracker::on_frame(bool frame_is_black, uint64_t now_ms) {
    if (!frame_is_black) {
        black_streak_ = false;
        sustained_black_ = false;
        flag_secure_seen_ = false;
        protected_active_ = false;
        return false;
    }

    if (!black_streak_) {
        black_streak_ = true;
        black_since_ms_ = now_ms;
        return false;
    }

    if (now_ms >= black_since_ms_ && (now_ms - black_since_ms_) >= black_threshold_ms_) {
        sustained_black_ = true;
        if (flag_secure_seen_) {
            protected_active_ = true;
        }
        if (last_probe_ms_ == 0 || (now_ms >= last_probe_ms_ && (now_ms - last_probe_ms_) >= probe_interval_ms_)) {
            last_probe_ms_ = now_ms;
            return true;
        }
    }
    return false;
}

void ProtectedVideoTracker::on_flag_secure_probe(bool has_flag_secure, uint64_t now_ms) {
    last_probe_ms_ = now_ms;
    flag_secure_seen_ = has_flag_secure;
    protected_active_ = sustained_black_ && flag_secure_seen_;
}

} // namespace hearthlink
