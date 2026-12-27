#include "core/scrcpy_protocol.hpp"

#include <cstdio>

namespace hearthlink::scrcpy {

uint32_t read_be32(const uint8_t *buf) {
    return (static_cast<uint32_t>(buf[0]) << 24) | (static_cast<uint32_t>(buf[1]) << 16) |
           (static_cast<uint32_t>(buf[2]) << 8) | static_cast<uint32_t>(buf[3]);
}

uint64_t read_be64(const uint8_t *buf) {
    return (static_cast<uint64_t>(read_be32(buf)) << 32) | static_cast<uint64_t>(read_be32(buf + 4));
}

void write_be32(uint8_t *buf, uint32_t v) {
    buf[0] = static_cast<uint8_t>((v >> 24) & 0xffu);
    buf[1] = static_cast<uint8_t>((v >> 16) & 0xffu);
    buf[2] = static_cast<uint8_t>((v >> 8) & 0xffu);
    buf[3] = static_cast<uint8_t>(v & 0xffu);
}

PacketHeader parse_packet_header(const uint8_t header[kPacketHeaderSize]) {
    PacketHeader out;
    const uint64_t pts_and_flags = read_be64(header);
    const uint32_t last_word = read_be32(header + 8);

    if ((pts_and_flags & kPacketFlagSession) != 0) {
        out.kind = PacketKind::SessionMeta;
        const uint32_t flags = read_be32(header);
        out.client_resize = (flags & 1u) != 0;
        out.width = read_be32(header + 4);
        out.height = last_word;
        out.payload_size = 0;
        return out;
    }

    if ((pts_and_flags & kPacketFlagConfig) != 0) {
        out.kind = PacketKind::CodecConfig;
        out.pts_us = 0;
        out.payload_size = last_word;
        return out;
    }

    out.kind = PacketKind::MediaFrame;
    out.key_frame = (pts_and_flags & kPacketFlagKeyFrame) != 0;
    out.pts_us = pts_and_flags & kPacketPtsMask;
    out.payload_size = last_word;
    return out;
}

std::string format_scid(uint32_t scid) {
    const uint32_t masked = scid & 0x7fffffffu;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08x", masked);
    return std::string(buf);
}

std::vector<std::string> build_server_shell_args(const std::string &remote_jar_path,
                                                 const ServerLaunchOptions &opts) {
    std::vector<std::string> args;
    args.push_back("CLASSPATH=" + remote_jar_path);
    args.push_back("app_process");
    args.push_back("/");
    args.push_back("com.genymobile.scrcpy.Server");
    args.push_back(opts.server_version);
    args.push_back("scid=" + format_scid(opts.scid));
    args.push_back("log_level=info");
    args.push_back("tunnel_forward=true");
    args.push_back("send_dummy_byte=true");
    args.push_back("send_device_meta=true");
    args.push_back("send_stream_meta=true");
    args.push_back("send_frame_meta=true");

    // Non-destructive TV guarantees: never alter TV screen, sleep, touches, clipboard, or leave files behind.
    args.push_back("cleanup=true");
    args.push_back("stay_awake=false");
    args.push_back("show_touches=false");
    args.push_back("power_off_on_close=false");
    args.push_back("power_on=false");
    args.push_back("clipboard_autosync=false");

    args.push_back(opts.video ? "video=true" : "video=false");
    args.push_back(opts.audio ? "audio=true" : "audio=false");
    args.push_back(opts.control ? "control=true" : "control=false");

    if (opts.video) {
        args.push_back(opts.video_codec == VideoCodecChoice::H265 ? "video_codec=h265" : "video_codec=h264");
        if (opts.max_size > 0) {
            args.push_back("max_size=" + std::to_string(opts.max_size));
        }
        if (opts.max_fps > 0) {
            args.push_back("max_fps=" + std::to_string(opts.max_fps));
        }
        if (opts.video_bit_rate > 0) {
            args.push_back("video_bit_rate=" + std::to_string(opts.video_bit_rate));
        }
    }

    if (opts.audio) {
        if (opts.audio_mode == AudioCaptureMode::PlaybackDupKeepTvSpeakers) {
            args.push_back("audio_source=playback");
            args.push_back("audio_dup=true");
        } else {
            args.push_back("audio_source=output");
        }
        switch (opts.audio_codec) {
        case AudioCodecChoice::Opus:
            args.push_back("audio_codec=opus");
            break;
        case AudioCodecChoice::Aac:
            args.push_back("audio_codec=aac");
            break;
        case AudioCodecChoice::Raw:
            args.push_back("audio_codec=raw");
            break;
        }
    }

    return args;
}

std::vector<uint8_t> serialize_inject_keycode(uint8_t action, int32_t android_keycode,
                                              int32_t repeat, int32_t meta_state) {
    std::vector<uint8_t> msg(14, 0);
    msg[0] = kCtrlInjectKeycode;
    msg[1] = action;
    write_be32(msg.data() + 2, static_cast<uint32_t>(android_keycode));
    write_be32(msg.data() + 6, static_cast<uint32_t>(repeat));
    write_be32(msg.data() + 10, static_cast<uint32_t>(meta_state));
    return msg;
}

std::optional<std::vector<uint8_t>> serialize_inject_text(std::string_view utf8_text) {
    if (utf8_text.empty() || utf8_text.size() > kMaxInjectTextBytes) {
        return std::nullopt;
    }
    std::vector<uint8_t> msg(5 + utf8_text.size(), 0);
    msg[0] = kCtrlInjectText;
    write_be32(msg.data() + 1, static_cast<uint32_t>(utf8_text.size()));
    for (size_t i = 0; i < utf8_text.size(); ++i) {
        msg[5 + i] = static_cast<uint8_t>(utf8_text[i]);
    }
    return msg;
}

std::vector<uint8_t> serialize_set_display_power(bool on) {
    return {kCtrlSetDisplayPower, static_cast<uint8_t>(on ? 1 : 0)};
}

const char *codec_id_name(uint32_t codec_id) {
    switch (codec_id) {
    case kCodecDisabled:
        return "disabled";
    case kCodecConfigError:
        return "config-error";
    case kVideoCodecH264:
        return "h264";
    case kVideoCodecH265:
        return "h265";
    case kVideoCodecAV1:
        return "av1";
    case kVideoCodecVP8:
        return "vp8";
    case kVideoCodecVP9:
        return "vp9";
    case kAudioCodecOpus:
        return "opus";
    case kAudioCodecAAC:
        return "aac";
    case kAudioCodecFLAC:
        return "flac";
    case kAudioCodecRAW:
        return "raw";
    default:
        return "unknown";
    }
}

} // namespace hearthlink::scrcpy
