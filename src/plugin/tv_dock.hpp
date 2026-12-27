#pragma once

#include "core/adb_parser.hpp"
#include "core/dock_scheduler.hpp"

#include <QWidget>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QTimer;

namespace hearthlink {

class HearthlinkDockWidget : public QWidget {
    Q_OBJECT

public:
    explicit HearthlinkDockWidget(QWidget *parent = nullptr);
    ~HearthlinkDockWidget() override;

    // Cancels any running adb children (control and file transfer) and joins both workers cleanly.
    void shutdown_worker();

private:
    std::string selected_serial() const;
    void post_to_ui(std::function<void(HearthlinkDockWidget *)> fn);

    void refresh_devices();
    void poll_status();
    void send_key(int32_t keycode);
    void send_text();
    void refresh_apps();
    void launch_selected_app();
    void choose_and_push_file();

    QComboBox *device_combo_ = nullptr;
    QLabel *status_label_ = nullptr;
    QLineEdit *text_input_ = nullptr;
    QComboBox *apps_combo_ = nullptr;
    QLabel *action_status_label_ = nullptr;
    QTimer *status_timer_ = nullptr;
    bool adb_missing_ = false;

    std::vector<TvApp> cached_apps_;
    DockTaskScheduler scheduler_;
};

void register_tv_dock();
void shutdown_tv_dock();

} // namespace hearthlink
