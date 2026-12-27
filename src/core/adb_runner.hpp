#pragma once

#include "core/adb_parser.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace hearthlink {

struct CommandResult {
    int exit_code = -1;
    std::string stdout_text;
    std::string stderr_text;
    bool timed_out = false;
    bool cancelled = false;
    bool launched = false;
};

// Long-lived child process handle bound to a Windows Job Object (KILL_ON_JOB_CLOSE)
// so the server process on the TV is terminated automatically if OBS closes or crashes.
class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess();

    ChildProcess(const ChildProcess &) = delete;
    ChildProcess &operator=(const ChildProcess &) = delete;
    ChildProcess(ChildProcess &&other) noexcept;
    ChildProcess &operator=(ChildProcess &&other) noexcept;

    bool start(const std::string &exe_path, const std::vector<std::string> &args);
    bool is_running() const;
    void terminate();

private:
#ifdef _WIN32
    void *process_handle_ = nullptr;
    void *job_handle_ = nullptr;
#else
    int pid_ = -1;
#endif
};

// Auto-detects an installed `adb` binary using UTF-8 paths without bundling Google's SDK.
std::optional<std::string> locate_adb(const std::string &custom_path = {});

// Runs `adb` with given UTF-8 arguments (no console popup on Windows).
// If `cancel_flag` becomes true while running, kills the child adb process immediately.
CommandResult run_adb_command(const std::string &adb_path, const std::vector<std::string> &args,
                              int timeout_ms = 10000,
                              const std::atomic<bool> *cancel_flag = nullptr);

// High-level read/control helpers over ADB (never calls `kill-server` or `disconnect`).
std::vector<AdbDevice> list_adb_devices(const std::string &adb_path,
                                        const std::atomic<bool> *cancel_flag = nullptr);
TvPowerState query_tv_power_state(const std::string &adb_path, const std::string &serial,
                                  const std::atomic<bool> *cancel_flag = nullptr);
bool query_tv_flag_secure(const std::string &adb_path, const std::string &serial,
                          const std::atomic<bool> *cancel_flag = nullptr);
std::vector<TvApp> list_tv_apps(const std::string &adb_path, const std::string &serial,
                                const std::atomic<bool> *cancel_flag = nullptr);
bool launch_tv_app(const std::string &adb_path, const std::string &serial, const TvApp &app,
                   const std::atomic<bool> *cancel_flag = nullptr);
bool send_tv_keyevent_adb(const std::string &adb_path, const std::string &serial, int32_t keycode,
                          const std::atomic<bool> *cancel_flag = nullptr);
bool send_tv_text_adb(const std::string &adb_path, const std::string &serial, const std::string &text,
                      const std::atomic<bool> *cancel_flag = nullptr);
bool push_file_to_tv(const std::string &adb_path, const std::string &serial,
                     const std::string &local_path, const std::string &remote_path,
                     std::string *error_out = nullptr,
                     const std::atomic<bool> *cancel_flag = nullptr);
bool add_adb_forward(const std::string &adb_path, const std::string &serial,
                     uint16_t local_port, const std::string &remote_abstract_name,
                     const std::atomic<bool> *cancel_flag = nullptr);
void remove_adb_forward(const std::string &adb_path, const std::string &serial, uint16_t local_port);
bool remove_remote_file_on_tv(const std::string &adb_path, const std::string &serial,
                              const std::string &remote_path, int timeout_ms = 3000);

// Tracks a temporary file pushed to the TV (such as /data/local/tmp/hearthlink-scrcpy-server.jar)
// so that interrupting a push, reconnect, or OBS shutdown still removes it once the worker stops.
class RemoteTempFileTracker {
public:
    using CleanupFn = std::function<bool(const std::string &adb_path, const std::string &serial,
                                         const std::string &remote_path)>;

    void mark_pushed(std::string adb_path, std::string serial, std::string remote_path);
    bool has_pending() const;
    bool cleanup(const CleanupFn &fn = {});

private:
    mutable std::mutex mutex_;
    bool pending_ = false;
    std::string adb_path_;
    std::string serial_;
    std::string remote_path_;
};

} // namespace hearthlink
