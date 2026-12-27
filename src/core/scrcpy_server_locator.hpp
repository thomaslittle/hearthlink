#pragma once

#include <optional>
#include <string>
#include <vector>

namespace hearthlink {

struct ScrcpyServerInfo {
    std::string path;
    std::string version;
    std::string sha256;
    bool sha256_verified = false;
    bool from_custom_path = false;
};

struct PinnedScrcpyServer {
    const char *version;
    const char *sha256;
};

// Returns all known verified scrcpy-server v5.x pins (primary v5.2 first).
const std::vector<PinnedScrcpyServer> &known_scrcpy_server_pins();

// Inspects a scrcpy-server binary using UTF-8 path handling and SHA-256 verification.
std::optional<ScrcpyServerInfo> inspect_scrcpy_server(const std::string &utf8_file_path,
                                                      bool require_pinned_hash = true);

// Auto-discovered locations MUST match a pinned SHA-256.
// Only an explicit user-supplied `custom_path` is permitted to run unverified (with
// `sha256_verified == false` and `from_custom_path == true` so the UI states this plainly).
std::optional<ScrcpyServerInfo> locate_scrcpy_server(const std::string &custom_path,
                                                     const std::string &plugin_data_dir);

} // namespace hearthlink
