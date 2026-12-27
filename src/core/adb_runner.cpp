#include "core/adb_runner.hpp"

#include "core/utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#endif

namespace hearthlink {

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
std::wstring quote_win_arg(const std::wstring &arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"\"";
    for (auto it = arg.begin();; ++it) {
        size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        } else if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}

std::wstring build_win_cmdline(const std::string &exe, const std::vector<std::string> &args) {
    std::wstring cmd = quote_win_arg(utf8_to_wide(exe));
    for (const auto &a : args) {
        cmd.push_back(L' ');
        cmd += quote_win_arg(utf8_to_wide(a));
    }
    return cmd;
}
#endif

std::string escape_android_input_text(const std::string &text) {
    std::string out;
    out.reserve(text.size() * 2);
    for (char ch : text) {
        if (ch == ' ') {
            out += "%s";
        } else if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '.' || ch == '_' || ch == '-' ||
                   ch == '@' || ch == ':' || ch == '/') {
            out.push_back(ch);
        } else {
            out.push_back('\\');
            out.push_back(ch);
        }
    }
    return out;
}

} // namespace

ChildProcess::~ChildProcess() {
    terminate();
}

ChildProcess::ChildProcess(ChildProcess &&other) noexcept {
#ifdef _WIN32
    process_handle_ = other.process_handle_;
    job_handle_ = other.job_handle_;
    other.process_handle_ = nullptr;
    other.job_handle_ = nullptr;
#else
    pid_ = other.pid_;
    other.pid_ = -1;
#endif
}

ChildProcess &ChildProcess::operator=(ChildProcess &&other) noexcept {
    if (this != &other) {
        terminate();
#ifdef _WIN32
        process_handle_ = other.process_handle_;
        job_handle_ = other.job_handle_;
        other.process_handle_ = nullptr;
        other.job_handle_ = nullptr;
#else
        pid_ = other.pid_;
        other.pid_ = -1;
#endif
    }
    return *this;
}

bool ChildProcess::start(const std::string &exe_path, const std::vector<std::string> &args) {
    terminate();
#ifdef _WIN32
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE nul_out = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul_in;
    si.hStdOutput = nul_out;
    si.hStdError = nul_out;

    PROCESS_INFORMATION pi{};
    std::wstring cmdline = build_win_cmdline(exe_path, args);
    const DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
    const BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE, flags, nullptr, nullptr,
                                   &si, &pi);

    if (nul_in != INVALID_HANDLE_VALUE) {
        CloseHandle(nul_in);
    }
    if (nul_out != INVALID_HANDLE_VALUE) {
        CloseHandle(nul_out);
    }

    if (!ok) {
        if (job) {
            CloseHandle(job);
        }
        return false;
    }

    if (job) {
        AssignProcessToJobObject(job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    process_handle_ = pi.hProcess;
    job_handle_ = job;
    return true;
#else
    pid_t pid = fork();
    if (pid < 0) {
        return false;
    }
    if (pid == 0) {
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) {
                close(devnull);
            }
        }
        std::vector<char *> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char *>(exe_path.c_str()));
        for (const auto &a : args) {
            argv.push_back(const_cast<char *>(a.c_str()));
        }
        argv.push_back(nullptr);
        execvp(exe_path.c_str(), argv.data());
        _exit(127);
    }
    pid_ = static_cast<int>(pid);
    return true;
#endif
}

bool ChildProcess::is_running() const {
#ifdef _WIN32
    if (!process_handle_) {
        return false;
    }
    DWORD code = 0;
    if (!GetExitCodeProcess(static_cast<HANDLE>(process_handle_), &code)) {
        return false;
    }
    return code == STILL_ACTIVE;
#else
    if (pid_ <= 0) {
        return false;
    }
    int status = 0;
    const pid_t r = waitpid(pid_, &status, WNOHANG);
    return r == 0;
#endif
}

void ChildProcess::terminate() {
#ifdef _WIN32
    if (job_handle_) {
        TerminateJobObject(static_cast<HANDLE>(job_handle_), 0);
        CloseHandle(static_cast<HANDLE>(job_handle_));
        job_handle_ = nullptr;
    }
    if (process_handle_) {
        TerminateProcess(static_cast<HANDLE>(process_handle_), 0);
        WaitForSingleObject(static_cast<HANDLE>(process_handle_), 1500);
        CloseHandle(static_cast<HANDLE>(process_handle_));
        process_handle_ = nullptr;
    }
#else
    if (pid_ > 0) {
        kill(pid_, SIGTERM);
        for (int i = 0; i < 15; ++i) {
            int status = 0;
            if (waitpid(pid_, &status, WNOHANG) != 0) {
                pid_ = -1;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        kill(pid_, SIGKILL);
        int status = 0;
        waitpid(pid_, &status, 0);
        pid_ = -1;
    }
#endif
}

std::optional<std::string> locate_adb(const std::string &custom_path) {
    std::error_code ec;
    if (!custom_path.empty() && fs::is_regular_file(path_from_utf8(custom_path), ec)) {
        return custom_path;
    }

#ifdef _WIN32
    const char *exe_name = "adb.exe";
    const char path_sep = ';';
#else
    const char *exe_name = "adb";
    const char path_sep = ':';
#endif

    // 1. Search PATH (UTF-8 safe on Windows via _wgetenv)
    if (auto path_env = get_env_utf8("PATH")) {
        std::stringstream ss(*path_env);
        std::string dir;
        while (std::getline(ss, dir, path_sep)) {
            if (dir.empty()) {
                continue;
            }
            const fs::path candidate = path_from_utf8(dir) / exe_name;
            if (fs::is_regular_file(candidate, ec)) {
                return path_to_utf8(candidate);
            }
        }
    }

    // 2. Standard Android SDK & package manager locations
    std::vector<fs::path> candidates;
    if (auto sdk = get_env_utf8("ANDROID_SDK_ROOT")) {
        candidates.push_back(path_from_utf8(*sdk) / "platform-tools" / exe_name);
    }
    if (auto sdk = get_env_utf8("ANDROID_HOME")) {
        candidates.push_back(path_from_utf8(*sdk) / "platform-tools" / exe_name);
    }
#ifdef _WIN32
    if (auto local_app = get_env_utf8("LOCALAPPDATA")) {
        const fs::path base = path_from_utf8(*local_app);
        candidates.push_back(base / "Android" / "Sdk" / "platform-tools" / exe_name);
        const fs::path winget_root = base / "Microsoft" / "WinGet" / "Packages";
        if (fs::is_directory(winget_root, ec)) {
            for (const auto &entry : fs::directory_iterator(winget_root, ec)) {
                const std::string name = path_to_utf8(entry.path().filename());
                if (name.find("Google.PlatformTools") != std::string::npos ||
                    name.find("Genymobile.scrcpy") != std::string::npos) {
                    for (const auto &sub : fs::recursive_directory_iterator(entry.path(), ec)) {
                        if (sub.is_regular_file(ec) && path_to_utf8(sub.path().filename()) == exe_name) {
                            candidates.push_back(sub.path());
                        }
                    }
                }
            }
        }
    }
#else
    if (auto home = get_env_utf8("HOME")) {
        const fs::path base = path_from_utf8(*home);
        candidates.push_back(base / "Android" / "Sdk" / "platform-tools" / exe_name);
        candidates.push_back(base / "Library" / "Android" / "sdk" / "platform-tools" / exe_name);
    }
    candidates.emplace_back("/usr/bin/adb");
    candidates.emplace_back("/usr/local/bin/adb");
    candidates.emplace_back("/opt/homebrew/bin/adb");
#endif

    for (const auto &c : candidates) {
        if (fs::is_regular_file(c, ec)) {
            return path_to_utf8(c);
        }
    }
    return std::nullopt;
}

CommandResult run_adb_command(const std::string &adb_path, const std::vector<std::string> &args,
                              int timeout_ms, const std::atomic<bool> *cancel_flag) {
    CommandResult res;
    if (adb_path.empty()) {
        return res;
    }
    if (cancel_flag && cancel_flag->load()) {
        res.cancelled = true;
        return res;
    }

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE out_read = nullptr;
    HANDLE out_write = nullptr;
    HANDLE err_read = nullptr;
    HANDLE err_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &sa, 0) || !CreatePipe(&err_read, &err_write, &sa, 0)) {
        if (out_read) CloseHandle(out_read);
        if (out_write) CloseHandle(out_write);
        if (err_read) CloseHandle(err_read);
        if (err_write) CloseHandle(err_write);
        return res;
    }
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul_in;
    si.hStdOutput = out_write;
    si.hStdError = err_write;

    PROCESS_INFORMATION pi{};
    std::wstring cmdline = build_win_cmdline(adb_path, args);
    const BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                   nullptr, &si, &pi);

    CloseHandle(out_write);
    CloseHandle(err_write);
    if (nul_in != INVALID_HANDLE_VALUE) {
        CloseHandle(nul_in);
    }

    if (!ok) {
        CloseHandle(out_read);
        CloseHandle(err_read);
        return res;
    }

    res.launched = true;
    CloseHandle(pi.hThread);

    std::thread out_reader([&]() {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(out_read, buf, sizeof(buf), &n, nullptr) && n > 0) {
            res.stdout_text.append(buf, n);
        }
    });
    std::thread err_reader([&]() {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(err_read, buf, sizeof(buf), &n, nullptr) && n > 0) {
            res.stderr_text.append(buf, n);
        }
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        if (cancel_flag && cancel_flag->load()) {
            res.cancelled = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            res.timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
            break;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const DWORD slice = static_cast<DWORD>(std::min<long long>(rem, 50));
        if (WaitForSingleObject(pi.hProcess, slice) == WAIT_OBJECT_0) {
            break;
        }
    }

    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    res.exit_code = static_cast<int>(exit_code);
    CloseHandle(pi.hProcess);

    out_reader.join();
    err_reader.join();
    CloseHandle(out_read);
    CloseHandle(err_read);
    return res;
#else
    int out_pipe[2]{-1, -1};
    int err_pipe[2]{-1, -1};
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0) {
        if (out_pipe[0] >= 0) { close(out_pipe[0]); close(out_pipe[1]); }
        if (err_pipe[0] >= 0) { close(err_pipe[0]); close(err_pipe[1]); }
        return res;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        return res;
    }
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);

        std::vector<char *> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char *>(adb_path.c_str()));
        for (const auto &a : args) {
            argv.push_back(const_cast<char *>(a.c_str()));
        }
        argv.push_back(nullptr);
        execvp(adb_path.c_str(), argv.data());
        _exit(127);
    }

    res.launched = true;
    close(out_pipe[1]);
    close(err_pipe[1]);

    fcntl(out_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(err_pipe[0], F_SETFL, O_NONBLOCK);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool out_open = true;
    bool err_open = true;
    while (out_open || err_open) {
        if (cancel_flag && cancel_flag->load()) {
            res.cancelled = true;
            kill(pid, SIGKILL);
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            res.timed_out = true;
            kill(pid, SIGKILL);
            break;
        }
        const int rem_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        pollfd fds[2]{};
        fds[0].fd = out_open ? out_pipe[0] : -1;
        fds[0].events = POLLIN;
        fds[1].fd = err_open ? err_pipe[0] : -1;
        fds[1].events = POLLIN;
        const int prc = poll(fds, 2, std::min(rem_ms, 50));
        if (prc > 0) {
            char buf[4096];
            if (out_open && (fds[0].revents & (POLLIN | POLLHUP))) {
                const ssize_t n = read(out_pipe[0], buf, sizeof(buf));
                if (n > 0) res.stdout_text.append(buf, static_cast<size_t>(n));
                else out_open = false;
            }
            if (err_open && (fds[1].revents & (POLLIN | POLLHUP))) {
                const ssize_t n = read(err_pipe[0], buf, sizeof(buf));
                if (n > 0) res.stderr_text.append(buf, static_cast<size_t>(n));
                else err_open = false;
            }
        }
    }

    close(out_pipe[0]);
    close(err_pipe[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) {
        res.exit_code = WEXITSTATUS(status);
    }
    return res;
#endif
}

std::vector<AdbDevice> list_adb_devices(const std::string &adb_path,
                                        const std::atomic<bool> *cancel_flag) {
    const auto res = run_adb_command(adb_path, {"devices", "-l"}, 5000, cancel_flag);
    if (!res.launched || res.exit_code != 0 || res.cancelled) {
        return {};
    }
    return parse_adb_devices_long(res.stdout_text);
}

TvPowerState query_tv_power_state(const std::string &adb_path, const std::string &serial,
                                  const std::atomic<bool> *cancel_flag) {
    const auto res = run_adb_command(adb_path, {"-s", serial, "shell", "dumpsys", "power"}, 4000,
                                     cancel_flag);
    if (!res.launched || res.exit_code != 0 || res.cancelled) {
        return TvPowerState::Unknown;
    }
    return parse_dumpsys_power(res.stdout_text);
}

bool query_tv_flag_secure(const std::string &adb_path, const std::string &serial,
                          const std::atomic<bool> *cancel_flag) {
    const auto res = run_adb_command(adb_path, {"-s", serial, "shell", "dumpsys", "window", "windows"},
                                     4000, cancel_flag);
    if (!res.launched || res.exit_code != 0 || res.cancelled) {
        return false;
    }
    return parse_dumpsys_window_flag_secure(res.stdout_text);
}

std::vector<TvApp> list_tv_apps(const std::string &adb_path, const std::string &serial,
                                const std::atomic<bool> *cancel_flag) {
    const auto leanback = run_adb_command(
        adb_path,
        {"-s", serial, "shell", "cmd", "package", "query-activities", "--brief", "-a",
         "android.intent.action.MAIN", "-c", "android.intent.category.LEANBACK_LAUNCHER"},
        6000, cancel_flag);
    if (leanback.cancelled) {
        return {};
    }
    const auto launcher = run_adb_command(
        adb_path,
        {"-s", serial, "shell", "cmd", "package", "query-activities", "--brief", "-a",
         "android.intent.action.MAIN", "-c", "android.intent.category.LAUNCHER"},
        6000, cancel_flag);
    if (launcher.cancelled) {
        return {};
    }

    auto apps = parse_query_activities_brief(
        (leanback.launched && leanback.exit_code == 0) ? leanback.stdout_text : std::string{},
        (launcher.launched && launcher.exit_code == 0) ? launcher.stdout_text : std::string{});
    if (!apps.empty()) {
        return apps;
    }

    // Fallback for older Android builds where `cmd package query-activities` is unavailable
    const auto res = run_adb_command(adb_path, {"-s", serial, "shell", "pm", "list", "packages"}, 6000,
                                     cancel_flag);
    if (!res.launched || res.exit_code != 0 || res.cancelled) {
        return {};
    }
    return parse_pm_list_packages(res.stdout_text);
}

bool launch_tv_app(const std::string &adb_path, const std::string &serial, const TvApp &app,
                   const std::atomic<bool> *cancel_flag) {
    if (app.component.empty() && app.package_name.empty()) {
        return false;
    }
    if (!app.component.empty()) {
        const auto args = build_am_start_args(serial, app);
        const auto res = run_adb_command(adb_path, args, 6000, cancel_flag);
        return res.launched && res.exit_code == 0 && !res.cancelled &&
               res.stdout_text.find("Error:") == std::string::npos;
    }
    // Fallback if app had only a package_name without a resolved activity component
    const auto res = run_adb_command(
        adb_path,
        {"-s", serial, "shell", "cmd", "package", "resolve-activity", "--brief", "-a",
         "android.intent.action.MAIN", "-c", "android.intent.category.LEANBACK_LAUNCHER",
         app.package_name},
        4000, cancel_flag);
    if (res.launched && res.exit_code == 0) {
        const auto parsed = parse_query_activities_brief(res.stdout_text, {});
        if (!parsed.empty()) {
            const auto start_res =
                run_adb_command(adb_path, build_am_start_args(serial, parsed.front()), 6000, cancel_flag);
            return start_res.launched && start_res.exit_code == 0 && !start_res.cancelled &&
                   start_res.stdout_text.find("Error:") == std::string::npos;
        }
    }
    return false;
}

bool send_tv_keyevent_adb(const std::string &adb_path, const std::string &serial, int32_t keycode,
                          const std::atomic<bool> *cancel_flag) {
    const auto res = run_adb_command(
        adb_path, {"-s", serial, "shell", "input", "keyevent", std::to_string(keycode)}, 4000,
        cancel_flag);
    return res.launched && res.exit_code == 0 && !res.cancelled;
}

bool send_tv_text_adb(const std::string &adb_path, const std::string &serial, const std::string &text,
                      const std::atomic<bool> *cancel_flag) {
    if (text.empty()) {
        return false;
    }
    const auto res = run_adb_command(
        adb_path, {"-s", serial, "shell", "input", "text", escape_android_input_text(text)}, 4000,
        cancel_flag);
    return res.launched && res.exit_code == 0 && !res.cancelled;
}

bool push_file_to_tv(const std::string &adb_path, const std::string &serial,
                     const std::string &local_path, const std::string &remote_path,
                     std::string *error_out, const std::atomic<bool> *cancel_flag) {
    const auto res = run_adb_command(adb_path, {"-s", serial, "push", local_path, remote_path}, 120000,
                                     cancel_flag);
    if (res.launched && res.exit_code == 0 && !res.cancelled) {
        return true;
    }
    if (error_out) {
        if (res.cancelled) {
            *error_out = "Cancelled";
        } else {
            *error_out = res.stderr_text.empty() ? res.stdout_text : res.stderr_text;
        }
    }
    return false;
}

bool add_adb_forward(const std::string &adb_path, const std::string &serial,
                     uint16_t local_port, const std::string &remote_abstract_name,
                     const std::atomic<bool> *cancel_flag) {
    const auto res = run_adb_command(
        adb_path,
        {"-s", serial, "forward", "tcp:" + std::to_string(local_port),
         "localabstract:" + remote_abstract_name},
        5000, cancel_flag);
    return res.launched && res.exit_code == 0 && !res.cancelled;
}

void remove_adb_forward(const std::string &adb_path, const std::string &serial, uint16_t local_port) {
    if (local_port == 0) {
        return;
    }
    run_adb_command(adb_path, {"-s", serial, "forward", "--remove", "tcp:" + std::to_string(local_port)},
                    3000, nullptr);
}

bool remove_remote_file_on_tv(const std::string &adb_path, const std::string &serial,
                              const std::string &remote_path, int timeout_ms) {
    if (adb_path.empty() || serial.empty() || remote_path.empty()) {
        return false;
    }
    const auto res =
        run_adb_command(adb_path, {"-s", serial, "shell", "rm", "-f", remote_path}, timeout_ms, nullptr);
    return res.launched && res.exit_code == 0 && !res.timed_out;
}

void RemoteTempFileTracker::mark_pushed(std::string adb_path, std::string serial, std::string remote_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    adb_path_ = std::move(adb_path);
    serial_ = std::move(serial);
    remote_path_ = std::move(remote_path);
    pending_ = !adb_path_.empty() && !serial_.empty() && !remote_path_.empty();
}

bool RemoteTempFileTracker::has_pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_;
}

bool RemoteTempFileTracker::cleanup(const CleanupFn &fn) {
    std::string adb_path;
    std::string serial;
    std::string remote_path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!pending_) {
            return false;
        }
        pending_ = false;
        adb_path = std::move(adb_path_);
        serial = std::move(serial_);
        remote_path = std::move(remote_path_);
    }
    if (fn) {
        return fn(adb_path, serial, remote_path);
    }
    return remove_remote_file_on_tv(adb_path, serial, remote_path);
}

} // namespace hearthlink
