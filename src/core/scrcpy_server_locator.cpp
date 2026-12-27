#include "core/scrcpy_server_locator.hpp"

#include "core/sha256.hpp"
#include "core/utf8_path.hpp"

#include <filesystem>
#include <regex>

namespace hearthlink {

namespace fs = std::filesystem;

namespace {

std::string infer_version_from_path(const std::string &path) {
    static const std::regex re(R"(v([0-9]+\.[0-9]+(?:\.[0-9]+)?))", std::regex::icase);
    std::smatch m;
    if (std::regex_search(path, m, re) && m.size() > 1) {
        return m[1].str();
    }
    return "5.2";
}

} // namespace

const std::vector<PinnedScrcpyServer> &known_scrcpy_server_pins() {
    static const std::vector<PinnedScrcpyServer> kPins = {
        // Primary pinned release: Genymobile/scrcpy v5.2 (Apache-2.0)
        {"5.2", "24c077cb675b72adfa759e9d46a561585201a999fba172e196de85c71aae7e56"},
        // Also accept verified v5.0.1 if discovered from a local WinGet scrcpy installation
        {"5.0.1", "764eb6f79811d5211fe9df341120882ba9994c7a61b897d7bf3fb662e53bc536"},
    };
    return kPins;
}

std::optional<ScrcpyServerInfo> inspect_scrcpy_server(const std::string &utf8_file_path,
                                                      bool require_pinned_hash) {
    std::error_code ec;
    const fs::path p = path_from_utf8(utf8_file_path);
    if (utf8_file_path.empty() || !fs::is_regular_file(p, ec)) {
        return std::nullopt;
    }
    auto digest = Sha256::hash_file(utf8_file_path);
    if (!digest) {
        return std::nullopt;
    }

    ScrcpyServerInfo info;
    info.path = utf8_file_path;
    info.sha256 = *digest;

    for (const auto &pin : known_scrcpy_server_pins()) {
        if (pin.sha256 && pin.sha256[0] != '\0' && *digest == pin.sha256) {
            info.version = pin.version;
            info.sha256_verified = true;
            return info;
        }
    }

    if (require_pinned_hash) {
        return std::nullopt;
    }

    info.version = infer_version_from_path(utf8_file_path);
    info.sha256_verified = false;
    return info;
}

std::optional<ScrcpyServerInfo> locate_scrcpy_server(const std::string &custom_path,
                                                     const std::string &plugin_data_dir) {
    // Explicit user-selected custom path: permitted even if unpinned, marked clearly.
    if (!custom_path.empty()) {
        if (auto found = inspect_scrcpy_server(custom_path, false)) {
            found->from_custom_path = true;
            return found;
        }
        return std::nullopt;
    }

    std::vector<fs::path> candidates;
    if (!plugin_data_dir.empty()) {
        const fs::path base = path_from_utf8(plugin_data_dir);
        candidates.push_back(base / "scrcpy-server");
        candidates.push_back(base / "scrcpy-server-v5.2");
        candidates.push_back(base / "scrcpy-server.jar");
    }

    if (auto env_path = get_env_utf8("SCRCPY_SERVER_PATH")) {
        candidates.push_back(path_from_utf8(*env_path));
    }

#ifdef _WIN32
    if (auto local_app = get_env_utf8("LOCALAPPDATA")) {
        const fs::path winget_root = path_from_utf8(*local_app) / "Microsoft" / "WinGet" / "Packages";
        std::error_code ec;
        if (fs::is_directory(winget_root, ec)) {
            for (const auto &entry : fs::directory_iterator(winget_root, ec)) {
                const std::string name = path_to_utf8(entry.path().filename());
                if (name.find("Genymobile.scrcpy") != std::string::npos) {
                    for (const auto &sub : fs::recursive_directory_iterator(entry.path(), ec)) {
                        if (sub.is_regular_file(ec) && path_to_utf8(sub.path().filename()) == "scrcpy-server") {
                            candidates.push_back(sub.path());
                        }
                    }
                }
            }
        }
    }
#else
    candidates.emplace_back("/usr/share/scrcpy/scrcpy-server");
    candidates.emplace_back("/usr/local/share/scrcpy/scrcpy-server");
    candidates.emplace_back("/opt/homebrew/share/scrcpy/scrcpy-server");
#endif

    // Automatic discoveries MUST match a pinned SHA-256; never silently run an unverified binary.
    for (const auto &p : candidates) {
        if (auto info = inspect_scrcpy_server(path_to_utf8(p), true)) {
            return info;
        }
    }
    return std::nullopt;
}

} // namespace hearthlink
