#include "rona/ui/interact_window.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <cstring>

#include "rona/engine/html_server.h"
#include "rona/ui/preview_display.h"
#include "rona/ui/theme.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona::ui {

InteractWindow::InteractWindow(QWidget* parent, void* source, const QString& title,
                               std::function<void(const std::string&)> onRecorded,
                               bool startRecording, uint64_t clipId)
    : QDialog(parent), source_(source), onRecorded_(std::move(onRecorded)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(1280, 720);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    view_ = new PreviewDisplay(this);
    view_->setDrawSourceOnly(true);
    view_->setSource(source);
    view_->setInteractionSource(source);
    // Served pages (local HTML files and inline code pages) can be scrolled through the
    // injected SSE channel even when obs-browser's default `overflow: hidden` CSS blocks
    // native document scrolling. Remote pages keep using the OBS wheel path.
    view_->setWheelHandler([clipId](int deltaY) {
        if (clipId != 0 && render::html::serves(clipId)) {
            render::html::scrollBy(clipId, -static_cast<double>(deltaY));
            return true;
        }
        return false;
    });
    layout->addWidget(view_, 1);

    auto* bar = new QWidget(this);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(8, 5, 8, 5);
    barLayout->setSpacing(8);
    recordButton_ = new QPushButton(QStringLiteral("Rekam"), bar);
    recordButton_->setCheckable(true);
    recordButton_->setToolTip(
        QStringLiteral("Rekam gerakan mouse di jendela ini menjadi animasi looping."));
    clearButton_ = new QPushButton(QStringLiteral("Hapus"), bar);
    status_ = new QLabel(QStringLiteral("Belum ada rekaman"), bar);
    ui::applyStoredStyle(status_, QStringLiteral("color:#8E8E93;font-size:11px;"));
    barLayout->addWidget(recordButton_);
    barLayout->addWidget(clearButton_);
    barLayout->addWidget(status_, 1);
    layout->addWidget(bar);

    connect(recordButton_, &QPushButton::toggled, this,
            [this](bool on) { armRecording(on); });
    connect(clearButton_, &QPushButton::clicked, this, [this] {
        events_.clear();
        lastTime_ = 0.0;
        recording_ = false;
        const QSignalBlocker block(recordButton_);
        recordButton_->setChecked(false);
        updateStatus();
        if (onRecorded_) onRecorded_(std::string());
    });

    view_->setInputRecorder(
        [this](const char* type, int x, int y, int button, int delta) {
            if (!recording_) return;
            const double t = static_cast<double>(timer_.elapsed()) / 1000.0;
            std::string event;
            if (std::strcmp(type, "move") == 0) {
                event = "{\"t\":" + std::to_string(t) + ",\"type\":\"move\",\"x\":" +
                        std::to_string(x) + ",\"y\":" + std::to_string(y) + "}";
            } else if (std::strcmp(type, "wheel") == 0) {
                event = "{\"t\":" + std::to_string(t) + ",\"type\":\"wheel\",\"x\":" +
                        std::to_string(x) + ",\"y\":" + std::to_string(y) +
                        ",\"delta\":" + std::to_string(delta) + "}";
            } else {
                event = "{\"t\":" + std::to_string(t) + ",\"type\":\"" + type +
                        "\",\"x\":" + std::to_string(x) + ",\"y\":" + std::to_string(y) +
                        ",\"button\":" + std::to_string(button) + "}";
            }
            events_.push_back(std::move(event));
            lastTime_ = t;
            updateStatus();
        });

    updateStatus();
    view_->setFocus();
    if (startRecording) recordButton_->setChecked(true);
}

InteractWindow::~InteractWindow() {
    if (view_) {
        view_->setInputRecorder({});
        view_->setInteractionSource(nullptr);
        view_->setSource(nullptr);
        view_ = nullptr;
    }
#if defined(RONA_HAVE_OBS)
    if (source_) {
        obs_source_release(static_cast<obs_source_t*>(source_));
        source_ = nullptr;
    }
#endif
}

void InteractWindow::armRecording(bool on) {
    if (on) {
        events_.clear();
        timer_.restart();
        lastTime_ = 0.0;
        recording_ = true;
        updateStatus();
        return;
    }

    recording_ = false;
    if (onRecorded_ && !events_.empty()) {
        // Hand the take over as a looping virtual-mouse animation for this clip.
        std::string take = "{\"loop\":true,\"enabled\":true,\"events\":[";
        for (size_t i = 0; i < events_.size(); ++i) {
            if (i) take.push_back(',');
            take += events_[i];
        }
        take += "]}";
        onRecorded_(take);
    }
    updateStatus();
}

void InteractWindow::updateStatus() {
    if (!status_) return;
    if (events_.empty()) {
        status_->setText(recording_ ? QStringLiteral("Merekam… gerakkan mouse")
                                    : QStringLiteral("Belum ada rekaman"));
        return;
    }
    status_->setText(QStringLiteral("%1 event · %2 s%3")
                         .arg(events_.size())
                         .arg(lastTime_, 0, 'f', 2)
                         .arg(recording_ ? QStringLiteral(" · merekam…") : QString()));
}

} // namespace rona::ui
