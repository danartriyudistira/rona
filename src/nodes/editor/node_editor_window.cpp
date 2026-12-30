#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/audio/shared/infinite_modules.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/midi/midi_file.h"
#include "nodes/modules/midi/midi_fx.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "extensions/source/source_catalog.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"
#include "rona/platform/midi_output.h"
#include "nodes/runtime/node_graph_preview.h"
#include "nodes/runtime/node_graph_source.h"
#include "nodes/editor/node_editor_window.h"
#include "rona/domain/model.h"
#include "rona/ui/svg_live_editor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <functional>

#include <QElapsedTimer>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QCursor>
#include <QBrush>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QFormLayout>
#include <QFontComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QLineF>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPushButton>
#include <QHideEvent>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScreen>
#include <QShowEvent>
#include <QPolygonF>
#include <QDir>
#include <QSplitter>
#include <QSignalBlocker>
#include <QSettings>
#include <QKeySequence>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QToolButton>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#if defined(RONA_HAVE_FFMPEG)
extern "C" {
#include <libavformat/avformat.h>
}
#endif
#include <QVBoxLayout>
#include <QWheelEvent>

#include <optional>
#include <tuple>
#include <unordered_set>
#include "rona/ui/theme.h"
#include "engine3d/engine3d.h"

namespace rona::ui {
namespace {

/// Popup menu for editor toggles: clicking a checkable option toggles it but keeps the
/// popup open so several options can be changed in one visit. Normal actions (Reset) and
/// clicks outside still close the menu as usual.
class StayOpenMenu : public QMenu {
public:
    explicit StayOpenMenu(QWidget* parent = nullptr) : QMenu(parent) {}

protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        QAction* action = actionAt(event->pos());
        if (action && (!action->isEnabled() || action->isCheckable())) {
            if (action->isEnabled()) action->trigger();
            event->accept();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
            event->key() == Qt::Key_Space) {
            QAction* action = activeAction();
            if (action && action->isCheckable() && action->isEnabled()) {
                action->trigger();
                event->accept();
                return;
            }
        }
        QMenu::keyPressEvent(event);
    }
};

constexpr int kCanvasWidth = 1500;
constexpr int kCanvasHeight = 950;
constexpr int kNodeWidth = 184;
constexpr int kNodeHeader = 30;
constexpr int kNodeFooter = 16;
constexpr int kPortRow = 19;
constexpr int kNodeMinWidth = 160;
constexpr int kNodeMinHeight = 70;

int defaultNodeWidth(const std::string& type) {
    if (type == "frame") return 340;
    if (type == "container") return 280;
    if (type == "drum_sequencer") return 320;
    if (type == "sequencer" || type == "euclidean_sequencer" || type == "m185_sequencer")
        return 300;
    if (type == "drum_player") return 260;
    if (type == "synth" || type == "drum_synth" || type == "karplus_strong" ||
        type == "model_d" || type == "granulator" || type == "stutter" ||
        type == "reverb" || type == "multitap_delay" || type == "pumper" ||
        type == "metallic" || type == "wavetable" || type == "transient_shaper" ||
        type == "audio_analyze" || type == "bouncing_balls" || type == "chorder" ||
        type == "arpeggiator" || type == "note_echo" || type == "midi_in" ||
        type == "midi_layer")
        return 230;
    return (type == "midi_clip" || type == "audio_loop") ? 460 : kNodeWidth;
}

int defaultNodeHeight(const std::string& type) {
    if (type == "frame") return 220;
    if (type == "container") return 180;
    if (type == "drum_sequencer" || type == "euclidean_sequencer") return 190;
    if (type == "sequencer" || type == "m185_sequencer") return 175;
    if (type == "drum_player") return 185;
    if (type == "synth" || type == "drum_synth" || type == "karplus_strong" ||
        type == "model_d" || type == "granulator" || type == "stutter" ||
        type == "reverb" || type == "multitap_delay" || type == "pumper" ||
        type == "metallic" || type == "wavetable" || type == "transient_shaper" ||
        type == "audio_analyze" || type == "bouncing_balls" || type == "chorder" ||
        type == "arpeggiator" || type == "note_echo" || type == "midi_in" ||
        type == "midi_layer")
        return 155;
    if (type == "midi_clip") return 260;
    if (type == "audio_loop") return 220;
    return 0; // computed from ports
}

QString colorName(const core::json& params, const char* key, const char* fallback) {
    const auto it = params.find(key);
    if (it != params.end() && it->is_string())
        return QString::fromStdString(it->get<std::string>());
    return QString::fromUtf8(fallback);
}

QString portLabel(core::NodePortType type) {
    switch (type) {
        case core::NodePortType::Texture: return QStringLiteral("video");
        case core::NodePortType::Audio: return QStringLiteral("audio");
        case core::NodePortType::Midi: return QStringLiteral("midi");
        case core::NodePortType::Mesh: return QStringLiteral("mesh");
        case core::NodePortType::Material: return QStringLiteral("material");
        case core::NodePortType::Geometry: return QStringLiteral("geometry");
        case core::NodePortType::Camera: return QStringLiteral("camera");
        case core::NodePortType::Light: return QStringLiteral("light");
        case core::NodePortType::Timeline: return QStringLiteral("timeline");
        case core::NodePortType::Voxels: return QStringLiteral("voxels");
        case core::NodePortType::Points: return QStringLiteral("points");
        case core::NodePortType::Branches: return QStringLiteral("branches");
        case core::NodePortType::Sdf: return QStringLiteral("sdf");
        case core::NodePortType::Float:
        default: return QStringLiteral("float");
    }
}

QColor portColor(core::NodePortType type) {
    // Fixed, high-contrast port colours so wire/socket types stay distinguishable in every
    // theme (the monochrome theme would otherwise collapse them all to grey).
    switch (type) {
        case core::NodePortType::Texture: return QColor("#2EE59D");
        case core::NodePortType::Audio: return QColor("#FFB020");
        case core::NodePortType::Midi: return QColor("#D07CFF");
        case core::NodePortType::Mesh: return QColor("#FF8FB8");
        case core::NodePortType::Material: return QColor("#FFB86B");
        case core::NodePortType::Geometry: return QColor("#5CE1FF");
        case core::NodePortType::Camera: return QColor("#9AA7FF");
        case core::NodePortType::Light: return QColor("#FFE66B");
        case core::NodePortType::Timeline: return QColor("#5CE1FF");
        case core::NodePortType::Voxels: return QColor("#C8FF6B");
        case core::NodePortType::Points: return QColor("#7CE8FF");
        case core::NodePortType::Branches: return QColor("#FF9F6B");
        case core::NodePortType::Sdf: return QColor("#B58BFF");
        case core::NodePortType::Float:
        default: return QColor("#AEB8C4");
    }
}

QString nodeTitle(const core::NodeTypeSpec& spec) { return QString::fromStdString(spec.label); }

/// Category accent: fixed, distinct colours (Visual Source orange, Visual FX gold, Audio
/// Instrument blue, Audio FX mint, Utility silver, MIDI violet) in every theme.
QColor categoryColor(core::NodeCategory category) {
    switch (category) {
        case core::NodeCategory::VisualSource: return QColor("#FF8A3D");
        case core::NodeCategory::VisualEffect: return QColor("#FFD23D");
        case core::NodeCategory::Visual3D: return QColor("#FF5C8A");
        case core::NodeCategory::AudioInstrument: return QColor("#3DA5FF");
        case core::NodeCategory::AudioEffect: return QColor("#2EE59D");
        case core::NodeCategory::Utility: return QColor("#AEB8C4");
        case core::NodeCategory::Midi: return QColor("#C77DFF");
    }
    return QColor("#FF8A3D");
}

QString categoryTitle(core::NodeCategory category) {
    switch (category) {
        case core::NodeCategory::VisualSource: return QStringLiteral("Visual Source");
        case core::NodeCategory::VisualEffect: return QStringLiteral("Visual FX");
        case core::NodeCategory::Visual3D: return QStringLiteral("3D");
        case core::NodeCategory::AudioInstrument: return QStringLiteral("Audio Instrument");
        case core::NodeCategory::AudioEffect: return QStringLiteral("Audio FX");
        case core::NodeCategory::Utility: return QStringLiteral("Utility");
        case core::NodeCategory::Midi: return QStringLiteral("MIDI");
    }
    return QStringLiteral("Visual Source");
}

/// Small colour dot used as the icon in the Add node menus and the type combo.
QIcon categoryDot(core::NodeCategory category) {
    QPixmap pixmap(10, 10);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(ui::themedColor(QColor(12, 14, 16, 190)), 1.0));
    painter.setBrush(categoryColor(category));
    painter.drawEllipse(QRectF(1.0, 1.0, 8.0, 8.0));
    painter.end();
    return QIcon(pixmap);
}

constexpr core::NodeCategory kCategoryOrder[] = {
    core::NodeCategory::VisualSource,    core::NodeCategory::VisualEffect,
    core::NodeCategory::Visual3D,        core::NodeCategory::AudioInstrument,
    core::NodeCategory::AudioEffect,     core::NodeCategory::Utility,
    core::NodeCategory::Midi};

QString readableOn(const QString& color) {
    const QColor parsed(color);
    if (!parsed.isValid()) return QStringLiteral("#D8D8D8");
    const double luminance = (0.299 * parsed.red() + 0.587 * parsed.green() +
                              0.114 * parsed.blue()) /
                             255.0;
    return luminance > 0.55 ? QStringLiteral("#101012") : QStringLiteral("#F5F5F5");
}

/// Readout precision: counts and wide ranges stay whole, musical fractions keep digits.
int decimalsFor(double minimum, double maximum) {
    const double span = std::abs(maximum - minimum);
    const bool integral = std::abs(minimum - std::llround(minimum)) < 1e-6 &&
                          std::abs(maximum - std::llround(maximum)) < 1e-6;
    if (integral && span >= 4.0) return 0;
    if (span >= 100.0) return 0;
    if (span >= 10.0) return 1;
    if (span >= 1.0) return 2;
    return 3;
}

/// Parameter bar: pressing anywhere drags the value relatively, so a double-click
/// (used for typing) never jumps the value first.
class SliderBar : public QSlider {
public:
    explicit SliderBar(QWidget* parent = nullptr) : QSlider(Qt::Horizontal, parent) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
    }

    /// The enclosing editor collapses the whole press-move-release gesture into one
    /// undo step, instead of one per value tick.
    void setOnDragBegin(std::function<void()> callback) {
        onDragBegin_ = std::move(callback);
    }
    void setOnDragEnd(std::function<void()> callback) { onDragEnd_ = std::move(callback); }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        dragging_ = true;
        pressX_ = event->pos().x();
        pressValue_ = value();
        if (onDragBegin_) onDragBegin_();
        event->accept();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!dragging_) {
            event->ignore();
            return;
        }
        const int span = maximum() - minimum();
        const double width = std::max(1, this->width() - 10);
        const int delta = static_cast<int>(
            std::lround((event->pos().x() - pressX_) * span / width));
        setValue(std::clamp(pressValue_ + delta, minimum(), maximum()));
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (dragging_ && onDragEnd_) onDragEnd_();
        dragging_ = false;
        event->accept();
    }
    /// Wheel stays with the canvas, so hovering the panel never nudges a value.
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }

private:
    bool dragging_ = false;
    int pressX_ = 0;
    int pressValue_ = 0;
    std::function<void()> onDragBegin_;
    std::function<void()> onDragEnd_;
};

/// TouchDesigner-like parameter row: a slider with a numeric readout. Double-click
/// anywhere on the row for precise typing; right-click restores the default.
class ParamSlider : public QWidget {
public:
    ParamSlider(QWidget* parent, double minimum, double maximum, double value,
                double defaultValue, std::function<void(double)> onChange)
        : QWidget(parent),
          minimum_(minimum),
          maximum_(maximum),
          defaultValue_(defaultValue),
          value_(std::clamp(value, minimum, maximum)),
          onChange_(std::move(onChange)) {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        slider_ = new SliderBar(this);
        slider_->setRange(0, 1000);
        slider_->setMinimumHeight(18);
        ui::applyStoredStyle(slider_, QStringLiteral(
            "QSlider{background:transparent;}"
            "QSlider::groove:horizontal{height:4px;background:#23262A;"
            "border:1px solid #2C3034;border-radius:2px;}"
            "QSlider::sub-page:horizontal{background:#3E9E88;border-radius:2px;}"
            "QSlider::handle:horizontal{width:6px;margin:-6px 0;background:#D6DDDF;"
            "border:1px solid #0C0E10;border-radius:1px;}"
            "QSlider::handle:horizontal:hover{background:#FFFFFF;}"));
        valueLabel_ = new QLabel(this);
        valueLabel_->setFixedWidth(58);
        valueLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ui::applyStoredStyle(valueLabel_, QStringLiteral("color:#80FFD2;font-size:10px;"));
        layout->addWidget(slider_, 1);
        layout->addWidget(valueLabel_);
        slider_->installEventFilter(this);
        valueLabel_->installEventFilter(this);
        setContextMenuPolicy(Qt::NoContextMenu);
        setToolTip(QStringLiteral("Drag to adjust  ?  double-click to type  ?  "
                                 "right-click to reset (default %1)")
                       .arg(QString::number(defaultValue_, 'f', decimalsFor(minimum_, maximum_))));
        updateUi(false);
        connect(slider_, &QSlider::valueChanged, this, [this](int position) {
            value_ = fromSlider(position);
            valueLabel_->setText(format(value_));
            if (onChange_) onChange_(value_);
        });
    }

    void setValue(double value, bool notify = true) {
        value_ = std::clamp(value, minimum_, maximum_);
        updateUi(notify);
    }
    double value() const { return value_; }

    void setOnDragBegin(std::function<void()> callback) {
        slider_->setOnDragBegin(std::move(callback));
    }
    void setOnDragEnd(std::function<void()> callback) {
        slider_->setOnDragEnd(std::move(callback));
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == editor_ && event->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent*>(event)->key();
            if (key == Qt::Key_Escape) {
                cancelEdit();
                return true;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                commitEdit();
                return true;
            }
        }
        if (event->type() == QEvent::MouseButtonDblClick) {
            beginEdit();
            return true;
        }
        if (event->type() == QEvent::ContextMenu) {
            reset();
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }
    void mouseDoubleClickEvent(QMouseEvent*) override { beginEdit(); }
    void contextMenuEvent(QContextMenuEvent*) override { reset(); }

private:
    int toSlider(double value) const {
        const double span = std::max(1e-9, maximum_ - minimum_);
        return std::clamp(static_cast<int>(std::lround((value - minimum_) / span * 1000.0)),
                          0, 1000);
    }
    double fromSlider(int position) const {
        return minimum_ + (maximum_ - minimum_) * position / 1000.0;
    }
    QString format(double value) const {
        return QString::number(value, 'f', decimalsFor(minimum_, maximum_));
    }
    void updateUi(bool notify) {
        const QSignalBlocker block(slider_);
        slider_->setValue(toSlider(value_));
        valueLabel_->setText(format(value_));
        if (notify && onChange_) onChange_(value_);
    }
    void reset() {
        value_ = defaultValue_;
        updateUi(true);
    }
    void beginEdit() {
        if (editor_) return;
        auto* editor = new QDoubleSpinBox(this);
        editor_ = editor;
        editor->setRange(minimum_, maximum_);
        editor->setDecimals(3);
        // Always accept a typed period, whatever the OS decimal separator is.
        editor->setLocale(QLocale::c());
        editor->setValue(value_);
        editor->setGeometry(0, 0, width(), height());
        editor->setAlignment(Qt::AlignRight);
        editor->setButtonSymbols(QAbstractSpinBox::NoButtons);
        ui::applyStoredStyle(editor, QStringLiteral(
            "QDoubleSpinBox{background:#0F1113;color:#E4E7EA;padding:2px;"
            "border:1px solid #80FFD2;font-size:11px;}"));
        editor->installEventFilter(this);
        editor->show();
        editor->setFocus();
        editor->selectAll();
        connect(editor, &QDoubleSpinBox::editingFinished, this, [this] { commitEdit(); });
    }
    void commitEdit() {
        if (!editor_) return;
        QDoubleSpinBox* editor = editor_;
        editor_ = nullptr;
        setValue(editor->value());
        editor->deleteLater();
        slider_->setFocus(Qt::OtherFocusReason);
    }
    void cancelEdit() {
        if (!editor_) return;
        QDoubleSpinBox* editor = editor_;
        editor_ = nullptr;
        editor->deleteLater();
        slider_->setFocus(Qt::OtherFocusReason);
    }

    SliderBar* slider_ = nullptr;
    QLabel* valueLabel_ = nullptr;
    QDoubleSpinBox* editor_ = nullptr;
    double minimum_ = 0.0;
    double maximum_ = 1.0;
    double defaultValue_ = 0.0;
    double value_ = 0.0;
    std::function<void(double)> onChange_;
};

/// True when `a` can become `b` with at most one insertion, deletion or substitution.
bool withinOneEdit(const QString& a, const QString& b) {
    if (std::abs(a.size() - b.size()) > 1) return false;
    int i = 0, j = 0, edits = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) { ++i; ++j; continue; }
        if (++edits > 1) return false;
        if (a.size() == b.size()) { ++i; ++j; }
        else if (a.size() > b.size()) ++i;
        else ++j;
    }
    return edits + (a.size() - i) + (b.size() - j) <= 1;
}

/// Subsequence match with a bonus for prefixes and contiguous runs, so "blu" ranks
/// Blend first instead of burying it behind every node that merely holds a "b".
/// One typo is tolerated against the text prefix: "blu" still finds Blend ("ble").
int fuzzyScore(const QString& query, const QString& text) {
    const QString needle = query.toLower();
    const QString hay = text.toLower();
    if (needle.isEmpty()) return 0;
    const int direct = hay.indexOf(needle);
    if (direct == 0) return 10000;
    if (direct > 0) return 5000 - direct;
    int index = 0;
    int gaps = 0;
    for (const QChar letter : needle) {
        const int hit = hay.indexOf(letter, index);
        if (hit < 0) {
            // A single wrong letter still counts, so "blu" finds Blend ("ble").
            if (needle.size() >= 3 && withinOneEdit(needle, hay.left(needle.size())))
                return 700;
            return -1;
        }
        gaps += hit - index;
        index = hit + 1;
    }
    return 1000 - gaps * 4;
}

/// Best score over the label and the type id, so ids like "audio_noise" are findable.
int nodeScore(const QString& query, const core::NodeTypeSpec& spec) {
    return std::max(fuzzyScore(query, QString::fromStdString(spec.label)),
                    fuzzyScore(query, QString::fromStdString(spec.type)));
}

/// Node types added lately, newest first, so the palette offers them before the whole
/// catalog. Same QSettings file the rest of the UI already uses.
QStringList recentNodeTypes() {
    QSettings settings;
    return settings.value(QStringLiteral("nodes/recent")).toStringList();
}

void rememberNodeType(const QString& type) {
    if (type.isEmpty()) return;
    QSettings settings;
    QStringList recent = settings.value(QStringLiteral("nodes/recent")).toStringList();
    recent.removeAll(type);
    recent.prepend(type);
    while (recent.size() > 8) recent.removeLast();
    settings.setValue(QStringLiteral("nodes/recent"), recent);
}

/// Nodes that make no sense inside a ClipGraph palette: legacy/duplicate sinks and
/// standalone Midi routing nodes (ClipGraph uses media.video/media.audio/midi_clip,
/// clip instruments and clip_output instead).
bool nodeAllowedInClipGraph(const core::NodeTypeSpec& spec) {
    static const char* const kBlocked[] = {"output", "audio_output", "media_clip",
                                           "midi_in", "midi_layer", "midi_out",
                                           "midi_clock_out"};
    for (const char* type : kBlocked)
        if (spec.type == type) return false;
    return true;
}

} // namespace

/// TouchDesigner-style node search: type to filter, Enter or double-click inserts the
/// node at the graph point the palette was opened on. Lives outside NodeCanvas so the
/// canvas stays a pure graph view.
class SearchPalette : public QWidget {
public:
    using PickCallback = std::function<void(const QString& type, const QPointF& pos)>;
    using DismissCallback = std::function<void()>;

    explicit SearchPalette(QWidget* parent = nullptr)
        : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint) {
        setAttribute(Qt::WA_DeleteOnClose, false);
        auto* frame = new QFrame(this);
        ui::applyStoredStyle(frame, QStringLiteral(
            "QFrame{background:#141516;border:1px solid #34343A;}"
            "QLineEdit{background:#1B1C1F;color:#E8E8EC;border:1px solid #34343A;"
            "padding:4px 6px;font-size:12px;}"
            "QLineEdit:focus{border-color:#80FFD2;}"
            "QTreeWidget{background:#111214;border:none;outline:0;font-size:12px;}"
            "QTreeWidget::item{height:20px;padding:1px 2px;color:#C8C8CC;}"
            "QTreeWidget::item:selected{background:#1F3B33;color:#80FFD2;}"
            "QTreeWidget::item:hover{background:#1C1E21;}"
            "QLabel{color:#6E6E73;font-size:10px;}"));
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->addWidget(frame);
        auto* inner = new QVBoxLayout(frame);
        inner->setContentsMargins(6, 6, 6, 6);
        inner->setSpacing(4);

        search_ = new QLineEdit(frame);
        search_->setPlaceholderText(QStringLiteral("Search nodes..."));
        search_->setClearButtonEnabled(true);
        search_->installEventFilter(this);
        inner->addWidget(search_);

        list_ = new QTreeWidget(frame);
        list_->setHeaderHidden(true);
        list_->setRootIsDecorated(false);
        list_->setIndentation(12);
        list_->setFocusPolicy(Qt::StrongFocus);
        list_->installEventFilter(this);
        inner->addWidget(list_, 1);

        auto* hint = new QLabel(QStringLiteral("Enter adds the node     Esc closes"), frame);
        hint->setAlignment(Qt::AlignCenter);
        inner->addWidget(hint);

        connect(search_, &QLineEdit::textChanged, this, [this] { rebuild(); });
        connect(list_, &QTreeWidget::itemDoubleClicked, this,
                [this](QTreeWidgetItem* item) { pick(item); });
        resize(320, 380);
    }

    void setCallbacks(PickCallback pick, DismissCallback dismiss) {
        onPick_ = std::move(pick);
        onDismiss_ = std::move(dismiss);
    }

    using SpecFilter = std::function<bool(const core::NodeTypeSpec&)>;
    void setSpecFilter(SpecFilter filter) { filter_ = std::move(filter); }

    /// Opens above the graph position that should receive the new node.
    void openAt(const QPointF& graphPos, const QString& seed) {
        graphPos_ = graphPos;
        {
            const QSignalBlocker block(search_);
            search_->setText(seed);
        }
        rebuild();
        placeNearCursor();
        show();
        raise();
        activateWindow();
        search_->setFocus();
        search_->selectAll();
    }

protected:
    void hideEvent(QHideEvent* event) override {
        QWidget::hideEvent(event);
        // Covers Esc, an outside click and a pick, so focus always returns to the canvas.
        if (onDismiss_) onDismiss_();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape) {
                hide();
                return true;
            }
            if (watched == search_) {
                if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                    pick(list_->currentItem() ? list_->currentItem() : firstMatch_);
                    return true;
                }
                if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
                    moveSelection(key->key() == Qt::Key_Down ? 1 : -1);
                    return true;
                }
            }
            if (watched == list_ &&
                (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                pick(list_->currentItem());
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    void rebuild() {
        const QString query = search_->text().trimmed();
        list_->clear();
        matches_.clear();
        firstMatch_ = nullptr;

        struct Group {
            QString title;
            QColor color;
            std::vector<const core::NodeTypeSpec*> specs;
        };
        std::vector<Group> groups;

        if (query.isEmpty()) {
            const QStringList recent = recentNodeTypes();
            if (!recent.isEmpty()) {
                Group group{QStringLiteral("Recent"), ui::themedColor("#80FFD2"), {}};
                for (const QString& type : recent)
                    if (const core::NodeTypeSpec* spec =
                            core::findNodeType(type.toStdString()))
                        if (!spec->hidden &&
                            (spec->category != core::NodeCategory::Visual3D ||
                             core::engine3DEnabled()) &&
                            (!core::isMidiDawNodeType(spec->type) ||
                             core::midiDawEnabled()) &&
                            (!filter_ || filter_(*spec)))
                            group.specs.push_back(spec);
                if (!group.specs.empty()) groups.push_back(std::move(group));
            }
        }

        for (const core::NodeCategory category : kCategoryOrder) {
            Group group{categoryTitle(category), categoryColor(category),
                        {}};
            for (const core::NodeTypeSpec& spec : core::nodeTypeSpecs()) {
                if (spec.category != category) continue;
                if (filter_ && !filter_(spec)) continue;
                if (query.isEmpty() || nodeScore(query, spec) >= 0)
                    group.specs.push_back(&spec);
            }
            if (group.specs.empty()) continue;
            if (!query.isEmpty()) {
                std::stable_sort(group.specs.begin(), group.specs.end(),
                                 [&](const core::NodeTypeSpec* a, const core::NodeTypeSpec* b) {
                                     return nodeScore(query, *a) > nodeScore(query, *b);
                                 });
            }
            groups.push_back(std::move(group));
        }

        for (const Group& group : groups) {
            auto* header = new QTreeWidgetItem(list_);
            header->setText(0, group.title);
            header->setFlags(Qt::ItemIsEnabled);
            header->setForeground(0, group.color);
            header->setBackground(0, ui::themedColor("#17171A"));
            QFont font = header->font(0);
            font.setBold(true);
            header->setFont(0, font);
            for (const core::NodeTypeSpec* spec : group.specs) {
                auto* item = new QTreeWidgetItem(header);
                item->setText(0, QString::fromStdString(spec->label));
                item->setIcon(0, categoryDot(spec->category));
                item->setData(0, Qt::UserRole, QString::fromStdString(spec->type));
                item->setToolTip(0, QString::fromStdString(spec->type));
                matches_.push_back(item);
                if (!firstMatch_) firstMatch_ = item;
            }
            header->setExpanded(true);
        }

        if (firstMatch_) {
            list_->setCurrentItem(firstMatch_);
        } else {
            auto* empty = new QTreeWidgetItem(list_);
            empty->setText(0, QStringLiteral("No node matches \"%1\"").arg(query));
            empty->setFlags(Qt::ItemIsEnabled);
            empty->setForeground(0, ui::themedColor("#6E6E73"));
        }
    }

    void pick(QTreeWidgetItem* item) {
        if (!item || !item->parent()) return;
        const QString type = item->data(0, Qt::UserRole).toString();
        if (type.isEmpty()) return;
        const QPointF at = graphPos_;
        hide();
        if (onPick_) onPick_(type, at);
    }

    SpecFilter filter_;

    void moveSelection(int delta) {
        if (matches_.empty()) return;
        int index = 0;
        auto it = std::find(matches_.begin(), matches_.end(), list_->currentItem());
        if (it != matches_.end()) index = static_cast<int>(it - matches_.begin());
        index = std::clamp(index + delta, 0, static_cast<int>(matches_.size()) - 1);
        list_->setCurrentItem(matches_[static_cast<size_t>(index)]);
        list_->scrollToItem(matches_[static_cast<size_t>(index)]);
    }

    /// Keep the popup inside the editor window whatever the screen edge does.
    void placeNearCursor() {
        QWidget* host = parentWidget();
        if (!host) {
            move(QCursor::pos());
            return;
        }
        const QPoint origin = host->mapToGlobal(QPoint(0, 0));
        const QRect area(origin, host->size());
        QPoint at = QCursor::pos();
        at.setX(std::clamp(at.x(), area.left() + 8,
                           std::max(area.left() + 8, area.right() - width() - 8)));
        at.setY(std::clamp(at.y(), area.top() + 8,
                           std::max(area.top() + 8, area.bottom() - height() - 8)));
        move(at);
    }

    QLineEdit* search_ = nullptr;
    QTreeWidget* list_ = nullptr;
    QTreeWidgetItem* firstMatch_ = nullptr;
    std::vector<QTreeWidgetItem*> matches_;
    QPointF graphPos_{0.0, 0.0};
    PickCallback onPick_;
    DismissCallback onDismiss_;
};

class NodeCanvas : public QWidget {
    struct NavFrame {
        core::NodeGraph parentGraph;
        uint32_t containerId = 0;
    };
    struct BreadcrumbHit {
        QRect rect;
        size_t level = 0;
    };

public:
    NodeCanvas(const core::NodeGraph& graph, QWidget* parent = nullptr)
        : QWidget(parent), graph_(graph) {
        setMinimumSize(0, 0);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        pan_ = QPointF(graph_.view.pan_x, graph_.view.pan_y);
        zoom_ = std::clamp(static_cast<double>(graph_.view.zoom), 0.25, 2.5);
        viewSaveTimer_ = new QTimer(this);
        viewSaveTimer_->setSingleShot(true);
        connect(viewSaveTimer_, &QTimer::timeout, this, [this] {
            syncView();
            // Nested viewport changes persist inside the Container graph when the editor
            // saves/closes; they should not create one undo entry per pan gesture.
            if (navStack_.empty())
                changed();
            else
                update();
        });
        // Live previews only run while at least one node has the View (V) flag enabled;
        // the default graph stays completely static and lightweight.
        loadViewOptions();
        previewTimer_ = new QTimer(this);
        previewTimer_->setInterval(150);
        connect(previewTimer_, &QTimer::timeout, this, [this] { tickPreviews(); });
        rebuildStatuses();
        syncPreviewTimer();

        // Floating Options button at the bottom-left of the canvas. The popup exposes
        // editor-only display/performance toggles without taking layout space from the patch.
        optionsButton_ = new QPushButton(QStringLiteral("Options \u25BE"), this);
        optionsButton_->setObjectName(QStringLiteral("nodeCanvasOptionsButton"));
        optionsButton_->setToolTip(QStringLiteral("Canvas and performance options"));
        optionsButton_->setFocusPolicy(Qt::NoFocus);
        optionsButton_->setCursor(Qt::PointingHandCursor);
        const QColor optBg = ui::token("control.bg");
        const QColor optText = ui::token("text.value");
        const QColor optBorder = ui::token("border");
        const QColor optHover = ui::token("bg.sectionHover");
        const QColor optAccent = ui::token("accent");
        ui::applyStoredStyle(
            optionsButton_,
            QStringLiteral(
                "QPushButton{background:%1;color:%2;border:1px solid %3;"
                "padding:4px 10px;border-radius:3px;font-size:10px;}"
                "QPushButton:hover{background:%4;color:%5;border-color:%5;}")
                .arg(optBg.name(), optText.name(), optBorder.name(), optHover.name(),
                     optAccent.name()));
        connect(optionsButton_, &QPushButton::clicked, this, [this] { showOptionsMenu(); });
        layoutOptionsButton();
    }

    /// Whole project graph (root level with every Container's nested graph embedded).
    core::NodeGraph graph() const { return rootGraph(); }
    /// Currently displayed graph level (root, or the inside of a Container).
    core::NodeGraph& activeGraph() { return graph_; }
    const core::NodeGraph& activeGraph() const { return graph_; }
    void setClipGraphMode(bool enabled) { clipGraphMode_ = enabled; }
    uint32_t rootNextNodeId() const { return rootGraph().nextNodeId(); }
    uint32_t selectedId() const { return selected_; }
    bool inContainer() const { return !navStack_.empty(); }
    size_t containerDepth() const { return navStack_.size(); }
    uint32_t activeContainerId() const {
        return navStack_.empty() ? 0u : navStack_.back().containerId;
    }
    QStringList breadcrumbLabels() const {
        QStringList labels;
        labels << QStringLiteral("Root");
        for (const NavFrame& frame : navStack_) {
            QString title = QStringLiteral("Container");
            if (const core::NodeGraphNode* node = frame.parentGraph.findNode(frame.containerId)) {
                if (node->params.is_object()) {
                    const auto it = node->params.find("title");
                    if (it != node->params.end() && it->is_string() &&
                        !it->get<std::string>().empty())
                        title = QString::fromStdString(it->get<std::string>());
                }
            }
            labels << title;
        }
        return labels;
    }
    QPointF lastMouseGraph() const { return lastMouseGraph_; }
    void setOnChanged(std::function<void()> callback) { onChanged_ = std::move(callback); }
    void setOnEditGroup(std::function<void(bool)> callback) {
        onEditGroup_ = std::move(callback);
    }
    void beginEditGroup() {
        if (onEditGroup_) onEditGroup_(true);
    }
    void endEditGroup() {
        if (onEditGroup_) onEditGroup_(false);
    }
    void setOnSelection(std::function<void()> callback) {
        onSelection_ = std::move(callback);
    }
    /// One insertion path for the toolbar, the context menu and the search palette.
    void setOnAddNode(std::function<void(const QString&, const QPointF&)> callback) {
        onAddNode_ = std::move(callback);
    }
    void setOnOpenPalette(std::function<void(const QPointF&)> callback) {
        onOpenPalette_ = std::move(callback);
    }
    void setOnOpen3DEditor(std::function<void(const std::string&, uint32_t)> callback) {
        onOpen3DEditor_ = std::move(callback);
    }
    void selectNode(uint32_t id) {
        selection_.clear();
        if (id != 0) selection_.insert(id);
        selected_ = id;
        if (onSelection_) onSelection_();
        update();
    }
    void setSelection(const std::unordered_set<uint32_t>& ids) {
        selection_ = ids;
        selected_ = selection_.empty() ? 0 : *selection_.begin();
        if (onSelection_) onSelection_();
        update();
    }
    const std::unordered_set<uint32_t>& selection() const { return selection_; }
    enum class AlignMode {
        Left,
        CenterH,
        Right,
        Top,
        CenterV,
        Bottom,
        DistributeH,
        DistributeV,
    };

    void copySelectedNodes() { copySelection(); }
    void cutSelectedNodes() { cutSelection(); }
    void pasteClipboardNodes() { pasteSelection(std::nullopt); }
    void duplicateSelectedNodes() { duplicateSelection(); }
    bool hasClipboardNodes() const { return !clipboard_.nodes.empty(); }
    void setSnapToGrid(bool on) { snapToGrid_ = on; }
    bool snapToGrid() const { return snapToGrid_; }
    void setOrthogonalCables(bool on) {
        orthogonalCables_ = on;
        update();
    }
    bool orthogonalCables() const { return orthogonalCables_; }

    // Editor-only display/performance options. These never mutate the graph or call
    // changed(); they only change how the canvas is painted and are persisted globally
    // under QSettings so every Node Editor window opens with the same preferences.
    void setHideCablesWhileDragging(bool on) {
        hideCablesWhileDragging_ = on;
        saveViewOption("hideCablesWhileDragging", on);
        update();
    }
    bool hideCablesWhileDragging() const { return hideCablesWhileDragging_; }
    void setLivePreviewsEnabled(bool on) {
        livePreviewsEnabled_ = on;
        saveViewOption("livePreviews", on);
        if (!on) nodeThumbs_.clear();
        previewsDirty_ = true;
        syncPreviewTimer();
        update();
    }
    bool livePreviewsEnabled() const { return livePreviewsEnabled_; }
    void setCardAnimationsEnabled(bool on) {
        cardAnimationsEnabled_ = on;
        saveViewOption("cardAnimations", on);
        previewsDirty_ = true;
        syncPreviewTimer();
        update();
    }
    bool cardAnimationsEnabled() const { return cardAnimationsEnabled_; }
    void setLabelsOnlyOnHover(bool on) {
        labelsOnlyOnHover_ = on;
        saveViewOption("labelsOnlyOnHover", on);
        update();
    }
    bool labelsOnlyOnHover() const { return labelsOnlyOnHover_; }
    void setShowGrid(bool on) {
        showGrid_ = on;
        saveViewOption("showGrid", on);
        update();
    }
    bool showGrid() const { return showGrid_; }
    void setCompactCards(bool on) {
        compactCards_ = on;
        saveViewOption("compactCards", on);
        update();
    }
    bool compactCards() const { return compactCards_; }
    void nudgeSelection(float dx, float dy) { nudgeSelected(dx, dy); }
    void alignSelection(AlignMode mode) { applyAlignment(mode); }
    void groupSelectedInFrame() { createFrameAroundSelection(); }
    QString nodeError(uint32_t id) const {
        const auto it = nodeErrors_.find(id);
        return it != nodeErrors_.end() ? it->second : QString();
    }
    int errorCount() const { return static_cast<int>(nodeErrors_.size()); }
    int previewCount() const { return static_cast<int>(nodeThumbs_.size()); }
    void setMediaPreviewProvider(std::function<QImage(const std::string&, bool)> provider) {
        mediaPreviewProvider = std::move(provider);
        ++cardCacheRev_;
        previewsDirty_ = true;
        tickPreviews();
    }
    void refreshPreviewsNow() {
        ++cardCacheRev_;
        previewsDirty_ = true;
        rebuildStatuses();
        tickPreviews();
    }
    void paintWith(QPainter& painter) { paintOn(painter); }
    core::NodeGraph rootGraph() const {
        core::NodeGraph assembled = graph_;
        assembled.view.pan_x = static_cast<float>(pan_.x());
        assembled.view.pan_y = static_cast<float>(pan_.y());
        assembled.view.zoom = static_cast<float>(zoom_);
        for (auto it = navStack_.rbegin(); it != navStack_.rend(); ++it) {
            core::NodeGraph parent = it->parentGraph;
            if (core::NodeGraphNode* container = parent.findNode(it->containerId)) {
                if (!container->data.is_object()) container->data = core::json::object();
                container->data["graph"] = assembled.toJson();
            }
            assembled = std::move(parent);
        }
        return assembled;
    }
    void setGraph(const core::NodeGraph& graph) {
        navStack_.clear();
        graph_ = graph;
        pan_ = QPointF(graph_.view.pan_x, graph_.view.pan_y);
        zoom_ = std::clamp(static_cast<double>(graph_.view.zoom), 0.25, 2.5);
        selection_.clear();
        selected_ = 0;
        clearInteractionState();
        clearNodeResources();
        rebuildStatuses();
        syncPreviewTimer();
        if (onSelection_) onSelection_();
        update();
    }
    /// Undo/redo: replace the content but keep the current pan and zoom, and keep the
    /// selection for every node that still exists.
    void applyGraphContent(const core::NodeGraph& graph) {
        navStack_.clear();
        graph_ = graph;
        syncView();
        for (auto it = selection_.begin(); it != selection_.end();) {
            if (graph_.findNode(*it)) ++it;
            else it = selection_.erase(it);
        }
        if (selected_ != 0 && !graph_.findNode(selected_))
            selected_ = selection_.empty() ? 0 : *selection_.begin();
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        clearInteractionState();
        clearNodeResources();
        rebuildStatuses();
        syncPreviewTimer();
        if (onSelection_) onSelection_();
        update();
    }
    void notify() { syncView(); changed(); }
    void refresh() { update(); }

    void saveViewport() { syncView(); changed(); }
    void deleteSelectedNodes() { deleteSelected(); }
    void frameAllNodes() { frameAll(); }
    void frameSelectedNodes() { frameSelected(); }

    void enterContainerById(uint32_t id) {
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            if (graph_.nodes[i].id == id && graph_.nodes[i].type == "container") {
                enterContainerAt(i);
                return;
            }
        }
    }
    void enterContainerAt(size_t index) {
        if (index >= graph_.nodes.size() || graph_.nodes[index].type != "container") return;
        syncView();
        const uint32_t containerId = graph_.nodes[index].id;
        core::NodeGraph child;
        const core::json& data = graph_.nodes[index].data;
        if (data.is_object()) {
            const auto graphIt = data.find("graph");
            if (graphIt != data.end() && graphIt->is_object())
                child = core::NodeGraph::fromJson(*graphIt);
        }
        navStack_.push_back(NavFrame{graph_, containerId});
        graph_ = std::move(child);
        pan_ = QPointF(graph_.view.pan_x, graph_.view.pan_y);
        zoom_ = std::clamp(static_cast<double>(graph_.view.zoom), 0.25, 2.5);
        clearInteractionState();
        clearNodeResources();
        rebuildStatuses();
        syncPreviewTimer();
        update();
        if (onSelection_) onSelection_();
    }
    void exitContainer() {
        if (!navStack_.empty()) exitContainerOne();
    }
    void exitToRoot() {
        while (!navStack_.empty()) exitContainerOne();
    }
    void exitToLevel(size_t level) {
        while (navStack_.size() > level) exitContainerOne();
    }

    QPointF toGraph(const QPoint& screen) const {
        return (QPointF(screen) - pan_) / zoom_;
    }
    QPointF graphPositionAt(const QPoint& localScreen) const { return toGraph(localScreen); }
    QPointF toScreen(const QPointF& graph) const { return graph * zoom_ + pan_; }
    QTransform viewTransform() const {
        QTransform transform;
        transform.translate(pan_.x(), pan_.y());
        transform.scale(zoom_, zoom_);
        return transform;
    }

    void syncView() {
        graph_.view.pan_x = static_cast<float>(pan_.x());
        graph_.view.pan_y = static_cast<float>(pan_.y());
        graph_.view.zoom = static_cast<float>(zoom_);
    }

protected:
    void paintEvent(QPaintEvent*) override { paint(); }

    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        layoutOptionsButton();
    }

    void beginPan(const QPoint& screen) {
        panning_ = true;
        panStartScreen_ = screen;
        panStart_ = pan_;
        setCursor(Qt::ClosedHandCursor);
    }

    void finishMarquee() {
        const QPointF a = toGraph(marqueeStartScreen_);
        const QPointF b = toGraph(marqueeEndScreen_);
        const QRectF area = QRectF(a, b).normalized();
        std::unordered_set<uint32_t> picked;
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            if (nodeRect(i).intersects(area.toAlignedRect()))
                picked.insert(graph_.nodes[i].id);
        }
        selection_ = std::move(picked);
        selected_ = selection_.empty() ? 0 : *selection_.begin();
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        if (onSelection_) onSelection_();
    }

    QRectF selectionBounds() const {
        QRectF bounds;
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            if (!selection_.count(graph_.nodes[i].id)) continue;
            bounds = bounds.isNull() ? QRectF(nodeRect(i)) : bounds.united(QRectF(nodeRect(i)));
        }
        return bounds;
    }

    void frameRect(const QRectF& bounds) {
        if (bounds.isEmpty()) return;
        const double margin = 48.0;
        const double zoomX = (width() - margin * 2.0) / std::max(1.0, bounds.width());
        const double zoomY = (height() - margin * 2.0) / std::max(1.0, bounds.height());
        zoom_ = std::clamp(std::min({zoomX, zoomY, 1.5}), 0.25, 2.5);
        pan_ = QPointF(width() * 0.5, height() * 0.5) - bounds.center() * zoom_;
        syncView();
        if (viewSaveTimer_) viewSaveTimer_->start(150);
        update();
    }

    void frameAll() {
        QRectF bounds;
        for (size_t i = 0; i < graph_.nodes.size(); ++i)
            bounds = bounds.isNull() ? QRectF(nodeRect(i)) : bounds.united(QRectF(nodeRect(i)));
        frameRect(bounds);
    }

    void frameSelected() {
        const QRectF bounds = selectionBounds();
        if (!bounds.isEmpty()) frameRect(bounds);
    }

    bool nodeLocked(const core::NodeGraphNode& node) const {
        return node.data.is_object() && node.data.value("lock", false);
    }

    bool nodeCollapsed(const core::NodeGraphNode& node) const {
        return node.data.is_object() && node.data.value("collapsed", false);
    }

    static QRect collapseRect(const QRect& nodeRect) {
        return QRect(nodeRect.left() + 6, nodeRect.top() + 8, 12, 14);
    }

    void clearInteractionState() {
        hoverNode_ = -1;
        hoverCable_ = -1;
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        panning_ = false;
        marqueeActive_ = false;
        rightPending_ = false;
        rightMoved_ = false;
        middlePanning_ = false;
        middleCable_ = -1;
        draggingNode_ = -1;
        dragNodes_.clear();
        dragMoved_ = false;
        resizingNode_ = -1;
        midiDragNode_ = -1;
        midiDragNote_ = -1;
        cableDrag_ = false;
        cableRewire_ = -1;
        cableDragTarget_ = PortHit{};
        palettePending_ = false;
    }

    void clearNodeResources() {
        nodeThumbs_.clear();
        cardCache_.clear();
        imageFileCache_.clear();
        nodeErrors_.clear();
        invalidCables_.clear();
        connectedInputs_.clear();
        connectedOutputs_.clear();
        nodeIndexById_.clear();
        ++cardCacheRev_;
        cachedCardRev_ = 0;
        cachedCompiledOk_ = false;
        cachedCompiled_ = core::CompiledGraph{};
        previewsDirty_ = true;
    }

    void purgeNodeResources(uint32_t nodeId) {
        nodeThumbs_.erase(nodeId);
        cardCache_.erase(nodeId);
        nodeErrors_.erase(nodeId);
        if (const core::NodeGraphNode* node = graph_.findNode(nodeId)) {
            if (node->type != "container" || !node->data.is_object()) return;
            const auto graphIt = node->data.find("graph");
            if (graphIt == node->data.end() || !graphIt->is_object()) return;
            const core::NodeGraph child = core::NodeGraph::fromJson(*graphIt);
            for (const core::NodeGraphNode& childNode : child.nodes)
                purgeNestedNodeResources(childNode);
        }
    }

    void purgeNestedNodeResources(const core::NodeGraphNode& node) {
        nodeThumbs_.erase(node.id);
        cardCache_.erase(node.id);
        nodeErrors_.erase(node.id);
        if (node.type != "container" || !node.data.is_object()) return;
        const auto graphIt = node.data.find("graph");
        if (graphIt == node.data.end() || !graphIt->is_object()) return;
        const core::NodeGraph child = core::NodeGraph::fromJson(*graphIt);
        for (const core::NodeGraphNode& childNode : child.nodes)
            purgeNestedNodeResources(childNode);
    }

    void exitContainerOne() {
        if (navStack_.empty()) return;
        syncView();
        NavFrame frame = std::move(navStack_.back());
        navStack_.pop_back();
        core::NodeGraph parent = std::move(frame.parentGraph);
        if (core::NodeGraphNode* container = parent.findNode(frame.containerId)) {
            if (!container->data.is_object()) container->data = core::json::object();
            container->data["graph"] = graph_.toJson();
        }
        graph_ = std::move(parent);
        pan_ = QPointF(graph_.view.pan_x, graph_.view.pan_y);
        zoom_ = std::clamp(static_cast<double>(graph_.view.zoom), 0.25, 2.5);
        clearInteractionState();
        selection_.clear();
        if (graph_.findNode(frame.containerId)) {
            selection_.insert(frame.containerId);
            selected_ = frame.containerId;
        } else {
            selected_ = 0;
        }
        clearNodeResources();
        rebuildStatuses();
        syncPreviewTimer();
        update();
        if (onSelection_) onSelection_();
    }

    static int childNodeCount(const core::NodeGraphNode& node) {
        if (node.type != "container" || !node.data.is_object()) return 0;
        const auto graphIt = node.data.find("graph");
        if (graphIt == node.data.end() || !graphIt->is_object()) return 0;
        const auto nodesIt = graphIt->find("nodes");
        if (nodesIt == graphIt->end() || !nodesIt->is_array()) return 0;
        return static_cast<int>(nodesIt->size());
    }

    static int childCableCount(const core::NodeGraphNode& node) {
        if (node.type != "container" || !node.data.is_object()) return 0;
        const auto graphIt = node.data.find("graph");
        if (graphIt == node.data.end() || !graphIt->is_object()) return 0;
        const auto cablesIt = graphIt->find("cables");
        if (cablesIt == graphIt->end() || !cablesIt->is_array()) return 0;
        return static_cast<int>(cablesIt->size());
    }

    void createFrameAroundSelection() {
        const std::unordered_set<uint32_t> ids = activeSelectionIds();
        QRectF bounds;
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            if (!ids.count(graph_.nodes[i].id) || graph_.nodes[i].type == "frame") continue;
            const QRectF r(nodeRect(i));
            bounds = bounds.isNull() ? r : bounds.united(r);
        }
        if (bounds.isNull()) {
            bounds = QRectF(lastMouseGraph_.x(), lastMouseGraph_.y(), 320.0, 200.0);
        } else {
            bounds = bounds.adjusted(-28.0, -42.0, 28.0, 28.0);
            bounds.setWidth(std::max(180.0, bounds.width()));
            bounds.setHeight(std::max(120.0, bounds.height()));
        }
        const core::NodeTypeSpec* spec = core::findNodeType("frame");
        if (!spec) return;
        core::NodeGraphNode frame;
        frame.id = rootNextNodeId();
        frame.type = "frame";
        frame.x = static_cast<float>(bounds.x());
        frame.y = static_cast<float>(bounds.y());
        frame.width = static_cast<float>(bounds.width());
        frame.height = static_cast<float>(bounds.height());
        frame.params = core::defaultParams(*spec);
        frame.data = core::json::object();
        graph_.nodes.insert(graph_.nodes.begin(), frame);
        selection_.clear();
        selection_.insert(frame.id);
        selected_ = frame.id;
        if (onSelection_) onSelection_();
        changed();
    }

    static float snapCoord(float v) {
        return std::round(v / 24.0f) * 24.0f;
    }

    void nudgeSelected(float dx, float dy) {
        std::unordered_set<uint32_t> ids = activeSelectionIds();
        if (ids.empty()) return;
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            if (!ids.count(graph_.nodes[i].id) || graph_.nodes[i].type != "frame") continue;
            const QRect fRect = nodeRect(i);
            for (size_t j = 0; j < graph_.nodes.size(); ++j) {
                if (i == j || graph_.nodes[j].type == "frame") continue;
                if (fRect.contains(nodeRect(j).center()))
                    ids.insert(graph_.nodes[j].id);
            }
        }
        bool moved = false;
        for (core::NodeGraphNode& node : graph_.nodes) {
            if (!ids.count(node.id) || nodeLocked(node)) continue;
            node.x = std::clamp(node.x + dx, -100000.0f, 100000.0f);
            node.y = std::clamp(node.y + dy, -100000.0f, 100000.0f);
            moved = true;
        }
        if (moved) {
            changed();
            update();
        }
    }

    void applyAlignment(AlignMode mode) {
        const std::unordered_set<uint32_t> ids = activeSelectionIds();
        if (ids.size() < 2) return;
        std::vector<size_t> indices;
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            if (ids.count(graph_.nodes[i].id) && !nodeLocked(graph_.nodes[i]))
                indices.push_back(i);
        }
        if (indices.size() < 2) return;

        float minLeft = 1e9f, maxRight = -1e9f, minTop = 1e9f, maxBottom = -1e9f;
        for (size_t idx : indices) {
            const QRect r = nodeRect(idx);
            minLeft = std::min(minLeft, static_cast<float>(r.left()));
            maxRight = std::max(maxRight, static_cast<float>(r.right()));
            minTop = std::min(minTop, static_cast<float>(r.top()));
            maxBottom = std::max(maxBottom, static_cast<float>(r.bottom()));
        }
        const float midX = 0.5f * (minLeft + maxRight);
        const float midY = 0.5f * (minTop + maxBottom);

        if (mode == AlignMode::DistributeH || mode == AlignMode::DistributeV) {
            if (indices.size() < 3) return;
            const bool horiz = (mode == AlignMode::DistributeH);
            std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
                return horiz ? (graph_.nodes[a].x < graph_.nodes[b].x)
                             : (graph_.nodes[a].y < graph_.nodes[b].y);
            });
            const float firstPos =
                horiz ? graph_.nodes[indices.front()].x : graph_.nodes[indices.front()].y;
            const float lastPos =
                horiz ? graph_.nodes[indices.back()].x : graph_.nodes[indices.back()].y;
            const float step =
                (lastPos - firstPos) / static_cast<float>(indices.size() - 1);
            for (size_t k = 1; k + 1 < indices.size(); ++k) {
                core::NodeGraphNode& n = graph_.nodes[indices[k]];
                const float v = firstPos + step * static_cast<float>(k);
                if (horiz) n.x = snapToGrid_ ? snapCoord(v) : std::round(v);
                else n.y = snapToGrid_ ? snapCoord(v) : std::round(v);
            }
        } else {
            for (size_t idx : indices) {
                core::NodeGraphNode& n = graph_.nodes[idx];
                const QRect r = nodeRect(idx);
                const float w = static_cast<float>(r.width());
                const float h = static_cast<float>(r.height());
                switch (mode) {
                case AlignMode::Left: n.x = minLeft; break;
                case AlignMode::CenterH: n.x = std::round(midX - w * 0.5f); break;
                case AlignMode::Right: n.x = maxRight - w; break;
                case AlignMode::Top: n.y = minTop; break;
                case AlignMode::CenterV: n.y = std::round(midY - h * 0.5f); break;
                case AlignMode::Bottom: n.y = maxBottom - h; break;
                default: break;
                }
            }
        }
        changed();
        update();
    }

    std::unordered_set<uint32_t> activeSelectionIds() const {
        std::unordered_set<uint32_t> ids = selection_;
        if (ids.empty() && selected_ != 0) ids.insert(selected_);
        return ids;
    }

    /// Applies an editor flag (`bypass`, `view`, `lock`, `collapsed`) to the clicked node
    /// and, when it belongs to a multi-selection, to every selected node at once.
    void applyDataFlagToSelection(uint32_t clickedId, const char* key, bool enabled,
                                  bool includeFrames) {
        std::unordered_set<uint32_t> ids = activeSelectionIds();
        if (ids.size() <= 1 || !ids.count(clickedId)) ids = {clickedId};
        bool any = false;
        for (core::NodeGraphNode& node : graph_.nodes) {
            if (!ids.count(node.id)) continue;
            if (!includeFrames && node.type == "frame") continue;
            if (!node.data.is_object()) node.data = core::json::object();
            node.data[key] = enabled;
            any = true;
        }
        if (any) changed();
    }

    /// Gives every node inside a copied Container a fresh globally unique id, remapping
    /// internal cables, exposed parameters and nested boundary port references.
    void remapContainerGraphIds(core::json& data, uint32_t& nextId) {
        if (!data.is_object()) return;
        const auto graphIt = data.find("graph");
        if (graphIt == data.end() || !graphIt->is_object()) return;
        core::json& graph = *graphIt;
        const auto nodesIt = graph.find("nodes");
        if (nodesIt == graph.end() || !nodesIt->is_array()) return;
        std::unordered_map<uint32_t, uint32_t> idMap;
        for (core::json& nodeJson : *nodesIt) {
            if (!nodeJson.is_object()) continue;
            uint32_t oldId = 0;
            if (const auto idIt = nodeJson.find("id");
                idIt != nodeJson.end() && idIt->is_number_integer())
                oldId = static_cast<uint32_t>(idIt->get<long long>());
            const uint32_t newId = nextId++;
            nodeJson["id"] = newId;
            if (oldId != 0) idMap[oldId] = newId;
            if (const auto dataIt = nodeJson.find("data");
                dataIt != nodeJson.end() && dataIt->is_object() &&
                nodeJson.value("type", std::string()) == "container")
                remapContainerGraphIds(*dataIt, nextId);
        }
        if (const auto cablesIt = graph.find("cables");
            cablesIt != graph.end() && cablesIt->is_array()) {
            for (core::json& cable : *cablesIt) {
                if (!cable.is_object()) continue;
                for (const char* key : {"from", "to"}) {
                    const auto it = cable.find(key);
                    if (it == cable.end() || !it->is_number_integer()) continue;
                    const uint32_t oldId = static_cast<uint32_t>(it->get<long long>());
                    const auto mapped = idMap.find(oldId);
                    if (mapped != idMap.end()) *it = mapped->second;
                }
            }
        }
        if (const auto exposedIt = graph.find("exposed");
            exposedIt != graph.end() && exposedIt->is_array()) {
            for (core::json& exposed : *exposedIt) {
                if (!exposed.is_object()) continue;
                const auto it = exposed.find("node");
                if (it == exposed.end() || !it->is_number_integer()) continue;
                const uint32_t oldId = static_cast<uint32_t>(it->get<long long>());
                const auto mapped = idMap.find(oldId);
                if (mapped != idMap.end()) *it = mapped->second;
            }
        }
        for (const char* key : {"inputs", "outputs"}) {
            const auto bindingsIt = data.find(key);
            if (bindingsIt == data.end() || !bindingsIt->is_array()) continue;
            for (core::json& binding : *bindingsIt) {
                if (!binding.is_object()) continue;
                const auto it = binding.find("node");
                if (it == binding.end() || !it->is_number_integer()) continue;
                const uint32_t oldId = static_cast<uint32_t>(it->get<long long>());
                const auto mapped = idMap.find(oldId);
                if (mapped != idMap.end()) *it = mapped->second;
            }
        }
    }

    void copySelection() {
        const std::unordered_set<uint32_t> ids = activeSelectionIds();
        if (ids.empty()) return;
        Clipboard next;
        for (const core::NodeGraphNode& node : graph_.nodes) {
            if (ids.count(node.id)) next.nodes.push_back(node);
        }
        if (next.nodes.empty()) return;
        for (const core::NodeGraphCable& cable : graph_.cables) {
            if (ids.count(cable.from) && ids.count(cable.to))
                next.cables.push_back(cable);
        }
        for (const core::NodeGraphExposed& exp : graph_.exposed) {
            if (ids.count(exp.node)) next.exposed.push_back(exp);
        }
        next.serial = 0;
        clipboard_ = std::move(next);
    }

    void cutSelection() {
        if (activeSelectionIds().empty()) return;
        copySelection();
        deleteSelected();
    }

    void pasteSelection(std::optional<QPointF> anchorPos) {
        if (clipboard_.nodes.empty()) return;
        ++clipboard_.serial;
        float minX = clipboard_.nodes.front().x;
        float minY = clipboard_.nodes.front().y;
        for (const core::NodeGraphNode& n : clipboard_.nodes) {
            minX = std::min(minX, n.x);
            minY = std::min(minY, n.y);
        }
        float dx = 28.0f * static_cast<float>(clipboard_.serial);
        float dy = 28.0f * static_cast<float>(clipboard_.serial);
        if (anchorPos) {
            dx = static_cast<float>(anchorPos->x()) - minX;
            dy = static_cast<float>(anchorPos->y()) - minY;
        }

        uint32_t nextId = rootNextNodeId();
        std::unordered_map<uint32_t, uint32_t> idMap;
        for (const core::NodeGraphNode& src : clipboard_.nodes) {
            core::NodeGraphNode copy = src;
            copy.id = nextId++;
            if (copy.type == "container" && copy.data.is_object())
                remapContainerGraphIds(copy.data, nextId);
            copy.x += dx;
            copy.y += dy;
            idMap[src.id] = copy.id;
            graph_.nodes.push_back(std::move(copy));
        }
        for (const core::NodeGraphCable& cable : clipboard_.cables) {
            const auto from = idMap.find(cable.from);
            const auto to = idMap.find(cable.to);
            if (from == idMap.end() || to == idMap.end()) continue;
            core::NodeGraphCable copy = cable;
            copy.from = from->second;
            copy.to = to->second;
            graph_.cables.push_back(std::move(copy));
        }
        for (const core::NodeGraphExposed& exp : clipboard_.exposed) {
            const auto mapped = idMap.find(exp.node);
            if (mapped == idMap.end()) continue;
            graph_.setExposed(mapped->second, exp.key, true);
        }

        selection_.clear();
        selected_ = 0;
        for (const core::NodeGraphNode& src : clipboard_.nodes) {
            const uint32_t newId = idMap[src.id];
            selection_.insert(newId);
            if (selected_ == 0) selected_ = newId;
        }
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        if (onSelection_) onSelection_();
        changed();
    }

    void duplicateSelection() {
        const std::unordered_set<uint32_t> ids = activeSelectionIds();
        if (ids.empty()) return;
        uint32_t nextId = rootNextNodeId();
        std::unordered_map<uint32_t, uint32_t> copies;
        std::vector<core::NodeGraphNode> pending;
        for (const core::NodeGraphNode& node : graph_.nodes) {
            if (!ids.count(node.id)) continue;
            core::NodeGraphNode copy = node;
            copy.id = nextId++;
            if (copy.type == "container" && copy.data.is_object())
                remapContainerGraphIds(copy.data, nextId);
            copy.x += 28.0f;
            copy.y += 28.0f;
            copies[node.id] = copy.id;
            pending.push_back(std::move(copy));
        }
        for (core::NodeGraphNode& copy : pending)
            graph_.nodes.push_back(std::move(copy));
        std::vector<core::NodeGraphCable> added;
        for (const core::NodeGraphCable& cable : graph_.cables) {
            const auto from = copies.find(cable.from);
            const auto to = copies.find(cable.to);
            if (from == copies.end() || to == copies.end()) continue;
            core::NodeGraphCable copy = cable;
            copy.from = from->second;
            copy.to = to->second;
            added.push_back(std::move(copy));
        }
        graph_.cables.insert(graph_.cables.end(), added.begin(), added.end());
        std::vector<core::NodeGraphExposed> addedExposed;
        for (const core::NodeGraphExposed& exp : graph_.exposed) {
            const auto mapped = copies.find(exp.node);
            if (mapped == copies.end()) continue;
            addedExposed.push_back(core::NodeGraphExposed{mapped->second, exp.key});
        }
        for (const core::NodeGraphExposed& exp : addedExposed)
            graph_.setExposed(exp.node, exp.key, true);

        selection_.clear();
        for (const auto& [oldId, newId] : copies) {
            (void)oldId;
            selection_.insert(newId);
        }
        selected_ = selection_.empty() ? 0 : *selection_.begin();
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        if (onSelection_) onSelection_();
        changed();
    }

    void deleteSelected() {
        std::unordered_set<uint32_t> ids;
        for (uint32_t id : activeSelectionIds()) {
            const core::NodeGraphNode* node = graph_.findNode(id);
            if (node && !nodeLocked(*node)) ids.insert(id);
        }
        if (ids.empty()) return;
        for (uint32_t id : ids) purgeNodeResources(id);
        graph_.nodes.erase(std::remove_if(graph_.nodes.begin(), graph_.nodes.end(),
                                          [&](const core::NodeGraphNode& n) {
                                              return ids.count(n.id) != 0;
                                          }),
                           graph_.nodes.end());
        graph_.cables.erase(std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                                           [&](const core::NodeGraphCable& c) {
                                               return ids.count(c.from) != 0 ||
                                                      ids.count(c.to) != 0;
                                           }),
                            graph_.cables.end());
        graph_.exposed.erase(std::remove_if(graph_.exposed.begin(), graph_.exposed.end(),
                                            [&](const core::NodeGraphExposed& e) {
                                                return ids.count(e.node) != 0;
                                            }),
                             graph_.exposed.end());
        selection_.clear();
        selected_ = 0;
        selectedCable_ = -1;
        if (onSelection_) onSelection_();
        changed();
    }

    void disconnectSelection() {
        std::unordered_set<uint32_t> ids = selection_;
        if (ids.empty() && selected_ != 0) ids.insert(selected_);
        if (ids.empty()) return;
        graph_.cables.erase(std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                                           [&](const core::NodeGraphCable& c) {
                                               return ids.count(c.from) != 0 ||
                                                      ids.count(c.to) != 0;
                                           }),
                            graph_.cables.end());
        changed();
    }

    void showContextMenu(const QPoint& pos, const QPoint& global) {
        QMenu menu(this);
        const int nodeIndex = hitNode(pos);
        const int cableIndex = nodeIndex < 0 ? cableAt(pos) : -1;
        if (nodeIndex >= 0) {
            const uint32_t id = graph_.nodes[static_cast<size_t>(nodeIndex)].id;
            if (!selection_.count(id)) {
                selection_.clear();
                selection_.insert(id);
                selected_ = id;
                if (onSelection_) onSelection_();
            }
            const core::NodeGraphNode& node = graph_.nodes[static_cast<size_t>(nodeIndex)];
            const size_t selectedCount = activeSelectionIds().size();
            const QString multiSuffix =
                selectedCount > 1 ? QStringLiteral(" (%1 selected)").arg(selectedCount)
                                  : QString();
            if (node.type == "container") {
                QAction* enter = menu.addAction(QStringLiteral("Enter Container"));
                connect(enter, &QAction::triggered, this, [this, id] {
                    enterContainerById(id);
                });
                menu.addSeparator();
            }
            if (node.type == "camera3d" || node.type == "light3d") {
                QAction* openEditor = menu.addAction(
                    node.type == "camera3d" ? QStringLiteral("Open Camera View...")
                                            : QStringLiteral("Open Light Editor..."));
                const std::string nodeType = node.type;
                connect(openEditor, &QAction::triggered, this, [this, id, nodeType] {
                    if (onOpen3DEditor_) onOpen3DEditor_(nodeType, id);
                });
                menu.addSeparator();
            }
            QAction* bypass = menu.addAction(QStringLiteral("Bypass") + multiSuffix);
            bypass->setCheckable(true);
            bypass->setChecked(node.data.is_object() && node.data.value("bypass", false));
            connect(bypass, &QAction::triggered, this, [this, id](bool on) {
                applyDataFlagToSelection(id, "bypass", on, false);
            });
            QAction* viewPreview = menu.addAction(QStringLiteral("View preview") + multiSuffix);
            viewPreview->setCheckable(true);
            viewPreview->setChecked(node.data.is_object() && node.data.value("view", false));
            connect(viewPreview, &QAction::triggered, this, [this, id](bool on) {
                applyDataFlagToSelection(id, "view", on, false);
            });
            QAction* lock = menu.addAction(QStringLiteral("Lock node") + multiSuffix);
            lock->setToolTip(QStringLiteral("Prevent moving, resizing, nudging and deleting selected nodes"));
            lock->setCheckable(true);
            lock->setChecked(node.data.is_object() && node.data.value("lock", false));
            connect(lock, &QAction::triggered, this, [this, id](bool on) {
                applyDataFlagToSelection(id, "lock", on, true);
            });
            if (node.type != "frame") {
                QAction* collapse = menu.addAction(QStringLiteral("Collapse body") + multiSuffix);
                collapse->setCheckable(true);
                collapse->setChecked(nodeCollapsed(node));
                connect(collapse, &QAction::triggered, this, [this, id](bool on) {
                    applyDataFlagToSelection(id, "collapsed", on, false);
                });
                (void)collapse;
            }
            if (activeSelectionIds().size() >= 1 && node.type != "frame") {
                QAction* frameSel = menu.addAction(QStringLiteral("Group in frame"));
                connect(frameSel, &QAction::triggered, this,
                        [this] { createFrameAroundSelection(); });
            }
            menu.addSeparator();
            QAction* copyAct = menu.addAction(QStringLiteral("Copy (Ctrl+C)"));
            connect(copyAct, &QAction::triggered, this, [this] { copySelection(); });
            QAction* cutAct = menu.addAction(QStringLiteral("Cut (Ctrl+X)"));
            connect(cutAct, &QAction::triggered, this, [this] { cutSelection(); });
            QAction* pasteAct = menu.addAction(QStringLiteral("Paste (Ctrl+V)"));
            pasteAct->setEnabled(!clipboard_.nodes.empty());
            connect(pasteAct, &QAction::triggered, this,
                    [this] { pasteSelection(std::nullopt); });
            QAction* duplicate = menu.addAction(QStringLiteral("Duplicate (Ctrl+D)"));
            connect(duplicate, &QAction::triggered, this, [this] { duplicateSelection(); });
            if (activeSelectionIds().size() >= 2) {
                QMenu* alignMenu = menu.addMenu(QStringLiteral("Align & Distribute"));
                auto addAlign = [&](const QString& label, AlignMode mode, bool need3 = false) {
                    QAction* act = alignMenu->addAction(label);
                    if (need3 && activeSelectionIds().size() < 3) act->setEnabled(false);
                    connect(act, &QAction::triggered, this,
                            [this, mode] { applyAlignment(mode); });
                };
                addAlign(QStringLiteral("Align Left"), AlignMode::Left);
                addAlign(QStringLiteral("Align Horizontal Center"), AlignMode::CenterH);
                addAlign(QStringLiteral("Align Right"), AlignMode::Right);
                alignMenu->addSeparator();
                addAlign(QStringLiteral("Align Top"), AlignMode::Top);
                addAlign(QStringLiteral("Align Vertical Center"), AlignMode::CenterV);
                addAlign(QStringLiteral("Align Bottom"), AlignMode::Bottom);
                alignMenu->addSeparator();
                addAlign(QStringLiteral("Distribute Horizontally"), AlignMode::DistributeH, true);
                addAlign(QStringLiteral("Distribute Vertically"), AlignMode::DistributeV, true);
            }
            QAction* disconnect = menu.addAction(QStringLiteral("Disconnect wires"));
            connect(disconnect, &QAction::triggered, this,
                    [this] { disconnectSelection(); });
            QAction* remove = menu.addAction(QStringLiteral("Delete"));
            connect(remove, &QAction::triggered, this, [this] { deleteSelected(); });
        } else if (cableIndex >= 0) {
            selectedCable_ = cableIndex;
            update();
            QAction* disconnect = menu.addAction(QStringLiteral("Disconnect wire"));
            connect(disconnect, &QAction::triggered, this, [this, cableIndex] {
                if (cableIndex < 0 ||
                    cableIndex >= static_cast<int>(graph_.cables.size()))
                    return;
                graph_.cables.erase(graph_.cables.begin() + cableIndex);
                selectedCable_ = -1;
                changed();
            });
        } else {
            if (!navStack_.empty()) {
                QAction* exit = menu.addAction(QStringLiteral("Exit Container (Up)"));
                connect(exit, &QAction::triggered, this, [this] { exitContainerOne(); });
                menu.addSeparator();
            }
            QMenu* add = menu.addMenu(QStringLiteral("Add node"));
            std::unordered_map<core::NodeCategory, QMenu*> groups;
            for (const core::NodeCategory category : kCategoryOrder) {
                QMenu* group = add->addMenu(categoryTitle(category));
                group->setIcon(categoryDot(category));
                groups.emplace(category, group);
            }
            for (const core::NodeTypeSpec& spec : core::nodeTypeSpecs()) {
                if (clipGraphMode_ && !nodeAllowedInClipGraph(spec)) continue;
                QMenu* group = groups.count(spec.category) ? groups[spec.category] : add;
                QAction* action = group->addAction(categoryDot(spec.category),
                                                   QString::fromStdString(spec.label));
                const QString type = QString::fromStdString(spec.type);
                connect(action, &QAction::triggered, this, [this, type, pos] {
                    if (onAddNode_) onAddNode_(type, QPointF(pos));
                });
            }
            if (!clipboard_.nodes.empty()) {
                menu.addSeparator();
                QAction* pasteHere = menu.addAction(QStringLiteral("Paste (Ctrl+V)"));
                connect(pasteHere, &QAction::triggered, this,
                        [this, pos] { pasteSelection(QPointF(pos)); });
            }
            menu.addSeparator();
            QAction* addFrameHere = menu.addAction(QStringLiteral("Add Group Frame"));
            connect(addFrameHere, &QAction::triggered, this, [this, pos] {
                if (onAddNode_) onAddNode_(QStringLiteral("frame"), QPointF(pos));
            });
        }
        menu.exec(global);
    }

    void mousePressEvent(QMouseEvent* event) override {
        setFocus(Qt::MouseFocusReason);
        const QPoint screen = event->pos();
        const QPoint pos = toGraph(screen).toPoint();
        if (event->button() == Qt::LeftButton) {
            for (const BreadcrumbHit& hit : breadcrumbHits_) {
                if (hit.rect.contains(screen)) {
                    exitToLevel(hit.level);
                    return;
                }
            }
        }

        if (event->button() == Qt::RightButton) {
            rightPending_ = true;
            rightMoved_ = false;
            rightPressScreen_ = screen;
            rightPressNode_ = hitNode(pos);
            rightPressCable_ = rightPressNode_ < 0 ? cableAt(pos) : -1;
            return;
        }
        if (event->button() == Qt::MiddleButton) {
            middlePressScreen_ = screen;
            middleCable_ = cableAt(pos);
            if (middleCable_ < 0) {
                beginPan(screen);
            } else {
                middlePanning_ = true;
            }
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        if (spaceHeld_) {
            beginPan(screen);
            return;
        }

        const int flagsNode = hitNode(pos);
        if (flagsNode >= 0) {
            const QRect rect = nodeRect(static_cast<size_t>(flagsNode));
            core::NodeGraphNode& fNode = graph_.nodes[static_cast<size_t>(flagsNode)];
            if (fNode.type != "frame" && collapseRect(rect).contains(pos)) {
                applyDataFlagToSelection(fNode.id, "collapsed", !nodeCollapsed(fNode), false);
                return;
            }
            if (fNode.type != "frame") {
                const char* keys[] = {"bypass", "view", "lock"};
                for (int f = 0; f < 3; ++f) {
                    if (!flagRect(rect, f).contains(pos)) continue;
                    const bool current =
                        fNode.data.is_object() && fNode.data.value(keys[f], false);
                    applyDataFlagToSelection(fNode.id, keys[f], !current, f == 2);
                    return;
                }
            }
        }

        const PortHit port = hitPort(pos);
        if (cableDrag_ && port.valid && !port.output) {
            connectPorts(port);
            cableDrag_ = false;
            cableDragTarget_ = PortHit{};
            update();
            return;
        }
        if (cableDrag_ && !port.valid) {
            cableDrag_ = false;
            cableDragTarget_ = PortHit{};
            update();
            return;
        }
        if (port.valid && port.output) {
            cableDrag_ = true;
            cableRewire_ = -1;
            cableDragTarget_ = PortHit{};
            cableFromNode_ = graph_.nodes[port.nodeIndex].id;
            cableFromPort_ = port.port;
            cableTo_ = toGraph(screen);
            update();
            return;
        }

        const int cableIndex = hoverCable_ >= 0 ? hoverCable_ : cableAt(pos);
        if (cableIndex >= 0 && cableIndex < static_cast<int>(graph_.cables.size())) {
            const core::NodeGraphCable cable = graph_.cables[static_cast<size_t>(cableIndex)];
            selectedCable_ = cableIndex;
            selection_.clear();
            selected_ = 0;
            selectedNoteNode_ = 0;
            selectedNote_ = -1;
            if (onSelection_) onSelection_();
            // Pressing a wire and dragging pulls its source end, so the cable can be
            // repointed to another input instead of just sitting there highlighted.
            cableDrag_ = true;
            cableDragTarget_ = PortHit{};
            cableRewire_ = cableIndex;
            cableRewireCable_ = cable;
            cableFromNode_ = cable.from;
            cableFromPort_ = cable.from_port;
            cableTo_ = toGraph(screen);
            update();
            return;
        }

        for (size_t i = graph_.nodes.size(); i-- > 0;) {
            if (graph_.nodes[i].type != "frame" && nodeCollapsed(graph_.nodes[i])) continue;
            if (nodeLocked(graph_.nodes[i])) continue;
            const QRect r = nodeRect(i);
            if (QRect(r.right() - 14, r.bottom() - 14, 14, 14).contains(pos)) {
                resizingNode_ = static_cast<int>(i);
                resizeStart_ = pos;
                resizeStartW_ = r.width();
                resizeStartH_ = r.height();
                return;
            }
        }

        const int nodeIndex = hitNode(pos);
        if (nodeIndex >= 0) {
            selectedCable_ = -1;
            const uint32_t id = graph_.nodes[nodeIndex].id;
            const bool additive =
                event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier);
            if (additive) {
                if (selection_.count(id))
                    selection_.erase(id);
                else
                    selection_.insert(id);
                if (selection_.empty())
                    selected_ = 0;
                else if (!selection_.count(id))
                    selected_ = *selection_.begin();
                else
                    selected_ = id;
                selectedNoteNode_ = 0;
                selectedNote_ = -1;
                if (onSelection_) onSelection_();
                update();
                return;
            }
            if (!selection_.count(id)) {
                selection_.clear();
                selection_.insert(id);
                selectedNoteNode_ = 0;
                selectedNote_ = -1;
            }
            selected_ = id;
            if (onSelection_) onSelection_();

            core::NodeGraphNode& node = graph_.nodes[nodeIndex];
            if (node.type == "midi_clip") {
                const QRect grid = midiGridRect(nodeRect(nodeIndex));
                if (grid.contains(pos)) {
                    const int steps = midiSteps(node);
                    const auto [low, high] = midiPitchRange(node);
                    const int pitches = high - low + 1;
                    const double stepWidth = static_cast<double>(grid.width()) / steps;
                    const double rowHeight = static_cast<double>(grid.height()) / pitches;
                    int step = static_cast<int>((pos.x() - grid.left()) / stepWidth);
                    int row = static_cast<int>((pos.y() - grid.top()) / rowHeight);
                    step = std::clamp(step, 0, steps - 1);
                    row = std::clamp(row, 0, pitches - 1);
                    const int pitch = high - row;
                    std::vector<MidiNote> notes = midiNotes(node);
                    int hit = hitMidiNote(node, grid, pos);
                    if (hit < 0) {
                        MidiNote note;
                        note.pitch = pitch;
                        note.start = step / 4.0;
                        note.length = 0.25;
                        notes.push_back(note);
                        hit = static_cast<int>(notes.size()) - 1;
                        writeMidiNotes(node, notes);
                        selectedNoteNode_ = node.id;
                        selectedNote_ = hit;
                        midiDragNode_ = static_cast<int>(nodeIndex);
                        midiDragNote_ = hit;
                        midiDragStepOffset_ = step;
                        midiDragPitchOffset_ = pitch;
                        changed();
                        return;
                    }
                    const MidiNote& note = notes[static_cast<size_t>(hit)];
                    const int noteStep = static_cast<int>(std::lround(note.start * 4.0));
                    selectedNoteNode_ = node.id;
                    selectedNote_ = hit;
                    midiDragNode_ = static_cast<int>(nodeIndex);
                    midiDragNote_ = hit;
                    midiDragStepOffset_ = step - noteStep;
                    midiDragPitchOffset_ = pitch - note.pitch;
                    update();
                    return;
                }
            }

            if (node.type == "drum_sequencer" && !nodeCollapsed(node)) {
                const QRect rect = nodeRect(nodeIndex);
                const int topY = rect.top() + kNodeHeader + 4 + 3 * kPortRow;
                const int botY = rect.bottom() - kNodeFooter - 4;
                if (botY - topY >= 32) {
                    const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
                    const QRect infoRow(box.left() + 6, box.top() + 2, box.width() - 12, 13);
                    const int labelW = 18;
                    const QRect gridRect(box.left() + 6 + labelW, infoRow.bottom() + 3,
                                         box.width() - 12 - labelW,
                                         std::max(16, box.bottom() - infoRow.bottom() - 6));
                    if (gridRect.contains(pos)) {
                        core::DrumSequencerConfig cfg =
                            core::drumSequencerConfigFromJson(node.params, node.data);
                        core::DrumSequencerEngine eng;
                        eng.configure(cfg);
                        const int cols = std::clamp(eng.numSteps(), 1, 32);
                        const int rows = std::clamp(eng.numRows(), 1, 16);
                        const double cellW = static_cast<double>(gridRect.width()) / cols;
                        const double cellH = static_cast<double>(gridRect.height()) / rows;
                        const int col = std::clamp(
                            static_cast<int>((pos.x() - gridRect.left()) / cellW), 0, cols - 1);
                        const int drawRow = std::clamp(
                            static_cast<int>((pos.y() - gridRect.top()) / cellH), 0, rows - 1);
                        const int row = (rows - 1) - drawRow;
                        const float cur = eng.getCell(col, row);
                        const float strength = core::stepVelocityLevel(cfg.velocity_type);
                        const float next =
                            (std::fabs(cur - strength) > 0.05f && cur < 0.01f) ? strength : 0.0f;
                        eng.setCell(col, row, next);
                        node.params["pattern_style"] = "custom_grid";
                        core::drumSequencerGridToJson(eng.config(), node.data);
                        changed();
                        if (onSelection_) onSelection_();
                        update();
                        return;
                    }
                }
            }
            if (node.type == "drum_player" && !nodeCollapsed(node)) {
                const QRect rect = nodeRect(nodeIndex);
                const int topY = rect.top() + kNodeHeader + 4 + 4 * kPortRow;
                const int botY = rect.bottom() - kNodeFooter - 4;
                if (botY - topY >= 32) {
                    const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
                    const QRect gridRect(box.left() + 6, box.top() + 16, box.width() - 12,
                                         std::max(16, box.height() - 20));
                    if (gridRect.contains(pos)) {
                        const int gx = std::clamp(
                            (pos.x() - gridRect.left()) * 4 / std::max(1, gridRect.width()), 0, 3);
                        const int gy = std::clamp(
                            (pos.y() - gridRect.top()) * 4 / std::max(1, gridRect.height()), 0, 3);
                        const int padIdx = gx + (3 - gy) * 4;
                        if (!node.data.is_object()) node.data = core::json::object();
                        node.data["selected_pad"] = padIdx;
                        if (onSelection_) onSelection_();
                        update();
                        return;
                    }
                }
            }

            if (nodeLocked(node)) {
                draggingNode_ = -1;
                update();
                return;
            }
            dragStartGraph_ = toGraph(screen);
            dragNodes_.clear();
            std::unordered_set<uint32_t> movingIds = selection_;
            for (size_t i = 0; i < graph_.nodes.size(); ++i) {
                if (!selection_.count(graph_.nodes[i].id) || graph_.nodes[i].type != "frame")
                    continue;
                const QRect fRect = nodeRect(i);
                for (size_t j = 0; j < graph_.nodes.size(); ++j) {
                    if (i == j || graph_.nodes[j].type == "frame") continue;
                    if (fRect.contains(nodeRect(j).center()))
                        movingIds.insert(graph_.nodes[j].id);
                }
            }
            for (size_t i = 0; i < graph_.nodes.size(); ++i) {
                if (!movingIds.count(graph_.nodes[i].id)) continue;
                dragNodes_.emplace_back(static_cast<int>(i), graph_.nodes[i].x,
                                        graph_.nodes[i].y);
            }
            draggingNode_ = nodeIndex;
            dragMoved_ = false;
            pausePreviewsForDrag();
            update();
            return;
        }

        if (event->modifiers() & Qt::ShiftModifier) {
            marqueeActive_ = true;
            marqueeStartScreen_ = screen;
            marqueeEndScreen_ = screen;
            update();
            return;
        }

        selection_.clear();
        selected_ = 0;
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        if (onSelection_) onSelection_();
        beginPan(screen);
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) {
            QWidget::mouseDoubleClickEvent(event);
            return;
        }
        const QPoint pos = toGraph(event->position().toPoint()).toPoint();
        const int hit = hitNode(pos);
        if (hit >= 0 && hit < static_cast<int>(graph_.nodes.size()) &&
            graph_.nodes[static_cast<size_t>(hit)].type == "container") {
            const QRect rect = nodeRect(static_cast<size_t>(hit));
            bool onHeaderControl = collapseRect(rect).contains(pos) || hitPort(pos).valid;
            for (int f = 0; f < 3 && !onHeaderControl; ++f)
                onHeaderControl = flagRect(rect, f).contains(pos);
            if (!onHeaderControl) {
                enterContainerAt(static_cast<size_t>(hit));
                return;
            }
        }
        if (hit >= 0 || cableAt(pos) >= 0 || !onOpenPalette_) {
            QWidget::mouseDoubleClickEvent(event);
            return;
        }
        // The second press of a double-click already started a pan; drop it so the
        // canvas does not keep dragging behind the popup.
        panning_ = false;
        middlePanning_ = false;
        marqueeActive_ = false;
        cableDrag_ = false;
        rightPending_ = false;
        setCursor(spaceHeld_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
        update();
        // Opening here would lose: the release that finishes the double-click arrives
        // right after this event, and a Qt::Popup closes when a press that started
        // outside it releases. Open on that release instead.
        palettePending_ = true;
        palettePendingPos_ = QPointF(pos);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const QPoint screen = event->pos();
        const QPoint pos = toGraph(screen).toPoint();
        lastMouseGraph_ = toGraph(screen);

        if (rightPending_) {
            if (!rightMoved_ &&
                (screen - rightPressScreen_).manhattanLength() > 4) {
                rightMoved_ = true;
                if (rightPressNode_ < 0 && rightPressCable_ < 0) {
                    marqueeActive_ = true;
                    marqueeStartScreen_ = rightPressScreen_;
                    marqueeEndScreen_ = screen;
                }
            }
            if (marqueeActive_) {
                marqueeEndScreen_ = screen;
                update();
                return;
            }
        }
        if (panning_) {
            pan_ = panStart_ + QPointF(screen - panStartScreen_);
            update();
            return;
        }
        if (middlePanning_) {
            if ((screen - middlePressScreen_).manhattanLength() > 4) {
                panning_ = true;
                panStartScreen_ = screen;
                panStart_ = pan_;
                middlePanning_ = false;
                setCursor(Qt::ClosedHandCursor);
            }
            return;
        }
        if (cableDrag_) {
            cableDragTarget_ = hitPort(pos);
            cableTo_ = cableDragTarget_.valid ? portCenter(cableDragTarget_)
                                              : toGraph(screen);
            const int dragHover = cableDragTarget_.valid ? cableDragTarget_.nodeIndex : -1;
            if (dragHover != hoverNode_) {
                hoverNode_ = dragHover;
                hoverCable_ = -1;
            }
            update();
            return;
        }
        if (resizingNode_ >= 0 && resizingNode_ < static_cast<int>(graph_.nodes.size())) {
            core::NodeGraphNode& node = graph_.nodes[resizingNode_];
            const QPoint delta = pos - resizeStart_;
            node.width = std::clamp(static_cast<float>(resizeStartW_ + delta.x()),
                                    static_cast<float>(kNodeMinWidth),
                                    static_cast<float>(kCanvasWidth));
            node.height = std::clamp(static_cast<float>(resizeStartH_ + delta.y()),
                                     static_cast<float>(kNodeMinHeight),
                                     static_cast<float>(kCanvasHeight));
            update();
            return;
        }
        if (midiDragNode_ >= 0 && midiDragNode_ < static_cast<int>(graph_.nodes.size()) &&
            midiDragNote_ >= 0) {
            core::NodeGraphNode& node = graph_.nodes[midiDragNode_];
            const QRect grid = midiGridRect(nodeRect(midiDragNode_));
            const int steps = midiSteps(node);
            const auto [low, high] = midiPitchRange(node);
            const int pitches = high - low + 1;
            const double stepWidth = static_cast<double>(grid.width()) / steps;
            const double rowHeight = static_cast<double>(grid.height()) / pitches;
            int step = static_cast<int>((pos.x() - grid.left()) / stepWidth) -
                       midiDragStepOffset_;
            int row = static_cast<int>((pos.y() - grid.top()) / rowHeight) +
                      midiDragPitchOffset_;
            step = std::clamp(step, 0, steps - 1);
            row = std::clamp(row, 0, pitches - 1);
            std::vector<MidiNote> notes = midiNotes(node);
            if (midiDragNote_ < static_cast<int>(notes.size())) {
                MidiNote& note = notes[static_cast<size_t>(midiDragNote_)];
                note.start = step / 4.0;
                note.pitch = std::clamp(high - row, low, high);
                writeMidiNotes(node, notes);
                update();
            }
            return;
        }
        if (draggingNode_ >= 0) {
            const QPointF delta = toGraph(screen) - dragStartGraph_;
            if (delta.manhattanLength() > 0.01) dragMoved_ = true;
            const bool snapNow =
                snapToGrid_ && !(event->modifiers() & Qt::AltModifier);
            for (const auto& [index, startX, startY] : dragNodes_) {
                if (index < 0 || index >= static_cast<int>(graph_.nodes.size())) continue;
                core::NodeGraphNode& node = graph_.nodes[static_cast<size_t>(index)];
                if (nodeLocked(node)) continue;
                float nx = std::clamp(startX + static_cast<float>(delta.x()), -100000.0f,
                                      100000.0f);
                float ny = std::clamp(startY + static_cast<float>(delta.y()), -100000.0f,
                                      100000.0f);
                if (snapNow) {
                    nx = snapCoord(nx);
                    ny = snapCoord(ny);
                }
                node.x = nx;
                node.y = ny;
            }
            update();
            return;
        }

        const int hover = hitNode(pos);
        if (hover != hoverNode_) {
            hoverNode_ = hover;
            update();
        }
        QString tip;
        bool overFlag = false;
        if (hover >= 0 && hover < static_cast<int>(graph_.nodes.size())) {
            const QRect rect = nodeRect(static_cast<size_t>(hover));
            for (int f = 0; f < 3; ++f) {
                if (flagRect(rect, f).contains(pos)) {
                    overFlag = true;
                    tip = f == 0 ? QStringLiteral("B ? Bypass node processing (pass-through)")
                                 : f == 1 ? QStringLiteral("V ? View live preview on node card")
                                          : QStringLiteral("L ? Lock node (no move / resize / delete)");
                    break;
                }
            }
            if (tip.isEmpty()) {
                const uint32_t hid = graph_.nodes[static_cast<size_t>(hover)].id;
                const auto errIt = nodeErrors_.find(hid);
                if (errIt != nodeErrors_.end()) tip = errIt->second;
            }
        }
        if (tip != toolTip()) setToolTip(tip);
        const int cable = hover < 0 ? cableAt(pos) : -1;
        if (cable != hoverCable_) {
            hoverCable_ = cable;
            update();
        }
        if (hitPort(pos).valid) {
            setCursor(Qt::CrossCursor);
        } else if (overFlag) {
            setCursor(Qt::PointingHandCursor);
        } else if (cable >= 0) {
            setCursor(Qt::PointingHandCursor);
        } else if (spaceHeld_) {
            setCursor(Qt::OpenHandCursor);
        } else {
            setCursor(Qt::ArrowCursor);
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        const QPoint screen = event->pos();
        const QPoint pos = toGraph(screen).toPoint();

        if (event->button() == Qt::RightButton) {
            rightPending_ = false;
            if (marqueeActive_) {
                marqueeActive_ = false;
                finishMarquee();
                update();
                return;
            }
            showContextMenu(pos, event->globalPosition().toPoint());
            return;
        }
        if (event->button() == Qt::MiddleButton) {
            if (!panning_ && middleCable_ >= 0 && cableAt(pos) == middleCable_) {
                graph_.cables.erase(graph_.cables.begin() + middleCable_);
                selectedCable_ = -1;
                changed();
            }
            panning_ = false;
            middlePanning_ = false;
            middleCable_ = -1;
            setCursor(spaceHeld_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
            return;
        }
        if (event->button() != Qt::LeftButton) return;

        if (palettePending_) {
            palettePending_ = false;
            if (onOpenPalette_) onOpenPalette_(palettePendingPos_);
            update();
            return;
        }

        if (panning_) {
            panning_ = false;
            setCursor(spaceHeld_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
            if (viewSaveTimer_) viewSaveTimer_->start(150);
            return;
        }
        if (marqueeActive_) {
            marqueeActive_ = false;
            finishMarquee();
            update();
            return;
        }
        if (cableDrag_) {
            const PortHit target = hitPort(pos);
            const bool rewiring = cableRewire_ >= 0;
            const core::NodeGraphCable previous = cableRewireCable_;
            bool connectedOk = false;
            if (target.valid && !target.output) connectedOk = connectPorts(target);
            selectedCable_ = -1;
            if (rewiring && connectedOk && target.nodeIndex < graph_.nodes.size()) {
                const uint32_t targetId = graph_.nodes[target.nodeIndex].id;
                const bool sameTarget =
                    previous.to == targetId && previous.to_port == target.port;
                if (!sameTarget) {
                    // Only drop the old segment after the new connection compiled cleanly;
                    // a rejected rewire must never leave the source unwired.
                    graph_.cables.erase(
                        std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                                       [&](const core::NodeGraphCable& c) {
                                           return c.from == previous.from &&
                                                  c.from_port == previous.from_port &&
                                                  c.to == previous.to &&
                                                  c.to_port == previous.to_port;
                                       }),
                        graph_.cables.end());
                    changed();
                }
            }
            cableDrag_ = false;
            cableDragTarget_ = PortHit{};
            cableRewire_ = -1;
            cableRewireCable_ = core::NodeGraphCable{};
            update();
            return;
        }
        if (resizingNode_ >= 0) {
            resizingNode_ = -1;
            changed();
            return;
        }
        if (midiDragNode_ >= 0) {
            midiDragNode_ = -1;
            midiDragNote_ = -1;
            changed();
            return;
        }
        if (draggingNode_ >= 0) {
            // Moving a node never rewires cables by itself: dropping a node over a wire
            // must not silently splice it into that chain (route stability).
            draggingNode_ = -1;
            dragNodes_.clear();
            if (dragMoved_) changed();
            dragMoved_ = false;
            resumePreviewsAfterDrag();
            return;
        }
    }

    void wheelEvent(QWheelEvent* event) override {
        const QPoint screen = event->position().toPoint();
        const QPointF anchor = toGraph(screen);
        int wheelDelta = event->angleDelta().y();
        double rawDelta = static_cast<double>(wheelDelta);
        if (wheelDelta == 0 && event->pixelDelta().y() != 0) {
            // macOS high-resolution trackpads can report only pixelDelta for a gesture.
            const int pixelY = event->pixelDelta().y();
            wheelDelta = pixelY > 0 ? 1 : -1;
            rawDelta = static_cast<double>(pixelY);
        }
        const double factor = std::pow(1.0016, rawDelta);
        if (wheelDelta > 0) {
            // Zooming in over a Container card at high zoom enters its nested graph.
            const QPoint pos = anchor.toPoint();
            const int hover = hitNode(pos);
            if (hover >= 0 && hover < static_cast<int>(graph_.nodes.size()) &&
                graph_.nodes[static_cast<size_t>(hover)].type == "container" &&
                zoom_ >= 2.0) {
                enterContainerAt(static_cast<size_t>(hover));
                event->accept();
                return;
            }
        }
        zoom_ = std::clamp(zoom_ * factor, 0.25, 2.5);
        pan_ = QPointF(screen) - anchor * zoom_;
        syncView();
        if (viewSaveTimer_) viewSaveTimer_->start(200);
        update();
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape && !navStack_.empty()) {
            exitContainerOne();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Space) {
            spaceHeld_ = true;
            setCursor(Qt::OpenHandCursor);
            return;
        }
        if (event->key() == Qt::Key_H) {
            frameAll();
            return;
        }
        if (event->key() == Qt::Key_F) {
            frameSelected();
            return;
        }
        if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right ||
            event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
            const float step =
                (event->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;
            float dx = 0.0f;
            float dy = 0.0f;
            if (event->key() == Qt::Key_Left) dx = -step;
            else if (event->key() == Qt::Key_Right) dx = step;
            else if (event->key() == Qt::Key_Up) dy = -step;
            else if (event->key() == Qt::Key_Down) dy = step;
            nudgeSelected(dx, dy);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
            if (selectedCable_ >= 0 &&
                selectedCable_ < static_cast<int>(graph_.cables.size())) {
                graph_.cables.erase(graph_.cables.begin() + selectedCable_);
                selectedCable_ = -1;
                changed();
                return;
            }
            if (selectedNoteNode_ != 0 && selectedNote_ >= 0) {
                if (core::NodeGraphNode* node = graph_.findNode(selectedNoteNode_)) {
                    std::vector<MidiNote> notes = midiNotes(*node);
                    if (selectedNote_ < static_cast<int>(notes.size())) {
                        notes.erase(notes.begin() + selectedNote_);
                        writeMidiNotes(*node, notes);
                    }
                }
                selectedNoteNode_ = 0;
                selectedNote_ = -1;
                changed();
                return;
            }
            deleteSelected();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void keyReleaseEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Space) {
            spaceHeld_ = false;
            setCursor(Qt::ArrowCursor);
            return;
        }
        QWidget::keyReleaseEvent(event);
    }

private:
    struct PortHit {
        bool valid = false;
        bool output = false;
        size_t nodeIndex = 0;
        std::string port;
        core::NodePortType type = core::NodePortType::Float;
    };

    struct MidiNote {
        int pitch = 60;
        double start = 0.0;  ///< beats
        double length = 0.25; ///< beats
        float velocity = 0.8f;
        float chance = 1.0f;
    };

    static std::vector<MidiNote> midiNotes(const core::NodeGraphNode& node) {
        std::vector<MidiNote> notes;
        if (!node.data.is_object()) return notes;
        const auto it = node.data.find("notes");
        if (it == node.data.end() || !it->is_array()) return notes;
        for (const core::json& item : *it) {
            if (!item.is_object()) continue;
            MidiNote note;
            note.pitch = item.value("pitch", 60);
            note.start = item.value("start", 0.0);
            note.length = item.value("length", 0.25);
            note.velocity = item.value("velocity", 0.8f);
            note.chance = std::clamp(item.value("chance", 1.0f), 0.0f, 1.0f);
            notes.push_back(note);
        }
        return notes;
    }

    static void writeMidiNotes(core::NodeGraphNode& node, const std::vector<MidiNote>& notes) {
        core::json array = core::json::array();
        for (const MidiNote& note : notes) {
            array.push_back(core::json{{"pitch", note.pitch},
                                       {"start", note.start},
                                       {"length", note.length},
                                       {"velocity", note.velocity},
                                       {"chance", note.chance}});
        }
        if (!node.data.is_object()) node.data = core::json::object();
        node.data["notes"] = std::move(array);
    }

    static double midiLengthBeats(const core::NodeGraphNode& node) {
        const auto it = node.params.find("length_beats");
        const double length = it != node.params.end() && it->is_number() ? it->get<double>()
                                                                         : 4.0;
        return std::clamp(length, 1.0, 64.0);
    }

    static int midiSteps(const core::NodeGraphNode& node) {
        return std::max(4, static_cast<int>(std::lround(midiLengthBeats(node) * 4.0)));
    }

    static constexpr int kPitchLow = 48;
    static constexpr int kPitchHigh = 72;

    static std::pair<int, int> midiPitchRange(const core::NodeGraphNode& node) {
        int low = kPitchLow;
        int high = kPitchHigh;
        for (const MidiNote& note : midiNotes(node)) {
            low = std::min(low, note.pitch);
            high = std::max(high, note.pitch);
        }
        low = (low / 12) * 12;
        high = ((high + 11) / 12) * 12;
        if (high - low < 24) {
            const int center = (low + high) / 2;
            low = center - 12;
            high = center + 12;
        }
        low = std::clamp(low, 0, 116);
        high = std::clamp(high, low + 11, 127);
        return {low, high};
    }

    QRect midiNoteRect(const core::NodeGraphNode& node, const QRect& grid,
                       const MidiNote& note) const {
        const int steps = midiSteps(node);
        const auto [low, high] = midiPitchRange(node);
        const int pitches = high - low + 1;
        const double stepWidth = static_cast<double>(grid.width()) / steps;
        const double rowHeight = static_cast<double>(grid.height()) / pitches;
        const int startStep = static_cast<int>(std::lround(note.start * 4.0));
        const int lengthSteps = std::max(1, static_cast<int>(std::lround(note.length * 4.0)));
        const int row = high - std::clamp(note.pitch, low, high);
        return QRect(static_cast<int>(grid.left() + startStep * stepWidth),
                     static_cast<int>(grid.top() + row * rowHeight),
                     std::max(3, static_cast<int>(lengthSteps * stepWidth)),
                     std::max(3, static_cast<int>(rowHeight)));
    }

    int hitMidiNote(const core::NodeGraphNode& node, const QRect& grid,
                    const QPoint& pos) const {
        const std::vector<MidiNote> notes = midiNotes(node);
        for (int i = static_cast<int>(notes.size()) - 1; i >= 0; --i) {
            if (midiNoteRect(node, grid, notes[static_cast<size_t>(i)]).contains(pos)) return i;
        }
        return -1;
    }

    std::vector<core::NodePortSpec> visibleInputs(size_t index) const {
        // Every declared input port is always shown (including Float modulation inputs).
        // Container nodes expose their dynamic boundary inputs instead of static spec ports.
        if (index >= graph_.nodes.size()) return {};
        const core::NodeGraphNode& node = graph_.nodes[index];
        if (node.type == "container") return core::nodeInputPorts(node);
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec) return {};
        return spec->inputs;
    }

    std::vector<core::NodePortSpec> visibleOutputs(size_t index) const {
        if (index >= graph_.nodes.size()) return {};
        const core::NodeGraphNode& node = graph_.nodes[index];
        if (node.type == "container") return core::nodeOutputPorts(node);
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec) return {};
        return spec->outputs;
    }

    QRect nodeRect(size_t index) const {
        const core::NodeGraphNode& node = graph_.nodes[index];
        const int width = node.width > 0.0f ? static_cast<int>(node.width)
                                            : defaultNodeWidth(node.type);
        if (node.type != "frame" && nodeCollapsed(node)) {
            return QRect(static_cast<int>(node.x), static_cast<int>(node.y), width,
                         kNodeHeader + 4);
        }
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        const auto visIn = visibleInputs(index);
        const auto visOut = visibleOutputs(index);
        const size_t rows =
            spec ? std::max<size_t>(1, std::max(visIn.size(), visOut.size())) : 1;
        if (compactCards_ && node.type != "frame") {
            const int compactHeight =
                kNodeHeader + 7 + static_cast<int>(rows) * kPortRow + kNodeFooter;
            return QRect(static_cast<int>(node.x), static_cast<int>(node.y), width,
                         compactHeight);
        }
        const int defaultHeight = defaultNodeHeight(node.type);
        const bool viewOn = node.data.is_object() && node.data.value("view", false);
        const int viewExtra = viewOn ? 54 : 0;
        const int computedHeight =
            kNodeHeader + 7 + static_cast<int>(rows) * kPortRow + viewExtra + kNodeFooter;
        const int height =
            std::max(computedHeight,
                     node.height > 0.0f ? static_cast<int>(node.height) : defaultHeight);
        return QRect(static_cast<int>(node.x), static_cast<int>(node.y), width, height);
    }

    int portCenterY(size_t nodeIndex, int row) const {
        const core::NodeGraphNode& node = graph_.nodes[nodeIndex];
        const QRect rect = nodeRect(nodeIndex);
        if (node.type != "frame" && nodeCollapsed(node)) {
            return rect.center().y();
        }
        return rect.top() + kNodeHeader + 12 + row * kPortRow;
    }

    QRect midiGridRect(const QRect& nodeRect) const {
        return QRect(nodeRect.left() + 8, nodeRect.top() + kNodeHeader + 38,
                     nodeRect.width() - 16,
                     nodeRect.height() - kNodeHeader - 46 - kNodeFooter);
    }

    static QRect flagRect(const QRect& nodeRect, int index) {
        constexpr int size = 13;
        constexpr int gap = 4;
        constexpr int margin = 7;
        const int start = nodeRect.right() - margin - (3 * size + 2 * gap);
        return QRect(start + index * (size + gap), nodeRect.top() + 7, size, 14);
    }

    static std::string portKey(uint32_t nodeId, const std::string& port) {
        std::string key = std::to_string(nodeId);
        key.push_back('\x1f');
        key += port;
        return key;
    }

    bool portConnected(uint32_t nodeId, const std::string& port, bool output) const {
        const auto& cache = output ? connectedOutputs_ : connectedInputs_;
        return cache.count(portKey(nodeId, port)) != 0;
    }

    static QPainterPath buildWirePath(const QPointF& a, const QPointF& b, bool orthogonal) {
        QPainterPath path(a);
        if (!orthogonal) {
            const double bend = std::max(40.0, std::abs(b.x() - a.x()) * 0.5);
            path.cubicTo(a + QPointF(bend, 0.0), b - QPointF(bend, 0.0), b);
            return path;
        }
        const double stub = 20.0;
        if (b.x() >= a.x() + stub * 1.5) {
            const double midX = 0.5 * (a.x() + b.x());
            path.lineTo(midX, a.y());
            path.lineTo(midX, b.y());
            path.lineTo(b);
        } else {
            const double midY = 0.5 * (a.y() + b.y());
            path.lineTo(a.x() + stub, a.y());
            path.lineTo(a.x() + stub, midY);
            path.lineTo(b.x() - stub, midY);
            path.lineTo(b.x() - stub, b.y());
            path.lineTo(b);
        }
        return path;
    }

    bool cableGeometry(const core::NodeGraphCable& cable, QPoint* from, QPoint* to,
                       QPainterPath* path, core::NodePortType* type) const {
        const auto fromIndex = nodeIndexFor(cable.from);
        const auto toIndex = nodeIndexFor(cable.to);
        if (!fromIndex || !toIndex) return false;
        if (!core::findNodeType(graph_.nodes[*fromIndex].type) ||
            !core::findNodeType(graph_.nodes[*toIndex].type))
            return false;
        int fromRow = 0;
        int toRow = 0;
        core::NodePortType foundType = core::NodePortType::Float;
        const auto fromOut = visibleOutputs(*fromIndex);
        for (size_t i = 0; i < fromOut.size(); ++i) {
            if (fromOut[i].name == cable.from_port) {
                fromRow = static_cast<int>(i);
                foundType = fromOut[i].type;
            }
        }
        const auto visIn = visibleInputs(*toIndex);
        for (size_t i = 0; i < visIn.size(); ++i) {
            if (visIn[i].name == cable.to_port) toRow = static_cast<int>(i);
        }
        const QRect fromRect = nodeRect(*fromIndex);
        const QRect toRect = nodeRect(*toIndex);
        *from = QPoint(fromRect.right(), portCenterY(*fromIndex, fromRow));
        *to = QPoint(toRect.left(), portCenterY(*toIndex, toRow));
        *path = buildWirePath(*from, *to, orthogonalCables_);
        *type = foundType;
        return true;
    }

    QPointF portCenter(const PortHit& hit) const {
        if (!hit.valid || hit.nodeIndex >= graph_.nodes.size()) return {};
        const core::NodeGraphNode& node = graph_.nodes[hit.nodeIndex];
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        if (!spec) return {};
        int row = 0;
        const auto visOut = visibleOutputs(hit.nodeIndex);
        if (hit.output) {
            for (size_t i = 0; i < visOut.size(); ++i)
                if (visOut[i].name == hit.port) row = static_cast<int>(i);
        } else {
            const auto visIn = visibleInputs(hit.nodeIndex);
            for (size_t i = 0; i < visIn.size(); ++i)
                if (visIn[i].name == hit.port) row = static_cast<int>(i);
        }
        const QRect rect = nodeRect(hit.nodeIndex);
        return QPointF(hit.output ? rect.right() : rect.left(),
                       portCenterY(hit.nodeIndex, row));
    }

    int cableAt(const QPoint& pos) const {
        for (size_t i = 0; i < graph_.cables.size(); ++i) {
            const core::NodeGraphCable& cable = graph_.cables[i];
            const auto fromIndex = nodeIndexFor(cable.from);
            const auto toIndex = nodeIndexFor(cable.to);
            if (!fromIndex || !toIndex) continue;
            const QRect fromRect = nodeRect(*fromIndex);
            const QRect toRect = nodeRect(*toIndex);
            const int minX = std::min(fromRect.right(), toRect.left()) - 12;
            const int maxX = std::max(fromRect.right(), toRect.left()) + 12;
            const int minY = std::min(fromRect.top(), toRect.top()) - 12;
            const int maxY = std::max(fromRect.bottom(), toRect.bottom()) + 12;
            if (pos.x() < minX || pos.x() > maxX || pos.y() < minY || pos.y() > maxY)
                continue;
            QPoint from;
            QPoint to;
            QPainterPath path;
            core::NodePortType type = core::NodePortType::Float;
            if (!cableGeometry(cable, &from, &to, &path, &type)) continue;
            QPainterPathStroker stroker;
            stroker.setWidth(9.0);
            if (stroker.createStroke(path).contains(pos)) return static_cast<int>(i);
        }
        return -1;
    }

    int hitNode(const QPoint& pos) const {
        // Non-frame nodes sit visually above group frames; check them first.
        for (size_t i = graph_.nodes.size(); i-- > 0;) {
            if (graph_.nodes[i].type == "frame") continue;
            if (nodeRect(i).contains(pos)) return static_cast<int>(i);
        }
        for (size_t i = graph_.nodes.size(); i-- > 0;) {
            if (graph_.nodes[i].type != "frame") continue;
            if (nodeRect(i).contains(pos)) return static_cast<int>(i);
        }
        return -1;
    }

    PortHit hitPort(const QPoint& pos) const {
        const int tolerance =
            std::max(5, static_cast<int>(std::lround(10.0 / std::max(0.1, zoom_))));
        for (size_t i = graph_.nodes.size(); i-- > 0;) {
            const core::NodeGraphNode& node = graph_.nodes[i];
            if (node.type == "frame") continue;
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec) continue;
            const QRect rect = nodeRect(i);
            if (pos.x() < rect.left() - tolerance || pos.x() > rect.right() + tolerance ||
                pos.y() < rect.top() || pos.y() > rect.bottom())
                continue;
            const auto visIn = visibleInputs(i);
            for (size_t p = 0; p < visIn.size(); ++p) {
                const QPoint center(rect.left(), portCenterY(i, static_cast<int>(p)));
                if ((pos - center).manhattanLength() <= tolerance)
                    return PortHit{true, false, i, visIn[p].name, visIn[p].type};
            }
            const auto visOut = visibleOutputs(i);
            for (size_t p = 0; p < visOut.size(); ++p) {
                const QPoint center(rect.right(), portCenterY(i, static_cast<int>(p)));
                if ((pos - center).manhattanLength() <= tolerance)
                    return PortHit{true, true, i, visOut[p].name, visOut[p].type};
            }
        }
        return PortHit{};
    }

    bool connectPorts(const PortHit& target) {
        if (target.nodeIndex >= graph_.nodes.size()) return false;
        // Compare ids, not indices: node ids and vector indices drift apart as soon as a
        // node is deleted, which used to reject valid connections.
        if (graph_.nodes[target.nodeIndex].id == cableFromNode_) return false;
        const PortHit from = [&] {
            for (size_t i = 0; i < graph_.nodes.size(); ++i) {
                if (graph_.nodes[i].id != cableFromNode_) continue;
                if (!core::findNodeType(graph_.nodes[i].type)) return PortHit{};
                const auto outPorts = visibleOutputs(i);
                for (const core::NodePortSpec& port : outPorts)
                    if (port.name == cableFromPort_)
                        return PortHit{true, true, i, port.name, port.type};
            }
            return PortHit{};
        }();
        if (!from.valid || from.type != target.type) return false;

        core::NodeGraphCable cable;
        cable.from = graph_.nodes[from.nodeIndex].id;
        cable.from_port = from.port;
        cable.to = graph_.nodes[target.nodeIndex].id;
        cable.to_port = target.port;

        const auto previous = graph_.cables;
        graph_.cables.erase(
            std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                           [&](const core::NodeGraphCable& c) {
                               return c.to == cable.to && c.to_port == cable.to_port;
                           }),
            graph_.cables.end());
        graph_.cables.push_back(cable);
        core::CompiledGraph compiled;
        if (!core::compileNodeGraph(graph_, compiled)) {
            graph_.cables = previous;
            return false;
        }
        changed();
        return true;
    }

public:
    /// Timeline control cable: media.audio.timeline -> media.video.timeline. Rewires the
    /// single timeline input of `videoId` and validates the graph before committing.
    void setTimelineLink(uint32_t videoId, uint32_t audioId) {
        if (videoId == 0 || audioId == 0 || videoId == audioId) return;
        const core::NodeGraphNode* video = graph_.findNode(videoId);
        const core::NodeGraphNode* audio = graph_.findNode(audioId);
        if (!video || !audio || video->type != "media.video" ||
            audio->type != "media.audio")
            return;
        const auto previous = graph_.cables;
        graph_.cables.erase(
            std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                           [&](const core::NodeGraphCable& c) {
                               return (c.to == videoId && c.to_port == "timeline") ||
                                      (c.from == audioId && c.from_port == "timeline");
                           }),
            graph_.cables.end());
        graph_.cables.push_back(core::NodeGraphCable{audioId, "timeline", videoId, "timeline"});
        core::CompiledGraph compiled;
        if (!core::compileNodeGraph(graph_, compiled)) {
            graph_.cables = previous;
            return;
        }
        changed();
    }

    void clearTimelineLink(uint32_t videoId) {
        if (videoId == 0) return;
        const auto previous = graph_.cables;
        graph_.cables.erase(
            std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                           [&](const core::NodeGraphCable& c) {
                               return c.to == videoId && c.to_port == "timeline";
                           }),
            graph_.cables.end());
        if (graph_.cables.size() == previous.size()) return;
        core::CompiledGraph compiled;
        if (!core::compileNodeGraph(graph_, compiled)) {
            graph_.cables = previous;
            return;
        }
        changed();
    }

private:
    // Defaults: every performance-saving option is ON except "Labels only on hover/selected".
    static constexpr const char* kOptionsSettingsPrefix = "nodes/view/v2/";
    static bool defaultHideCablesWhileDragging() { return true; }
    static bool defaultLivePreviews() { return false; }
    static bool defaultCardAnimations() { return false; }
    static bool defaultLabelsOnlyOnHover() { return false; }
    static bool defaultShowGrid() { return true; }
    static bool defaultCompactCards() { return true; }

    void loadViewOptions() {
        QSettings settings;
        const QString prefix = QLatin1String(kOptionsSettingsPrefix);
        hideCablesWhileDragging_ = settings
            .value(prefix + QStringLiteral("hideCablesWhileDragging"),
                   defaultHideCablesWhileDragging())
            .toBool();
        livePreviewsEnabled_ = settings
            .value(prefix + QStringLiteral("livePreviews"), defaultLivePreviews())
            .toBool();
        cardAnimationsEnabled_ = settings
            .value(prefix + QStringLiteral("cardAnimations"), defaultCardAnimations())
            .toBool();
        labelsOnlyOnHover_ = settings
            .value(prefix + QStringLiteral("labelsOnlyOnHover"), defaultLabelsOnlyOnHover())
            .toBool();
        showGrid_ =
            settings.value(prefix + QStringLiteral("showGrid"), defaultShowGrid()).toBool();
        compactCards_ = settings
            .value(prefix + QStringLiteral("compactCards"), defaultCompactCards())
            .toBool();
    }

    static void saveViewOption(const char* key, bool value) {
        QSettings settings;
        settings.setValue(QLatin1String(kOptionsSettingsPrefix) + QLatin1String(key), value);
    }

    void resetViewOptions() {
        hideCablesWhileDragging_ = defaultHideCablesWhileDragging();
        livePreviewsEnabled_ = defaultLivePreviews();
        cardAnimationsEnabled_ = defaultCardAnimations();
        labelsOnlyOnHover_ = defaultLabelsOnlyOnHover();
        showGrid_ = defaultShowGrid();
        compactCards_ = defaultCompactCards();
        saveViewOption("hideCablesWhileDragging", hideCablesWhileDragging_);
        saveViewOption("livePreviews", livePreviewsEnabled_);
        saveViewOption("cardAnimations", cardAnimationsEnabled_);
        saveViewOption("labelsOnlyOnHover", labelsOnlyOnHover_);
        saveViewOption("showGrid", showGrid_);
        saveViewOption("compactCards", compactCards_);
        if (!livePreviewsEnabled_) nodeThumbs_.clear();
        previewsDirty_ = true;
        syncPreviewTimer();
        update();
    }

    void layoutOptionsButton() {
        if (!optionsButton_) return;
        optionsButton_->adjustSize();
        optionsButton_->move(12, std::max(8, height() - optionsButton_->height() - 12));
        optionsButton_->raise();
    }

    void showOptionsMenu() {
        if (!optionsButton_) return;
        StayOpenMenu menu(this);
        const QColor menuBg = ui::token("bg.menu");
        const QColor menuText = ui::token("text.primary");
        const QColor menuBorder = ui::token("border");
        const QColor menuSel = ui::token("bg.sectionHover");
        const QColor menuAccent = ui::token("accent");
        const QColor menuMuted = ui::token("text.muted");
        ui::applyStoredStyle(
            &menu,
            QStringLiteral(
                "QMenu{background:%1;color:%2;border:1px solid %3;padding:4px;}"
                "QMenu::item{padding:5px 18px 5px 8px;}"
                "QMenu::item:selected{background:%4;color:%5;}"
                "QMenu::item:disabled{color:%6;}"
                "QMenu::indicator{width:11px;height:11px;margin-left:6px;"
                "border:1px solid %3;background:%1;}"
                "QMenu::indicator:checked{background:%5;border:1px solid %5;}"
                "QMenu::separator{height:1px;background:%3;margin:4px 6px;}")
                .arg(menuBg.name(), menuText.name(), menuBorder.name(), menuSel.name(),
                     menuAccent.name(), menuMuted.name()));

        auto addSection = [&](const QString& title) {
            QAction* header = menu.addAction(title);
            header->setEnabled(false);
        };
        auto addToggle = [&](const QString& label, bool checked,
                             std::function<void(bool)> onChange) {
            QAction* action = menu.addAction(label);
            action->setCheckable(true);
            action->setChecked(checked);
            connect(action, &QAction::toggled, this, [onChange](bool on) { onChange(on); });
            return action;
        };

        addSection(QStringLiteral("PERFORMANCE"));
        addToggle(QStringLiteral("Hide cables while dragging nodes"), hideCablesWhileDragging_,
                  [this](bool on) { setHideCablesWhileDragging(on); });
        addToggle(QStringLiteral("Disable live node previews"), !livePreviewsEnabled_,
                  [this](bool off) { setLivePreviewsEnabled(!off); });
        addToggle(QStringLiteral("Disable card animations"), !cardAnimationsEnabled_,
                  [this](bool off) { setCardAnimationsEnabled(!off); });
        addToggle(QStringLiteral("Labels only on hover/selected"), labelsOnlyOnHover_,
                  [this](bool on) { setLabelsOnlyOnHover(on); });
        menu.addSeparator();
        addSection(QStringLiteral("CANVAS"));
        addToggle(QStringLiteral("Show grid"), showGrid_,
                  [this](bool on) { setShowGrid(on); });
        addToggle(QStringLiteral("Compact cards"), compactCards_,
                  [this](bool on) { setCompactCards(on); });
        menu.addSeparator();
        QAction* reset = menu.addAction(QStringLiteral("Reset to defaults"));
        connect(reset, &QAction::triggered, this, [this] { resetViewOptions(); });

        const QPoint anchor = optionsButton_->mapToGlobal(QPoint(0, 0));
        const QSize hint = menu.sizeHint();
        menu.exec(QPoint(anchor.x(), std::max(0, anchor.y() - hint.height())));
    }

    void pausePreviewsForDrag() {
        if (previewTimer_ && previewTimer_->isActive()) {
            previewTimer_->stop();
            previewPausedForDrag_ = true;
        }
    }

    void resumePreviewsAfterDrag() {
        if (!previewPausedForDrag_) return;
        previewPausedForDrag_ = false;
        syncPreviewTimer();
        update();
    }

    void changed() {
        ++cardCacheRev_;
        previewsDirty_ = true;
        rebuildStatuses();
        syncPreviewTimer();
        update();
        if (onChanged_) onChanged_();
    }

    bool hasVisualViewNode() const {
        for (const core::NodeGraphNode& node : graph_.nodes) {
            if (node.type == "frame") continue;
            if (!node.data.is_object() || !node.data.value("view", false)) continue;
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (spec && spec->domain == core::NodeDomain::Visual) return true;
        }
        return false;
    }

    void syncPreviewTimer() {
        if (!previewTimer_) return;
        if (!livePreviewsEnabled_ || previewPausedForDrag_) {
            if (previewTimer_->isActive()) previewTimer_->stop();
            return;
        }
        const bool hasPreview = hasVisualViewNode();
        const bool needsRefresh = cardAnimationsEnabled_ || previewsDirty_ ||
                                  nodeThumbs_.empty() || !cachedGraphStatic_;
        if (hasPreview && needsRefresh) {
            previewsDirty_ = true;
            if (!previewTimer_->isActive()) {
                previewTimer_->start();
                QTimer::singleShot(0, this, [this] { tickPreviews(); });
            }
        } else if (previewTimer_->isActive()) {
            previewTimer_->stop();
        }
    }

    void rebuildStatuses() {
        nodeErrors_.clear();
        invalidCables_.clear();
        connectedInputs_.clear();
        connectedOutputs_.clear();
        nodeIndexById_.clear();
        nodeIndexById_.reserve(graph_.nodes.size());
        for (size_t i = 0; i < graph_.nodes.size(); ++i)
            nodeIndexById_[graph_.nodes[i].id] = i;
        connectedInputs_.reserve(graph_.cables.size());
        connectedOutputs_.reserve(graph_.cables.size());
        for (const core::NodeGraphCable& cable : graph_.cables) {
            connectedOutputs_.insert(portKey(cable.from, cable.from_port));
            connectedInputs_.insert(portKey(cable.to, cable.to_port));
        }

        // 1. Validate cables (unknown endpoints, unknown ports, or port type mismatch).
        for (size_t i = 0; i < graph_.cables.size(); ++i) {
            const core::NodeGraphCable& cable = graph_.cables[i];
            const core::NodeGraphNode* fromNode = graph_.findNode(cable.from);
            const core::NodeGraphNode* toNode = graph_.findNode(cable.to);
            if (!fromNode || !toNode || cable.from == cable.to) {
                invalidCables_.insert(i);
                if (fromNode) nodeErrors_[fromNode->id] = QStringLiteral("Invalid wire endpoint");
                if (toNode) nodeErrors_[toNode->id] = QStringLiteral("Invalid wire endpoint");
                continue;
            }
            const std::vector<core::NodePortSpec> fromPorts = core::nodeOutputPorts(*fromNode);
            const std::vector<core::NodePortSpec> toPorts = core::nodeInputPorts(*toNode);
            const core::NodePortSpec* outPort = nullptr;
            const core::NodePortSpec* inPort = nullptr;
            for (const core::NodePortSpec& p : fromPorts)
                if (p.name == cable.from_port) outPort = &p;
            for (const core::NodePortSpec& p : toPorts)
                if (p.name == cable.to_port) inPort = &p;
            if (!outPort || !inPort || outPort->type != inPort->type) {
                invalidCables_.insert(i);
                nodeErrors_[toNode->id] = QStringLiteral("Incompatible or unknown wire port");
            }
        }

        // 2. Detect cycles via Kahn's topological pass.
        std::unordered_map<uint32_t, int> indegree;
        std::unordered_map<uint32_t, std::vector<uint32_t>> adj;
        for (const core::NodeGraphNode& n : graph_.nodes) indegree[n.id] = 0;
        for (size_t i = 0; i < graph_.cables.size(); ++i) {
            if (invalidCables_.count(i)) continue;
            const auto& c = graph_.cables[i];
            if (!indegree.count(c.from) || !indegree.count(c.to)) continue;
            adj[c.from].push_back(c.to);
            ++indegree[c.to];
        }
        std::deque<uint32_t> q;
        for (const auto& [id, deg] : indegree)
            if (deg == 0) q.push_back(id);
        size_t visited = 0;
        while (!q.empty()) {
            const uint32_t u = q.front();
            q.pop_front();
            ++visited;
            for (uint32_t v : adj[u]) {
                if (--indegree[v] == 0) q.push_back(v);
            }
        }
        if (visited < graph_.nodes.size()) {
            for (const auto& [id, deg] : indegree) {
                if (deg > 0)
                    nodeErrors_[id] = QStringLiteral("Cycle detected in node connections");
            }
        }

        // 3. Per-node resource and device checks.
        for (const core::NodeGraphNode& node : graph_.nodes) {
            if (node.type == "image") {
                const QString path =
                    node.data.is_object()
                        ? QString::fromStdString(node.data.value("path", std::string()))
                        : QString();
                if (path.trimmed().isEmpty()) {
                    nodeErrors_[node.id] = QStringLiteral("No image file selected");
                } else if (!QFileInfo::exists(path)) {
                    nodeErrors_[node.id] =
                        QStringLiteral("Missing image file: %1").arg(QFileInfo(path).fileName());
                }
            } else if (node.type == "gltf_mesh") {
                QString path;
                if (const auto it = node.params.find("path");
                    it != node.params.end() && it->is_string())
                    path = QString::fromStdString(it->get<std::string>());
                if (path.trimmed().isEmpty()) {
                    nodeErrors_[node.id] = QStringLiteral("No glTF/GLB file selected");
                } else if (!QFileInfo::exists(path)) {
                    nodeErrors_[node.id] =
                        QStringLiteral("Missing glTF/GLB file: %1").arg(QFileInfo(path).fileName());
                }
            } else if (node.type == "audio_loop") {
                const QString path =
                    node.data.is_object()
                        ? QString::fromStdString(node.data.value("path", std::string()))
                        : QString();
                if (path.trimmed().isEmpty()) {
                    nodeErrors_[node.id] = QStringLiteral("No audio file selected");
                } else if (!QFileInfo::exists(path)) {
                    nodeErrors_[node.id] =
                        QStringLiteral("Missing audio file: %1").arg(QFileInfo(path).fileName());
                }
            } else if (node.type == "midi_out" || node.type == "midi_clock_out") {
                const QString dev =
                    node.data.is_object()
                        ? QString::fromStdString(node.data.value("device", std::string()))
                        : QString();
                if (dev.trimmed().isEmpty())
                    nodeErrors_[node.id] = QStringLiteral("No MIDI output device selected");
            } else if (node.type == "container") {
                core::NodeGraph child;
                if (node.data.is_object()) {
                    const auto graphIt = node.data.find("graph");
                    if (graphIt != node.data.end() && graphIt->is_object())
                        child = core::NodeGraph::fromJson(*graphIt);
                }
                auto checkBindings = [&](bool outputs) {
                    for (const core::ContainerPortBinding& binding :
                         core::containerPortBindings(node, outputs)) {
                        bool wired = false;
                        for (const core::NodeGraphCable& cable : graph_.cables) {
                            if (outputs && cable.from == node.id && cable.from_port == binding.name)
                                wired = true;
                            if (!outputs && cable.to == node.id && cable.to_port == binding.name)
                                wired = true;
                        }
                        if (binding.node == 0 || binding.port.empty()) {
                            if (wired)
                                nodeErrors_[node.id] =
                                    QStringLiteral("Container port '%1' is not mapped")
                                        .arg(QString::fromStdString(binding.name));
                            continue;
                        }
                        const core::NodeGraphNode* childNode = child.findNode(binding.node);
                        const std::vector<core::NodePortSpec> ports =
                            childNode ? (outputs ? core::nodeOutputPorts(*childNode)
                                                 : core::nodeInputPorts(*childNode))
                                      : std::vector<core::NodePortSpec>{};
                        bool found = false;
                        for (const core::NodePortSpec& port : ports)
                            if (port.name == binding.port && port.type == binding.type) found = true;
                        if (!found && nodeErrors_.find(node.id) == nodeErrors_.end())
                            nodeErrors_[node.id] =
                                QStringLiteral("Container port '%1' target is missing")
                                    .arg(QString::fromStdString(binding.name));
                    }
                };
                checkBindings(false);
                checkBindings(true);
            }
        }
    }

    static float thumbFloat(const core::json& p, const char* key, float fallback) {
        if (!p.is_object()) return fallback;
        const auto it = p.find(key);
        if (it == p.end() || !it->is_number()) return fallback;
        return it->get<float>();
    }
    static bool thumbBool(const core::json& p, const char* key, bool fallback) {
        if (!p.is_object()) return fallback;
        const auto it = p.find(key);
        if (it == p.end() || !it->is_boolean()) return fallback;
        return it->get<bool>();
    }
    static QString thumbStr(const core::json& p, const char* key, const char* fallback) {
        if (!p.is_object()) return QString::fromLatin1(fallback);
        const auto it = p.find(key);
        if (it == p.end() || !it->is_string()) return QString::fromLatin1(fallback);
        return QString::fromStdString(it->get<std::string>());
    }
    static QColor thumbColor(const core::json& p, const char* key, const char* fallback) {
        const auto it = p.find(key);
        if (it != p.end() && it->is_string()) {
            const QColor chosen(QString::fromStdString(it->get<std::string>()));
            if (chosen.isValid()) return chosen;
        }
        const QColor fallbackColor(QString::fromUtf8(fallback));
        return fallbackColor.isValid() ? ui::themedColor(fallbackColor) : QColor(fallback);
    }

    struct CachedNodeCard {
        core::SequencerConfig seqCfg{};
        std::unique_ptr<core::MidiSequencerEngine> sequencer;
        core::DrumSequencerConfig drumSeqCfg{};
        std::unique_ptr<core::DrumSequencerEngine> drumSequencer;
        int drumKitSeed = 1;
        std::array<QString, 16> drumPadLabels{};
        core::EuclideanSequencerConfig eucCfg{};
        std::unique_ptr<core::EuclideanSequencerEngine> euclideanSequencer;
        core::M185SequencerConfig m185Cfg{};
        std::unique_ptr<core::M185SequencerEngine> m185Sequencer;
        std::unique_ptr<core::PumperEngine> pumper;
        core::WavetableSynthConfig wavetableCfg{};
        core::BouncingBallsConfig ballsCfg{};
        std::unique_ptr<core::BouncingBallsEngine> bouncingBalls;
    };

    void ensureCardCache() {
        if (cachedCardRev_ == cardCacheRev_) return;
        cachedCardRev_ = cardCacheRev_;
        cachedGraphStatic_ = core::nodeGraphIsStatic(graph_);
        cachedCompiled_ = core::CompiledGraph{};
        cachedCompiledOk_ = core::compileNodeGraph(graph_, cachedCompiled_);
        cardCache_.clear();
        cardCache_.reserve(graph_.nodes.size());

        for (const core::NodeGraphNode& node : graph_.nodes) {
            if (node.type == "sequencer") {
                CachedNodeCard entry;
                entry.seqCfg = core::sequencerConfigFromJson(node.params);
                entry.sequencer = std::make_unique<core::MidiSequencerEngine>();
                entry.sequencer->configure(entry.seqCfg);
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "drum_sequencer") {
                CachedNodeCard entry;
                entry.drumSeqCfg = core::drumSequencerConfigFromJson(node.params, node.data);
                entry.drumSequencer = std::make_unique<core::DrumSequencerEngine>();
                entry.drumSequencer->configure(entry.drumSeqCfg);
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "drum_player") {
                CachedNodeCard entry;
                const core::DrumPlayerConfig cfg =
                    core::drumPlayerConfigFromJson(node.params, node.data);
                entry.drumKitSeed = cfg.kit_seed;
                core::DrumPlayerEngine engine;
                engine.configure(cfg);
                for (size_t p = 0; p < 16; ++p) {
                    QString s = QString::fromStdString(engine.padSampleName(p));
                    if (s.length() > 10) s = s.left(10);
                    entry.drumPadLabels[p] = std::move(s);
                }
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "euclidean_sequencer") {
                CachedNodeCard entry;
                entry.eucCfg = core::euclideanSequencerConfigFromJson(node.params);
                entry.euclideanSequencer = std::make_unique<core::EuclideanSequencerEngine>();
                entry.euclideanSequencer->configure(entry.eucCfg);
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "m185_sequencer") {
                CachedNodeCard entry;
                entry.m185Cfg = core::m185SequencerConfigFromJson(node.params, node.data);
                entry.m185Sequencer = std::make_unique<core::M185SequencerEngine>();
                entry.m185Sequencer->configure(entry.m185Cfg);
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "pumper") {
                CachedNodeCard entry;
                entry.pumper = std::make_unique<core::PumperEngine>();
                entry.pumper->configure(core::pumperConfigFromJson(node.params));
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "wavetable") {
                CachedNodeCard entry;
                entry.wavetableCfg = core::wavetableSynthConfigFromJson(node.params);
                cardCache_.emplace(node.id, std::move(entry));
            } else if (node.type == "bouncing_balls") {
                CachedNodeCard entry;
                entry.ballsCfg = core::bouncingBallsConfigFromJson(node.params);
                entry.bouncingBalls = std::make_unique<core::BouncingBallsEngine>();
                entry.bouncingBalls->configure(entry.ballsCfg);
                cardCache_.emplace(node.id, std::move(entry));
            }
        }
    }

    uint32_t resolvePreviewSourceInGraph(const core::NodeGraph& level, uint32_t nodeId,
                                         const std::string& port, int depth) const {
        if (depth > 16) return 0;
        const core::NodeGraphNode* node = level.findNode(nodeId);
        if (!node) return 0;
        if (node->type == "container") {
            const std::vector<core::ContainerPortBinding> bindings =
                core::containerPortBindings(*node, true);
            const core::ContainerPortBinding* binding = nullptr;
            for (const core::ContainerPortBinding& candidate : bindings)
                if (candidate.name == port) {
                    binding = &candidate;
                    break;
                }
            if (!binding && port.empty() && !bindings.empty()) binding = &bindings.front();
            if (binding && node->data.is_object()) {
                const auto graphIt = node->data.find("graph");
                if (graphIt != node->data.end() && graphIt->is_object()) {
                    const core::NodeGraph child = core::NodeGraph::fromJson(*graphIt);
                    const uint32_t resolved =
                        resolvePreviewSourceInGraph(child, binding->node, binding->port, depth + 1);
                    if (resolved != 0) return resolved;
                }
            }
            return 0;
        }
        if (node->type == "output") {
            for (const core::NodeGraphCable& cable : level.cables) {
                if (cable.to != nodeId || cable.to_port != "in") continue;
                return resolvePreviewSourceInGraph(level, cable.from, cable.from_port, depth + 1);
            }
            return 0;
        }
        return nodeId;
    }

    uint32_t containerPreviewSourceId(const core::NodeGraphNode& container) const {
        if (container.type != "container" || !container.data.is_object()) return 0;
        const auto graphIt = container.data.find("graph");
        if (graphIt == container.data.end() || !graphIt->is_object()) return 0;
        const core::NodeGraph child = core::NodeGraph::fromJson(*graphIt);
        for (const core::ContainerPortBinding& binding :
             core::containerPortBindings(container, true)) {
            const uint32_t id =
                resolvePreviewSourceInGraph(child, binding.node, binding.port, 0);
            if (id != 0) return id;
        }
        for (const core::NodeGraphNode& node : child.nodes) {
            if (node.type != "output") continue;
            const uint32_t id = resolvePreviewSourceInGraph(child, node.id, "out", 0);
            if (id != 0) return id;
        }
        for (auto it = child.nodes.rbegin(); it != child.nodes.rend(); ++it) {
            if (it->type == "frame" || it->type == "container") continue;
            const core::NodeTypeSpec* spec = core::findNodeType(it->type);
            if (spec && spec->domain == core::NodeDomain::Visual) return it->id;
        }
        return 0;
    }

    void attachContainerThumbs(std::unordered_map<uint32_t, QImage>& images) const {
        for (const core::NodeGraphNode& node : graph_.nodes) {
            if (node.type != "container") continue;
            const uint32_t sourceId = containerPreviewSourceId(node);
            if (sourceId == 0) continue;
            const auto source = images.find(sourceId);
            if (source != images.end() && !source->second.isNull())
                images[node.id] = source->second;
        }
    }

    void tickPreviews() {
        if (!livePreviewsEnabled_) {
            if (previewTimer_ && previewTimer_->isActive()) previewTimer_->stop();
            return;
        }
        if (!isVisible() || zoom_ < 0.55) return;
        ensureCardCache();
        if (!previewsDirty_ && !cardAnimationsEnabled_ && cachedGraphStatic_) {
            if (previewTimer_ && previewTimer_->isActive()) previewTimer_->stop();
            return;
        }
        if (cachedGraphStatic_ && !previewsDirty_ && !nodeThumbs_.empty()) {
            if (!cardAnimationsEnabled_ && previewTimer_ && previewTimer_->isActive())
                previewTimer_->stop();
            return;
        }

        // Animated / time-dependent graphs (including 3D glTF animation) keep advancing
        // in the Node Editor preview while live previews are enabled, even when decorative
        // card animations are turned off.
        if (cardAnimationsEnabled_ || !cachedGraphStatic_) {
            double dt = 0.15;
            if (previewClock_.isValid())
                dt = std::clamp(static_cast<double>(previewClock_.restart()) / 1000.0, 0.0, 0.25);
            else
                previewClock_.start();
            previewPhase_ += dt;
        }
        if (!cachedCompiledOk_) return;

        // Node cards show the real renderer's output, not an approximation: every visual
        // node (including Output) is rendered through the same pipeline as `rona_nodes`,
        // so the editor previews always agree with the composition output.
        {
            constexpr int kPreviewW = 160;
            constexpr int kPreviewH = 90;
            QImage finalOutput;
            std::unordered_map<uint32_t, QImage> images;
            const bool rendered = render::renderNodeGraphPreview(
                cachedCompiled_, cardCacheRev_, previewPhase_, previewPhase_ * 2.0, kPreviewW,
                kPreviewH, finalOutput, images);
            if (mediaPreviewProvider) {
                for (const core::NodeGraphNode& node : cachedCompiled_.graph.nodes) {
                    const bool audio = node.type == "media.audio";
                    const bool media = audio || node.type == "media.video" ||
                                       node.type == "media_clip";
                    if (!media || !node.params.is_object()) continue;
                    const std::string asset = node.params.value("asset", std::string());
                    if (asset.empty()) continue;
                    // Keep the real rendered video frame when the node graph renderer produced
                    // one; the provider is a fallback thumbnail for video and waveform for audio.
                    if (!audio && rendered) {
                        const auto existing = images.find(node.id);
                        if (existing != images.end() && !existing->second.isNull()) continue;
                    }
                    QImage preview = mediaPreviewProvider(asset, audio);
                    if (!preview.isNull())
                        images[node.id] =
                            preview.scaled(kPreviewW, kPreviewH, Qt::KeepAspectRatioByExpanding,
                                           Qt::SmoothTransformation);
                }
            }
            if (rendered) {
                attachContainerThumbs(images);
                nodeThumbs_.swap(images);
                previewsDirty_ = false;
                if (cachedGraphStatic_ && !cardAnimationsEnabled_ && previewTimer_ &&
                    previewTimer_->isActive())
                    previewTimer_->stop();
                update();
                return;
            }
        }

        const core::CompiledGraph& compiled = cachedCompiled_;

        constexpr int kThumbW = 80;
        constexpr int kThumbH = 45;
        QImage blank(kThumbW, kThumbH, QImage::Format_ARGB32_Premultiplied);
        blank.fill(ui::themedColor("#0B0C0E"));

        std::unordered_map<uint32_t, QImage> imgs;
        std::unordered_map<uint32_t, float> floatVals;
        const core::NodeGraph& g = compiled.graph;

        for (size_t idx : compiled.order) {
            if (idx >= g.nodes.size()) continue;
            const core::NodeGraphNode& node = g.nodes[idx];
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec) continue;
            const core::json& params = node.params;

            if (spec->domain == core::NodeDomain::Audio) {
                if (node.type == "lfo") {
                    const double rateHz =
                        std::max(0.0, static_cast<double>(thumbFloat(params, "rate", 0.5f)));
                    const double phase = std::fmod(previewPhase_ * rateHz, 1.0);
                    const float depth = thumbFloat(params, "depth", 1.0f);
                    const QString wave = thumbStr(params, "wave", "sine");
                    double w = std::sin(phase * 6.283185307179586);
                    if (wave == QStringLiteral("saw")) w = phase * 2.0 - 1.0;
                    else if (wave == QStringLiteral("square")) w = phase < 0.5 ? 1.0 : -1.0;
                    floatVals[node.id] = static_cast<float>(w) * depth;
                } else if (node.type == "envelope") {
                    const double interval =
                        std::max(0.125, static_cast<double>(thumbFloat(params, "beats", 1.0f)));
                    const double beatNow = previewPhase_ * 2.0;
                    const double localBeats =
                        beatNow - std::floor(beatNow / interval) * interval;
                    const double elapsed = localBeats * 0.5;
                    const double attack =
                        std::max(0.001, static_cast<double>(thumbFloat(params, "attack", 0.01f)));
                    const double decay =
                        std::max(0.001, static_cast<double>(thumbFloat(params, "decay", 0.18f)));
                    const double sustain = std::clamp(
                        static_cast<double>(thumbFloat(params, "sustain", 0.65f)), 0.0, 1.0);
                    double env = sustain;
                    if (elapsed < attack) env = elapsed / attack;
                    else if (elapsed < attack + decay)
                        env = 1.0 + (sustain - 1.0) * ((elapsed - attack) / decay);
                    floatVals[node.id] = static_cast<float>(env);
                } else if (node.type == "sequencer") {
                    const auto cit = cardCache_.find(node.id);
                    if (cit != cardCache_.end() && cit->second.sequencer) {
                        floatVals[node.id] =
                            cit->second.sequencer->evaluateModulationAtBeat(previewPhase_ * 2.0);
                    }
                } else if (node.type == "drum_sequencer") {
                    const auto cit = cardCache_.find(node.id);
                    if (cit != cardCache_.end() && cit->second.drumSequencer) {
                        const core::DrumSequencerEngine& dseq = *cit->second.drumSequencer;
                        const int col = static_cast<int>(std::floor(previewPhase_ * 8.0)) %
                                        std::max(1, dseq.numSteps());
                        float peak = 0.0f;
                        for (int r = 0; r < dseq.numRows(); ++r)
                            peak = std::max(peak, dseq.getCell(col, r));
                        floatVals[node.id] = peak;
                    }
                } else if (node.type == "synth" || node.type == "drum_synth" ||
                           node.type == "drum_player") {
                    const double beatNow = previewPhase_ * 2.0;
                    const double stepFrac = beatNow * 4.0 - std::floor(beatNow * 4.0);
                    floatVals[node.id] = static_cast<float>(std::exp(-stepFrac * 3.0));
                }
                continue;
            }
            if (spec->domain != core::NodeDomain::Visual) continue;

            auto evalThumbParam = [&](const char* key, float fallback) -> float {
                float base = thumbFloat(params, key, fallback);
                const auto nit = compiled.inputs.find(idx);
                if (nit == compiled.inputs.end()) return base;
                const auto cit = nit->second.find(key);
                if (cit == nit->second.end()) return base;
                const uint32_t srcId = g.nodes[cit->second].id;
                const auto fit = floatVals.find(srcId);
                if (fit == floatVals.end()) return base;
                float low = 0.0f;
                float high = 1.0f;
                for (const core::NodeParamSpec& pSpec : spec->params) {
                    if (pSpec.key == key) {
                        low = pSpec.minimum;
                        high = pSpec.maximum;
                        break;
                    }
                }
                return std::clamp(base + fit->second * (high - low) * 0.5f, low, high);
            };

            auto inputImg = [&](const char* port) -> QImage {
                const auto nit = compiled.inputs.find(idx);
                if (nit == compiled.inputs.end()) return blank;
                const auto cit = nit->second.find(port);
                if (cit == nit->second.end()) return blank;
                const auto iit = imgs.find(g.nodes[cit->second].id);
                return iit != imgs.end() ? iit->second : blank;
            };

            if (node.data.is_object() && node.data.value("bypass", false)) {
                imgs[node.id] = (!spec->inputs.empty() &&
                                 spec->inputs.front().type == core::NodePortType::Texture)
                                    ? inputImg(spec->inputs.front().name.c_str())
                                    : blank;
                continue;
            }

            QImage out(kThumbW, kThumbH, QImage::Format_ARGB32_Premultiplied);
            out.fill(ui::themedColor("#0B0C0E"));
            QPainter p(&out);
            p.setRenderHint(QPainter::Antialiasing, true);

            if (node.type == "solid") {
                p.fillRect(out.rect(), thumbColor(params, "color", "#80FFD2"));
            } else if (node.type == "color_field") {
                const QString mode = thumbStr(params, "mode", "solid");
                if (mode == QStringLiteral("gradient")) {
                    const double angle = evalThumbParam("angle", 0.0f) * 3.14159265 / 180.0;
                    const double dx = std::cos(angle) * kThumbW * 0.5;
                    const double dy = std::sin(angle) * kThumbH * 0.5;
                    QLinearGradient grad(kThumbW * 0.5 - dx, kThumbH * 0.5 - dy,
                                         kThumbW * 0.5 + dx, kThumbH * 0.5 + dy);
                    grad.setColorAt(0.0, thumbColor(params, "color_a", "#101314"));
                    grad.setColorAt(1.0, thumbColor(params, "color_b", "#80FFD2"));
                    p.fillRect(out.rect(), grad);
                } else if (mode == QStringLiteral("checker")) {
                    const double cells =
                        std::clamp(evalThumbParam("cells", 8.0f), 2.0f, 16.0f);
                    const double cell = std::max(3.0, kThumbH / cells);
                    const double scroll =
                        std::fmod(previewPhase_ * evalThumbParam("speed", 0.0f) * cell,
                                  cell * 2.0);
                    const QColor a = thumbColor(params, "color_a", "#0E1012");
                    const QColor b = thumbColor(params, "color_b", "#80FFD2");
                    const int cols = static_cast<int>(std::ceil(kThumbW / cell)) + 2;
                    const int rows = static_cast<int>(std::ceil(kThumbH / cell)) + 2;
                    for (int r = 0; r < rows; ++r) {
                        for (int c = -1; c < cols; ++c) {
                            p.fillRect(QRectF(c * cell + scroll, r * cell, cell + 1.0,
                                              cell + 1.0),
                                       ((c + r) & 1) ? b : a);
                        }
                    }
                } else {
                    p.fillRect(out.rect(), thumbColor(params, "color", "#80FFD2"));
                }
            } else if (node.type == "gradient") {
                const double angle = evalThumbParam("angle", 0.0f) * 3.14159265 / 180.0;
                const double dx = std::cos(angle) * kThumbW * 0.5;
                const double dy = std::sin(angle) * kThumbH * 0.5;
                QLinearGradient grad(kThumbW * 0.5 - dx, kThumbH * 0.5 - dy,
                                     kThumbW * 0.5 + dx, kThumbH * 0.5 + dy);
                grad.setColorAt(0.0, thumbColor(params, "color_a", "#101314"));
                grad.setColorAt(1.0, thumbColor(params, "color_b", "#80FFD2"));
                p.fillRect(out.rect(), grad);
            } else if (node.type == "checker") {
                const double cells =
                    std::clamp(evalThumbParam("cells", 8.0f), 2.0f, 16.0f);
                const double cell = std::max(3.0, kThumbH / cells);
                const double scroll =
                    std::fmod(previewPhase_ * evalThumbParam("speed", 0.0f) * cell,
                              cell * 2.0);
                const QColor a = thumbColor(params, "color_a", "#0E1012");
                const QColor b = thumbColor(params, "color_b", "#80FFD2");
                const int cols = static_cast<int>(std::ceil(kThumbW / cell)) + 2;
                const int rows = static_cast<int>(std::ceil(kThumbH / cell)) + 2;
                for (int r = 0; r < rows; ++r) {
                    for (int c = -1; c < cols; ++c) {
                        p.fillRect(QRectF(c * cell + scroll, r * cell, cell + 1.0, cell + 1.0),
                                   ((c + r) & 1) ? b : a);
                    }
                }
            } else if (node.type == "shape") {
                const float sz = std::clamp(evalThumbParam("size", 0.5f), 0.05f, 1.0f);
                const int ext = static_cast<int>(kThumbH * sz);
                const QRect r((kThumbW - ext) / 2, (kThumbH - ext) / 2, ext, ext);
                p.setPen(Qt::NoPen);
                p.setBrush(thumbColor(params, "color", "#80FFD2"));
                if (thumbStr(params, "shape", "circle") == QStringLiteral("rect"))
                    p.drawRect(r);
                else
                    p.drawEllipse(r);
            } else if (node.type == "pattern") {
                const QString mode = thumbStr(params, "mode", "lines");
                const QColor col = thumbColor(params, "color", "#80FFD2");
                p.setPen(QPen(col, 1.4));
                p.setBrush(Qt::NoBrush);
                p.translate(kThumbW * 0.5, kThumbH * 0.5);
                if (mode == QStringLiteral("rings")) {
                    for (int r = 4; r < kThumbW / 2; r += 6)
                        p.drawEllipse(QPointF(0, 0), r, r);
                } else {
                    const double rot = evalThumbParam("angle", 45.0f) +
                                       previewPhase_ * evalThumbParam("speed", 0.05f) * 180.0;
                    p.rotate(rot);
                    for (int y = -kThumbW; y <= kThumbW; y += 6)
                        p.drawLine(-kThumbW, y, kThumbW, y);
                }
                p.resetTransform();
            } else if (node.type == "testcard") {
                p.fillRect(out.rect(), thumbColor(params, "background", "#0A0B0C"));
                if (thumbBool(params, "bars", true)) {
                    static const char* kBars[] = {"#E6E6E6", "#E6E619", "#19E6E6", "#19E619",
                                                  "#E619E6", "#E61919", "#1919E6"};
                    for (int b = 0; b < 7; ++b) {
                        p.fillRect(QRect(b * kThumbW / 7, 0, kThumbW / 7 + 1, kThumbH / 2),
                                   QColor(kBars[b]));
                    }
                }
                p.setPen(QPen(thumbColor(params, "line", "#80FFD2"), 1.0));
                if (thumbBool(params, "circles", true))
                    p.drawEllipse(QPointF(kThumbW * 0.5, kThumbH * 0.5), 14, 14);
            } else if (node.type == "noise") {
                const QColor tint = thumbColor(params, "tint", "#FFFFFF");
                uint32_t seed = 0x51ED270Bu + static_cast<uint32_t>(previewPhase_ * 10.0);
                for (int y = 0; y < kThumbH; y += 2) {
                    for (int x = 0; x < kThumbW; x += 2) {
                        seed ^= seed << 13;
                        seed ^= seed >> 17;
                        seed ^= seed << 5;
                        const int v = static_cast<int>(seed & 0xFF);
                        p.fillRect(x, y, 2, 2,
                                   QColor((v * tint.red()) / 255, (v * tint.green()) / 255,
                                          (v * tint.blue()) / 255));
                    }
                }
            } else if (node.type == "strobe") {
                p.fillRect(out.rect(), thumbColor(params, "color", "#FFFFFF"));
            } else if (node.type == "hypercube") {
                p.fillRect(out.rect(), thumbColor(params, "backdrop", "#000000"));
                p.setPen(QPen(thumbColor(params, "color", "#5DFF00"), 1.3));
                p.setBrush(Qt::NoBrush);
                p.drawRect(QRect(kThumbW / 2 - 12, kThumbH / 2 - 10, 18, 16));
                p.drawRect(QRect(kThumbW / 2 - 6, kThumbH / 2 - 6, 18, 16));
            } else if (node.type == "text") {
                p.setPen(thumbColor(params, "color", "#FFFFFF"));
                QFont f = p.font();
                f.setPixelSize(11);
                f.setBold(true);
                p.setFont(f);
                p.drawText(out.rect(), Qt::AlignCenter, thumbStr(params, "text", "RONA"));
            } else if (node.type == "image") {
                const QString path =
                    node.data.is_object()
                        ? QString::fromStdString(node.data.value("path", std::string()))
                        : QString();
                if (!path.isEmpty() && QFileInfo::exists(path)) {
                    auto it = imageFileCache_.find(path);
                    if (it == imageFileCache_.end()) {
                        QImage loaded(path);
                        if (!loaded.isNull())
                            loaded = loaded.scaled(kThumbW, kThumbH, Qt::KeepAspectRatioByExpanding,
                                                   Qt::SmoothTransformation);
                        if (imageFileCache_.size() > 16) imageFileCache_.clear();
                        it = imageFileCache_.emplace(path, std::move(loaded)).first;
                    }
                    if (!it->second.isNull()) p.drawImage(0, 0, it->second);
                }
            } else if (node.type == "transform") {
                const QImage in = inputImg("in");
                const double posX = evalThumbParam("pos_x", 0.0f) * kThumbW / 100.0;
                const double posY = evalThumbParam("pos_y", 0.0f) * kThumbH / 100.0;
                const double sc =
                    std::clamp(evalThumbParam("scale", 100.0f), 0.0f, 400.0f) / 100.0;
                const bool axisScale =
                    params.is_object() &&
                    (params.contains("scale_x") || params.contains("scale_y"));
                const double sx = axisScale
                                      ? std::clamp(evalThumbParam("scale_x", 100.0f), 0.0f,
                                                   400.0f) /
                                            100.0 * sc
                                      : sc;
                const double sy = axisScale
                                      ? std::clamp(evalThumbParam("scale_y", 100.0f), 0.0f,
                                                   400.0f) /
                                            100.0 * sc
                                      : sc;
                const double rot = evalThumbParam("rotation", 0.0f);
                p.translate(kThumbW * 0.5 + posX, kThumbH * 0.5 + posY);
                p.rotate(rot);
                p.scale(sx, sy);
                p.drawImage(-kThumbW * 0.5, -kThumbH * 0.5, in);
                p.resetTransform();
            } else if (node.type == "blend") {
                const QImage a = inputImg("a");
                const QImage b = inputImg("b");
                p.drawImage(0, 0, a);
                const QString mode = thumbStr(params, "mode", "normal");
                if (mode == QStringLiteral("add"))
                    p.setCompositionMode(QPainter::CompositionMode_Plus);
                else if (mode == QStringLiteral("screen"))
                    p.setCompositionMode(QPainter::CompositionMode_Screen);
                else if (mode == QStringLiteral("multiply"))
                    p.setCompositionMode(QPainter::CompositionMode_Multiply);
                p.setOpacity(std::clamp(evalThumbParam("opacity", 1.0f), 0.0f, 1.0f));
                p.drawImage(0, 0, b);
                p.setOpacity(1.0);
                p.setCompositionMode(QPainter::CompositionMode_SourceOver);
            } else if (node.type == "audio_ribbon" || node.type == "audio_displace") {
                p.fillRect(out.rect(), ui::themedColor("#08090C"));
                const QImage in = inputImg("in");
                if (!in.isNull()) p.drawImage(0, 0, in);
                p.setPen(QPen(thumbColor(params, "color_a", "#80FFD2"), 1.3));
                QPainterPath wp;
                for (int x = 0; x <= kThumbW; x += 3) {
                    const double u = static_cast<double>(x) / kThumbW;
                    const double y = kThumbH * 0.5 +
                                     std::sin(u * 10.0 + previewPhase_ * 8.0) * (kThumbH * 0.32);
                    if (x == 0) wp.moveTo(x, y);
                    else wp.lineTo(x, y);
                }
                p.drawPath(wp);
            } else if (node.type == "reaction_diffusion" || node.type == "metaballs") {
                p.fillRect(out.rect(), ui::themedColor("#08090C"));
                const QColor ca = thumbColor(params, "color_a", "#80FFD2");
                p.setPen(Qt::NoPen);
                p.setBrush(ca);
                for (int b = 0; b < 5; ++b) {
                    const double bx = kThumbW * (0.22 + 0.14 * b + 0.06 * std::sin(previewPhase_ * 4.0 + b));
                    const double by = kThumbH * (0.5 + 0.22 * std::cos(previewPhase_ * 3.0 + b * 1.4));
                    p.drawEllipse(QPointF(bx, by), 6.5, 6.5);
                }
            } else if (node.type == "voronoi" || node.type == "parametric_3d" ||
                       node.type == "lsystem") {
                p.fillRect(out.rect(), ui::themedColor("#08090C"));
                p.setPen(QPen(thumbColor(params, "color", "#80FFD2"), 1.2));
                p.setBrush(Qt::NoBrush);
                const QPointF c(kThumbW * 0.5, kThumbH * 0.5);
                for (int k = 0; k < 6; ++k) {
                    const double a = k * 1.0472 + previewPhase_ * 2.0;
                    const QPointF pt(c.x() + std::cos(a) * 14.0, c.y() + std::sin(a) * 11.0);
                    p.drawLine(c, pt);
                    p.drawEllipse(pt, 2.0, 2.0);
                }
            } else if (node.type == "drop_shadow") {
                const QImage in = inputImg("in");
                if (!in.isNull()) {
                    const double ox = evalThumbParam("offset_x", 3.0f) * kThumbW / 100.0;
                    const double oy = evalThumbParam("offset_y", 4.0f) * kThumbH / 100.0;
                    const double blur =
                        std::clamp(evalThumbParam("blur", 4.0f), 0.0f, 30.0f) * kThumbH / 100.0;
                    const double op = std::clamp(evalThumbParam("opacity", 0.65f), 0.0f, 1.0f);
                    const QColor col = QColor::fromRgbF(
                        std::clamp(evalThumbParam("red", 0.0f), 0.0f, 1.0f),
                        std::clamp(evalThumbParam("green", 0.0f), 0.0f, 1.0f),
                        std::clamp(evalThumbParam("blue", 0.0f), 0.0f, 1.0f));
                    QImage silhouette(kThumbW, kThumbH, QImage::Format_ARGB32_Premultiplied);
                    silhouette.fill(Qt::transparent);
                    {
                        QPainter sp(&silhouette);
                        sp.drawImage(0, 0, in);
                        sp.setCompositionMode(QPainter::CompositionMode_SourceIn);
                        sp.fillRect(silhouette.rect(), col);
                    }
                    const int rings = 3;
                    const int steps = 10;
                    p.setOpacity(op * 0.14);
                    for (int ring = rings; ring >= 1; --ring) {
                        const double rad = blur * ring / rings;
                        for (int i = 0; i < steps; ++i) {
                            const double ang = i * 6.2831853 / steps;
                            p.drawImage(QPointF(ox + std::cos(ang) * rad,
                                                oy + std::sin(ang) * rad),
                                        silhouette);
                        }
                    }
                    p.setOpacity(op * 0.5);
                    p.drawImage(QPointF(ox, oy), silhouette);
                    p.setOpacity(1.0);
                    p.drawImage(0, 0, in);
                }
            } else if (node.type == "fx_glitch" || node.type == "trails" ||
                       node.type == "kaleidoscope" || node.type == "cloner" ||
                       node.type == "color_map") {
                const QImage in = inputImg("in");
                if (!in.isNull()) {
                    if (node.type == "cloner") {
                        const int hw = kThumbW / 2;
                        const int hh = kThumbH / 2;
                        const QImage tile = in.scaled(hw, hh);
                        p.drawImage(0, 0, tile);
                        p.drawImage(hw, 0, tile);
                        p.drawImage(0, hh, tile);
                        p.drawImage(hw, hh, tile);
                    } else {
                        p.drawImage(0, 0, in);
                        if (node.type == "trails") {
                            p.setOpacity(0.5);
                            p.drawImage(QRect(6, 4, kThumbW - 12, kThumbH - 8), in);
                            p.setOpacity(1.0);
                        } else if (node.type == "kaleidoscope") {
                            p.drawImage(kThumbW / 2, 0,
                                        in.scaled(kThumbW / 2, kThumbH).mirrored(true, false));
                        }
                    }
                }
            } else if (node.type == "switcher") {
                const QImage in1 = inputImg("in1");
                const QImage in2 = inputImg("in2");
                const bool second = std::fmod(previewPhase_ * 2.0, 2.0) >= 1.0 && !in2.isNull();
                p.drawImage(0, 0, second ? in2 : in1);
            } else if (node.type == "output") {
                p.drawImage(0, 0, inputImg("in"));
            }

            p.end();
            imgs[node.id] = std::move(out);
        }

        attachContainerThumbs(imgs);
        nodeThumbs_.swap(imgs);
        previewsDirty_ = false;
        if (!cardAnimationsEnabled_ && previewTimer_ && previewTimer_->isActive())
            previewTimer_->stop();
        update();
    }

    void paintMidiEditor(QPainter& painter, const core::NodeGraphNode& node,
                         const QRect& rect) {
        const QRect grid = midiGridRect(rect);
        if (grid.width() <= 8 || grid.height() <= 8) return;

        painter.fillRect(grid, ui::themedColor("#101214"));
        painter.setPen(QPen(ui::themedColor("#24282B"), 1.0));
        const int steps = midiSteps(node);
        const auto [low, high] = midiPitchRange(node);
        const int pitches = high - low + 1;
        const double stepWidth = static_cast<double>(grid.width()) / steps;
        const double rowHeight = static_cast<double>(grid.height()) / pitches;
        for (int s = 0; s <= steps; ++s) {
            const int x = static_cast<int>(grid.left() + s * stepWidth);
            painter.setPen(QPen(s % 4 == 0 ? ui::themedColor("#343A3E") : ui::themedColor("#202427"), 1.0));
            painter.drawLine(x, grid.top(), x, grid.bottom());
        }
        for (int p = 0; p <= pitches; ++p) {
            const int y = static_cast<int>(grid.top() + p * rowHeight);
            const int pitch = high - p;
            painter.setPen(QPen(pitch % 12 == 0 ? ui::themedColor("#343A3E") : ui::themedColor("#202427"),
                                1.0));
            painter.drawLine(grid.left(), y, grid.right(), y);
        }

        const std::vector<MidiNote> notes = midiNotes(node);
        for (size_t i = 0; i < notes.size(); ++i) {
            const QRect noteRect = midiNoteRect(node, grid, notes[i]);
            if (!noteRect.intersects(grid)) continue;
            const bool selected = node.id == selectedNoteNode_ &&
                                  static_cast<int>(i) == selectedNote_;
            painter.setPen(QPen(selected ? ui::themedColor("#E8FFF8") : ui::themedColor("#6D5AA8"), 1.0));
            painter.setBrush(selected ? ui::themedColor("#80FFD2") : ui::themedColor("#B18CFF"));
            painter.drawRoundedRect(noteRect.adjusted(1, 1, -1, -1), 2, 2);
        }
        if (notes.empty()) {
            painter.setPen(ui::themedColor("#5A5F63"));
            painter.drawText(grid, Qt::AlignCenter, QStringLiteral("Click to add notes"));
        }
    }

    void paintSequencerCard(QPainter& painter, const core::NodeGraphNode& node,
                            const QRect& rect) {
        const int topY = rect.top() + kNodeHeader + 4 + 4 * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 28) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        ensureCardCache();
        const auto cacheIt = cardCache_.find(node.id);
        if (cacheIt == cardCache_.end() || !cacheIt->second.sequencer) return;
        const core::SequencerConfig& cfg = cacheIt->second.seqCfg;
        const core::MidiSequencerEngine& engine = *cacheIt->second.sequencer;

        // Header strip inside box: Mode badge + Scale + Lock pills
        const QRect infoRow(box.left() + 6, box.top() + 3, box.width() - 12, 14);
        QFont f = painter.font();
        f.setPixelSize(9);
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(ui::themedColor("#B18CFF"));
        const QString modeText =
            QString::fromLatin1(core::sequencerModeName(cfg.mode)).toUpper();
        const QString scaleText =
            (cfg.mode == core::SequencerMode::Drum)
                ? QStringLiteral("GM KIT")
                : QString::fromLatin1(core::sequencerScaleName(cfg.scale)).toUpper();
        painter.drawText(infoRow, Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("%1 · %2").arg(modeText, scaleText));

        QString lockStr;
        if (cfg.lock_rhythm) lockStr += QStringLiteral("[R]");
        if (cfg.lock_pitch) lockStr += QStringLiteral("[P]");
        if (cfg.lock_mod) lockStr += QStringLiteral("[M]");
        if (!lockStr.isEmpty()) {
            painter.setPen(ui::themedColor("#80FFD2"));
            painter.drawText(infoRow, Qt::AlignRight | Qt::AlignVCenter, lockStr);
        }

        // Step bars
        const QRect stepArea(box.left() + 6, infoRow.bottom() + 3, box.width() - 12,
                             std::max(10, box.bottom() - infoRow.bottom() - 6));
        const uint32_t steps = std::clamp<uint32_t>(cfg.steps, 1u, 32u);
        const double stepW = static_cast<double>(stepArea.width()) / steps;
        const uint32_t playStep =
            static_cast<uint32_t>(std::floor(previewPhase_ * 8.0)) % steps;

        for (uint32_t s = 0; s < steps; ++s) {
            const core::StepSignal sig = engine.stepAt(s);
            const int relX0 = static_cast<int>(s * stepW);
            const int relX1 = static_cast<int>((s + 1) * stepW);
            const int x0 = stepArea.left() + relX0;
            const int w = std::max(2, relX1 - relX0 - 1);
            const QRect slotRect(x0, stepArea.top(), w, stepArea.height());
            painter.fillRect(slotRect, (s % 4 == 0) ? ui::themedColor("#1A1E22") : ui::themedColor("#14171A"));

            if (sig.trigger) {
                const int barH = std::max(
                    3, static_cast<int>(std::lround(sig.velocity * stepArea.height())));
                const QRect barRect(x0, stepArea.bottom() - barH + 1, w, barH);
                painter.fillRect(barRect,
                                 (s == playStep) ? ui::themedColor("#80FFD2")
                                 : (sig.ratchet_count > 1) ? ui::themedColor("#FF9F0A")
                                                           : ui::themedColor("#B18CFF"));
            } else if (s == playStep) {
                painter.fillRect(QRect(x0, stepArea.bottom() - 2, w, 2), ui::themedColor("#80FFD2"));
            }
        }
    }

    void paintInstrumentCard(QPainter& painter, const core::NodeGraphNode& node,
                             const QRect& rect) {
        const int topY = rect.top() + kNodeHeader + 4 + 4 * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 24) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        painter.save();
        painter.setClipRect(box.adjusted(1, 1, -1, -1));

        QFont f = painter.font();
        f.setPixelSize(9);
        f.setBold(true);
        painter.setFont(f);

        if (node.type == "drum_synth") {
            const QString kit = thumbStr(node.params, "kit", "analog_808").toUpper();
            painter.setPen(ui::themedColor("#6EA8FF"));
            painter.drawText(QRect(box.left() + 6, box.top() + 2, box.width() - 12, 13),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("KIT · %1").arg(kit));
            static constexpr const char* kPadLabels[8] = {"BD", "SD", "CH", "OH",
                                                          "CP", "TM", "RM", "CY"};
            const QRect padsRect(box.left() + 6, box.top() + 16, box.width() - 12,
                                 std::max(10, box.height() - 20));
            const int padW = std::max(14, (padsRect.width() - 7 * 2) / 8);
            const int activePad = static_cast<int>(std::floor(previewPhase_ * 6.0)) & 7;
            f.setPixelSize(8);
            painter.setFont(f);
            for (int p = 0; p < 8; ++p) {
                const QRect pr(padsRect.left() + p * (padW + 2), padsRect.top(), padW,
                               padsRect.height());
                const bool lit = (p == activePad) || (p == 0 && (activePad % 2 == 0));
                painter.setPen(QPen(lit ? ui::themedColor("#80FFD2") : ui::themedColor("#2C3138"), 1.0));
                painter.setBrush(lit ? ui::themedColor("#1A3830") : ui::themedColor("#16191D"));
                painter.drawRoundedRect(pr, 2, 2);
                painter.setPen(lit ? ui::themedColor("#E8FFF8") : ui::themedColor("#7E848C"));
                painter.drawText(pr, Qt::AlignCenter, QString::fromLatin1(kPadLabels[p]));
            }
        } else if (node.type == "synth") {
            const QString wave = thumbStr(node.params, "wave", "saw").toUpper();
            const int cutoff = static_cast<int>(std::lround(thumbFloat(node.params, "cutoff", 2200.0f)));
            const int reso = static_cast<int>(std::lround(thumbFloat(node.params, "resonance", 0.35f) * 100.0f));
            painter.setPen(ui::themedColor("#6EA8FF"));
            painter.drawText(QRect(box.left() + 6, box.top() + 2, box.width() - 12, 13),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("%1 · %2 Hz · Q %3%").arg(wave).arg(cutoff).arg(reso));

            // Draw ADSR filter envelope preview curve
            const QRect curveRect(box.left() + 6, box.top() + 16, box.width() - 12,
                                  std::max(8, box.height() - 20));
            const float att = std::clamp(thumbFloat(node.params, "attack", 0.01f), 0.001f, 1.0f);
            const float dec = std::clamp(thumbFloat(node.params, "decay", 0.22f), 0.01f, 1.0f);
            const float sus = std::clamp(thumbFloat(node.params, "sustain", 0.45f), 0.0f, 1.0f);
            const float rel = std::clamp(thumbFloat(node.params, "release", 0.18f), 0.01f, 1.0f);
            const float total = att + dec + 0.35f + rel;
            const double xA = curveRect.left() + curveRect.width() * (att / total);
            const double xD = xA + curveRect.width() * (dec / total);
            const double xS = xD + curveRect.width() * (0.35f / total);
            const double ySus = curveRect.bottom() - curveRect.height() * sus;

            QPainterPath envPath;
            envPath.moveTo(curveRect.left(), curveRect.bottom());
            envPath.lineTo(xA, curveRect.top() + 1.0);
            envPath.lineTo(xD, ySus);
            envPath.lineTo(xS, ySus);
            envPath.lineTo(curveRect.right(), curveRect.bottom());
            painter.setPen(QPen(ui::themedColor("#80FFD2"), 1.4));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(envPath);
        }
        painter.restore();
    }

    void paintDrumSequencerCard(QPainter& painter, const core::NodeGraphNode& node,
                                const QRect& rect) {
        const int topY = rect.top() + kNodeHeader + 4 + 3 * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 32) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        painter.save();
        painter.setClipRect(box.adjusted(1, 1, -1, -1));

        ensureCardCache();
        const auto cacheIt = cardCache_.find(node.id);
        if (cacheIt == cardCache_.end() || !cacheIt->second.drumSequencer) {
            painter.restore();
            return;
        }
        const core::DrumSequencerConfig& cfg = cacheIt->second.drumSeqCfg;
        const core::DrumSequencerEngine& engine = *cacheIt->second.drumSequencer;

        const QRect infoRow(box.left() + 6, box.top() + 2, box.width() - 12, 13);
        QFont f = painter.font();
        f.setPixelSize(9);
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(ui::themedColor("#B18CFF"));
        const QString styleText = QString::fromStdString(cfg.pattern_style).toUpper();
        const QString intervalText =
            QString::fromLatin1(core::drumStepIntervalToString(cfg.step_interval)).toUpper();
        painter.drawText(
            infoRow, Qt::AlignLeft | Qt::AlignVCenter,
            QStringLiteral("STEPSEQ · %1 · %2×%3").arg(intervalText).arg(engine.numRows()).arg(engine.numSteps()));
        painter.setPen(ui::themedColor("#80FFD2"));
        painter.drawText(infoRow, Qt::AlignRight | Qt::AlignVCenter, styleText);

        // Draw Syntetika-Studio UIGrid matrix inside box with compact row labels on the left
        const int labelW = 18;
        const QRect gridRect(box.left() + 6 + labelW, infoRow.bottom() + 3,
                             std::max(32, box.width() - 12 - labelW),
                             std::max(16, box.bottom() - infoRow.bottom() - 6));
        const int cols = std::clamp(engine.numSteps(), 1, 32);
        const int rows = std::clamp(engine.numRows(), 1, 16);
        const double cellW = static_cast<double>(gridRect.width()) / cols;
        const double cellH = static_cast<double>(gridRect.height()) / rows;
        const int playCol = static_cast<int>(std::floor(previewPhase_ * 8.0)) % cols;

        static constexpr const char* kShortRowLabels[16] = {
            "K1", "CP", "HC", "HO", "K2", "SN", "H2", "PC",
            "K3", "C2", "H3", "O2", "K4", "S2", "H4", "P2"};
        f.setPixelSize(7);
        f.setBold(false);
        painter.setFont(f);

        for (int r = 0; r < rows; ++r) {
            const int drawRow = (rows - 1) - r; // row 0 (Kick) at bottom, like mGrid->SetFlip(true)
            const int relY0 = static_cast<int>(drawRow * cellH);
            const int relY1 = static_cast<int>((drawRow + 1) * cellH);
            const int y0 = gridRect.top() + relY0;
            const int h = std::max(2, relY1 - relY0 - 1);

            if (h >= 5) {
                painter.setPen(ui::themedColor("#6E747C"));
                painter.drawText(QRect(box.left() + 5, y0, labelW - 2, h),
                                 Qt::AlignRight | Qt::AlignVCenter,
                                 QString::fromLatin1(kShortRowLabels[r & 15]));
            }

            for (int c = 0; c < cols; ++c) {
                const int relX0 = static_cast<int>(c * cellW);
                const int relX1 = static_cast<int>((c + 1) * cellW);
                const int x0 = gridRect.left() + relX0;
                const int w = std::max(2, relX1 - relX0 - 1);
                const QRect cellRect(x0, y0, w, h);
                const float val = engine.getCell(c, r);
                const bool colOn = (c == playCol);
                QColor fill;
                if (val > 0.75f) {
                    fill = colOn ? ui::themedColor("#80FFD2") : ui::themedColor("#B18CFF");
                } else if (val > 0.01f) {
                    fill = colOn ? ui::themedColor("#4EBFA0") : ui::themedColor("#664E96");
                } else {
                    fill = colOn ? ui::themedColor("#252B33")
                           : ((c % 4 == 0) ? ui::themedColor("#1D2127") : ui::themedColor("#15181C"));
                }
                painter.fillRect(cellRect, fill);
            }
        }
        painter.restore();
    }

    void paintDrumPlayerCard(QPainter& painter, const core::NodeGraphNode& node,
                             const QRect& rect) {
        const int topY = rect.top() + kNodeHeader + 4 + 4 * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 32) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        painter.save();
        painter.setClipRect(box.adjusted(1, 1, -1, -1));

        ensureCardCache();
        const auto cacheIt = cardCache_.find(node.id);
        if (cacheIt == cardCache_.end()) {
            painter.restore();
            return;
        }
        const CachedNodeCard& cached = cacheIt->second;

        QFont f = painter.font();
        f.setPixelSize(9);
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(ui::themedColor("#FF9F0A"));
        painter.drawText(
            QRect(box.left() + 6, box.top() + 2, box.width() - 12, 13),
            Qt::AlignLeft | Qt::AlignVCenter,
            QStringLiteral("DRUMPLAYER · 16-PAD 808KIT (SEED %1)").arg(cached.drumKitSeed));

        // 4x4 Drum Pad matrix (matching Syntetika-Studio DrumPlayer::GetAssociatedSampleIndex(x, y):
        // pos = x + (3 - y) * 4)
        const QRect gridRect(box.left() + 6, box.top() + 16, box.width() - 12,
                             std::max(16, box.height() - 20));
        const int padW = std::max(12, (gridRect.width() - 3 * 2) / 4);
        const int padH = std::max(8, (gridRect.height() - 3 * 2) / 4);
        const int activeStep = static_cast<int>(std::floor(previewPhase_ * 8.0)) & 15;
        const int selectedPad =
            node.data.is_object() ? std::clamp(node.data.value("selected_pad", -1), -1, 15) : -1;
        f.setPixelSize(7);
        painter.setFont(f);

        for (int gy = 0; gy < 4; ++gy) {
            for (int gx = 0; gx < 4; ++gx) {
                const int padIdx = gx + (3 - gy) * 4;
                const QRect pr(gridRect.left() + gx * (padW + 2),
                               gridRect.top() + gy * (padH + 2), padW, padH);
                const bool lit = (padIdx == (activeStep % 8)) ||
                                 (padIdx == 0 && (activeStep % 4 == 0));
                const bool isSel = (padIdx == selectedPad);
                painter.setPen(QPen(isSel ? ui::themedColor("#80FFD2")
                                    : lit ? ui::themedColor("#FF9F0A")
                                          : ui::themedColor("#2C3138"),
                                    1.0));
                painter.setBrush(lit ? ui::themedColor("#3A2408") : ui::themedColor("#16191D"));
                painter.drawRoundedRect(pr, 2, 2);
                painter.setPen(lit ? ui::themedColor("#FFE8C2") : ui::themedColor("#9DA3AB"));
                painter.drawText(pr, Qt::AlignCenter,
                                 cached.drumPadLabels[static_cast<size_t>(padIdx)]);
            }
        }
        painter.restore();
    }

    void paintEuclideanCard(QPainter& painter, const core::NodeGraphNode& node,
                            const QRect& rect) {
        const int topY = rect.top() + kNodeHeader + 4 + 2 * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 40) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        painter.save();
        painter.setClipRect(box.adjusted(1, 1, -1, -1));

        ensureCardCache();
        const auto cacheIt = cardCache_.find(node.id);
        if (cacheIt == cardCache_.end() || !cacheIt->second.euclideanSequencer) {
            painter.restore();
            return;
        }
        const core::EuclideanSequencerConfig& cfg = cacheIt->second.eucCfg;
        const core::EuclideanSequencerEngine& engine = *cacheIt->second.euclideanSequencer;

        // Left side: 4 concentric Euclidean rings + rotating lime transport line
        // (Matches Syntetika-Studio EuclideanSequencer::DrawModule & EuclideanSequencerRing::Draw)
        const int dialSize = std::min(box.height() - 8, box.width() / 2);
        const QPointF center(box.left() + 8 + dialSize * 0.5, box.center().y());
        const double maxR = std::max(14.0, dialSize * 0.44);

        static const QColor kRingColors[4] = {
            ui::themedColor(QColor(255, 150, 150)),
            ui::themedColor(QColor(255, 255, 150)),
            ui::themedColor(QColor(150, 255, 255)),
            ui::themedColor(QColor(150, 150, 255)),
        };

        for (int r = 0; r < core::kNumEuclideanRings; ++r) {
            const double radius = maxR * (1.0 - r * 0.21);
            const core::EuclideanRingConfig& rc = cfg.rings[static_cast<size_t>(r)];
            const QColor col =
                (rc.steps == 0 || rc.onsets == 0) ? kRingColors[r].darker(180) : kRingColors[r];
            painter.setPen(QPen(col, 1.1));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(center, radius, radius);

            const int len = std::clamp(rc.steps, 0, core::kEuclideanMaxSteps);
            for (int i = 0; i < len; ++i) {
                const double pos = (static_cast<double>(i) / len) - rc.offset;
                const double angle = pos * 6.283185307179586;
                const double sx = std::sin(angle);
                const double cy = -std::cos(angle);
                const QPointF p1(center.x() + sx * (radius - 2.0),
                                 center.y() + cy * (radius - 2.0));
                const QPointF p2(center.x() + sx * (radius + 2.0),
                                 center.y() + cy * (radius + 2.0));
                painter.drawLine(p1, p2);

                const float stepVal = engine.ringStepValue(r, i);
                if (stepVal > 0.01f) {
                    const QPointF pt(center.x() + sx * radius, center.y() + cy * radius);
                    painter.setBrush(col);
                    painter.drawEllipse(pt, 2.6, 2.6);
                }
            }
        }

        // Rotating lime transport hand (Syntetika-Studio line 186)
        const double barPos = std::fmod(previewPhase_ * 0.5, 1.0);
        const double handAngle = barPos * 6.283185307179586;
        painter.setPen(QPen(ui::themedColor("#80FFD2"), 1.4));
        painter.drawLine(center,
                         QPointF(center.x() + std::sin(handAngle) * (maxR + 4.0),
                                 center.y() - std::cos(handAngle) * (maxR + 4.0)));

        // Right side: Ring summary table (E(k, n) + rotation)
        const int tableX = box.left() + dialSize + 14;
        const int tableW = std::max(20, box.right() - tableX - 6);
        QFont f = painter.font();
        f.setPixelSize(8);
        f.setBold(true);
        painter.setFont(f);
        const int rowH = std::max(12, (box.height() - 10) / 4);
        for (int r = 0; r < core::kNumEuclideanRings; ++r) {
            const core::EuclideanRingConfig& rc = cfg.rings[static_cast<size_t>(r)];
            painter.setPen(kRingColors[r]);
            const QRect rRect(tableX, box.top() + 5 + r * rowH, tableW, rowH);
            painter.drawText(
                rRect, Qt::AlignLeft | Qt::AlignVCenter,
                QStringLiteral("R%1: E(%2,%3) rot %4 · N%5")
                    .arg(r)
                    .arg(rc.onsets)
                    .arg(rc.steps)
                    .arg(rc.rotation)
                    .arg(rc.pitch));
        }

        painter.restore();
    }

    void paintM185Card(QPainter& painter, const core::NodeGraphNode& node, const QRect& rect) {
        const int topY = rect.top() + kNodeHeader + 4 + 2 * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 32) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        painter.save();
        painter.setClipRect(box.adjusted(1, 1, -1, -1));

        ensureCardCache();
        const auto cacheIt = cardCache_.find(node.id);
        if (cacheIt == cardCache_.end() || !cacheIt->second.m185Sequencer) {
            painter.restore();
            return;
        }
        const core::M185SequencerConfig& cfg = cacheIt->second.m185Cfg;
        const core::M185SequencerEngine& engine = *cacheIt->second.m185Sequencer;

        QFont f = painter.font();
        f.setPixelSize(9);
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(ui::themedColor("#B18CFF"));
        const QRect infoRow(box.left() + 6, box.top() + 2, box.width() - 12, 13);
        painter.drawText(
            infoRow, Qt::AlignLeft | Qt::AlignVCenter,
            QStringLiteral("M185 · %1 PULSES · %2")
                .arg(engine.totalPulses())
                .arg(QString::fromStdString(cfg.preset).toUpper()));

        const QRect stageArea(box.left() + 6, infoRow.bottom() + 3, box.width() - 12,
                              std::max(16, box.bottom() - infoRow.bottom() - 6));
        const double stageW = static_cast<double>(stageArea.width()) / core::kNumM185Steps;
        const int activeStage = engine.activeStageIndex(previewPhase_ * 2.0);
        static constexpr const char* kGateNames[4] = {"RPT", "1X", "HLD", "---"};
        f.setPixelSize(7);
        painter.setFont(f);

        for (int i = 0; i < core::kNumM185Steps; ++i) {
            const core::M185Step& st = engine.config().steps[static_cast<size_t>(i)];
            const int relX0 = static_cast<int>(i * stageW);
            const int relX1 = static_cast<int>((i + 1) * stageW);
            const int x0 = stageArea.left() + relX0;
            const int w = std::max(4, relX1 - relX0 - 2);
            const QRect slot(x0, stageArea.top(), w, stageArea.height());
            const bool isAct = (i == activeStage);

            painter.fillRect(slot, isAct ? ui::themedColor("#202830") : ui::themedColor("#15181C"));
            const float normPitch = std::clamp((st.pitch - 36) / 36.0f, 0.12f, 1.0f);
            const int barH = static_cast<int>(normPitch * (stageArea.height() - 14));
            const QRect barRect(x0 + 1, stageArea.bottom() - 12 - barH, std::max(2, w - 2), barH);
            const QColor barCol = (st.gate == core::M185GateType::Rest) ? ui::themedColor("#2C3036")
                                  : isAct                               ? ui::themedColor("#80FFD2")
                                  : (st.gate == core::M185GateType::Hold) ? ui::themedColor("#FF9F0A")
                                                                          : ui::themedColor("#B18CFF");
            painter.fillRect(barRect, barCol);

            painter.setPen(isAct ? ui::themedColor("#FFFFFF") : ui::themedColor("#8E949C"));
            painter.drawText(QRect(x0, stageArea.top() + 1, w, 10), Qt::AlignCenter,
                             QStringLiteral("%1p").arg(st.pulse_count));
            painter.drawText(QRect(x0, stageArea.bottom() - 11, w, 10), Qt::AlignCenter,
                             QString::fromLatin1(kGateNames[static_cast<int>(st.gate) & 3]));
        }

        painter.restore();
    }

    void paintSyntetikaAudioCard(QPainter& painter, const core::NodeGraphNode& node,
                                 const QRect& rect, int numPortRows) {
        const int topY = rect.top() + kNodeHeader + 4 + numPortRows * kPortRow;
        const int botY = rect.bottom() - kNodeFooter - 4;
        if (botY - topY < 24) return;

        const QRect box(rect.left() + 10, topY, rect.width() - 20, botY - topY);
        painter.setPen(QPen(ui::themedColor("#2A2E34"), 1.0));
        painter.setBrush(ui::themedColor("#101214"));
        painter.drawRoundedRect(box, 3, 3);

        painter.save();
        painter.setClipRect(box.adjusted(1, 1, -1, -1));

        QFont f = painter.font();
        f.setPixelSize(9);
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(ui::themedColor("#FF9F0A"));

        const QRect headerR(box.left() + 6, box.top() + 2, box.width() - 12, 13);
        const QRect bodyR(box.left() + 6, box.top() + 16, box.width() - 12,
                          std::max(8, box.height() - 20));

        if (node.type == "karplus_strong") {
            const QString src = thumbStr(node.params, "source_type", "mix").toUpper();
            const int fb = static_cast<int>(std::lround(thumbFloat(node.params, "feedback", 0.985f) * 100.0f));
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("PLUCK · %1 · FB %2%").arg(src).arg(fb));
            QPainterPath path;
            for (int x = 0; x <= bodyR.width(); x += 2) {
                const double t = static_cast<double>(x) / std::max(1, bodyR.width());
                const double env = std::exp(-t * 2.8);
                const double y = bodyR.center().y() +
                                 std::sin(t * 28.0 + previewPhase_ * 12.0) * env *
                                     (bodyR.height() * 0.44);
                if (x == 0) path.moveTo(bodyR.left() + x, y);
                else path.lineTo(bodyR.left() + x, y);
            }
            painter.setPen(QPen(ui::themedColor("#80FFD2"), 1.3));
            painter.drawPath(path);
        } else if (node.type == "model_d") {
            const QString mode = thumbStr(node.params, "filter_mode", "lowpass").toUpper();
            const int cut = static_cast<int>(std::lround(thumbFloat(node.params, "cutoff", 1600.0f)));
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("MOOG 4-POLE · %1 · %2 Hz").arg(mode).arg(cut));
            QPainterPath path;
            for (int x = 0; x <= bodyR.width(); x += 2) {
                const double t = static_cast<double>(x) / std::max(1, bodyR.width());
                const double w = std::sin(t * 18.0 + previewPhase_ * 6.0) * 0.5 +
                                 std::sin(t * 36.0 - previewPhase_ * 4.0) * 0.3;
                const double y = bodyR.center().y() + w * (bodyR.height() * 0.42);
                if (x == 0) path.moveTo(bodyR.left() + x, y);
                else path.lineTo(bodyR.left() + x, y);
            }
            painter.setPen(QPen(ui::themedColor("#FF9F0A"), 1.4));
            painter.drawPath(path);
        } else if (node.type == "granulator") {
            const int len = static_cast<int>(std::lround(thumbFloat(node.params, "grain_length", 65.0f)));
            const int ov = static_cast<int>(std::lround(thumbFloat(node.params, "overlap", 8.0f)));
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("GRAINS · %1 ms · %2× OVERLAP").arg(len).arg(ov));
            painter.setPen(Qt::NoPen);
            for (int g = 0; g < 14; ++g) {
                const double gx = std::fmod((g * 0.173) + previewPhase_ * (0.3 + (g % 3) * 0.15), 1.0);
                const double gy = std::fmod((g * 0.291) + 0.15, 0.85);
                painter.setBrush((g & 1) ? ui::themedColor("#80FFD2") : ui::themedColor("#FF9F0A"));
                painter.drawEllipse(
                    QPointF(bodyR.left() + gx * bodyR.width(), bodyR.top() + gy * bodyR.height()),
                    2.5, 2.5);
            }
        } else if (node.type == "stutter") {
            const QString iv = thumbStr(node.params, "interval", "16n").toUpper();
            const int ch = static_cast<int>(std::lround(thumbFloat(node.params, "chance", 0.35f) * 100.0f));
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("STUTTER · %1 · %2% AUTO").arg(iv).arg(ch));
            const int slices = 8;
            const int sw = std::max(4, (bodyR.width() - (slices - 1) * 2) / slices);
            const int act = static_cast<int>(std::floor(previewPhase_ * 8.0)) % slices;
            for (int s = 0; s < slices; ++s) {
                const QRect sr(bodyR.left() + s * (sw + 2), bodyR.top(), sw, bodyR.height());
                painter.fillRect(sr, (s == act) ? ui::themedColor("#FF9F0A") : ui::themedColor("#1C2026"));
            }
        } else if (node.type == "reverb" || node.type == "multitap_delay") {
            const bool isRev = (node.type == "reverb");
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             isRev ? QStringLiteral("FREEVERB · STEREO HALL")
                                   : QStringLiteral("MULTITAP · PING-PONG DELAY"));
            const int bars = isRev ? 12 : 4;
            const int bw = std::max(4, (bodyR.width() - (bars - 1) * 3) / bars);
            for (int b = 0; b < bars; ++b) {
                const double decay = std::exp(-b * (isRev ? 0.18 : 0.35));
                const int bh = std::max(3, static_cast<int>(bodyR.height() * decay));
                const QRect br(bodyR.left() + b * (bw + 3), bodyR.bottom() - bh, bw, bh);
                painter.fillRect(br, (b & 1) ? ui::themedColor("#80FFD2") : ui::themedColor("#FF9F0A"));
            }
        } else if (node.type == "pumper") {
            // Matches Syntetika-Studio Pumper::DrawModule ducking curve + moving beat cursor
            ensureCardCache();
            const QString iv = thumbStr(node.params, "interval", "4n").toUpper();
            const int amt = static_cast<int>(std::lround(thumbFloat(node.params, "amount", 0.8f) * 100.0f));
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("PUMPER · %1 · %2% DUCK").arg(iv).arg(amt));
            const auto cacheIt = cardCache_.find(node.id);
            if (cacheIt != cardCache_.end() && cacheIt->second.pumper) {
                const core::PumperEngine& pEng = *cacheIt->second.pumper;
                QPainterPath path;
                for (int x = 0; x <= bodyR.width(); x += 2) {
                    const double bPos = static_cast<double>(x) / std::max(1, bodyR.width());
                    const float val = pEng.evaluateAtBeat(bPos);
                    const double y = bodyR.bottom() - val * (bodyR.height() - 2);
                    if (x == 0) path.moveTo(bodyR.left() + x, y);
                    else path.lineTo(bodyR.left() + x, y);
                }
                painter.setPen(QPen(ui::themedColor("#F53A87"), 1.5));
                painter.drawPath(path);
            }
            const int curX =
                bodyR.left() + static_cast<int>(std::fmod(previewPhase_ * 2.0, 1.0) * bodyR.width());
            painter.setPen(QPen(ui::themedColor("#FFFFFF"), 1.0));
            painter.drawLine(curX, bodyR.top(), curX, bodyR.bottom());
        } else if (node.type == "metallic") {
            const QString mat = thumbStr(node.params, "material", "gamelan_bronze").toUpper();
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("MODAL · %1").arg(mat));
            const int partials = 8;
            const int pw = std::max(4, (bodyR.width() - (partials - 1) * 3) / partials);
            for (int p = 0; p < partials; ++p) {
                const double hFrac = std::exp(-p * 0.25) *
                                     (0.75 + 0.25 * std::sin(previewPhase_ * 10.0 + p * 1.4));
                const int bh = std::max(3, static_cast<int>(bodyR.height() * hFrac));
                const QRect br(bodyR.left() + p * (pw + 3), bodyR.bottom() - bh, pw, bh);
                painter.fillRect(br, (p & 1) ? ui::themedColor("#FF9F0A") : ui::themedColor("#80FFD2"));
            }
        } else if (node.type == "wavetable") {
            ensureCardCache();
            const QString tbl = thumbStr(node.params, "table", "basic_shapes").toUpper();
            const float wPos = thumbFloat(node.params, "wave_pos", 0.35f);
            const float warp = thumbFloat(node.params, "warp", 0.0f);
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                             QStringLiteral("WT · %1 · POS %2%").arg(tbl).arg(static_cast<int>(wPos * 100)));
            const auto cacheIt = cardCache_.find(node.id);
            const core::WavetableBankKind wtType =
                (cacheIt != cardCache_.end()) ? cacheIt->second.wavetableCfg.table
                                              : core::WavetableBankKind::BasicShapes;
            QPainterPath path;
            for (int x = 0; x <= bodyR.width(); x += 2) {
                const double ph = static_cast<double>(x) / std::max(1, bodyR.width());
                const float s = core::WavetableSynthEngine::sampleWavetable(wtType, ph, wPos, warp);
                const double y = bodyR.center().y() - s * (bodyR.height() * 0.42);
                if (x == 0) path.moveTo(bodyR.left() + x, y);
                else path.lineTo(bodyR.left() + x, y);
            }
            painter.setPen(QPen(ui::themedColor("#80FFD2"), 1.4));
            painter.drawPath(path);
        } else if (node.type == "transient_shaper" || node.type == "audio_analyze") {
            const bool isAnalyze = (node.type == "audio_analyze");
            const QString subTitle =
                isAnalyze ? QStringLiteral("ANALYZE · %1")
                                .arg(thumbStr(node.params, "band", "onset").toUpper())
                          : QStringLiteral("TRANSIENT · ATT %1 / SUS %2")
                                .arg(static_cast<int>(thumbFloat(node.params, "attack", 0.45f) * 100))
                                .arg(static_cast<int>(thumbFloat(node.params, "sustain", 0.15f) * 100));
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter, subTitle);
            const int bands = 8;
            const int bw = std::max(4, (bodyR.width() - (bands - 1) * 3) / bands);
            for (int b = 0; b < bands; ++b) {
                const double lv = 0.25 + 0.72 * std::fabs(std::sin(previewPhase_ * 7.0 + b * 0.85));
                const int bh = std::max(3, static_cast<int>(bodyR.height() * lv));
                const QRect br(bodyR.left() + b * (bw + 3), bodyR.bottom() - bh, bw, bh);
                painter.fillRect(br, (b < 2) ? ui::themedColor("#FF9F0A") : ui::themedColor("#80FFD2"));
            }
        } else if (node.type == "bouncing_balls") {
            ensureCardCache();
            const auto cacheIt = cardCache_.find(node.id);
            if (cacheIt != cardCache_.end() && cacheIt->second.bouncingBalls) {
                const core::BouncingBallsConfig& bCfg = cacheIt->second.ballsCfg;
                const core::BouncingBallsEngine& bEng = *cacheIt->second.bouncingBalls;
                painter.setPen(ui::themedColor("#B18CFF"));
                painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                                 QStringLiteral("PHYSICS · %1 BALLS · G %2")
                                     .arg(bCfg.num_balls)
                                     .arg(bCfg.gravity, 0, 'f', 1));
                painter.setPen(QPen(ui::themedColor("#2E333B"), 1.0));
                painter.drawLine(bodyR.left(), bodyR.bottom() - 2, bodyR.right(), bodyR.bottom() - 2);
                const int n = std::clamp(bCfg.num_balls, 1, 8);
                const double slotW = static_cast<double>(bodyR.width()) / n;
                painter.setPen(Qt::NoPen);
                for (int b = 0; b < n; ++b) {
                    const float h = bEng.ballHeightAtBeat(b, previewPhase_ * 4.0);
                    const double cx = bodyR.left() + (b + 0.5) * slotW;
                    const double cy = bodyR.bottom() - 6.0 - h * (bodyR.height() - 10.0);
                    painter.setBrush((h < 0.08f) ? ui::themedColor("#80FFD2") : ui::themedColor("#B18CFF"));
                    painter.drawEllipse(QPointF(cx, cy), 4.0, 4.0);
                }
            }
        } else if (node.type == "midi_in" || node.type == "midi_layer") {
            const bool midiLayer = node.type == "midi_layer";
            const QString src = thumbStr(node.params, "source", "clip_and_hw");
            const QString srcLabel = midiLayer ? QStringLiteral("MIDI LAYER")
                                     : (src == QStringLiteral("clip"))       ? QStringLiteral("CLIP PANEL")
                                     : (src == QStringLiteral("hardware")) ? QStringLiteral("HW MIDI")
                                                                           : QStringLiteral("CLIP + HW");
            const int ch = static_cast<int>(std::lround(thumbFloat(node.params, "channel", 0.0f)));
            const int tr = static_cast<int>(std::lround(thumbFloat(node.params, "transpose", 0.0f)));
            painter.setPen(ui::themedColor("#80FFD2"));
            const QString headerText =
                midiLayer ? QStringLiteral("%1 · %2%3")
                                .arg(srcLabel)
                                .arg(tr >= 0 ? QStringLiteral("+") : QString())
                                .arg(tr)
                          : QStringLiteral("%1 · CH %2 · %3%4")
                                .arg(srcLabel)
                                .arg(ch <= 0 ? QStringLiteral("ALL") : QString::number(ch))
                                .arg(tr >= 0 ? QStringLiteral("+") : QString())
                                .arg(tr);
            painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter, headerText);
            // Mini piano-roll stream preview bars
            const int lanes = 5;
            const int lh = std::max(3, (bodyR.height() - (lanes - 1) * 2) / lanes);
            const int act = static_cast<int>(std::floor(previewPhase_ * 8.0)) % 8;
            for (int r = 0; r < lanes; ++r) {
                const int y = bodyR.top() + r * (lh + 2);
                painter.fillRect(QRect(bodyR.left(), y, bodyR.width(), lh), ui::themedColor("#15191F"));
                const int segX = bodyR.left() + (((r * 3 + act) % 8) * bodyR.width()) / 8;
                const int segW = std::max(8, bodyR.width() / 5);
                painter.fillRect(
                    QRect(segX, y, std::min(segW, bodyR.right() - segX + 1), lh),
                    (r == (act % lanes)) ? ui::themedColor("#80FFD2") : ui::themedColor("#B18CFF"));
            }
        } else if (node.type == "chorder" || node.type == "arpeggiator" ||
                   node.type == "note_echo") {
            painter.setPen(ui::themedColor("#B18CFF"));
            if (node.type == "chorder") {
                painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                                 QStringLiteral("CHORDER · %1")
                                     .arg(thumbStr(node.params, "chord_type", "triad").toUpper()));
            } else if (node.type == "arpeggiator") {
                painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                                 QStringLiteral("ARP · %1 · %2")
                                     .arg(thumbStr(node.params, "mode", "up").toUpper())
                                     .arg(thumbStr(node.params, "interval", "16n").toUpper()));
            } else {
                painter.drawText(headerR, Qt::AlignLeft | Qt::AlignVCenter,
                                 QStringLiteral("ECHO %1× · RATCHET %2×")
                                     .arg(static_cast<int>(thumbFloat(node.params, "echoes", 3.0f)))
                                     .arg(static_cast<int>(thumbFloat(node.params, "ratchet", 1.0f))));
            }
            const int cols = 6;
            const int cw = std::max(6, (bodyR.width() - (cols - 1) * 4) / cols);
            const int act = static_cast<int>(std::floor(previewPhase_ * 8.0)) % cols;
            for (int c = 0; c < cols; ++c) {
                const double frac =
                    (node.type == "note_echo") ? std::exp(-c * 0.32)
                    : (node.type == "chorder") ? (0.35 + (c % 3) * 0.30)
                                               : (0.25 + (static_cast<double>(c) / cols) * 0.72);
                const int bh = std::max(4, static_cast<int>(bodyR.height() * frac));
                const QRect br(bodyR.left() + c * (cw + 4), bodyR.bottom() - bh, cw, bh);
                painter.fillRect(br, (c == act) ? ui::themedColor("#80FFD2") : ui::themedColor("#B18CFF"));
            }
        }

        painter.restore();
    }

    void paint() {
        QPainter painter(this);
        paintOn(painter);
    }

    void paintBreadcrumb(QPainter& painter) {
        const QStringList labels = breadcrumbLabels();
        breadcrumbHits_.clear();
        QFont font = painter.font();
        font.setPixelSize(10);
        font.setBold(false);
        painter.setFont(font);
        const QFontMetrics metrics(font);
        constexpr int kPad = 9;
        constexpr int kSeparator = 14;
        constexpr int kTop = 10;
        constexpr int kHeight = 22;
        int totalWidth = 14;
        for (int i = 0; i < labels.size(); ++i) {
            totalWidth += metrics.horizontalAdvance(labels[i]) + kPad * 2;
            if (i + 1 < labels.size()) totalWidth += kSeparator;
        }
        const QRect bar(8, kTop, totalWidth, kHeight);
        painter.fillRect(bar, ui::themedColor("#121517"));
        painter.setPen(QPen(ui::themedColor("#2B3138"), 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(bar);
        int x = bar.left() + 7;
        for (int i = 0; i < labels.size(); ++i) {
            const int textWidth = metrics.horizontalAdvance(labels[i]);
            const QRect item(x, bar.top() + 1, textWidth + kPad * 2, bar.height() - 2);
            const bool active = (i == labels.size() - 1);
            if (active) {
                QColor fill = ui::token("accent");
                fill.setAlpha(34);
                painter.fillRect(item.adjusted(1, 1, -1, -1), fill);
            }
            painter.setPen(active ? ui::token("accent") : ui::themedColor("#A7ADB4"));
            painter.drawText(item, Qt::AlignCenter, labels[i]);
            breadcrumbHits_.push_back(BreadcrumbHit{QRect(x, bar.top(), textWidth + kPad * 2,
                                                          bar.height()),
                                                    static_cast<size_t>(i)});
            x += textWidth + kPad * 2;
            if (i + 1 < labels.size()) {
                painter.setPen(ui::themedColor("#5A6068"));
                painter.drawText(QRect(x, bar.top(), kSeparator, bar.height()),
                                 Qt::AlignCenter, QStringLiteral("/"));
                x += kSeparator;
            }
        }
    }

    void paintOn(QPainter& painter) {
        // Flat, lightweight canvas: no antialiasing/glow/shadow passes. Cards, flags and
        // sockets are plain rectangles; only one subtle grid is drawn.
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.fillRect(rect(), ui::themedColor("#0F1113"));

        const auto drawGrid = [&](double spacing, const QColor& color) {
            const double step = spacing * zoom_;
            if (step < 4.0) return;
            painter.setPen(QPen(color, 1.0));
            double offset = std::fmod(pan_.x(), step);
            if (offset < 0.0) offset += step;
            for (double x = offset; x < width(); x += step)
                painter.drawLine(QPointF(x, 0.0), QPointF(x, height()));
            offset = std::fmod(pan_.y(), step);
            if (offset < 0.0) offset += step;
            for (double y = offset; y < height(); y += step)
                painter.drawLine(QPointF(0.0, y), QPointF(width(), y));
        };
        if (showGrid_) drawGrid(24.0, ui::themedColor("#1B1E22"));

        painter.save();
        painter.setTransform(viewTransform());
        const QRectF visibleGraph(toGraph(QPoint(0, 0)),
                                  toGraph(QPoint(width(), height())));
        const QRect visibleAligned = visibleGraph.normalized().toAlignedRect().adjusted(
            -48, -48, 48, 48);

        // 0. Group/comment frames sit behind cables and operator nodes.
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            const core::NodeGraphNode& node = graph_.nodes[i];
            if (node.type != "frame") continue;
            const QRect rect = nodeRect(i);
            if (!rect.intersects(visibleAligned)) continue;
            const bool selected =
                selection_.count(node.id) != 0 || node.id == selected_;
            const bool hovered = static_cast<int>(i) == hoverNode_;
            const QColor baseColor = thumbColor(node.params, "color", "#3A7F6E");
            QColor fill = baseColor;
            fill.setAlpha(selected ? 46 : 28);
            QColor headerFill = baseColor;
            headerFill.setAlpha(selected ? 120 : 85);
            QColor border = selected ? baseColor.lighter(145)
                            : hovered ? baseColor.lighter(120)
                                      : baseColor;
            border.setAlpha(selected ? 235 : 170);

            painter.fillRect(rect, fill);
            painter.setPen(QPen(border, selected ? 2.0 : 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(rect);
            painter.fillRect(
                QRect(rect.left() + 1, rect.top() + 1, rect.width() - 2, kNodeHeader),
                headerFill);

            QFont f = painter.font();
            f.setPixelSize(11);
            f.setBold(true);
            painter.setFont(f);
            painter.setPen(ui::themedColor("#F2F5F7"));
            const QString title = thumbStr(node.params, "title", "Group");
            painter.drawText(QRect(rect.left() + 10, rect.top(), rect.width() - 20, kNodeHeader),
                             Qt::AlignVCenter | Qt::AlignLeft, title);

            const QString comment = thumbStr(node.params, "comment", "");
            if (!comment.isEmpty()) {
                f.setPixelSize(9);
                f.setBold(false);
                painter.setFont(f);
                painter.setPen(ui::themedColor(QColor(235, 240, 245, 190)));
                painter.drawText(rect.adjusted(10, kNodeHeader + 6, -10, -10),
                                 Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, comment);
            }

        }

        // Cables first, so nodes sit on top of the wires.
        const uint32_t hoveredNodeId =
            (hoverNode_ >= 0 && hoverNode_ < static_cast<int>(graph_.nodes.size()))
                ? graph_.nodes[static_cast<size_t>(hoverNode_)].id
                : 0u;
        const core::NodeGraphCable* hoveredCablePtr =
            (hoverCable_ >= 0 && hoverCable_ < static_cast<int>(graph_.cables.size()))
                ? &graph_.cables[static_cast<size_t>(hoverCable_)]
                : nullptr;

        // While a node is dragged, hidden-cable mode skips every static wire; the cables
        // return on mouse release. The temporary wire for a live cable drag is drawn below
        // so wiring feedback is never lost.
        const bool hideCablesForDrag =
            hideCablesWhileDragging_ && draggingNode_ >= 0 && dragMoved_;
        if (!hideCablesForDrag) {
            for (size_t i = 0; i < graph_.cables.size(); ++i) {
                const core::NodeGraphCable& cable = graph_.cables[i];
                QPoint from;
                QPoint to;
                QPainterPath path;
                core::NodePortType type = core::NodePortType::Float;
                if (!cableGeometry(cable, &from, &to, &path, &type)) continue;
                if (!QRect(from, to).normalized().adjusted(-48, -48, 48, 48).intersects(
                        visibleAligned))
                    continue;
                const bool hovered = static_cast<int>(i) == hoverCable_;
                const bool selected = static_cast<int>(i) == selectedCable_;
                const bool nodePathLit =
                    hoveredNodeId != 0 && (cable.from == hoveredNodeId || cable.to == hoveredNodeId);
                const bool invalid = invalidCables_.count(i) != 0;
                const QColor base = invalid ? ui::themedColor("#FF453A") : portColor(type);

                QColor line = base;
                if (selected) line = ui::themedColor("#F4FFFC");
                else if (hovered || nodePathLit) line = base.lighter(125);
                QPen pen(line, selected ? 2.4
                                        : type == core::NodePortType::Timeline ? 2.2
                                        : type == core::NodePortType::Float ? 1.4 : 1.9);
                if ((type == core::NodePortType::Float || type == core::NodePortType::Timeline ||
                     invalid) && !selected)
                    pen.setStyle(Qt::DashLine);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(pen);
                painter.drawPath(path);
                painter.fillRect(QRect(from.x() - 2, from.y() - 2, 5, 5), line);
                painter.fillRect(QRect(to.x() - 2, to.y() - 2, 5, 5), line);
            }
        }

        if (cableDrag_) {
            const auto fromIndex = nodeIndexFor(cableFromNode_);
            if (fromIndex) {
                int row = 0;
                core::NodePortType type = core::NodePortType::Float;
                const auto fromOuts = visibleOutputs(*fromIndex);
                for (size_t i = 0; i < fromOuts.size(); ++i)
                    if (fromOuts[i].name == cableFromPort_) {
                        row = static_cast<int>(i);
                        type = fromOuts[i].type;
                    }
                const QRect rect = nodeRect(*fromIndex);
                const QPoint a(rect.right(), portCenterY(*fromIndex, row));
                const QPainterPath path = buildWirePath(a, cableTo_, orthogonalCables_);
                // No fill: the brush may still hold the last cable's endpoint colour, and
                // an unreset brush turns the whole cubic into a solid band while dragging.
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(portColor(type), 1.6, Qt::DashLine));
                painter.drawPath(path);
                painter.fillRect(QRect(a.x() - 2, a.y() - 2, 5, 5), portColor(type));
            }
        }

        bool cableDragActive = false;
        core::NodePortType cableDragType = core::NodePortType::Float;
        if (cableDrag_) {
            if (const auto fromIndex = nodeIndexFor(cableFromNode_)) {
                const auto fromOuts = visibleOutputs(*fromIndex);
                for (const core::NodePortSpec& out : fromOuts) {
                    if (out.name == cableFromPort_) {
                        cableDragActive = true;
                        cableDragType = out.type;
                        break;
                    }
                }
            }
        }

        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            const core::NodeGraphNode& node = graph_.nodes[i];
            if (node.type == "frame") continue;
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec) continue;
            const QRect rect = nodeRect(i);
            if (!rect.intersects(visibleAligned)) continue;
            const bool selected =
                selection_.count(node.id) != 0 || node.id == selected_;
            const bool hovered = static_cast<int>(i) == hoverNode_;
            const bool bypass = node.data.is_object() && node.data.value("bypass", false);
            const bool collapsed = nodeCollapsed(node);
            const auto errIt = nodeErrors_.find(node.id);
            const bool hasError = (errIt != nodeErrors_.end());
            const bool isContainer = node.type == "container";
            const QColor accent = isContainer ? thumbColor(node.params, "color", "#4DA3FF")
                                              : categoryColor(spec->category);

            painter.save();
            if (bypass) painter.setOpacity(0.55);

            painter.fillRect(rect, ui::themedColor("#17191C"));
            painter.setPen(QPen(hasError ? ui::themedColor("#FF453A")
                                : selected ? accent
                                : hovered ? accent
                                          : ui::themedColor("#2B2F34"),
                                (selected || hasError) ? 2.0 : 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(rect);

            // Flat header/footer fills and category stripe.
            QColor headerTint = accent;
            headerTint.setAlpha(bypass ? 22 : 58);
            painter.fillRect(QRect(rect.left() + 1, rect.top() + 1, rect.width() - 2,
                                   collapsed ? rect.height() - 2 : kNodeHeader),
                             headerTint);
            painter.fillRect(QRect(rect.left() + 1, rect.top() + 3, 4, rect.height() - 6),
                             QColor(accent.red(), accent.green(), accent.blue(),
                                    bypass ? 90 : 230));
            if (!collapsed) {
                const QColor footerFill(ui::themedColor("#111315"));
                painter.fillRect(QRect(rect.left() + 1, rect.bottom() - kNodeFooter + 1,
                                       rect.width() - 2, kNodeFooter - 1),
                                 footerFill);
                painter.setPen(QPen(ui::themedColor("#24272B"), 1.0));
                painter.drawLine(rect.left() + 3, rect.bottom() - kNodeFooter,
                                 rect.right(), rect.bottom() - kNodeFooter);
            }

            // Collapse chevron in the header's left slot.
            {
                const QRect cRect = collapseRect(rect);
                painter.setPen(Qt::NoPen);
                painter.setBrush(ui::themedColor("#A7ADB4"));
                QPolygonF tri;
                const QPointF c = cRect.center();
                if (collapsed) {
                    tri << QPointF(c.x() - 2.5, c.y() - 3.5)
                        << QPointF(c.x() + 3.0, c.y())
                        << QPointF(c.x() - 2.5, c.y() + 3.5);
                } else {
                    tri << QPointF(c.x() - 3.5, c.y() - 2.0)
                        << QPointF(c.x() + 3.5, c.y() - 2.0)
                        << QPointF(c.x(), c.y() + 3.0);
                }
                painter.drawPolygon(tri);
            }

            QFont font = painter.font();
            font.setPixelSize(11);
            font.setBold(true);
            painter.setFont(font);
            painter.setPen(bypass ? ui::themedColor("#8A8F96") : ui::themedColor("#E4E7EA"));
            QString rawTitle = nodeTitle(*spec);
            if (isContainer) {
                rawTitle = thumbStr(node.params, "title", "Container");
                if (rawTitle.trimmed().isEmpty()) rawTitle = QStringLiteral("Container");
            }
            const QString title = painter.fontMetrics().elidedText(
                rawTitle, Qt::ElideRight, rect.width() - 76);
            painter.drawText(QRect(rect.left() + 20, rect.top(), rect.width() - 68,
                                   kNodeHeader),
                             Qt::AlignVCenter | Qt::AlignLeft, title);

            const char* flagKeys[] = {"bypass", "view", "lock"};
            const char* flagLabels[] = {"B", "V", "L"};
            font.setBold(true);
            font.setPixelSize(7);
            painter.setFont(font);
            for (int f = 0; f < 3; ++f) {
                const QRect flag = flagRect(rect, f);
                const bool active = node.data.is_object() &&
                                    node.data.value(flagKeys[f], false);
                painter.setPen(QPen(active ? accent : ui::themedColor("#343A40"), 1.0));
                painter.setBrush(active ? QColor(accent.red(), accent.green(),
                                                 accent.blue(), 210)
                                        : ui::themedColor("#202429"));
                painter.drawRect(flag);
                painter.setPen(active ? ui::themedColor("#0C0E10") : ui::themedColor("#8A9097"));
                painter.drawText(flag, Qt::AlignCenter, QString::fromLatin1(flagLabels[f]));
            }

            const auto visIn = visibleInputs(i);
            const auto visOut = visibleOutputs(i);
            const int portRows =
                static_cast<int>(std::max<size_t>(1, std::max(visIn.size(), visOut.size())));
            if (!collapsed && node.type == "midi_clip") paintMidiEditor(painter, node, rect);
            if (!collapsed && node.type == "sequencer") paintSequencerCard(painter, node, rect);
            if (!collapsed && node.type == "drum_sequencer")
                paintDrumSequencerCard(painter, node, rect);
            if (!collapsed && node.type == "euclidean_sequencer")
                paintEuclideanCard(painter, node, rect);
            if (!collapsed && node.type == "m185_sequencer")
                paintM185Card(painter, node, rect);
            if (!collapsed && node.type == "drum_player")
                paintDrumPlayerCard(painter, node, rect);
            if (!collapsed && (node.type == "synth" || node.type == "drum_synth"))
                paintInstrumentCard(painter, node, rect);
            if (!collapsed &&
                (node.type == "karplus_strong" || node.type == "model_d" ||
                 node.type == "granulator" || node.type == "stutter" ||
                 node.type == "reverb" || node.type == "multitap_delay" ||
                 node.type == "pumper" || node.type == "metallic" ||
                 node.type == "wavetable" || node.type == "transient_shaper" ||
                 node.type == "audio_analyze" || node.type == "bouncing_balls" ||
                 node.type == "chorder" || node.type == "arpeggiator" ||
                 node.type == "note_echo" || node.type == "midi_in" ||
                 node.type == "midi_layer"))
                paintSyntetikaAudioCard(painter, node, rect, portRows);

            // Container body hint: shows the nested graph summary when no live preview is
            // expanded. The exposed boundary ports are ordinary sockets above this strip.
            const bool viewOn = node.data.is_object() && node.data.value("view", false);
            if (isContainer && !collapsed && !viewOn) {
                const int bodyTop = rect.top() + kNodeHeader + 8 + portRows * kPortRow;
                const QRect bodyRect(rect.left() + 10, bodyTop, rect.width() - 20,
                                     rect.bottom() - kNodeFooter - 6 - bodyTop);
                if (bodyRect.height() >= 16) {
                    painter.fillRect(bodyRect, ui::themedColor("#101419"));
                    painter.setPen(QPen(ui::themedColor("#26303A"), 1.0));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawRect(bodyRect);
                    QFont hintFont = font;
                    hintFont.setPixelSize(8);
                    hintFont.setBold(false);
                    painter.setFont(hintFont);
                    painter.setPen(ui::themedColor("#8FA3B8"));
                    const QString summary =
                        QStringLiteral("%1 nodes \u00b7 %2 wires\nScroll in or double-click to enter")
                            .arg(childNodeCount(node))
                            .arg(childCableCount(node));
                    painter.drawText(bodyRect.adjusted(4, 2, -4, -2),
                                     Qt::AlignCenter | Qt::TextWordWrap, summary);
                    font.setBold(true);
                    font.setPixelSize(11);
                    painter.setFont(font);
                }
            }

            // V flag (View): enlarge the live preview area on the card. Visual nodes show
            // the rendered thumbnail; non-visual nodes/empty previews show a flat
            // placeholder (or BYPASSED) so the flag always has a visible effect.
            if (!collapsed && viewOn && zoom_ >= 0.55) {
                const size_t rows =
                    std::max<size_t>(1, std::max(visIn.size(), visOut.size()));
                const int topY = rect.top() + kNodeHeader + 4 +
                                 static_cast<int>(rows) * kPortRow;
                const int availH = rect.bottom() - kNodeFooter - 4 - topY;
                if (availH >= 16) {
                    const int th = std::clamp(availH, 28, 60);
                    const int tw = std::max(40, std::min(rect.width() - 20, (th * 16) / 9));
                    const QRect viewRect(rect.center().x() - tw / 2, topY, tw, th);
                    const QRect frameRect = viewRect.adjusted(-1, -1, 1, 1);
                    painter.fillRect(frameRect, ui::themedColor("#0B0C0E"));
                    painter.setPen(QPen(ui::themedColor("#2C3136"), 1.0));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawRect(frameRect);
                    const auto thumbIt = nodeThumbs_.find(node.id);
                    const bool mediaPreview = node.type == "media.audio" ||
                                              node.type == "media.video" ||
                                              node.type == "media_clip";
                    if (!bypass && (spec->domain == core::NodeDomain::Visual || mediaPreview) &&
                        thumbIt != nodeThumbs_.end() && !thumbIt->second.isNull()) {
                        painter.drawImage(viewRect, thumbIt->second);
                    } else {
                        QFont viewFont = font;
                        viewFont.setPixelSize(8);
                        viewFont.setBold(false);
                        painter.setFont(viewFont);
                        painter.setPen(ui::themedColor("#8A9097"));
                        painter.drawText(
                            viewRect, Qt::AlignCenter,
                            bypass ? QStringLiteral("BYPASSED")
                                   : (!livePreviewsEnabled_ ? QStringLiteral("Previews off")
                                                            : QStringLiteral("No visual preview")));
                    }
                }
            }

            // Status / error badge (missing file, invalid wire, cycle).
            if (hasError) {
                const int flagStart = flagRect(rect, 0).left();
                const QRect errBadge(flagStart - 19, rect.top() + 7, 14, 14);
                painter.setPen(QPen(ui::themedColor("#FF6B63"), 1.0));
                painter.setBrush(ui::themedColor("#C3382B"));
                painter.drawRect(errBadge);
                QFont errFont = font;
                errFont.setBold(true);
                errFont.setPixelSize(9);
                painter.setFont(errFont);
                painter.setPen(ui::themedColor("#FFFFFF"));
                painter.drawText(errBadge, Qt::AlignCenter, QStringLiteral("!"));
            }

            font.setBold(false);
            font.setPixelSize(9);
            painter.setFont(font);
            const bool showPortLabels =
                !collapsed && (!labelsOnlyOnHover_ || selected || hovered);
            const QFontMetrics labelMetrics = painter.fontMetrics();
            const int labelLeft = rect.left() + 12;
            const int labelRight = rect.right() - 12;
            const int labelTotal = std::max(0, labelRight - labelLeft);
            auto drawPortLabel = [&](const std::string& name, int row, bool output,
                                     const QColor& color, bool bright) {
                const bool both = output
                                      ? (row < static_cast<int>(visIn.size()))
                                      : (row < static_cast<int>(visOut.size()));
                int width = labelTotal;
                int left = labelLeft;
                if (both) {
                    width = std::max(0, (labelTotal - 6) / 2);
                    if (output) left = labelRight - width;
                }
                if (width <= 4) return;
                const QString shown =
                    labelMetrics.elidedText(QString::fromStdString(name), Qt::ElideRight, width);
                const int y = portCenterY(i, row);
                painter.setPen(bright ? ui::themedColor("#F4FFFC") : color);
                painter.drawText(QRect(left, y - 8, width, 16),
                                 output ? (Qt::AlignVCenter | Qt::AlignRight)
                                        : (Qt::AlignVCenter | Qt::AlignLeft),
                                 shown);
            };
            for (size_t p = 0; p < visIn.size(); ++p) {
                const QPoint center(rect.left(), portCenterY(i, static_cast<int>(p)));
                const bool connected = portConnected(node.id, visIn[p].name, false);
                const bool portLit = hoveredCablePtr && hoveredCablePtr->to == node.id &&
                                     hoveredCablePtr->to_port == visIn[p].name;
                const bool compatible =
                    cableDragActive && visIn[p].type == cableDragType;
                const bool incompatible = cableDragActive && !compatible;
                const QColor pcolor = portColor(visIn[p].type);
                const QRect socket(center.x() - 4, center.y() - 4, 8, 8);
                painter.setPen(QPen(compatible ? ui::themedColor("#F4FFFC") : pcolor,
                                    (portLit || compatible) ? 2.0 : 1.2));
                painter.setBrush(connected ? pcolor : ui::themedColor("#101214"));
                painter.drawRect(socket);
                if (showPortLabels) {
                    const QColor labelColor =
                        incompatible ? ui::themedColor("#737980")
                                     : (connected ? ui::themedColor("#D6DAE0")
                                                  : ui::themedColor("#B4B9C0"));
                    drawPortLabel(visIn[p].name, static_cast<int>(p), false, labelColor,
                                  portLit || compatible);
                }
            }
            for (size_t p = 0; p < visOut.size(); ++p) {
                const QPoint center(rect.right(), portCenterY(i, static_cast<int>(p)));
                const bool connected = portConnected(node.id, visOut[p].name, true);
                const bool portLit = hoveredCablePtr && hoveredCablePtr->from == node.id &&
                                     hoveredCablePtr->from_port == visOut[p].name;
                const QColor pcolor = portColor(visOut[p].type);
                const QRect socket(center.x() - 4, center.y() - 4, 8, 8);
                painter.setPen(QPen(pcolor, portLit ? 2.0 : 1.2));
                painter.setBrush(connected ? pcolor : ui::themedColor("#101214"));
                painter.drawRect(socket);
                if (showPortLabels) {
                    drawPortLabel(visOut[p].name, static_cast<int>(p), true,
                                  connected ? ui::themedColor("#D6DAE0")
                                            : ui::themedColor("#B4B9C0"),
                                  portLit);
                }
            }

            if (!collapsed) {
                // Category badge, so the group is readable from the card itself.
                QFont badgeFont = font;
                badgeFont.setPixelSize(6);
                badgeFont.setBold(true);
                painter.setFont(badgeFont);
                const QString badge = isContainer
                                           ? QStringLiteral("CONT")
                                           : QString::fromLatin1(core::nodeCategoryLabel(spec->category));
                const QRect badgeRect(rect.left() + 7, rect.bottom() - kNodeFooter + 3,
                                      painter.fontMetrics().horizontalAdvance(badge) + 8,
                                      kNodeFooter - 6);
                QColor badgeFill = accent;
                badgeFill.setAlpha(72);
                painter.setPen(
                    QPen(QColor(accent.red(), accent.green(), accent.blue(), 170), 1.0));
                painter.setBrush(badgeFill);
                painter.drawRect(badgeRect);
                painter.setPen(accent);
                painter.drawText(badgeRect, Qt::AlignCenter, badge);

                font.setPixelSize(7);
                font.setBold(false);
                painter.setFont(font);
                QString footerType = QString::fromStdString(node.type);
                bool timelineLinkedNode = false;
                if (node.type == "media.video") {
                    for (const core::NodeGraphCable& c : graph_.cables) {
                        if (c.to == node.id && c.to_port == "timeline" &&
                            c.from_port == "timeline") {
                            timelineLinkedNode = true;
                            break;
                        }
                    }
                    footerType += timelineLinkedNode ? QStringLiteral("  \u00b7 TL linked")
                                                     : QStringLiteral("  \u00b7 free-running");
                } else if (node.type == "media.audio") {
                    for (const core::NodeGraphCable& c : graph_.cables) {
                        if (c.from == node.id && c.from_port == "timeline" &&
                            c.to_port == "timeline") {
                            timelineLinkedNode = true;
                            break;
                        }
                    }
                    if (timelineLinkedNode) footerType += QStringLiteral("  \u00b7 TL out");
                }
                painter.setPen(timelineLinkedNode ? ui::themedColor("#5CE1FF")
                                                  : ui::themedColor("#6F757C"));
                const int typeLeft = badgeRect.right() + 6;
                painter.drawText(QRect(typeLeft, rect.bottom() - kNodeFooter + 1,
                                       rect.right() - typeLeft - 62, kNodeFooter - 1),
                                 Qt::AlignVCenter | Qt::AlignLeft, footerType);
                const QString footerCount =
                    isContainer
                        ? QStringLiteral("%1 nodes / %2 wires")
                              .arg(childNodeCount(node))
                              .arg(childCableCount(node))
                        : QStringLiteral("%1 in / %2 out")
                              .arg(static_cast<int>(visIn.size()))
                              .arg(static_cast<int>(visOut.size()));
                painter.drawText(QRect(rect.left() + rect.width() / 2,
                                       rect.bottom() - kNodeFooter + 1,
                                       rect.width() / 2 - 22, kNodeFooter - 1),
                                 Qt::AlignVCenter | Qt::AlignRight, footerCount);

            }
            painter.restore();
        }
        painter.restore();

        paintBreadcrumb(painter);

        if (marqueeActive_) {
            const QRectF selectionRect =
                QRectF(marqueeStartScreen_, marqueeEndScreen_).normalized();
            painter.setPen(QPen(ui::themedColor("#80FFD2"), 1.0, Qt::DashLine));
            painter.setBrush(ui::themedColor(QColor(128, 255, 210, 28)));
            painter.drawRect(selectionRect);
        }
    }

    std::optional<size_t> nodeIndexFor(uint32_t id) const {
        const auto it = nodeIndexById_.find(id);
        if (it != nodeIndexById_.end() && it->second < graph_.nodes.size() &&
            graph_.nodes[it->second].id == id)
            return it->second;
        for (size_t i = 0; i < graph_.nodes.size(); ++i)
            if (graph_.nodes[i].id == id) return i;
        return std::nullopt;
    }

    struct Clipboard {
        std::vector<core::NodeGraphNode> nodes;
        std::vector<core::NodeGraphCable> cables;
        std::vector<core::NodeGraphExposed> exposed;
        int serial = 0;
    };

    core::NodeGraph graph_;
    std::vector<NavFrame> navStack_;
    std::vector<BreadcrumbHit> breadcrumbHits_;
    Clipboard clipboard_;
    uint32_t selected_ = 0;
    std::unordered_set<uint32_t> selection_;
    int hoverNode_ = -1;
    int hoverCable_ = -1;
    int selectedCable_ = -1;
    QPointF pan_{0.0, 0.0};
    QPointF lastMouseGraph_{0.0, 0.0};
    bool palettePending_ = false;
    QPointF palettePendingPos_{0.0, 0.0};
    double zoom_ = 1.0;
    QTimer* viewSaveTimer_ = nullptr;
    QTimer* previewTimer_ = nullptr;
    QPushButton* optionsButton_ = nullptr;
    bool hideCablesWhileDragging_ = true;
    bool livePreviewsEnabled_ = false;
    bool cardAnimationsEnabled_ = false;
    bool labelsOnlyOnHover_ = false;
    bool showGrid_ = true;
    bool compactCards_ = true;
    bool previewPausedForDrag_ = false;
    double previewPhase_ = 0.0;
    QElapsedTimer previewClock_;
    bool previewsDirty_ = true;
    uint64_t cardCacheRev_ = 1;
    uint64_t cachedCardRev_ = 0;
    bool cachedGraphStatic_ = false;
    bool cachedCompiledOk_ = false;
    core::CompiledGraph cachedCompiled_;
    std::unordered_map<uint32_t, CachedNodeCard> cardCache_;
    std::unordered_map<uint32_t, QImage> nodeThumbs_;
    std::function<QImage(const std::string&, bool)> mediaPreviewProvider;
    std::unordered_map<QString, QImage> imageFileCache_;
    std::unordered_map<uint32_t, QString> nodeErrors_;
    std::unordered_set<size_t> invalidCables_;
    std::unordered_set<std::string> connectedInputs_;
    std::unordered_set<std::string> connectedOutputs_;
    std::unordered_map<uint32_t, size_t> nodeIndexById_;
    bool panning_ = false;
    bool spaceHeld_ = false;
    bool snapToGrid_ = false;
    bool orthogonalCables_ = false;
    QPoint panStartScreen_;
    QPointF panStart_;
    bool marqueeActive_ = false;
    QPoint marqueeStartScreen_;
    QPoint marqueeEndScreen_;
    bool rightPending_ = false;
    bool rightMoved_ = false;
    QPoint rightPressScreen_;
    int rightPressNode_ = -1;
    int rightPressCable_ = -1;
    bool middlePanning_ = false;
    int middleCable_ = -1;
    QPoint middlePressScreen_;
    std::vector<std::tuple<int, float, float>> dragNodes_;
    QPointF dragStartGraph_;
    bool cableDrag_ = false;
    int cableRewire_ = -1;
    core::NodeGraphCable cableRewireCable_;
    bool dragMoved_ = false;
    PortHit cableDragTarget_;
    uint32_t cableFromNode_ = 0;
    std::string cableFromPort_;
    QPointF cableTo_;
    int draggingNode_ = -1;
    QPoint dragOffset_;
    int resizingNode_ = -1;
    QPoint resizeStart_;
    int resizeStartW_ = 0;
    int resizeStartH_ = 0;
    int midiDragNode_ = -1;
    int midiDragNote_ = -1;
    int midiDragStepOffset_ = 0;
    int midiDragPitchOffset_ = 0;
    uint32_t selectedNoteNode_ = 0;
    int selectedNote_ = -1;
    std::function<void()> onChanged_;
    std::function<void(bool)> onEditGroup_;
    bool clipGraphMode_ = false;
    std::function<void()> onSelection_;
    std::function<void(const QString&, const QPointF&)> onAddNode_;
    std::function<void(const QPointF&)> onOpenPalette_;
    std::function<void(const std::string&, uint32_t)> onOpen3DEditor_;
};

namespace {

struct SvVec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
SvVec3 svSub(const SvVec3& a, const SvVec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
SvVec3 svAdd(const SvVec3& a, const SvVec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
SvVec3 svMul(const SvVec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float svDot(const SvVec3& a, const SvVec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
SvVec3 svCross(const SvVec3& a, const SvVec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
SvVec3 svNormalize(const SvVec3& v) {
    const float len = std::sqrt(svDot(v, v));
    if (len < 1e-8f) return {0.0f, 0.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

} // namespace

namespace {

float editorJsonFloat(const core::json& params, const char* key, float fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_number() ? it->get<float>() : fallback;
}
std::string editorJsonString(const core::json& params, const char* key, const char* fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_string() ? it->get<std::string>() : std::string(fallback);
}
bool editorJsonBool(const core::json& params, const char* key, bool fallback) {
    const auto it = params.find(key);
    return it != params.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

} // namespace

/// Floating interactive editor opened by right-clicking a camera3d or light3d node. Shows
/// the scene through the graph's render3d node and edits camera/light parameters live while
/// dragging in the preview (orbit/pan/dolly for camera; move/aim/intensity for lights).
class Scene3DEditorDialog : public QDialog {
public:
    enum class Mode { Camera, Light };
    struct Callbacks {
        std::function<core::json(uint32_t nodeId)> readParams;
        std::function<void(uint32_t nodeId, const core::json&)> writeParams;
        std::function<void(bool)> editGroup;
        std::function<QImage(uint32_t nodeId, int width, int height, double time,
                             render::Preview3DScene& scene)>
            renderScene;
        /// Optional switcher entries (node id + label) for graphs with multiple nodes
        /// of the edited kind (e.g. two light3d nodes in one clip).
        std::function<std::vector<std::pair<uint32_t, std::string>>()> listNodes;
    };

    Scene3DEditorDialog(Mode mode, uint32_t nodeId, Callbacks callbacks, QWidget* parent = nullptr)
        : QDialog(parent), mode_(mode), nodeId_(nodeId), cb_(std::move(callbacks)) {
        setAttribute(Qt::WA_DeleteOnClose, true);
        setModal(false);
        setWindowTitle(mode == Mode::Camera ? QStringLiteral("3D Camera View")
                                            : QStringLiteral("3D Light Editor"));
        setMinimumSize(520, 430);
        resize(660, 540);
        ui::applyStoredStyle(this, QStringLiteral(
            "QDialog{background:#141516;color:#D8D8D8;}"
            "QDoubleSpinBox,QComboBox{background:#1B1C1D;color:#D8D8D8;"
            "border:1px solid #343638;padding:2px 4px;}"
            "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
            "padding:4px 10px;}"
            "QPushButton:hover{background:#262829;}"
            "QCheckBox{color:#D8D8D8;spacing:6px;}"));

        params_ = readParams();
        if (!params_.is_object()) params_ = core::json::object();

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(10, 10, 10, 10);
        root->setSpacing(7);
        auto* header = new QLabel(
            mode == Mode::Camera ? QStringLiteral("CAMERA VIEW") : QStringLiteral("LIGHTING"),
            this);
        ui::applyStoredStyle(header,
            QStringLiteral("color:#8E8E93;font-size:9px;font-weight:700;letter-spacing:1px;"));
        root->addWidget(header);

        if (mode == Mode::Light && cb_.listNodes) {
            const auto options = cb_.listNodes();
            if (options.size() > 1) {
                auto* switchRow = new QHBoxLayout();
                auto* switchLabel = new QLabel(QStringLiteral("Light"), this);
                ui::applyStoredStyle(
                    switchLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
                lightCombo_ = new QComboBox(this);
                lightCombo_->setObjectName(QStringLiteral("scene3dLightCombo"));
                for (const auto& [id, name] : options)
                    lightCombo_->addItem(QString::fromStdString(name), static_cast<quint32>(id));
                const int current = lightCombo_->findData(static_cast<quint32>(nodeId_));
                if (current >= 0) lightCombo_->setCurrentIndex(current);
                connect(lightCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                        [this](int index) {
                            if (!lightCombo_ || index < 0) return;
                            const uint32_t next =
                                static_cast<uint32_t>(lightCombo_->itemData(index).toUInt());
                            if (next == 0 || next == nodeId_) return;
                            nodeId_ = next;
                            params_ = readParams();
                            if (!params_.is_object()) params_ = core::json::object();
                            syncControls();
                            scheduleRefresh(0);
                        });
                switchRow->addWidget(switchLabel);
                switchRow->addWidget(lightCombo_, 1);
                root->addLayout(switchRow);
            }
        }

        preview_ = new PreviewCanvas(this);
        root->addWidget(preview_, 1);

        auto* hint = new QLabel(
            mode == Mode::Camera
                ? QStringLiteral("Drag: orbit around target  ?  Right-drag / Shift+drag: pan  ?  "
                                 "Wheel: dolly")
                : QStringLiteral("Light POV  ?  Drag: orbit light / aim directional  ?  "
                                 "Right-drag / Shift+drag: pan  ?  Wheel: dolly  ?  "
                                 "Shift+wheel: intensity (Ctrl+wheel: range)"),
            this);
        ui::applyStoredStyle(hint, QStringLiteral("color:#6E6E73;font-size:9px;"));
        hint->setWordWrap(true);
        root->addWidget(hint);

        auto* form = new QFormLayout();
        form->setLabelAlignment(Qt::AlignLeft);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setHorizontalSpacing(10);
        form->setVerticalSpacing(5);
        buildControls(form);
        root->addLayout(form);

        refreshTimer_ = new QTimer(this);
        refreshTimer_->setSingleShot(true);
        connect(refreshTimer_, &QTimer::timeout, this, [this] { refreshPreview(); });
        clock_.start();
        syncControls();
        QTimer::singleShot(0, this, [this] { refreshPreview(); });
    }

protected:
    void showEvent(QShowEvent* event) override {
        QDialog::showEvent(event);
        scheduleRefresh(10);
    }

private:
    class PreviewCanvas : public QWidget {
    public:
        explicit PreviewCanvas(Scene3DEditorDialog* owner) : QWidget(owner), owner_(owner) {
            setMinimumHeight(260);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
            setAttribute(Qt::WA_OpaquePaintEvent, true);
            setMouseTracking(true);
            setCursor(Qt::CrossCursor);
            setContextMenuPolicy(Qt::NoContextMenu);
        }
        void setScene(const QImage& image, const render::Preview3DScene& scene) {
            image_ = image;
            scene_ = scene;
            update();
        }
        const QImage& image() const { return image_; }
        const render::Preview3DScene& scene() const { return scene_; }

    protected:
        void paintEvent(QPaintEvent*) override {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing, true);
            owner_->paintCanvas(painter, rect(), image_, scene_);
        }
        void resizeEvent(QResizeEvent* event) override {
            QWidget::resizeEvent(event);
            owner_->scheduleRefresh(35);
        }
        void mousePressEvent(QMouseEvent* event) override {
            owner_->canvasPress(event->position(), event->button(), event->modifiers());
            event->accept();
        }
        void mouseMoveEvent(QMouseEvent* event) override {
            owner_->canvasMove(event->position());
            event->accept();
        }
        void mouseReleaseEvent(QMouseEvent* event) override {
            owner_->canvasRelease(event->button());
            event->accept();
        }
        void wheelEvent(QWheelEvent* event) override {
            owner_->canvasWheel(event->angleDelta().y(), event->modifiers());
            event->accept();
        }

    private:
        Scene3DEditorDialog* owner_ = nullptr;
        QImage image_;
        render::Preview3DScene scene_;
    };

    core::json readParams() const {
        core::json params =
            cb_.readParams ? cb_.readParams(nodeId_) : core::json::object();
        if (!params.is_object()) params = core::json::object();
        return params;
    }

    void buildControls(QFormLayout* form) {
        auto makeSpin = [this](double minV, double maxV, double step, int decimals,
                               const QString& suffix = QString()) {
            auto* spin = new QDoubleSpinBox(this);
            spin->setRange(minV, maxV);
            spin->setSingleStep(step);
            spin->setDecimals(decimals);
            if (!suffix.isEmpty()) spin->setSuffix(suffix);
            spin->setKeyboardTracking(false);
            return spin;
        };
        auto styleLabel = [](QLabel* label) {
            ui::applyStoredStyle(label, QStringLiteral("color:#8E8E93;font-size:10px;"));
        };
        // Camera and light numeric controls share the Clip-panel-style slider row (drag
        // to adjust, double-click to type, right-click to reset) so both 3D editors feel
        // the same; a drag is grouped into one undo step.
        auto makeSlider = [this](double minV, double maxV, double defaultValue, double value,
                                 std::function<void(double)> onChange) {
            auto* slider = new ParamSlider(this, minV, maxV, value, defaultValue,
                                           std::move(onChange));
            slider->setObjectName(QStringLiteral("scene3dParamSlider"));
            slider->setOnDragBegin([this] {
                if (cb_.editGroup) cb_.editGroup(true);
            });
            slider->setOnDragEnd([this] {
                if (cb_.editGroup) cb_.editGroup(false);
                scheduleRefresh(0);
            });
            return slider;
        };
        (void)makeSpin;
        if (mode_ == Mode::Camera) {
            auto* fovLabel = new QLabel(QStringLiteral("Field of View"), this);
            styleLabel(fovLabel);
            fovSlider_ = makeSlider(
                10.0, 120.0, 45.0, editorJsonFloat(params_, "fov", 45.0f),
                [this](double value) { setParamNumber("fov", value); });
            form->addRow(fovLabel, fovSlider_);

            auto* nearLabel = new QLabel(QStringLiteral("Near Clip"), this);
            styleLabel(nearLabel);
            nearSlider_ = makeSlider(
                0.01, 5.0, 0.1, editorJsonFloat(params_, "near_z", 0.1f),
                [this](double value) { setParamNumber("near_z", value); });
            form->addRow(nearLabel, nearSlider_);

            auto* farLabel = new QLabel(QStringLiteral("Far Clip"), this);
            styleLabel(farLabel);
            farSlider_ = makeSlider(
                1.0, 300.0, 100.0, editorJsonFloat(params_, "far_z", 100.0f),
                [this](double value) { setParamNumber("far_z", value); });
            form->addRow(farLabel, farSlider_);

            auto* reset = new QPushButton(QStringLiteral("Look at Origin"), this);
            connect(reset, &QPushButton::clicked, this, [this] {
                params_ = readParams();
                params_["target_x"] = 0.0;
                params_["target_y"] = 0.0;
                params_["target_z"] = 0.0;
                writeParams();
                syncControls();
            });
            form->addRow(QString(), reset);
        } else {
            auto* typeLabel = new QLabel(QStringLiteral("Type"), this);
            styleLabel(typeLabel);
            typeCombo_ = new QComboBox(this);
            typeCombo_->addItems({QStringLiteral("directional"), QStringLiteral("point"),
                                  QStringLiteral("spot"), QStringLiteral("ambient")});
            connect(typeCombo_, &QComboBox::currentTextChanged, this, [this](const QString& value) {
                if (syncingControls_) return;
                params_ = readParams();
                params_["type"] = value.toStdString();
                writeParams();
                syncControls();
            });
            form->addRow(typeLabel, typeCombo_);

            auto* intensityLabel = new QLabel(QStringLiteral("Intensity"), this);
            styleLabel(intensityLabel);
            intensitySlider_ = makeSlider(
                0.0, 8.0, 1.6, editorJsonFloat(params_, "intensity", 1.6f),
                [this](double value) { setParamNumber("intensity", value); });
            form->addRow(intensityLabel, intensitySlider_);

            auto* rangeLabel = new QLabel(QStringLiteral("Range"), this);
            styleLabel(rangeLabel);
            rangeSlider_ = makeSlider(
                0.25, 40.0, 12.0, editorJsonFloat(params_, "range", 12.0f),
                [this](double value) { setParamNumber("range", value); });
            form->addRow(rangeLabel, rangeSlider_);

            auto* coneInnerLabel = new QLabel(QStringLiteral("Spot Inner"), this);
            styleLabel(coneInnerLabel);
            coneInnerSlider_ = makeSlider(
                1.0, 85.0, 24.0, editorJsonFloat(params_, "cone_inner", 24.0f),
                [this](double value) { setParamNumber("cone_inner", value); });
            form->addRow(coneInnerLabel, coneInnerSlider_);

            auto* coneOuterLabel = new QLabel(QStringLiteral("Spot Outer"), this);
            styleLabel(coneOuterLabel);
            coneOuterSlider_ = makeSlider(
                2.0, 89.0, 40.0, editorJsonFloat(params_, "cone_outer", 40.0f),
                [this](double value) { setParamNumber("cone_outer", value); });
            form->addRow(coneOuterLabel, coneOuterSlider_);

            shadowCheck_ = new QCheckBox(QStringLiteral("Cast Shadow"), this);
            connect(shadowCheck_, &QCheckBox::toggled, this, [this](bool on) {
                if (syncingControls_) return;
                params_ = readParams();
                params_["cast_shadow"] = on;
                writeParams();
            });
            form->addRow(QString(), shadowCheck_);

            auto* aim = new QPushButton(QStringLiteral("Aim at Origin"), this);
            connect(aim, &QPushButton::clicked, this, [this] {
                params_ = readParams();
                const float px = editorJsonFloat(params_, "pos_x", 3.0f);
                const float py = editorJsonFloat(params_, "pos_y", 4.0f);
                const float pz = editorJsonFloat(params_, "pos_z", 4.0f);
                const float len = std::sqrt(px * px + py * py + pz * pz);
                if (len > 1e-4f) {
                    params_["dir_x"] = static_cast<double>(-px / len);
                    params_["dir_y"] = static_cast<double>(-py / len);
                    params_["dir_z"] = static_cast<double>(-pz / len);
                } else {
                    params_["dir_x"] = 0.0;
                    params_["dir_y"] = -1.0;
                    params_["dir_z"] = 0.0;
                }
                writeParams();
                syncControls();
            });
            aimButton_ = aim;
            form->addRow(QString(), aim);
        }
    }

    void setParamNumber(const char* key, double value) {
        if (syncingControls_) return;
        params_ = readParams();
        params_[key] = value;
        writeParams();
    }

    void writeParams() {
        if (cb_.writeParams) cb_.writeParams(nodeId_, params_);
        scheduleRefresh(30);
    }

    void scheduleRefresh(int ms) {
        if (!refreshTimer_) return;
        refreshTimer_->start(std::max(0, ms));
    }

    void syncControls() {
        syncingControls_ = true;
        if (mode_ == Mode::Camera) {
            if (fovSlider_) fovSlider_->setValue(editorJsonFloat(params_, "fov", 45.0f), false);
            if (nearSlider_)
                nearSlider_->setValue(editorJsonFloat(params_, "near_z", 0.1f), false);
            if (farSlider_) farSlider_->setValue(editorJsonFloat(params_, "far_z", 100.0f), false);
        } else {
            const QString type = QString::fromStdString(
                editorJsonString(params_, "type", "directional"));
            if (typeCombo_) {
                const int idx = typeCombo_->findText(type);
                if (idx >= 0) typeCombo_->setCurrentIndex(idx);
            }
            if (intensitySlider_)
                intensitySlider_->setValue(editorJsonFloat(params_, "intensity", 1.6f), false);
            if (rangeSlider_) rangeSlider_->setValue(editorJsonFloat(params_, "range", 12.0f), false);
            if (coneInnerSlider_)
                coneInnerSlider_->setValue(editorJsonFloat(params_, "cone_inner", 24.0f), false);
            if (coneOuterSlider_)
                coneOuterSlider_->setValue(editorJsonFloat(params_, "cone_outer", 40.0f), false);
            if (shadowCheck_) shadowCheck_->setChecked(editorJsonBool(params_, "cast_shadow", true));
            const bool positional = type == QStringLiteral("point") || type == QStringLiteral("spot");
            const bool spot = type == QStringLiteral("spot");
            if (rangeSlider_) rangeSlider_->setEnabled(positional);
            if (coneInnerSlider_) coneInnerSlider_->setEnabled(spot);
            if (coneOuterSlider_) coneOuterSlider_->setEnabled(spot);
            if (aimButton_) aimButton_->setEnabled(type == QStringLiteral("directional") || spot);
            if (shadowCheck_) shadowCheck_->setEnabled(type != QStringLiteral("ambient"));
        }
        syncingControls_ = false;
    }

    void refreshPreview() {
        if (!isVisible() || !preview_ || !cb_.renderScene) return;
        const int w = std::max(320, preview_->width());
        const int h = std::max(180, preview_->height());
        const double time = clock_.isValid() ? static_cast<double>(clock_.elapsed()) / 1000.0 : 0.0;
        render::Preview3DScene scene;
        QImage image = cb_.renderScene(nodeId_, w, h, time, scene);
        preview_->setScene(image, scene);
    }

    static bool projectWithCamera(const SvVec3& pos, const SvVec3& target, float fovDeg,
                                  const QRect& rect, const SvVec3& world, QPointF& out,
                                  float& depth) {
        SvVec3 forward = svNormalize(svSub(target, pos));
        if (svDot(forward, forward) < 1e-8f) forward = {0.0f, 0.0f, -1.0f};
        SvVec3 right = svNormalize(svCross(forward, {0.0f, 1.0f, 0.0f}));
        if (svDot(right, right) < 1e-8f)
            right = svNormalize(svCross(forward, {0.0f, 0.0f, 1.0f}));
        const SvVec3 up = svCross(right, forward);
        const float fov = std::clamp(fovDeg, 5.0f, 150.0f);
        const float tanHalf = std::tan(fov * 0.5f * 0.01745329252f);
        const float aspect = static_cast<float>(std::max(1, rect.width())) /
                             static_cast<float>(std::max(1, rect.height()));
        const SvVec3 rel = svSub(world, pos);
        depth = svDot(rel, forward);
        if (depth <= 1e-4f) return false;
        const float focal = 1.0f / std::max(tanHalf, 1e-4f);
        const float ndcX = svDot(rel, right) * focal / (aspect * depth);
        const float ndcY = svDot(rel, up) * focal / depth;
        out = QPointF(rect.left() + (ndcX * 0.5f + 0.5f) * rect.width(),
                      rect.top() + (0.5f - ndcY * 0.5f) * rect.height());
        return true;
    }

    static bool projectInRect(const core::json& params, const QRect& rect, const SvVec3& world,
                              QPointF& out, float& depth) {
        const SvVec3 pos{editorJsonFloat(params, "pos_x", 0.0f),
                         editorJsonFloat(params, "pos_y", 0.0f),
                         editorJsonFloat(params, "pos_z", 4.0f)};
        const SvVec3 target{editorJsonFloat(params, "target_x", 0.0f),
                            editorJsonFloat(params, "target_y", 0.0f),
                            editorJsonFloat(params, "target_z", 0.0f)};
        return projectWithCamera(pos, target, editorJsonFloat(params, "fov", 45.0f), rect,
                                 world, out, depth);
    }

    static bool projectWithSceneCamera(const render::Preview3DScene& scene, const QRect& rect,
                                       const SvVec3& world, QPointF& out, float& depth) {
        SvVec3 pos{0.0f, 0.0f, 4.0f};
        SvVec3 target{0.0f, 0.0f, 0.0f};
        float fov = 45.0f;
        if (scene.valid) {
            pos = {scene.cameraPos[0], scene.cameraPos[1], scene.cameraPos[2]};
            target = {scene.cameraTarget[0], scene.cameraTarget[1], scene.cameraTarget[2]};
            fov = scene.fovDeg;
        }
        return projectWithCamera(pos, target, fov, rect, world, out, depth);
    }

    void paintCanvas(QPainter& painter, const QRect& area, const QImage& image,
                     const render::Preview3DScene& scene) {
        painter.fillRect(area, QColor("#0B0C0E"));
        if (!image.isNull()) {
            painter.drawImage(area, image);
        } else {
            painter.setPen(QColor("#6E6E73"));
            painter.drawText(area, Qt::AlignCenter, QStringLiteral("No 3D Render output"));
        }
        if (mode_ == Mode::Camera) {
            painter.setPen(QPen(QColor(255, 255, 255, 28), 1.0));
            for (int i = 1; i <= 2; ++i) {
                const int x = area.left() + area.width() * i / 3;
                const int y = area.top() + area.height() * i / 3;
                painter.drawLine(x, area.top(), x, area.bottom());
                painter.drawLine(area.left(), y, area.right(), y);
            }
            const SvVec3 target{editorJsonFloat(params_, "target_x", 0.0f),
                                editorJsonFloat(params_, "target_y", 0.0f),
                                editorJsonFloat(params_, "target_z", 0.0f)};
            QPointF pt;
            float depth = 0.0f;
            if (projectInRect(params_, area, target, pt, depth)) {
                painter.setPen(QPen(QColor("#FFD23D"), 1.4));
                painter.drawLine(QPointF(pt.x() - 7, pt.y()), QPointF(pt.x() + 7, pt.y()));
                painter.drawLine(QPointF(pt.x(), pt.y() - 7), QPointF(pt.x(), pt.y() + 7));
                painter.drawEllipse(pt, 4.0, 4.0);
            }
        } else {
            // Preview renders from the light's own position / aim (light POV), just like
            // Camera View renders from the camera. Mark the view axis with a reticle.
            const QPointF center = QRectF(area).center();
            painter.setPen(QPen(QColor(255, 230, 107, 180), 1.4));
            painter.drawLine(QPointF(center.x() - 11.0, center.y()),
                             QPointF(center.x() + 11.0, center.y()));
            painter.drawLine(QPointF(center.x(), center.y() - 11.0),
                             QPointF(center.x(), center.y() + 11.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(center, 4.0, 4.0);
            painter.setPen(QPen(QColor(255, 230, 107, 70), 1.0));
            painter.drawEllipse(center, 18.0, 18.0);
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor("#2A2C2E"), 1.0));
        painter.drawRect(area.adjusted(0, 0, -1, -1));
    }

    void canvasPress(const QPointF& pos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
        if (dragging_) return;
        params_ = readParams();
        // Camera view: right-button drag pans (same as Shift+drag); left-drag orbits.
        const bool cameraPan = button == Qt::RightButton && mode_ == Mode::Camera;
        // Light editor: right-button drag moves positional (spot/point) lights in the view
        // plane, analogous to panning the camera location in Camera View.
        bool lightPan = false;
        if (mode_ == Mode::Light) {
            // Positional lights mirror the camera: right-drag or Shift+drag pans their
            // location (and aim target) while keeping the direction.
            const std::string type = editorJsonString(params_, "type", "directional");
            const bool positional = type == "spot" || type == "point";
            const bool panButton =
                button == Qt::RightButton ||
                (button == Qt::LeftButton && modifiers.testFlag(Qt::ShiftModifier));
            lightPan = positional && panButton;
        }
        if (button != Qt::LeftButton && !cameraPan && !lightPan) return;
        dragStart_ = pos;
        dragBase_ = params_;
        dragButton_ = button;
        lightPan_ = lightPan;
        panning_ = cameraPan ||
                   (mode_ == Mode::Camera && button == Qt::LeftButton &&
                    modifiers.testFlag(Qt::ShiftModifier));
        dragging_ = true;
        if (cb_.editGroup) cb_.editGroup(true);
    }

    /// View basis of the preview camera (used to pan a light parallel to the image plane).
    void previewCameraBasis(SvVec3& camPos, SvVec3& right, SvVec3& up) const {
        camPos = {0.0f, 0.0f, 4.0f};
        SvVec3 target{0.0f, 0.0f, 0.0f};
        if (preview_ && preview_->scene().valid) {
            const render::Preview3DScene& scene = preview_->scene();
            camPos = {scene.cameraPos[0], scene.cameraPos[1], scene.cameraPos[2]};
            target = {scene.cameraTarget[0], scene.cameraTarget[1], scene.cameraTarget[2]};
        }
        SvVec3 forward = svNormalize(svSub(target, camPos));
        if (svDot(forward, forward) < 1e-8f) forward = {0.0f, 0.0f, -1.0f};
        right = svNormalize(svCross(forward, {0.0f, 1.0f, 0.0f}));
        if (svDot(right, right) < 1e-8f)
            right = svNormalize(svCross(forward, {0.0f, 0.0f, 1.0f}));
        up = svCross(right, forward);
    }

    void canvasMove(const QPointF& pos) {
        if (!dragging_) return;
        const float dx = static_cast<float>(pos.x() - dragStart_.x());
        const float dy = static_cast<float>(pos.y() - dragStart_.y());
        core::json q = dragBase_;
        if (mode_ == Mode::Camera) {
            SvVec3 posV{editorJsonFloat(q, "pos_x", 0.0f), editorJsonFloat(q, "pos_y", 0.0f),
                        editorJsonFloat(q, "pos_z", 4.0f)};
            SvVec3 targetV{editorJsonFloat(q, "target_x", 0.0f),
                           editorJsonFloat(q, "target_y", 0.0f),
                           editorJsonFloat(q, "target_z", 0.0f)};
            if (panning_) {
                SvVec3 forward = svNormalize(svSub(targetV, posV));
                if (svDot(forward, forward) < 1e-8f) forward = {0.0f, 0.0f, -1.0f};
                SvVec3 right = svNormalize(svCross(forward, {0.0f, 1.0f, 0.0f}));
                if (svDot(right, right) < 1e-8f)
                    right = svNormalize(svCross(forward, {0.0f, 0.0f, 1.0f}));
                const SvVec3 up = svCross(right, forward);
                const float dist = std::max(0.2f, std::sqrt(svDot(svSub(targetV, posV),
                                                                  svSub(targetV, posV))));
                const float scale = dist * 0.0025f;
                const SvVec3 delta = svAdd(svMul(right, -dx * scale), svMul(up, dy * scale));
                posV = svAdd(posV, delta);
                targetV = svAdd(targetV, delta);
            } else {
                SvVec3 offset = svSub(posV, targetV);
                float radius = std::sqrt(svDot(offset, offset));
                if (radius < 0.2f) {
                    radius = 0.2f;
                    offset = {0.0f, 0.0f, radius};
                }
                float yaw = std::atan2(offset.x, offset.z);
                float pitch = std::asin(std::clamp(offset.y / radius, -1.0f, 1.0f));
                yaw -= dx * 0.008f;
                pitch = std::clamp(pitch + dy * 0.008f, -1.45f, 1.45f);
                posV = svAdd(targetV, {radius * std::sin(yaw) * std::cos(pitch),
                                       radius * std::sin(pitch),
                                       radius * std::cos(yaw) * std::cos(pitch)});
            }
            q["pos_x"] = static_cast<double>(posV.x);
            q["pos_y"] = static_cast<double>(posV.y);
            q["pos_z"] = static_cast<double>(posV.z);
            q["target_x"] = static_cast<double>(targetV.x);
            q["target_y"] = static_cast<double>(targetV.y);
            q["target_z"] = static_cast<double>(targetV.z);
        } else {
            const std::string type = editorJsonString(q, "type", "directional");
            SvVec3 posV{editorJsonFloat(q, "pos_x", 3.0f), editorJsonFloat(q, "pos_y", 4.0f),
                        editorJsonFloat(q, "pos_z", 4.0f)};
            SvVec3 dir{editorJsonFloat(q, "dir_x", -0.35f),
                       editorJsonFloat(q, "dir_y", -1.0f),
                       editorJsonFloat(q, "dir_z", -0.45f)};
            dir = svNormalize(dir);
            if (svDot(dir, dir) < 1e-6f) dir = {0.0f, -1.0f, 0.0f};
            const bool aimDirection = type == "directional";
            if (lightPan_) {
                // Pan (camera-like): move the light location and its aim target together
                // in the image plane, so the cone/aim direction stays unchanged.
                if (type == "point" || type == "spot") {
                    // Same pan convention as Camera View (drag right moves camera/light
                    // left, so the world in the light-POV preview follows the cursor).
                    // The preview camera sits at the light position, so the pan scale is
                    // derived from the light's distance to its target along the aim axis.
                    SvVec3 camPos, right, up;
                    previewCameraBasis(camPos, right, up);
                    const float dist = std::max(0.5f, std::sqrt(svDot(posV, posV)));
                    const float scale = dist * 0.0025f;
                    const SvVec3 delta =
                        svAdd(svMul(right, -dx * scale), svMul(up, dy * scale));
                    posV = svAdd(posV, delta);
                    q["pos_x"] = static_cast<double>(posV.x);
                    q["pos_y"] = static_cast<double>(posV.y);
                    q["pos_z"] = static_cast<double>(posV.z);
                }
            } else if (aimDirection) {
                float yaw = std::atan2(dir.x, dir.z);
                float pitch = std::asin(std::clamp(dir.y, -1.0f, 1.0f));
                yaw -= dx * 0.008f;
                pitch = std::clamp(pitch + dy * 0.008f, -1.5f, 1.5f);
                dir = {std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                       std::cos(yaw) * std::cos(pitch)};
                q["dir_x"] = static_cast<double>(dir.x);
                q["dir_y"] = static_cast<double>(dir.y);
                q["dir_z"] = static_cast<double>(dir.z);
            } else if (type == "spot" || type == "point") {
                // Orbit (camera-like): rotate the light location around the point it is
                // aimed at, keeping that target fixed and re-aiming at it. Point lights
                // have no cone, but keeping dir_* aimed makes the light-POV preview orbit
                // around the same target just like Camera View.
                const float dist = std::max(0.5f, std::sqrt(svDot(posV, posV)));
                const SvVec3 targetV = svAdd(posV, svMul(dir, dist));
                SvVec3 offset = svSub(posV, targetV);
                float radius = std::sqrt(svDot(offset, offset));
                if (radius < 0.2f) {
                    radius = 0.2f;
                    offset = {0.0f, 0.0f, radius};
                }
                float yaw = std::atan2(offset.x, offset.z);
                float pitch = std::asin(std::clamp(offset.y / radius, -1.0f, 1.0f));
                yaw -= dx * 0.008f;
                pitch = std::clamp(pitch + dy * 0.008f, -1.45f, 1.45f);
                posV = svAdd(targetV, {radius * std::sin(yaw) * std::cos(pitch),
                                       radius * std::sin(pitch),
                                       radius * std::cos(yaw) * std::cos(pitch)});
                dir = svNormalize(svSub(targetV, posV));
                if (svDot(dir, dir) < 1e-6f) dir = {0.0f, -1.0f, 0.0f};
                q["pos_x"] = static_cast<double>(posV.x);
                q["pos_y"] = static_cast<double>(posV.y);
                q["pos_z"] = static_cast<double>(posV.z);
                q["dir_x"] = static_cast<double>(dir.x);
                q["dir_y"] = static_cast<double>(dir.y);
                q["dir_z"] = static_cast<double>(dir.z);
            }
        }
        params_ = std::move(q);
        if (cb_.writeParams) cb_.writeParams(nodeId_, params_);
        scheduleRefresh(25);
    }

    void canvasRelease(Qt::MouseButton button) {
        if (!dragging_ || button != dragButton_) return;
        dragging_ = false;
        dragButton_ = Qt::NoButton;
        panning_ = false;
        lightPan_ = false;
        if (cb_.editGroup) cb_.editGroup(false);
        scheduleRefresh(0);
    }

    void canvasWheel(int deltaY, Qt::KeyboardModifiers modifiers) {
        if (deltaY == 0) return;
        params_ = readParams();
        const float steps = static_cast<float>(deltaY) / 120.0f;
        if (mode_ == Mode::Camera) {
            SvVec3 posV{editorJsonFloat(params_, "pos_x", 0.0f),
                        editorJsonFloat(params_, "pos_y", 0.0f),
                        editorJsonFloat(params_, "pos_z", 4.0f)};
            const SvVec3 targetV{editorJsonFloat(params_, "target_x", 0.0f),
                                 editorJsonFloat(params_, "target_y", 0.0f),
                                 editorJsonFloat(params_, "target_z", 0.0f)};
            SvVec3 offset = svSub(posV, targetV);
            float radius = std::sqrt(svDot(offset, offset));
            if (radius < 0.2f) {
                radius = 0.2f;
                offset = {0.0f, 0.0f, radius};
            }
            radius = std::clamp(radius * std::exp(-steps * 0.12f), 0.2f, 100.0f);
            const SvVec3 dir = svNormalize(offset);
            posV = svAdd(targetV, svMul(dir, radius));
            params_["pos_x"] = static_cast<double>(posV.x);
            params_["pos_y"] = static_cast<double>(posV.y);
            params_["pos_z"] = static_cast<double>(posV.z);
        } else {
            const std::string type = editorJsonString(params_, "type", "directional");
            if (modifiers.testFlag(Qt::ControlModifier)) {
                const float range = std::clamp(
                    editorJsonFloat(params_, "range", 12.0f) + steps * 0.6f, 0.25f, 40.0f);
                params_["range"] = static_cast<double>(range);
            } else if (modifiers.testFlag(Qt::ShiftModifier)) {
                // Shift+wheel adjusts lamp intensity; the Intensity slider stays in sync.
                const float intensity = std::clamp(
                    editorJsonFloat(params_, "intensity", 1.6f) + steps * 0.15f, 0.0f, 8.0f);
                params_["intensity"] = static_cast<double>(intensity);
            } else if (type == "spot" || type == "point") {
                // Camera-like dolly: move the light along its aim axis (spot) or radial
                // axis (point) without rotating it.
                SvVec3 posV{editorJsonFloat(params_, "pos_x", 3.0f),
                            editorJsonFloat(params_, "pos_y", 4.0f),
                            editorJsonFloat(params_, "pos_z", 4.0f)};
                SvVec3 dir = svNormalize({editorJsonFloat(params_, "dir_x", -0.35f),
                                          editorJsonFloat(params_, "dir_y", -1.0f),
                                          editorJsonFloat(params_, "dir_z", -0.45f)});
                if (svDot(dir, dir) < 1e-6f) dir = {0.0f, -1.0f, 0.0f};
                const float dist = std::max(0.5f, std::sqrt(svDot(posV, posV)));
                const SvVec3 targetV = svAdd(posV, svMul(dir, dist));
                const float radius =
                    std::clamp(dist * std::exp(-steps * 0.12f), 0.2f, 100.0f);
                posV = svSub(targetV, svMul(dir, radius));
                params_["pos_x"] = static_cast<double>(posV.x);
                params_["pos_y"] = static_cast<double>(posV.y);
                params_["pos_z"] = static_cast<double>(posV.z);
            } else {
                // Directional / ambient lights have no location to dolly.
                const float intensity = std::clamp(
                    editorJsonFloat(params_, "intensity", 1.6f) + steps * 0.15f, 0.0f, 8.0f);
                params_["intensity"] = static_cast<double>(intensity);
            }
        }
        if (cb_.editGroup) cb_.editGroup(true);
        if (cb_.writeParams) cb_.writeParams(nodeId_, params_);
        if (cb_.editGroup) cb_.editGroup(false);
        syncControls();
        scheduleRefresh(0);
    }

    Mode mode_;
    uint32_t nodeId_ = 0;
    Callbacks cb_;
    core::json params_;
    PreviewCanvas* preview_ = nullptr;
    QTimer* refreshTimer_ = nullptr;
    QElapsedTimer clock_;
    bool hasClock_ = false;
    bool dragging_ = false;
    bool panning_ = false;
    bool lightPan_ = false;
    Qt::MouseButton dragButton_ = Qt::NoButton;
    QPointF dragStart_;
    core::json dragBase_;
    bool syncingControls_ = false;
    ParamSlider* fovSlider_ = nullptr;
    ParamSlider* nearSlider_ = nullptr;
    ParamSlider* farSlider_ = nullptr;
    QComboBox* typeCombo_ = nullptr;
    ParamSlider* intensitySlider_ = nullptr;
    ParamSlider* rangeSlider_ = nullptr;
    ParamSlider* coneInnerSlider_ = nullptr;
    ParamSlider* coneOuterSlider_ = nullptr;
    QCheckBox* shadowCheck_ = nullptr;
    QPushButton* aimButton_ = nullptr;
    QComboBox* lightCombo_ = nullptr;
};

namespace {
struct NodeAnimPropDef {
    const char* key;
    const char* label;
    double minimum;
    double maximum;
    double step;
    const char* suffix;
};

constexpr int kNodeAnimPropCount = 5;
constexpr NodeAnimPropDef kNodeAnimProps[kNodeAnimPropCount] = {
    {"x", "Position X (%)", -300.0, 300.0, 1.0, "%"},
    {"y", "Position Y (%)", -300.0, 300.0, 1.0, "%"},
    {"scale", "Scale (%)", 0.0, 400.0, 1.0, "%"},
    {"rotation", "Rotation", -720.0, 720.0, 1.0, "°"},
    {"opacity", "Opacity (%)", 0.0, 100.0, 1.0, "%"},
};

int nodeAnimPropertyIndex(const std::string& key) {
    for (int i = 0; i < kNodeAnimPropCount; ++i)
        if (key == kNodeAnimProps[i].key) return i;
    return -1;
}

core::NodeAnimationTrack* findNodeAnimationTrack(core::NodeAnimation& animation,
                                               const std::string& key) {
    for (core::NodeAnimationTrack& track : animation.tracks)
        if (track.property == key) return &track;
    return nullptr;
}

const core::NodeAnimationTrack* findNodeAnimationTrack(const core::NodeAnimation& animation,
                                                     const std::string& key) {
    for (const core::NodeAnimationTrack& track : animation.tracks)
        if (track.property == key) return &track;
    return nullptr;
}

class AnimationPreviewPane : public QWidget {
public:
    explicit AnimationPreviewPane(QWidget* parent = nullptr) : QWidget(parent) {}
    void setImage(const QImage& image) {
        image_ = image;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), ui::themedColor("#080A0C"));
        if (!image_.isNull()) {
            const QRect area = rect().adjusted(2, 2, -2, -2);
            const QSize scaled =
                image_.size().scaled(area.size(), Qt::KeepAspectRatio);
            const QRect target(area.center().x() - scaled.width() / 2,
                               area.center().y() - scaled.height() / 2, scaled.width(),
                               scaled.height());
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawImage(target, image_);
        }
        painter.setPen(ui::themedColor("#2A2E34"));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }

private:
    QImage image_;
};

/// Keyframe lane widget: one row per animatable property, a time ruler,
/// draggable diamonds and a scrub playhead. Double-click a lane to add a keyframe,
/// drag diamonds to retime, right-click a diamond to delete.
class AnimationTimelineWidget : public QWidget {
public:
    explicit AnimationTimelineWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(162);
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
    }

    void setAnimation(core::NodeAnimation* animation) {
        animation_ = animation;
        selectedProp_ = 0;
        selectedKey_ = -1;
        update();
    }
    void setPlayhead(double time) {
        playhead_ = time;
        update();
    }
    double playhead() const { return playhead_; }
    int selectedProperty() const { return selectedProp_; }
    int selectedKey() const { return selectedKey_; }
    void setSelection(int prop, int key) {
        selectedProp_ = prop;
        selectedKey_ = key;
        update();
    }
    void clearSelection() {
        selectedProp_ = -1;
        selectedKey_ = -1;
        update();
    }

    std::function<void(double)> onScrub;
    std::function<void(int, int)> onSelect;
    std::function<void(int, int, double, bool)> onMoveKey;
    std::function<void(int, double)> onAddKey;
    std::function<void(int, int)> onDeleteKey;

protected:
    static constexpr int kLabelW = 108;
    static constexpr int kRulerH = 22;
    static constexpr int kRowH = 24;
    static constexpr int kTopPad = 4;

    int laneLeft() const { return kLabelW + 4; }
    int laneRight() const { return std::max(laneLeft() + 20, width() - 10); }
    int rowAt(double y) const {
        if (y < kRulerH + kTopPad) return -1;
        const int index = static_cast<int>((y - kRulerH - kTopPad) / kRowH);
        return index >= 0 && index < kNodeAnimPropCount ? index : -1;
    }
    double duration() const {
        return animation_ ? std::max(0.05, animation_->duration) : 2.0;
    }
    double timeForX(double x) const {
        const double width = std::max(1.0, static_cast<double>(laneRight() - laneLeft()));
        return std::clamp((x - laneLeft()) / width, 0.0, 1.0) * duration();
    }
    double xForTime(double time) const {
        const double span = static_cast<double>(laneRight() - laneLeft());
        return laneLeft() + std::clamp(time / duration(), 0.0, 1.0) * span;
    }
    int keyAt(int row, double x) const {
        if (!animation_ || row < 0 || row >= kNodeAnimPropCount) return -1;
        const NodeAnimPropDef& def = kNodeAnimProps[row];
        const auto* track = findNodeAnimationTrack(*animation_, def.key);
        if (!track) return -1;
        int best = -1;
        double bestDistance = 8.0;
        for (int i = 0; i < static_cast<int>(track->keys.size()); ++i) {
            const double distance = std::fabs(xForTime(track->keys[static_cast<size_t>(i)].time) - x);
            if (distance < bestDistance) {
                bestDistance = distance;
                best = i;
            }
        }
        return best;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), ui::themedColor("#101214"));
        const double total = duration();

        painter.fillRect(QRect(0, 0, width(), kRulerH), ui::themedColor("#171A1D"));
        painter.setPen(ui::themedColor("#2A2E34"));
        painter.drawLine(0, kRulerH, width(), kRulerH);
        QFont font = painter.font();
        font.setPixelSize(9);
        painter.setFont(font);
        double step = 0.25;
        if (total > 20.0) step = 5.0;
        else if (total > 10.0) step = 2.0;
        else if (total > 5.0) step = 1.0;
        else if (total > 2.0) step = 0.5;
        else if (total < 1.0) step = 0.1;
        for (double t = 0.0; t <= total + 1e-6; t += step) {
            const double x = xForTime(std::min(t, total));
            painter.setPen(ui::themedColor("#2A2E34"));
            painter.drawLine(QPointF(x, kRulerH - 5.0), QPointF(x, kRulerH));
            painter.setPen(ui::themedColor("#8E949B"));
            painter.drawText(QRectF(x - 22.0, 1.0, 44.0, kRulerH - 6.0), Qt::AlignCenter,
                             QString::number(t, 'f', step < 0.25 ? 2 : (step < 1.0 ? 1 : 0)));
        }

        for (int row = 0; row < kNodeAnimPropCount; ++row) {
            const int top = kRulerH + kTopPad + row * kRowH;
            const QRect rowRect(0, top, width(), kRowH);
            const bool selectedRow = row == selectedProp_;
            painter.fillRect(rowRect, selectedRow ? ui::themedColor("#182724")
                                                  : (row % 2 ? ui::themedColor("#121417")
                                                             : ui::themedColor("#14171A")));
            painter.setPen(ui::themedColor("#24282C"));
            painter.drawLine(0, top + kRowH - 1, width(), top + kRowH - 1);

            const NodeAnimPropDef& def = kNodeAnimProps[row];
            font.setPixelSize(10);
            font.setBold(selectedRow);
            painter.setFont(font);
            painter.setPen(selectedRow ? ui::themedColor("#80FFD2") : ui::themedColor("#C8C8CC"));
            painter.drawText(QRect(7, top, kLabelW - 10, kRowH),
                             Qt::AlignVCenter | Qt::AlignLeft,
                             QString::fromLatin1(def.label));

            const auto* track =
                animation_ ? findNodeAnimationTrack(*animation_, def.key) : nullptr;
            painter.setPen(QPen(ui::themedColor("#242C2B"), 1.0));
            painter.drawLine(QPointF(laneLeft(), top + kRowH * 0.5),
                             QPointF(laneRight(), top + kRowH * 0.5));
            if (!track) continue;
            for (int index = 0; index < static_cast<int>(track->keys.size()); ++index) {
                const core::NodeKeyframe& key = track->keys[static_cast<size_t>(index)];
                const double x = xForTime(key.time);
                const double cy = top + kRowH * 0.5;
                const double r = 5.5;
                QPainterPath diamond;
                diamond.moveTo(x, cy - r);
                diamond.lineTo(x + r, cy);
                diamond.lineTo(x, cy + r);
                diamond.lineTo(x - r, cy);
                diamond.closeSubpath();
                const bool selected = selectedRow && index == selectedKey_;
                painter.setPen(QPen(selected ? ui::themedColor("#FFFFFF") : ui::themedColor("#0A0C0E"),
                                    selected ? 1.8 : 1.0));
                painter.setBrush(selected ? ui::themedColor("#80FFD2") : ui::themedColor("#4FE6DA"));
                painter.drawPath(diamond);
            }
        }

        const double px = xForTime(playhead_);
        painter.setPen(QPen(ui::themedColor("#FF9F0A"), 1.5));
        painter.drawLine(QPointF(px, kRulerH), QPointF(px, height()));
        QPainterPath marker;
        marker.moveTo(px - 5.0, 1.0);
        marker.lineTo(px + 5.0, 1.0);
        marker.lineTo(px, kRulerH - 2.0);
        marker.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(ui::themedColor("#FF9F0A"));
        painter.drawPath(marker);

        painter.setPen(ui::themedColor("#2A2E34"));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (!animation_) return;
        const QPointF pos = event->position();
        const int row = rowAt(pos.y());
        const int key = row >= 0 ? keyAt(row, pos.x()) : -1;
        if (event->button() == Qt::RightButton) {
            if (row >= 0 && key >= 0 && onDeleteKey) onDeleteKey(row, key);
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        if (row >= 0 && key >= 0) {
            selectedProp_ = row;
            selectedKey_ = key;
            dragKind_ = 2;
            dragRow_ = row;
            dragKey_ = key;
            if (onSelect) onSelect(row, key);
            update();
            return;
        }
        if (row >= 0) {
            selectedProp_ = row;
            selectedKey_ = -1;
            if (onSelect) onSelect(row, -1);
        }
        if (pos.x() < laneLeft() - 2) {
            update();
            return;
        }
        dragKind_ = 1;
        const double t = std::clamp(timeForX(pos.x()), 0.0, duration());
        playhead_ = t;
        if (onScrub) onScrub(t);
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!animation_ || dragKind_ == 0) return;
        if (!(event->buttons() & Qt::LeftButton)) return;
        const QPointF pos = event->position();
        if (dragKind_ == 2) {
            const double t = std::clamp(timeForX(pos.x()), 0.0, duration());
            if (onMoveKey) onMoveKey(dragRow_, dragKey_, t, false);
            update();
            return;
        }
        const double t = std::clamp(timeForX(pos.x()), 0.0, duration());
        playhead_ = t;
        if (onScrub) onScrub(t);
        update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        if (dragKind_ == 2 && animation_) {
            const double t = std::clamp(timeForX(event->position().x()), 0.0, duration());
            if (onMoveKey) onMoveKey(dragRow_, dragKey_, t, true);
        }
        dragKind_ = 0;
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (!animation_ || event->button() != Qt::LeftButton) return;
        const QPointF pos = event->position();
        const int row = rowAt(pos.y());
        if (row < 0 || row >= kNodeAnimPropCount || pos.x() < laneLeft() - 2) return;
        if (keyAt(row, pos.x()) >= 0) return;
        if (onAddKey) onAddKey(row, std::clamp(timeForX(pos.x()), 0.0, duration()));
    }

    void keyPressEvent(QKeyEvent* event) override {
        if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) &&
            selectedProp_ >= 0 && selectedKey_ >= 0 && onDeleteKey) {
            onDeleteKey(selectedProp_, selectedKey_);
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    core::NodeAnimation* animation_ = nullptr;
    double playhead_ = 0.0;
    int selectedProp_ = 0;
    int selectedKey_ = -1;
    int dragKind_ = 0; // 0 none, 1 playhead, 2 keyframe
    int dragRow_ = -1;
    int dragKey_ = -1;
};

/// Non-modal animation editor. It edits `node.data["animation"]` on the live
/// NodeCanvas graph, updates the real node renderer live, and previews the same
/// `renderNodeGraphPreview` pipeline the Output node card uses.
class AnimationDialog : public QDialog {
public:
    AnimationDialog(NodeCanvas* canvas, uint32_t nodeId, QWidget* parent = nullptr)
        : QDialog(parent), canvas_(canvas), nodeId_(nodeId) {
        setWindowTitle(QStringLiteral("Animation Transform - Node %1").arg(nodeId));
        setModal(false);
        setAttribute(Qt::WA_DeleteOnClose);
        setMinimumSize(860, 540);
        ui::applyStoredStyle(this, QStringLiteral(
            "QDialog{background:#141516;}"
            "QLabel{color:#C8C8CC;font-size:11px;}"
            "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
            "padding:4px 9px;}"
            "QPushButton:hover{background:#262829;border-color:#4A4E52;}"
            "QPushButton:checked{background:#17302B;border-color:#80FFD2;color:#80FFD2;}"
            "QPushButton:disabled{color:#63666A;}"
            "QDoubleSpinBox{background:#1B1C1D;color:#D8D8D8;border:1px solid #343638;"
            "padding:2px 4px;}"
            "QComboBox{background:#1B1C1D;color:#D8D8D8;border:1px solid #343638;"
            "padding:2px 4px;}"
            "QComboBox QAbstractItemView{background:#1B1C1D;color:#D8D8D8;}"
            "QCheckBox{color:#C8C8CC;font-size:11px;}"));

        if (canvas_ && canvas_->activeGraph().findNode(nodeId_)) {
            const core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId_);
            if (node->data.is_object()) {
                const auto it = node->data.find("animation");
                if (it != node->data.end()) anim_ = core::nodeAnimationFromJson(*it);
            }
        }
        buildUi();
        previewDirty_ = true;
        setPlayhead(0.0);
        setPlaying(true);
    }

    ~AnimationDialog() override {
        if (playTimer_) playTimer_->stop();
    }

protected:
    void closeEvent(QCloseEvent* event) override {
        if (playTimer_) playTimer_->stop();
        playing_ = false;
        QDialog::closeEvent(event);
    }

private:
    void buildUi() {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(10, 10, 10, 10);
        root->setSpacing(7);

        auto* transport = new QHBoxLayout();
        transport->setSpacing(6);
        playButton_ = new QPushButton(QStringLiteral("Play"), this);
        playButton_->setCheckable(true);
        playButton_->setFixedWidth(68);
        connect(playButton_, &QPushButton::toggled, this,
                [this](bool on) { setPlaying(on); });
        transport->addWidget(playButton_);
        timeLabel_ = new QLabel(QStringLiteral("0.00 / 2.00 s"), this);
        timeLabel_->setMinimumWidth(110);
        transport->addWidget(timeLabel_);
        transport->addStretch(1);
        transport->addWidget(new QLabel(QStringLiteral("Duration"), this));
        durationSpin_ = new QDoubleSpinBox(this);
        durationSpin_->setRange(0.1, 120.0);
        durationSpin_->setDecimals(2);
        durationSpin_->setSingleStep(0.1);
        durationSpin_->setSuffix(QStringLiteral(" s"));
        durationSpin_->setValue(std::clamp(anim_.duration, 0.1, 120.0));
        connect(durationSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    if (updatingUi_) return;
                    anim_.duration = std::clamp(value, 0.1, 120.0);
                    for (core::NodeAnimationTrack& track : anim_.tracks)
                        for (core::NodeKeyframe& key : track.keys)
                            key.time = std::clamp(key.time, 0.0, anim_.duration);
                    if (playhead_ > anim_.duration) playhead_ = anim_.duration;
                    timeline_->setPlayhead(playhead_);
                    timeline_->update();
                    updateTimeLabel();
                    animationEdited(true);
                    updateKeyframeEditor();
                });
        transport->addWidget(durationSpin_);
        loopCheck_ = new QCheckBox(QStringLiteral("Loop"), this);
        loopCheck_->setChecked(anim_.loop);
        connect(loopCheck_, &QCheckBox::toggled, this, [this](bool on) {
            if (updatingUi_) return;
            anim_.loop = on;
            animationEdited(true);
        });
        transport->addWidget(loopCheck_);
        auto* clear = new QPushButton(QStringLiteral("Clear"), this);
        clear->setToolTip(QStringLiteral("Remove all keyframes and reset the timeline"));
        connect(clear, &QPushButton::clicked, this, [this] {
            if (anim_.tracks.empty()) return;
            if (QMessageBox::question(this, QStringLiteral("Animation Transform"),
                                      QStringLiteral("Remove all animation keyframes?")) !=
                QMessageBox::Yes)
                return;
            setPlaying(false);
            anim_.tracks.clear();
            anim_.duration = 2.0;
            anim_.loop = true;
            playhead_ = 0.0;
            updatingUi_ = true;
            {
                const QSignalBlocker blockDuration(durationSpin_);
                durationSpin_->setValue(anim_.duration);
                const QSignalBlocker blockLoop(loopCheck_);
                loopCheck_->setChecked(true);
            }
            updatingUi_ = false;
            selectedProp_ = 0;
            selectedKey_ = -1;
            timeline_->setSelection(0, -1);
            timeline_->setPlayhead(0.0);
            updateTimeLabel();
            updateKeyframeEditor();
            animationEdited(true);
        });
        transport->addWidget(clear);
        root->addLayout(transport);

        auto* transformGrid = new QGridLayout();
        transformGrid->setContentsMargins(0, 0, 0, 0);
        transformGrid->setHorizontalSpacing(10);
        transformGrid->setVerticalSpacing(4);
        auto addTransformSlider = [&](int row, int col, const char* key, const QString& label,
                                      double minimum, double maximum, double fallback,
                                      double trackScale) {
            auto* name = new QLabel(label, this);
            name->setFixedWidth(86);
            const std::string keyStr(key);
            const std::string track = trackForKey(key);
            const double initial = propertyValue(track, 0.0) / trackScale;
            auto* slider = new ParamSlider(
                this, minimum, maximum, initial, fallback,
                [this, keyStr](double value) { setBaseParam(keyStr.c_str(), value); });
            slider->setMinimumWidth(150);
            slider->setObjectName(
                QStringLiteral("anim_base_%1").arg(QString::fromStdString(keyStr)));
            slider->setOnDragBegin([this] {
                if (canvas_) canvas_->beginEditGroup();
            });
            slider->setOnDragEnd([this] {
                if (canvas_) canvas_->endEditGroup();
            });
            transformGrid->addWidget(name, row, col * 2);
            transformGrid->addWidget(slider, row, col * 2 + 1);
            transformSliders_.push_back(TransformSliderBinding{keyStr, track, trackScale, slider});
        };
        addTransformSlider(0, 0, "pos_x", QStringLiteral("Position X (%)"), -100.0, 100.0, 0.0,
                          1.0);
        addTransformSlider(0, 1, "pos_y", QStringLiteral("Position Y (%)"), -100.0, 100.0, 0.0,
                          1.0);
        addTransformSlider(1, 0, "scale", QStringLiteral("Scale (%)"), 0.0, 400.0, 100.0, 1.0);
        addTransformSlider(1, 1, "rotation", QStringLiteral("Rotation (\u00b0)"), -180.0, 180.0,
                          0.0, 1.0);
        addTransformSlider(2, 0, "opacity", QStringLiteral("Opacity"), 0.0, 1.0, 1.0, 100.0);
        transformGrid->setColumnStretch(1, 1);
        transformGrid->setColumnStretch(3, 1);
        root->addLayout(transformGrid);
        auto* baseHint = new QLabel(
            QStringLiteral("When a property has keyframes, its slider edits the keyframe at "
                           "the playhead; otherwise it sets the base pose."),
            this);
        ui::applyStoredStyle(baseHint, QStringLiteral("color:#6E7378;font-size:10px;"));
        root->addWidget(baseHint);

        auto* middle = new QHBoxLayout();
        middle->setSpacing(8);
        timeline_ = new AnimationTimelineWidget(this);
        timeline_->setAnimation(&anim_);
        timeline_->onScrub = [this](double t) {
            if (playing_) setPlaying(false);
            setPlayhead(t);
        };
        timeline_->onSelect = [this](int prop, int key) {
            selectedProp_ = prop;
            selectedKey_ = key;
            updateKeyframeEditor();
        };
        timeline_->onMoveKey = [this](int prop, int key, double t, bool commit) {
            moveKey(prop, key, t, commit);
        };
        timeline_->onAddKey = [this](int prop, double t) { addKeyAt(prop, t); };
        timeline_->onDeleteKey = [this](int prop, int key) { deleteKey(prop, key); };
        middle->addWidget(timeline_, 1);

        auto* previewCol = new QVBoxLayout();
        previewCol->setSpacing(4);
        auto* previewLabel = new QLabel(QStringLiteral("Preview (real renderer)"), this);
        previewCol->addWidget(previewLabel);
        preview_ = new AnimationPreviewPane(this);
        preview_->setFixedSize(240, 135);
        previewCol->addWidget(preview_);
        previewCol->addStretch(1);
        middle->addLayout(previewCol);
        root->addLayout(middle);

        auto* editRow = new QHBoxLayout();
        editRow->setSpacing(6);
        keyInfo_ = new QLabel(QStringLiteral("No key selected"), this);
        keyInfo_->setMinimumWidth(150);
        editRow->addWidget(keyInfo_, 1);
        valueSpin_ = new QDoubleSpinBox(this);
        valueSpin_->setDecimals(2);
        valueSpin_->setFixedWidth(86);
        connect(valueSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this](double value) {
                    if (updatingUi_) return;
                    applySelectedValue(value);
                });
        editRow->addWidget(valueSpin_);
        easingCombo_ = new QComboBox(this);
        easingCombo_->addItem(QStringLiteral("Linear"), QStringLiteral("linear"));
        easingCombo_->addItem(QStringLiteral("Ease"), QStringLiteral("ease"));
        easingCombo_->addItem(QStringLiteral("Ease In"), QStringLiteral("easeIn"));
        easingCombo_->addItem(QStringLiteral("Ease Out"), QStringLiteral("easeOut"));
        easingCombo_->addItem(QStringLiteral("Ease In-Out"), QStringLiteral("easeInOut"));
        easingCombo_->addItem(QStringLiteral("Hold"), QStringLiteral("hold"));
        easingCombo_->setFixedWidth(96);
        easingCombo_->setToolTip(QStringLiteral("Easing to the next keyframe"));
        connect(easingCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) {
                    if (updatingUi_) return;
                    applySelectedEasing();
                });
        editRow->addWidget(easingCombo_);
        addButton_ = new QPushButton(QStringLiteral("Add key"), this);
        connect(addButton_, &QPushButton::clicked, this,
                [this] { addKeyAt(selectedProp_, playhead_); });
        editRow->addWidget(addButton_);
        deleteButton_ = new QPushButton(QStringLiteral("Delete"), this);
        connect(deleteButton_, &QPushButton::clicked, this, [this] {
            if (selectedProp_ >= 0 && selectedKey_ >= 0)
                deleteKey(selectedProp_, selectedKey_);
        });
        editRow->addWidget(deleteButton_);
        root->addLayout(editRow);

        auto* hint = new QLabel(
            QStringLiteral("Double-click a property lane to add a keyframe · drag a diamond "
                           "to retime it · right-click to delete · with a track, moving a "
                           "slider keys the value at the playhead."),
            this);
        hint->setWordWrap(true);
        ui::applyStoredStyle(hint, QStringLiteral("color:#6E7378;font-size:10px;"));
        root->addWidget(hint);

        playTimer_ = new QTimer(this);
        playTimer_->setInterval(33);
        connect(playTimer_, &QTimer::timeout, this, [this] { tickPlayback(); });
        selectedProp_ = 0;
        selectedKey_ = -1;
        timeline_->setSelection(0, -1);
        updateTimeLabel();
        updateKeyframeEditor();
    }

    void writeAnimation() {
        if (!canvas_) return;
        core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId_);
        if (!node) return;
        if (!node->data.is_object()) node->data = core::json::object();
        const core::json animation = core::nodeAnimationToJson(anim_);
        if (animation.is_object() && !animation.empty())
            node->data["animation"] = animation;
        else
            node->data.erase("animation");
    }

    static std::string trackForKey(const std::string& key) {
        if (key == "pos_x") return "x";
        if (key == "pos_y") return "y";
        return key;
    }

    double baseParam(const char* key, double fallback) const {
        if (!canvas_) return fallback;
        const core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId_);
        if (!node || !node->params.is_object()) return fallback;
        const auto it = node->params.find(key);
        if (it == node->params.end() || !it->is_number()) return fallback;
        return it->get<double>();
    }

    /// Effective value of a property at `time`, in track units (opacity 0..100).
    /// A keyframe track overrides the node param slider when it exists.
    double propertyValue(const std::string& track, double time) const {
        double value = 0.0;
        if (track == "x") value = baseParam("pos_x", 0.0);
        else if (track == "y") value = baseParam("pos_y", 0.0);
        else if (track == "scale") value = baseParam("scale", 100.0);
        else if (track == "rotation") value = baseParam("rotation", 0.0);
        else if (track == "opacity") value = baseParam("opacity", 1.0) * 100.0;
        if (core::nodeAnimationHasTrack(anim_, track)) {
            const core::NodeAnimationValues anim = core::evaluateNodeAnimation(anim_, time);
            if (track == "x") value = anim.x;
            else if (track == "y") value = anim.y;
            else if (track == "scale") value = anim.scale;
            else if (track == "rotation") value = anim.rotation;
            else if (track == "opacity") value = anim.opacity;
        }
        return value;
    }

    void updateTransformSliders() {
        for (const TransformSliderBinding& binding : transformSliders_) {
            if (!binding.slider) continue;
            const double value = propertyValue(binding.track, playhead_) / binding.trackScale;
            binding.slider->setValue(value, false);
        }
    }

    void setBaseParam(const char* key, double value) {
        if (!canvas_) return;
        core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId_);
        if (!node) return;
        const std::string keyStr(key);
        const std::string track = trackForKey(keyStr);
        if (core::nodeAnimationHasTrack(anim_, track)) {
            // Auto-key: editing a slider for an animated property writes the keyframe at the
            // current playhead (updates the key there, or creates one).
            if (playing_) setPlaying(false);
            const double t = std::clamp(playhead_, 0.0, std::max(0.05, anim_.duration));
            const double trackValue = track == "opacity" ? value * 100.0 : value;
            core::NodeAnimationTrack* trackPtr = findNodeAnimationTrack(anim_, track);
            if (!trackPtr) {
                anim_.tracks.push_back(core::NodeAnimationTrack{track, {}});
                trackPtr = &anim_.tracks.back();
            }
            int index = -1;
            for (int i = 0; i < static_cast<int>(trackPtr->keys.size()); ++i) {
                if (std::fabs(trackPtr->keys[static_cast<size_t>(i)].time - t) < 0.02) {
                    index = i;
                    break;
                }
            }
            if (index >= 0) {
                trackPtr->keys[static_cast<size_t>(index)].value = trackValue;
            } else {
                core::NodeKeyframe key;
                key.time = t;
                key.value = trackValue;
                key.easing = "easeInOut";
                trackPtr->keys.push_back(key);
                index = static_cast<int>(trackPtr->keys.size()) - 1;
            }
            selectedProp_ = nodeAnimPropertyIndex(track);
            selectedKey_ = index;
            timeline_->setSelection(selectedProp_, index);
            updateKeyframeEditor();
            animationEdited(true);
            return;
        }
        if (!node->params.is_object()) node->params = core::json::object();
        node->params[keyStr] = static_cast<float>(value);
        previewDirty_ = true;
        updatePreview();
        canvas_->notify();
    }

    void animationEdited(bool notify) {
        writeAnimation();
        previewDirty_ = true;
        timeline_->update();
        if (notify && canvas_) canvas_->notify();
        updatePreview();
        updateTransformSliders();
    }

    void updateTimeLabel() {
        if (!timeLabel_) return;
        timeLabel_->setText(QStringLiteral("%1 / %2 s")
                                .arg(playhead_, 0, 'f', 2)
                                .arg(anim_.duration, 0, 'f', 2));
    }

    void setPlayhead(double time) {
        const double d = std::max(0.05, anim_.duration);
        playhead_ = std::clamp(time, 0.0, d);
        timeline_->setPlayhead(playhead_);
        updateTimeLabel();
        updateTransformSliders();
        updatePreview();
    }

    void setPlaying(bool play) {
        if (play) {
            if (!anim_.loop && playhead_ >= anim_.duration - 0.001) setPlayhead(0.0);
            lastTick_.restart();
            playTimer_->start();
        } else {
            playTimer_->stop();
        }
        playing_ = play;
        const QSignalBlocker block(playButton_);
        playButton_->setChecked(play);
        playButton_->setText(play ? QStringLiteral("Pause") : QStringLiteral("Play"));
    }

    void tickPlayback() {
        if (!playing_) return;
        double dt = lastTick_.isValid() ? static_cast<double>(lastTick_.restart()) / 1000.0
                                        : 0.033;
        dt = std::clamp(dt, 0.0, 0.25);
        const double d = std::max(0.05, anim_.duration);
        double next = playhead_ + dt;
        if (next >= d) {
            if (anim_.loop) {
                next = std::fmod(next, d);
            } else {
                next = d;
                setPlaying(false);
            }
        }
        setPlayhead(next);
    }

    void updatePreview() {
        if (!preview_ || !canvas_) return;
        if (!canvas_->activeGraph().findNode(nodeId_)) {
            preview_->setImage(QImage());
            return;
        }
        if (previewDirty_) {
            previewCompiled_ = core::CompiledGraph{};
            previewCompiledOk_ = core::compileNodeGraph(canvas_->rootGraph(), previewCompiled_);
            ++previewVersion_;
            previewDirty_ = false;
        }
        if (!previewCompiledOk_) {
            preview_->setImage(QImage());
            return;
        }
        QImage output;
        std::unordered_map<uint32_t, QImage> images;
        if (render::renderNodeGraphPreview(previewCompiled_, previewVersion_, playhead_,
                                           playhead_ * 2.0, 240, 135, output, images))
            preview_->setImage(output);
        else
            preview_->setImage(QImage());
    }

    void updateKeyframeEditor() {
        if (!valueSpin_ || !easingCombo_ || !keyInfo_) return;
        updatingUi_ = true;
        valueSpin_->setVisible(false);
        const bool validProp = selectedProp_ >= 0 && selectedProp_ < kNodeAnimPropCount;
        const NodeAnimPropDef* def = validProp ? &kNodeAnimProps[selectedProp_] : nullptr;
        const core::NodeAnimationTrack* track =
            def ? findNodeAnimationTrack(anim_, def->key) : nullptr;
        const bool hasKey = track && selectedKey_ >= 0 &&
                            selectedKey_ < static_cast<int>(track->keys.size());
        if (!def) {
            keyInfo_->setText(QStringLiteral("Select a property lane"));
            easingCombo_->setEnabled(false);
            deleteButton_->setEnabled(false);
            addButton_->setEnabled(false);
        } else if (!hasKey) {
            keyInfo_->setText(QStringLiteral("%1  -  no key selected")
                                  .arg(QString::fromLatin1(def->label)));
            easingCombo_->setEnabled(false);
            deleteButton_->setEnabled(false);
            addButton_->setEnabled(true);
        } else {
            const core::NodeKeyframe& key = track->keys[static_cast<size_t>(selectedKey_)];
            keyInfo_->setText(QStringLiteral("%1  @  %2 s")
                                  .arg(QString::fromLatin1(def->label))
                                  .arg(key.time, 0, 'f', 2));
            valueSpin_->setVisible(true);
            valueSpin_->setRange(def->minimum, def->maximum);
            valueSpin_->setSingleStep(def->step);
            valueSpin_->setSuffix(QString::fromLatin1(def->suffix));
            valueSpin_->setValue(key.value);
            const int easingIndex =
                easingCombo_->findData(QString::fromStdString(key.easing));
            easingCombo_->setCurrentIndex(easingIndex >= 0 ? easingIndex : 0);
            easingCombo_->setEnabled(true);
            deleteButton_->setEnabled(true);
            addButton_->setEnabled(true);
        }
        updatingUi_ = false;
    }

    core::NodeKeyframe* selectedKeyframe() {
        if (selectedProp_ < 0 || selectedProp_ >= kNodeAnimPropCount) return nullptr;
        const NodeAnimPropDef& def = kNodeAnimProps[selectedProp_];
        core::NodeAnimationTrack* track = findNodeAnimationTrack(anim_, def.key);
        if (!track || selectedKey_ < 0 ||
            selectedKey_ >= static_cast<int>(track->keys.size()))
            return nullptr;
        return &track->keys[static_cast<size_t>(selectedKey_)];
    }

    void applySelectedValue(double value) {
        core::NodeKeyframe* key = selectedKeyframe();
        if (!key) return;
        key->value = value;
        animationEdited(true);
    }

    void applySelectedEasing() {
        core::NodeKeyframe* key = selectedKeyframe();
        if (!key || !easingCombo_) return;
        key->easing = easingCombo_->currentData().toString().toStdString();
        animationEdited(true);
    }

    void addKeyAt(int prop, double time) {
        if (prop < 0 || prop >= kNodeAnimPropCount) return;
        const NodeAnimPropDef& def = kNodeAnimProps[prop];
        const double t = std::clamp(time, 0.0, std::max(0.05, anim_.duration));
        const std::string trackName(def.key);
        const double startValue = propertyValue(trackName, t);
        core::NodeAnimationTrack* track = findNodeAnimationTrack(anim_, def.key);
        if (track) {
            for (int i = 0; i < static_cast<int>(track->keys.size()); ++i) {
                if (std::fabs(track->keys[static_cast<size_t>(i)].time - t) < 0.02) {
                    selectedProp_ = prop;
                    selectedKey_ = i;
                    timeline_->setSelection(prop, i);
                    updateKeyframeEditor();
                    return;
                }
            }
        }
        core::NodeKeyframe key;
        key.time = t;
        key.value = startValue;
        key.easing = "easeInOut";
        if (!track) {
            anim_.tracks.push_back(core::NodeAnimationTrack{def.key, {}});
            track = &anim_.tracks.back();
        }
        track->keys.push_back(key);
        const int index = static_cast<int>(track->keys.size()) - 1;
        selectedProp_ = prop;
        selectedKey_ = index;
        timeline_->setSelection(prop, index);
        updateKeyframeEditor();
        animationEdited(true);
    }

    void deleteKey(int prop, int index) {
        if (prop < 0 || prop >= kNodeAnimPropCount) return;
        const NodeAnimPropDef& def = kNodeAnimProps[prop];
        core::NodeAnimationTrack* track = findNodeAnimationTrack(anim_, def.key);
        if (!track || index < 0 || index >= static_cast<int>(track->keys.size())) return;
        track->keys.erase(track->keys.begin() + index);
        if (track->keys.empty()) {
            const std::string keyName = def.key;
            anim_.tracks.erase(
                std::remove_if(anim_.tracks.begin(), anim_.tracks.end(),
                               [&](const core::NodeAnimationTrack& t) {
                                   return t.property == keyName;
                               }),
                anim_.tracks.end());
        }
        selectedProp_ = prop;
        selectedKey_ = -1;
        timeline_->setSelection(prop, -1);
        updateKeyframeEditor();
        animationEdited(true);
    }

    void moveKey(int prop, int index, double time, bool commit) {
        if (prop < 0 || prop >= kNodeAnimPropCount) return;
        const NodeAnimPropDef& def = kNodeAnimProps[prop];
        core::NodeAnimationTrack* track = findNodeAnimationTrack(anim_, def.key);
        if (!track || index < 0 || index >= static_cast<int>(track->keys.size())) return;
        if (playing_) setPlaying(false);
        track->keys[static_cast<size_t>(index)].time =
            std::clamp(time, 0.0, std::max(0.05, anim_.duration));
        writeAnimation();
        previewDirty_ = true;
        timeline_->update();
        updateTransformSliders();
        updatePreview();
        if (commit) {
            if (canvas_) canvas_->notify();
            updateKeyframeEditor();
        }
    }

    struct TransformSliderBinding {
        std::string key;
        std::string track;
        double trackScale = 1.0;
        ParamSlider* slider = nullptr;
    };

    NodeCanvas* canvas_ = nullptr;
    uint32_t nodeId_ = 0;
    core::NodeAnimation anim_;
    std::vector<TransformSliderBinding> transformSliders_;
    double playhead_ = 0.0;
    bool playing_ = false;
    bool updatingUi_ = false;
    bool previewDirty_ = true;
    uint64_t previewVersion_ = 1;
    core::CompiledGraph previewCompiled_;
    bool previewCompiledOk_ = false;
    int selectedProp_ = 0;
    int selectedKey_ = -1;

    QPushButton* playButton_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QDoubleSpinBox* durationSpin_ = nullptr;
    QCheckBox* loopCheck_ = nullptr;
    AnimationTimelineWidget* timeline_ = nullptr;
    AnimationPreviewPane* preview_ = nullptr;
    QLabel* keyInfo_ = nullptr;
    QDoubleSpinBox* valueSpin_ = nullptr;
    QComboBox* easingCombo_ = nullptr;
    QPushButton* addButton_ = nullptr;
    QPushButton* deleteButton_ = nullptr;
    QTimer* playTimer_ = nullptr;
    QElapsedTimer lastTick_;
};

} // namespace

namespace {

/// Light Editor preview shows the scene from the light's own point of view (position,
/// aim direction and, for spot lights, the cone's field of view) instead of the scene
/// camera — the same way Camera View previews through the edited camera. This mutates only
/// the temporary preview graph, never the clip's stored graph.
void applyLightPreviewCamera(core::NodeGraph& graph, uint32_t lightNodeId,
                             const core::json& light) {
    uint32_t renderId = 0;
    for (const core::NodeGraphCable& cable : graph.cables) {
        if (cable.from != lightNodeId) continue;
        const core::NodeGraphNode* target = graph.findNode(cable.to);
        if (target && target->type == "render3d") {
            renderId = target->id;
            break;
        }
    }
    if (renderId == 0) {
        for (const core::NodeGraphNode& node : graph.nodes)
            if (node.type == "render3d") {
                renderId = node.id;
                break;
            }
    }
    if (renderId == 0) return;

    uint32_t cameraId = 0;
    for (const core::NodeGraphCable& cable : graph.cables) {
        if (cable.to != renderId || cable.to_port != "camera") continue;
        const core::NodeGraphNode* from = graph.findNode(cable.from);
        if (from && from->type == "camera3d") {
            cameraId = from->id;
            break;
        }
    }
    if (cameraId == 0) {
        for (const core::NodeGraphNode& node : graph.nodes)
            if (node.type == "camera3d") {
                cameraId = node.id;
                break;
            }
    }
    if (cameraId == 0) {
        core::NodeGraphNode cameraNode;
        cameraNode.id = graph.nextNodeId();
        cameraNode.type = "camera3d";
        if (const core::NodeTypeSpec* spec = core::findNodeType("camera3d"))
            cameraNode.params = core::defaultParams(*spec);
        cameraId = cameraNode.id;
        graph.nodes.push_back(std::move(cameraNode));
        graph.cables.push_back(
            core::NodeGraphCable{cameraId, "out", renderId, "camera"});
    }
    core::NodeGraphNode* camera = graph.findNode(cameraId);
    if (!camera) return;
    if (!camera->params.is_object()) camera->params = core::json::object();

    const std::string type = editorJsonString(light, "type", "directional");
    const float px = editorJsonFloat(light, "pos_x", 3.0f);
    const float py = editorJsonFloat(light, "pos_y", 4.0f);
    const float pz = editorJsonFloat(light, "pos_z", 4.0f);
    SvVec3 dir = svNormalize({editorJsonFloat(light, "dir_x", -0.35f),
                              editorJsonFloat(light, "dir_y", -1.0f),
                              editorJsonFloat(light, "dir_z", -0.45f)});
    if (svDot(dir, dir) < 1e-6f) dir = {0.0f, -1.0f, 0.0f};
    const float dist = std::max(1.0f, std::sqrt(px * px + py * py + pz * pz));
    camera->params["pos_x"] = static_cast<double>(px);
    camera->params["pos_y"] = static_cast<double>(py);
    camera->params["pos_z"] = static_cast<double>(pz);
    camera->params["target_x"] = static_cast<double>(px + dir.x * dist);
    camera->params["target_y"] = static_cast<double>(py + dir.y * dist);
    camera->params["target_z"] = static_cast<double>(pz + dir.z * dist);
    const float cone = editorJsonFloat(light, "cone_outer", 40.0f);
    camera->params["fov"] = static_cast<double>(
        type == "spot" ? std::clamp(cone * 2.0f, 10.0f, 120.0f) : 60.0f);
    camera->params["near_z"] = 0.05;
    camera->params["far_z"] = 150.0;
}

std::vector<std::pair<uint32_t, std::string>> listLightNodesInGraph(
    const core::NodeGraph& graph) {
    std::vector<std::pair<uint32_t, std::string>> out;
    int index = 1;
    for (const core::NodeGraphNode& node : graph.nodes) {
        if (node.type != "light3d") continue;
        const std::string type = node.params.is_object()
                                     ? editorJsonString(node.params, "type", "directional")
                                     : std::string("directional");
        out.emplace_back(node.id, "Light " + std::to_string(index++) + " - " + type +
                                      " (id " + std::to_string(node.id) + ")");
    }
    return out;
}

} // namespace

QDialog* openScene3DEditorDialog(
    QWidget* parent, bool camera, uint32_t nodeId,
    std::function<core::NodeGraph()> readGraph,
    std::function<core::json(uint32_t)> readNodeParams,
    std::function<void(uint32_t, const core::json&)> writeNodeParams,
    std::function<void(bool)> editGroup) {
    static uint64_t previewVersion = 0;
    Scene3DEditorDialog::Callbacks cb;
    cb.readParams = [readNodeParams](uint32_t id) -> core::json {
        if (readNodeParams) return readNodeParams(id);
        return core::json::object();
    };
    cb.writeParams = [writeNodeParams](uint32_t id, const core::json& params) {
        if (writeNodeParams) writeNodeParams(id, params);
    };
    cb.editGroup = std::move(editGroup);
    if (!camera) {
        cb.listNodes = [readGraph]() {
            return readGraph ? listLightNodesInGraph(readGraph())
                             : std::vector<std::pair<uint32_t, std::string>>{};
        };
    }
    cb.renderScene = [readGraph, readNodeParams, camera](
                         uint32_t editingNodeId, int w, int h, double time,
                         render::Preview3DScene& scene) -> QImage {
        QImage image;
        scene = render::Preview3DScene{};
        if (!readGraph) return image;
        core::NodeGraph graph = readGraph();
        if (!camera) {
            const core::json light = readNodeParams ? readNodeParams(editingNodeId)
                                                    : core::json::object();
            applyLightPreviewCamera(graph, editingNodeId, light);
        }
        core::CompiledGraph compiled;
        std::string error;
        if (!core::compileNodeGraph(graph, compiled, &error)) return image;
        uint32_t preferred = 0;
        for (const core::NodeGraphCable& cable : graph.cables) {
            if (cable.from != editingNodeId) continue;
            const core::NodeGraphNode* target = graph.findNode(cable.to);
            if (target && target->type == "render3d") {
                preferred = target->id;
                break;
            }
        }
        if (!render::renderScene3DPreview(compiled, ++previewVersion, time, time * 2.0, w, h,
                                          preferred, image, scene))
            return QImage();
        return image;
    };
    return new Scene3DEditorDialog(
        camera ? Scene3DEditorDialog::Mode::Camera : Scene3DEditorDialog::Mode::Light, nodeId,
        std::move(cb), parent);
}

NodeEditorWindow::NodeEditorWindow(const core::NodeGraph& graph, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Rona Nodes"));
    setAcceptDrops(true);
    // Application-wide filter: see eventFilter, Ctrl+Shift+Z must work from any child.
    qApp->installEventFilter(this);
    setMinimumSize(760, 520);
    setSizeGripEnabled(true);
    if (QScreen* screen = QGuiApplication::screenAt(QCursor::pos())) {
        const QRect available = screen->availableGeometry();
        resize(std::clamp(static_cast<int>(available.width() * 0.78), 900, 1280),
               std::clamp(static_cast<int>(available.height() * 0.78), 600, 820));
    } else {
        resize(1100, 680);
    }
    ui::applyStoredStyle(this, QStringLiteral(
        "QDialog{background:#141516;}"
        "QWidget#nodeSide{background:#161718;}"
        "QScrollArea{background:#121314;border:none;}"
        "QComboBox,QDoubleSpinBox,QSpinBox,QLineEdit{background:#1B1C1D;color:#D8D8D8;"
        "border:1px solid #343638;padding:2px;}"
        "QComboBox QAbstractItemView{background:#1B1C1D;color:#D8D8D8;"
        "selection-background-color:#2A4A47;}"
        "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
        "padding:3px 8px;}"
        "QPushButton:hover{background:#262829;}"
        "QScrollBar:vertical{background:#141516;width:9px;}"
        "QScrollBar::handle:vertical{background:#343638;}"
        "QScrollBar:horizontal{background:#141516;height:9px;}"
        "QScrollBar::handle:horizontal{background:#343638;}"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* bar = new QHBoxLayout();
    bar->setSpacing(6);
    typeCombo_ = new QComboBox(this);
    ui::applyStoredStyle(typeCombo_, QStringLiteral(
        "QComboBox{background:#1B1C1D;color:#D8D8D8;border:1px solid #343638;"
        "padding:2px 6px;}"
        "QComboBox QAbstractItemView{background:#1B1C1D;color:#D8D8D8;"
        "selection-background-color:#2A4A47;}"));
    for (const core::NodeCategory category : kCategoryOrder) {
        typeCombo_->addItem(categoryTitle(category));
        if (auto* model = qobject_cast<QStandardItemModel*>(typeCombo_->model())) {
            if (QStandardItem* header = model->item(typeCombo_->count() - 1)) {
                header->setFlags(Qt::NoItemFlags);
                header->setForeground(categoryColor(category));
                QFont headerFont = header->font();
                headerFont.setBold(true);
                header->setFont(headerFont);
            }
        }
        for (const core::NodeTypeSpec& spec : core::nodeTypeSpecs()) {
            if (spec.category != category) continue;
            typeCombo_->addItem(categoryDot(category),
                                QStringLiteral("   ") + QString::fromStdString(spec.label),
                                QString::fromStdString(spec.type));
        }
    }
    // Land on the first real node rather than on a group header.
    if (typeCombo_->count() > 1) typeCombo_->setCurrentIndex(1);
    bar->addWidget(typeCombo_, 1);
    auto* addButton = new QPushButton(QStringLiteral("Add"), this);
    ui::applyStoredStyle(addButton, QStringLiteral(
        "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
        "padding:3px 8px;}"
        "QPushButton:hover{background:#262829;}"));
    connect(addButton, &QPushButton::clicked, this,
            [this] { addNode(typeCombo_->currentData().toString()); });
    bar->addWidget(addButton);
    auto* deleteButton = new QPushButton(QStringLiteral("Delete"), this);
    ui::applyStoredStyle(deleteButton, QStringLiteral(
        "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
        "padding:3px 8px;}"
        "QPushButton:hover{background:#262829;}"));
    connect(deleteButton, &QPushButton::clicked, this, [this] { deleteSelected(); });
    bar->addWidget(deleteButton);

    undoButton_ = new QPushButton(QStringLiteral("Undo"), this);
    undoButton_->setToolTip(QStringLiteral("Undo (Ctrl+Z)"));
    ui::applyStoredStyle(undoButton_, deleteButton->styleSheet());
    undoButton_->setEnabled(false);
    connect(undoButton_, &QPushButton::clicked, this, [this] { undo(); });
    bar->addWidget(undoButton_);

    redoButton_ = new QPushButton(QStringLiteral("Redo"), this);
    redoButton_->setToolTip(QStringLiteral("Redo (Ctrl+Y / Ctrl+Shift+Z)"));
    ui::applyStoredStyle(redoButton_, deleteButton->styleSheet());
    redoButton_->setEnabled(false);
    connect(redoButton_, &QPushButton::clicked, this, [this] { redo(); });
    bar->addWidget(redoButton_);

    auto* homeButton = new QPushButton(QStringLiteral("Home"), this);
    homeButton->setToolTip(QStringLiteral("Frame all nodes (H)"));
    ui::applyStoredStyle(homeButton, deleteButton->styleSheet());
    connect(homeButton, &QPushButton::clicked, this,
            [this] { canvas_->frameAllNodes(); });
    bar->addWidget(homeButton);

    auto* frameButton = new QPushButton(QStringLiteral("Frame"), this);
    frameButton->setToolTip(QStringLiteral("Frame selected nodes (F)"));
    ui::applyStoredStyle(frameButton, deleteButton->styleSheet());
    connect(frameButton, &QPushButton::clicked, this,
            [this] { canvas_->frameSelectedNodes(); });
    bar->addWidget(frameButton);

    auto* snapButton = new QPushButton(QStringLiteral("Snap"), this);
    snapButton->setCheckable(true);
    snapButton->setToolTip(
        QStringLiteral("Snap dragged nodes to 24 px grid (hold Alt to bypass)"));
    ui::applyStoredStyle(snapButton, 
        deleteButton->styleSheet() +
        QStringLiteral("QPushButton:checked{background:#17302B;color:#80FFD2;"
                       "border-color:#80FFD2;}"));
    bar->addWidget(snapButton);

    auto* orthoButton = new QPushButton(QStringLiteral("Ortho"), this);
    orthoButton->setCheckable(true);
    orthoButton->setToolTip(
        QStringLiteral("Toggle orthogonal (90\u00b0 stepped) vs smooth Bezier cables"));
    ui::applyStoredStyle(orthoButton, snapButton->styleSheet());
    bar->addWidget(orthoButton);

    auto* alignButton = new QPushButton(QStringLiteral("Align"), this);
    alignButton->setToolTip(
        QStringLiteral("Align or distribute selected nodes (select 2+ nodes)"));
    ui::applyStoredStyle(alignButton, deleteButton->styleSheet());
    auto* alignMenu = new QMenu(alignButton);
    auto addAlignAct = [this, alignMenu](const QString& label, NodeCanvas::AlignMode mode) {
        QAction* act = alignMenu->addAction(label);
        connect(act, &QAction::triggered, this, [this, mode] {
            if (canvas_) canvas_->alignSelection(mode);
        });
    };
    addAlignAct(QStringLiteral("Align Left"), NodeCanvas::AlignMode::Left);
    addAlignAct(QStringLiteral("Align Horizontal Center"), NodeCanvas::AlignMode::CenterH);
    addAlignAct(QStringLiteral("Align Right"), NodeCanvas::AlignMode::Right);
    alignMenu->addSeparator();
    addAlignAct(QStringLiteral("Align Top"), NodeCanvas::AlignMode::Top);
    addAlignAct(QStringLiteral("Align Vertical Center"), NodeCanvas::AlignMode::CenterV);
    addAlignAct(QStringLiteral("Align Bottom"), NodeCanvas::AlignMode::Bottom);
    alignMenu->addSeparator();
    addAlignAct(QStringLiteral("Distribute Horizontally (3+ nodes)"),
                NodeCanvas::AlignMode::DistributeH);
    addAlignAct(QStringLiteral("Distribute Vertically (3+ nodes)"),
                NodeCanvas::AlignMode::DistributeV);
    alignButton->setMenu(alignMenu);
    bar->addWidget(alignButton);

    auto* groupButton = new QPushButton(QStringLiteral("Group"), this);
    groupButton->setToolTip(
        QStringLiteral("Wrap selected nodes in a Group Frame (moves contained nodes with it)"));
    ui::applyStoredStyle(groupButton, deleteButton->styleSheet());
    connect(groupButton, &QPushButton::clicked, this, [this] {
        if (canvas_) canvas_->groupSelectedInFrame();
    });
    bar->addWidget(groupButton);

    auto* templatesBtn = new QPushButton(QStringLiteral("Templates \u25BE"), this);
    templatesBtn->setToolTip(
        QStringLiteral("Load a complete ready-to-play Audiovisual, Visual, Particle or Bassline starter patch"));
    ui::applyStoredStyle(templatesBtn, QStringLiteral(
        "QPushButton{background:#1E2524;color:#80FFD2;border:1px solid #3A6B60;"
        "padding:3px 9px;font-weight:600;}"
        "QPushButton:hover{background:#253330;color:#FFFFFF;}"));
    auto* tplMenu = new QMenu(templatesBtn);
    ui::applyStoredStyle(tplMenu, QStringLiteral(
        "QMenu{background:#181A1D;color:#E4E7EA;border:1px solid #34383E;padding:4px;}"
        "QMenu::item{padding:5px 14px;}"
        "QMenu::item:selected{background:#243B35;color:#80FFD2;}"
        "QMenu::separator{height:1px;background:#2A2E34;margin:4px 6px;}"));

    struct StarterDef {
        const char* label;
        const char* familyId;
        const char* presetId;
    };
    static constexpr StarterDef kStarters[] = {
        {"808 Drum Sequencer + Drum Player + Beat Rings (AV)", "drum_visual", "neon-beat"},
        {"Euclidean Gamelan Bronze + Voronoi Kaleidoscope (AV)", "euclidean_gamelan", "pelog-bronze"},
        {"M185 Acid 303 + Model D Moog + Infinite Tunnel (AV)", "acid_tunnel", "berlin-303"},
        {"Bouncing Balls Physics + Karplus Plucks + Shape (AV)", "physics_plucks", "karplus-waves"},
        {"Laser Plucks + Granular Bubbles (AV)", "physics_plucks", "laser-lissajous"},
        {"Parametric 3D Torus Knot (Visual)", "parametric_3d", "torus-knot"},
        {"Gerstner 3D Ocean Grid (Visual)", "parametric_3d", "gerstner-ocean"},
        {"Liquid Metaballs Plasma (Visual)", "metaballs", "mint-plasma"},
        {"Reaction Diffusion Coral Labyrinth (Visual)", "reaction_diffusion", "coral-labyrinth"},
        {"Sacred Gielis Superformula (Visual)", "lsystem_fractal", "sacred-superformula"},
        {"Tech House Bounce Bassline (AV)", "bassline_generator", "tech_house"},
        {"Techno Peak Drive Bassline (AV)", "bassline_generator", "techno"},
        {"Melodic Techno Rolling Bassline (AV)", "bassline_generator", "melodic_techno"},
        {"Dubstep Growl Bassline (AV)", "bassline_generator", "dubstep"},
        {"Drum & Bass Sub Bassline (AV)", "bassline_generator", "drum_and_bass"},
        {"Trance Offbeat Bassline (AV)", "bassline_generator", "trance"},
        {"Afro House Groove Bassline (AV)", "bassline_generator", "afro_house"},
        {"Hard Dance Drive Bassline (AV)", "bassline_generator", "hard_dance"},
    };
    // Node-driven basic 3D scene using the standalone 3D engine modules:
    // sphere -> geo3d -> render3d (with material, camera, directional light) -> output -> blend.
    // A generated checker texture feeds the material so the workflow exercises the full graph.
    tplMenu->addAction(QStringLiteral("Basic 3D Scene (PBR Lite + Blend)"), this, [this] {
        if (!core::engine3DEnabled()) return;
        core::NodeGraph g;
        g.version = 1;
        auto add = [&g](const char* type, float x, float y, const char* name) -> uint32_t {
            const core::NodeTypeSpec* spec = core::findNodeType(type);
            if (!spec) return 0;
            core::NodeGraphNode n;
            n.id = g.nextNodeId();
            n.type = type;
            n.x = x;
            n.y = y;
            n.params = core::defaultParams(*spec);
            g.nodes.push_back(std::move(n));
            return g.nodes.back().id;
        };
        const uint32_t mesh = add("mesh_primitive", 40.0f, 60.0f, "Sphere");
        const uint32_t checker = add("checker", 40.0f, 240.0f, "Texture");
        const uint32_t material = add("material3d", 300.0f, 240.0f, "Material");
        const uint32_t geo = add("geo3d", 600.0f, 100.0f, "Geometry");
        const uint32_t camera = add("camera3d", 600.0f, 320.0f, "Camera");
        const uint32_t light = add("light3d", 600.0f, 520.0f, "Light");
        const uint32_t render = add("render3d", 900.0f, 160.0f, "Render 3D");
        const uint32_t blend = add("blend", 1180.0f, 180.0f, "Blend");
        const uint32_t output = add("output", 1460.0f, 200.0f, "Output");
        if (!mesh || !checker || !material || !geo || !camera || !light || !render || !blend ||
            !output)
            return;
        auto setParam = [&g](uint32_t id, const char* key, const core::json& value) {
            if (core::NodeGraphNode* node = g.findNode(id)) node->params[key] = value;
        };
        setParam(mesh, "shape", std::string("sphere"));
        setParam(mesh, "size", 1.6f);
        setParam(material, "color", std::string("#E6ECF2"));
        setParam(material, "metallic", 0.35f);
        setParam(material, "roughness", 0.32f);
        setParam(geo, "pos_x", 0.0f);
        setParam(geo, "pos_y", 0.15f);
        setParam(geo, "pos_z", 0.0f);
        setParam(camera, "pos_z", 4.5f);
        setParam(camera, "fov", 40.0f);
        setParam(light, "type", std::string("directional"));
        setParam(light, "intensity", 2.2f);
        setParam(render, "clear_alpha", 0.0f);
        setParam(render, "ambient", 0.18f);
        g.cables = {
            core::NodeGraphCable{checker, "out", material, "texture"},
            core::NodeGraphCable{mesh, "out", geo, "mesh"},
            core::NodeGraphCable{material, "out", geo, "material"},
            core::NodeGraphCable{geo, "out", render, "geo1"},
            core::NodeGraphCable{camera, "out", render, "camera"},
            core::NodeGraphCable{light, "out", render, "light1"},
            core::NodeGraphCable{render, "out", blend, "a"},
            core::NodeGraphCable{blend, "out", output, "in"},
        };
        canvas_->applyGraphContent(g);
        canvas_->frameAllNodes();
        canvas_->notify();
        refreshNodePanel();
    });
    // Generative geometry reference composition (nodes.io-style):
    // base geometry -> voxelize -> voxel points -> space colonization -> branch SDF ->
    // SDF mesh -> ambient occlusion -> geo3d/render3d.
    tplMenu->addAction(
        QStringLiteral("Generative Geometry: Voxels -> Space Colonization -> SDF + AO (3D)"),
        this, [this] {
            if (!core::engine3DEnabled()) return;
            core::NodeGraph g;
            g.version = 1;
            auto add = [&g](const char* type, float x, float y) -> uint32_t {
                const core::NodeTypeSpec* spec = core::findNodeType(type);
                if (!spec) return 0;
                core::NodeGraphNode n;
                n.id = g.nextNodeId();
                n.type = type;
                n.x = x;
                n.y = y;
                n.params = core::defaultParams(*spec);
                g.nodes.push_back(std::move(n));
                return g.nodes.back().id;
            };
            const uint32_t mesh = add("mesh_primitive", 40.0f, 60.0f);
            const uint32_t voxelize = add("voxelize", 300.0f, 60.0f);
            const uint32_t points = add("voxel_points", 560.0f, 60.0f);
            const uint32_t colony = add("space_colonization", 820.0f, 60.0f);
            const uint32_t sdf = add("branch_sdf", 1080.0f, 60.0f);
            const uint32_t sdfMesh = add("sdf_mesh", 1340.0f, 60.0f);
            const uint32_t ao = add("mesh_ao", 1600.0f, 60.0f);
            const uint32_t material = add("material3d", 1600.0f, 280.0f);
            const uint32_t geo = add("geo3d", 1900.0f, 120.0f);
            const uint32_t camera = add("camera3d", 1900.0f, 360.0f);
            const uint32_t light = add("light3d", 1900.0f, 560.0f);
            const uint32_t render = add("render3d", 2220.0f, 160.0f);
            const uint32_t output = add("output", 2540.0f, 180.0f);
            if (!mesh || !voxelize || !points || !colony || !sdf || !sdfMesh || !ao ||
                !material || !geo || !camera || !light || !render || !output)
                return;
            auto setParam = [&g](uint32_t id, const char* key, const core::json& value) {
                if (core::NodeGraphNode* node = g.findNode(id)) node->params[key] = value;
            };
            setParam(mesh, "shape", std::string("sphere"));
            setParam(mesh, "size", 1.5f);
            setParam(mesh, "segments", 36.0f);
            setParam(mesh, "rings", 20.0f);
            setParam(voxelize, "resolution", 30.0f);
            setParam(voxelize, "fill", true);
            setParam(points, "stride", 2.0f);
            setParam(points, "jitter", 0.15f);
            setParam(colony, "root_y", -0.42f);
            setParam(colony, "step", 0.03f);
            setParam(colony, "influence", 0.2f);
            setParam(colony, "kill", 0.075f);
            setParam(colony, "max_nodes", 700.0f);
            setParam(sdf, "resolution", 36.0f);
            setParam(sdf, "radius", 0.03f);
            setParam(sdf, "smoothness", 0.01f);
            setParam(ao, "strength", 1.0f);
            setParam(ao, "radius", 0.15f);
            setParam(ao, "samples", 6.0f);
            setParam(material, "color", std::string("#D8DDE4"));
            setParam(material, "metallic", 0.25f);
            setParam(material, "roughness", 0.35f);
            setParam(camera, "pos_x", 1.9f);
            setParam(camera, "pos_y", 1.2f);
            setParam(camera, "pos_z", 3.1f);
            setParam(camera, "fov", 40.0f);
            setParam(light, "type", std::string("directional"));
            setParam(light, "intensity", 2.4f);
            setParam(render, "clear_color", std::string("#05070A"));
            setParam(render, "clear_alpha", 1.0f);
            setParam(render, "ambient", 0.25f);
            setParam(render, "shadows", true);
            g.cables = {
                core::NodeGraphCable{mesh, "out", voxelize, "mesh"},
                core::NodeGraphCable{voxelize, "out", points, "voxels"},
                core::NodeGraphCable{points, "out", colony, "points"},
                core::NodeGraphCable{colony, "out", sdf, "branches"},
                core::NodeGraphCable{sdf, "out", sdfMesh, "sdf"},
                core::NodeGraphCable{sdfMesh, "out", ao, "mesh"},
                core::NodeGraphCable{ao, "out", geo, "mesh"},
                core::NodeGraphCable{material, "out", geo, "material"},
                core::NodeGraphCable{geo, "out", render, "geo1"},
                core::NodeGraphCable{camera, "out", render, "camera"},
                core::NodeGraphCable{light, "out", render, "light1"},
                core::NodeGraphCable{render, "out", output, "in"},
            };
            canvas_->applyGraphContent(g);
            canvas_->frameAllNodes();
            canvas_->notify();
            refreshNodePanel();
        });
    tplMenu->addSeparator();
    for (size_t s = 0; s < sizeof(kStarters) / sizeof(kStarters[0]); ++s) {
        if (s == 5 || s == 10) tplMenu->addSeparator();
        const StarterDef& sd = kStarters[s];
        tplMenu->addAction(QString::fromLatin1(sd.label), this, [this, sd] {
            const core::SourceFamily* fam = core::findSourceFamily(sd.familyId);
            if (!fam || !canvas_) return;
            const core::json settings =
                core::familySettings(*fam, sd.presetId, 128.0, 1280, 720);
            if (!settings.contains("graph")) return;
            const core::NodeGraph tplGraph = core::NodeGraph::fromJson(settings["graph"]);
            canvas_->applyGraphContent(tplGraph);
            canvas_->frameAllNodes();
            canvas_->notify();
            refreshNodePanel();
        });
    }
    templatesBtn->setMenu(tplMenu);
    bar->addWidget(templatesBtn);

    auto* hint = new QLabel(
        QStringLiteral("Wheel zoom  ·  middle/space-drag pan  ·  right-drag marquee  ·  "
                       "drag port to port  ·  drag a wire to rewire  ?  double-click or Tab = search node"),
        this);
    ui::applyStoredStyle(hint, QStringLiteral("color:#6E6E73;font-size:10px;"));
    bar->addWidget(hint, 2);
    root->addLayout(bar);

    // Visual output resolution/format controls. `width`/`height` map to the rona_nodes
    // source settings (actual render size), `output_format` stores the aspect preset.
    auto* outputRow = new QHBoxLayout();
    outputRow->setSpacing(6);
    outputRow->setContentsMargins(0, 0, 0, 0);
    auto* outputLabel = new QLabel(QStringLiteral("Visual Output"), this);
    ui::applyStoredStyle(outputLabel, QStringLiteral("color:#8E8E93;font-size:10px;font-weight:600;"));
    outputRow->addWidget(outputLabel);
    outputResolutionCombo_ = new QComboBox(this);
    outputResolutionCombo_->setToolTip(QStringLiteral("Fixed render resolution for this Node clip"));
    outputResolutionCombo_->addItem(QStringLiteral("HD \u2014 1280 \u00d7 720"), QPoint(1280, 720));
    outputResolutionCombo_->addItem(QStringLiteral("Full HD \u2014 1920 \u00d7 1080"), QPoint(1920, 1080));
    outputResolutionCombo_->addItem(QStringLiteral("QHD \u2014 2560 \u00d7 1440"), QPoint(2560, 1440));
    outputResolutionCombo_->addItem(QStringLiteral("4K UHD \u2014 3840 \u00d7 2160"), QPoint(3840, 2160));
    outputResolutionCombo_->addItem(QStringLiteral("Vertical FHD \u2014 1080 \u00d7 1920"), QPoint(1080, 1920));
    outputResolutionCombo_->addItem(QStringLiteral("Square \u2014 1080 \u00d7 1080"), QPoint(1080, 1080));
    outputResolutionCombo_->addItem(QStringLiteral("Custom"), QPoint(-1, -1));
    outputRow->addWidget(outputResolutionCombo_);
    outputFormatCombo_ = new QComboBox(this);
    outputFormatCombo_->setToolTip(QStringLiteral("Aspect format of the visual output"));
    outputFormatCombo_->addItem(QStringLiteral("16:9 Landscape"), QStringLiteral("16:9"));
    outputFormatCombo_->addItem(QStringLiteral("9:16 Portrait"), QStringLiteral("9:16"));
    outputFormatCombo_->addItem(QStringLiteral("1:1 Square"), QStringLiteral("1:1"));
    outputFormatCombo_->addItem(QStringLiteral("4:3 Classic"), QStringLiteral("4:3"));
    outputFormatCombo_->addItem(QStringLiteral("21:9 Ultrawide"), QStringLiteral("21:9"));
    outputFormatCombo_->addItem(QStringLiteral("Custom"), QStringLiteral("custom"));
    outputRow->addWidget(outputFormatCombo_);
    auto makeSizeSpin = [this](const QString& tip) {
        auto* spin = new QSpinBox(this);
        spin->setRange(16, 4096);
        spin->setSingleStep(2);
        spin->setFixedWidth(84);
        spin->setKeyboardTracking(false);
        spin->setToolTip(tip);
        return spin;
    };
    outputWidthSpin_ = makeSizeSpin(QStringLiteral("Output width (16..4096 px)"));
    outputHeightSpin_ = makeSizeSpin(QStringLiteral("Output height (16..4096 px)"));
    outputRow->addWidget(outputWidthSpin_);
    auto* times = new QLabel(QStringLiteral("\u00d7"), this);
    ui::applyStoredStyle(times, QStringLiteral("color:#8E8E93;font-size:11px;"));
    outputRow->addWidget(times);
    outputRow->addWidget(outputHeightSpin_);
    auto* outputPx = new QLabel(QStringLiteral("px"), this);
    ui::applyStoredStyle(outputPx, QStringLiteral("color:#8E8E93;font-size:10px;"));
    outputRow->addWidget(outputPx);
    outputRow->addStretch(1);
    root->addLayout(outputRow);
    connect(outputFormatCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (!syncingOutput_) onOutputFormatChanged(index);
            });
    connect(outputResolutionCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (!syncingOutput_) onOutputResolutionChanged(index);
            });
    connect(outputWidthSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
        if (!syncingOutput_) onOutputSizeChanged();
    });
    connect(outputHeightSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) {
        if (!syncingOutput_) onOutputSizeChanged();
    });
    syncOutputControls(1280, 720, QString());

    auto* body = new QHBoxLayout();
    body->setSpacing(8);
    canvas_ = new NodeCanvas(graph, this);
    connect(snapButton, &QPushButton::toggled, this, [this](bool on) {
        if (canvas_) canvas_->setSnapToGrid(on);
    });
    connect(orthoButton, &QPushButton::toggled, this, [this](bool on) {
        if (canvas_) canvas_->setOrthogonalCables(on);
    });
    body->addWidget(canvas_, 1);
    resetHistory();
    if (qEnvironmentVariableIsSet("RONA_NODES_FRAME")) {
        QTimer::singleShot(400, canvas_, [this] { canvas_->frameAllNodes(); });
    }
    if (qEnvironmentVariableIsSet("RONA_NODES_ANIM")) {
        QTimer::singleShot(700, this, [this] {
            if (!canvas_) return;
            for (const core::NodeGraphNode& node : canvas_->activeGraph().nodes) {
                if (node.type == "animation_transform") {
                    openNodeAnimation(node.id);
                    break;
                }
            }
        });
    }
    // Test hooks: open the interactive camera/light editor on the first matching node.
    if (qEnvironmentVariableIsSet("RONA_NODES_CAMERA_EDITOR")) {
        QTimer::singleShot(700, this, [this] {
            if (!canvas_) return;
            for (const core::NodeGraphNode& node : canvas_->activeGraph().nodes) {
                if (node.type == "camera3d") {
                    openCamera3DEditor(node.id);
                    break;
                }
            }
        });
    }
    if (qEnvironmentVariableIsSet("RONA_NODES_LIGHT_EDITOR")) {
        QTimer::singleShot(700, this, [this] {
            if (!canvas_) return;
            for (const core::NodeGraphNode& node : canvas_->activeGraph().nodes) {
                if (node.type == "light3d") {
                    openLight3DEditor(node.id);
                    break;
                }
            }
        });
    }

    // Test hook: open the search palette with a query already typed in, so filtering
    // can be checked without clicking. RONA_NODES_PALETTE="blu".
    if (const QByteArray seed = qgetenv("RONA_NODES_PALETTE"); !seed.isEmpty()) {
        QTimer::singleShot(700, this, [this, seed] {
            openPalette(QPointF(canvas_->width() * 0.5, canvas_->height() * 0.5),
                        QString::fromUtf8(seed));
        });
    }

    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("nodeSide"));
    side->setFixedWidth(270);
    auto* sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    nodeTitle_ = new QLabel(QStringLiteral("Select a node"), side);
    ui::applyStoredStyle(nodeTitle_, 
        QStringLiteral("color:#D8D8D8;font-size:12px;font-weight:600;"));
    sideLayout->addWidget(nodeTitle_);
    paramForm_ = new QFormLayout();
    paramForm_->setLabelAlignment(Qt::AlignLeft);
    paramForm_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    sideLayout->addLayout(paramForm_);
    sideLayout->addStretch();
    body->addWidget(side);
    root->addLayout(body, 1);

    canvas_->setOnChanged([this] {
        recordHistory();
        if (onChanged_) onChanged_(canvas_->rootGraph());
    });
    canvas_->setOnEditGroup([this](bool begin) {
        if (begin) beginHistoryGroup();
        else endHistoryGroup();
    });
    canvas_->setOnSelection([this] { refreshNodePanel(); });
    canvas_->setOnAddNode(
        [this](const QString& type, const QPointF& pos) { addNodeAt(type, pos); });
    canvas_->setOnOpenPalette([this](const QPointF& pos) { openPalette(pos, QString()); });
    canvas_->setOnOpen3DEditor([this](const std::string& type, uint32_t nodeId) {
        if (type == "camera3d")
            openCamera3DEditor(nodeId);
        else if (type == "light3d")
            openLight3DEditor(nodeId);
    });

    // Tab as a window shortcut: Qt routes plain Tab to focus navigation before the
    // canvas ever sees the key, so the palette opener has to live at shortcut level.
    auto* tabShortcut = new QShortcut(QKeySequence(Qt::Key_Tab), this);
    tabShortcut->setContext(Qt::WindowShortcut);
    connect(tabShortcut, &QShortcut::activated, this,
            [this] { openPalette(canvas_->lastMouseGraph(), QString()); });

    // History shortcuts live on the dialog window: the main window's Undo/Redo only
    // sees keys while the main window itself is focused. A focused text field keeps
    // Ctrl+Z for its own text editing.
    auto textFieldHasFocus = [] {
        QWidget* focus = QApplication::focusWidget();
        return qobject_cast<QLineEdit*>(focus) != nullptr ||
               qobject_cast<QAbstractSpinBox*>(focus) != nullptr;
    };
    auto* undoShortcut = new QShortcut(QKeySequence::Undo, this);
    undoShortcut->setContext(Qt::WindowShortcut);
    connect(undoShortcut, &QShortcut::activated, this, [this, textFieldHasFocus] {
        if (!textFieldHasFocus()) undo();
    });
    auto* redoShortcut = new QShortcut(QKeySequence::Redo, this);
    redoShortcut->setContext(Qt::WindowShortcut);
    connect(redoShortcut, &QShortcut::activated, this, [this, textFieldHasFocus] {
        if (!textFieldHasFocus()) redo();
    });
    auto* copyShortcut = new QShortcut(QKeySequence::Copy, this);
    copyShortcut->setContext(Qt::WindowShortcut);
    connect(copyShortcut, &QShortcut::activated, this, [this, textFieldHasFocus] {
        if (!textFieldHasFocus() && canvas_) canvas_->copySelectedNodes();
    });
    auto* cutShortcut = new QShortcut(QKeySequence::Cut, this);
    cutShortcut->setContext(Qt::WindowShortcut);
    connect(cutShortcut, &QShortcut::activated, this, [this, textFieldHasFocus] {
        if (!textFieldHasFocus() && canvas_) canvas_->cutSelectedNodes();
    });
    auto* pasteShortcut = new QShortcut(QKeySequence::Paste, this);
    pasteShortcut->setContext(Qt::WindowShortcut);
    connect(pasteShortcut, &QShortcut::activated, this, [this, textFieldHasFocus] {
        if (!textFieldHasFocus() && canvas_) canvas_->pasteClipboardNodes();
    });
    auto* duplicateShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+D")), this);
    duplicateShortcut->setContext(Qt::WindowShortcut);
    connect(duplicateShortcut, &QShortcut::activated, this, [this, textFieldHasFocus] {
        if (!textFieldHasFocus() && canvas_) canvas_->duplicateSelectedNodes();
    });
    if (!canvas_->activeGraph().nodes.empty())
        canvas_->selectNode(canvas_->activeGraph().nodes.front().id);
    else
        refreshNodePanel();

    // Test hook: drive one parameter control, so live editing can be checked without
    // clicking. RONA_NODES_EDIT="nodeId:key=value".
    if (const QByteArray script = qgetenv("RONA_NODES_EDIT"); !script.isEmpty()) {
        QTimer::singleShot(2500, this, [this, script] {
            const QString spec = QString::fromUtf8(script);
            const int colon = spec.indexOf(QLatin1Char(':'));
            const int equals = spec.indexOf(QLatin1Char('='), colon + 1);
            if (colon <= 0 || equals <= colon) return;
            const uint32_t id = spec.left(colon).toUInt();
            const QString key = spec.mid(colon + 1, equals - colon - 1);
            const QString value = spec.mid(equals + 1);
            canvas_->selectNode(id);
            const QString name = QStringLiteral("param_%1").arg(key);
            ParamSlider* slider = nullptr;
            for (QWidget* candidate : findChildren<QWidget*>(name)) {
                if (auto* typed = dynamic_cast<ParamSlider*>(candidate)) {
                    slider = typed;
                    break;
                }
            }
            if (slider) {
                bool ok = false;
                const double number = value.toDouble(&ok);
                if (ok) slider->setValue(number);
            } else if (auto* spin = findChild<QDoubleSpinBox*>(name)) {
                bool ok = false;
                const double number = value.toDouble(&ok);
                if (ok) spin->setValue(number);
            } else if (auto* combo = findChild<QComboBox*>(name)) {
                combo->setCurrentText(value);
            } else if (auto* check = findChild<QCheckBox*>(name)) {
                check->setChecked(value != QStringLiteral("0") &&
                                  value.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0);
            } else if (auto* edit = findChild<QLineEdit*>(name)) {
                edit->setText(value);
                QMetaObject::invokeMethod(edit, "editingFinished");
            } else if (core::NodeGraphNode* node = canvas_->activeGraph().findNode(id)) {
                node->params[key.toStdString()] = value.toStdString();
                refreshNodePanel();
                canvas_->notify();
            }
        });
    }

    // Test hook: import a MIDI file into the first MIDI Clip node without the file dialog.
    if (const QByteArray midi = qgetenv("RONA_NODES_IMPORT_MIDI"); !midi.isEmpty()) {
        QTimer::singleShot(1500, this, [this, midi] {
            for (const core::NodeGraphNode& node : canvas_->activeGraph().nodes) {
                if (node.type != "midi_clip") continue;
                canvas_->selectNode(node.id);
                applyMidiFile(node.id, QString::fromUtf8(midi));
                break;
            }
        });
    }

    // Test hook: run a mixed history session without driving the UI. Six adds, one
    // move, twenty ticks of one slider drag and one delete must undo back to the start
    // and redo forward, with no duplicate ids. RONA_NODES_HISTORY=1
    if (qEnvironmentVariableIsSet("RONA_NODES_HISTORY")) {
        QTimer::singleShot(1200, this, [this] {
            const core::NodeGraph start = canvas_->activeGraph();
            std::vector<std::string> types;
            for (const core::NodeTypeSpec& spec : core::nodeTypeSpecs())
                if (spec.category == core::NodeCategory::VisualSource ||
                    spec.category == core::NodeCategory::VisualEffect)
                    types.push_back(spec.type);
            if (types.empty()) {
                std::fprintf(stderr, "rona-nodes history FAIL no visual node types\n");
                return;
            }
            uint32_t movedId = 0;
            for (int i = 0; i < 6; ++i) {
                addNodeAt(QString::fromStdString(types[static_cast<size_t>(i) % types.size()]),
                          QPointF(50.0 + i * 40.0, 60.0 + i * 30.0));
                if (i == 0 && !canvas_->activeGraph().nodes.empty())
                    movedId = canvas_->activeGraph().nodes.back().id;
            }
            if (core::NodeGraphNode* moved = canvas_->activeGraph().findNode(movedId)) {
                moved->x += 75.0f;
                moved->y += 40.0f;
            }
            canvas_->notify();

            // One slider drag = twenty value ticks = one entry.
            uint32_t targetId = 0;
            std::string floatKey;
            for (const core::NodeGraphNode& node : canvas_->activeGraph().nodes) {
                const core::NodeTypeSpec* spec = core::findNodeType(node.type);
                if (!spec) continue;
                for (const core::NodeParamSpec& param : spec->params) {
                    if (param.type != core::NodeParamSpec::Type::Float) continue;
                    targetId = node.id;
                    floatKey = param.key;
                    break;
                }
                if (!floatKey.empty()) break;
            }
            const size_t beforeGroup = undoStack_.size();
            if (!floatKey.empty()) {
                beginHistoryGroup();
                for (int i = 0; i < 20; ++i) {
                    if (core::NodeGraphNode* node = canvas_->activeGraph().findNode(targetId))
                        node->params[floatKey] = 0.05 * i;
                    canvas_->notify();
                }
                endHistoryGroup();
            }
            const bool grouped =
                !floatKey.empty() && undoStack_.size() == beforeGroup + 1;

            if (!canvas_->activeGraph().nodes.empty()) {
                canvas_->selectNode(canvas_->activeGraph().nodes.back().id);
                canvas_->deleteSelectedNodes();
            }
            const core::NodeGraph finish = canvas_->activeGraph();
            const size_t total = undoStack_.size();

            std::unordered_set<uint32_t> ids;
            bool unique = true;
            for (const core::NodeGraphNode& node : finish.nodes) {
                if (node.id == 0 || !ids.insert(node.id).second) unique = false;
            }

            size_t steps = 0;
            while (!undoStack_.empty()) {
                undo();
                ++steps;
            }
            const bool undone = sameContent(canvas_->activeGraph(), start);
            size_t redone = 0;
            while (!redoStack_.empty()) {
                redo();
                ++redone;
            }
            const bool forward = sameContent(canvas_->activeGraph(), finish);

            // A fresh edit after an undo must discard the redo branch.
            undo();
            if (!canvas_->activeGraph().nodes.empty()) {
                canvas_->activeGraph().nodes.front().x += 3.0f;
                canvas_->notify();
            }
            const bool redoCleared = redoStack_.empty();

            const size_t expected = 6 + 1 + (grouped ? 1 : 0) + 1;
            const bool ok = grouped && undone && forward && unique && redoCleared &&
                            total == expected && steps == total;
            std::fprintf(stderr,
                         "rona-nodes history %s entries=%zu expected=%zu steps=%zu "
                         "redone=%zu grouped=%d undone=%d forward=%d unique=%d "
                         "redo_cleared=%d\n",
                         ok ? "ok" : "FAIL", total, expected, steps, redone, grouped,
                         undone, forward, unique, redoCleared);
        });
    }

    // Test hook: verify P0-3 Copy / Cut / Paste / Duplicate with internal cables and
    // exposed parameters. RONA_NODES_CLIPBOARD=1
    if (qEnvironmentVariableIsSet("RONA_NODES_CLIPBOARD")) {
        QTimer::singleShot(1200, this, [this] {
            addNodeAt(QStringLiteral("solid"), QPointF(100.0, 100.0));
            const uint32_t id1 = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("gradient"), QPointF(260.0, 100.0));
            const uint32_t id2 = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("blend"), QPointF(420.0, 100.0));
            const uint32_t id3 = canvas_->activeGraph().nodes.back().id;

            canvas_->activeGraph().cables.push_back(core::NodeGraphCable{id1, "out", id3, "a"});
            canvas_->activeGraph().cables.push_back(core::NodeGraphCable{id2, "out", id3, "b"});
            canvas_->activeGraph().setExposed(id3, "opacity", true);
            canvas_->notify();

            const size_t baseNodes = canvas_->activeGraph().nodes.size();
            const size_t baseCables = canvas_->activeGraph().cables.size();
            const size_t baseExposed = canvas_->activeGraph().exposed.size();

            canvas_->setSelection({id1, id2, id3});
            canvas_->copySelectedNodes();
            canvas_->pasteClipboardNodes();

            const size_t afterPasteNodes = canvas_->activeGraph().nodes.size();
            const size_t afterPasteCables = canvas_->activeGraph().cables.size();
            const size_t afterPasteExposed = canvas_->activeGraph().exposed.size();
            const auto pastedSel = canvas_->selection();

            // Cut the pasted 3-node subgraph, then paste it back.
            canvas_->cutSelectedNodes();
            const size_t afterCutNodes = canvas_->activeGraph().nodes.size();
            const size_t afterCutCables = canvas_->activeGraph().cables.size();
            const size_t afterCutExposed = canvas_->activeGraph().exposed.size();
            canvas_->pasteClipboardNodes();

            core::CompiledGraph compiled;
            std::string compileErr;
            const bool compiledOk =
                core::compileNodeGraph(canvas_->activeGraph(), compiled, &compileErr);

            const bool ok = (afterPasteNodes == baseNodes + 3) &&
                            (afterPasteCables == baseCables + 2) &&
                            (afterPasteExposed == baseExposed + 1) &&
                            (pastedSel.size() == 3) &&
                            (afterCutNodes == baseNodes) &&
                            (afterCutCables == baseCables) &&
                            (afterCutExposed == baseExposed) &&
                            compiledOk;
            std::fprintf(stderr,
                         "rona-nodes clipboard %s nodes=%zu->%zu cut=%zu cables=%zu->%zu "
                         "exposed=%zu->%zu compiled=%d\n",
                         ok ? "ok" : "FAIL", baseNodes, afterPasteNodes, afterCutNodes,
                         baseCables, afterPasteCables, baseExposed, afterPasteExposed,
                         compiledOk ? 1 : 0);
        });
    }

    // Test hook: verify P0-4 Snap, Align & Distribute, and Arrow-Key Nudge (1 px / Shift 10 px).
    // RONA_NODES_ALIGN=1
    if (qEnvironmentVariableIsSet("RONA_NODES_ALIGN")) {
        QTimer::singleShot(1200, this, [this] {
            std::unordered_set<uint32_t> fiveIds;
            const float rawX[5] = {80.0f, 220.0f, 340.0f, 510.0f, 680.0f};
            const float rawY[5] = {60.0f, 145.0f, 92.0f, 210.0f, 128.0f};
            for (int i = 0; i < 5; ++i) {
                addNodeAt(QStringLiteral("solid"), QPointF(rawX[i], rawY[i]));
                fiveIds.insert(canvas_->activeGraph().nodes.back().id);
            }
            canvas_->setSelection(fiveIds);
            canvas_->alignSelection(NodeCanvas::AlignMode::Top);
            bool topAligned = true;
            for (uint32_t id : fiveIds) {
                const core::NodeGraphNode* n = canvas_->activeGraph().findNode(id);
                if (!n || std::fabs(n->y - 60.0f) > 0.01f) topAligned = false;
            }
            canvas_->alignSelection(NodeCanvas::AlignMode::DistributeH);
            std::vector<float> xs;
            for (uint32_t id : fiveIds) {
                if (const core::NodeGraphNode* n = canvas_->activeGraph().findNode(id))
                    xs.push_back(n->x);
            }
            std::sort(xs.begin(), xs.end());
            bool distributed = (xs.size() == 5);
            for (int i = 0; i < 5 && distributed; ++i) {
                if (std::fabs(xs[static_cast<size_t>(i)] - (80.0f + i * 150.0f)) > 1.0f)
                    distributed = false;
            }
            canvas_->nudgeSelection(1.0f, 0.0f);
            canvas_->nudgeSelection(0.0f, 10.0f);
            bool nudged = true;
            for (uint32_t id : fiveIds) {
                const core::NodeGraphNode* n = canvas_->activeGraph().findNode(id);
                if (!n || std::fabs(n->y - 70.0f) > 0.01f) nudged = false;
            }
            const bool ok = topAligned && distributed && nudged;
            std::fprintf(stderr,
                         "rona-nodes align %s top=%d dist=%d nudge=%d\n",
                         ok ? "ok" : "FAIL", topAligned ? 1 : 0, distributed ? 1 : 0,
                         nudged ? 1 : 0);
        });
    }

    // Test hook: verify P0-5 Node status badges (missing image path, cycle detection) and
    // throttled per-node preview thumbnails. RONA_NODES_STATUS=1
    if (qEnvironmentVariableIsSet("RONA_NODES_STATUS")) {
        QTimer::singleShot(1200, this, [this] {
            addNodeAt(QStringLiteral("image"), QPointF(120.0, 220.0));
            const uint32_t imgId = canvas_->activeGraph().nodes.back().id;
            const QString imgErr = canvas_->nodeError(imgId);
            const bool emptyBadge = !imgErr.isEmpty();

            if (core::NodeGraphNode* imgNode = canvas_->activeGraph().findNode(imgId)) {
                imgNode->data["path"] = "C:/nonexistent_rona_image_12345.png";
                canvas_->notify();
            }
            const bool missingBadge =
                canvas_->nodeError(imgId).contains(QStringLiteral("Missing image"));

            // Point at the real bundled icon so the error clears.
            if (core::NodeGraphNode* imgNode = canvas_->activeGraph().findNode(imgId)) {
                imgNode->data["path"] =
                    (QApplication::applicationDirPath() + QStringLiteral("/resources/branding/icon.png"))
                        .toStdString();
                canvas_->notify();
            }
            const bool clearedBadge = canvas_->nodeError(imgId).isEmpty();

            canvas_->refreshPreviewsNow();
            const int previews = canvas_->previewCount();
            const bool ok = emptyBadge && missingBadge && clearedBadge && previews > 0;
            std::fprintf(stderr,
                         "rona-nodes status %s empty_badge=%d missing_badge=%d cleared=%d "
                         "previews=%d\n",
                         ok ? "ok" : "FAIL", emptyBadge ? 1 : 0, missingBadge ? 1 : 0,
                         clearedBadge ? 1 : 0, previews);
        });
    }

    // Test hook: verify canvas display/performance options can be toggled, persist through
    // QSettings, and paint without errors. RONA_NODES_OPTIONS=1
    if (qEnvironmentVariableIsSet("RONA_NODES_OPTIONS")) {
        QTimer::singleShot(1500, this, [this] {
            if (!canvas_) return;
            const bool savedHide = canvas_->hideCablesWhileDragging();
            const bool savedPreviews = canvas_->livePreviewsEnabled();
            const bool savedAnim = canvas_->cardAnimationsEnabled();
            const bool savedLabels = canvas_->labelsOnlyOnHover();
            const bool savedGrid = canvas_->showGrid();
            const bool savedCompact = canvas_->compactCards();

            canvas_->setHideCablesWhileDragging(false);
            const bool hideOff = !canvas_->hideCablesWhileDragging();
            canvas_->setLivePreviewsEnabled(false);
            const bool previewsOff = !canvas_->livePreviewsEnabled();
            canvas_->setCardAnimationsEnabled(false);
            const bool animOff = !canvas_->cardAnimationsEnabled();
            canvas_->setLabelsOnlyOnHover(true);
            const bool labelsOn = canvas_->labelsOnlyOnHover();
            canvas_->setShowGrid(false);
            const bool gridOff = !canvas_->showGrid();
            canvas_->setCompactCards(true);
            const bool compactOn = canvas_->compactCards();

            QImage scratch(std::max(1, canvas_->width()), std::max(1, canvas_->height()),
                           QImage::Format_ARGB32_Premultiplied);
            {
                QPainter p(&scratch);
                canvas_->paintWith(p);
            }

            canvas_->setHideCablesWhileDragging(savedHide);
            canvas_->setLivePreviewsEnabled(savedPreviews);
            canvas_->setCardAnimationsEnabled(savedAnim);
            canvas_->setLabelsOnlyOnHover(savedLabels);
            canvas_->setShowGrid(savedGrid);
            canvas_->setCompactCards(savedCompact);

            const bool restored =
                canvas_->hideCablesWhileDragging() == savedHide &&
                canvas_->livePreviewsEnabled() == savedPreviews &&
                canvas_->cardAnimationsEnabled() == savedAnim &&
                canvas_->labelsOnlyOnHover() == savedLabels &&
                canvas_->showGrid() == savedGrid && canvas_->compactCards() == savedCompact;
            const bool ok = hideOff && previewsOff && animOff && labelsOn && gridOff &&
                            compactOn && restored;
            std::fprintf(stderr,
                         "rona-nodes options %s hide=%d previews=%d anim=%d labels=%d grid=%d "
                         "compact=%d restored=%d\n",
                         ok ? "ok" : "FAIL", hideOff ? 1 : 0, previewsOff ? 1 : 0,
                         animOff ? 1 : 0, labelsOn ? 1 : 0, gridOff ? 1 : 0,
                         compactOn ? 1 : 0, restored ? 1 : 0);
        });
    }

    // Test hook: verify P0-6 cable polish (Bezier vs Orthogonal toggle and 50-node pan
    // paint throughput). RONA_NODES_CABLES=1
    if (qEnvironmentVariableIsSet("RONA_NODES_CABLES")) {
        QTimer::singleShot(1200, this, [this] {
            uint32_t prevId = 0;
            for (int i = 0; i < 48; ++i) {
                const int col = i % 8;
                const int row = i / 8;
                addNodeAt(QStringLiteral("transform"),
                          QPointF(60.0 + col * 210.0, 60.0 + row * 120.0));
                const uint32_t curId = canvas_->activeGraph().nodes.back().id;
                if (prevId != 0) {
                    canvas_->activeGraph().cables.push_back(
                        core::NodeGraphCable{prevId, "out", curId, "in"});
                }
                prevId = curId;
            }
            canvas_->notify();
            canvas_->setOrthogonalCables(true);
            const bool orthoOn = canvas_->orthogonalCables();
            QImage scratch(canvas_->width(), canvas_->height(),
                           QImage::Format_ARGB32_Premultiplied);
            const auto t0 = std::chrono::steady_clock::now();
            for (int f = 0; f < 30; ++f) {
                QPainter p(&scratch);
                canvas_->paintWith(p);
            }
            const auto t1 = std::chrono::steady_clock::now();
            canvas_->setOrthogonalCables(false);
            for (int f = 0; f < 30; ++f) {
                QPainter p(&scratch);
                canvas_->paintWith(p);
            }
            const auto t2 = std::chrono::steady_clock::now();
            const double msOrtho =
                std::chrono::duration<double, std::milli>(t1 - t0).count() / 30.0;
            const double msBezier =
                std::chrono::duration<double, std::milli>(t2 - t1).count() / 30.0;
            const bool ok =
                orthoOn && canvas_->activeGraph().nodes.size() >= 50 && msOrtho < 16.6 && msBezier < 16.6;
            std::fprintf(stderr,
                         "rona-nodes cables %s nodes=%zu cables=%zu ortho_ms=%.2f bezier_ms=%.2f\n",
                         ok ? "ok" : "FAIL", canvas_->activeGraph().nodes.size(),
                         canvas_->activeGraph().cables.size(), msOrtho, msBezier);
        });
    }

    // Test hook: verify P0-7 Group Frame (wrapping selection + moving contained nodes) and
    // collapsing node body while keeping parameters intact. RONA_NODES_FRAME_GROUP=1
    if (qEnvironmentVariableIsSet("RONA_NODES_FRAME_GROUP")) {
        QTimer::singleShot(1200, this, [this] {
            addNodeAt(QStringLiteral("solid"), QPointF(200.0, 200.0));
            const uint32_t idA = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("gradient"), QPointF(380.0, 220.0));
            const uint32_t idB = canvas_->activeGraph().nodes.back().id;

            canvas_->setSelection({idA, idB});
            canvas_->groupSelectedInFrame();
            const uint32_t frameId = canvas_->selectedId();
            const core::NodeGraphNode* frameNode = canvas_->activeGraph().findNode(frameId);
            const bool frameCreated = (frameNode && frameNode->type == "frame");

            // Nudging the selected frame must move contained nodes idA and idB with it.
            canvas_->nudgeSelection(30.0f, 15.0f);
            const core::NodeGraphNode* nodeA = canvas_->activeGraph().findNode(idA);
            const core::NodeGraphNode* nodeB = canvas_->activeGraph().findNode(idB);
            const bool childrenMoved =
                nodeA && nodeB && std::fabs(nodeA->x - 230.0f) < 0.1f &&
                std::fabs(nodeA->y - 215.0f) < 0.1f && std::fabs(nodeB->x - 410.0f) < 0.1f &&
                std::fabs(nodeB->y - 235.0f) < 0.1f;

            // Collapsing a node hides its body visually without removing its parameters.
            if (core::NodeGraphNode* mutA = canvas_->activeGraph().findNode(idA)) {
                if (!mutA->data.is_object()) mutA->data = core::json::object();
                mutA->data["collapsed"] = true;
                canvas_->notify();
            }
            const core::NodeGraphNode* checkA = canvas_->activeGraph().findNode(idA);
            const bool collapsedPreserved =
                checkA && checkA->data.value("collapsed", false) &&
                checkA->params.contains("color");

            const bool ok = frameCreated && childrenMoved && collapsedPreserved;
            std::fprintf(stderr,
                         "rona-nodes frame_group %s frame=%d moved=%d collapsed=%d\n",
                         ok ? "ok" : "FAIL", frameCreated ? 1 : 0, childrenMoved ? 1 : 0,
                         collapsedPreserved ? 1 : 0);
        });
    }

    // Test hook: verify P1-9 in-graph Float parameter port modulation (LFO -> Shape.size
    // and Transform.rotation). RONA_NODES_PARAM_PORTS=1
    if (qEnvironmentVariableIsSet("RONA_NODES_PARAM_PORTS")) {
        QTimer::singleShot(1200, this, [this] {
            canvas_->setGraph(core::NodeGraph::createDefault());
            addNodeAt(QStringLiteral("lfo"), QPointF(100.0, 140.0));
            const uint32_t lfoId = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("shape"), QPointF(300.0, 140.0));
            const uint32_t shapeId = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("transform"), QPointF(500.0, 140.0));
            const uint32_t xformId = canvas_->activeGraph().nodes.back().id;

            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{lfoId, "out", shapeId, "size"});
            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{lfoId, "out", xformId, "rotation"});
            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{shapeId, "out", xformId, "in"});
            canvas_->notify();

            core::CompiledGraph compiled;
            std::string err;
            const bool compiledOk =
                core::compileNodeGraph(canvas_->activeGraph(), compiled, &err);
            const bool nonStatic = !core::nodeGraphIsStatic(canvas_->activeGraph());
            canvas_->refreshPreviewsNow();
            const int previews = canvas_->previewCount();
            const bool ok = compiledOk && nonStatic && previews >= 3;
            std::fprintf(stderr,
                         "rona-nodes param_ports %s compiled=%d non_static=%d previews=%d\n",
                         ok ? "ok" : "FAIL", compiledOk ? 1 : 0, nonStatic ? 1 : 0, previews);
        });
    }

    // Test hook: verify Multi-Mode MIDI Sequencer node creation, mode switching (Drum ->
    // Bassline -> Melody -> Experimental), and wiring midi + mod + audio outputs.
    // RONA_NODES_SEQUENCER=1
    if (qEnvironmentVariableIsSet("RONA_NODES_SEQUENCER")) {
        QTimer::singleShot(1200, this, [this] {
            canvas_->setGraph(core::NodeGraph::createDefault());
            addNodeAt(QStringLiteral("sequencer"), QPointF(80.0, 220.0));
            const uint32_t seqId = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("synth"), QPointF(420.0, 120.0));
            const uint32_t synthId = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("drum_synth"), QPointF(420.0, 300.0));
            const uint32_t drumId = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("audio_output"), QPointF(680.0, 180.0));
            const uint32_t audOutId = canvas_->activeGraph().nodes.back().id;
            addNodeAt(QStringLiteral("shape"), QPointF(680.0, 340.0));
            const uint32_t shapeId = canvas_->activeGraph().nodes.back().id;

            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{seqId, "midi", synthId, "in"});
            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{seqId, "midi", drumId, "in"});
            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{drumId, "out", audOutId, "in"});
            canvas_->activeGraph().cables.push_back(
                core::NodeGraphCable{drumId, "env", shapeId, "size"});
            canvas_->notify();

            // Cycle through all 4 modes with Lock Rhythm enabled
            bool modesOk = true;
            for (const char* m : {"drum", "bassline", "melody", "experimental"}) {
                if (core::NodeGraphNode* seq = canvas_->activeGraph().findNode(seqId)) {
                    seq->params["lock_rhythm"] = true;
                    seq->params["mode"] = m;
                    seq->params["scale"] = "pelog";
                }
                canvas_->selectNode(seqId);
                refreshNodePanel();
                canvas_->notify();
            }

            core::CompiledGraph compiled;
            std::string err;
            const bool compiledOk =
                core::compileNodeGraph(canvas_->activeGraph(), compiled, &err);
            canvas_->refreshPreviewsNow();
            const int previews = canvas_->previewCount();
            const bool ok = compiledOk && modesOk && previews >= 3;
            std::fprintf(stderr,
                         "rona-nodes sequencer %s compiled=%d modes=%d previews=%d\n",
                         ok ? "ok" : "FAIL", compiledOk ? 1 : 0, modesOk ? 1 : 0, previews);
        });
    }
}

void NodeEditorWindow::openCamera3DEditor(uint32_t nodeId) {
    if (!canvas_) return;
    if (camera3dEditor_) camera3dEditor_->close();
    Scene3DEditorDialog::Callbacks cb;
    cb.readParams = [this](uint32_t id) -> core::json {
        if (!canvas_) return core::json::object();
        if (const core::NodeGraphNode* node = canvas_->activeGraph().findNode(id))
            return node->params;
        return core::json::object();
    };
    cb.writeParams = [this](uint32_t id, const core::json& params) {
        if (!canvas_) return;
        if (core::NodeGraphNode* node = canvas_->activeGraph().findNode(id)) {
            node->params = params;
            canvas_->notify();
        }
    };
    cb.editGroup = [this](bool begin) {
        if (begin) beginHistoryGroup();
        else endHistoryGroup();
    };
    cb.renderScene = [this](uint32_t id, int w, int h, double time,
                            render::Preview3DScene& scene) -> QImage {
        if (!canvas_) return QImage();
        const core::NodeGraph graph = canvas_->rootGraph();
        core::CompiledGraph compiled;
        std::string error;
        if (!core::compileNodeGraph(graph, compiled, &error)) return QImage();
        uint32_t preferred = 0;
        for (const core::NodeGraphCable& cable : graph.cables) {
            if (cable.from != id) continue;
            const core::NodeGraphNode* target = graph.findNode(cable.to);
            if (target && target->type == "render3d") {
                preferred = target->id;
                break;
            }
        }
        QImage image;
        scene = render::Preview3DScene{};
        if (!render::renderScene3DPreview(compiled, ++scenePreviewVersion_, time, time * 2.0,
                                          w, h, preferred, image, scene))
            return QImage();
        return image;
    };
    auto* dialog = new Scene3DEditorDialog(Scene3DEditorDialog::Mode::Camera, nodeId,
                                           std::move(cb), this);
    camera3dEditor_ = dialog;
    connect(dialog, &QDialog::finished, this, [this] { refreshNodePanel(); });
    dialog->show();
}

void NodeEditorWindow::openLight3DEditor(uint32_t nodeId) {
    if (!canvas_) return;
    if (light3dEditor_) light3dEditor_->close();
    Scene3DEditorDialog::Callbacks cb;
    cb.readParams = [this](uint32_t id) -> core::json {
        if (!canvas_) return core::json::object();
        if (const core::NodeGraphNode* node = canvas_->activeGraph().findNode(id))
            return node->params;
        return core::json::object();
    };
    cb.writeParams = [this](uint32_t id, const core::json& params) {
        if (!canvas_) return;
        if (core::NodeGraphNode* node = canvas_->activeGraph().findNode(id)) {
            node->params = params;
            canvas_->notify();
        }
    };
    cb.editGroup = [this](bool begin) {
        if (begin) beginHistoryGroup();
        else endHistoryGroup();
    };
    cb.listNodes = [this]() {
        return canvas_ ? listLightNodesInGraph(canvas_->rootGraph())
                       : std::vector<std::pair<uint32_t, std::string>>{};
    };
    cb.renderScene = [this](uint32_t editingNodeId, int w, int h, double time,
                            render::Preview3DScene& scene) -> QImage {
        if (!canvas_) return QImage();
        core::NodeGraph graph = canvas_->rootGraph();
        const core::NodeGraphNode* lightNode = graph.findNode(editingNodeId);
        applyLightPreviewCamera(
            graph, editingNodeId, lightNode ? lightNode->params : core::json::object());
        core::CompiledGraph compiled;
        std::string error;
        if (!core::compileNodeGraph(graph, compiled, &error)) return QImage();
        uint32_t preferred = 0;
        for (const core::NodeGraphCable& cable : graph.cables) {
            if (cable.from != editingNodeId) continue;
            const core::NodeGraphNode* target = graph.findNode(cable.to);
            if (target && target->type == "render3d") {
                preferred = target->id;
                break;
            }
        }
        QImage image;
        scene = render::Preview3DScene{};
        if (!render::renderScene3DPreview(compiled, ++scenePreviewVersion_, time, time * 2.0,
                                          w, h, preferred, image, scene))
            return QImage();
        return image;
    };
    auto* dialog = new Scene3DEditorDialog(Scene3DEditorDialog::Mode::Light, nodeId,
                                           std::move(cb), this);
    light3dEditor_ = dialog;
    connect(dialog, &QDialog::finished, this, [this] { refreshNodePanel(); });
    dialog->show();
}

void NodeEditorWindow::setOnChanged(ChangeCallback callback) {
    onChanged_ = std::move(callback);
}

void NodeEditorWindow::setOnOutputChanged(OutputChangeCallback callback) {
    onOutputChanged_ = std::move(callback);
}

void NodeEditorWindow::setClipGraphMode(bool enabled) {
    clipGraphMode_ = enabled;
    if (canvas_) canvas_->setClipGraphMode(enabled);
    if (palette_) {
        palette_->setSpecFilter([this](const core::NodeTypeSpec& spec) {
            return !clipGraphMode_ || nodeAllowedInClipGraph(spec);
        });
    }
    if (typeCombo_) {
        for (int i = typeCombo_->count() - 1; i >= 0; --i) {
            const QString type = typeCombo_->itemData(i).toString();
            if (type.isEmpty()) continue;
            const core::NodeTypeSpec* spec = core::findNodeType(type.toStdString());
            if (enabled && spec && !nodeAllowedInClipGraph(*spec)) typeCombo_->removeItem(i);
        }
    }
}

void NodeEditorWindow::setOnEditAudio(AudioEditCallback callback) {
    onEditAudio_ = std::move(callback);
}

void NodeEditorWindow::setOnEditMidi(EditCallback callback) {
    onEditMidi_ = std::move(callback);
}

void NodeEditorWindow::setMediaPreviewProvider(MediaPreviewProvider provider) {
    mediaPreviewProvider_ = std::move(provider);
    if (canvas_) canvas_->setMediaPreviewProvider(mediaPreviewProvider_);
}

void NodeEditorWindow::setOutputConfig(int width, int height, const QString& format) {
    syncOutputControls(width, height, format);
}

void NodeEditorWindow::setCompositionSize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    compositionWidth_ = std::clamp(width, 16, 4096);
    compositionHeight_ = std::clamp(height, 16, 4096);
    if (!outputResolutionCombo_) return;
    const int curW = outputWidthSpin_->value();
    const int curH = outputHeightSpin_->value();
    const QSignalBlocker block(outputResolutionCombo_);
    const QString text = QStringLiteral("Composition \u2014 %1 \u00d7 %2")
                             .arg(compositionWidth_)
                             .arg(compositionHeight_);
    if (compositionPresetIndex_ >= 0 && compositionPresetIndex_ < outputResolutionCombo_->count()) {
        outputResolutionCombo_->setItemText(compositionPresetIndex_, text);
        outputResolutionCombo_->setItemData(
            compositionPresetIndex_, QPoint(compositionWidth_, compositionHeight_));
    } else {
        for (int i = 0; i < outputResolutionCombo_->count(); ++i) {
            if (outputResolutionCombo_->itemData(i).toPoint() ==
                QPoint(compositionWidth_, compositionHeight_)) {
                // Composition matches a built-in preset; keep that preset (no duplicate).
                compositionPresetIndex_ = i;
                syncOutputControls(curW, curH, QString());
                return;
            }
        }
        int customIndex = outputResolutionCombo_->count() - 1;
        for (int i = 0; i < outputResolutionCombo_->count(); ++i) {
            if (outputResolutionCombo_->itemData(i).toPoint() == QPoint(-1, -1)) {
                customIndex = i;
                break;
            }
        }
        outputResolutionCombo_->insertItem(
            customIndex, text, QPoint(compositionWidth_, compositionHeight_));
        compositionPresetIndex_ = customIndex;
    }
    syncOutputControls(curW, curH, QString());
}

QString NodeEditorWindow::outputFormatFromSize(int width, int height) const {
    if (width <= 0 || height <= 0) return QStringLiteral("custom");
    const double ratio = static_cast<double>(width) / static_cast<double>(height);
    auto near = [&](double target) {
        return std::fabs(ratio - target) / target < 0.012;
    };
    if (near(16.0 / 9.0)) return QStringLiteral("16:9");
    if (near(9.0 / 16.0)) return QStringLiteral("9:16");
    if (near(1.0)) return QStringLiteral("1:1");
    if (near(4.0 / 3.0)) return QStringLiteral("4:3");
    if (near(21.0 / 9.0)) return QStringLiteral("21:9");
    return QStringLiteral("custom");
}

void NodeEditorWindow::syncOutputControls(int width, int height, const QString& format) {
    (void)format;
    if (!outputWidthSpin_ || !outputHeightSpin_ || !outputFormatCombo_ ||
        !outputResolutionCombo_)
        return;
    width = std::clamp(width, 16, 4096);
    height = std::clamp(height, 16, 4096);
    syncingOutput_ = true;
    const QSignalBlocker b1(outputWidthSpin_);
    const QSignalBlocker b2(outputHeightSpin_);
    const QSignalBlocker b3(outputFormatCombo_);
    const QSignalBlocker b4(outputResolutionCombo_);
    outputWidthSpin_->setValue(width);
    outputHeightSpin_->setValue(height);

    int resolutionIndex = outputResolutionCombo_->count() - 1;
    int customIndex = -1;
    for (int i = 0; i < outputResolutionCombo_->count(); ++i) {
        const QPoint size = outputResolutionCombo_->itemData(i).toPoint();
        if (size == QPoint(-1, -1)) {
            customIndex = i;
            continue;
        }
        if (size.x() == width && size.y() == height) {
            resolutionIndex = i;
            break;
        }
    }
    if (customIndex < 0) customIndex = outputResolutionCombo_->count() - 1;
    if (resolutionIndex < 0 || resolutionIndex == customIndex) resolutionIndex = customIndex;
    outputResolutionCombo_->setCurrentIndex(resolutionIndex);

    const QString fmt = outputFormatFromSize(width, height);
    int formatIndex = outputFormatCombo_->count() - 1;
    for (int i = 0; i < outputFormatCombo_->count(); ++i) {
        if (outputFormatCombo_->itemData(i).toString() == fmt) {
            formatIndex = i;
            break;
        }
    }
    outputFormatCombo_->setCurrentIndex(formatIndex);
    syncingOutput_ = false;
}

void NodeEditorWindow::applyOutputControls() {
    if (!outputWidthSpin_ || !outputHeightSpin_) return;
    const int width = std::clamp(outputWidthSpin_->value(), 16, 4096);
    const int height = std::clamp(outputHeightSpin_->value(), 16, 4096);
    const QString format = outputFormatFromSize(width, height);
    if (onOutputChanged_) onOutputChanged_(width, height, format);
}

void NodeEditorWindow::onOutputFormatChanged(int index) {
    if (syncingOutput_ || index < 0 || !outputFormatCombo_ || !outputWidthSpin_ ||
        !outputHeightSpin_)
        return;
    const QString fmt = outputFormatCombo_->itemData(index).toString();
    if (fmt == QStringLiteral("custom") || !fmt.contains(QLatin1Char(':'))) return;
    const QStringList parts = fmt.split(QLatin1Char(':'));
    if (parts.size() != 2) return;
    bool okNum = false, okDen = false;
    const double num = parts[0].toDouble(&okNum);
    const double den = parts[1].toDouble(&okDen);
    if (!okNum || !okDen || num <= 0.0 || den <= 0.0) return;
    const double ratio = num / den;
    int width = outputWidthSpin_->value();
    int height = outputHeightSpin_->value();
    const double oldRatio = static_cast<double>(width) / std::max(1, height);
    if (oldRatio >= 1.0 && ratio < 1.0) std::swap(width, height);
    else if (oldRatio < 1.0 && ratio >= 1.0) std::swap(width, height);
    if (ratio >= 1.0) height = static_cast<int>(std::lround(width / ratio));
    else width = static_cast<int>(std::lround(height * ratio));
    auto evenClamp = [](int v) {
        v = std::clamp(v, 16, 4096);
        return std::max(16, v - (v & 1));
    };
    width = evenClamp(width);
    height = evenClamp(height);
    syncOutputControls(width, height, fmt);
    applyOutputControls();
}

void NodeEditorWindow::onOutputResolutionChanged(int index) {
    if (syncingOutput_ || index < 0 || !outputResolutionCombo_ || !outputWidthSpin_ ||
        !outputHeightSpin_)
        return;
    const QPoint size = outputResolutionCombo_->itemData(index).toPoint();
    if (size.x() < 0 || size.y() < 0) return; // "Custom": keep current fields
    syncOutputControls(size.x(), size.y(), QString());
    applyOutputControls();
}

void NodeEditorWindow::onOutputSizeChanged() {
    if (syncingOutput_ || !outputWidthSpin_ || !outputHeightSpin_) return;
    const int width = std::clamp(outputWidthSpin_->value(), 16, 4096);
    const int height = std::clamp(outputHeightSpin_->value(), 16, 4096);
    syncOutputControls(width, height, QString());
    applyOutputControls();
}

core::NodeGraph NodeEditorWindow::graph() const { return canvas_->rootGraph(); }

void NodeEditorWindow::setGraph(const core::NodeGraph& graph) {
    // External edits (Audio Clip panel trim/warp, Clip panel params) push the updated graph
    // here. Use applyGraphContent so the current pan/zoom and node selection survive; a
    // hard setGraph would clear the selection and hide the selected media.audio sliders
    // (making the Node Editor look like it ignored the panel edit).
    canvas_->applyGraphContent(graph);
    resetHistory();
    refreshNodePanel();
}

NodeEditorWindow::~NodeEditorWindow() {
    // The dialog installs an application-wide key filter; drop it before Qt tears the
    // object down so no stray key event reaches a half-destroyed window.
    if (qApp) qApp->removeEventFilter(this);
}

void NodeEditorWindow::closeEvent(QCloseEvent* event) {
    // Persist pan/zoom with the patch even when the user closes without touching a node.
    if (canvas_) canvas_->saveViewport();
    // Preview-only media decoders must stop when the editor closes; the live output source
    // keeps its shared feed reference alive independently.
    render::releaseNodeGraphPreviewFeeds();
    QDialog::closeEvent(event);
}

void NodeEditorWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl& url : event->mimeData()->urls()) {
            if (url.isLocalFile() && !url.toLocalFile().isEmpty()) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    QDialog::dragEnterEvent(event);
}

namespace {
struct MediaProbeInfo {
    bool hasAudio = false;
    bool hasVideo = false;
    double durationSeconds = 0.0;
};

MediaProbeInfo probeMediaFile(const QString& path) {
    MediaProbeInfo info;
#if defined(RONA_HAVE_FFMPEG)
    if (path.isEmpty()) return info;
    AVFormatContext* format = nullptr;
    if (avformat_open_input(&format, path.toUtf8().constData(), nullptr, nullptr) != 0)
        return info;
    if (avformat_find_stream_info(format, nullptr) >= 0) {
        info.hasAudio =
            av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
        info.hasVideo =
            av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) >= 0;
        if (format->duration != AV_NOPTS_VALUE && format->duration > 0)
            info.durationSeconds = static_cast<double>(format->duration) / AV_TIME_BASE;
    }
    avformat_close_input(&format);
#else
    (void)path;
#endif
    return info;
}

bool mediaFileHasAudioStream(const QString& path) {
    return probeMediaFile(path).hasAudio;
}
} // namespace

void NodeEditorWindow::dropEvent(QDropEvent* event) {
    if (!canvas_ || !event->mimeData() || !event->mimeData()->hasUrls()) {
        QDialog::dropEvent(event);
        return;
    }
    const QPoint canvasPos = canvas_->mapFrom(this, event->position().toPoint());
    const QPointF dropAt = canvas_->graphPositionAt(canvasPos);
    // Ctrl/Shift drop (or dropping several audio files at once) adds additional audio
    // lanes; a plain single drop still replaces the existing lane's asset.
    const bool addAudioLanes =
        event->keyboardModifiers().testFlag(Qt::ControlModifier) ||
        event->keyboardModifiers().testFlag(Qt::ShiftModifier);
    int placed = 0;
    int audioPlaced = 0;
    uint32_t lastId = 0;

    core::NodeGraph& graph = canvas_->activeGraph();
    auto dropMediaFile = [&](bool audio, const QString& path, bool videoHasAudio) {
        static const QStringList kAudioExt = {
            QStringLiteral("wav"), QStringLiteral("mp3"), QStringLiteral("ogg"),
            QStringLiteral("aac"), QStringLiteral("flac"), QStringLiteral("m4a"),
            QStringLiteral("opus"), QStringLiteral("wma"), QStringLiteral("aiff")};
        (void)kAudioExt;
        const QString type = audio ? QStringLiteral("media.audio") : QStringLiteral("media.video");
        const core::NodeTypeSpec* spec = core::findNodeType(type.toStdString());
        if (!spec) return;
        const bool extraAudioLane = audio && (addAudioLanes || audioPlaced > 0);

        // Node Editor drop replaces the existing media node of that lane; hold Ctrl/Shift
        // (or drop multiple audio files) to add extra media.audio mixer lanes.
        core::NodeGraphNode* existing = nullptr;
        if (!extraAudioLane) {
            for (core::NodeGraphNode& candidate : graph.nodes)
                if (candidate.type == type.toStdString()) {
                    existing = &candidate;
                    break;
                }
        }
        if (existing) {
            const std::string oldAsset =
                existing->params.is_object() ? existing->params.value("asset", "") : "";
            existing->params["asset"] = path.toStdString();
            if (audio) existing->params["muted"] = false;
            if (!existing->data.is_object()) existing->data = core::json::object();
            existing->data["source"] = core::json{
                {"type", "obs"},
                {"id", "ffmpeg_source"},
                {"settings", core::json{{"is_local_file", true},
                                        {"local_file", path.toStdString()},
                                        {"looping", true},
                                        {"clear_on_media_end", false}}}};
            if (audio) existing->data["audio_edit"] = core::json::object();
            existing->data["view"] = true;
            lastId = existing->id;
            ++placed;
            if (audio) {
                ++audioPlaced;
            } else if (!videoHasAudio && !oldAsset.empty()) {
                // Video-only replacement of a previously paired AV video: drop the stale
                // media.audio lane only when it was paired to the old video asset. Extra
                // user audio lanes with other assets are preserved.
                uint32_t staleAudioId = 0;
                for (core::NodeGraphNode& candidate : graph.nodes) {
                    if (candidate.type == "media.audio" &&
                        candidate.params.value("asset", "") == oldAsset) {
                        staleAudioId = candidate.id;
                        break;
                    }
                }
                if (staleAudioId != 0) {
                    graph.nodes.erase(
                        std::remove_if(graph.nodes.begin(), graph.nodes.end(),
                                       [staleAudioId](const core::NodeGraphNode& n) {
                                           return n.id == staleAudioId;
                                       }),
                        graph.nodes.end());
                    graph.cables.erase(
                        std::remove_if(graph.cables.begin(), graph.cables.end(),
                                       [staleAudioId](const core::NodeGraphCable& c) {
                                           return c.from == staleAudioId || c.to == staleAudioId;
                                       }),
                        graph.cables.end());
                }
            }
            rememberNodeType(type);
            return;
        }

        core::NodeGraphNode node;
        node.id = canvas_->rootNextNodeId();
        node.type = type.toStdString();
        node.width = static_cast<float>(defaultNodeWidth(node.type));
        node.height = static_cast<float>(defaultNodeHeight(node.type));
        node.x = static_cast<float>(dropAt.x() + placed * 36.0);
        node.y = static_cast<float>(dropAt.y() + placed * 28.0);
        node.params = core::defaultParams(*spec);
        node.params["asset"] = path.toStdString();
        node.data = core::json{{"source",
                                core::json{{"type", "obs"},
                                           {"id", "ffmpeg_source"},
                                           {"settings",
                                            core::json{{"is_local_file", true},
                                                       {"local_file", path.toStdString()},
                                                       {"looping", true},
                                                       {"clear_on_media_end", false}}}}},
                                {"view", true}};
        lastId = node.id;
        graph.nodes.push_back(std::move(node));
        // Dropped media nodes stay unconnected; wiring is explicit so dropping media into a
        // running graph never rewires or replaces the existing Clip Output chain.
        if (audio) ++audioPlaced;
        ++placed;
        rememberNodeType(type);
    };

    for (const QUrl& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        const QString path = url.toLocalFile();
        if (path.isEmpty()) continue;
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (suffix == QStringLiteral("glb") || suffix == QStringLiteral("gltf")) {
            const core::NodeTypeSpec* spec = core::findNodeType("gltf_mesh");
            if (!spec || !core::engine3DEnabled()) continue;
            core::NodeGraphNode node;
            node.id = canvas_->rootNextNodeId();
            node.type = "gltf_mesh";
            node.width = static_cast<float>(defaultNodeWidth(node.type));
            node.height = static_cast<float>(defaultNodeHeight(node.type));
            node.x = static_cast<float>(dropAt.x() + placed * 36.0);
            node.y = static_cast<float>(dropAt.y() + placed * 28.0);
            node.params = core::defaultParams(*spec);
            node.params["path"] = QDir::fromNativeSeparators(path).toStdString();
            lastId = node.id;
            graph.nodes.push_back(std::move(node));
            ++placed;
            rememberNodeType(QStringLiteral("gltf_mesh"));
            continue;
        }
        static const QStringList kAudioExt = {
            QStringLiteral("wav"), QStringLiteral("mp3"), QStringLiteral("ogg"),
            QStringLiteral("aac"), QStringLiteral("flac"), QStringLiteral("m4a"),
            QStringLiteral("opus"), QStringLiteral("wma"), QStringLiteral("aiff")};
        if (kAudioExt.contains(suffix)) {
            dropMediaFile(true, path, false);
            continue;
        }
        // Video/AV drop: probe the stream once so a video that carries audio is split into
        // the linked pair media.video + media.audio (D11). Video-only stays a single node.
        const bool videoHasAudio = mediaFileHasAudioStream(path);
        dropMediaFile(false, path, videoHasAudio);
        if (videoHasAudio) dropMediaFile(true, path, true);
    }
    if (placed == 0) {
        event->ignore();
        return;
    }
    if (lastId != 0) canvas_->selectNode(lastId);
    refreshNodePanel();
    canvas_->notify();
    event->acceptProposedAction();
}

void NodeEditorWindow::keyPressEvent(QKeyEvent* event) {
    QWidget* focus = QApplication::focusWidget();
    const bool textField = qobject_cast<QLineEdit*>(focus) != nullptr ||
                           qobject_cast<QAbstractSpinBox*>(focus) != nullptr;
    // Ctrl+Shift+Z is a second redo binding next to Ctrl+Y. Handling it here as well as
    // on a shortcut keeps it working when the platform delivers the pair as a plain key
    // event instead of matching the shortcut map.
    if (!textField && event->key() == Qt::Key_Z &&
        event->modifiers().testFlag(Qt::ControlModifier) &&
        event->modifiers().testFlag(Qt::ShiftModifier)) {
        redo();
        return;
    }
    if (!textField && event->matches(QKeySequence::Undo)) {
        undo();
        return;
    }
    if (!textField && event->matches(QKeySequence::Redo)) {
        redo();
        return;
    }
    if (!textField && canvas_) {
        if (event->matches(QKeySequence::Copy)) {
            canvas_->copySelectedNodes();
            return;
        }
        if (event->matches(QKeySequence::Cut)) {
            canvas_->cutSelectedNodes();
            return;
        }
        if (event->matches(QKeySequence::Paste)) {
            canvas_->pasteClipboardNodes();
            return;
        }
        if (event->key() == Qt::Key_D &&
            event->modifiers().testFlag(Qt::ControlModifier) &&
            !event->modifiers().testFlag(Qt::ShiftModifier)) {
            canvas_->duplicateSelectedNodes();
            return;
        }
    }
    QDialog::keyPressEvent(event);
}

bool NodeEditorWindow::eventFilter(QObject* watched, QEvent* event) {
    // Ctrl+Shift+Z is redo as well as Ctrl+Y, and a focused combo box eats letter keys
    // before the dialog sees them. Watching the application's key events catches
    // Ctrl+Shift+Z, Ctrl+C/X/V/D, and arrow-key nudge wherever focus sits outside a text editor.
    if (event->type() == QEvent::KeyPress && isVisible()) {
        auto* key = static_cast<QKeyEvent*>(event);
        auto* target = qobject_cast<QWidget*>(watched);
        const bool inside = target && (target == this || isAncestorOf(target));
        const bool textField = qobject_cast<QLineEdit*>(target) != nullptr ||
                               qobject_cast<QAbstractSpinBox*>(target) != nullptr;
        const bool comboOrPopup = qobject_cast<QComboBox*>(target) != nullptr ||
                                  (palette_ && (target == palette_ || palette_->isAncestorOf(target)));
        if ((inside || QApplication::activeWindow() == this) && !textField) {
            const auto mods = key->modifiers();
            if (!comboOrPopup && canvas_ &&
                (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right ||
                 key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
                const float step = mods.testFlag(Qt::ShiftModifier) ? 10.0f : 1.0f;
                float dx = 0.0f;
                float dy = 0.0f;
                if (key->key() == Qt::Key_Left) dx = -step;
                else if (key->key() == Qt::Key_Right) dx = step;
                else if (key->key() == Qt::Key_Up) dy = -step;
                else if (key->key() == Qt::Key_Down) dy = step;
                canvas_->nudgeSelection(dx, dy);
                return true;
            }
            if (key->key() == Qt::Key_Z &&
                mods.testFlag(Qt::ControlModifier) &&
                mods.testFlag(Qt::ShiftModifier)) {
                redo();
                return true;
            }
            if (canvas_ && mods.testFlag(Qt::ControlModifier) &&
                !mods.testFlag(Qt::ShiftModifier) && !mods.testFlag(Qt::AltModifier)) {
                if (key->key() == Qt::Key_C) {
                    canvas_->copySelectedNodes();
                    return true;
                }
                if (key->key() == Qt::Key_X) {
                    canvas_->cutSelectedNodes();
                    return true;
                }
                if (key->key() == Qt::Key_V) {
                    canvas_->pasteClipboardNodes();
                    return true;
                }
                if (key->key() == Qt::Key_D) {
                    canvas_->duplicateSelectedNodes();
                    return true;
                }
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void NodeEditorWindow::addNode(const QString& type) {
    // Toolbar fallback: keep the old stagger so repeated Add clicks spread out.
    const QPointF pos(40.0 + static_cast<double>(canvas_->activeGraph().nodes.size() % 5) * 28.0,
                      40.0 + static_cast<double>(canvas_->activeGraph().nodes.size() % 4) * 92.0);
    addNodeAt(type, pos);
}

void NodeEditorWindow::addNodeAt(const QString& type, const QPointF& graphPos) {
    const core::NodeTypeSpec* spec = core::findNodeType(type.toStdString());
    if (!spec) return;
    core::NodeGraphNode node;
    node.id = canvas_->rootNextNodeId();
    node.type = type.toStdString();
    node.width = static_cast<float>(defaultNodeWidth(node.type));
    node.height = static_cast<float>(defaultNodeHeight(node.type));
    node.x = static_cast<float>(graphPos.x());
    node.y = static_cast<float>(graphPos.y());
    node.params = core::defaultParams(*spec);
    if (node.type == "midi_clip")
        node.data = core::json{{"notes", core::json::array()}};
    else if (node.type == "image")
        node.data = core::json{{"path", ""}};
    else if (node.type == "svg")
        node.data = core::json{{"svg_document",
                                "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1280 720\">"
                                "<rect width=\"1280\" height=\"720\" fill=\"#101314\"/>"
                                "<circle cx=\"640\" cy=\"360\" r=\"190\" fill=\"#80FFD2\" stroke=\"#FF2E93\" stroke-width=\"18\"/>"
                                "</svg>"}};
    else if (node.type == "audio_loop")
        node.data = core::json{{"path", ""},
                               {"loop_start", 0.0},
                               {"loop_end", 1.0}};
    else if (node.type == "midi_out" || node.type == "midi_clock_out")
        node.data = core::json{{"device", ""}};
    else if (node.type == "container")
        node.data = core::json{{"graph", core::NodeGraph{}.toJson()},
                               {"inputs", core::json::array()},
                               {"outputs", core::json::array()}};
    const uint32_t newId = node.id;
    canvas_->activeGraph().nodes.push_back(std::move(node));
    canvas_->selectNode(canvas_->activeGraph().nodes.back().id);
    refreshNodePanel();
    canvas_->notify();
    rememberNodeType(type);
}

void NodeEditorWindow::openPalette(const QPointF& graphPos, const QString& seed) {
    if (!palette_) {
        palette_ = new SearchPalette(this);
        palette_->setSpecFilter([this](const core::NodeTypeSpec& spec) {
            return !clipGraphMode_ || nodeAllowedInClipGraph(spec);
        });
        palette_->setCallbacks(
            [this](const QString& type, const QPointF& pos) { addNodeAt(type, pos); },
            [this] {
                if (canvas_) canvas_->setFocus();
            });
    }
    palette_->openAt(graphPos, seed);
}

void NodeEditorWindow::deleteSelected() {
    canvas_->deleteSelectedNodes();
    refreshNodePanel();
}

void NodeEditorWindow::refreshNodePanel() {
    // QFormLayout warns ("Invalid index 0") when takeAt(0) is called on an empty form;
    // guard by count instead of relying on the returned nullptr.
    while (paramForm_->count() > 0) {
        QLayoutItem* item = paramForm_->takeAt(0);
        if (QWidget* widget = item->widget()) widget->deleteLater();
        delete item;
    }
    const core::NodeGraphNode* node =
        canvas_->activeGraph().findNode(canvas_->selectedId());
    if (!node) {
        nodeTitle_->setText(QStringLiteral("Select a node"));
        return;
    }
    const core::NodeTypeSpec* spec = core::findNodeType(node->type);
    nodeTitle_->setText(spec ? QString::fromStdString(spec->label)
                             : QString::fromStdString(node->type));
    if (!spec) return;

    const QString statusErr = canvas_->nodeError(node->id);
    if (!statusErr.isEmpty()) {
        auto* banner = new QLabel(QStringLiteral("! ") + statusErr, this);
        banner->setWordWrap(true);
        ui::applyStoredStyle(banner, QStringLiteral(
            "QLabel{background:#301514;color:#FF8B84;border:1px solid #C3382B;"
            "padding:4px 6px;font-size:10px;font-weight:600;}"));
        paramForm_->addRow(banner);
    }

    // Container COMP inspector: enter/collapse controls plus deterministic exposed In/Out
    // boundary port mappings to child nodes in the nested graph.
    if (node->type == "container") {
        const uint32_t containerId = node->id;
        auto* actionsRow = new QWidget(this);
        auto* actionsLayout = new QHBoxLayout(actionsRow);
        actionsLayout->setContentsMargins(0, 0, 0, 2);
        actionsLayout->setSpacing(4);
        auto* enterButton = new QPushButton(QStringLiteral("Enter"), actionsRow);
        enterButton->setToolTip(QStringLiteral("Open this Container's nested graph (or scroll in / double-click)"));
        ui::applyStoredStyle(enterButton, QStringLiteral(
            "QPushButton{background:#18303F;color:#BFE4FF;border:1px solid #3A6E91;"
            "padding:3px 7px;font-size:10px;font-weight:600;}"
            "QPushButton:hover{background:#204058;color:#FFFFFF;}"));
        connect(enterButton, &QPushButton::clicked, this,
                [this, containerId] { canvas_->enterContainerById(containerId); });
        actionsLayout->addWidget(enterButton, 1);
        const bool collapsed = node->data.is_object() && node->data.value("collapsed", false);
        auto* collapseButton =
            new QPushButton(collapsed ? QStringLiteral("Expand") : QStringLiteral("Collapse"), actionsRow);
        ui::applyStoredStyle(collapseButton, QStringLiteral(
            "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
            "padding:3px 7px;font-size:10px;}QPushButton:hover{background:#262829;}"));
        connect(collapseButton, &QPushButton::clicked, this, [this, containerId] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(containerId)) {
                if (!target->data.is_object()) target->data = core::json::object();
                const bool now = target->data.value("collapsed", false);
                target->data["collapsed"] = !now;
                canvas_->notify();
                refreshNodePanel();
            }
        });
        actionsLayout->addWidget(collapseButton, 1);
        paramForm_->addRow(actionsRow);
        auto* hint = new QLabel(
            QStringLiteral("Exposed ports forward outer wires into child inputs and export child "
                           "outputs. Scroll in, double-click, or use the canvas breadcrumb to "
                           "enter/exit."),
            this);
        hint->setWordWrap(true);
        ui::applyStoredStyle(hint, QStringLiteral("color:#6E7378;font-size:10px;"));
        paramForm_->addRow(hint);

        struct PortChoice {
            QString label;
            uint32_t node = 0;
            std::string port;
            core::NodePortType type = core::NodePortType::Texture;
        };
        auto collectChoices = [this, containerId](bool outputs) {
            std::vector<PortChoice> choices;
            const core::NodeGraphNode* container = canvas_->activeGraph().findNode(containerId);
            if (!container || !container->data.is_object()) return choices;
            const auto graphIt = container->data.find("graph");
            if (graphIt == container->data.end() || !graphIt->is_object()) return choices;
            const core::NodeGraph child = core::NodeGraph::fromJson(*graphIt);
            for (const core::NodeGraphNode& childNode : child.nodes) {
                if (childNode.type == "frame") continue;
                const core::NodeTypeSpec* childSpec = core::findNodeType(childNode.type);
                if (!childSpec) continue;
                QString display = QString::fromStdString(childSpec->label);
                if (childNode.type == "container" && childNode.params.is_object()) {
                    const auto titleIt = childNode.params.find("title");
                    if (titleIt != childNode.params.end() && titleIt->is_string() &&
                        !titleIt->get<std::string>().empty())
                        display = QString::fromStdString(titleIt->get<std::string>());
                }
                display += QStringLiteral(" #%1").arg(childNode.id);
                const std::vector<core::NodePortSpec> ports =
                    outputs ? core::nodeOutputPorts(childNode) : core::nodeInputPorts(childNode);
                for (const core::NodePortSpec& port : ports) {
                    PortChoice choice;
                    choice.label = QStringLiteral("%1 \\u00b7 %2 (%3)")
                                       .arg(display, QString::fromStdString(port.name),
                                            QString::fromLatin1(core::nodePortTypeName(port.type)));
                    choice.node = childNode.id;
                    choice.port = port.name;
                    choice.type = port.type;
                    choices.push_back(std::move(choice));
                }
            }
            return choices;
        };

        auto appendPortSection = [this, containerId, collectChoices](bool outputs) {
            const char* key = outputs ? "outputs" : "inputs";
            const QString sectionTitle = outputs ? QStringLiteral("Output Ports") : QStringLiteral("Input Ports");
            auto* sectionLabel = new QLabel(sectionTitle, this);
            ui::applyStoredStyle(sectionLabel, QStringLiteral(
                "color:#7DB8E8;font-size:10px;font-weight:700;padding-top:5px;"));
            paramForm_->addRow(sectionLabel);
            const core::NodeGraphNode* container = canvas_->activeGraph().findNode(containerId);
            if (!container) return;
            const std::vector<PortChoice> choices = collectChoices(outputs);
            core::json bindings = core::json::array();
            if (container->data.is_object()) {
                const auto it = container->data.find(key);
                if (it != container->data.end() && it->is_array()) bindings = *it;
            }
            for (size_t b = 0; b < bindings.size(); ++b) {
                if (!bindings[b].is_object()) continue;
                const std::string bindingName =
                    bindings[b].value("name", std::string(outputs ? "out" : "in"));
                const uint32_t bindingNode = bindings[b].value("node", 0u);
                const std::string bindingPort = bindings[b].value("port", std::string());
                auto* row = new QWidget(this);
                auto* rowLayout = new QHBoxLayout(row);
                rowLayout->setContentsMargins(0, 0, 0, 0);
                rowLayout->setSpacing(3);
                auto* nameEdit = new QLineEdit(QString::fromStdString(bindingName), row);
                nameEdit->setFixedWidth(54);
                nameEdit->setToolTip(QStringLiteral("Exposed port name"));
                nameEdit->setObjectName(QStringLiteral("container_port_name_%1_%2")
                                            .arg(outputs ? QStringLiteral("out") : QStringLiteral("in"))
                                            .arg(b));
                rowLayout->addWidget(nameEdit);
                auto* combo = new QComboBox(row);
                combo->setObjectName(QStringLiteral("container_port_target_%1_%2")
                                         .arg(outputs ? QStringLiteral("out") : QStringLiteral("in"))
                                         .arg(b));
                combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
                int matchIndex = -1;
                for (size_t c = 0; c < choices.size(); ++c) {
                    QVariantMap data;
                    data.insert(QStringLiteral("node"), static_cast<uint>(choices[c].node));
                    data.insert(QStringLiteral("port"), QString::fromStdString(choices[c].port));
                    data.insert(QStringLiteral("type"), static_cast<int>(choices[c].type));
                    combo->addItem(choices[c].label, data);
                    if (choices[c].node == bindingNode && choices[c].port == bindingPort)
                        matchIndex = static_cast<int>(c);
                }
                if (matchIndex < 0) {
                    combo->insertItem(0, QStringLiteral("(unmapped)"));
                    combo->setCurrentIndex(0);
                } else {
                    combo->setCurrentIndex(matchIndex);
                }
                rowLayout->addWidget(combo, 1);
                auto* removeButton = new QPushButton(QStringLiteral("x"), row);
                removeButton->setFixedWidth(20);
                removeButton->setToolTip(QStringLiteral("Remove this exposed port"));
                ui::applyStoredStyle(removeButton, QStringLiteral(
                    "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
                    "padding:1px 3px;font-size:10px;}QPushButton:hover{background:#3A2020;}"));
                rowLayout->addWidget(removeButton);

                connect(nameEdit, &QLineEdit::editingFinished, this,
                        [this, containerId, key, b, nameEdit, bindingName] {
                            core::NodeGraphNode* target =
                                canvas_->activeGraph().findNode(containerId);
                            if (!target || !target->data.is_object()) return;
                            auto it = target->data.find(key);
                            if (it == target->data.end() || !it->is_array() || b >= it->size() ||
                                !(*it)[b].is_object())
                                return;
                            QString text = nameEdit->text().trimmed();
                            if (text.isEmpty()) text = QString::fromStdString(bindingName);
                            (*it)[b]["name"] = text.toStdString();
                            canvas_->notify();
                            refreshNodePanel();
                        });
                connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                        [this, containerId, key, b, combo](int index) {
                            if (index < 0) return;
                            const QVariantMap data = combo->itemData(index).toMap();
                            if (!data.contains(QStringLiteral("node"))) return;
                            core::NodeGraphNode* target =
                                canvas_->activeGraph().findNode(containerId);
                            if (!target || !target->data.is_object()) return;
                            auto it = target->data.find(key);
                            if (it == target->data.end() || !it->is_array() || b >= it->size() ||
                                !(*it)[b].is_object())
                                return;
                            (*it)[b]["node"] =
                                static_cast<uint32_t>(data.value(QStringLiteral("node")).toUInt());
                            (*it)[b]["port"] =
                                data.value(QStringLiteral("port")).toString().toStdString();
                            (*it)[b]["type"] = core::nodePortTypeName(
                                static_cast<core::NodePortType>(
                                    data.value(QStringLiteral("type")).toInt()));
                            canvas_->notify();
                        });
                connect(removeButton, &QPushButton::clicked, this,
                        [this, containerId, key, b] {
                            core::NodeGraphNode* target =
                                canvas_->activeGraph().findNode(containerId);
                            if (!target || !target->data.is_object()) return;
                            auto it = target->data.find(key);
                            if (it == target->data.end() || !it->is_array() || b >= it->size())
                                return;
                            it->erase(it->begin() + static_cast<std::ptrdiff_t>(b));
                            canvas_->notify();
                            refreshNodePanel();
                        });
                paramForm_->addRow(row);
            }

            auto* addButton =
                new QPushButton(outputs ? QStringLiteral("+ Add Output Port")
                                        : QStringLiteral("+ Add Input Port"),
                                this);
            ui::applyStoredStyle(addButton, QStringLiteral(
                "QPushButton{background:#1E2524;color:#80FFD2;border:1px solid #3A6B60;"
                "padding:3px 7px;font-size:10px;font-weight:600;}"
                "QPushButton:hover{background:#253330;color:#FFFFFF;}"));
            connect(addButton, &QPushButton::clicked, this,
                    [this, containerId, key, outputs, collectChoices] {
                        core::NodeGraphNode* target =
                            canvas_->activeGraph().findNode(containerId);
                        if (!target) return;
                        if (!target->data.is_object()) target->data = core::json::object();
                        if (!target->data.contains(key) || !target->data[key].is_array())
                            target->data[key] = core::json::array();
                        core::json& array = target->data[key];
                        std::string base = outputs ? "out" : "in";
                        std::string name = base;
                        for (int suffix = 1; suffix < 1000; ++suffix) {
                            bool taken = false;
                            for (const core::json& existing : array) {
                                if (existing.is_object() &&
                                    existing.value("name", std::string()) == name) {
                                    taken = true;
                                    break;
                                }
                            }
                            if (!taken) break;
                            name = base + std::to_string(suffix + 1);
                        }
                        core::json binding = {{"name", name}, {"type", "Texture"}, {"node", 0u}, {"port", ""}};
                        const std::vector<PortChoice> choices = collectChoices(outputs);
                        if (!choices.empty()) {
                            binding["type"] = core::nodePortTypeName(choices.front().type);
                            binding["node"] = choices.front().node;
                            binding["port"] = choices.front().port;
                        }
                        array.push_back(std::move(binding));
                        canvas_->notify();
                        refreshNodePanel();
                    });
            paramForm_->addRow(addButton);
            if (bindings.empty()) {
                auto* empty = new QLabel(QStringLiteral("No exposed %1 ports yet.")
                                             .arg(outputs ? QStringLiteral("output")
                                                          : QStringLiteral("input")),
                                         this);
                ui::applyStoredStyle(empty, QStringLiteral("color:#6E7378;font-size:9px;"));
                paramForm_->addRow(empty);
            }
        };
        appendPortSection(false);
        appendPortSection(true);
    }

    // Multi-Mode Sequencer segmented mode selector + Lock/Freeze bar at the top of the panel.
    std::string activeSeqMode = "drum";
    if (node->type == "sequencer") {
        activeSeqMode = node->params.value("mode", std::string("drum"));
        auto* modeBar = new QWidget(this);
        auto* modeLayout = new QHBoxLayout(modeBar);
        modeLayout->setContentsMargins(0, 0, 0, 2);
        modeLayout->setSpacing(3);
        struct ModeDef {
            const char* key;
            const char* label;
        };
        static constexpr ModeDef kModes[4] = {
            {"drum", "Drum"},
            {"bassline", "Bassline"},
            {"melody", "Melody"},
            {"experimental", "Experimental"}};
        for (const ModeDef& m : kModes) {
            auto* btn = new QPushButton(QString::fromLatin1(m.label), modeBar);
            btn->setCheckable(true);
            btn->setChecked(activeSeqMode == m.key);
            btn->setFixedHeight(22);
            ui::applyStoredStyle(btn, QStringLiteral(
                "QPushButton{background:#181B1E;border:1px solid #2E3338;"
                "color:#A7ADB4;font-size:10px;font-weight:600;padding:1px 6px;}"
                "QPushButton:hover{border-color:#B18CFF;color:#FFFFFF;}"
                "QPushButton:checked{background:#2A1F3D;border-color:#B18CFF;color:#E6D8FF;}"));
            connect(btn, &QPushButton::clicked, this,
                    [this, id = node->id, modeKey = std::string(m.key)] {
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                            target->params["mode"] = modeKey;
                        }
                        canvas_->notify();
                        refreshNodePanel();
                    });
            modeLayout->addWidget(btn, 1);
        }
        paramForm_->addRow(modeBar);

        auto* lockBar = new QWidget(this);
        auto* lockLayout = new QHBoxLayout(lockBar);
        lockLayout->setContentsMargins(0, 0, 0, 4);
        lockLayout->setSpacing(4);
        struct LockDef {
            const char* key;
            const char* label;
        };
        static constexpr LockDef kLocks[3] = {
            {"lock_rhythm", "Lock Rhythm"},
            {"lock_pitch", "Lock Pitch"},
            {"lock_mod", "Lock Mod"}};
        for (const LockDef& l : kLocks) {
            auto* lBtn = new QPushButton(QString::fromLatin1(l.label), lockBar);
            lBtn->setCheckable(true);
            lBtn->setChecked(node->params.value(l.key, false));
            lBtn->setFixedHeight(20);
            ui::applyStoredStyle(lBtn, QStringLiteral(
                "QPushButton{background:#16181B;border:1px solid #2C3035;"
                "color:#8E949C;font-size:9px;padding:1px 5px;}"
                "QPushButton:checked{background:#17302B;border-color:#80FFD2;color:#80FFD2;}"));
            connect(lBtn, &QPushButton::toggled, this,
                    [this, id = node->id, lockKey = std::string(l.key)](bool on) {
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                            target->params[lockKey] = on;
                        }
                        canvas_->notify();
                        refreshNodePanel();
                    });
            lockLayout->addWidget(lBtn, 1);
        }
        auto* regenBtn = new QPushButton(QStringLiteral("New Seed"), lockBar);
        regenBtn->setFixedHeight(20);
        regenBtn->setToolTip(QStringLiteral("Generate a new pattern seed (locked lanes stay frozen)"));
        ui::applyStoredStyle(regenBtn, QStringLiteral(
            "QPushButton{background:#1E2227;border:1px solid #353B42;"
            "color:#D8D8DC;font-size:9px;padding:1px 6px;}"
            "QPushButton:hover{border-color:#80FFD2;color:#FFFFFF;}"));
        connect(regenBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                const int cur = static_cast<int>(target->params.value("seed", 1.0f));
                target->params["seed"] = static_cast<float>((cur % 9998) + 1);
            }
            canvas_->notify();
            refreshNodePanel();
        });
        lockLayout->addWidget(regenBtn);
        paramForm_->addRow(lockBar);
    }

    // Syntetika-Studio StepSequencer + Infinite DrumPatterns ("drum_sequencer") toolbar + UIGrid
    if (node->type == "drum_sequencer") {
        // Infinite DrumPatterns Part A (Verse) / Part B (Bridge) / Part C (Chorus+Fill) bar
        const std::string activePart = node->params.value("groove_part", std::string("part_a"));
        auto* partBar = new QWidget(this);
        auto* partLayout = new QHBoxLayout(partBar);
        partLayout->setContentsMargins(0, 0, 0, 2);
        partLayout->setSpacing(3);
        struct PartDef {
            const char* key;
            const char* label;
        };
        static constexpr PartDef kParts[3] = {
            {"part_a", "Part A (Verse)"},
            {"part_b", "Part B (Bridge)"},
            {"part_c", "Part C (Chorus+Fill)"}};
        for (const PartDef& pd : kParts) {
            auto* pBtn = new QPushButton(QString::fromLatin1(pd.label), partBar);
            pBtn->setCheckable(true);
            pBtn->setChecked(activePart == pd.key);
            pBtn->setFixedHeight(21);
            ui::applyStoredStyle(pBtn, QStringLiteral(
                "QPushButton{background:#181B1E;border:1px solid #2E3338;"
                "color:#A7ADB4;font-size:9px;font-weight:600;padding:1px 5px;}"
                "QPushButton:hover{border-color:#B18CFF;color:#FFFFFF;}"
                "QPushButton:checked{background:#2A1F3D;border-color:#B18CFF;color:#E6D8FF;}"));
            connect(pBtn, &QPushButton::clicked, this,
                    [this, id = node->id, partKey = std::string(pd.key)] {
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                            target->params["groove_part"] = partKey;
                            if (target->params.value("pattern_style", std::string()) ==
                                "custom_grid") {
                                target->params["pattern_style"] = "syntetika_808";
                            }
                            if (target->data.is_object()) {
                                target->data.erase("grid");
                                target->data.erase("meta_masks");
                            }
                        }
                        canvas_->notify();
                        refreshNodePanel();
                    });
            partLayout->addWidget(pBtn, 1);
        }
        paramForm_->addRow(partBar);

        auto* actionBar = new QWidget(this);
        auto* actionLayout = new QHBoxLayout(actionBar);
        actionLayout->setContentsMargins(0, 0, 0, 4);
        actionLayout->setSpacing(4);

        auto styleBtn = [](QPushButton* b) {
            b->setFixedHeight(22);
            ui::applyStoredStyle(b, QStringLiteral(
                "QPushButton{background:#1E2227;border:1px solid #353B42;"
                "color:#D8D8DC;font-size:10px;font-weight:600;padding:1px 6px;}"
                "QPushButton:hover{border-color:#B18CFF;color:#FFFFFF;}"));
        };

        auto* shiftLBtn = new QPushButton(QStringLiteral("< Shift"), actionBar);
        styleBtn(shiftLBtn);
        connect(shiftLBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                core::DrumSequencerConfig cfg =
                    core::drumSequencerConfigFromJson(target->params, target->data);
                core::DrumSequencerEngine eng;
                eng.configure(cfg);
                eng.shiftSteps(-1);
                target->params["pattern_style"] = "custom_grid";
                core::drumSequencerGridToJson(eng.config(), target->data);
            }
            canvas_->notify();
            refreshNodePanel();
        });
        actionLayout->addWidget(shiftLBtn, 1);

        auto* shiftRBtn = new QPushButton(QStringLiteral("Shift >"), actionBar);
        styleBtn(shiftRBtn);
        connect(shiftRBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                core::DrumSequencerConfig cfg =
                    core::drumSequencerConfigFromJson(target->params, target->data);
                core::DrumSequencerEngine eng;
                eng.configure(cfg);
                eng.shiftSteps(1);
                target->params["pattern_style"] = "custom_grid";
                core::drumSequencerGridToJson(eng.config(), target->data);
            }
            canvas_->notify();
            refreshNodePanel();
        });
        actionLayout->addWidget(shiftRBtn, 1);

        auto* randBtn = new QPushButton(QStringLiteral("Randomize"), actionBar);
        styleBtn(randBtn);
        connect(randBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                const int curSeed = static_cast<int>(target->params.value("seed", 1.0f));
                const int nextSeed = (curSeed % 9998) + 1;
                target->params["seed"] = static_cast<float>(nextSeed);
                core::DrumSequencerConfig cfg =
                    core::drumSequencerConfigFromJson(target->params, target->data);
                core::DrumSequencerEngine eng;
                eng.configure(cfg);
                eng.randomizeAll(static_cast<uint32_t>(nextSeed * 97));
                target->params["pattern_style"] = "custom_grid";
                core::drumSequencerGridToJson(eng.config(), target->data);
            }
            canvas_->notify();
            refreshNodePanel();
        });
        actionLayout->addWidget(randBtn, 1);

        auto* clearBtn = new QPushButton(QStringLiteral("Clear"), actionBar);
        styleBtn(clearBtn);
        connect(clearBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                core::DrumSequencerConfig cfg =
                    core::drumSequencerConfigFromJson(target->params, target->data);
                core::DrumSequencerEngine eng;
                eng.configure(cfg);
                eng.clear();
                target->params["pattern_style"] = "custom_grid";
                core::drumSequencerGridToJson(eng.config(), target->data);
            }
            canvas_->notify();
            refreshNodePanel();
        });
        actionLayout->addWidget(clearBtn, 1);
        paramForm_->addRow(actionBar);

        // Interactive StepSequencer UIGrid (up to 8 visible rows x 16 steps)
        core::DrumSequencerConfig dseqCfg =
            core::drumSequencerConfigFromJson(node->params, node->data);
        core::DrumSequencerEngine dseqEng;
        dseqEng.configure(dseqCfg);
        const int visRows = std::clamp(dseqEng.numRows(), 1, 8);
        const int visCols = std::clamp(dseqEng.numSteps(), 1, 16);

        auto* gridBox = new QWidget(this);
        auto* gridVLayout = new QVBoxLayout(gridBox);
        gridVLayout->setContentsMargins(0, 2, 0, 4);
        gridVLayout->setSpacing(2);

        for (int r = visRows - 1; r >= 0; --r) {
            auto* rowW = new QWidget(gridBox);
            auto* rowL = new QHBoxLayout(rowW);
            rowL->setContentsMargins(0, 0, 0, 0);
            rowL->setSpacing(2);
            auto* rLbl = new QLabel(QString::fromLatin1(core::DrumSequencerEngine::rowName(r)), rowW);
            rLbl->setFixedWidth(48);
            ui::applyStoredStyle(rLbl, QStringLiteral("color:#8E949C;font-size:9px;"));
            rowL->addWidget(rLbl);

            for (int c = 0; c < visCols; ++c) {
                const float cellVal = dseqEng.getCell(c, r);
                auto* cellBtn = new QPushButton(rowW);
                cellBtn->setFixedSize(13, 14);
                const QString bg = (cellVal > 0.75f)  ? QStringLiteral("#B18CFF")
                                   : (cellVal > 0.01f) ? QStringLiteral("#664E96")
                                   : ((c % 4 == 0) ? QStringLiteral("#1E2228")
                                                   : QStringLiteral("#15181C"));
                ui::applyStoredStyle(cellBtn, QStringLiteral(
                    "QPushButton{background:%1;border:1px solid #2A2F36;border-radius:2px;}"
                    "QPushButton:hover{border-color:#80FFD2;}")
                                           .arg(bg));
                connect(cellBtn, &QPushButton::clicked, this, [this, id = node->id, r, c] {
                    if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                        core::DrumSequencerConfig cfg =
                            core::drumSequencerConfigFromJson(target->params, target->data);
                        core::DrumSequencerEngine eng;
                        eng.configure(cfg);
                        const float cur = eng.getCell(c, r);
                        const float strength =
                            core::stepVelocityLevel(cfg.velocity_type);
                        // Matches Syntetika-Studio StepSequencer::OnGridButton (lines 318-322):
                        // toggle between active velocity strength and 0
                        const float next = (std::fabs(cur - strength) > 0.05f && cur < 0.01f)
                                               ? strength
                                               : 0.0f;
                        eng.setCell(c, r, next);
                        target->params["pattern_style"] = "custom_grid";
                        core::drumSequencerGridToJson(eng.config(), target->data);
                    }
                    canvas_->notify();
                    refreshNodePanel();
                });
                rowL->addWidget(cellBtn);
            }
            gridVLayout->addWidget(rowW);
        }
        paramForm_->addRow(gridBox);
    }

    // Syntetika-Studio DrumPlayer ("drum_player") 4x4 Pad Matrix & 808kit Sample Browser
    if (node->type == "drum_player") {
        core::DrumPlayerConfig dpCfg =
            core::drumPlayerConfigFromJson(node->params, node->data);
        core::DrumPlayerEngine dpEng;
        dpEng.configure(dpCfg);

        const int selectedPad =
            node->data.is_object() ? std::clamp(node->data.value("selected_pad", 0), 0, 15) : 0;

        auto* topBar = new QWidget(this);
        auto* topLayout = new QHBoxLayout(topBar);
        topLayout->setContentsMargins(0, 0, 0, 4);
        topLayout->setSpacing(4);

        auto* shuffleBtn = new QPushButton(QStringLiteral("Shuffle 808Kit"), topBar);
        shuffleBtn->setFixedHeight(22);
        ui::applyStoredStyle(shuffleBtn, QStringLiteral(
            "QPushButton{background:#2A1E10;border:1px solid #FF9F0A;"
            "color:#FFE4B5;font-size:10px;font-weight:600;padding:1px 8px;}"
            "QPushButton:hover{background:#3D2B14;color:#FFFFFF;}"));
        connect(shuffleBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                const int curSeed = static_cast<int>(target->params.value("kit_seed", 0.0f));
                const int nextSeed = (curSeed + 1) % 64;
                target->params["kit_seed"] = static_cast<float>(nextSeed);
                if (target->data.is_object()) target->data.erase("pads");
            }
            canvas_->notify();
            refreshNodePanel();
        });
        topLayout->addWidget(shuffleBtn, 1);

        auto* prevSampleBtn = new QPushButton(QStringLiteral("< Prev"), topBar);
        auto* nextSampleBtn = new QPushButton(QStringLiteral("Next >"), topBar);
        auto* loadWavBtn = new QPushButton(QStringLiteral("Load WAV..."), topBar);
        for (QPushButton* b : {prevSampleBtn, nextSampleBtn, loadWavBtn}) {
            b->setFixedHeight(22);
            ui::applyStoredStyle(b, QStringLiteral(
                "QPushButton{background:#1E2227;border:1px solid #353B42;"
                "color:#D8D8DC;font-size:9px;font-weight:600;padding:1px 6px;}"
                "QPushButton:hover{border-color:#FF9F0A;color:#FFFFFF;}"));
        }

        auto stepPadSample = [this, id = node->id, selectedPad](int delta) {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                core::DrumPlayerConfig cfg =
                    core::drumPlayerConfigFromJson(target->params, target->data);
                core::DrumHitConfig& hitCfg = cfg.pads[static_cast<size_t>(selectedPad)];
                const int count = std::max(
                    1, core::DrumSampleBank::instance().sampleCountInCategory(hitCfg.category));
                hitCfg.sample_index = ((hitCfg.sample_index + delta) % count + count) % count;
                hitCfg.custom_path.clear();
                if (!target->data.is_object()) target->data = core::json::object();
                target->data["pads"] = core::drumPlayerPadsToJson(cfg.pads);
            }
            canvas_->notify();
            refreshNodePanel();
        };
        connect(prevSampleBtn, &QPushButton::clicked, this, [stepPadSample] { stepPadSample(-1); });
        connect(nextSampleBtn, &QPushButton::clicked, this, [stepPadSample] { stepPadSample(1); });
        connect(loadWavBtn, &QPushButton::clicked, this, [this, id = node->id, selectedPad] {
            const QString file = QFileDialog::getOpenFileName(
                this, QStringLiteral("Load Drum Pad WAV Sample"), QString(),
                QStringLiteral("WAV Audio (*.wav *.WAV)"));
            if (file.isEmpty()) return;
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                core::DrumPlayerConfig cfg =
                    core::drumPlayerConfigFromJson(target->params, target->data);
                cfg.pads[static_cast<size_t>(selectedPad)].custom_path = file.toStdString();
                if (!target->data.is_object()) target->data = core::json::object();
                target->data["pads"] = core::drumPlayerPadsToJson(cfg.pads);
            }
            canvas_->notify();
            refreshNodePanel();
        });
        topLayout->addWidget(prevSampleBtn);
        topLayout->addWidget(nextSampleBtn);
        topLayout->addWidget(loadWavBtn);
        paramForm_->addRow(topBar);

        // 4x4 Drum Pad Grid (matches Syntetika-Studio DrumPlayer::GetAssociatedSampleIndex)
        auto* padMatrix = new QWidget(this);
        auto* matrixV = new QVBoxLayout(padMatrix);
        matrixV->setContentsMargins(0, 0, 0, 4);
        matrixV->setSpacing(3);
        for (int gy = 0; gy < 4; ++gy) {
            auto* rowW = new QWidget(padMatrix);
            auto* rowH = new QHBoxLayout(rowW);
            rowH->setContentsMargins(0, 0, 0, 0);
            rowH->setSpacing(3);
            for (int gx = 0; gx < 4; ++gx) {
                const int padIdx = gx + (3 - gy) * 4;
                const QString sampleName =
                    QString::fromStdString(dpEng.padSampleName(static_cast<size_t>(padIdx)));
                auto* padBtn = new QPushButton(
                    QStringLiteral("%1: %2").arg(padIdx).arg(sampleName.left(11)), rowW);
                padBtn->setCheckable(true);
                padBtn->setChecked(padIdx == selectedPad);
                padBtn->setFixedHeight(24);
                padBtn->setToolTip(QStringLiteral("Pad %1 (%2) — %3")
                                       .arg(padIdx)
                                       .arg(QString::fromStdString(
                                           dpEng.padCategory(static_cast<size_t>(padIdx))))
                                       .arg(sampleName));
                ui::applyStoredStyle(padBtn, QStringLiteral(
                    "QPushButton{background:#16191D;border:1px solid #2C3138;"
                    "color:#A7ADB4;font-size:9px;font-weight:600;padding:1px 4px;text-align:left;}"
                    "QPushButton:hover{border-color:#FF9F0A;color:#FFFFFF;}"
                    "QPushButton:checked{background:#33210A;border-color:#FF9F0A;color:#FFE4B5;}"));
                connect(padBtn, &QPushButton::clicked, this, [this, id = node->id, padIdx] {
                    if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                        if (!target->data.is_object()) target->data = core::json::object();
                        target->data["selected_pad"] = padIdx;
                    }
                    refreshNodePanel();
                });
                rowH->addWidget(padBtn, 1);
            }
            matrixV->addWidget(rowW);
        }
        paramForm_->addRow(padMatrix);
    }

    // Syntetika-Studio EuclideanSequencer ("euclidean_sequencer") Initial States 1..4 + Randomize bar
    if (node->type == "euclidean_sequencer") {
        auto* eucBar = new QWidget(this);
        auto* eucLayout = new QHBoxLayout(eucBar);
        eucLayout->setContentsMargins(0, 0, 0, 4);
        eucLayout->setSpacing(3);
        for (int st = 0; st < 4; ++st) {
            auto* stBtn = new QPushButton(QStringLiteral("Preset %1").arg(st + 1), eucBar);
            stBtn->setFixedHeight(22);
            ui::applyStoredStyle(stBtn, QStringLiteral(
                "QPushButton{background:#181B1E;border:1px solid #2E3338;"
                "color:#D8D8DC;font-size:9px;font-weight:600;padding:1px 5px;}"
                "QPushButton:hover{border-color:#B18CFF;color:#FFFFFF;}"));
            connect(stBtn, &QPushButton::clicked, this, [this, id = node->id, st] {
                if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                    core::EuclideanSequencerEngine eng;
                    eng.configure(core::euclideanSequencerConfigFromJson(target->params));
                    eng.applyInitialState(st);
                    for (int r = 0; r < core::kNumEuclideanRings; ++r) {
                        const auto& rc = eng.config().rings[static_cast<size_t>(r)];
                        target->params["steps" + std::to_string(r)] = static_cast<float>(rc.steps);
                        target->params["onsets" + std::to_string(r)] = static_cast<float>(rc.onsets);
                        target->params["rotation" + std::to_string(r)] =
                            static_cast<float>(rc.rotation);
                    }
                }
                canvas_->notify();
                refreshNodePanel();
            });
            eucLayout->addWidget(stBtn, 1);
        }
        auto* rndBtn = new QPushButton(QStringLiteral("Randomize"), eucBar);
        rndBtn->setFixedHeight(22);
        ui::applyStoredStyle(rndBtn, QStringLiteral(
            "QPushButton{background:#2A1F3D;border:1px solid #B18CFF;"
            "color:#E6D8FF;font-size:9px;font-weight:600;padding:1px 6px;}"
            "QPushButton:hover{color:#FFFFFF;}"));
        connect(rndBtn, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id)) {
                const int curSeed = static_cast<int>(target->params.value("seed", 1.0f));
                const int nextSeed = (curSeed % 9998) + 1;
                target->params["seed"] = static_cast<float>(nextSeed);
                core::EuclideanSequencerEngine eng;
                eng.configure(core::euclideanSequencerConfigFromJson(target->params));
                eng.randomize(static_cast<uint32_t>(nextSeed));
                for (int r = 0; r < core::kNumEuclideanRings; ++r) {
                    const auto& rc = eng.config().rings[static_cast<size_t>(r)];
                    target->params["steps" + std::to_string(r)] = static_cast<float>(rc.steps);
                    target->params["onsets" + std::to_string(r)] = static_cast<float>(rc.onsets);
                    target->params["rotation" + std::to_string(r)] = static_cast<float>(rc.rotation);
                }
            }
            canvas_->notify();
            refreshNodePanel();
        });
        eucLayout->addWidget(rndBtn, 1);
        paramForm_->addRow(eucBar);
    }

    bool timelineLinked = false;
    uint32_t timelineDriverId = 0;
    if (node->type == "media.video") {
        const core::NodeGraph& graphNow = canvas_->activeGraph();
        for (const core::NodeGraphCable& cable : graphNow.cables) {
            if (cable.to != node->id || cable.to_port != "timeline" ||
                cable.from_port != "timeline")
                continue;
            const core::NodeGraphNode* from = graphNow.findNode(cable.from);
            if (from && from->type == "media.audio") {
                timelineLinked = true;
                timelineDriverId = from->id;
                break;
            }
        }
        auto* timelineRow = new QWidget(this);
        auto* timelineLayout = new QHBoxLayout(timelineRow);
        timelineLayout->setContentsMargins(0, 0, 0, 2);
        timelineLayout->setSpacing(4);
        auto* timelineStatus =
            new QLabel(timelineLinked
                           ? QStringLiteral("Linked to Media Audio #%1").arg(timelineDriverId)
                           : QStringLiteral("Free-running (not linked)"),
                       timelineRow);
        timelineStatus->setWordWrap(true);
        ui::applyStoredStyle(timelineStatus,
                             timelineLinked ? QStringLiteral("color:#5CE1FF;font-size:10px;font-weight:600;")
                                            : QStringLiteral("color:#FFB020;font-size:10px;font-weight:600;"));
        timelineLayout->addWidget(timelineStatus, 1);
        const uint32_t videoId = node->id;
        if (timelineLinked) {
            auto* selectBtn = new QPushButton(QStringLiteral("Select"), timelineRow);
            selectBtn->setFixedHeight(22);
            selectBtn->setToolTip(QStringLiteral("Select the Media Audio node driving this video timeline"));
            connect(selectBtn, &QPushButton::clicked, this, [this, timelineDriverId] {
                canvas_->selectNode(timelineDriverId);
                refreshNodePanel();
            });
            timelineLayout->addWidget(selectBtn);
            auto* unlinkBtn = new QPushButton(QStringLiteral("Disconnect"), timelineRow);
            unlinkBtn->setFixedHeight(22);
            unlinkBtn->setToolTip(QStringLiteral("Detach the timeline: video will run free independently"));
            connect(unlinkBtn, &QPushButton::clicked, this, [this, videoId] {
                canvas_->clearTimelineLink(videoId);
                refreshNodePanel();
            });
            timelineLayout->addWidget(unlinkBtn);
        } else {
            uint32_t candidateAudio = 0;
            for (const core::NodeGraphNode& n : canvas_->activeGraph().nodes)
                if (n.type == "media.audio") {
                    candidateAudio = n.id;
                    break;
                }
            if (candidateAudio != 0) {
                auto* linkBtn = new QPushButton(QStringLiteral("Connect timeline"), timelineRow);
                linkBtn->setFixedHeight(22);
                linkBtn->setToolTip(QStringLiteral("Follow the Media Audio node's timeline, loop, pause, reverse and warp"));
                connect(linkBtn, &QPushButton::clicked, this, [this, videoId, candidateAudio] {
                    canvas_->setTimelineLink(videoId, candidateAudio);
                    refreshNodePanel();
                });
                timelineLayout->addWidget(linkBtn);
            }
        }
        paramForm_->addRow(QStringLiteral("Timeline"), timelineRow);
        if (!timelineLinked) {
            auto* hint = new QLabel(
                QStringLiteral("No timeline cable: video plays on its own clock. Connect "
                               "media.audio.timeline to follow audio (warp, loop, pause, reverse)."),
                this);
            hint->setWordWrap(true);
            ui::applyStoredStyle(hint, QStringLiteral("color:#6E7378;font-size:10px;"));
            paramForm_->addRow(QString(), hint);
        }
    }
    const bool dimVideoTransport = node->type == "media.video" && timelineLinked;
    auto dimIfLinkedVideo = [&](QWidget* w, const std::string& key) {
        if (!dimVideoTransport || !w) return;
        static const char* const kTransportKeys[] = {
            "in_point", "out_point", "cue_point", "play_mode", "direction",
            "transport_mode", "speed", "bpm_multiplier", "beat_loop", "beats",
            "pitch", "stretch_mode"};
        for (const char* k : kTransportKeys) {
            if (key == k) {
                w->setEnabled(false);
                w->setToolTip(QStringLiteral("Follows Media Audio timeline (disconnect the timeline cable to override)"));
                break;
            }
        }
    };
    for (const core::NodeParamSpec& param : spec->params) {
        if (node->type == "sequencer") {
            // Mode-aware parameter visibility: keep the inspector focused on controls relevant
            // to the active mode while keeping the underlying node ports stable.
            if (param.key == "mode" || param.key == "lock_rhythm" ||
                param.key == "lock_pitch" || param.key == "lock_mod") {
                continue; // already shown in the segmented top bars
            }
            if (activeSeqMode == "drum" &&
                (param.key == "scale" || param.key == "root_note" ||
                 param.key == "pitch_min" || param.key == "pitch_max" ||
                 param.key == "pitch_steps" || param.key == "mod_steps")) {
                continue;
            }
            if ((activeSeqMode == "bassline" || activeSeqMode == "melody") &&
                (param.key == "pitch_steps" || param.key == "mod_steps")) {
                continue;
            }
        }
        const core::json& params = node->params;
        // glTF animation clip uses its own named combo box below instead of a raw float row.
        if (node->type == "gltf_mesh" && param.key == "animation") continue;
        // Every row can be pinned: pinned parameters appear in the clip panel as sliders
        // with the full modulation drawer.
        auto* label = new QWidget(this);
        auto* labelLayout = new QHBoxLayout(label);
        labelLayout->setContentsMargins(0, 0, 0, 0);
        labelLayout->setSpacing(4);
        auto* pin = new QToolButton(label);
        pin->setCheckable(true);
        pin->setChecked(canvas_->activeGraph().isExposed(node->id, param.key));
        pin->setFixedSize(13, 13);
        pin->setCursor(Qt::PointingHandCursor);
        pin->setToolTip(QStringLiteral("Show this parameter in the Clip panel"));
        ui::applyStoredStyle(pin, QStringLiteral(
            "QToolButton{border:1px solid #3A3F44;border-radius:6px;background:#1B1E21;}"
            "QToolButton:hover{border-color:#80FFD2;}"
            "QToolButton:checked{background:#80FFD2;border-color:#80FFD2;}"));
        connect(pin, &QToolButton::toggled, this,
                [this, id = node->id, key = param.key](bool on) {
                    canvas_->activeGraph().setExposed(id, key, on);
                    canvas_->notify();
                });
        auto* labelText = new QLabel(QString::fromStdString(param.label), label);
        ui::applyStoredStyle(labelText, QStringLiteral("color:#8E8E93;font-size:10px;"));
        labelLayout->addWidget(pin);
        labelLayout->addWidget(labelText, 1);
        if (param.type == core::NodeParamSpec::Type::Float) {
            auto* slider = new ParamSlider(
                this, param.minimum, param.maximum,
                params.value(param.key, param.default_value), param.default_value,
                [this, id = node->id, key = param.key](double value) {
                    if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                        target->params[key] = value;
                    canvas_->notify();
                });
            slider->setObjectName(
                QStringLiteral("param_%1").arg(QString::fromStdString(param.key)));
            slider->setOnDragBegin([this] { beginHistoryGroup(); });
            slider->setOnDragEnd([this] { endHistoryGroup(); });
            paramForm_->addRow(label, slider);
            dimIfLinkedVideo(slider, param.key);
        } else if (param.type == core::NodeParamSpec::Type::Bool) {
            auto* check = new QCheckBox(this);
            check->setObjectName(
                QStringLiteral("param_%1").arg(QString::fromStdString(param.key)));
            check->setChecked(params.value(param.key, param.default_bool));
            ui::applyStoredStyle(check, QStringLiteral(
                "QCheckBox{color:#D8D8D8;font-size:10px;spacing:6px;}"
                "QCheckBox::indicator{width:26px;height:13px;border-radius:6px;"
                "background:#26292C;border:1px solid #343638;}"
                "QCheckBox::indicator:checked{background:#3E9E88;border:1px solid #4FB79E;}"));
            check->setToolTip(QStringLiteral("Right-click resets to %1")
                                  .arg(param.default_bool ? QStringLiteral("on")
                                                          : QStringLiteral("off")));
            connect(check, &QCheckBox::toggled, this,
                    [this, id = node->id, key = param.key](bool value) {
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                            target->params[key] = value;
                        canvas_->notify();
                    });
            check->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(check, &QWidget::customContextMenuRequested, this,
                    [this, check, id = node->id, key = param.key,
                     fallback = param.default_bool](const QPoint&) {
                        check->setChecked(fallback);
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                            target->params[key] = fallback;
                        canvas_->notify();
                    });
            paramForm_->addRow(label, check);
            dimIfLinkedVideo(check, param.key);
        } else if (param.type == core::NodeParamSpec::Type::Choice) {
            auto* combo = new QComboBox(this);
            combo->setObjectName(
                QStringLiteral("param_%1").arg(QString::fromStdString(param.key)));
            for (const std::string& choice : param.choices)
                combo->addItem(QString::fromStdString(choice));
            const QString current = QString::fromStdString(
                params.value(param.key, param.default_text));
            combo->setCurrentText(current);
            connect(combo, &QComboBox::currentTextChanged, this,
                    [this, id = node->id, key = param.key](const QString& value) {
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                            target->params[key] = value.toStdString();
                        canvas_->notify();
                    });
            combo->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(combo, &QWidget::customContextMenuRequested, this,
                    [this, combo, id = node->id, key = param.key,
                     fallback = param.default_text](const QPoint&) {
                        const QString text = QString::fromStdString(fallback);
                        combo->setCurrentText(text);
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                            target->params[key] = fallback;
                        canvas_->notify();
                    });
            paramForm_->addRow(label, combo);
            dimIfLinkedVideo(combo, param.key);
        } else if (param.type == core::NodeParamSpec::Type::Text) {
            const QString value = QString::fromStdString(
                params.value(param.key, param.default_text));
            const QString name =
                QStringLiteral("param_%1").arg(QString::fromStdString(param.key));
            const bool mediaAssetParam =
                param.key == "asset" &&
                (node->type == "media.video" || node->type == "media.audio" ||
                 node->type == "media_clip");
            if (mediaAssetParam) {
                // Clickable asset picker for media lanes: the Asset row opens a file dialog
                // instead of asking the user to type/paste a path (drag-drop still works).
                const bool audioOnly = node->type == "media.audio";
                auto* pick = new QPushButton(this);
                pick->setObjectName(name);
                pick->setCursor(Qt::PointingHandCursor);
                pick->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                const QString fileName = value.isEmpty() ? QString() : QFileInfo(value).fileName();
                if (fileName.isEmpty()) {
                    pick->setText(audioOnly ? QStringLiteral("Click to pick audio...")
                                            : (node->type == "media.video"
                                                   ? QStringLiteral("Click to pick video...")
                                                   : QStringLiteral("Click to pick media...")));
                } else {
                    pick->setText(QStringLiteral("%1  (click to change)").arg(fileName));
                }
                pick->setToolTip(
                    value.isEmpty()
                        ? QStringLiteral("Click to pick a media file")
                        : QStringLiteral("%1\nClick to pick a different file").arg(value));
                ui::applyStoredStyle(pick, QStringLiteral(
                    "QPushButton{background:#18262B;color:#CFEFF3;border:1px solid #2F4E57;"
                    "padding:3px 6px;font-size:10px;text-align:left;}"
                    "QPushButton:hover{background:#1F3540;border-color:#5CE1FF;color:#FFFFFF;}"));
                connect(pick, &QPushButton::clicked, this,
                        [this, id = node->id] { chooseMediaAsset(id); });
                paramForm_->addRow(label, pick);
            } else if (param.key == "font") {
                auto* fonts = new QFontComboBox(this);
                fonts->setObjectName(name);
                fonts->setCurrentFont(QFont(value));
                ui::applyStoredStyle(fonts, QStringLiteral(
                    "QFontComboBox{background:#1B1C1D;color:#D8D8D8;border:1px solid #343638;"
                    "padding:2px 6px;font-size:11px;}"));
                connect(fonts, &QFontComboBox::currentFontChanged, this,
                        [this, id = node->id, key = param.key](const QFont& chosen) {
                            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                                target->params[key] = chosen.family().toStdString();
                            canvas_->notify();
                        });
                fonts->setContextMenuPolicy(Qt::CustomContextMenu);
                connect(fonts, &QWidget::customContextMenuRequested, this,
                        [this, fonts, id = node->id, key = param.key,
                         fallback = param.default_text](const QPoint&) {
                            fonts->setCurrentFont(QFont(QString::fromStdString(fallback)));
                            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                                target->params[key] = fallback;
                            canvas_->notify();
                        });
                paramForm_->addRow(label, fonts);
                dimIfLinkedVideo(fonts, param.key);
            } else {
                auto* edit = new QLineEdit(value, this);
                edit->setObjectName(name);
                ui::applyStoredStyle(edit, QStringLiteral(
                    "QLineEdit{background:#0F1113;color:#E4E7EA;border:1px solid #343638;"
                    "padding:2px 4px;font-size:11px;}"
                    "QLineEdit:focus{border:1px solid #80FFD2;}"));
                connect(edit, &QLineEdit::editingFinished, this,
                        [this, edit, id = node->id, key = param.key] {
                            if (core::NodeGraphNode* target =
                                    canvas_->activeGraph().findNode(id))
                                target->params[key] = edit->text().toStdString();
                            canvas_->notify();
                        });
                edit->setContextMenuPolicy(Qt::CustomContextMenu);
                connect(edit, &QWidget::customContextMenuRequested, this,
                        [this, edit, id = node->id, key = param.key,
                         fallback = param.default_text](const QPoint&) {
                            edit->setText(QString::fromStdString(fallback));
                            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                                target->params[key] = fallback;
                            canvas_->notify();
                        });
                paramForm_->addRow(label, edit);
                dimIfLinkedVideo(edit, param.key);
            }
        } else {
            const QString value = QString::fromStdString(
                params.value(param.key, param.default_text));
            auto* button = new QPushButton(value, this);
            button->setObjectName(
                QStringLiteral("param_%1").arg(QString::fromStdString(param.key)));
            button->setStyleSheet(QStringLiteral(
                "QPushButton{background:%1;color:%2;border:1px solid #444;"
                "padding:3px;}")
                                      .arg(value, readableOn(value)));
            connect(button, &QPushButton::clicked, this,
                    [this, button, id = node->id, key = param.key, value] {
                        const QColor chosen = QColorDialog::getColor(QColor(value), this);
                        if (!chosen.isValid()) return;
                        const QString text = chosen.name();
                        button->setText(text);
                        button->setStyleSheet(QStringLiteral(
                                                  "QPushButton{background:%1;color:%2;"
                                                  "border:1px solid #444;"
                                                  "padding:3px;}")
                                                  .arg(text, readableOn(text)));
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                            target->params[key] = text.toStdString();
                        canvas_->notify();
                    });
            button->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(button, &QWidget::customContextMenuRequested, this,
                    [this, button, id = node->id, key = param.key,
                     fallback = param.default_text](const QPoint&) {
                        const QString text = QString::fromStdString(fallback);
                        button->setText(text);
                        button->setStyleSheet(QStringLiteral(
                                                  "QPushButton{background:%1;color:%2;"
                                                  "border:1px solid #444;"
                                                  "padding:3px;}")
                                                  .arg(text, readableOn(text)));
                        if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                            target->params[key] = fallback;
                        canvas_->notify();
                    });
            paramForm_->addRow(label, button);
            dimIfLinkedVideo(button, param.key);
        }
    }

    if (node->type == "image") {
        const QString path = node->data.is_object()
                                 ? QString::fromStdString(
                                       node->data.value("path", std::string()))
                                 : QString();
        auto* choose = new QPushButton(QStringLiteral("Choose image..."), this);
        ui::applyStoredStyle(choose, QStringLiteral(
            "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
            "padding:3px 8px;}"
            "QPushButton:hover{background:#262829;}"));
        connect(choose, &QPushButton::clicked, this,
                [this, id = node->id] { chooseImage(id); });
        paramForm_->addRow(QStringLiteral("Picture"), choose);
        auto* name = new QLabel(path.isEmpty() ? QStringLiteral("(none)")
                                               : QFileInfo(path).fileName(),
                                this);
        ui::applyStoredStyle(name, QStringLiteral("color:#8E8E93;font-size:10px;"));
        name->setWordWrap(true);
        paramForm_->addRow(QString(), name);
    }

    auto appendGltfPbrInfo = [&](const core::NodeGraphNode& src, const QString& title) {
#if defined(RONA_HAVE_3D)
        if (!core::engine3DEnabled()) return;
        QString p;
        if (const auto it = src.params.find("path");
            it != src.params.end() && it->is_string())
            p = QString::fromStdString(it->get<std::string>());
        if (p.isEmpty() || !QFileInfo::exists(p)) return;
        auto intParam = [&](const char* key) {
            const auto it = src.params.find(key);
            return it != src.params.end() && it->is_number()
                       ? static_cast<int>(std::lround(it->get<double>()))
                       : 0;
        };
        rona::engine3d::GltfMaterialInfo info;
        if (!rona::engine3d::queryGltfMaterialInfo(p.toStdString(), intParam("mesh_index"),
                                                   intParam("primitive_index"), info) ||
            !info.valid)
            return;
        auto addInfoRow = [&](const QString& label, const QString& value) {
            auto* valueLabel = new QLabel(value, this);
            ui::applyStoredStyle(valueLabel, QStringLiteral("color:#C8CCD2;font-size:10px;"));
            valueLabel->setWordWrap(true);
            paramForm_->addRow(label, valueLabel);
        };
        auto* header = new QLabel(title, this);
        ui::applyStoredStyle(header, QStringLiteral("color:#FFB86B;font-size:10px;"));
        paramForm_->addRow(QString(), header);
        addInfoRow(QStringLiteral("Material"),
                   info.name.empty() ? QStringLiteral("(unnamed)")
                                     : QString::fromStdString(info.name));
        auto colorHex = [](const rona::engine3d::Color& c) {
            const QColor qc = QColor::fromRgbF(qBound(0.0f, c.r, 1.0f), qBound(0.0f, c.g, 1.0f),
                                               qBound(0.0f, c.b, 1.0f));
            return qc.name();
        };
        addInfoRow(QStringLiteral("Base Color"),
                   QStringLiteral("%1  alpha %2")
                       .arg(colorHex(info.baseColor))
                       .arg(info.opacity, 0, 'f', 2));
        addInfoRow(QStringLiteral("Metallic / Roughness"),
                   QStringLiteral("%1 / %2")
                       .arg(info.metallic, 0, 'f', 2)
                       .arg(info.roughness, 0, 'f', 2));
        addInfoRow(QStringLiteral("Emissive"),
                   QStringLiteral("%1, %2, %3")
                       .arg(info.emissive.r, 0, 'f', 2)
                       .arg(info.emissive.g, 0, 'f', 2)
                       .arg(info.emissive.b, 0, 'f', 2));
        auto mapStatus = [](bool has, int w, int h, const QString& suffix = QString()) {
            return has ? QStringLiteral("OK  %1x%2%3").arg(w).arg(h).arg(suffix)
                       : QStringLiteral("- (none)");
        };
        addInfoRow(QStringLiteral("Base Color Map"),
                   mapStatus(info.hasBaseColorTexture, info.baseColorWidth,
                             info.baseColorHeight));
        addInfoRow(QStringLiteral("Metallic-Roughness Map"),
                   mapStatus(info.hasMetallicRoughnessTexture, info.metallicRoughnessWidth,
                             info.metallicRoughnessHeight));
        addInfoRow(QStringLiteral("Normal Map"),
                   mapStatus(info.hasNormalTexture, info.normalWidth, info.normalHeight,
                             QStringLiteral("  scale %1").arg(info.normalScale, 0, 'f', 2)));
        addInfoRow(QStringLiteral("Occlusion Map"),
                   mapStatus(info.hasOcclusionTexture, info.occlusionWidth,
                             info.occlusionHeight,
                             QStringLiteral("  strength %1")
                                 .arg(info.occlusionStrength, 0, 'f', 2)));
        addInfoRow(QStringLiteral("Emissive Map"),
                   mapStatus(info.hasEmissiveTexture, info.emissiveWidth,
                             info.emissiveHeight));
#endif
    };

    auto appendGltfAnimationInfo = [&](const core::NodeGraphNode& src) {
#if defined(RONA_HAVE_3D)
        if (!core::engine3DEnabled()) return;
        QString p;
        if (const auto it = src.params.find("path");
            it != src.params.end() && it->is_string())
            p = QString::fromStdString(it->get<std::string>());
        if (p.isEmpty() || !QFileInfo::exists(p)) return;
        std::vector<rona::engine3d::GltfAnimationInfo> clips;
        if (!rona::engine3d::queryGltfAnimations(p.toStdString(), clips)) return;
        auto* header = new QLabel(QStringLiteral("Animations (glTF)"), this);
        ui::applyStoredStyle(header, QStringLiteral("color:#5CE1FF;font-size:10px;"));
        paramForm_->addRow(QString(), header);
        if (clips.empty()) {
            auto* none = new QLabel(
                QStringLiteral("No animation clips in this file (static export)"), this);
            ui::applyStoredStyle(none, QStringLiteral("color:#FFB86B;font-size:10px;"));
            none->setWordWrap(true);
            paramForm_->addRow(QString(), none);
            return;
        }
        int currentClip = 0;
        if (const auto it = src.params.find("animation");
            it != src.params.end() && it->is_number())
            currentClip = static_cast<int>(std::lround(it->get<double>()));
        auto* clipCombo = new QComboBox(this);
        clipCombo->setObjectName(QStringLiteral("param_gltf_animation_combo"));
        ui::applyStoredStyle(clipCombo, QStringLiteral(
            "QComboBox{background:#1B1C1D;color:#D8D8D8;border:1px solid #343638;"
            "padding:2px 6px;font-size:11px;}"
            "QComboBox QAbstractItemView{background:#1B1C1D;color:#D8D8D8;"
            "selection-background-color:#2A4A47;}"));
        clipCombo->addItem(QStringLiteral("Rest Pose (-1)"), -1);
        int selectedIndex = 0;
        for (size_t i = 0; i < clips.size(); ++i) {
            const QString label = QStringLiteral("%1  %2  (%3s)")
                                      .arg(i)
                                      .arg(QString::fromStdString(clips[i].name))
                                      .arg(clips[i].duration, 0, 'f', 2);
            clipCombo->addItem(label, static_cast<int>(i));
            if (static_cast<int>(i) == currentClip)
                selectedIndex = static_cast<int>(i) + 1;
        }
        clipCombo->setCurrentIndex(selectedIndex);
        connect(clipCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, id = node->id, clipCombo](int index) {
                    if (index < 0) return;
                    core::NodeGraphNode* target = canvas_->activeGraph().findNode(id);
                    if (!target) return;
                    const int clip = clipCombo->itemData(index).toInt();
                    target->params["animation"] = static_cast<double>(clip);
                    canvas_->notify();
                });
        auto* clipLabel = new QWidget(this);
        auto* clipLabelLayout = new QHBoxLayout(clipLabel);
        clipLabelLayout->setContentsMargins(0, 0, 0, 0);
        clipLabelLayout->setSpacing(4);
        auto* clipPin = new QToolButton(clipLabel);
        clipPin->setCheckable(true);
        clipPin->setChecked(canvas_->activeGraph().isExposed(src.id, "animation"));
        clipPin->setFixedSize(13, 13);
        clipPin->setCursor(Qt::PointingHandCursor);
        clipPin->setToolTip(QStringLiteral("Show this animation clip selector in the Clip panel"));
        ui::applyStoredStyle(clipPin, QStringLiteral(
            "QToolButton{border:1px solid #3A3F44;border-radius:6px;background:#1B1E21;}"
            "QToolButton:hover{border-color:#80FFD2;}"
            "QToolButton:checked{background:#80FFD2;border-color:#80FFD2;}"));
        connect(clipPin, &QToolButton::toggled, this,
                [this, id = src.id](bool on) {
                    canvas_->activeGraph().setExposed(id, "animation", on);
                    canvas_->notify();
                });
        auto* clipLabelText = new QLabel(QStringLiteral("Clip"), clipLabel);
        ui::applyStoredStyle(clipLabelText, QStringLiteral("color:#8E8E93;font-size:10px;"));
        clipLabelLayout->addWidget(clipPin);
        clipLabelLayout->addWidget(clipLabelText, 1);
        paramForm_->addRow(clipLabel, clipCombo);
        auto* count = new QLabel(
            QStringLiteral("%1 clip(s) embedded in file").arg(clips.size()), this);
        ui::applyStoredStyle(count, QStringLiteral("color:#8E8E93;font-size:10px;"));
        paramForm_->addRow(QString(), count);
#endif
    };

    if (node->type == "gltf_mesh") {
        QString path;
        if (const auto it = node->params.find("path");
            it != node->params.end() && it->is_string())
            path = QString::fromStdString(it->get<std::string>());
        auto* choose = new QPushButton(QStringLiteral("Choose glTF/GLB..."), this);
        ui::applyStoredStyle(choose, QStringLiteral(
            "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
            "padding:3px 8px;}"
            "QPushButton:hover{background:#262829;}"));
        connect(choose, &QPushButton::clicked, this, [this, id = node->id, path] {
            const QString startDir = path.isEmpty() ? QString() : QFileInfo(path).absolutePath();
            const QString file = QFileDialog::getOpenFileName(
                this, QStringLiteral("Choose glTF / GLB model"), startDir,
                QStringLiteral("glTF / GLB (*.glb *.gltf);;All files (*)"));
            if (file.isEmpty()) return;
            core::NodeGraphNode* target = canvas_->activeGraph().findNode(id);
            if (!target) return;
            target->params["path"] =
                QDir::fromNativeSeparators(file).toStdString();
            refreshNodePanel();
            canvas_->notify();
        });
        paramForm_->addRow(QStringLiteral("Model"), choose);
        auto* name = new QLabel(
            path.isEmpty() ? QStringLiteral("(none)") : QFileInfo(path).fileName(), this);
        ui::applyStoredStyle(name, QStringLiteral("color:#8E8E93;font-size:10px;"));
        name->setWordWrap(true);
        paramForm_->addRow(QString(), name);
        appendGltfPbrInfo(*node, QStringLiteral("PBR Material (glTF)"));
        appendGltfAnimationInfo(*node);
    }

    if (node->type == "material3d") {
        const core::NodeGraphNode* gltfSource = nullptr;
        for (const core::NodeGraphCable& cable : canvas_->activeGraph().cables) {
            if (cable.to != node->id || cable.to_port != "base") continue;
            const core::NodeGraphNode* source = canvas_->activeGraph().findNode(cable.from);
            if (source && source->type == "gltf_mesh") gltfSource = source;
            break;
        }
        if (gltfSource)
            appendGltfPbrInfo(*gltfSource, QStringLiteral("Base Material (glTF PBR)"));
    }

    if (node->type == "svg") {
        auto* edit = new QPushButton(QStringLiteral("Edit SVG..."), this);
        auto* import = new QPushButton(QStringLiteral("Import SVG..."), this);
        connect(edit, &QPushButton::clicked, this, [this, id = node->id] { editSvg(id); });
        connect(import, &QPushButton::clicked, this, [this, id = node->id] { importSvg(id); });
        paramForm_->addRow(QStringLiteral("Document"), edit);
        paramForm_->addRow(QString(), import);
        const bool loaded = node->data.is_object() && node->data.contains("svg_document");
        auto* stateLabel = new QLabel(
            loaded ? QStringLiteral("SVG document loaded") : QStringLiteral("No SVG document"),
            this);
        ui::applyStoredStyle(stateLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        stateLabel->setWordWrap(true);
        paramForm_->addRow(QString(), stateLabel);
        auto* hint = new QLabel(
            QStringLiteral("SMIL animations (animateTransform / animate) play with the "
                           "clip clock. Use an Animation Transform node for extra keyframed "
                           "motion."),
            this);
        ui::applyStoredStyle(hint, QStringLiteral("color:#6E7378;font-size:10px;"));
        hint->setWordWrap(true);
        paramForm_->addRow(QString(), hint);
    }

    if (node->type == "animation_transform") {
        auto* animate = new QPushButton(QStringLiteral("Edit Animation..."), this);
        connect(animate, &QPushButton::clicked, this,
                [this, id = node->id] { openNodeAnimation(id); });
        paramForm_->addRow(QStringLiteral("Timeline"), animate);
        const core::NodeAnimation animation =
            node->data.is_object() && node->data.contains("animation")
                ? core::nodeAnimationFromJson(node->data["animation"])
                : core::NodeAnimation{};
        int keyCount = 0;
        for (const core::NodeAnimationTrack& track : animation.tracks)
            keyCount += static_cast<int>(track.keys.size());
        auto* stateLabel = new QLabel(
            keyCount > 0
                ? QStringLiteral("Animation active · %1 keyframes · %2 s%3")
                      .arg(keyCount)
                      .arg(animation.duration, 0, 'f', 2)
                      .arg(animation.loop ? QStringLiteral(" · loop") : QString())
                : QStringLiteral("No animation keyframes"),
            this);
        ui::applyStoredStyle(stateLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        stateLabel->setWordWrap(true);
        paramForm_->addRow(QString(), stateLabel);
        auto* hint = new QLabel(
            QStringLiteral("Transform sliders set the base pose. Once a property has a "
                           "keyframe track it follows the keys; edit keys in Edit Animation."),
            this);
        ui::applyStoredStyle(hint, QStringLiteral("color:#6E7378;font-size:10px;"));
        hint->setWordWrap(true);
        paramForm_->addRow(QString(), hint);
    }

    if (node->type == "midi_out" || node->type == "midi_clock_out") {
        auto* device = new QComboBox(this);
        device->addItem(QStringLiteral("(no device)"), QString());
        const std::vector<std::string> devices = MidiOutput::instance().devices();
        const QString saved = node->data.is_object()
                                  ? QString::fromStdString(
                                        node->data.value("device", std::string()))
                                  : QString();
        for (const std::string& name : devices) {
            const QString label = QString::fromStdString(name);
            device->addItem(label, label);
            if (label == saved) device->setCurrentIndex(device->count() - 1);
        }
        connect(device, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, device, id = node->id](int) {
                    if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                        target->data["device"] =
                            device->currentData().toString().toStdString();
                    canvas_->notify();
                });
        paramForm_->addRow(QStringLiteral("MIDI device"), device);
    }

    if (node->type == "media.audio" && onEditAudio_) {
        auto* warp = new QPushButton(QStringLiteral("Edit Warp / Audio..."), this);
        const uint32_t audioNodeId = node->id;
        connect(warp, &QPushButton::clicked, this, [this, audioNodeId] {
            if (onEditAudio_) onEditAudio_(audioNodeId);
        });
        paramForm_->addRow(QStringLiteral("Audio Editor"), warp);
    }

    if (node->type == "midi_clip") {
        auto* import = new QPushButton(QStringLiteral("Import MIDI..."), this);
        connect(import, &QPushButton::clicked, this,
                [this, id = node->id] { importMidi(id); });
        paramForm_->addRow(QStringLiteral("Composition"), import);

        auto* clear = new QPushButton(QStringLiteral("Clear notes"), this);
        connect(clear, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->activeGraph().findNode(id))
                target->data["notes"] = core::json::array();
            canvas_->notify();
            refreshNodePanel();
        });
        paramForm_->addRow(QString(), clear);

        if (onEditMidi_) {
            auto* editMidi = new QPushButton(QStringLiteral("Edit MIDI..."), this);
            connect(editMidi, &QPushButton::clicked, this, [this] {
                if (onEditMidi_) onEditMidi_();
            });
            paramForm_->addRow(QStringLiteral("MIDI Editor"), editMidi);
        }

        auto* addInstrument =
            new QPushButton(QStringLiteral("Add Clip Instrument (Synth)"), this);
        connect(addInstrument, &QPushButton::clicked, this, [this, id = node->id] {
            core::MidiClipData midiData;
            if (const core::NodeGraphNode* midiNode = canvas_->activeGraph().findNode(id)) {
                if (midiNode->data.is_object()) {
                    const auto it = midiNode->data.find("midi_clip");
                    if (it != midiNode->data.end() && it->is_object()) {
                        try {
                            midiData = it->get<core::MidiClipData>();
                        } catch (...) {
                        }
                    }
                }
            }
            if (core::addClipInstrumentToGraph(canvas_->activeGraph(), "synth",
                                               &midiData)) {
                canvas_->notify();
                refreshNodePanel();
            }
        });
        paramForm_->addRow(QStringLiteral("Instrument"), addInstrument);
        auto* hint = new QLabel(
            QStringLiteral("Clip Instrument plays this MIDI inside the clip and detaches the "
                           "default route to the Layer Instrument. You can re-add the "
                           "MIDI -> Clip Output (midi) wire for split routing."),
            this);
        ui::applyStoredStyle(hint, QStringLiteral("color:#6E7378;font-size:10px;"));
        hint->setWordWrap(true);
        paramForm_->addRow(QString(), hint);
    }
}

void NodeEditorWindow::importSvg(uint32_t nodeId) {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import SVG"), QString(), QStringLiteral("SVG files (*.svg)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, QStringLiteral("Import SVG"),
                             QStringLiteral("Could not read the SVG file."));
        return;
    }
    const QString document = QString::fromUtf8(file.readAll());
    QSvgRenderer validator(document.toUtf8());
    if (!validator.isValid()) {
        QMessageBox::warning(this, QStringLiteral("Import SVG"),
                             QStringLiteral("The SVG document is invalid or unsupported."));
        return;
    }
    if (core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId)) {
        if (!node->data.is_object()) node->data = core::json::object();
        node->data["svg_document"] = document.toStdString();
        node->data["svg_path"] = path.toStdString();
        ensureSvgOutput(nodeId);
        canvas_->notify();
        refreshNodePanel();
    }
}

void NodeEditorWindow::editSvg(uint32_t nodeId) {
    core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId);
    if (!node) return;
    if (!node->data.is_object()) node->data = core::json::object();

    // The live file is what the renderer and the external browser editor have been
    // working on, so it wins over the embedded svg_document copy. Overwriting it with
    // the older embedded copy would reset the user's edits to the default drawing.
    QString document;
    const QString currentPath =
        QString::fromStdString(node->data.value("svg_path", std::string()));
    if (!currentPath.isEmpty()) {
        QFile currentFile(currentPath);
        if (currentFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QString candidate = QString::fromUtf8(currentFile.readAll());
            QSvgRenderer validator(candidate.toUtf8());
            if (validator.isValid()) document = candidate;
        }
    }
    if (document.isEmpty()) {
        const QString embedded =
            QString::fromStdString(node->data.value("svg_document", std::string()));
        QSvgRenderer validator(embedded.toUtf8());
        if (!embedded.isEmpty() && validator.isValid()) document = embedded;
    }
    if (document.isEmpty()) {
        document = QStringLiteral(
            "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1280 720\">"
            "<rect width=\"1280\" height=\"720\" fill=\"#101314\"/>"
            "<circle cx=\"640\" cy=\"360\" r=\"190\" fill=\"#80FFD2\" stroke=\"#FF2E93\" stroke-width=\"18\"/>"
            "</svg>");
    }

    // The production SVG editor runs in the external SVG-Edit MIT browser build. Keep a
    // per-node live file and let the RONA renderer follow its modification time.
    const QString liveFile = QDir(svgLiveEditorDir())
                                 .filePath(QStringLiteral("node-%1.svg").arg(nodeId));
    if (!writeLiveSvgFile(liveFile, document, this)) return;
    node->data["svg_document"] = document.toStdString();
    node->data["svg_path"] = liveFile.toStdString();
    ensureSvgOutput(nodeId);
    canvas_->notify();
    refreshNodePanel();
    launchSvgLiveEditor(liveFile, this);
}

void NodeEditorWindow::openNodeAnimation(uint32_t nodeId) {
    if (!canvas_) return;
    core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId);
    if (!node || node->type != "animation_transform") return;
    if (animationDialog_) {
        animationDialog_->close();
        animationDialog_ = nullptr;
    }
    auto* dialog = new AnimationDialog(canvas_, nodeId, this);
    animationDialog_ = dialog;
    connect(dialog, &QObject::destroyed, this, [this] { animationDialog_ = nullptr; });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void NodeEditorWindow::ensureSvgOutput(uint32_t nodeId) {
    if (!canvas_) return;
    uint32_t outputId = 0;
    for (const auto& candidate : canvas_->activeGraph().nodes)
        if (candidate.type == "output") outputId = candidate.id;
    if (outputId == 0) return;
    const bool alreadyConnected = std::any_of(
        canvas_->activeGraph().cables.begin(), canvas_->activeGraph().cables.end(),
        [nodeId, outputId](const core::NodeGraphCable& cable) {
            return cable.from == nodeId && cable.from_port == "out" &&
                   cable.to == outputId && cable.to_port == "in";
        });
    if (alreadyConnected) return;
    const bool outputOccupied = std::any_of(
        canvas_->activeGraph().cables.begin(), canvas_->activeGraph().cables.end(),
        [outputId](const core::NodeGraphCable& cable) {
            return cable.to == outputId && cable.to_port == "in";
        });
    if (!outputOccupied)
        canvas_->activeGraph().cables.push_back(core::NodeGraphCable{nodeId, "out", outputId, "in"});
}

void NodeEditorWindow::chooseImage(uint32_t nodeId) {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose image"), QString(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp *.gif);;All files (*)"));
    if (path.isEmpty()) return;
    core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId);
    if (!node || node->type != "image") return;
    if (!node->data.is_object()) node->data = core::json::object();
    node->data["path"] = path.toStdString();
    refreshNodePanel();
    canvas_->notify();
}

void NodeEditorWindow::chooseMediaAsset(uint32_t nodeId) {
    if (!canvas_) return;
    core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId);
    if (!node) return;
    const std::string type = node->type;
    if (type != "media.video" && type != "media.audio" && type != "media_clip") return;
    const bool audioOnly = type == "media.audio";
    const QString current =
        node->params.is_object() ? QString::fromStdString(node->params.value("asset", std::string()))
                                 : QString();
    QString startDir;
    if (!current.isEmpty()) {
        const QFileInfo info(current);
        if (!info.absolutePath().isEmpty()) startDir = info.absolutePath();
    }
    QString filter;
    if (audioOnly) {
        filter = QStringLiteral(
            "Audio (*.wav *.mp3 *.ogg *.aac *.flac *.m4a *.opus *.wma *.aiff *.aif);;"
            "All files (*)");
    } else if (type == "media.video") {
        filter = QStringLiteral(
            "Video (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.ts *.mts *.mpg *.mpeg *.flv *.wmv "
            "*.3gp);;All files (*)");
    } else {
        filter = QStringLiteral(
            "Media (*.mp4 *.mov *.mkv *.webm *.avi *.m4v *.ts *.mts *.mpg *.mpeg *.flv *.wmv "
            "*.wav *.mp3 *.ogg *.aac *.flac *.m4a *.opus *.wma *.aiff *.aif);;All files (*)");
    }
    const QString picked = QFileDialog::getOpenFileName(
        this,
        audioOnly ? QStringLiteral("Pick audio asset")
                  : (type == "media.video" ? QStringLiteral("Pick video asset")
                                           : QStringLiteral("Pick media asset")),
        startDir, filter);
    if (picked.isEmpty()) return;
    if (applyMediaAsset(nodeId, QDir::fromNativeSeparators(picked))) {
        refreshNodePanel();
        canvas_->notify();
    }
}

bool NodeEditorWindow::applyMediaAsset(uint32_t nodeId, const QString& path) {
    if (!canvas_ || path.isEmpty()) return false;
    core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId);
    if (!node) return false;
    const bool audio = node->type == "media.audio";
    if (node->type != "media.video" && !audio && node->type != "media_clip") return false;
    const QString normalized = QDir::fromNativeSeparators(path);
    const std::string newAsset = normalized.toStdString();
    if (!node->params.is_object()) node->params = core::json::object();
    const std::string oldAsset = node->params.value("asset", std::string());
    if (oldAsset == newAsset) return false;
    node->params["asset"] = newAsset;
    if (audio) node->params["muted"] = false;
    if (!node->data.is_object()) node->data = core::json::object();
    // Keep the embedded OBS source settings in sync so the host can recreate/update the
    // decoder, while retaining unrelated source fields (url, flags, etc.).
    core::json source = node->data.contains("source") && node->data["source"].is_object()
                            ? node->data["source"]
                            : core::json::object();
    if (!source.is_object()) source = core::json::object();
    if (source.value("id", std::string()).empty()) {
        source["type"] = "obs";
        source["id"] = "ffmpeg_source";
    }
    if (!source.contains("settings") || !source["settings"].is_object())
        source["settings"] = core::json::object();
    source["settings"]["is_local_file"] = true;
    source["settings"]["local_file"] = newAsset;
    source["settings"]["looping"] = true;
    source["settings"]["clear_on_media_end"] = false;
    node->data["source"] = std::move(source);
    // A replacement file invalidates edit metadata tied to the old media: warp markers,
    // cue points and the cached duration all describe the previous file.
    node->data["audio_edit"] = core::json::object();
    node->data.erase("cue_points");
    const MediaProbeInfo info = probeMediaFile(normalized);
    if (info.durationSeconds > 0.0)
        node->data["media_secs"] = info.durationSeconds;
    else
        node->data.erase("media_secs");
    return true;
}

void NodeEditorWindow::importMidi(uint32_t nodeId) {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import MIDI"), QString(),
        QStringLiteral("MIDI files (*.mid *.midi);;All files (*)"));
    if (path.isEmpty()) return;
    applyMidiFile(nodeId, path);
}

bool NodeEditorWindow::applyMidiFile(uint32_t nodeId, const QString& path) {
    core::MidiSong song;
    std::string error;
    if (!core::loadMidiFile(path.toStdString(), song, &error)) {
        QMessageBox::warning(this, QStringLiteral("Import MIDI"),
                             QString::fromStdString(error.empty() ? "Could not read the file."
                                                                  : error));
        return false;
    }
    if (song.notes.empty()) {
        QMessageBox::information(this, QStringLiteral("Import MIDI"),
                                 QStringLiteral("The file contains no notes."));
        return false;
    }

    core::NodeGraphNode* node = canvas_->activeGraph().findNode(nodeId);
    if (!node || node->type != "midi_clip") return false;

    core::json notes = core::json::array();
    for (const core::MidiNote& note : song.notes) {
        notes.push_back(core::json{{"pitch", note.pitch},
                                   {"start", note.start},
                                   {"length", note.length},
                                   {"velocity", static_cast<double>(note.velocity) / 127.0},
                                   {"channel", note.channel}});
    }
    node->data["notes"] = std::move(notes);

    // A MIDI clip grows in whole bars so the grid ends on a bar line. The graph stores the
    // length in beats; beats beyond 64 are kept in data but only the first 64 are editable.
    const double bars = std::ceil(std::max(1.0, song.lengthBeats) / 4.0);
    node->params["length_beats"] = std::clamp(bars * 4.0, 4.0, 64.0);
    refreshNodePanel();
    canvas_->notify();
    return true;
}

void NodeEditorWindow::notifyChanged() {
    if (onChanged_) onChanged_(canvas_->rootGraph());
}

bool NodeEditorWindow::sameContent(const core::NodeGraph& a, const core::NodeGraph& b) {
    // Pan and zoom are viewport state, remembered with the patch but never an undo step.
    return a.version == b.version && a.nodes == b.nodes && a.cables == b.cables &&
           a.exposed == b.exposed;
}

void NodeEditorWindow::resetHistory() {
    undoStack_.clear();
    redoStack_.clear();
    historyBaseline_ = canvas_ ? canvas_->rootGraph() : core::NodeGraph{};
    historyBaselineValid_ = canvas_ != nullptr;
    applyingHistory_ = false;
    historyGroupDepth_ = 0;
    updateHistoryButtons();
}

void NodeEditorWindow::pushHistoryBaseline(const core::NodeGraph& current) {
    undoStack_.push_back(historyBaseline_);
    while (undoStack_.size() > 60) undoStack_.pop_front();
    redoStack_.clear();
    historyBaseline_ = current;
    updateHistoryButtons();
}

void NodeEditorWindow::recordHistory() {
    // During a group (a slider drag) and while restoring a snapshot, the stack stays put:
    // the whole gesture becomes one entry when the group closes.
    if (!canvas_ || applyingHistory_ || historyGroupDepth_ > 0) return;
    const core::NodeGraph current = canvas_->rootGraph();
    if (!historyBaselineValid_) {
        historyBaseline_ = current;
        historyBaselineValid_ = true;
        return;
    }
    if (sameContent(historyBaseline_, current)) return;
    pushHistoryBaseline(current);
}

void NodeEditorWindow::beginHistoryGroup() {
    if (!canvas_) return;
    ++historyGroupDepth_;
}

void NodeEditorWindow::endHistoryGroup() {
    if (historyGroupDepth_ == 0) return;
    if (--historyGroupDepth_ > 0) return;
    if (!canvas_ || applyingHistory_ || !historyBaselineValid_) return;
    const core::NodeGraph current = canvas_->rootGraph();
    if (sameContent(historyBaseline_, current)) return;
    pushHistoryBaseline(current);
}

void NodeEditorWindow::applyHistory(const core::NodeGraph& state) {
    if (!canvas_) return;
    applyingHistory_ = true;
    canvas_->applyGraphContent(state);
    // Keep the live pan/zoom that applyGraphContent preserved, and treat the applied
    // content as the new baseline so the next edit chains from here.
    historyBaseline_ = canvas_->rootGraph();
    historyBaselineValid_ = true;
    refreshNodePanel();
    if (onChanged_) onChanged_(canvas_->rootGraph());
    applyingHistory_ = false;
    updateHistoryButtons();
}

void NodeEditorWindow::undo() {
    if (!canvas_ || applyingHistory_ || undoStack_.empty()) return;
    core::NodeGraph previous = std::move(undoStack_.back());
    undoStack_.pop_back();
    if (historyBaselineValid_) {
        redoStack_.push_back(historyBaseline_);
        while (redoStack_.size() > 60) redoStack_.pop_front();
    }
    applyHistory(previous);
    if (std::getenv("RONA_NODES_DEBUG"))
        std::fprintf(stderr, "rona-nodes history undo left=%zu\n", undoStack_.size());
}

void NodeEditorWindow::redo() {
    if (!canvas_ || applyingHistory_ || redoStack_.empty()) return;
    core::NodeGraph next = std::move(redoStack_.back());
    redoStack_.pop_back();
    if (historyBaselineValid_) {
        undoStack_.push_back(historyBaseline_);
        while (undoStack_.size() > 60) undoStack_.pop_front();
    }
    applyHistory(next);
    if (std::getenv("RONA_NODES_DEBUG"))
        std::fprintf(stderr, "rona-nodes history redo left=%zu\n", redoStack_.size());
}

void NodeEditorWindow::updateHistoryButtons() {
    if (undoButton_) undoButton_->setEnabled(!undoStack_.empty());
    if (redoButton_) redoButton_->setEnabled(!redoStack_.empty());
}

} // namespace rona::ui
