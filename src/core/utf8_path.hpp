#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace hearthlink {

// Converts a UTF-8 string into a std::filesystem::path safely on Windows (using UTF-16) and POSIX.
std::filesystem::path path_from_utf8(std::string_view utf8_path);

// Converts a std::filesystem::path back to a UTF-8 string safely on Windows and POSIX.
std::string path_to_utf8(const std::filesystem::path &path);

// Reads an environment variable as UTF-8 (uses _wgetenv on Windows to handle non-ASCII user names).
std::optional<std::string> get_env_utf8(const char *name);

#ifdef _WIN32
std::wstring utf8_to_wide(std::string_view utf8);
std::string wide_to_utf8(std::wstring_view wide);
#endif

} // namespace hearthlink
