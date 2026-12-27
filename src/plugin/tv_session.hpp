#pragma once

#include "core/adb_runner.hpp"
#include "core/frame_analyzer.hpp"
#include "core/net_socket.hpp"
#include "core/reconnect_policy.hpp"
#include "core/scrcpy_protocol.hpp"
#include "core/subscriber_hub.hpp"
#include "plugin/ffmpeg_decoder.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hearthlink {

struct TvSessionConfig {
    std::string serial;
    std::string custom_adb_path;
    std::string custom_server_path;
    std::string plugin_data_dir;
    bool capture_audio = false; // Default OFF
    scrcpy::AudioCaptureMode audio_mode = scrcpy::AudioCaptureMode::PlaybackDupKeepTvSpeakers;
    scrcpy::VideoCodecChoice video_codec = scrcpy::VideoCodecChoice::H264;
    uint32_t max_size = 1920;
    uint32_t max_fps = 60;
    uint32_t bitrate_mbps = 8;
    bool prefer_hardware_decode = true;
};

struct TvSubscriberCallbacks {
    bool wants_audio = false;
    std::function<void(const DecodedVideoFrame &)> on_video;
    std::function<void(const DecodedAudioFrame &)> on_audio;
    std::function<void(const TvStatusSnapshot &)> on_status;
};

// Shared per-TV connection: multiple OBS sources and the control dock targeting the same
// Android TV serial share ONE scrcpy-server process, ONE adb forward, and ONE decode loop.
// SubscriberHub guarantees remove_subscriber() never returns while a callback is still running.
class TvSession : public std::enable_shared_from_this<TvSession> {
public:
    explicit TvSession(std::string serial);
    ~TvSession();

    TvSession(const TvSession &) = delete;
    TvSession &operator=(const TvSession &) = delete;

    uint64_t add_subscriber(const TvSessionConfig &cfg, TvSubscriberCallbacks cb);
    void update_subscriber(uint64_t sub_id, const TvSessionConfig &cfg, bool wants_audio);
    void remove_subscriber(uint64_t sub_id);
    size_t subscriber_count() const;

    TvStatusSnapshot status() const;

    bool send_keycode(int32_t android_keycode);
    bool send_text(const std::string &utf8_text);

    void stop();

private:
    void start_worker_if_needed();
    void stop_internal(bool only_if_empty);
    void ensure_started_locked();
    TvSessionConfig compute_effective_config_locked() const;
    void set_status(TvStatusSnapshot snap);
    void worker_loop();
    void run_one_connection(const TvSessionConfig &cfg, uint64_t config_gen);
    void audio_reader_loop(uint32_t audio_codec_id);
    void cleanup_active_transport(bool remove_remote_jar = false);

    // Owned joinable FLAG_SECURE probe worker (zero detached threads)
    void request_flag_secure_probe(const std::string &adb_path,
                                   const std::shared_ptr<ProtectedVideoTracker> &tracker);
    void join_probe_thread();

    const std::string serial_;

    SubscriberHub<TvSubscriberCallbacks> hub_;

    // Always acquired outside `mutex_` to serialize worker start/stop transitions.
    std::mutex lifecycle_mutex_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::map<uint64_t, TvSessionConfig> configs_;
    uint64_t config_generation_ = 0;

    TvStatusSnapshot status_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> reconnect_requested_{false};
    bool running_ = false;
    std::thread worker_thread_;

    // Owned probe thread (joined cleanly on disconnect and stop)
    std::mutex probe_mutex_;
    std::thread probe_thread_;
    std::atomic<bool> probe_cancel_{false};
    std::atomic<bool> probe_in_flight_{false};

    // Active session transport
    std::mutex transport_mutex_;
    TcpSocket video_sock_;
    TcpSocket audio_sock_;
    TcpSocket control_sock_;
    ChildProcess server_proc_;
    std::string active_adb_path_;
    uint16_t active_forward_port_ = 0;
    RemoteTempFileTracker remote_server_jar_;
};

class TvSessionManager {
public:
    static TvSessionManager &instance();

    std::shared_ptr<TvSession> get_or_create(const std::string &serial);
    std::shared_ptr<TvSession> find(const std::string &serial);
    void shutdown_all();

private:
    TvSessionManager() = default;
    std::mutex mutex_;
    std::map<std::string, std::weak_ptr<TvSession>> sessions_;
};

} // namespace hearthlink
