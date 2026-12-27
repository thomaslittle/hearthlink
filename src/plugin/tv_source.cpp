#include "plugin/tv_source.hpp"

#include "core/adb_runner.hpp"
#include "core/status_slate.hpp"
#include "core/utf8_path.hpp"
#include "plugin/tv_session.hpp"

#ifdef HEARTHLINK_HAS_QT
#include "plugin/setup_dialog.hpp"
#endif

#include <obs-module.h>
#include <util/platform.h>

#include <cstring>
#include <memory>
#include <mutex>
#include <string>

namespace hearthlink {

namespace {

constexpr const char *kPropSerial = "device_serial";
constexpr const char *kPropRefresh = "refresh_devices";
constexpr const char *kPropSetupHelpInfo = "setup_help_info";
constexpr const char *kPropSetupHelpButton = "setup_help_button";
constexpr const char *kPropStatus = "status_info";
constexpr const char *kPropCaptureAudio = "capture_audio";
constexpr const char *kPropAudioMode = "audio_mode";
constexpr const char *kPropVideoCodec = "video_codec";
constexpr const char *kPropMaxRes = "max_resolution";
constexpr const char *kPropMaxFps = "max_fps";
constexpr const char *kPropBitrateMbps = "bitrate_mbps";
constexpr const char *kPropHwDecode = "prefer_hw_decode";
constexpr const char *kPropShowStatusCard = "show_status_card";
constexpr const char *kPropAdbPath = "adb_path";
constexpr const char *kPropServerPath = "scrcpy_server_path";

std::string get_plugin_data_dir() {
    char *p = obs_module_file("manifest.json");
    if (!p) {
        return {};
    }
    std::string dir = path_to_utf8(path_from_utf8(p).parent_path());
    bfree(p);
    return dir;
}

class TvScreenSource {
public:
    TvScreenSource(obs_data_t *settings, obs_source_t *source) : source_(source) {
        plugin_data_dir_ = get_plugin_data_dir();
        update(settings);
    }

    ~TvScreenSource() {
        detach_session();
    }

    void update(obs_data_t *settings) {
        TvSessionConfig cfg;
        cfg.serial = obs_data_get_string(settings, kPropSerial);
        cfg.capture_audio = obs_data_get_bool(settings, kPropCaptureAudio);
        const char *amode = obs_data_get_string(settings, kPropAudioMode);
        cfg.audio_mode = (amode && std::strcmp(amode, "output") == 0)
                             ? scrcpy::AudioCaptureMode::OutputMuteTv
                             : scrcpy::AudioCaptureMode::PlaybackDupKeepTvSpeakers;
        const char *codec = obs_data_get_string(settings, kPropVideoCodec);
        cfg.video_codec = (codec && std::strcmp(codec, "h265") == 0) ? scrcpy::VideoCodecChoice::H265
                                                                     : scrcpy::VideoCodecChoice::H264;
        cfg.max_size = static_cast<uint32_t>(obs_data_get_int(settings, kPropMaxRes));
        cfg.max_fps = static_cast<uint32_t>(obs_data_get_int(settings, kPropMaxFps));
        cfg.bitrate_mbps = static_cast<uint32_t>(obs_data_get_int(settings, kPropBitrateMbps));
        cfg.prefer_hardware_decode = obs_data_get_bool(settings, kPropHwDecode);
        cfg.custom_adb_path = obs_data_get_string(settings, kPropAdbPath);
        cfg.custom_server_path = obs_data_get_string(settings, kPropServerPath);
        cfg.plugin_data_dir = plugin_data_dir_;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            show_status_card_ = obs_data_get_bool(settings, kPropShowStatusCard);
            capture_audio_ = cfg.capture_audio;
            custom_adb_path_ = cfg.custom_adb_path;
        }

        if (cfg.serial.empty()) {
            detach_session();
            TvStatusSnapshot snap;
            snap.status = TvStatus::NoDevice;
            on_status(snap);
            return;
        }

        if (session_ && current_serial_ == cfg.serial) {
            session_->update_subscriber(sub_id_, cfg, cfg.capture_audio);
            return;
        }

        detach_session();
        current_serial_ = cfg.serial;
        session_ = TvSessionManager::instance().get_or_create(cfg.serial);

        TvSubscriberCallbacks cbs;
        cbs.wants_audio = cfg.capture_audio;
        cbs.on_video = [this](const DecodedVideoFrame &df) { on_video(df); };
        cbs.on_audio = [this](const DecodedAudioFrame &af) { on_audio(af); };
        cbs.on_status = [this](const TvStatusSnapshot &snap) { on_status(snap); };
        sub_id_ = session_->add_subscriber(cfg, std::move(cbs));
    }

    TvStatusSnapshot current_status() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return last_status_;
    }

    std::string current_serial() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return current_serial_;
    }

    std::string custom_adb_path() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return custom_adb_path_;
    }

private:
    void detach_session() {
        if (session_ && sub_id_ != 0) {
            // Guaranteed to wait until any in-flight callback for this source finishes.
            session_->remove_subscriber(sub_id_);
        }
        session_.reset();
        sub_id_ = 0;
        current_serial_.clear();
    }

    void on_video(const DecodedVideoFrame &df) {
        obs_source_frame obs_frame{};
        obs_frame.width = df.width;
        obs_frame.height = df.height;
        obs_frame.timestamp = os_gettime_ns();
        obs_frame.format =
            (df.format == DecodedPixelFormat::NV12) ? VIDEO_FORMAT_NV12 : VIDEO_FORMAT_I420;
        obs_frame.data[0] = df.data[0];
        obs_frame.data[1] = df.data[1];
        obs_frame.data[2] = df.data[2];
        obs_frame.linesize[0] = df.linesize[0];
        obs_frame.linesize[1] = df.linesize[1];
        obs_frame.linesize[2] = df.linesize[2];
        video_format_get_parameters(VIDEO_CS_709, VIDEO_RANGE_PARTIAL, obs_frame.color_matrix,
                                    obs_frame.color_range_min, obs_frame.color_range_max);
        obs_source_output_video(source_, &obs_frame);
    }

    void on_audio(const DecodedAudioFrame &af) {
        bool enabled = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            enabled = capture_audio_;
        }
        if (!enabled || af.frames == 0 || af.left.size() < af.frames || af.right.size() < af.frames) {
            return;
        }
        obs_source_audio obs_audio{};
        obs_audio.data[0] = reinterpret_cast<const uint8_t *>(af.left.data());
        obs_audio.data[1] = reinterpret_cast<const uint8_t *>(af.right.data());
        obs_audio.frames = af.frames;
        obs_audio.speakers = SPEAKERS_STEREO;
        obs_audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
        obs_audio.samples_per_sec = af.sample_rate;
        obs_audio.timestamp = os_gettime_ns();
        obs_source_output_audio(source_, &obs_audio);
    }

    void on_status(const TvStatusSnapshot &snap) {
        bool show_card = true;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_status_ = snap;
            show_card = show_status_card_;
        }

        if (snap.status == TvStatus::Live) {
            return;
        }

        if (!show_card) {
            obs_source_output_video(source_, nullptr);
            return;
        }

        const auto slate = render_status_slate(snap, 1280, 720);
        obs_source_frame obs_frame{};
        obs_frame.width = slate.width;
        obs_frame.height = slate.height;
        obs_frame.timestamp = os_gettime_ns();
        obs_frame.format = VIDEO_FORMAT_BGRA;
        obs_frame.data[0] = const_cast<uint8_t *>(slate.pixels.data());
        obs_frame.linesize[0] = slate.width * 4u;
        obs_source_output_video(source_, &obs_frame);
    }

    obs_source_t *source_ = nullptr;
    std::string plugin_data_dir_;
    std::string current_serial_;
    std::shared_ptr<TvSession> session_;
    uint64_t sub_id_ = 0;

    mutable std::mutex mutex_;
    TvStatusSnapshot last_status_;
    std::string custom_adb_path_;
    bool show_status_card_ = true;
    bool capture_audio_ = false;
};

void populate_device_list(obs_property_t *list, const std::string &custom_adb,
                          const std::string &current_serial) {
    obs_property_list_clear(list);
    obs_property_list_add_string(list, obs_module_text("Hearthlink.Prop.DeviceNone"), "");

    bool found_current = current_serial.empty();
    if (auto adb = locate_adb(custom_adb)) {
        const auto devices = list_adb_devices(*adb);
        for (const auto &d : devices) {
            obs_property_list_add_string(list, d.display_label().c_str(), d.serial.c_str());
            if (d.serial == current_serial) {
                found_current = true;
            }
        }
    }

    if (!found_current) {
        const std::string missing_label = current_serial + " — disconnected";
        obs_property_list_add_string(list, missing_label.c_str(), current_serial.c_str());
    }
}

bool on_refresh_clicked(obs_properties_t *props, obs_property_t *, void *data) {
    auto *src = static_cast<TvScreenSource *>(data);
    obs_property_t *dev_list = obs_properties_get(props, kPropSerial);
    obs_property_t *status_prop = obs_properties_get(props, kPropStatus);

    if (dev_list) {
        populate_device_list(dev_list, src ? src->custom_adb_path() : std::string{},
                             src ? src->current_serial() : std::string{});
    }
    if (status_prop && src) {
        const auto snap = src->current_status();
        const std::string desc = snap.headline() + " — " + snap.subline();
        obs_property_set_description(status_prop, desc.c_str());
    }
    return true;
}

#ifdef HEARTHLINK_HAS_QT
bool on_setup_help_clicked(obs_properties_t *, obs_property_t *, void *) {
    show_setup_guide_dialog(nullptr);
    return false;
}
#endif

const char *tv_source_get_name(void *) {
    return obs_module_text("Hearthlink.SourceName");
}

void *tv_source_create(obs_data_t *settings, obs_source_t *source) {
    return new TvScreenSource(settings, source);
}

void tv_source_destroy(void *data) {
    delete static_cast<TvScreenSource *>(data);
}

void tv_source_update(void *data, obs_data_t *settings) {
    static_cast<TvScreenSource *>(data)->update(settings);
}

void tv_source_defaults(obs_data_t *settings) {
    obs_data_set_default_string(settings, kPropSerial, "");
    // Non-surprising default: TV audio is OFF unless the user explicitly enables it.
    obs_data_set_default_bool(settings, kPropCaptureAudio, false);
    obs_data_set_default_string(settings, kPropAudioMode, "playback_dup");
    obs_data_set_default_string(settings, kPropVideoCodec, "h264");
    obs_data_set_default_int(settings, kPropMaxRes, 1920);
    obs_data_set_default_int(settings, kPropMaxFps, 60);
    obs_data_set_default_int(settings, kPropBitrateMbps, 8);
    obs_data_set_default_bool(settings, kPropHwDecode, true);
    obs_data_set_default_bool(settings, kPropShowStatusCard, true);
    obs_data_set_default_string(settings, kPropAdbPath, "");
    obs_data_set_default_string(settings, kPropServerPath, "");
}

obs_properties_t *tv_source_properties(void *data) {
    auto *src = static_cast<TvScreenSource *>(data);
    obs_properties_t *props = obs_properties_create();

    obs_property_t *dev_list = obs_properties_add_list(
        props, kPropSerial, obs_module_text("Hearthlink.Prop.Device"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING);
    populate_device_list(dev_list, src ? src->custom_adb_path() : std::string{},
                         src ? src->current_serial() : std::string{});

    obs_properties_add_button2(props, kPropRefresh, obs_module_text("Hearthlink.Prop.RefreshDevices"),
                               on_refresh_clicked, src);

#ifdef HEARTHLINK_HAS_QT
    obs_properties_add_text(props, kPropSetupHelpInfo, obs_module_text("Hearthlink.Prop.SetupHelpInfo"),
                            OBS_TEXT_INFO);
    obs_properties_add_button2(props, kPropSetupHelpButton,
                               obs_module_text("Hearthlink.Prop.SetupHelpButton"),
                               on_setup_help_clicked, nullptr);
#endif

    std::string status_line = obs_module_text("Hearthlink.Prop.StatusIdle");
    if (src) {
        const auto snap = src->current_status();
        status_line = snap.headline() + " — " + snap.subline();
    }
    obs_properties_add_text(props, kPropStatus, status_line.c_str(), OBS_TEXT_INFO);

    obs_properties_add_bool(props, kPropCaptureAudio, obs_module_text("Hearthlink.Prop.CaptureAudio"));

    obs_property_t *audio_mode = obs_properties_add_list(
        props, kPropAudioMode, obs_module_text("Hearthlink.Prop.AudioMode"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(audio_mode, obs_module_text("Hearthlink.Prop.AudioModePlaybackDup"),
                                 "playback_dup");
    obs_property_list_add_string(audio_mode, obs_module_text("Hearthlink.Prop.AudioModeOutput"),
                                 "output");

    obs_property_t *codec_list = obs_properties_add_list(
        props, kPropVideoCodec, obs_module_text("Hearthlink.Prop.VideoCodec"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(codec_list, obs_module_text("Hearthlink.Prop.VideoCodecH264"), "h264");
    obs_property_list_add_string(codec_list, obs_module_text("Hearthlink.Prop.VideoCodecH265"), "h265");

    obs_property_t *res_list = obs_properties_add_list(
        props, kPropMaxRes, obs_module_text("Hearthlink.Prop.MaxResolution"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(res_list, obs_module_text("Hearthlink.Prop.MaxRes1080p"), 1920);
    obs_property_list_add_int(res_list, obs_module_text("Hearthlink.Prop.MaxRes720p"), 1280);
    obs_property_list_add_int(res_list, obs_module_text("Hearthlink.Prop.MaxResNative"), 0);

    obs_property_t *fps_list = obs_properties_add_list(
        props, kPropMaxFps, obs_module_text("Hearthlink.Prop.MaxFps"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(fps_list, obs_module_text("Hearthlink.Prop.MaxFps60"), 60);
    obs_property_list_add_int(fps_list, obs_module_text("Hearthlink.Prop.MaxFps30"), 30);

    obs_properties_add_int_slider(props, kPropBitrateMbps, obs_module_text("Hearthlink.Prop.BitrateMbps"),
                                  2, 24, 1);
    obs_properties_add_bool(props, kPropHwDecode, obs_module_text("Hearthlink.Prop.HardwareDecode"));
    obs_properties_add_bool(props, kPropShowStatusCard, obs_module_text("Hearthlink.Prop.ShowStatusCard"));

    obs_properties_add_path(props, kPropAdbPath, obs_module_text("Hearthlink.Prop.AdbPath"),
                            OBS_PATH_FILE, nullptr, nullptr);
    obs_properties_add_path(props, kPropServerPath, obs_module_text("Hearthlink.Prop.ScrcpyServerPath"),
                            OBS_PATH_FILE, nullptr, nullptr);

    return props;
}

} // namespace

void register_tv_screen_source() {
    obs_source_info info{};
    info.id = "hearthlink_tv_screen";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_ASYNC_VIDEO | OBS_SOURCE_AUDIO;
    info.get_name = tv_source_get_name;
    info.create = tv_source_create;
    info.destroy = tv_source_destroy;
    info.update = tv_source_update;
    info.get_defaults = tv_source_defaults;
    info.get_properties = tv_source_properties;
    obs_register_source(&info);
}

} // namespace hearthlink
