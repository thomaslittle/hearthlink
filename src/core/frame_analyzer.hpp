#pragma once

#include <cstdint>

namespace hearthlink {

// Fast sampled check on a video frame's luma (Y) plane (NV12 or I420) or BGRA buffer.
// Returns true if every sampled pixel is uniformly near black (luma <= max_luma).
bool is_luma_plane_black(const uint8_t *y_plane, uint32_t width, uint32_t height,
                         uint32_t stride, uint8_t max_luma = 18);

bool is_bgra_frame_black(const uint8_t *bgra, uint32_t width, uint32_t height,
                         uint32_t stride, uint8_t max_channel = 18);

// Tracks sustained black frames combined with asynchronous `FLAG_SECURE` window queries
// to avoid false positives during brief fades while promptly reporting DRM black screens.
class ProtectedVideoTracker {
public:
    explicit ProtectedVideoTracker(uint64_t black_threshold_ms = 1500);

    void reset();

    // Call on each decoded video frame with monotonic timestamp in ms.
    // Returns true if the tracker wants an async `dumpsys window` FLAG_SECURE probe now.
    bool on_frame(bool frame_is_black, uint64_t now_ms);

    // Call when an async `dumpsys window` probe completes.
    void on_flag_secure_probe(bool has_flag_secure, uint64_t now_ms);

    // True when protected video (FLAG_SECURE / DRM) is confirmed active.
    bool is_protected() const { return protected_active_; }

    // True when frames have been continuously black past the threshold even before probe completes.
    bool is_sustained_black() const { return sustained_black_; }

private:
    uint64_t black_threshold_ms_ = 1500;
    uint64_t probe_interval_ms_ = 2500;
    bool black_streak_ = false;
    uint64_t black_since_ms_ = 0;
    uint64_t last_probe_ms_ = 0;
    bool sustained_black_ = false;
    bool flag_secure_seen_ = false;
    bool protected_active_ = false;
};

} // namespace hearthlink
