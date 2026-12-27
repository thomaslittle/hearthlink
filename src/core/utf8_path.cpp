#include "core/utf8_path.hpp"

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#endif

namespace hearthlink {

#ifdef _WIN32
std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}
#endif

std::filesystem::path path_from_utf8(std::string_view utf8_path) {
#ifdef _WIN32
    return std::filesystem::path(utf8_to_wide(utf8_path));
#else
    return std::filesystem::path(std::string(utf8_path));
#endif
}

std::string path_to_utf8(const std::filesystem::path &path) {
#ifdef _WIN32
    return wide_to_utf8(path.wstring());
#else
    return path.string();
#endif
}

std::optional<std::string> get_env_utf8(const char *name) {
    if (!name || name[0] == '\0') {
        return std::nullopt;
    }
#ifdef _WIN32
    const std::wstring wname = utf8_to_wide(name);
    const wchar_t *val = _wgetenv(wname.c_str());
    if (!val || val[0] == L'\0') {
        return std::nullopt;
    }
    return wide_to_utf8(val);
#else
    const char *val = std::getenv(name);
    if (!val || val[0] == '\0') {
        return std::nullopt;
    }
    return std::string(val);
#endif
}

} // namespace hearthlink
