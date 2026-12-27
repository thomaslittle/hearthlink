#include "plugin/tv_session.hpp"

#include "core/adb_parser.hpp"
#include "core/scrcpy_server_locator.hpp"

#include <obs-module.h>

#include <algorithm>
#include <chrono>
#include <random>

namespace hearthlink {

namespace {

uint64_t steady_now_ms() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

uint32_t random_scid() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<uint32_t> dist(1u, 0x7fffffffu);
    return dist(gen);
}

bool configs_differ(const TvSessionConfig &a, const TvSessionConfig &b) {
    return a.capture_audio != b.capture_audio || a.audio_mode != b.audio_mode ||
           a.video_codec != b.video_codec || a.max_size != b.max_size ||
           a.max_fps != b.max_fps || a.bitrate_mbps != b.bitrate_mbps ||
           a.prefer_hardware_decode != b.prefer_hardware_decode ||
           a.custom_adb_path != b.custom_adb_path ||
           a.custom_server_path != b.custom_server_path;
}

constexpr const char *kRemoteServerPath = "/data/local/tmp/hearthlink-scrcpy-server.jar";

} // namespace

TvSession::TvSession(std::string serial) : serial_(std::move(serial)) {
    status_.status = serial_.empty() ? TvStatus::NoDevice : TvStatus::Connecting;
}

TvSession::~TvSession() {
    stop();
}

uint64_t TvSession::add_subscriber(const TvSessionConfig &cfg, TvSubscriberCallbacks cb) {
    cb.wants_audio = cfg.capture_audio;
    const uint64_t id = hub_.add(std::move(cb));

    TvStatusSnapshot current_status;
    bool needs_start = false;
    bool needs_restart = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool had_subscribers = !configs_.empty();
        const auto prev_eff = compute_effective_config_locked();

        configs_[id] = cfg;
        const auto next_eff = compute_effective_config_locked();

        if (!had_subscribers) {
            ++config_generation_;
            needs_start = true;
        } else if (configs_differ(prev_eff, next_eff)) {
            ++config_generation_;
            needs_restart = true;
        }
        current_status = status_;
    }

    if (needs_start) {
        start_worker_if_needed();
    } else if (needs_restart) {
        reconnect_requested_.store(true);
        cleanup_active_transport(false);
    }
    cv_.notify_all();

    hub_.dispatch_one(id, [&](const TvSubscriberCallbacks &sub_cb) {
        if (sub_cb.on_status) {
            sub_cb.on_status(current_status);
        }
    });
    return id;
}

void TvSession::update_subscriber(uint64_t sub_id, const TvSessionConfig &cfg, bool wants_audio) {
    hub_.update(sub_id, [wants_audio](TvSubscriberCallbacks &cb) { cb.wants_audio = wants_audio; });

    bool needs_restart = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto prev_eff = compute_effective_config_locked();
        auto it = configs_.find(sub_id);
        if (it != configs_.end()) {
            it->second = cfg;
            it->second.capture_audio = wants_audio;
        }
        const auto next_eff = compute_effective_config_locked();
        if (configs_differ(prev_eff, next_eff)) {
            ++config_generation_;
            needs_restart = true;
        }
    }
    if (needs_restart) {
        reconnect_requested_.store(true);
        cleanup_active_transport();
        cv_.notify_all();
    }
}

void TvSession::remove_subscriber(uint64_t sub_id) {
    // 1. Remove from hub FIRST and wait until any in-flight callback for `sub_id` completes!
    // This guarantees the caller can safely destroy its source immediately after return.
    hub_.remove(sub_id);

    bool should_stop = false;
    bool config_changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto prev_eff = compute_effective_config_locked();
        configs_.erase(sub_id);
        if (configs_.empty()) {
            should_stop = true;
        } else {
            const auto next_eff = compute_effective_config_locked();
            if (configs_differ(prev_eff, next_eff)) {
                ++config_generation_;
                config_changed = true;
            }
        }
    }
    if (should_stop) {
        stop_internal(/*only_if_empty=*/true);
    } else if (config_changed) {
        reconnect_requested_.store(true);
        cleanup_active_transport(false);
        cv_.notify_all();
    }
}

size_t TvSession::subscriber_count() const {
    return hub_.count();
}

TvStatusSnapshot TvSession::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void TvSession::start_worker_if_needed() {
    std::lock_guard<std::mutex> lc_lock(lifecycle_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!configs_.empty()) {
        ensure_started_locked();
    }
}

void TvSession::ensure_started_locked() {
    if (running_) {
        return;
    }
    stop_requested_.store(false);
    running_ = true;
    worker_thread_ = std::thread(&TvSession::worker_loop, this);
}

void TvSession::stop() {
    stop_internal(/*only_if_empty=*/false);
}

void TvSession::stop_internal(bool only_if_empty) {
    std::lock_guard<std::mutex> lc_lock(lifecycle_mutex_);
    if (only_if_empty) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!configs_.empty()) {
            // A new subscriber arrived before stop began; keep the session running.
            ensure_started_locked();
            return;
        }
    }
    stop_requested_.store(true);
    probe_cancel_.store(true);
    cleanup_active_transport(false);
    cv_.notify_all();
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
    join_probe_thread();
    // Final guarantee after worker_thread_ has exited so no in-flight push can recreate the jar.
    cleanup_active_transport(true);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        // If a new subscriber arrived while stop_internal() was joining worker_thread_, start fresh for it.
        if (only_if_empty && !configs_.empty()) {
            ensure_started_locked();
        }
    }
}

TvSessionConfig TvSession::compute_effective_config_locked() const {
    TvSessionConfig eff;
    eff.serial = serial_;
    if (configs_.empty()) {
        return eff;
    }
    eff = configs_.begin()->second;
    eff.serial = serial_;
    eff.capture_audio = false;
    for (const auto &kv : configs_) {
        const auto &c = kv.second;
        if (c.capture_audio) {
            eff.capture_audio = true;
            if (c.audio_mode == scrcpy::AudioCaptureMode::OutputMuteTv) {
                eff.audio_mode = scrcpy::AudioCaptureMode::OutputMuteTv;
            }
        }
        if (eff.custom_adb_path.empty() && !c.custom_adb_path.empty()) {
            eff.custom_adb_path = c.custom_adb_path;
        }
        if (eff.custom_server_path.empty() && !c.custom_server_path.empty()) {
            eff.custom_server_path = c.custom_server_path;
        }
        if (eff.plugin_data_dir.empty() && !c.plugin_data_dir.empty()) {
            eff.plugin_data_dir = c.plugin_data_dir;
        }
        if (c.max_size == 0 || (eff.max_size != 0 && c.max_size > eff.max_size)) {
            eff.max_size = c.max_size;
        }
        if (c.max_fps > eff.max_fps) {
            eff.max_fps = c.max_fps;
        }
        if (c.bitrate_mbps > eff.bitrate_mbps) {
            eff.bitrate_mbps = c.bitrate_mbps;
        }
    }
    return eff;
}

void TvSession::set_status(TvStatusSnapshot snap) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = snap;
    }
    hub_.dispatch([&](const TvSubscriberCallbacks &cb) {
        if (cb.on_status) {
            cb.on_status(snap);
        }
    });
}

void TvSession::cleanup_active_transport(bool remove_remote_jar) {
    std::string adb_to_clean;
    uint16_t port_to_clean = 0;
    {
        std::lock_guard<std::mutex> lock(transport_mutex_);
        // Close sockets first so scrcpy-server exits cleanly and triggers its own cleanup=true handler.
        video_sock_.shutdown_and_close();
        audio_sock_.shutdown_and_close();
        control_sock_.shutdown_and_close();
        server_proc_.terminate();
        adb_to_clean = active_adb_path_;
        port_to_clean = active_forward_port_;
        active_forward_port_ = 0;
    }
    if (port_to_clean != 0 && !adb_to_clean.empty()) {
        remove_adb_forward(adb_to_clean, serial_, port_to_clean);
    }
    if (remove_remote_jar) {
        remote_server_jar_.cleanup();
    }
}

void TvSession::request_flag_secure_probe(const std::string &adb_path,
                                          const std::shared_ptr<ProtectedVideoTracker> &tracker) {
    if (probe_in_flight_.exchange(true)) {
        return;
    }
    std::lock_guard<std::mutex> lock(probe_mutex_);
    if (probe_thread_.joinable()) {
        probe_thread_.join();
    }
    probe_cancel_.store(false);
    const std::string serial_copy = serial_;
    probe_thread_ = std::thread([this, adb_path, serial_copy, tracker]() {
        const bool secure = query_tv_flag_secure(adb_path, serial_copy, &probe_cancel_);
        if (!probe_cancel_.load()) {
            tracker->on_flag_secure_probe(secure, steady_now_ms());
        }
        probe_in_flight_.store(false);
    });
}

void TvSession::join_probe_thread() {
    probe_cancel_.store(true);
    std::lock_guard<std::mutex> lock(probe_mutex_);
    if (probe_thread_.joinable()) {
        probe_thread_.join();
    }
    probe_in_flight_.store(false);
}

bool TvSession::send_keycode(int32_t android_keycode) {
    {
        std::lock_guard<std::mutex> lock(transport_mutex_);
        if (control_sock_.is_open()) {
            const auto down = scrcpy::serialize_inject_keycode(scrcpy::kKeyActionDown, android_keycode);
            const auto up = scrcpy::serialize_inject_keycode(scrcpy::kKeyActionUp, android_keycode);
            if (control_sock_.write_all(down.data(), down.size()) &&
                control_sock_.write_all(up.data(), up.size())) {
                return true;
            }
        }
    }
    std::string custom_adb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!configs_.empty()) {
            custom_adb = configs_.begin()->second.custom_adb_path;
        }
    }
    auto adb = locate_adb(custom_adb);
    if (!adb) {
        return false;
    }
    return send_tv_keyevent_adb(*adb, serial_, android_keycode, &stop_requested_);
}

bool TvSession::send_text(const std::string &utf8_text) {
    if (utf8_text.empty()) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(transport_mutex_);
        if (control_sock_.is_open()) {
            if (auto msg = scrcpy::serialize_inject_text(utf8_text)) {
                if (control_sock_.write_all(msg->data(), msg->size())) {
                    return true;
                }
            }
        }
    }
    std::string custom_adb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!configs_.empty()) {
            custom_adb = configs_.begin()->second.custom_adb_path;
        }
    }
    auto adb = locate_adb(custom_adb);
    if (!adb) {
        return false;
    }
    return send_tv_text_adb(*adb, serial_, utf8_text, &stop_requested_);
}

void TvSession::worker_loop() {
    ReconnectPolicy backoff(600, 6000);

    while (!stop_requested_.load()) {
        TvSessionConfig cfg;
        uint64_t gen = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (configs_.empty()) {
                break;
            }
            cfg = compute_effective_config_locked();
            gen = config_generation_;
        }
        reconnect_requested_.store(false);

        if (cfg.serial.empty()) {
            set_status({TvStatus::NoDevice, {}, {}, 0, 0, false});
        } else {
            run_one_connection(cfg, gen);
        }

        join_probe_thread();
        cleanup_active_transport(true);

        if (stop_requested_.load()) {
            break;
        }
        if (reconnect_requested_.load()) {
            backoff.reset();
            continue;
        }

        const uint32_t delay_ms = backoff.next_delay_ms();
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait_for(lock, std::chrono::milliseconds(delay_ms), [this]() {
            return stop_requested_.load() || reconnect_requested_.load() || configs_.empty();
        });
    }
}

void TvSession::audio_reader_loop(uint32_t audio_codec_id) {
    FfmpegAudioDecoder audio_dec;
    if (!audio_dec.open(audio_codec_id)) {
        blog(LOG_WARNING, "[hearthlink] Failed to open audio decoder for codec %s",
             scrcpy::codec_id_name(audio_codec_id));
        return;
    }

    // Clear receive timeout after handshake: silent audio must never cause a disconnect.
    audio_sock_.set_recv_timeout(0);

    auto keep_alive = [this]() -> bool {
        if (stop_requested_.load() || reconnect_requested_.load()) {
            return false;
        }
        std::lock_guard<std::mutex> lock(transport_mutex_);
        return server_proc_.is_running();
    };

    std::vector<uint8_t> payload;
    while (!stop_requested_.load() && !reconnect_requested_.load()) {
        uint8_t hdr_bytes[scrcpy::kPacketHeaderSize];
        if (!audio_sock_.read_exact_idle_safe(hdr_bytes, sizeof(hdr_bytes), stop_requested_, keep_alive, 500)) {
            break;
        }
        const auto hdr = scrcpy::parse_packet_header(hdr_bytes);
        if (hdr.kind == scrcpy::PacketKind::SessionMeta) {
            continue;
        }
        if (hdr.payload_size > 4u * 1024u * 1024u) {
            break;
        }
        payload.resize(hdr.payload_size);
        if (hdr.payload_size > 0 &&
            !audio_sock_.read_exact_idle_safe(payload.data(), hdr.payload_size, stop_requested_, keep_alive, 500)) {
            break;
        }

        if (hdr.kind == scrcpy::PacketKind::CodecConfig) {
            audio_dec.push_config(payload.data(), payload.size());
            continue;
        }

        audio_dec.decode_packet(payload.data(), payload.size(), hdr.pts_us, [&](const DecodedAudioFrame &af) {
            hub_.dispatch([&](const TvSubscriberCallbacks &cb) {
                if (cb.wants_audio && cb.on_audio) {
                    cb.on_audio(af);
                }
            });
        });
    }
}

void TvSession::run_one_connection(const TvSessionConfig &cfg, uint64_t config_gen) {
    auto adb_opt = locate_adb(cfg.custom_adb_path);
    if (!adb_opt) {
        set_status({TvStatus::AdbMissing, {}, {}, 0, 0, false});
        return;
    }
    const std::string adb_path = *adb_opt;

    auto server_opt = locate_scrcpy_server(cfg.custom_server_path, cfg.plugin_data_dir);
    if (!server_opt) {
        set_status({TvStatus::ServerMissing,
                    "No SHA-256 verified scrcpy-server v5.2 found (set a custom path to override).",
                    {}, 0, 0, false});
        return;
    }
    const ScrcpyServerInfo server_info = *server_opt;
    std::string server_note;
    if (server_info.from_custom_path && !server_info.sha256_verified) {
        server_note = "Using unverified custom scrcpy-server (SHA-256 not in pinned list)";
        blog(LOG_WARNING, "[hearthlink] %s: %s (sha256=%s)", server_note.c_str(),
             server_info.path.c_str(), server_info.sha256.c_str());
    }

    // 1. Check device state in `adb devices -l`
    const auto devices = list_adb_devices(adb_path, &stop_requested_);
    if (stop_requested_.load()) {
        return;
    }
    const AdbDevice *matched = nullptr;
    for (const auto &d : devices) {
        if (d.serial == serial_) {
            matched = &d;
            break;
        }
    }
    if (!matched || matched->state == AdbDeviceState::Offline) {
        set_status({TvStatus::Disconnected, {}, {}, 0, 0, false});
        return;
    }
    if (matched->state == AdbDeviceState::Unauthorized) {
        set_status({TvStatus::Unauthorized, {}, {}, 0, 0, false});
        return;
    }

    // 2. Check TV power state without waking the TV (`power_on=false`)
    const TvPowerState power = query_tv_power_state(adb_path, serial_, &stop_requested_);
    if (stop_requested_.load()) {
        return;
    }
    if (power == TvPowerState::Asleep || power == TvPowerState::Dozing) {
        set_status({TvStatus::Asleep, {}, {}, 0, 0, false});
        return;
    }

    set_status({TvStatus::Connecting, server_note, {}, 0, 0, false});

    // 3. Push scrcpy-server JAR to /data/local/tmp/
    // Mark pending before starting push so an interrupted push, reconnect, or OBS shutdown always removes it.
    remote_server_jar_.mark_pushed(adb_path, serial_, kRemoteServerPath);
    std::string push_err;
    if (!push_file_to_tv(adb_path, serial_, server_info.path, kRemoteServerPath, &push_err,
                         &stop_requested_)) {
        if (!stop_requested_.load()) {
            blog(LOG_WARNING, "[hearthlink] Failed to push scrcpy-server to %s: %s",
                 serial_.c_str(), push_err.c_str());
            set_status({TvStatus::Reconnecting, "Failed to push scrcpy-server over ADB", {}, 0, 0, false});
        }
        return;
    }

    // 4. Create unique per-session adb forward
    const uint32_t scid = random_scid();
    const uint16_t local_port = find_free_loopback_port();
    if (local_port == 0) {
        set_status({TvStatus::Error, "Could not allocate local loopback port", {}, 0, 0, false});
        return;
    }

    const std::string abstract_name = "scrcpy_" + scrcpy::format_scid(scid);
    if (!add_adb_forward(adb_path, serial_, local_port, abstract_name, &stop_requested_)) {
        if (!stop_requested_.load()) {
            set_status({TvStatus::Reconnecting, "Failed to create ADB port forward", {}, 0, 0, false});
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(transport_mutex_);
        active_adb_path_ = adb_path;
        active_forward_port_ = local_port;
    }

    // 5. Launch scrcpy-server in a Job Object (KILL_ON_JOB_CLOSE) with verified v5.2 options
    scrcpy::ServerLaunchOptions launch_opts;
    launch_opts.server_version = server_info.version;
    launch_opts.scid = scid;
    launch_opts.video = true;
    launch_opts.audio = cfg.capture_audio;
    launch_opts.audio_mode = cfg.audio_mode;
    launch_opts.control = true;
    launch_opts.video_codec = cfg.video_codec;
    launch_opts.audio_codec = scrcpy::AudioCodecChoice::Opus;
    launch_opts.max_size = cfg.max_size;
    launch_opts.max_fps = cfg.max_fps;
    launch_opts.video_bit_rate = cfg.bitrate_mbps * 1000000u;

    std::vector<std::string> adb_args = {"-s", serial_, "shell"};
    const auto shell_args = scrcpy::build_server_shell_args(kRemoteServerPath, launch_opts);
    adb_args.insert(adb_args.end(), shell_args.begin(), shell_args.end());

    {
        std::lock_guard<std::mutex> lock(transport_mutex_);
        if (!server_proc_.start(adb_path, adb_args)) {
            set_status({TvStatus::Error, "Failed to start adb shell scrcpy-server", {}, 0, 0, false});
            return;
        }
    }

    // 6. Connect video socket and verify dummy byte (short handshake timeout only)
    bool video_ready = false;
    for (int attempt = 0; attempt < 40 && !stop_requested_.load() && !reconnect_requested_.load(); ++attempt) {
        TcpSocket sock;
        if (sock.connect_loopback(local_port, 500)) {
            sock.set_recv_timeout(1500);
            uint8_t dummy = 0;
            if (sock.read_exact(&dummy, 1)) {
                std::lock_guard<std::mutex> lock(transport_mutex_);
                video_sock_ = std::move(sock);
                video_ready = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!video_ready) {
        blog(LOG_WARNING, "[hearthlink] Timed out waiting for scrcpy-server video socket");
        set_status({TvStatus::Reconnecting, "Timed out waiting for scrcpy-server handshake", {}, 0, 0, false});
        return;
    }

    // 7. Connect optional audio socket and control socket (strict scrcpy accept order)
    if (cfg.capture_audio) {
        TcpSocket asock;
        if (asock.connect_loopback(local_port, 2000)) {
            asock.set_recv_timeout(5000);
            std::lock_guard<std::mutex> lock(transport_mutex_);
            audio_sock_ = std::move(asock);
        }
    }
    {
        TcpSocket csock;
        if (csock.connect_loopback(local_port, 2000)) {
            csock.set_send_timeout(2000);
            std::lock_guard<std::mutex> lock(transport_mutex_);
            control_sock_ = std::move(csock);
        }
    }

    // 8. Read 64-byte device name + 4-byte video codec ID (handshake timeout = 10 s)
    uint8_t dev_name_buf[scrcpy::kDeviceNameFieldLength]{};
    uint8_t video_codec_buf[4]{};
    video_sock_.set_recv_timeout(10000);
    if (!video_sock_.read_exact(dev_name_buf, sizeof(dev_name_buf)) ||
        !video_sock_.read_exact(video_codec_buf, sizeof(video_codec_buf))) {
        set_status({TvStatus::Reconnecting, "Stream closed during handshake", {}, 0, 0, false});
        return;
    }

    // CLEAR receive timeout after handshake so a still TV screen never triggers a reconnect loop!
    video_sock_.set_recv_timeout(0);

    const uint32_t video_codec_id = scrcpy::read_be32(video_codec_buf);
    if (video_codec_id == scrcpy::kCodecDisabled || video_codec_id == scrcpy::kCodecConfigError) {
        set_status({TvStatus::Error, "scrcpy-server failed to initialize video encoder", {}, 0, 0, false});
        return;
    }

    // 9. Start audio reader thread if audio enabled and server did not disable audio
    std::thread audio_thread;
    bool audio_active = false;
    if (cfg.capture_audio && audio_sock_.is_open()) {
        uint8_t audio_codec_buf[4]{};
        if (audio_sock_.read_exact(audio_codec_buf, sizeof(audio_codec_buf))) {
            const uint32_t audio_codec_id = scrcpy::read_be32(audio_codec_buf);
            if (audio_codec_id != scrcpy::kCodecDisabled && audio_codec_id != scrcpy::kCodecConfigError) {
                audio_active = true;
                audio_thread = std::thread(&TvSession::audio_reader_loop, this, audio_codec_id);
            } else {
                blog(LOG_INFO, "[hearthlink] Android TV disabled audio capture; continuing video-only.");
                audio_sock_.shutdown_and_close();
            }
        }
    }

    // 10. Open FFmpeg video decoder (prefer hardware acceleration, software fallback)
    FfmpegVideoDecoder video_dec;
    if (!video_dec.open(video_codec_id, cfg.prefer_hardware_decode)) {
        blog(LOG_ERROR, "[hearthlink] Could not open FFmpeg video decoder for %s",
             scrcpy::codec_id_name(video_codec_id));
        if (audio_thread.joinable()) {
            audio_sock_.shutdown_and_close();
            audio_thread.join();
        }
        set_status({TvStatus::Error, "FFmpeg video decoder initialization failed", {}, 0, 0, false});
        return;
    }

    blog(LOG_INFO, "[hearthlink] Connected to TV (%s, decoder=%s, audio=%s)",
         scrcpy::codec_id_name(video_codec_id), video_dec.active_decoder_name().c_str(),
         audio_active ? "on" : "off");

    auto drm_tracker = std::make_shared<ProtectedVideoTracker>(1500);
    uint32_t cur_width = 0;
    uint32_t cur_height = 0;
    bool reported_live = false;
    bool reported_protected = false;
    std::vector<uint8_t> payload;

    auto keep_alive = [this, config_gen]() -> bool {
        if (stop_requested_.load() || reconnect_requested_.load()) {
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (config_generation_ != config_gen || configs_.empty()) {
                return false;
            }
        }
        std::lock_guard<std::mutex> lock(transport_mutex_);
        return server_proc_.is_running();
    };

    // 11. Idle-safe video packet decode loop (stays connected indefinitely on still TV picture)
    while (!stop_requested_.load() && !reconnect_requested_.load()) {
        if (!keep_alive()) {
            break;
        }

        uint8_t hdr_bytes[scrcpy::kPacketHeaderSize];
        if (!video_sock_.read_exact_idle_safe(hdr_bytes, sizeof(hdr_bytes), stop_requested_, keep_alive, 500)) {
            break;
        }
        const auto hdr = scrcpy::parse_packet_header(hdr_bytes);

        if (hdr.kind == scrcpy::PacketKind::SessionMeta) {
            cur_width = hdr.width;
            cur_height = hdr.height;
            blog(LOG_INFO, "[hearthlink] Video session size: %ux%u", cur_width, cur_height);
            continue;
        }

        if (hdr.payload_size > 16u * 1024u * 1024u) {
            blog(LOG_WARNING, "[hearthlink] Rejecting oversized video packet (%u bytes)", hdr.payload_size);
            break;
        }

        payload.resize(hdr.payload_size);
        if (hdr.payload_size > 0 &&
            !video_sock_.read_exact_idle_safe(payload.data(), hdr.payload_size, stop_requested_, keep_alive, 500)) {
            break;
        }

        if (hdr.kind == scrcpy::PacketKind::CodecConfig) {
            video_dec.push_config(payload.data(), payload.size());
            continue;
        }

        video_dec.decode_packet(payload.data(), payload.size(), hdr.pts_us, hdr.key_frame,
                                [&](const DecodedVideoFrame &df) {
            const uint64_t now_ms = steady_now_ms();
            if (drm_tracker->on_frame(df.is_black, now_ms)) {
                request_flag_secure_probe(adb_path, drm_tracker);
            }

            if (df.width != cur_width || df.height != cur_height) {
                cur_width = df.width;
                cur_height = df.height;
            }

            const bool is_protected = drm_tracker->is_protected();
            if (is_protected && !reported_protected) {
                reported_protected = true;
                reported_live = false;
                blog(LOG_INFO, "[hearthlink] Protected video (DRM / FLAG_SECURE) detected on TV");
                set_status({TvStatus::ProtectedVideo, {}, video_dec.active_decoder_name(),
                            cur_width, cur_height, audio_active});
            } else if (!is_protected && (!reported_live || reported_protected)) {
                reported_protected = false;
                reported_live = true;
                set_status({TvStatus::Live, server_note, video_dec.active_decoder_name(),
                            cur_width, cur_height, audio_active});
            }

            if (!is_protected) {
                hub_.dispatch([&](const TvSubscriberCallbacks &cb) {
                    if (cb.on_video) {
                        cb.on_video(df);
                    }
                });
            }
        });
    }

    join_probe_thread();
    if (audio_thread.joinable()) {
        audio_sock_.shutdown_and_close();
        audio_thread.join();
    }

    if (!stop_requested_.load() && !reconnect_requested_.load()) {
        set_status({TvStatus::Reconnecting, {}, {}, 0, 0, false});
    }
}

// ---------------------------------------------------------------------------
// TvSessionManager
// ---------------------------------------------------------------------------
TvSessionManager &TvSessionManager::instance() {
    static TvSessionManager mgr;
    return mgr;
}

std::shared_ptr<TvSession> TvSessionManager::get_or_create(const std::string &serial) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(serial);
    if (it != sessions_.end()) {
        if (auto sp = it->second.lock()) {
            return sp;
        }
    }
    auto sp = std::make_shared<TvSession>(serial);
    sessions_[serial] = sp;
    return sp;
}

std::shared_ptr<TvSession> TvSessionManager::find(const std::string &serial) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(serial);
    if (it != sessions_.end()) {
        return it->second.lock();
    }
    return nullptr;
}

void TvSessionManager::shutdown_all() {
    std::vector<std::shared_ptr<TvSession>> live;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &kv : sessions_) {
            if (auto sp = kv.second.lock()) {
                live.push_back(std::move(sp));
            }
        }
        sessions_.clear();
    }
    for (auto &sp : live) {
        sp->stop();
    }
}

} // namespace hearthlink
