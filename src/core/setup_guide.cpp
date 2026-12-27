#include "core/setup_guide.hpp"

namespace hearthlink {

const char *connection_hint_locale_key(ConnectionHintState state) {
    switch (state) {
    case ConnectionHintState::AdbMissing:
        return "Hearthlink.Hint.AdbMissing";
    case ConnectionHintState::NoneFound:
        return "Hearthlink.Hint.NoneFound";
    case ConnectionHintState::Unauthorized:
        return "Hearthlink.Hint.Unauthorized";
    case ConnectionHintState::Offline:
        return "Hearthlink.Hint.Offline";
    case ConnectionHintState::Asleep:
        return "Hearthlink.Hint.Asleep";
    case ConnectionHintState::ConnectedIdle:
        return "Hearthlink.Hint.ConnectedIdle";
    }
    return "Hearthlink.Hint.NoneFound";
}

const char *connection_hint_default_text(ConnectionHintState state) {
    switch (state) {
    case ConnectionHintState::AdbMissing:
        return "adb is not installed yet. Install Android SDK Platform-Tools, then click \"How to connect your TV\".";
    case ConnectionHintState::NoneFound:
        return "No TV found over adb. Turn on debugging on your TV and connect it, or click \"How to connect your TV\".";
    case ConnectionHintState::Unauthorized:
        return "Not allowed yet — accept \"Allow USB debugging?\" on the TV screen, or click \"How to connect your TV\".";
    case ConnectionHintState::Offline:
        return "TV is offline — check that TV and PC are on the same home network, or click \"How to connect your TV\".";
    case ConnectionHintState::Asleep:
        return "TV is asleep — wake it with your remote or the Power button below.";
    case ConnectionHintState::ConnectedIdle:
        return "Connected over adb. Add a \"TV screen (Hearthlink)\" source to show it in OBS.";
    }
    return "No TV found over adb. Turn on debugging on your TV and connect it, or click \"How to connect your TV\".";
}

bool connection_hint_mentions_guide(ConnectionHintState state) {
    switch (state) {
    case ConnectionHintState::AdbMissing:
    case ConnectionHintState::NoneFound:
    case ConnectionHintState::Unauthorized:
    case ConnectionHintState::Offline:
        return true;
    case ConnectionHintState::Asleep:
    case ConnectionHintState::ConnectedIdle:
        return false;
    }
    return false;
}

const char *setup_step1_locale_key(TvMenuVariant variant) {
    return (variant == TvMenuVariant::GoogleTvSony) ? "Hearthlink.Setup.Step1.GoogleSony"
                                                    : "Hearthlink.Setup.Step1.OtherAndroidTv";
}

const char *setup_step3_locale_key(TvMenuVariant variant) {
    return (variant == TvMenuVariant::GoogleTvSony) ? "Hearthlink.Setup.Step3.GoogleSony"
                                                    : "Hearthlink.Setup.Step3.OtherAndroidTv";
}

} // namespace hearthlink
