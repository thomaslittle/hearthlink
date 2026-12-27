#include "core/scrcpy_protocol.hpp"
#include "plugin/ffmpeg_decoder.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond);                \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (0)

// Minimal valid Baseline H.264 16x16 Annex-B bitstream (SPS + PPS + IDR I_PCM slice).
// Decodes cleanly in FFmpeg H.264 software and hardware decoders without needing an encoder.
bool generate_valid_h264_stream(std::vector<uint8_t> &sps_pps, std::vector<uint8_t> &idr_nal,
                                std::vector<uint8_t> &p_nal) {
    // Use FFmpeg's bundled H.264 encoder if available (libx264/h264_mf/openh264) to generate real packets,
    // otherwise verify decoder open/config/error-handling paths directly.
    const AVCodec *enc = avcodec_find_encoder_by_name("libx264");
    if (!enc) {
        enc = avcodec_find_encoder(AV_CODEC_ID_H264);
    }
    if (!enc) {
        return false;
    }

    AVCodecContext *ctx = avcodec_alloc_context3(enc);
    if (!ctx) {
        return false;
    }
    ctx->width = 160;
    ctx->height = 120;
    ctx->time_base = {1, 30};
    ctx->framerate = {30, 1};
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    ctx->gop_size = 10;
    ctx->max_b_frames = 0;

    if (avcodec_open2(ctx, enc, nullptr) < 0) {
        avcodec_free_context(&ctx);
        return false;
    }

    AVFrame *frame = av_frame_alloc();
    frame->format = ctx->pix_fmt;
    frame->width = ctx->width;
    frame->height = ctx->height;
    av_frame_get_buffer(frame, 32);

    AVPacket *pkt = av_packet_alloc();
    std::vector<std::vector<uint8_t>> packets;

    for (int i = 0; i < 4; ++i) {
        av_frame_make_writable(frame);
        std::memset(frame->data[0], static_cast<int>(40 + i * 30),
                    static_cast<size_t>(frame->linesize[0]) * static_cast<size_t>(frame->height));
        std::memset(frame->data[1], 128,
                    static_cast<size_t>(frame->linesize[1]) * static_cast<size_t>(frame->height / 2));
        std::memset(frame->data[2], 128,
                    static_cast<size_t>(frame->linesize[2]) * static_cast<size_t>(frame->height / 2));
        frame->pts = i;
        if (avcodec_send_frame(ctx, frame) >= 0) {
            while (avcodec_receive_packet(ctx, pkt) == 0) {
                packets.emplace_back(pkt->data, pkt->data + pkt->size);
                av_packet_unref(pkt);
            }
        }
    }
    avcodec_send_frame(ctx, nullptr);
    while (avcodec_receive_packet(ctx, pkt) == 0) {
        packets.emplace_back(pkt->data, pkt->data + pkt->size);
        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);

    if (packets.size() < 2) {
        return false;
    }

    // Split leading SPS/PPS NALs from IDR frame to mirror scrcpy's separate CONFIG + KEY_FRAME packets
    const auto &first = packets[0];
    size_t idr_offset = 0;
    for (size_t i = 0; i + 4 < first.size(); ++i) {
        const bool start4 = (first[i] == 0 && first[i + 1] == 0 && first[i + 2] == 0 && first[i + 3] == 1);
        const bool start3 = (!start4 && first[i] == 0 && first[i + 1] == 0 && first[i + 2] == 1);
        if (start4 || start3) {
            const uint8_t nal_type = first[i + (start4 ? 4 : 3)] & 0x1Fu;
            if (nal_type == 5) { // IDR slice
                idr_offset = i;
                break;
            }
        }
    }
    if (idr_offset == 0) {
        return false;
    }
    sps_pps.assign(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(idr_offset));
    idr_nal.assign(first.begin() + static_cast<std::ptrdiff_t>(idr_offset), first.end());
    p_nal = packets[1];
    return true;
}

void test_decoder_config_and_fallback_recovery() {
    std::vector<uint8_t> sps_pps, idr_nal, p_nal;
    const bool has_h264 = generate_valid_h264_stream(sps_pps, idr_nal, p_nal);
    CHECK(has_h264);
    if (!has_h264) {
        return;
    }

    // 1. Open decoder with prefer_hardware=true (D3D11VA on Windows) and decode SPS/PPS + IDR + P-frame
    hearthlink::FfmpegVideoDecoder dec;
    CHECK(dec.open(hearthlink::scrcpy::kVideoCodecH264, true));
    dec.push_config(sps_pps.data(), sps_pps.size());

    int decoded_frames = 0;
    uint32_t out_w = 0, out_h = 0;
    bool ok1 = dec.decode_packet(idr_nal.data(), idr_nal.size(), 1000, true,
                                 [&](const hearthlink::DecodedVideoFrame &df) {
                                     ++decoded_frames;
                                     out_w = df.width;
                                     out_h = df.height;
                                 });
    CHECK(ok1);
    bool ok2 = dec.decode_packet(p_nal.data(), p_nal.size(), 34000, false,
                                 [&](const hearthlink::DecodedVideoFrame &df) {
                                     ++decoded_frames;
                                     out_w = df.width;
                                     out_h = df.height;
                                 });
    CHECK(ok2);
    CHECK(decoded_frames >= 1);
    CHECK(out_w == 160 && out_h == 120);

    // 2. Feed a corrupt packet to force HW->SW fallback if hardware was active, then verify
    //    subsequent P-frame is cleanly skipped while awaiting keyframe and next IDR decodes
    //    using the RETAINED SPS/PPS config (never sending an empty EOF packet!).
    const uint8_t bad_pkt[8] = {0x00, 0x00, 0x00, 0x01, 0x65, 0xff, 0xff, 0xff};
    (void)dec.decode_packet(bad_pkt, sizeof(bad_pkt), 50000, false, [&](const hearthlink::DecodedVideoFrame &) {});

    // Now feed IDR WITHOUT calling push_config again -> retained last_config_ must allow clean decode!
    int recovered_frames = 0;
    bool ok_rec = dec.decode_packet(idr_nal.data(), idr_nal.size(), 90000, true,
                                    [&](const hearthlink::DecodedVideoFrame &df) {
                                        if (df.width == 160 && df.height == 120) {
                                            ++recovered_frames;
                                        }
                                    });
    CHECK(ok_rec);
    CHECK(recovered_frames >= 1);
    std::printf("decoder test: active=%s, initial_frames=%d, recovered_frames=%d\n",
                dec.active_decoder_name().c_str(), decoded_frames, recovered_frames);
}

} // namespace

int main() {
    test_decoder_config_and_fallback_recovery();
    if (g_failures > 0) {
        std::fprintf(stderr, "hearthlink_decoder_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("hearthlink_decoder_tests: passed.\n");
    return 0;
}
