#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace hearthlink {

enum class AdbDeviceState {
    Device,
    Unauthorized,
    Offline,
    Unknown,
};

struct AdbDevice {
    std::string serial;
    AdbDeviceState state = AdbDeviceState::Unknown;
    std::string model;
    std::string product;
    std::string device;

    std::string display_label() const;
};

enum class TvPowerState {
    Awake,
    Asleep,
    Dozing,
    Unknown,
};

struct TvApp {
    std::string package_name;
    std::string component; // "package/activity" when resolved via query-activities
    std::string friendly_name;
    bool is_leanback = false;
};

std::vector<AdbDevice> parse_adb_devices_long(std::string_view output);
TvPowerState parse_dumpsys_power(std::string_view output);
bool parse_dumpsys_window_flag_secure(std::string_view output);

// Parses `cmd package query-activities --brief` outputs for LEANBACK_LAUNCHER and LAUNCHER.
// Includes system TV apps (YouTube, Netflix, Prime, etc.) and prefers LEANBACK_LAUNCHER.
std::vector<TvApp> parse_query_activities_brief(std::string_view leanback_output,
                                                std::string_view launcher_output);

// Builds `adb -s <serial> shell am start ...` arguments for launching a resolved TV app.
std::vector<std::string> build_am_start_args(const std::string &serial, const TvApp &app);

// Legacy fallback parser for `pm list packages`.
std::vector<TvApp> parse_pm_list_packages(std::string_view output);

std::string sanitize_remote_filename(std::string_view filename);

} // namespace hearthlink
