#include "plugin/tv_session.hpp"
#include "plugin/tv_source.hpp"

#ifdef HEARTHLINK_HAS_QT
#include "plugin/tv_dock.hpp"
#include <obs-frontend-api.h>
#endif

#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("hearthlink", "en-US")

MODULE_EXPORT const char *obs_module_description(void) {
    return "Hearthlink — Android TV / Google TV screen capture and remote control over ADB";
}

#ifdef HEARTHLINK_HAS_QT
namespace {

void on_frontend_event(enum obs_frontend_event event, void *) {
    if (event == OBS_FRONTEND_EVENT_EXIT) {
        hearthlink::shutdown_tv_dock();
        hearthlink::TvSessionManager::instance().shutdown_all();
    }
}

} // namespace
#endif

bool obs_module_load(void) {
    blog(LOG_INFO, "[hearthlink] plugin loaded (version %s)", HEARTHLINK_VERSION);
    hearthlink::register_tv_screen_source();
#ifdef HEARTHLINK_HAS_QT
    obs_frontend_add_event_callback(on_frontend_event, nullptr);
    hearthlink::register_tv_dock();
#endif
    return true;
}

void obs_module_unload(void) {
#ifdef HEARTHLINK_HAS_QT
    hearthlink::shutdown_tv_dock();
#endif
    hearthlink::TvSessionManager::instance().shutdown_all();
    blog(LOG_INFO, "[hearthlink] plugin unloaded");
}
