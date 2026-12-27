#include "core/reconnect_policy.hpp"

#include <algorithm>

namespace hearthlink {

std::string TvStatusSnapshot::headline() const {
    switch (status) {
    case TvStatus::NoDevice:
        return "No Android TV selected";
    case TvStatus::AdbMissing:
        return "adb not found";
    case TvStatus::ServerMissing:
        return "scrcpy-server not found";
    case TvStatus::Disconnected:
        return "TV disconnected";
    case TvStatus::Unauthorized:
        return "Not allowed yet — accept on the TV";
    case TvStatus::Asleep:
        return "TV is asleep";
    case TvStatus::Connecting:
        return "Connecting to TV...";
    case TvStatus::Live: {
        std::string s = "Live";
        if (width > 0 && height > 0) {
            s += " (" + std::to_string(width) + "x" + std::to_string(height) + ")";
        }
        if (!decoder_name.empty()) {
            s += " · " + decoder_name;
        }
        return s;
    }
    case TvStatus::ProtectedVideo:
        return "Protected video (DRM / FLAG_SECURE)";
    case TvStatus::Reconnecting:
        return "Reconnecting to TV...";
    case TvStatus::Error:
        return "Connection error";
    }
    return "Unknown";
}

std::string TvStatusSnapshot::subline() const {
    if (!detail.empty()) {
        return detail;
    }
    switch (status) {
    case TvStatus::NoDevice:
        return "Open source properties and choose an Android TV connected over adb.";
    case TvStatus::AdbMissing:
        return "Install Android SDK Platform-Tools or set a custom adb path.";
    case TvStatus::ServerMissing:
        return "Place scrcpy-server in the plugin data folder or set a custom path.";
    case TvStatus::Disconnected:
        return "Waiting for the TV to reappear in adb devices.";
    case TvStatus::Unauthorized:
        return "Allow USB / wireless debugging on the TV screen, then wait a moment.";
    case TvStatus::Asleep:
        return "Wake the TV with the remote or the Hearthlink dock to resume capture.";
    case TvStatus::Connecting:
        return "Starting scrcpy-server over ADB...";
    case TvStatus::Live:
        return audio_active ? "Video + TV audio active" : "Video active (TV audio off by default)";
    case TvStatus::ProtectedVideo:
        return "Android TV hides this app's video from screen capture.";
    case TvStatus::Reconnecting:
        return "Waiting before retrying the ADB stream...";
    case TvStatus::Error:
        return "Check OBS logs for details.";
    }
    return {};
}

ReconnectPolicy::ReconnectPolicy(uint32_t initial_ms, uint32_t max_ms)
    : initial_ms_(initial_ms), max_ms_(max_ms), current_ms_(initial_ms) {}

void ReconnectPolicy::reset() {
    current_ms_ = initial_ms_;
    attempts_ = 0;
}

uint32_t ReconnectPolicy::next_delay_ms() {
    const uint32_t delay = current_ms_;
    ++attempts_;
    current_ms_ = std::min(max_ms_, current_ms_ * 2u);
    return delay;
}

} // namespace hearthlink
