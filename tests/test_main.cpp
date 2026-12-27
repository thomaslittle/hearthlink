#include "core/adb_parser.hpp"
#include "core/adb_runner.hpp"
#include "core/dock_scheduler.hpp"
#include "core/frame_analyzer.hpp"
#include "core/net_socket.hpp"
#include "core/reconnect_policy.hpp"
#include "core/scrcpy_protocol.hpp"
#include "core/scrcpy_server_locator.hpp"
#include "core/setup_guide.hpp"
#include "core/sha256.hpp"
#include "core/status_slate.hpp"
#include "core/subscriber_hub.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

int g_failures = 0;
std::string g_self_exe;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond);                \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (0)

void test_sha256_vectors() {
    CHECK(hearthlink::Sha256::hash_string("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hearthlink::Sha256::hash_string("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hearthlink::Sha256::hash_string(
              "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

void test_adb_devices_parser() {
    const std::string sample =
        "* daemon not running; starting now at tcp:5037\r\n"
        "* daemon started successfully\r\n"
        "List of devices attached\r\n"
        "10.0.0.10:5555    device product:tv_prod model:Android_TV_4K device:tv_dev transport_id:2\r\n"
        "10.0.0.11:5555    unauthorized transport_id:3\r\n"
        "10.0.0.12:5555    offline transport_id:4\r\n\r\n";

    const auto devs = hearthlink::parse_adb_devices_long(sample);
    CHECK(devs.size() == 3);
    CHECK(devs[0].serial == "10.0.0.10:5555");
    CHECK(devs[0].state == hearthlink::AdbDeviceState::Device);
    CHECK(devs[0].model == "Android_TV_4K");
    CHECK(devs[0].display_label() == "Android TV 4K [10.0.0.10:5555]");

    CHECK(devs[1].serial == "10.0.0.11:5555");
    CHECK(devs[1].state == hearthlink::AdbDeviceState::Unauthorized);
    CHECK(devs[1].display_label().find("accept ADB prompt") != std::string::npos);

    CHECK(devs[2].serial == "10.0.0.12:5555");
    CHECK(devs[2].state == hearthlink::AdbDeviceState::Offline);
}

void test_dumpsys_power_and_window() {
    CHECK(hearthlink::parse_dumpsys_power("  mWakefulness=Awake\n  Display Power: state=ON\n") ==
          hearthlink::TvPowerState::Awake);
    CHECK(hearthlink::parse_dumpsys_power("  mWakefulness=Asleep\n  Display Power: state=OFF\n") ==
          hearthlink::TvPowerState::Asleep);
    CHECK(hearthlink::parse_dumpsys_power("  mWakefulness=Dozing\n") == hearthlink::TvPowerState::Dozing);

    const std::string secure_visible =
        "Window #1 Window{abc com.example.player/Main}:\n"
        "  mHasSurface=true isOnScreen=true\n"
        "  ty=BASE_APPLICATION fl=FLAG_SECURE FLAG_HARDWARE_ACCELERATED\n";
    CHECK(hearthlink::parse_dumpsys_window_flag_secure(secure_visible));

    const std::string secure_hidden =
        "Window #1 Window{abc com.example.player/Main}:\n"
        "  mHasSurface=false isOnScreen=false\n"
        "  ty=BASE_APPLICATION fl=FLAG_SECURE\n";
    CHECK(!hearthlink::parse_dumpsys_window_flag_secure(secure_hidden));

    const std::string normal_visible =
        "Window #1 Window{abc com.example.launcher/Home}:\n"
        "  mHasSurface=true isOnScreen=true\n"
        "  ty=BASE_APPLICATION fl=FLAG_HARDWARE_ACCELERATED\n";
    CHECK(!hearthlink::parse_dumpsys_window_flag_secure(normal_visible));
}

void test_tv_apps_query_activities_and_am_start() {
    // Realistic output of `cmd package query-activities --brief` (includes system apps like YouTube & Netflix)
    const std::string leanback_out =
        "priority=0 preferredOrder=0 match=0x108000 specificIndex=-1 isDefault=true\r\n"
        "  com.google.android.youtube.tv/com.google.android.apps.youtube.tv.activity.ShellActivity\r\n"
        "priority=0 preferredOrder=0 match=0x108000 specificIndex=-1 isDefault=true\r\n"
        "  com.netflix.ninja/.MainActivity\r\n";
    const std::string launcher_out =
        "priority=0 preferredOrder=0 match=0x108000 specificIndex=-1 isDefault=true\r\n"
        "  com.netflix.ninja/.PhoneFallbackActivity\r\n"
        "priority=0 preferredOrder=0 match=0x108000 specificIndex=-1 isDefault=true\r\n"
        "  org.videolan.vlc/.StartActivity\r\n";

    const auto apps = hearthlink::parse_query_activities_brief(leanback_out, launcher_out);
    CHECK(apps.size() == 3);

    const hearthlink::TvApp *netflix = nullptr;
    const hearthlink::TvApp *vlc = nullptr;
    for (const auto &a : apps) {
        if (a.package_name == "com.netflix.ninja") netflix = &a;
        if (a.package_name == "org.videolan.vlc") vlc = &a;
    }
    CHECK(netflix != nullptr);
    CHECK(netflix->is_leanback);
    CHECK(netflix->component == "com.netflix.ninja/.MainActivity");
    CHECK(vlc != nullptr);
    CHECK(!vlc->is_leanback);
    CHECK(vlc->component == "org.videolan.vlc/.StartActivity");

    const auto am_args = hearthlink::build_am_start_args("10.0.0.10:5555", *netflix);
    CHECK(std::find(am_args.begin(), am_args.end(), "am") != am_args.end());
    CHECK(std::find(am_args.begin(), am_args.end(), "start") != am_args.end());
    CHECK(std::find(am_args.begin(), am_args.end(), "android.intent.category.LEANBACK_LAUNCHER") !=
          am_args.end());
    CHECK(std::find(am_args.begin(), am_args.end(), "com.netflix.ninja/.MainActivity") != am_args.end());

    CHECK(hearthlink::sanitize_remote_filename("C:\\Users\\someone\\my video;rm.mp4") ==
          "my video_rm.mp4");
    CHECK(hearthlink::sanitize_remote_filename("..") == "file.bin");
}

void test_scrcpy_v5_packet_headers() {
    using namespace hearthlink::scrcpy;

    uint8_t session_hdr[12]{};
    write_be32(session_hdr + 0, 0x80000001u);
    write_be32(session_hdr + 4, 1920u);
    write_be32(session_hdr + 8, 1080u);
    const auto sess = parse_packet_header(session_hdr);
    CHECK(sess.kind == PacketKind::SessionMeta);
    CHECK(sess.client_resize);
    CHECK(sess.width == 1920u);
    CHECK(sess.height == 1080u);
    CHECK(sess.payload_size == 0u);

    uint8_t cfg_hdr[12]{};
    write_be32(cfg_hdr + 0, 0x40000000u);
    write_be32(cfg_hdr + 4, 0u);
    write_be32(cfg_hdr + 8, 42u);
    const auto cfg = parse_packet_header(cfg_hdr);
    CHECK(cfg.kind == PacketKind::CodecConfig);
    CHECK(cfg.payload_size == 42u);

    uint8_t kf_hdr[12]{};
    const uint64_t kf_pts = kPacketFlagKeyFrame | 1234567ULL;
    write_be32(kf_hdr + 0, static_cast<uint32_t>(kf_pts >> 32));
    write_be32(kf_hdr + 4, static_cast<uint32_t>(kf_pts & 0xffffffffu));
    write_be32(kf_hdr + 8, 8192u);
    const auto kf = parse_packet_header(kf_hdr);
    CHECK(kf.kind == PacketKind::MediaFrame);
    CHECK(kf.key_frame);
    CHECK(kf.pts_us == 1234567ULL);
    CHECK(kf.payload_size == 8192u);
}

void test_scrcpy_v5_2_options_against_upstream_allowlist() {
    using namespace hearthlink::scrcpy;

    // Exact 62 option keys verified from Genymobile/scrcpy v5.2 server/.../Options.java
    static const std::set<std::string> kV52Options = {
        "angle", "audio", "audio_bit_rate", "audio_codec", "audio_codec_options", "audio_dup",
        "audio_encoder", "audio_source", "camera_ar", "camera_facing", "camera_fps",
        "camera_high_speed", "camera_id", "camera_size", "camera_torch", "camera_zoom",
        "capture_orientation", "cleanup", "clipboard_autosync", "control", "crop", "display_id",
        "display_ime_policy", "downsize_on_error", "fallback", "flex_display", "hide",
        "ignore_video_encoder_constraints", "keep_active", "list_apps", "list_camera_sizes",
        "list_cameras", "list_displays", "list_encoders", "local", "log_level", "max_fps",
        "max_size", "min_size_alignment", "new_display", "power_off_on_close", "power_on",
        "raw_stream", "scid", "screen_off_timeout", "send_device_meta", "send_dummy_byte",
        "send_frame_meta", "send_stream_meta", "show_touches", "stay_awake", "tunnel_forward",
        "vd_desktop_mode", "vd_destroy_content", "vd_name", "vd_system_decorations", "video",
        "video_bit_rate", "video_codec", "video_codec_options", "video_encoder", "video_source",
    };

    auto check_all_keys_valid = [&](const ServerLaunchOptions &opts) {
        const auto args = build_server_shell_args("/data/local/tmp/hearthlink-scrcpy-server.jar", opts);
        // Skip first 5 shell prefix tokens: CLASSPATH=..., app_process, /, Server, <version>
        CHECK(args.size() > 5);
        for (size_t i = 5; i < args.size(); ++i) {
            const size_t eq = args[i].find('=');
            CHECK(eq != std::string::npos);
            const std::string key = args[i].substr(0, eq);
            CHECK(kV52Options.count(key) == 1);
        }
        return args;
    };

    // 1. Default options: audio OFF, non-destructive flags, no deprecated/nonexistent v5.2 options
    ServerLaunchOptions def_opts;
    CHECK(!def_opts.audio);
    const auto def_args = check_all_keys_valid(def_opts);
    auto has_arg = [&](const std::vector<std::string> &v, const std::string &needle) {
        return std::find(v.begin(), v.end(), needle) != v.end();
    };
    CHECK(has_arg(def_args, "cleanup=true"));
    CHECK(has_arg(def_args, "stay_awake=false"));
    CHECK(has_arg(def_args, "show_touches=false"));
    CHECK(has_arg(def_args, "power_off_on_close=false"));
    CHECK(has_arg(def_args, "power_on=false"));
    CHECK(has_arg(def_args, "clipboard_autosync=false"));
    CHECK(has_arg(def_args, "send_stream_meta=true"));
    CHECK(has_arg(def_args, "audio=false"));

    // 2. Audio ON (keep TV speakers on: playback + audio_dup)
    ServerLaunchOptions dup_opts;
    dup_opts.audio = true;
    dup_opts.audio_mode = AudioCaptureMode::PlaybackDupKeepTvSpeakers;
    const auto dup_args = check_all_keys_valid(dup_opts);
    CHECK(has_arg(dup_args, "audio=true"));
    CHECK(has_arg(dup_args, "audio_source=playback"));
    CHECK(has_arg(dup_args, "audio_dup=true"));

    // 3. Audio ON (output mode: mutes TV speakers)
    ServerLaunchOptions mute_opts;
    mute_opts.audio = true;
    mute_opts.audio_mode = AudioCaptureMode::OutputMuteTv;
    const auto mute_args = check_all_keys_valid(mute_opts);
    CHECK(has_arg(mute_args, "audio_source=output"));

    // Control messages
    const auto key_msg = serialize_inject_keycode(kKeyActionDown, keycode::kDpadCenter);
    CHECK(key_msg.size() == 14);
    CHECK(key_msg[0] == kCtrlInjectKeycode);
    CHECK(read_be32(key_msg.data() + 2) == static_cast<uint32_t>(keycode::kDpadCenter));
    const auto txt_msg = serialize_inject_text("hello");
    CHECK(txt_msg.has_value() && txt_msg->size() == 10);
    CHECK(!serialize_inject_text(std::string(301, 'a')).has_value());
}

void test_protected_video_tracker_and_black_detection() {
    std::vector<uint8_t> black_y(320 * 180, 16);
    CHECK(hearthlink::is_luma_plane_black(black_y.data(), 320, 180, 320));

    for (int y = 74; y < 106; ++y) {
        for (int x = 144; x < 176; ++x) {
            black_y[static_cast<size_t>(y) * 320u + static_cast<size_t>(x)] = 200;
        }
    }
    CHECK(!hearthlink::is_luma_plane_black(black_y.data(), 320, 180, 320));

    hearthlink::ProtectedVideoTracker tracker(1500);
    CHECK(!tracker.on_frame(true, 1000));
    CHECK(!tracker.on_frame(true, 2000));
    CHECK(!tracker.is_protected());
    CHECK(!tracker.on_frame(false, 2200));
    CHECK(!tracker.on_frame(true, 3000));
    CHECK(tracker.on_frame(true, 4600));
    CHECK(!tracker.is_protected());
    tracker.on_flag_secure_probe(true, 4650);
    CHECK(tracker.is_protected());
    CHECK(!tracker.on_frame(false, 5000));
    CHECK(!tracker.is_protected());
}

void test_reconnect_policy_and_status_slate() {
    hearthlink::ReconnectPolicy policy(500, 4000);
    CHECK(policy.next_delay_ms() == 500);
    CHECK(policy.next_delay_ms() == 1000);
    CHECK(policy.next_delay_ms() == 2000);
    CHECK(policy.next_delay_ms() == 4000);
    CHECK(policy.next_delay_ms() == 4000);
    policy.reset();
    CHECK(policy.next_delay_ms() == 500);

    hearthlink::TvStatusSnapshot snap;
    snap.status = hearthlink::TvStatus::ProtectedVideo;
    const auto slate = hearthlink::render_status_slate(snap, 640, 360);
    CHECK(slate.width == 640 && slate.height == 360);
    CHECK(!hearthlink::is_bgra_frame_black(slate.pixels.data(), slate.width, slate.height, slate.width * 4u));
}

// Point #10 & #11: Strict SHA-256 verification on auto-discovery + non-ASCII UTF-8 Windows paths
void test_utf8_paths_and_strict_server_pinning() {
    namespace fs = std::filesystem;
    // Polish + Japanese directory name
    const std::string utf8_dir_name = "hearthlink_test_za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87_\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88";
    const fs::path base = fs::temp_directory_path() / hearthlink::path_from_utf8(utf8_dir_name);
    std::error_code ec;
    fs::remove_all(base, ec);
    CHECK(fs::create_directories(base, ec));

    const fs::path server_file = base / "scrcpy-server";
    {
        std::ofstream out(server_file, std::ios::binary);
        out << "abc";
    }
    const std::string utf8_dir = hearthlink::path_to_utf8(base);
    const std::string utf8_file = hearthlink::path_to_utf8(server_file);

    // UTF-8 SHA-256 must read the file inside the Polish+Japanese directory
    const auto digest = hearthlink::Sha256::hash_file(utf8_file);
    CHECK(digest.has_value());
    CHECK(*digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    // UTF-8 locate_adb must find an explicit custom path inside the Polish+Japanese directory
    const auto adb_found = hearthlink::locate_adb(utf8_file);
    CHECK(adb_found.has_value() && *adb_found == utf8_file);

    // Point #10: Strict pinning MUST REJECT the unverified dummy file, and auto-discovery
    // must NEVER pick an unverified file (if host has a verified WinGet binary, it must be pinned).
    CHECK(!hearthlink::inspect_scrcpy_server(utf8_file, true).has_value());
    const auto auto_found = hearthlink::locate_scrcpy_server("", utf8_dir);
    if (auto_found.has_value()) {
        CHECK(auto_found->sha256_verified);
        CHECK(auto_found->path != utf8_file);
    }

    // Explicit custom_path is allowed, flagged unverified + from_custom_path
    const auto custom_found = hearthlink::locate_scrcpy_server(utf8_file, "");
    CHECK(custom_found.has_value());
    CHECK(custom_found->from_custom_path);
    CHECK(!custom_found->sha256_verified);

    fs::remove_all(base, ec);
}

// Point #5: Stress test SubscriberHub with 2 subscribers while repeatedly removing one mid-stream
void test_subscriber_hub_no_uaf_stress() {
    struct Cbs {
        std::function<void(int)> on_frame;
    };

    hearthlink::SubscriberHub<Cbs> hub;
    std::atomic<bool> stop{false};
    std::atomic<int> sub1_frames{0};
    std::atomic<int> uaf_violations{0};

    const uint64_t sub1 = hub.add(Cbs{[&](int) { sub1_frames.fetch_add(1); }});

    std::thread producer([&]() {
        int seq = 0;
        while (!stop.load()) {
            hub.dispatch([&](const Cbs &cb) { cb.on_frame(seq); });
            ++seq;
        }
    });

    for (int iter = 0; iter < 500; ++iter) {
        auto destroyed = std::make_shared<std::atomic<bool>>(false);
        const uint64_t sub2 = hub.add(Cbs{[destroyed, &uaf_violations](int) {
            if (destroyed->load(std::memory_order_acquire)) {
                uaf_violations.fetch_add(1);
            }
            // Brief yield to widen the race window on the callback thread without deprecated volatile++
            std::this_thread::yield();
            if (destroyed->load(std::memory_order_acquire)) {
                uaf_violations.fetch_add(1);
            }
        }});
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        hub.remove(sub2);
        // Simulate immediately deleting the source object right after remove() returns
        destroyed->store(true, std::memory_order_release);
    }

    stop.store(true);
    producer.join();
    hub.remove(sub1);

    CHECK(sub1_frames.load() > 0);
    CHECK(uaf_violations.load() == 0);
}

// Point #4: A mock server silent for 15 s must stay connected; one that closes is noticed promptly.
void test_loopback_scrcpy_v5_silence_15s_and_close() {
    using namespace hearthlink;
    ensure_networking_initialized();

    const auto &pins = known_scrcpy_server_pins();
    CHECK(!pins.empty() && std::string(pins[0].version) == "5.2" &&
          std::string(pins[0].sha256).size() == 64);

#ifdef _WIN32
    SOCKET srv = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(srv != INVALID_SOCKET);
#else
    int srv = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(srv >= 0);
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(srv, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
#ifdef _WIN32
    int alen = sizeof(addr);
#else
    socklen_t alen = sizeof(addr);
#endif
    CHECK(::getsockname(srv, reinterpret_cast<sockaddr *>(&addr), &alen) == 0);
    const uint16_t port = ntohs(addr.sin_port);
    CHECK(port != 0 && ::listen(srv, 4) == 0);

    bool server_saw_key_down = false;
    std::thread mock_server([&]() {
        // 1. Video socket: handshake -> 15 seconds of TOTAL SILENCE -> 12B session meta -> close
        auto vs = ::accept(srv, nullptr, nullptr);
        uint8_t dummy = 0;
        ::send(vs, reinterpret_cast<const char *>(&dummy), 1, 0);
        uint8_t dev_name[scrcpy::kDeviceNameFieldLength]{};
        std::memcpy(dev_name, "TestTV", 6);
        ::send(vs, reinterpret_cast<const char *>(dev_name), sizeof(dev_name), 0);
        uint8_t codec[4]{};
        scrcpy::write_be32(codec, scrcpy::kVideoCodecH264);
        ::send(vs, reinterpret_cast<const char *>(codec), 4, 0);

        // 2. Control socket: receive 14-byte INJECT_KEYCODE
        auto cs = ::accept(srv, nullptr, nullptr);
        uint8_t ctrl[14]{};
        size_t got = 0;
        while (got < sizeof(ctrl)) {
            const int n = static_cast<int>(
                ::recv(cs, reinterpret_cast<char *>(ctrl + got), static_cast<int>(sizeof(ctrl) - got), 0));
            if (n <= 0) break;
            got += static_cast<size_t>(n);
        }
        server_saw_key_down = (got == 14 && ctrl[0] == scrcpy::kCtrlInjectKeycode &&
                               ctrl[1] == scrcpy::kKeyActionDown &&
                               scrcpy::read_be32(ctrl + 2) == static_cast<uint32_t>(scrcpy::keycode::kHome));

        // Stay completely silent for 15 seconds (simulating an idle TV home screen)
        std::this_thread::sleep_for(std::chrono::seconds(15));

        // Send a 12-byte session meta packet after the 15 s silence
        uint8_t sess[12]{};
        scrcpy::write_be32(sess + 0, 0x80000000u);
        scrcpy::write_be32(sess + 4, 1920u);
        scrcpy::write_be32(sess + 8, 1080u);
        ::send(vs, reinterpret_cast<const char *>(sess), 12, 0);

        // Then close cleanly to verify peer close is noticed promptly
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
#ifdef _WIN32
        ::closesocket(cs);
        ::closesocket(vs);
        ::closesocket(srv);
#else
        ::close(cs);
        ::close(vs);
        ::close(srv);
#endif
    });

    TcpSocket video_sock;
    CHECK(video_sock.connect_loopback(port, 2000));
    video_sock.set_recv_timeout(5000);
    uint8_t dummy = 0xff;
    CHECK(video_sock.read_exact(&dummy, 1) && dummy == 0);
    uint8_t dev_name[scrcpy::kDeviceNameFieldLength]{};
    CHECK(video_sock.read_exact(dev_name, sizeof(dev_name)));
    CHECK(std::string(reinterpret_cast<const char *>(dev_name)) == "TestTV");
    uint8_t codec_buf[4]{};
    CHECK(video_sock.read_exact(codec_buf, 4));
    CHECK(scrcpy::read_be32(codec_buf) == scrcpy::kVideoCodecH264);

    // Clear receive timeout after handshake just like TvSession does
    CHECK(video_sock.set_recv_timeout(0));

    TcpSocket ctrl_sock;
    CHECK(ctrl_sock.connect_loopback(port, 2000));
    const auto msg = scrcpy::serialize_inject_keycode(scrcpy::kKeyActionDown, scrcpy::keycode::kHome);
    CHECK(ctrl_sock.write_all(msg.data(), msg.size()));

    // Must remain connected across 15 s of total silence and receive the session header
    std::atomic<bool> stop_flag{false};
    int idle_heartbeats = 0;
    uint8_t sess_buf[12]{};
    const auto t0 = std::chrono::steady_clock::now();
    const bool got_sess = video_sock.read_exact_idle_safe(
        sess_buf, 12, stop_flag, [&]() { ++idle_heartbeats; return true; }, 500);
    const auto elapsed_s =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(got_sess);
    CHECK(elapsed_s >= 14);
    CHECK(idle_heartbeats >= 20);
    const auto hdr = scrcpy::parse_packet_header(sess_buf);
    CHECK(hdr.kind == scrcpy::PacketKind::SessionMeta && hdr.width == 1920u && hdr.height == 1080u);

    // Next read MUST notice server close promptly (< 2 s)
    const auto t_close0 = std::chrono::steady_clock::now();
    uint8_t eof_buf[12]{};
    const bool got_after_close = video_sock.read_exact_idle_safe(
        eof_buf, 12, stop_flag, []() { return true; }, 500);
    const auto close_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_close0)
            .count();
    CHECK(!got_after_close);
    CHECK(close_ms < 2000);

    mock_server.join();
    CHECK(server_saw_key_down);
}

void test_dock_scheduler() {
    using namespace hearthlink;

    // 1. Keys go through immediately during a long file push, and push cancels on shutdown.
    {
        DockTaskScheduler sched(8, 2);
        std::mutex m;
        std::condition_variable cv;
        bool push_started = false;
        bool push_saw_cancel = false;
        bool key_ran_during_push = false;

        CHECK(sched.enqueue_transfer([&](const std::atomic<bool> &cancel) {
            {
                std::lock_guard<std::mutex> lk(m);
                push_started = true;
            }
            cv.notify_all();
            while (!cancel.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            push_saw_cancel = true;
        }));

        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return push_started; }));
        }

        std::atomic<bool> key_done{false};
        CHECK(sched.enqueue_key(
            [&](const std::atomic<bool> &) {
                key_ran_during_push = true;
                key_done.store(true);
                cv.notify_all();
            },
            []() {}));

        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return key_done.load(); }));
        }
        CHECK(key_ran_during_push);

        sched.shutdown();
        CHECK(push_saw_cancel);
    }

    // 2. Only one status check waits at a time; 3. Stale key is dropped; 4. Full queue is reported.
    {
        DockTaskScheduler sched(2, 1);
        std::mutex m;
        std::condition_variable cv;
        bool blocker_started = false;
        bool release_blocker = false;

        // Block control worker so subsequent items stay queued
        CHECK(sched.enqueue_control([&](const std::atomic<bool> &cancel) {
            {
                std::lock_guard<std::mutex> lk(m);
                blocker_started = true;
            }
            cv.notify_all();
            std::unique_lock<std::mutex> lk(m);
            cv.wait_for(lk, std::chrono::seconds(5), [&]() { return release_blocker || cancel.load(); });
        }));

        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return blocker_started; }));
        }

        // Enqueue 5 status polls while worker is busy -> only the first may queue, rest coalesce
        std::atomic<int> poll_runs{0};
        CHECK(sched.enqueue_status_poll([&](const std::atomic<bool> &) { poll_runs.fetch_add(1); }));
        for (int i = 0; i < 4; ++i) {
            CHECK(!sched.enqueue_status_poll([&](const std::atomic<bool> &) { poll_runs.fetch_add(1); }));
        }

        // Queue capacity is 2: 1 slot has the status poll, 1 slot left for a key with 50 ms staleness
        std::atomic<bool> stale_key_ran{false};
        std::atomic<bool> stale_key_dropped{false};
        CHECK(sched.enqueue_key(
            [&](const std::atomic<bool> &) { stale_key_ran.store(true); },
            [&]() {
                stale_key_dropped.store(true);
                cv.notify_all();
            },
            std::chrono::milliseconds(50)));

        // Queue is now full (2/2): another user request must return false so the dock reports busy
        CHECK(!sched.enqueue_control([](const std::atomic<bool> &) {}));
        CHECK(!sched.enqueue_key([](const std::atomic<bool> &) {}, []() {}));

        // Let the queued key expire past its 50 ms deadline before unblocking
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        {
            std::lock_guard<std::mutex> lk(m);
            release_blocker = true;
        }
        cv.notify_all();

        {
            std::unique_lock<std::mutex> lk(m);
            CHECK(cv.wait_for(lk, std::chrono::seconds(2),
                              [&]() { return stale_key_dropped.load() && poll_runs.load() == 1; }));
        }
        CHECK(poll_runs.load() == 1);
        CHECK(!stale_key_ran.load());
        CHECK(stale_key_dropped.load());
        sched.shutdown();
    }
}

void test_setup_guide_state_hints() {
    using namespace hearthlink;

    const std::string none = connection_hint_default_text(ConnectionHintState::NoneFound);
    CHECK(none.find("No TV found") != std::string::npos);
    CHECK(none.find("How to connect your TV") != std::string::npos);
    CHECK(connection_hint_mentions_guide(ConnectionHintState::NoneFound));
    CHECK(std::string(connection_hint_locale_key(ConnectionHintState::NoneFound)) ==
          "Hearthlink.Hint.NoneFound");

    const std::string unauth = connection_hint_default_text(ConnectionHintState::Unauthorized);
    CHECK(unauth.find("Allow USB debugging") != std::string::npos);
    CHECK(unauth.find("How to connect your TV") != std::string::npos);
    CHECK(connection_hint_mentions_guide(ConnectionHintState::Unauthorized));

    const std::string adb_missing = connection_hint_default_text(ConnectionHintState::AdbMissing);
    CHECK(adb_missing.find("Platform-Tools") != std::string::npos);
    CHECK(connection_hint_mentions_guide(ConnectionHintState::AdbMissing));

    const std::string offline = connection_hint_default_text(ConnectionHintState::Offline);
    CHECK(offline.find("same home network") != std::string::npos);
    CHECK(connection_hint_mentions_guide(ConnectionHintState::Offline));

    const std::string asleep = connection_hint_default_text(ConnectionHintState::Asleep);
    CHECK(asleep.find("asleep") != std::string::npos);
    CHECK(!connection_hint_mentions_guide(ConnectionHintState::Asleep));

    const std::string conn = connection_hint_default_text(ConnectionHintState::ConnectedIdle);
    CHECK(conn.find("Connected") != std::string::npos);
    CHECK(conn.find("TV screen (Hearthlink)") != std::string::npos);
    CHECK(!connection_hint_mentions_guide(ConnectionHintState::ConnectedIdle));

    CHECK(std::string(setup_step1_locale_key(TvMenuVariant::GoogleTvSony)) ==
          "Hearthlink.Setup.Step1.GoogleSony");
    CHECK(std::string(setup_step1_locale_key(TvMenuVariant::OtherAndroidTv)) ==
          "Hearthlink.Setup.Step1.OtherAndroidTv");
    CHECK(std::string(setup_step3_locale_key(TvMenuVariant::GoogleTvSony)) ==
          "Hearthlink.Setup.Step3.GoogleSony");
    CHECK(std::string(setup_step3_locale_key(TvMenuVariant::OtherAndroidTv)) ==
          "Hearthlink.Setup.Step3.OtherAndroidTv");
}

void test_remote_server_jar_cleanup_on_cancel_and_reconnect() {
    using namespace hearthlink;
    namespace fs = std::filesystem;

    // 1. No cleanup runs if no push occurred.
    RemoteTempFileTracker tracker;
    int calls = 0;
    CHECK(!tracker.has_pending());
    CHECK(!tracker.cleanup([&](const std::string &, const std::string &, const std::string &) {
        ++calls;
        return true;
    }));
    CHECK(calls == 0);

    // 2. When a push started and reconnect/shutdown interrupts before handshake, cleanup runs once with exact path.
    std::string got_adb, got_serial, got_path;
    tracker.mark_pushed("adb", "10.0.0.10:5555", "/data/local/tmp/hearthlink-scrcpy-server.jar");
    CHECK(tracker.has_pending());
    CHECK(tracker.cleanup([&](const std::string &adb, const std::string &serial, const std::string &path) {
        ++calls;
        got_adb = adb;
        got_serial = serial;
        got_path = path;
        return true;
    }));
    CHECK(calls == 1);
    CHECK(!tracker.has_pending());
    CHECK(got_adb == "adb");
    CHECK(got_serial == "10.0.0.10:5555");
    CHECK(got_path == "/data/local/tmp/hearthlink-scrcpy-server.jar");

    // 3. Idempotent: repeated cleanup calls do not invoke adb again.
    CHECK(!tracker.cleanup([&](const std::string &, const std::string &, const std::string &) {
        ++calls;
        return true;
    }));
    CHECK(calls == 1);

    // 4. End-to-end process test of remove_remote_file_on_tv() verifying exact adb arguments.
    const fs::path tmp_dir = fs::temp_directory_path() / "hearthlink_rm_test";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    CHECK(fs::create_directories(tmp_dir, ec));
    const fs::path log_file = tmp_dir / "args.txt";
    const std::string log_path_utf8 = path_to_utf8(log_file);
#ifdef _WIN32
    _putenv_s("HEARTHLINK_FAKE_ADB_LOG", log_path_utf8.c_str());
#else
    setenv("HEARTHLINK_FAKE_ADB_LOG", log_path_utf8.c_str(), 1);
#endif
    tracker.mark_pushed(g_self_exe, "10.0.0.10:5555", "/data/local/tmp/hearthlink-scrcpy-server.jar");
    CHECK(tracker.cleanup());
    CHECK(!tracker.has_pending());
#ifdef _WIN32
    _putenv_s("HEARTHLINK_FAKE_ADB_LOG", "");
#else
    unsetenv("HEARTHLINK_FAKE_ADB_LOG");
#endif

    std::ifstream in(log_file);
    std::string recorded;
    std::getline(in, recorded);
    CHECK(recorded == "-s 10.0.0.10:5555 shell rm -f /data/local/tmp/hearthlink-scrcpy-server.jar");

    fs::remove_all(tmp_dir, ec);
}

} // namespace

int main(int argc, char **argv) {
    if (auto fake_log = hearthlink::get_env_utf8("HEARTHLINK_FAKE_ADB_LOG");
        fake_log && !fake_log->empty()) {
        std::ofstream out(hearthlink::path_from_utf8(*fake_log), std::ios::binary);
        for (int i = 1; i < argc; ++i) {
            if (i > 1) {
                out << ' ';
            }
            out << argv[i];
        }
        out << '\n';
        return 0;
    }
    if (argc > 0 && argv[0]) {
        std::error_code ec;
        const auto abs_exe = std::filesystem::absolute(hearthlink::path_from_utf8(argv[0]), ec);
        g_self_exe = ec ? std::string(argv[0]) : hearthlink::path_to_utf8(abs_exe);
    }

    test_sha256_vectors();
    test_adb_devices_parser();
    test_dumpsys_power_and_window();
    test_tv_apps_query_activities_and_am_start();
    test_scrcpy_v5_packet_headers();
    test_scrcpy_v5_2_options_against_upstream_allowlist();
    test_protected_video_tracker_and_black_detection();
    test_reconnect_policy_and_status_slate();
    test_utf8_paths_and_strict_server_pinning();
    test_subscriber_hub_no_uaf_stress();
    test_dock_scheduler();
    test_setup_guide_state_hints();
    test_remote_server_jar_cleanup_on_cancel_and_reconnect();
    test_loopback_scrcpy_v5_silence_15s_and_close();

    if (g_failures > 0) {
        std::fprintf(stderr, "hearthlink_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("hearthlink_tests: all 14 test suites passed.\n");
    return 0;
}
