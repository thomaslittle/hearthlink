#pragma once

#include <cstdint>
#include <string>

namespace hearthlink {

enum class TvStatus {
    NoDevice,
    AdbMissing,
    ServerMissing,
    Disconnected,
    Unauthorized,
    Asleep,
    Connecting,
    Live,
    ProtectedVideo,
    Reconnecting,
    Error,
};

struct TvStatusSnapshot {
    TvStatus status = TvStatus::NoDevice;
    std::string detail;
    std::string decoder_name;
    uint32_t width = 0;
    uint32_t height = 0;
    bool audio_active = false;

    std::string headline() const;
    std::string subline() const;
};

class ReconnectPolicy {
public:
    ReconnectPolicy(uint32_t initial_ms = 500, uint32_t max_ms = 8000);

    void reset();
    uint32_t next_delay_ms();
    uint32_t attempts() const { return attempts_; }

private:
    uint32_t initial_ms_;
    uint32_t max_ms_;
    uint32_t current_ms_;
    uint32_t attempts_ = 0;
};

} // namespace hearthlink
