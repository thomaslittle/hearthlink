#pragma once

#include <string>
#include <string_view>

namespace hearthlink {

enum class TvMenuVariant {
    GoogleTvSony,
    OtherAndroidTv,
};

enum class ConnectionHintState {
    AdbMissing,
    NoneFound,
    Unauthorized,
    Offline,
    Asleep,
    ConnectedIdle,
};

// Returns the locale key in data/locale/en-US.ini for a given TV connection state.
const char *connection_hint_locale_key(ConnectionHintState state);

// Returns the plain English next-step text for a given TV connection state
// (mirrors data/locale/en-US.ini and is unit-testable without OBS/Qt).
const char *connection_hint_default_text(ConnectionHintState state);

// True when the state warrants pointing the user at the "How to connect your TV" dialog.
bool connection_hint_mentions_guide(ConnectionHintState state);

// Returns the locale key for Step 1 (Developer options path) for the chosen TV menu style.
const char *setup_step1_locale_key(TvMenuVariant variant);

// Returns the locale key for Step 3 (IP address location) for the chosen TV menu style.
const char *setup_step3_locale_key(TvMenuVariant variant);

} // namespace hearthlink
