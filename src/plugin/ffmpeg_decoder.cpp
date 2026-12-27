#include "plugin/ffmpeg_decoder.hpp"

#include "core/frame_analyzer.hpp"
#include "core/scrcpy_protocol.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cstring>

namespace hearthlink {

namespace {

AVCodecID map_video_codec(uint32_t scrcpy_id) {
    switch (scrcpy_id) {
    case scrcpy::kVideoCodecH264:
        return AV_CODEC_ID_H264;
    case scrcpy::kVideoCodecH265:
        return AV_CODEC_ID_HEVC;
    case scrcpy::kVideoCodecAV1:
        return AV_CODEC_ID_AV1;
    case scrcpy::kVideoCodecVP8:
        return AV_CODEC_ID_VP8;
    case scrcpy::kVideoCodecVP9:
        return AV_CODEC_ID_VP9;
    default:
        return AV_CODEC_ID_NONE;
    }
}

AVCodecID map_audio_codec(uint32_t scrcpy_id) {
    switch (scrcpy_id) {
    case scrcpy::kAudioCodecOpus:
        return AV_CODEC_ID_OPUS;
    case scrcpy::kAudioCodecAAC:
        return AV_CODEC_ID_AAC;
    case scrcpy::kAudioCodecFLAC:
        return AV_CODEC_ID_FLAC;
    default:
        return AV_CODEC_ID_NONE;
    }
}

AVHWDeviceType preferred_hw_type() {
#ifdef _WIN32
    return AV_HWDEVICE_TYPE_D3D11VA;
#elif defined(__APPLE__)
    return AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
#else
    return AV_HWDEVICE_TYPE_VAAPI;
#endif
}

const char *hw_type_display_name(AVHWDeviceType t) {
    switch (t) {
    case AV_HWDEVICE_TYPE_D3D11VA:
        return "D3D11VA";
    case AV_HWDEVICE_TYPE_DXVA2:
        return "DXVA2";
    case AV_HWDEVICE_TYPE_VIDEOTOOLBOX:
        return "VideoToolbox";
    case AV_HWDEVICE_TYPE_VAAPI:
        return "VAAPI";
    default:
        return "Hardware";
    }
}

} // namespace

struct FfmpegVideoDecoder::Impl {
    AVCodecContext *ctx = nullptr;
    AVBufferRef *hw_device_ctx = nullptr;
    AVPixelFormat hw_pix_fmt = AV_PIX_FMT_NONE;
    AVPacket *pkt = nullptr;
    AVFrame *frame = nullptr;
    AVFrame *sw_frame = nullptr;

    static enum AVPixelFormat get_hw_format(AVCodecContext *c, const enum AVPixelFormat *pix_fmts) {
        const auto *self = static_cast<const Impl *>(c->opaque);
        // 1. Prefer the configured hardware pixel format if offered.
        for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
            if (*p == self->hw_pix_fmt) {
                return *p;
            }
        }
        // 2. Otherwise pick a software YUV format (prefer NV12 / YUV420P), never another HW format.
        AVPixelFormat first_sw = AV_PIX_FMT_NONE;
        for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
            const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(*p);
            if (!desc || (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) != 0) {
                continue;
            }
            if (*p == AV_PIX_FMT_NV12 || *p == AV_PIX_FMT_YUV420P || *p == AV_PIX_FMT_YUVJ420P) {
                return *p;
            }
            if (first_sw == AV_PIX_FMT_NONE) {
                first_sw = *p;
            }
        }
        return first_sw;
    }
};

FfmpegVideoDecoder::FfmpegVideoDecoder() : impl_(std::make_unique<Impl>()) {}

FfmpegVideoDecoder::~FfmpegVideoDecoder() {
    close();
}

void FfmpegVideoDecoder::close() {
    if (!impl_) {
        return;
    }
    if (impl_->sw_frame) {
        av_frame_free(&impl_->sw_frame);
    }
    if (impl_->frame) {
        av_frame_free(&impl_->frame);
    }
    if (impl_->pkt) {
        av_packet_free(&impl_->pkt);
    }
    if (impl_->ctx) {
        avcodec_free_context(&impl_->ctx);
    }
    if (impl_->hw_device_ctx) {
        av_buffer_unref(&impl_->hw_device_ctx);
    }
    impl_->hw_pix_fmt = AV_PIX_FMT_NONE;
    using_hardware_ = false;
    active_decoder_name_ = "Software";
}

bool FfmpegVideoDecoder::open_internal(uint32_t scrcpy_codec_id, bool try_hardware) {
    close();
    codec_id_ = scrcpy_codec_id;

    const AVCodecID av_id = map_video_codec(scrcpy_codec_id);
    if (av_id == AV_CODEC_ID_NONE) {
        return false;
    }

    const AVCodec *codec = avcodec_find_decoder(av_id);
    if (!codec) {
        return false;
    }

    impl_->ctx = avcodec_alloc_context3(codec);
    if (!impl_->ctx) {
        return false;
    }
    impl_->ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    impl_->ctx->flags2 |= AV_CODEC_FLAG2_FAST;
    impl_->ctx->thread_count = 2;

    if (try_hardware) {
        const AVHWDeviceType hw_type = preferred_hw_type();
        AVPixelFormat found_fmt = AV_PIX_FMT_NONE;
        for (int i = 0;; ++i) {
            const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
            if (!cfg) {
                break;
            }
            if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == hw_type) {
                found_fmt = cfg->pix_fmt;
                break;
            }
        }
        if (found_fmt != AV_PIX_FMT_NONE &&
            av_hwdevice_ctx_create(&impl_->hw_device_ctx, hw_type, nullptr, nullptr, 0) == 0) {
            impl_->hw_pix_fmt = found_fmt;
            impl_->ctx->opaque = impl_.get();
            impl_->ctx->get_format = &Impl::get_hw_format;
            impl_->ctx->hw_device_ctx = av_buffer_ref(impl_->hw_device_ctx);
            using_hardware_ = true;
            active_decoder_name_ = hw_type_display_name(hw_type);
        }
    }

    if (avcodec_open2(impl_->ctx, codec, nullptr) < 0) {
        close();
        return false;
    }

    impl_->pkt = av_packet_alloc();
    impl_->frame = av_frame_alloc();
    impl_->sw_frame = av_frame_alloc();
    if (!impl_->pkt || !impl_->frame || !impl_->sw_frame) {
        close();
        return false;
    }
    return true;
}

bool FfmpegVideoDecoder::open(uint32_t scrcpy_codec_id, bool prefer_hardware) {
    last_config_.clear();
    pending_config_.clear();
    awaiting_keyframe_ = false;
    if (prefer_hardware && open_internal(scrcpy_codec_id, true)) {
        return true;
    }
    return open_internal(scrcpy_codec_id, false);
}

void FfmpegVideoDecoder::push_config(const uint8_t *data, size_t len) {
    if (!data || len == 0) {
        return;
    }
    last_config_.assign(data, data + len);
    pending_config_.assign(data, data + len);
}

bool FfmpegVideoDecoder::fill_packet(const uint8_t *payload, size_t payload_len, uint64_t pts_us,
                                     bool key_frame) {
    if (!impl_->pkt || !payload || payload_len == 0) {
        return false;
    }
    av_packet_unref(impl_->pkt);
    if (av_new_packet(impl_->pkt, static_cast<int>(payload_len)) < 0) {
        return false;
    }
    std::memcpy(impl_->pkt->data, payload, payload_len);
    impl_->pkt->pts = static_cast<int64_t>(pts_us);
    impl_->pkt->dts = static_cast<int64_t>(pts_us);
    if (key_frame) {
        impl_->pkt->flags |= AV_PKT_FLAG_KEY;
    }
    return true;
}

bool FfmpegVideoDecoder::decode_packet(const uint8_t *data, size_t len, uint64_t pts_us, bool key_frame,
                                       const std::function<void(const DecodedVideoFrame &)> &on_frame) {
    if (!impl_->ctx || !data || len == 0) {
        return false;
    }

    // After a mid-stream HW->SW fallback, wait cleanly for a keyframe so software decode starts cleanly.
    if (awaiting_keyframe_) {
        if (!key_frame) {
            return true;
        }
        awaiting_keyframe_ = false;
        if (pending_config_.empty() && !last_config_.empty()) {
            pending_config_ = last_config_;
        }
    }

    auto build_payload = [&](std::vector<uint8_t> &merged, bool force_last_config) -> std::pair<const uint8_t *, size_t> {
        const std::vector<uint8_t> *cfg = nullptr;
        if (!pending_config_.empty()) {
            cfg = &pending_config_;
        } else if (force_last_config && !last_config_.empty()) {
            cfg = &last_config_;
        }
        if (cfg) {
            merged.clear();
            merged.reserve(cfg->size() + len);
            merged.insert(merged.end(), cfg->begin(), cfg->end());
            merged.insert(merged.end(), data, data + len);
            return {merged.data(), merged.size()};
        }
        return {data, len};
    };

    std::vector<uint8_t> merged;
    auto [payload, payload_len] = build_payload(merged, false);
    if (!fill_packet(payload, payload_len, pts_us, key_frame)) {
        return false;
    }
    pending_config_.clear();

    int ret = avcodec_send_packet(impl_->ctx, impl_->pkt);
    if (ret < 0 && using_hardware_) {
        // Hardware decoder rejected stream parameters -> fall back cleanly to software decode.
        if (!open_internal(codec_id_, false)) {
            return false;
        }
        if (!key_frame) {
            // Re-sync on the next keyframe with retained SPS/PPS instead of feeding a broken P-frame.
            awaiting_keyframe_ = true;
            return true;
        }
        // Rebuild packet freshly AFTER open_internal() reallocated impl_->pkt (with retained SPS/PPS).
        auto [fb_payload, fb_len] = build_payload(merged, true);
        if (!fill_packet(fb_payload, fb_len, pts_us, true)) {
            return false;
        }
        ret = avcodec_send_packet(impl_->ctx, impl_->pkt);
    }
    if (ret < 0) {
        return false;
    }

    while (true) {
        ret = avcodec_receive_frame(impl_->ctx, impl_->frame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            return false;
        }

        AVFrame *out_av = impl_->frame;
        if (impl_->hw_pix_fmt != AV_PIX_FMT_NONE && impl_->frame->format == impl_->hw_pix_fmt) {
            av_frame_unref(impl_->sw_frame);
            if (av_hwframe_transfer_data(impl_->sw_frame, impl_->frame, 0) < 0) {
                continue;
            }
            impl_->sw_frame->pts = impl_->frame->pts;
            out_av = impl_->sw_frame;
        }

        DecodedVideoFrame df;
        df.width = static_cast<uint32_t>(out_av->width);
        df.height = static_cast<uint32_t>(out_av->height);
        df.pts_ns = (out_av->pts >= 0) ? static_cast<uint64_t>(out_av->pts) * 1000ULL : pts_us * 1000ULL;

        if (out_av->format == AV_PIX_FMT_NV12) {
            df.format = DecodedPixelFormat::NV12;
            df.data[0] = out_av->data[0];
            df.data[1] = out_av->data[1];
            df.linesize[0] = static_cast<uint32_t>(out_av->linesize[0]);
            df.linesize[1] = static_cast<uint32_t>(out_av->linesize[1]);
        } else if (out_av->format == AV_PIX_FMT_YUV420P || out_av->format == AV_PIX_FMT_YUVJ420P) {
            df.format = DecodedPixelFormat::I420;
            df.data[0] = out_av->data[0];
            df.data[1] = out_av->data[1];
            df.data[2] = out_av->data[2];
            df.linesize[0] = static_cast<uint32_t>(out_av->linesize[0]);
            df.linesize[1] = static_cast<uint32_t>(out_av->linesize[1]);
            df.linesize[2] = static_cast<uint32_t>(out_av->linesize[2]);
        } else {
            continue;
        }

        df.is_black = is_luma_plane_black(df.data[0], df.width, df.height, df.linesize[0]);
        on_frame(df);
    }

    return true;
}

// ---------------------------------------------------------------------------
// Audio Decoder
// ---------------------------------------------------------------------------
struct FfmpegAudioDecoder::Impl {
    AVCodecContext *ctx = nullptr;
    SwrContext *swr = nullptr;
    AVPacket *pkt = nullptr;
    AVFrame *frame = nullptr;
    bool opened = false;
};

FfmpegAudioDecoder::FfmpegAudioDecoder() : impl_(std::make_unique<Impl>()) {}

FfmpegAudioDecoder::~FfmpegAudioDecoder() {
    close();
}

void FfmpegAudioDecoder::close() {
    if (!impl_) {
        return;
    }
    if (impl_->swr) {
        swr_free(&impl_->swr);
    }
    if (impl_->frame) {
        av_frame_free(&impl_->frame);
    }
    if (impl_->pkt) {
        av_packet_free(&impl_->pkt);
    }
    if (impl_->ctx) {
        avcodec_free_context(&impl_->ctx);
    }
    impl_->opened = false;
    is_raw_pcm_ = false;
}

bool FfmpegAudioDecoder::open(uint32_t scrcpy_codec_id) {
    close();
    codec_id_ = scrcpy_codec_id;
    if (scrcpy_codec_id == scrcpy::kAudioCodecRAW) {
        is_raw_pcm_ = true;
        return true;
    }
    const AVCodecID av_id = map_audio_codec(scrcpy_codec_id);
    if (av_id == AV_CODEC_ID_NONE) {
        return false;
    }
    const AVCodec *codec = avcodec_find_decoder(av_id);
    if (!codec) {
        return false;
    }
    impl_->ctx = avcodec_alloc_context3(codec);
    if (!impl_->ctx) {
        return false;
    }
    impl_->ctx->sample_rate = 48000;
    av_channel_layout_default(&impl_->ctx->ch_layout, 2);

    impl_->pkt = av_packet_alloc();
    impl_->frame = av_frame_alloc();
    if (!impl_->pkt || !impl_->frame) {
        close();
        return false;
    }
    return true;
}

bool FfmpegAudioDecoder::push_config(const uint8_t *data, size_t len) {
    if (is_raw_pcm_) {
        return true;
    }
    if (!impl_->ctx || impl_->opened) {
        return impl_->opened;
    }
    if (data && len > 0) {
        impl_->ctx->extradata = static_cast<uint8_t *>(av_mallocz(len + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!impl_->ctx->extradata) {
            return false;
        }
        std::memcpy(impl_->ctx->extradata, data, len);
        impl_->ctx->extradata_size = static_cast<int>(len);
    }
    const AVCodec *codec = avcodec_find_decoder(map_audio_codec(codec_id_));
    if (!codec || avcodec_open2(impl_->ctx, codec, nullptr) < 0) {
        return false;
    }
    impl_->opened = true;
    return true;
}

bool FfmpegAudioDecoder::decode_packet(const uint8_t *data, size_t len, uint64_t pts_us,
                                       const std::function<void(const DecodedAudioFrame &)> &on_audio) {
    if (!data || len == 0) {
        return false;
    }

    if (is_raw_pcm_) {
        const size_t frames = len / 4u;
        if (frames == 0) {
            return true;
        }
        DecodedAudioFrame af;
        af.sample_rate = 48000;
        af.channels = 2;
        af.frames = static_cast<uint32_t>(frames);
        af.pts_ns = pts_us * 1000ULL;
        af.left.resize(frames);
        af.right.resize(frames);
        const auto *samples = reinterpret_cast<const int16_t *>(data);
        for (size_t i = 0; i < frames; ++i) {
            af.left[i] = static_cast<float>(samples[i * 2]) / 32768.0f;
            af.right[i] = static_cast<float>(samples[i * 2 + 1]) / 32768.0f;
        }
        on_audio(af);
        return true;
    }

    if (!impl_->ctx) {
        return false;
    }
    if (!impl_->opened && !push_config(nullptr, 0)) {
        return false;
    }

    av_packet_unref(impl_->pkt);
    if (av_new_packet(impl_->pkt, static_cast<int>(len)) < 0) {
        return false;
    }
    std::memcpy(impl_->pkt->data, data, len);
    impl_->pkt->pts = static_cast<int64_t>(pts_us);

    if (avcodec_send_packet(impl_->ctx, impl_->pkt) < 0) {
        return false;
    }

    while (true) {
        const int ret = avcodec_receive_frame(impl_->ctx, impl_->frame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            return false;
        }

        if (!impl_->swr) {
            AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
            if (swr_alloc_set_opts2(&impl_->swr, &out_layout, AV_SAMPLE_FMT_FLTP, 48000,
                                    &impl_->frame->ch_layout,
                                    static_cast<AVSampleFormat>(impl_->frame->format),
                                    impl_->frame->sample_rate, 0, nullptr) < 0 ||
                swr_init(impl_->swr) < 0) {
                return false;
            }
        }

        const int out_samples = swr_get_out_samples(impl_->swr, impl_->frame->nb_samples);
        if (out_samples <= 0) {
            continue;
        }

        DecodedAudioFrame af;
        af.sample_rate = 48000;
        af.channels = 2;
        af.pts_ns = (impl_->frame->pts >= 0) ? static_cast<uint64_t>(impl_->frame->pts) * 1000ULL
                                             : pts_us * 1000ULL;
        af.left.resize(static_cast<size_t>(out_samples));
        af.right.resize(static_cast<size_t>(out_samples));

        uint8_t *out_ptrs[2] = {
            reinterpret_cast<uint8_t *>(af.left.data()),
            reinterpret_cast<uint8_t *>(af.right.data()),
        };
        const int converted =
            swr_convert(impl_->swr, out_ptrs, out_samples,
                        const_cast<const uint8_t **>(impl_->frame->extended_data),
                        impl_->frame->nb_samples);
        if (converted > 0) {
            af.frames = static_cast<uint32_t>(converted);
            af.left.resize(static_cast<size_t>(converted));
            af.right.resize(static_cast<size_t>(converted));
            on_audio(af);
        }
    }

    return true;
}

} // namespace hearthlink
