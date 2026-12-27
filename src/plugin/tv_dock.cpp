#include "plugin/tv_dock.hpp"

#include "core/adb_runner.hpp"
#include "core/scrcpy_protocol.hpp"
#include "core/setup_guide.hpp"
#include "core/utf8_path.hpp"
#include "plugin/setup_dialog.hpp"
#include "plugin/tv_session.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QComboBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <chrono>

namespace hearthlink {

namespace {

QPointer<HearthlinkDockWidget> g_dock_widget;

QString tr_obs(const char *key) {
    const char *raw = obs_module_text(key);
    return QString::fromUtf8(raw ? raw : key);
}

QString hint_text(ConnectionHintState state) {
    return tr_obs(connection_hint_locale_key(state));
}

} // namespace

HearthlinkDockWidget::HearthlinkDockWidget(QWidget *parent) : QWidget(parent) {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(8);

    // 1. Device selector, Refresh, and "How to connect your TV" button
    auto *dev_row = new QHBoxLayout();
    device_combo_ = new QComboBox(this);
    auto *refresh_btn = new QPushButton(tr_obs("Hearthlink.Dock.Refresh"), this);
    dev_row->addWidget(device_combo_, 1);
    dev_row->addWidget(refresh_btn);
    root->addLayout(dev_row);

    auto *help_btn = new QPushButton(tr_obs("Hearthlink.Dock.HowToConnect"), this);
    root->addWidget(help_btn);

    status_label_ = new QLabel(hint_text(ConnectionHintState::NoneFound), this);
    status_label_->setWordWrap(true);
    root->addWidget(status_label_);

    // 2. Remote control buttons
    auto *remote_box = new QGroupBox(tr_obs("Hearthlink.Dock.RemoteGroup"), this);
    auto *remote_layout = new QVBoxLayout(remote_box);

    auto *dpad = new QGridLayout();
    auto make_key_btn = [&](const char *locale_key, int32_t code) {
        auto *btn = new QPushButton(tr_obs(locale_key), remote_box);
        connect(btn, &QPushButton::clicked, this, [this, code]() { send_key(code); });
        return btn;
    };

    dpad->addWidget(make_key_btn("Hearthlink.Dock.KeyUp", scrcpy::keycode::kDpadUp), 0, 1);
    dpad->addWidget(make_key_btn("Hearthlink.Dock.KeyLeft", scrcpy::keycode::kDpadLeft), 1, 0);
    dpad->addWidget(make_key_btn("Hearthlink.Dock.KeyOk", scrcpy::keycode::kDpadCenter), 1, 1);
    dpad->addWidget(make_key_btn("Hearthlink.Dock.KeyRight", scrcpy::keycode::kDpadRight), 1, 2);
    dpad->addWidget(make_key_btn("Hearthlink.Dock.KeyDown", scrcpy::keycode::kDpadDown), 2, 1);
    remote_layout->addLayout(dpad);

    auto *nav_row = new QHBoxLayout();
    nav_row->addWidget(make_key_btn("Hearthlink.Dock.KeyBack", scrcpy::keycode::kBack));
    nav_row->addWidget(make_key_btn("Hearthlink.Dock.KeyHome", scrcpy::keycode::kHome));
    nav_row->addWidget(make_key_btn("Hearthlink.Dock.KeyMenu", scrcpy::keycode::kMenu));
    nav_row->addWidget(make_key_btn("Hearthlink.Dock.KeySettings", scrcpy::keycode::kSettings));
    remote_layout->addLayout(nav_row);

    auto *media_row = new QHBoxLayout();
    media_row->addWidget(make_key_btn("Hearthlink.Dock.KeyPrev", scrcpy::keycode::kMediaPrevious));
    media_row->addWidget(make_key_btn("Hearthlink.Dock.KeyPlayPause", scrcpy::keycode::kMediaPlayPause));
    media_row->addWidget(make_key_btn("Hearthlink.Dock.KeyNext", scrcpy::keycode::kMediaNext));
    remote_layout->addLayout(media_row);

    auto *vol_row = new QHBoxLayout();
    vol_row->addWidget(make_key_btn("Hearthlink.Dock.KeyVolDown", scrcpy::keycode::kVolumeDown));
    vol_row->addWidget(make_key_btn("Hearthlink.Dock.KeyMute", scrcpy::keycode::kVolumeMute));
    vol_row->addWidget(make_key_btn("Hearthlink.Dock.KeyVolUp", scrcpy::keycode::kVolumeUp));
    vol_row->addWidget(make_key_btn("Hearthlink.Dock.KeyPower", scrcpy::keycode::kPower));
    remote_layout->addLayout(vol_row);

    auto *text_row = new QHBoxLayout();
    text_input_ = new QLineEdit(remote_box);
    text_input_->setPlaceholderText(tr_obs("Hearthlink.Dock.TextPlaceholder"));
    auto *send_text_btn = new QPushButton(tr_obs("Hearthlink.Dock.SendText"), remote_box);
    text_row->addWidget(text_input_, 1);
    text_row->addWidget(send_text_btn);
    remote_layout->addLayout(text_row);

    root->addWidget(remote_box);

    // 3. App launcher (LEANBACK_LAUNCHER + LAUNCHER activities launched via `am start`)
    auto *apps_box = new QGroupBox(tr_obs("Hearthlink.Dock.AppsGroup"), this);
    auto *apps_layout = new QHBoxLayout(apps_box);
    apps_combo_ = new QComboBox(apps_box);
    auto *apps_refresh_btn = new QPushButton(tr_obs("Hearthlink.Dock.ListApps"), apps_box);
    auto *apps_launch_btn = new QPushButton(tr_obs("Hearthlink.Dock.LaunchApp"), apps_box);
    apps_layout->addWidget(apps_combo_, 1);
    apps_layout->addWidget(apps_refresh_btn);
    apps_layout->addWidget(apps_launch_btn);
    root->addWidget(apps_box);

    // 4. File push (runs on its own transfer worker so keys/apps stay responsive)
    auto *file_box = new QGroupBox(tr_obs("Hearthlink.Dock.PushGroup"), this);
    auto *file_layout = new QVBoxLayout(file_box);
    auto *push_btn = new QPushButton(tr_obs("Hearthlink.Dock.PushButton"), file_box);
    action_status_label_ = new QLabel("", file_box);
    action_status_label_->setWordWrap(true);
    file_layout->addWidget(push_btn);
    file_layout->addWidget(action_status_label_);
    root->addWidget(file_box);

    root->addStretch(1);

    connect(refresh_btn, &QPushButton::clicked, this, &HearthlinkDockWidget::refresh_devices);
    connect(help_btn, &QPushButton::clicked, this, [this]() { show_setup_guide_dialog(this); });
    connect(device_combo_, &QComboBox::currentIndexChanged, this, [this]() { poll_status(); });
    connect(send_text_btn, &QPushButton::clicked, this, &HearthlinkDockWidget::send_text);
    connect(text_input_, &QLineEdit::returnPressed, this, &HearthlinkDockWidget::send_text);
    connect(apps_refresh_btn, &QPushButton::clicked, this, &HearthlinkDockWidget::refresh_apps);
    connect(apps_launch_btn, &QPushButton::clicked, this, &HearthlinkDockWidget::launch_selected_app);
    connect(push_btn, &QPushButton::clicked, this, &HearthlinkDockWidget::choose_and_push_file);

    status_timer_ = new QTimer(this);
    status_timer_->setInterval(2000);
    connect(status_timer_, &QTimer::timeout, this, &HearthlinkDockWidget::poll_status);
    status_timer_->start();

    refresh_devices();
}

HearthlinkDockWidget::~HearthlinkDockWidget() {
    shutdown_worker();
}

void HearthlinkDockWidget::shutdown_worker() {
    if (status_timer_) {
        status_timer_->stop();
    }
    scheduler_.shutdown();
}

void HearthlinkDockWidget::post_to_ui(std::function<void(HearthlinkDockWidget *)> fn) {
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        return;
    }
    QPointer<HearthlinkDockWidget> weak_self(this);
    QMetaObject::invokeMethod(
        app,
        [weak_self, fn = std::move(fn)]() {
            if (!weak_self.isNull()) {
                fn(weak_self.data());
            }
        },
        Qt::QueuedConnection);
}

std::string HearthlinkDockWidget::selected_serial() const {
    return device_combo_->currentData().toString().toUtf8().toStdString();
}

void HearthlinkDockWidget::refresh_devices() {
    const std::string prev_serial = selected_serial();
    const bool queued = scheduler_.enqueue_control([this, prev_serial](const std::atomic<bool> &cancel) {
        auto adb = locate_adb();
        if (cancel.load()) {
            return;
        }
        if (!adb) {
            post_to_ui([](HearthlinkDockWidget *self) {
                self->adb_missing_ = true;
                self->device_combo_->clear();
                self->status_label_->setText(hint_text(ConnectionHintState::AdbMissing));
            });
            return;
        }
        auto devs = list_adb_devices(*adb, &cancel);
        if (cancel.load()) {
            return;
        }
        post_to_ui([devs = std::move(devs), prev_serial](HearthlinkDockWidget *self) {
            self->adb_missing_ = false;
            self->device_combo_->blockSignals(true);
            self->device_combo_->clear();
            int restore_idx = 0;
            for (int i = 0; i < static_cast<int>(devs.size()); ++i) {
                self->device_combo_->addItem(QString::fromUtf8(devs[i].display_label().c_str()),
                                             QString::fromUtf8(devs[i].serial.c_str()));
                if (devs[i].serial == prev_serial) {
                    restore_idx = i;
                }
            }
            if (self->device_combo_->count() > 0) {
                self->device_combo_->setCurrentIndex(restore_idx);
            }
            self->device_combo_->blockSignals(false);
            self->poll_status();
        });
    });
    if (!queued) {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.Busy"));
    }
}

void HearthlinkDockWidget::poll_status() {
    const std::string serial = selected_serial();
    if (serial.empty()) {
        status_label_->setText(
            hint_text(adb_missing_ ? ConnectionHintState::AdbMissing : ConnectionHintState::NoneFound));
        return;
    }
    if (auto session = TvSessionManager::instance().find(serial)) {
        const auto snap = session->status();
        if (snap.status == TvStatus::Unauthorized) {
            status_label_->setText(hint_text(ConnectionHintState::Unauthorized));
        } else if (snap.status == TvStatus::Asleep) {
            status_label_->setText(hint_text(ConnectionHintState::Asleep));
        } else if (snap.status == TvStatus::Disconnected) {
            status_label_->setText(hint_text(ConnectionHintState::Offline));
        } else {
            status_label_->setText(QString::fromUtf8((snap.headline() + " — " + snap.subline()).c_str()));
        }
        return;
    }
    scheduler_.enqueue_status_poll([this, serial](const std::atomic<bool> &cancel) {
        auto adb = locate_adb();
        if (!adb || cancel.load()) {
            return;
        }
        const auto devs = list_adb_devices(*adb, &cancel);
        if (cancel.load()) {
            return;
        }
        ConnectionHintState hint = ConnectionHintState::Offline;
        for (const auto &d : devs) {
            if (d.serial == serial) {
                if (d.state == AdbDeviceState::Unauthorized) {
                    hint = ConnectionHintState::Unauthorized;
                } else if (d.state == AdbDeviceState::Offline) {
                    hint = ConnectionHintState::Offline;
                } else if (d.state == AdbDeviceState::Device) {
                    const auto pwr = query_tv_power_state(*adb, serial, &cancel);
                    if (cancel.load()) {
                        return;
                    }
                    if (pwr == TvPowerState::Asleep || pwr == TvPowerState::Dozing) {
                        hint = ConnectionHintState::Asleep;
                    } else {
                        hint = ConnectionHintState::ConnectedIdle;
                    }
                }
                break;
            }
        }
        post_to_ui([hint](HearthlinkDockWidget *self) {
            self->status_label_->setText(hint_text(hint));
        });
    });
}

void HearthlinkDockWidget::send_key(int32_t keycode) {
    const std::string serial = selected_serial();
    if (serial.empty()) {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.SelectTvFirst"));
        return;
    }
    const bool queued = scheduler_.enqueue_key(
        [this, serial, keycode](const std::atomic<bool> &cancel) {
            bool ok = false;
            if (auto session = TvSessionManager::instance().find(serial)) {
                ok = session->send_keycode(keycode);
            } else if (auto adb = locate_adb()) {
                ok = send_tv_keyevent_adb(*adb, serial, keycode, &cancel);
            }
            if (cancel.load()) {
                return;
            }
            post_to_ui([ok](HearthlinkDockWidget *self) {
                self->action_status_label_->setText(
                    tr_obs(ok ? "Hearthlink.Dock.KeySent" : "Hearthlink.Dock.KeyFailed"));
            });
        },
        [this]() {
            post_to_ui([](HearthlinkDockWidget *self) {
                self->action_status_label_->setText(tr_obs("Hearthlink.Dock.KeyStale"));
            });
        },
        std::chrono::milliseconds(1000));
    if (!queued) {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.Busy"));
    }
}

void HearthlinkDockWidget::send_text() {
    const std::string serial = selected_serial();
    const std::string text = text_input_->text().toUtf8().toStdString();
    if (serial.empty() || text.empty()) {
        return;
    }
    const bool queued = scheduler_.enqueue_control([this, serial, text](const std::atomic<bool> &cancel) {
        bool ok = false;
        if (auto session = TvSessionManager::instance().find(serial)) {
            ok = session->send_text(text);
        } else if (auto adb = locate_adb()) {
            ok = send_tv_text_adb(*adb, serial, text, &cancel);
        }
        if (cancel.load()) {
            return;
        }
        post_to_ui([ok](HearthlinkDockWidget *self) {
            self->action_status_label_->setText(
                tr_obs(ok ? "Hearthlink.Dock.TextSent" : "Hearthlink.Dock.TextFailed"));
        });
    });
    if (queued) {
        text_input_->clear();
    } else {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.Busy"));
    }
}

void HearthlinkDockWidget::refresh_apps() {
    const std::string serial = selected_serial();
    if (serial.empty()) {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.SelectTvFirst"));
        return;
    }
    const bool queued = scheduler_.enqueue_control([this, serial](const std::atomic<bool> &cancel) {
        auto adb = locate_adb();
        std::vector<TvApp> apps;
        if (adb && !cancel.load()) {
            apps = list_tv_apps(*adb, serial, &cancel);
        }
        if (cancel.load()) {
            return;
        }
        post_to_ui([apps = std::move(apps)](HearthlinkDockWidget *self) mutable {
            self->cached_apps_ = std::move(apps);
            self->apps_combo_->clear();
            for (int i = 0; i < static_cast<int>(self->cached_apps_.size()); ++i) {
                self->apps_combo_->addItem(
                    QString::fromUtf8(self->cached_apps_[i].friendly_name.c_str()), i);
            }
            self->action_status_label_->setText(
                tr_obs("Hearthlink.Dock.AppsFound").arg(self->cached_apps_.size()));
        });
    });
    action_status_label_->setText(
        tr_obs(queued ? "Hearthlink.Dock.LoadingApps" : "Hearthlink.Dock.Busy"));
}

void HearthlinkDockWidget::launch_selected_app() {
    const std::string serial = selected_serial();
    const int idx = apps_combo_->currentData().toInt();
    if (serial.empty() || apps_combo_->count() == 0 || idx < 0 ||
        idx >= static_cast<int>(cached_apps_.size())) {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.ChooseAppFirst"));
        return;
    }
    const TvApp app = cached_apps_[static_cast<size_t>(idx)];
    const bool queued = scheduler_.enqueue_control([this, serial, app](const std::atomic<bool> &cancel) {
        bool ok = false;
        if (auto adb = locate_adb()) {
            ok = launch_tv_app(*adb, serial, app, &cancel);
        }
        if (cancel.load()) {
            return;
        }
        post_to_ui([ok, app](HearthlinkDockWidget *self) {
            self->action_status_label_->setText(
                tr_obs(ok ? "Hearthlink.Dock.LaunchedApp" : "Hearthlink.Dock.LaunchAppFailed")
                    .arg(QString::fromUtf8(app.package_name.c_str())));
        });
    });
    if (queued) {
        action_status_label_->setText(
            tr_obs("Hearthlink.Dock.LaunchingApp")
                .arg(QString::fromUtf8(app.package_name.c_str())));
    } else {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.Busy"));
    }
}

void HearthlinkDockWidget::choose_and_push_file() {
    const std::string serial = selected_serial();
    if (serial.empty()) {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.SelectTvFirst"));
        return;
    }
    const QString file = QFileDialog::getOpenFileName(this, tr_obs("Hearthlink.Dock.PushDialogTitle"));
    if (file.isEmpty()) {
        return;
    }
    const std::string local_path = file.toUtf8().toStdString();
    const std::string safe_name =
        sanitize_remote_filename(path_to_utf8(path_from_utf8(local_path).filename()));
    const std::string remote_path = "/sdcard/Download/" + safe_name;

    const bool queued =
        scheduler_.enqueue_transfer([this, serial, local_path, remote_path](const std::atomic<bool> &cancel) {
            bool ok = false;
            std::string err;
            if (auto adb = locate_adb()) {
                ok = push_file_to_tv(*adb, serial, local_path, remote_path, &err, &cancel);
            } else {
                err = obs_module_text("Hearthlink.Dock.AdbNotFound");
            }
            if (cancel.load()) {
                return;
            }
            post_to_ui([ok, remote_path, err](HearthlinkDockWidget *self) {
                if (ok) {
                    self->action_status_label_->setText(
                        tr_obs("Hearthlink.Dock.PushedFile")
                            .arg(QString::fromUtf8(remote_path.c_str())));
                } else {
                    self->action_status_label_->setText(
                        tr_obs("Hearthlink.Dock.PushFileFailed")
                            .arg(QString::fromUtf8(err.c_str())));
                }
            });
        });
    if (queued) {
        action_status_label_->setText(
            tr_obs("Hearthlink.Dock.PushingFile")
                .arg(QString::fromUtf8(safe_name.c_str())));
    } else {
        action_status_label_->setText(tr_obs("Hearthlink.Dock.Busy"));
    }
}

void register_tv_dock() {
    auto *dock = new HearthlinkDockWidget();
    g_dock_widget = dock;
    obs_frontend_add_dock_by_id("hearthlink_tv_dock", obs_module_text("Hearthlink.DockTitle"), dock);
}

void shutdown_tv_dock() {
    close_setup_guide_dialog();
    if (!g_dock_widget.isNull()) {
        g_dock_widget->shutdown_worker();
    }
}

} // namespace hearthlink
