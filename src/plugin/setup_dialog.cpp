#include "plugin/setup_dialog.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace hearthlink {

namespace {

QPointer<SetupGuideDialog> g_setup_dialog;

QString tr_obs(const char *key) {
    const char *raw = obs_module_text(key);
    return QString::fromUtf8(raw ? raw : key);
}

// Formats inline `code` segments in locale text into safe HTML <code> tags.
// Keeps placeholder tokens like `<tv-ip>` and `<pair-port>` intact by using a non-breaking
// hyphen inside angle-bracket placeholders while leaving real command words pure ASCII.
QString format_inline_code_html(const QString &plain) {
    QString out;
    out.reserve(plain.size() + 64);
    bool in_code = false;
    bool in_placeholder = false;
    for (int i = 0; i < plain.size(); ++i) {
        const QChar ch = plain[i];
        if (ch == QChar('`')) {
            out += in_code ? "</code>" : "<code>";
            in_code = !in_code;
            in_placeholder = false;
        } else if (ch == QChar('<')) {
            if (in_code) {
                in_placeholder = true;
            }
            out += "&lt;";
        } else if (ch == QChar('>')) {
            in_placeholder = false;
            out += "&gt;";
        } else if (ch == QChar('&')) {
            out += "&amp;";
        } else if (ch == QChar('"')) {
            out += "&quot;";
        } else if (ch == QChar('-') && in_code && in_placeholder) {
            out += "&#8209;";
        } else {
            out += ch;
        }
    }
    if (in_code) {
        out += "</code>";
    }
    return out;
}

} // namespace

SetupGuideDialog::SetupGuideDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr_obs("Hearthlink.Setup.Title"));
    setSizeGripEnabled(true);
    setMinimumSize(480, 500);
    resize(640, 680);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);

    // 1. Safety warning — always visible at the top (native QGroupBox respects OBS light & dark themes)
    auto *safety_box = new QGroupBox(tr_obs("Hearthlink.Setup.SafetyHeading"), this);
    auto *safety_layout = new QVBoxLayout(safety_box);
    auto *safety_label = new QLabel(tr_obs("Hearthlink.Setup.SafetyBody"), safety_box);
    safety_label->setWordWrap(true);
    safety_label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    safety_layout->addWidget(safety_label);
    root->addWidget(safety_box);

    // 2. TV menu style choice ("Google TV / Sony" vs "Other Android TV")
    auto *choice_row = new QHBoxLayout();
    auto *choice_label = new QLabel(tr_obs("Hearthlink.Setup.MenuChoiceLabel"), this);
    google_sony_radio_ = new QRadioButton(tr_obs("Hearthlink.Setup.MenuGoogleSony"), this);
    other_tv_radio_ = new QRadioButton(tr_obs("Hearthlink.Setup.MenuOtherAndroidTv"), this);
    google_sony_radio_->setChecked(true);
    choice_row->addWidget(choice_label);
    choice_row->addWidget(google_sony_radio_);
    choice_row->addWidget(other_tv_radio_);
    choice_row->addStretch(1);
    root->addLayout(choice_row);

    // 3. Scrollable, keyboard-accessible guide with clickable official documentation links
    guide_browser_ = new QTextBrowser(this);
    guide_browser_->setOpenExternalLinks(true);
    guide_browser_->setFrameShape(QFrame::StyledPanel);
    guide_browser_->setFocusPolicy(Qt::StrongFocus);
    root->addWidget(guide_browser_, 1);

    // 4. Turn-off instructions — always visible without scrolling
    auto *turn_off_box = new QGroupBox(tr_obs("Hearthlink.Setup.TurnOffHeading"), this);
    auto *turn_off_layout = new QVBoxLayout(turn_off_box);
    auto *turn_off_label = new QLabel(format_inline_code_html(tr_obs("Hearthlink.Setup.TurnOffBody")),
                                      turn_off_box);
    turn_off_label->setTextFormat(Qt::RichText);
    turn_off_label->setWordWrap(true);
    turn_off_label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    turn_off_layout->addWidget(turn_off_label);
    root->addWidget(turn_off_box);

    // 5. Close button (Esc / Enter)
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    if (QPushButton *close_btn = buttons->button(QDialogButtonBox::Close)) {
        close_btn->setText(tr_obs("Hearthlink.Setup.Close"));
    }
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    root->addWidget(buttons);

    connect(google_sony_radio_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            render_guide(TvMenuVariant::GoogleTvSony);
        }
    });
    connect(other_tv_radio_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            render_guide(TvMenuVariant::OtherAndroidTv);
        }
    });

    render_guide(TvMenuVariant::GoogleTvSony);
}

void SetupGuideDialog::render_guide(TvMenuVariant variant) {
    const QString step1 = format_inline_code_html(tr_obs(setup_step1_locale_key(variant)));
    const QString step2 = format_inline_code_html(tr_obs("Hearthlink.Setup.Step2.Body"));
    const QString step3 = format_inline_code_html(tr_obs(setup_step3_locale_key(variant)));
    const QString step4 = format_inline_code_html(tr_obs("Hearthlink.Setup.Step4.Body"));
    const QString step5 = format_inline_code_html(tr_obs("Hearthlink.Setup.Step5.Body"));
    const QString tested = format_inline_code_html(tr_obs("Hearthlink.Setup.TestedNote"));

    QString html;
    html += "<h3>" + tr_obs("Hearthlink.Setup.StepsHeading").toHtmlEscaped() + "</h3>";
    html += "<p><b>" + tr_obs("Hearthlink.Setup.Step1.Title").toHtmlEscaped() + "</b><br>" + step1 + "</p>";
    html += "<p><b>" + tr_obs("Hearthlink.Setup.Step2.Title").toHtmlEscaped() + "</b><br>" + step2 + "</p>";
    html += "<p><b>" + tr_obs("Hearthlink.Setup.Step3.Title").toHtmlEscaped() + "</b><br>" + step3 + "</p>";
    html += "<p><b>" + tr_obs("Hearthlink.Setup.Step4.Title").toHtmlEscaped() + "</b><br>" + step4 + "</p>";
    html += "<p><b>" + tr_obs("Hearthlink.Setup.Step5.Title").toHtmlEscaped() + "</b><br>" + step5 + "</p>";

    html += "<p><i>" + tested + "</i></p>";

    html += "<h3>" + tr_obs("Hearthlink.Setup.LinksHeading").toHtmlEscaped() + "</h3><ul>";
    html += "<li><a href=\"https://developer.android.com/tools/releases/platform-tools\">" +
            tr_obs("Hearthlink.Setup.Link.PlatformTools").toHtmlEscaped() + "</a></li>";
    html += "<li><a href=\"https://developer.android.com/studio/debug/dev-options\">" +
            tr_obs("Hearthlink.Setup.Link.DevOptions").toHtmlEscaped() + "</a></li>";
    html += "<li><a href=\"https://developer.android.com/tools/adb\">" +
            tr_obs("Hearthlink.Setup.Link.Adb").toHtmlEscaped() + "</a></li>";
    html += "<li><a href=\"https://developer.android.com/training/tv/get-started/create\">" +
            tr_obs("Hearthlink.Setup.Link.TvGetStarted").toHtmlEscaped() + "</a></li>";
    html += "<li><a href=\"https://helpguide.sony.net/tv/naep3/v1/en/contents/TP1002274403.html\">" +
            tr_obs("Hearthlink.Setup.Link.SonySettings").toHtmlEscaped() + "</a></li>";
    html += "<li><a href=\"https://support.google.com/googletv/answer/10070482?hl=en\">" +
            tr_obs("Hearthlink.Setup.Link.GoogleTvHelp").toHtmlEscaped() + "</a></li>";
    html += "</ul>";

    guide_browser_->setHtml(html);
}

void show_setup_guide_dialog(QWidget *parent) {
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        return;
    }
    QPointer<QWidget> weak_parent(parent);
    QMetaObject::invokeMethod(
        app,
        [weak_parent]() {
            if (g_setup_dialog.isNull()) {
                QWidget *owner = weak_parent.isNull()
                                     ? static_cast<QWidget *>(obs_frontend_get_main_window())
                                     : weak_parent.data();
                g_setup_dialog = new SetupGuideDialog(owner);
                g_setup_dialog->setAttribute(Qt::WA_DeleteOnClose, true);
            }
            g_setup_dialog->show();
            g_setup_dialog->raise();
            g_setup_dialog->activateWindow();
        },
        Qt::QueuedConnection);
}

void close_setup_guide_dialog() {
    if (!g_setup_dialog.isNull()) {
        g_setup_dialog->close();
    }
}

} // namespace hearthlink
