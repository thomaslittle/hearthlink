#pragma once

#include "core/setup_guide.hpp"

#include <QDialog>

class QRadioButton;
class QTextBrowser;

namespace hearthlink {

class SetupGuideDialog : public QDialog {
    Q_OBJECT

public:
    explicit SetupGuideDialog(QWidget *parent = nullptr);

private:
    void render_guide(TvMenuVariant variant);

    QRadioButton *google_sony_radio_ = nullptr;
    QRadioButton *other_tv_radio_ = nullptr;
    QTextBrowser *guide_browser_ = nullptr;
};

// Opens (or raises) the non-modal "How to connect your TV" dialog on the Qt UI thread.
// Never called automatically; only invoked when the user clicks the button.
void show_setup_guide_dialog(QWidget *parent = nullptr);
void close_setup_guide_dialog();

} // namespace hearthlink
