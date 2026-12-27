#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hearthlink {

enum class DecodedPixelFormat {
    NV12,
    I420,
};

struct DecodedVideoFrame {
    DecodedPixelFormat format = DecodedPixelFormat::NV12;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t pts_ns = 0;
    uint8_t *data[3]{nullptr, nullptr, nullptr};
    uint32_t linesize[3]{0, 0, 0};
    bool is_black = false;
};

struct DecodedAudioFrame {
    uint32_t sample_rate = 48000;
    uint32_t channels = 2;
    uint32_t frames = 0;
    uint64_t pts_ns = 0;
    std::vector<float> left;
    std::vector<float> right;
};

class FfmpegVideoDecoder {
public:
    FfmpegVideoDecoder();
    ~FfmpegVideoDecoder();

    FfmpegVideoDecoder(const FfmpegVideoDecoder &) = delete;
    FfmpegVideoDecoder &operator=(const FfmpegVideoDecoder &) = delete;

    bool open(uint32_t scrcpy_codec_id, bool prefer_hardware);
    void close();

    // Stores codec config (SPS/PPS/VPS) both for immediate prepend and retained for mid-stream fallback.
    void push_config(const uint8_t *data, size_t len);

    bool decode_packet(const uint8_t *data, size_t len, uint64_t pts_us, bool key_frame,
                       const std::function<void(const DecodedVideoFrame &)> &on_frame);

    std::string active_decoder_name() const { return active_decoder_name_; }
    bool using_hardware() const { return using_hardware_; }

private:
    bool open_internal(uint32_t scrcpy_codec_id, bool try_hardware);
    bool fill_packet(const uint8_t *payload, size_t payload_len, uint64_t pts_us, bool key_frame);

    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint32_t codec_id_ = 0;
    bool using_hardware_ = false;
    bool awaiting_keyframe_ = false;
    std::string active_decoder_name_ = "Software";
    std::vector<uint8_t> last_config_;    // Retained for mid-stream HW->SW fallback
    std::vector<uint8_t> pending_config_; // Consumed on next frame
};

class FfmpegAudioDecoder {
public:
    FfmpegAudioDecoder();
    ~FfmpegAudioDecoder();

    FfmpegAudioDecoder(const FfmpegAudioDecoder &) = delete;
    FfmpegAudioDecoder &operator=(const FfmpegAudioDecoder &) = delete;

    bool open(uint32_t scrcpy_codec_id);
    void close();

    bool push_config(const uint8_t *data, size_t len);
    bool decode_packet(const uint8_t *data, size_t len, uint64_t pts_us,
                       const std::function<void(const DecodedAudioFrame &)> &on_audio);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint32_t codec_id_ = 0;
    bool is_raw_pcm_ = false;
};

} // namespace hearthlink
