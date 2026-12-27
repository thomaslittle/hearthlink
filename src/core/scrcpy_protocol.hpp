#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hearthlink {

// Verified against Genymobile/scrcpy v5.2 (Apache-2.0):
//   Options.java, VideoCodec.java, AudioCodec.java, Streamer.java, ControlMessage.java
namespace scrcpy {

constexpr uint32_t kCodecDisabled = 0x00000000u;
constexpr uint32_t kCodecConfigError = 0x00000001u;

constexpr uint32_t kVideoCodecH264 = 0x68323634u; // "h264"
constexpr uint32_t kVideoCodecH265 = 0x68323635u; // "h265"
constexpr uint32_t kVideoCodecAV1 = 0x00617631u;  // "\0av1"
constexpr uint32_t kVideoCodecVP8 = 0x00767038u;  // "\0vp8"
constexpr uint32_t kVideoCodecVP9 = 0x00767039u;  // "\0vp9"

constexpr uint32_t kAudioCodecOpus = 0x6f707573u; // "opus"
constexpr uint32_t kAudioCodecAAC = 0x00616163u;  // "\0aac"
constexpr uint32_t kAudioCodecFLAC = 0x666c6163u; // "flac"
constexpr uint32_t kAudioCodecRAW = 0x00726177u;  // "\0raw"

// scrcpy v5.x Streamer.java packet flags (top 3 bits of 64-bit header field)
constexpr uint64_t kPacketFlagSession = 1ULL << 63;
constexpr uint64_t kPacketFlagConfig = 1ULL << 62;
constexpr uint64_t kPacketFlagKeyFrame = 1ULL << 61;
constexpr uint64_t kPacketPtsMask = (1ULL << 61) - 1ULL;

constexpr size_t kDeviceNameFieldLength = 64;
constexpr size_t kPacketHeaderSize = 12;
constexpr size_t kMaxInjectTextBytes = 300;

enum class VideoCodecChoice {
    H264,
    H265,
};

enum class AudioCodecChoice {
    Opus,
    Aac,
    Raw,
};

enum class AudioCaptureMode {
    // audio_source=playback + audio_dup=true: keeps TV speakers audible (Android 13+, apps may opt out).
    PlaybackDupKeepTvSpeakers,
    // audio_source=output: captures system output and MUTES the TV's own speakers while active.
    OutputMuteTv,
};

enum class PacketKind {
    SessionMeta, // 12-byte inline session/resize header, 0 payload bytes
    CodecConfig, // extradata packet (SPS/PPS or OpusHead), payload_size bytes follow
    MediaFrame,  // encoded frame packet, payload_size bytes follow
};

struct PacketHeader {
    PacketKind kind = PacketKind::MediaFrame;
    uint64_t pts_us = 0;
    bool key_frame = false;
    uint32_t payload_size = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool client_resize = false;
};

struct ServerLaunchOptions {
    std::string server_version = "5.2";
    uint32_t scid = 0x12345678u; // 31-bit non-negative value
    bool video = true;
    bool audio = false; // SAFE DEFAULT: audio OFF unless user opts in
    AudioCaptureMode audio_mode = AudioCaptureMode::PlaybackDupKeepTvSpeakers;
    bool control = true;
    VideoCodecChoice video_codec = VideoCodecChoice::H264;
    AudioCodecChoice audio_codec = AudioCodecChoice::Opus;
    uint32_t max_size = 1920; // 0 = native
    uint32_t max_fps = 60;    // 0 = uncapped
    uint32_t video_bit_rate = 8000000;
};

// Standard Android KeyEvent keycodes used on Android TV / Google TV remotes
namespace keycode {
constexpr int32_t kHome = 3;
constexpr int32_t kBack = 4;
constexpr int32_t kDpadUp = 19;
constexpr int32_t kDpadDown = 20;
constexpr int32_t kDpadLeft = 21;
constexpr int32_t kDpadRight = 22;
constexpr int32_t kDpadCenter = 23;
constexpr int32_t kVolumeUp = 24;
constexpr int32_t kVolumeDown = 25;
constexpr int32_t kPower = 26;
constexpr int32_t kMenu = 82;
constexpr int32_t kMediaPlayPause = 85;
constexpr int32_t kMediaStop = 86;
constexpr int32_t kMediaNext = 87;
constexpr int32_t kMediaPrevious = 88;
constexpr int32_t kVolumeMute = 164;
constexpr int32_t kChannelUp = 166;
constexpr int32_t kChannelDown = 167;
constexpr int32_t kGuide = 172;
constexpr int32_t kSettings = 176;
constexpr int32_t kSleep = 223;
constexpr int32_t kWakeup = 224;
} // namespace keycode

constexpr uint8_t kKeyActionDown = 0;
constexpr uint8_t kKeyActionUp = 1;

constexpr uint8_t kCtrlInjectKeycode = 0;
constexpr uint8_t kCtrlInjectText = 1;
constexpr uint8_t kCtrlSetDisplayPower = 10;

uint32_t read_be32(const uint8_t *buf);
uint64_t read_be64(const uint8_t *buf);
void write_be32(uint8_t *buf, uint32_t v);

PacketHeader parse_packet_header(const uint8_t header[kPacketHeaderSize]);
std::string format_scid(uint32_t scid);

// Builds the verified scrcpy v5.2 `app_process` argument list.
// Guarantees cleanup=true, stay_awake=false, show_touches=false, power_off_on_close=false,
// power_on=false, clipboard_autosync=false, and send_stream_meta=true.
std::vector<std::string> build_server_shell_args(const std::string &remote_jar_path,
                                                 const ServerLaunchOptions &opts);

std::vector<uint8_t> serialize_inject_keycode(uint8_t action, int32_t android_keycode,
                                              int32_t repeat = 0, int32_t meta_state = 0);
std::optional<std::vector<uint8_t>> serialize_inject_text(std::string_view utf8_text);
std::vector<uint8_t> serialize_set_display_power(bool on);

const char *codec_id_name(uint32_t codec_id);

} // namespace scrcpy
} // namespace hearthlink
