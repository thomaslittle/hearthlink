#include "core/adb_parser.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

namespace hearthlink {

namespace {

std::string trim(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string friendly_package_label(std::string_view pkg) {
    if (pkg.empty()) {
        return {};
    }
    const size_t dot = pkg.rfind('.');
    std::string tail(dot == std::string_view::npos ? pkg : pkg.substr(dot + 1));
    if (!tail.empty()) {
        tail[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(tail[0])));
    }
    for (char &ch : tail) {
        if (ch == '_' || ch == '-') {
            ch = ' ';
        }
    }
    return tail + " (" + std::string(pkg) + ")";
}

void parse_brief_activity_stream(std::string_view output, bool is_leanback,
                                 std::map<std::string, TvApp> &by_pkg) {
    std::istringstream stream{std::string(output)};
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(line);
        if (line.empty()) {
            continue;
        }
        // `cmd package query-activities --brief` prints lines like:
        //   priority=0 preferredOrder=0 match=0x108000 specificIndex=-1 isDefault=true
        //   com.google.android.youtube.tv/com.google.android.apps.youtube.tv.activity.ShellActivity
        if (line.find('=') != std::string::npos || line.find(' ') != std::string::npos) {
            continue;
        }
        const size_t slash = line.find('/');
        if (slash == std::string::npos || slash == 0 || slash + 1 >= line.size()) {
            continue;
        }
        const std::string pkg = line.substr(0, slash);
        const std::string act = line.substr(slash + 1);
        if (pkg.find('.') == std::string::npos) {
            continue;
        }
        auto it = by_pkg.find(pkg);
        if (it != by_pkg.end()) {
            // Prefer LEANBACK_LAUNCHER over standard LAUNCHER
            if (is_leanback && !it->second.is_leanback) {
                it->second.component = pkg + "/" + act;
                it->second.is_leanback = true;
            }
            continue;
        }
        TvApp app;
        app.package_name = pkg;
        app.component = pkg + "/" + act;
        app.friendly_name = friendly_package_label(pkg);
        app.is_leanback = is_leanback;
        by_pkg.emplace(pkg, std::move(app));
    }
}

} // namespace

std::string AdbDevice::display_label() const {
    std::string name = model.empty() ? serial : model;
    for (char &ch : name) {
        if (ch == '_') {
            ch = ' ';
        }
    }
    std::string label = name;
    if (!model.empty()) {
        label += " [" + serial + "]";
    }
    switch (state) {
    case AdbDeviceState::Device:
        break;
    case AdbDeviceState::Unauthorized:
        label += " — accept ADB prompt on TV";
        break;
    case AdbDeviceState::Offline:
        label += " — offline";
        break;
    case AdbDeviceState::Unknown:
        label += " — unknown";
        break;
    }
    return label;
}

std::vector<AdbDevice> parse_adb_devices_long(std::string_view output) {
    std::vector<AdbDevice> devices;
    std::istringstream stream{std::string(output)};
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(line);
        if (line.empty()) {
            continue;
        }
        if (line.rfind("List of devices", 0) == 0 || line[0] == '*') {
            continue;
        }
        std::istringstream ls(line);
        std::string serial;
        std::string state_str;
        if (!(ls >> serial >> state_str)) {
            continue;
        }
        AdbDevice dev;
        dev.serial = serial;
        if (state_str == "device") {
            dev.state = AdbDeviceState::Device;
        } else if (state_str == "unauthorized") {
            dev.state = AdbDeviceState::Unauthorized;
        } else if (state_str == "offline") {
            dev.state = AdbDeviceState::Offline;
        } else {
            dev.state = AdbDeviceState::Unknown;
        }

        std::string token;
        while (ls >> token) {
            const size_t colon = token.find(':');
            if (colon == std::string::npos) {
                continue;
            }
            const std::string key = token.substr(0, colon);
            const std::string val = token.substr(colon + 1);
            if (key == "model") {
                dev.model = val;
            } else if (key == "product") {
                dev.product = val;
            } else if (key == "device") {
                dev.device = val;
            }
        }
        devices.push_back(std::move(dev));
    }
    return devices;
}

TvPowerState parse_dumpsys_power(std::string_view output) {
    std::istringstream stream{std::string(output)};
    std::string line;
    bool saw_display_off = false;
    bool saw_display_on = false;
    while (std::getline(stream, line)) {
        if (line.find("mWakefulness=Awake") != std::string::npos) {
            return TvPowerState::Awake;
        }
        if (line.find("mWakefulness=Asleep") != std::string::npos) {
            return TvPowerState::Asleep;
        }
        if (line.find("mWakefulness=Dozing") != std::string::npos ||
            line.find("mWakefulness=Dreaming") != std::string::npos) {
            return TvPowerState::Dozing;
        }
        if (line.find("Display Power: state=OFF") != std::string::npos) {
            saw_display_off = true;
        } else if (line.find("Display Power: state=ON") != std::string::npos) {
            saw_display_on = true;
        }
    }
    if (saw_display_off) {
        return TvPowerState::Asleep;
    }
    if (saw_display_on) {
        return TvPowerState::Awake;
    }
    return TvPowerState::Unknown;
}

bool parse_dumpsys_window_flag_secure(std::string_view output) {
    std::istringstream stream{std::string(output)};
    std::string line;
    bool in_window = false;
    bool block_has_secure = false;
    bool block_visible = false;
    bool block_explicitly_invisible = false;

    while (std::getline(stream, line)) {
        const std::string t = trim(line);
        if (t.rfind("Window #", 0) == 0) {
            if (in_window && block_has_secure && block_visible && !block_explicitly_invisible) {
                return true;
            }
            in_window = true;
            block_has_secure = false;
            block_visible = false;
            block_explicitly_invisible = false;
        }

        if (t.find("FLAG_SECURE") != std::string::npos || t.find("isSecure=true") != std::string::npos) {
            block_has_secure = true;
        }
        if (t.find("isOnScreen=true") != std::string::npos || t.find("mHasSurface=true") != std::string::npos ||
            t.find("mViewVisibility=0x0") != std::string::npos) {
            block_visible = true;
        }
        if (t.find("isOnScreen=false") != std::string::npos || t.find("mHasSurface=false") != std::string::npos) {
            block_explicitly_invisible = true;
        }
    }

    if (in_window) {
        return block_has_secure && block_visible && !block_explicitly_invisible;
    }
    return block_has_secure && !block_explicitly_invisible;
}

std::vector<TvApp> parse_query_activities_brief(std::string_view leanback_output,
                                                std::string_view launcher_output) {
    std::map<std::string, TvApp> by_pkg;
    parse_brief_activity_stream(leanback_output, true, by_pkg);
    parse_brief_activity_stream(launcher_output, false, by_pkg);

    std::vector<TvApp> apps;
    apps.reserve(by_pkg.size());
    for (auto &kv : by_pkg) {
        apps.push_back(std::move(kv.second));
    }
    std::sort(apps.begin(), apps.end(), [](const TvApp &a, const TvApp &b) {
        return a.friendly_name < b.friendly_name;
    });
    return apps;
}

std::vector<std::string> build_am_start_args(const std::string &serial, const TvApp &app) {
    std::vector<std::string> args = {"-s", serial, "shell", "am", "start", "-a",
                                     "android.intent.action.MAIN"};
    if (app.is_leanback) {
        args.push_back("-c");
        args.push_back("android.intent.category.LEANBACK_LAUNCHER");
    } else {
        args.push_back("-c");
        args.push_back("android.intent.category.LAUNCHER");
    }
    if (!app.component.empty()) {
        args.push_back("-n");
        args.push_back(app.component);
    } else if (!app.package_name.empty()) {
        args.push_back(app.package_name);
    }
    return args;
}

std::vector<TvApp> parse_pm_list_packages(std::string_view output) {
    std::vector<TvApp> apps;
    std::istringstream stream{std::string(output)};
    std::string line;
    while (std::getline(stream, line)) {
        line = trim(line);
        if (line.rfind("package:", 0) != 0) {
            continue;
        }
        std::string pkg = trim(line.substr(8));
        const size_t sp = pkg.find_first_of(" \t");
        if (sp != std::string::npos) {
            pkg = pkg.substr(0, sp);
        }
        if (pkg.empty()) {
            continue;
        }
        TvApp app;
        app.package_name = pkg;
        app.friendly_name = friendly_package_label(pkg);
        apps.push_back(std::move(app));
    }
    std::sort(apps.begin(), apps.end(), [](const TvApp &a, const TvApp &b) {
        return a.friendly_name < b.friendly_name;
    });
    return apps;
}

std::string sanitize_remote_filename(std::string_view filename) {
    const size_t slash = filename.find_last_of("/\\");
    std::string_view base = (slash == std::string_view::npos) ? filename : filename.substr(slash + 1);
    std::string out;
    out.reserve(base.size());
    for (unsigned char ch : base) {
        if (std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-' || ch == ' ') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty() || out == "." || out == "..") {
        return "file.bin";
    }
    return out;
}

} // namespace hearthlink
