#include "rona/ui/main_window.h"

#include "rona/domain/platform_sources.h"

#include <QActionGroup>
#include <QBuffer>
#include <QColor>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QCloseEvent>
#include <QComboBox>
#include <QSize>
#include <QVariant>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDialog>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QListWidget>
#include <QTreeWidget>
#include <QTabBar>
#include <QMenu>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPolygonF>
#include <QPointer>
#include <QScreen>
#include <QPushButton>
#include <QSettings>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QRubberBand>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>

#include "nodes/modules/audio/instrument/drum_player/drum_player.h"
#include "nodes/modules/midi/midi_clip_tools.h"
#include "nodes/modules/midi/midi_file.h"
#include "rona/domain/playback.h"
#include "rona/domain/gain.h"
#include "nodes/core/node_graph.h"
#include "rona/project/project.h"
#include "rona/domain/transform.h"
#include "media/proxy.h"
#include "rona/platform/external_control.h"
#include "rona/platform/midi_input.h"
#include "rona/platform/dashboard_server.h"
#include "rona/platform/resolume_link.h"
#include "rona/ui/dashboard_panel.h"
#include "rona/platform/midi_output.h"
#include "rona/platform/paths.h"
#include "rona/platform/vst_host.h"
#include "extensions/source/source_catalog.h"
#include "extensions/source/source_size.h"
#include "extensions/effect/effect_catalog.h"
#include "rona/platform/preferences.h"
#include "rona/platform/perf_metrics.h"
#include "rona/engine/composition_source.h"
#include "rona/engine/audio_engine.h"
#include "rona/engine/html_server.h"
#include "rona/engine/media_source.h"
#include "nodes/runtime/node_graph_source.h"
#include "rona/ui/audio_clip_panel.h"
#include "rona/ui/clip_cell.h"
#include "rona/ui/midi_clip_panel.h"
#include "rona/ui/resolume_theme.h"
#include "rona/ui/rotary_knob.h"
#include "rona/ui/code_editor.h"
#include "rona/ui/file_browser.h"
#include "rona/ui/flat_slider.h"
#include "rona/ui/interact_window.h"
#include "rona/ui/layer_strip.h"
#include "rona/ui/column_header.h"
#include "rona/ui/layout_metrics.h"
#include "rona/ui/mod_slider.h"
#include "nodes/editor/node_editor_window.h"
#include "rona/ui/output_window.h"
#include "rona/ui/preferences_dialog.h"
#include "rona/ui/preview_display.h"
#include "rona/ui/splash_screen.h"
#include "rona/ui/svg_live_editor.h"
#include "rona/platform/update_checker.h"
#include "rona/ui/theme.h"
#include "rona/ui/trim_bar.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona::ui {
namespace {

QColor clipColor(uint64_t id) {
    const double hue = std::fmod(static_cast<double>(id) * 0.61803398875, 1.0);
    return QColor::fromHsvF(hue, 0.55, 0.50);
}

bool isAudioFile(const QString& path) {
    static const QStringList suffixes = {"mp3", "wav", "ogg", "aac",
                                         "flac", "m4a", "opus"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

/// Reads a string setting without throwing when the key holds another type. Browser
/// sources store `local_file` as a bool, so a plain value<string>() would throw.
std::string stringSetting(const core::json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return {};
    return it->get<std::string>();
}
/// File behind a clip's media source, or empty for generators/ISF/cameras.
std::string clipMediaFile(const core::Clip& clip) {
    std::string file;
    if (clip.source.contains("settings") && clip.source["settings"].is_object())
        file = stringSetting(clip.source["settings"], "local_file");
    if (file.empty()) file = clip.source.value("path", std::string());
    return file;
}

/// Always-on audio diagnostics, written next to the rest of the runtime cache
/// (<cache>/logs/audio.log) and truncated per run, so a user who can only launch the app
/// still has something to send back.
std::FILE* audioLogFile() {
    static std::FILE* file = [] {
        const QString dir = rona::Paths::cacheDir() + QStringLiteral("/logs");
        QDir().mkpath(dir);
        return std::fopen((dir + QStringLiteral("/audio.log")).toStdString().c_str(), "w");
    }();
    return file;
}

void audioLog(const char* format, ...) {
    std::FILE* file = audioLogFile();
    if (!file) return;
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fputc('\n', file);
    std::fflush(file);
}

struct ClipBlendEntry {
    const char* label;
    core::BlendMode mode;
};

/// Blend modes libobs can composite natively. Overlay/Difference stay in the project model
/// for future shader compositing but cannot be chosen here.
constexpr ClipBlendEntry kClipBlends[] = {
    {"Normal", core::BlendMode::Normal},     {"Add", core::BlendMode::Add},
    {"Screen", core::BlendMode::Screen},     {"Multiply", core::BlendMode::Multiply},
    {"Lighten", core::BlendMode::Lighten},   {"Darken", core::BlendMode::Darken},
    {"Subtract", core::BlendMode::Subtract},
};
constexpr int kClipBlendCount =
    static_cast<int>(sizeof(kClipBlends) / sizeof(kClipBlends[0]));

QString kindOf(const core::json& source) {
    if (!source.is_object()) return QString();
    const std::string type = source.value("type", std::string());
    if (type == "midi_clip") return QStringLiteral("MIDI");
    if (type == "video") return QStringLiteral("VID");
    if (type == "generator") return QStringLiteral("GEN");
    if (type == "isf") return QStringLiteral("GEN");
    if (type == "image") return QStringLiteral("IMG");
    if (type == "camera") return QStringLiteral("CAM");
    if (type == "syphon") return QStringLiteral("SYP");
    if (type == "router") return QStringLiteral("RTR");
    if (type == "obs") {
        const std::string id = source.value("id", std::string());
        if (id == "ffmpeg_source" || id == "vlc_source") {
            std::string file;
            if (source.contains("settings") && source["settings"].is_object())
                file = stringSetting(source["settings"], "local_file");
            if (file.empty()) file = source.value("path", std::string());
            if (isAudioFile(QString::fromStdString(file))) return QStringLiteral("AUD");
            return QStringLiteral("VID");
        }
        if (id == "rona_media") return QStringLiteral("VID");
        if (id == "image_source") return QStringLiteral("IMG");
        if (platform_sources::isCamera(id)) return QStringLiteral("CAM");
        if (platform_sources::isAudioInput(id)) return QStringLiteral("MIC");
        if (id == "browser_source") return QStringLiteral("WEB");
        if (id == "text_ft2_source_v2" || id == "text_gdiplus_v3")
            return QStringLiteral("TXT");
        if (id.find("capture") != std::string::npos) return QStringLiteral("CAP");
        return QStringLiteral("OBS");
    }
    return QString();
}

/// Boundary for a per-clip beat snap: 1 = beat, 2 = bar, 3 = 2 bars, 4 = 4 bars.
double clipSnapBoundary(double beat, int snap, double beatsPerBar = 4.0) {
    switch (snap) {
    case 1:
        return std::floor(beat) + 1.0;
    case 2:
        return (std::floor(beat / beatsPerBar) + 1.0) * beatsPerBar;
    case 3:
        return (std::floor(beat / (beatsPerBar * 2.0)) + 1.0) * beatsPerBar * 2.0;
    case 4:
        return (std::floor(beat / (beatsPerBar * 4.0)) + 1.0) * beatsPerBar * 4.0;
    case 5:
        return (std::floor(beat / (beatsPerBar * 0.5)) + 1.0) * beatsPerBar * 0.5;
    case 6:
        return (std::floor(beat / (beatsPerBar * 0.25)) + 1.0) * beatsPerBar * 0.25;
    case 7:
        return (std::floor(beat / (beatsPerBar * 8.0)) + 1.0) * beatsPerBar * 8.0;
    default:
        return beat;
    }
}

/// Live media helpers. The output source is preferred; a preview-only clip uses the
/// preview monitor's source so the transport UI still reads/seek the frame being shown.
double clipMediaPosition(uint64_t clipId) {
    double position = 0.0;
#if defined(RONA_HAVE_OBS)
    void* live = render::acquireSource(clipId, false);
    if (!live) live = render::acquireSource(clipId, true);
    if (live) {
        auto* source = static_cast<obs_source_t*>(live);
        const char* sourceId = obs_source_get_id(source);
        if (sourceId && std::strcmp(sourceId, "rona_media") == 0) {
            // rona_media has no obs media clock; the engine's mapped source playhead is
            // its media position (warped video) or zero while it runs without audio.
            const auto head = render::AudioEngine::instance().playhead(clipId);
            position = head.valid ? head.sourceSeconds : 0.0;
        } else {
            position = static_cast<double>(obs_source_media_get_time(source)) / 1000.0;
        }
        obs_source_release(source);
    }
#else
    (void)clipId;
#endif
    return position;
}

double clipMediaDuration(uint64_t clipId) {
    double duration = 0.0;
#if defined(RONA_HAVE_OBS)
    void* live = render::acquireSource(clipId, false);
    if (!live) live = render::acquireSource(clipId, true);
    if (live) {
        auto* source = static_cast<obs_source_t*>(live);
        const int64_t ms = obs_source_media_get_duration(source);
        if (ms > 0) duration = static_cast<double>(ms) / 1000.0;
        obs_source_release(source);
    }
#else
    (void)clipId;
#endif
    return duration;
}

void seekClipMedia(uint64_t clipId, double seconds) {
#if defined(RONA_HAVE_OBS)
    // The engine owns the playhead for stretched clips, so a scrub/cue/restart has to move
    // its clock too; otherwise the audio would ignore the jump. UI callers pass source-media
    // seconds; warped clips convert that through the marker map to the warp cache timeline.
    render::AudioEngine::instance().requestSeekSource(clipId, seconds);
    void* live = render::acquireSource(clipId, false);
    if (!live) live = render::acquireSource(clipId, true);
    if (!live) return;
    auto* source = static_cast<obs_source_t*>(live);
    obs_source_media_set_time(source, static_cast<int64_t>(
                                        std::llround(seconds * 1000.0)));
    obs_source_release(source);
#else
    (void)clipId;
    (void)seconds;
#endif
}

bool clipMediaPlaying(uint64_t clipId) {
    bool playing = false;
#if defined(RONA_HAVE_OBS)
    void* live = render::acquireSource(clipId, false);
    if (!live) live = render::acquireSource(clipId, true);
    if (live) {
        auto* source = static_cast<obs_source_t*>(live);
        const char* sourceId = obs_source_get_id(source);
        if (sourceId && std::strcmp(sourceId, "rona_media") == 0) {
            const auto head = render::AudioEngine::instance().playhead(clipId);
            playing = head.valid && head.velocity != 0.0;
        } else {
            playing = obs_source_media_get_state(source) == OBS_MEDIA_STATE_PLAYING;
        }
        obs_source_release(source);
    }
#else
    (void)clipId;
#endif
    return playing;
}

void setClipMediaPaused(uint64_t clipId, bool paused) {
#if defined(RONA_HAVE_OBS)
    void* live = render::acquireSource(clipId, false);
    if (!live) live = render::acquireSource(clipId, true);
    if (!live) return;
    auto* source = static_cast<obs_source_t*>(live);
    obs_source_media_play_pause(source, paused);
    obs_source_release(source);
#else
    (void)clipId;
    (void)paused;
#endif
}

/// Source types offered by the Sources browser and by a cell's "Add source" menu.
struct CuratedSource {
    const char* label;
    const char* id;
};

constexpr CuratedSource kCuratedSources[] = {
    {"Media File", "ffmpeg_source"},       {"Media (native)", "rona_media"},         {"Image", "image_source"},
    // Legacy OBS text keeps its label for old clips but is hidden from the picker; new
    // text clips are Nodes clips driven by the native Text node.
    {"Text", "text_ft2_source_v2"},
    {"Text", "rona_text"},                   {"Color", "color_source"},
    {"Website", "browser_source"},
    {"Nodes", "rona_nodes"},
    {"Camera", platform_sources::kCamera},
    {"Audio Input", platform_sources::kAudioInput},
    {"Window Capture", "window_capture"},
    {"Monitor Capture", platform_sources::kMonitorCapture},
    {"Game Capture", "game_capture"},
};

/// Human label for a clip source, used by the compact Clip summary.
QString sourceTypeLabel(const core::json& source) {
    if (!source.is_object()) return QString();
    const QString id = QString::fromStdString(source.value("id", std::string()));
    const QString type = QString::fromStdString(source.value("type", std::string()));
    if (type == QStringLiteral("isf")) return QStringLiteral("ISF");
    if (source.contains("label") && source["label"].is_string())
        return QString::fromStdString(source["label"].get<std::string>());
    for (const CuratedSource& entry : kCuratedSources)
        if (id == QLatin1String(entry.id)) return QString::fromLatin1(entry.label);
    if (!type.isEmpty()) return type.left(1).toUpper() + type.mid(1);
    return id;
}

/// Sources whose content always comes from a file. They stay in the label table so
/// existing clips still read "Media File", "Media (native)" and "Image", but they are
/// not offered in the Sources browser: files are added by dropping them on the Files
/// panel or a clip cell.
bool isFileLoadedSource(const char* id) {
    return QLatin1String(id) == QLatin1String("ffmpeg_source") ||
           QLatin1String(id) == QLatin1String("rona_media") ||
           QLatin1String(id) == QLatin1String("image_source");
}

/// Entries that only exist so old clips keep a readable label.
bool isLegacySource(const char* id) {
    return QLatin1String(id) == QLatin1String("text_ft2_source_v2");
}

/// Catalogue offered in Sources and the Add-source menu. File-loaded sources are skipped.
std::vector<CuratedSource> availableSources() {
    std::vector<CuratedSource> sources;
    for (const CuratedSource& entry : kCuratedSources) {
        if (isFileLoadedSource(entry.id) || isLegacySource(entry.id)) continue;
        sources.push_back(entry);
    }
    return sources;
}

/// Slim dock title bar. The title bar is kept because it is the drag handle for moving a
/// panel between dock areas and floating it; the style only trims it down so a tabified
/// panel does not show a second heavy bar above its content.
void styleDockTitle(QDockWidget* dock) {
    if (!dock) return;
    ui::applyStoredStyle(dock, QStringLiteral(
        "QDockWidget::title{background:%1;padding:5px 6px;font-size:%2px;"
        "font-weight:600;color:%3;border-bottom:1px solid %4;}")
                            .arg(QLatin1String(resolume::kPanelHeader))
                            .arg(resolume::kFontHeader)
                            .arg(QLatin1String(resolume::kPanelHeaderText))
                            .arg(QLatin1String(resolume::kBorder)));
}

/// Sources browser list whose entries can be dragged onto an empty clip cell. The drag
/// payload is just the OBS source id so the grid does not need the list model.
/// Roles carried by Sources browser rows. `TokenRole` already holds the value that the
/// add-source path understands ("family:lines/neon-up", "user:<key>", or a curated id),
/// so drag-and-drop and double-click share one code path.
enum SourceTreeRole { SourceKindRole = Qt::UserRole, SourceTokenRole };

class SourceTreeWidget : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

protected:
    QStringList mimeTypes() const override {
        return {QLatin1String(kSourceMimeType), QLatin1String(kEffectMimeType)};
    }

    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override {
        if (items.isEmpty() || !items.first()) return nullptr;
        if (items.first()->data(0, SourceKindRole).toString() == QStringLiteral("section"))
            return nullptr;
        const QString token = items.first()->data(0, SourceTokenRole).toString();
        if (token.isEmpty()) return nullptr;
        auto* mime = new QMimeData;
        if (token.startsWith(QStringLiteral("fx:"))) {
            const QString fxPayload = token.mid(3);
            mime->setData(QLatin1String(kEffectMimeType), fxPayload.toUtf8());
            mime->setText(fxPayload);
        } else {
            mime->setData(QLatin1String(kSourceMimeType), token.toUtf8());
            mime->setText(token);
        }
        return mime;
    }
};

class ClipDropTargetWidget : public QWidget {
public:
    std::function<void(const QStringList&)> onFilesDropped;
    std::function<void(const QString&)> onSourceDropped;
    std::function<void(const QString&)> onEffectDropped;

    explicit ClipDropTargetWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setAcceptDrops(true);
    }

protected:
    static QStringList extractLocalFiles(const QMimeData* mime) {
        QStringList out;
        if (!mime || !mime->hasUrls()) return out;
        for (const QUrl& u : mime->urls()) {
            if (!u.isLocalFile()) continue;
            const QString p = u.toLocalFile();
            if (QFileInfo(p).isFile()) out.append(p);
        }
        return out;
    }

    static bool canAccept(const QMimeData* mime) {
        if (!mime) return false;
        if (mime->hasFormat(QLatin1String(kSourceMimeType))) return true;
        if (mime->hasFormat(QLatin1String(kEffectMimeType))) return true;
        return !extractLocalFiles(mime).isEmpty();
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (!canAccept(event->mimeData())) {
            event->ignore();
            return;
        }
        dropHover_ = true;
        update();
        event->acceptProposedAction();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (!canAccept(event->mimeData())) {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override {
        dropHover_ = false;
        update();
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent* event) override {
        dropHover_ = false;
        update();
        const QMimeData* mime = event->mimeData();
        if (!mime) return;
        if (mime->hasFormat(QLatin1String(kEffectMimeType))) {
            const QString fx = QString::fromUtf8(mime->data(QLatin1String(kEffectMimeType)));
            if (!fx.isEmpty() && onEffectDropped) {
                event->acceptProposedAction();
                onEffectDropped(fx);
            }
            return;
        }
        if (mime->hasFormat(QLatin1String(kSourceMimeType))) {
            const QString src = QString::fromUtf8(mime->data(QLatin1String(kSourceMimeType)));
            if (!src.isEmpty() && onSourceDropped) {
                event->acceptProposedAction();
                onSourceDropped(src);
            }
            return;
        }
        const QStringList files = extractLocalFiles(mime);
        if (!files.isEmpty() && onFilesDropped) {
            event->acceptProposedAction();
            onFilesDropped(files);
        }
    }

    void paintEvent(QPaintEvent* event) override {
        QWidget::paintEvent(event);
        if (!dropHover_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(ui::themedColor("#80FFD2"), 1.8, Qt::DashLine));
        p.setBrush(ui::themedColor(QColor(128, 255, 210, 18)));
        p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 5.0, 5.0);
    }

private:
    bool dropHover_ = false;
};

bool isMediaFile(const QString& path) {
    static const QStringList suffixes = {"mov", "mp4", "m4v", "mkv", "webm",
                                         "avi", "mxf", "mp3", "wav", "ogg",
                                         "aac", "flac", "m4a", "opus"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool isImageFile(const QString& path) {
    static const QStringList suffixes = {"png", "jpg", "jpeg", "gif", "webp", "bmp"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool isHtmlFile(const QString& path) {
    static const QStringList suffixes = {"html", "htm"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

/// Shared renderer for the Layer and Composition effect stacks: cards with bypass,
/// reorder, remove, parameter sliders and Mix. The caller owns the write path so the same
/// widget code serves every scope.
/// Centred hint used by empty effect stacks, like Resolume's "Drop effect or mask"
/// placeholder. Double-clicking it opens the Effects browser.
class EmptyEffectHint : public QLabel {
public:
    EmptyEffectHint(QWidget* parent, std::function<void()> onDoubleClick)
        : QLabel(parent), callback_(std::move(onDoubleClick)) {
        setText(QStringLiteral("Drop effect or mask. Double click to search."));
        setAlignment(Qt::AlignCenter);
        setWordWrap(true);
        setMinimumHeight(46);
        setCursor(Qt::PointingHandCursor);
        ui::applyStoredStyle(this, QStringLiteral("color:%1;font-size:11px;background:transparent;")
                          .arg(QLatin1String(resolume::kHint)));
    }

protected:
    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (callback_) callback_();
        QLabel::mouseDoubleClickEvent(event);
    }

private:
    std::function<void()> callback_;
};

/// Starter document for a custom SVG mask created from the Mask effect's SVG editor: a white
/// star on a transparent background, so the SVG alpha channel itself is the mask (any drawn
/// shape is visible, transparent areas hide the clip).
QString defaultMaskSvg() {
    return QStringLiteral(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1000 1000\">"
        "<polygon points=\"500,70 606,354 909,367 671,556 753,848 500,680 247,848 "
        "329,556 91,367 394,354\" fill=\"#ffffff\"/>"
        "</svg>");
}

/// One visual entry of an effect stack: an effect card or the clip Transform card.
struct EffectStackSlot {
    bool transform = false;
    int effectIndex = -1;
    QPointer<QWidget> card;
    QPointer<QWidget> handle;
    /// Clicking the card header (without dragging) toggles collapsed/expanded.
    std::function<void()> toggleCollapse;
};

/// The optional Transform card embedded into a clip's effect stack so Transform and effects
/// share one reorderable pipeline (image -> effects/Transform in any order -> output).
struct EffectStackTransform {
    std::function<void(QVBoxLayout* body)> buildBody;
    std::function<void()> onReset;
    bool collapsed = false;
    std::function<void(bool)> onCollapsedChanged;
};

/// Drag-and-drop reorder controller for one effect stack. Pressing and dragging a card header
/// starts a QDrag; the stack container draws an insertion line and, on drop, reports the new
/// visual order through `onDrop`.
class EffectStackReorder : public QObject {
public:
    EffectStackReorder(QWidget* host, QWidget* container,
                       std::vector<EffectStackSlot> entries,
                       std::function<void(const std::vector<EffectStackSlot>&)> onDrop)
        : QObject(host), container_(container), slots_(std::move(entries)),
          onDrop_(std::move(onDrop)) {
        if (container_) {
            container_->setAcceptDrops(true);
            container_->installEventFilter(this);
        }
        for (const EffectStackSlot& slot : slots_)
            if (slot.handle) slot.handle->installEventFilter(this);
    }

    ~EffectStackReorder() override { detach(); }

    /// True while the stack container is still alive.
    bool isAlive() const { return !container_.isNull(); }

    /// Removes every event filter and the drop indicator. Safe to call only while the
    /// watched widgets are alive (or after they are gone, when QPointers are already null).
    /// The controller is parented to the long-lived host, never to the stack container, so
    /// the container can be deleted freely without running this while it is half destroyed.
    void detach() {
        if (container_) container_->removeEventFilter(this);
        for (const EffectStackSlot& slot : slots_)
            if (slot.handle) slot.handle->removeEventFilter(this);
        if (indicator_) {
            indicator_->hide();
            indicator_->deleteLater();
        }
        indicator_ = nullptr;
        container_ = nullptr;
        slots_.clear();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type type = event->type();
        if (type == QEvent::MouseButtonPress || type == QEvent::MouseMove ||
            type == QEvent::MouseButtonRelease) {
            for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
                if (watched != slots_[i].handle) continue;
                auto* me = static_cast<QMouseEvent*>(event);
                if (type == QEvent::MouseButtonPress) {
                    if (me->button() == Qt::LeftButton) {
                        pressHandle_ = slots_[i].handle;
                        pressSlot_ = i;
                        pressGlobal_ = me->globalPosition().toPoint();
                        pressOffset_ = me->position().toPoint();
                    }
                } else if (type == QEvent::MouseMove) {
                    if (pressHandle_ && pressSlot_ == i &&
                        (me->buttons() & Qt::LeftButton) &&
                        (me->globalPosition().toPoint() - pressGlobal_).manhattanLength() >=
                            QApplication::startDragDistance()) {
                        startDrag(i);
                    }
                } else {
                    const bool wasPress =
                        pressHandle_ == slots_[i].handle && pressSlot_ == i;
                    pressHandle_ = nullptr;
                    pressSlot_ = -1;
                    // A click on the header without dragging toggles collapse/expand; this
                    // keeps the stack compact so cards are easy to drag past each other.
                    if (wasPress && slots_[i].toggleCollapse) {
                        auto toggle = slots_[i].toggleCollapse;
                        toggle();
                    }
                }
                break;
            }
            return false;
        }
        if (watched == container_ && container_) {
            if (type == QEvent::DragEnter || type == QEvent::DragMove) {
                auto* de = static_cast<QDragMoveEvent*>(event);
                if (dragging_ >= 0 && de->mimeData() &&
                    de->mimeData()->hasFormat(kMimeType)) {
                    showIndicator(insertionAt(de->position().toPoint()));
                    de->acceptProposedAction();
                } else {
                    de->ignore();
                }
                return true;
            }
            if (type == QEvent::DragLeave) {
                if (indicator_) indicator_->hide();
                return true;
            }
            if (type == QEvent::Drop) {
                auto* de = static_cast<QDropEvent*>(event);
                if (dragging_ >= 0 && de->mimeData() &&
                    de->mimeData()->hasFormat(kMimeType)) {
                    pendingInsert_ = insertionAt(de->position().toPoint());
                    if (indicator_) indicator_->hide();
                    de->acceptProposedAction();
                } else {
                    de->ignore();
                }
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    static constexpr const char* kMimeType = "application/x-rona-effect-slot";

    int insertionAt(const QPoint& containerPos) const {
        int insert = 0;
        for (const EffectStackSlot& slot : slots_) {
            if (!slot.card) continue;
            const QPoint center =
                slot.card->mapTo(container_, QPoint(slot.card->width() / 2, slot.card->height() / 2));
            if (containerPos.y() > center.y()) ++insert;
        }
        return insert;
    }

    void showIndicator(int insert) {
        if (!container_) return;
        if (!indicator_) {
            indicator_ = new QFrame(container_);
            indicator_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            ui::applyStoredStyle(
                indicator_,
                QStringLiteral("background:%1;border:none;border-radius:1px;")
                    .arg(QLatin1String(resolume::kEffect)));
        }
        int y = 0;
        if (insert <= 0) {
            QWidget* first = slots_.empty() ? nullptr : slots_.front().card;
            y = first ? first->mapTo(container_, QPoint(0, 0)).y() - 2 : 0;
        } else if (insert >= static_cast<int>(slots_.size())) {
            QWidget* last = slots_.empty() ? nullptr : slots_.back().card;
            y = last ? last->mapTo(container_, QPoint(0, last->height())).y() + 1
                     : container_->height() - 3;
        } else {
            QWidget* above = slots_[static_cast<size_t>(insert) - 1].card;
            y = above ? above->mapTo(container_, QPoint(0, above->height())).y() + 1 : 0;
        }
        indicator_->setGeometry(6, y, std::max(10, container_->width() - 12), 3);
        indicator_->show();
        indicator_->raise();
    }

    void startDrag(int slotIndex) {
        QWidget* handle = slots_[static_cast<size_t>(slotIndex)].handle;
        if (!handle) return;
        pressHandle_ = nullptr;
        pressSlot_ = -1;
        QDrag drag(this);
        auto* mime = new QMimeData();
        mime->setData(QString::fromLatin1(kMimeType), QByteArray::number(slotIndex));
        drag.setMimeData(mime);
        QPixmap pixmap = handle->grab();
        if (!pixmap.isNull()) {
            pixmap = pixmap.scaled(std::max(1, pixmap.width() * 7 / 10),
                                   std::max(1, pixmap.height() * 7 / 10),
                                   Qt::KeepAspectRatio, Qt::SmoothTransformation);
            drag.setPixmap(pixmap);
            if (handle->width() > 0 && handle->height() > 0) {
                drag.setHotSpot(QPoint(pressOffset_.x() * pixmap.width() / handle->width(),
                                       pressOffset_.y() * pixmap.height() / handle->height()));
            }
        }
        dragging_ = slotIndex;
        pendingInsert_ = -1;
        drag.exec(Qt::MoveAction, Qt::MoveAction);
        dragging_ = -1;
        if (indicator_) indicator_->hide();
        const int insert = pendingInsert_;
        pendingInsert_ = -1;
        if (insert < 0 || insert == slotIndex || insert == slotIndex + 1) return;
        const int adjusted =
            std::clamp(insert > slotIndex ? insert - 1 : insert, 0,
                       static_cast<int>(slots_.size()) - 1);
        if (adjusted == slotIndex) return;
        std::vector<EffectStackSlot> next;
        next.reserve(slots_.size());
        for (int i = 0; i < static_cast<int>(slots_.size()); ++i)
            if (i != slotIndex) next.push_back(slots_[static_cast<size_t>(i)]);
        next.insert(next.begin() + adjusted, slots_[static_cast<size_t>(slotIndex)]);
        if (onDrop_) onDrop_(next);
    }

    QPointer<QWidget> container_;
    std::vector<EffectStackSlot> slots_;
    std::function<void(const std::vector<EffectStackSlot>&)> onDrop_;
    QPointer<QFrame> indicator_;
    QPointer<QWidget> pressHandle_;
    QPoint pressGlobal_;
    QPoint pressOffset_;
    int pressSlot_ = -1;
    int dragging_ = -1;
    int pendingInsert_ = -1;
};

/// Current reorder controller per stack container (deleted and replaced on every rebuild).
std::unordered_map<QWidget*, QPointer<EffectStackReorder>> g_effectStackReorder;

/// Computes the pipeline order/pre-count after a visual reorder. The Transform entry itself
/// is not an effect: preCount is the number of effects that end up before it.
void effectStackOrder(const std::vector<EffectStackSlot>& entries, std::vector<int>& order,
                      int& preCount) {
    order.clear();
    order.reserve(entries.size());
    preCount = 0;
    bool sawTransform = false;
    for (const EffectStackSlot& slot : entries) {
        if (slot.transform) {
            sawTransform = true;
            preCount = static_cast<int>(order.size());
        } else {
            order.push_back(slot.effectIndex);
        }
    }
    if (!sawTransform) preCount = 0;
}

/// Shared renderer for every effect scope (clip, layer, composition). The look follows
/// Resolume: a bright green header per effect with B (bypass), P (presets) and X (remove),
/// then compact parameter rows underneath. Reordering moved to the header context menu so
/// the header stays as narrow as the reference.
void buildEffectScopeStack(
    QWidget* host, QVBoxLayout* body, const std::vector<core::Effect>& effects,
    const std::function<void(const std::function<void(std::vector<core::Effect>&)>&)>& edit,
    const std::function<void()>& refresh, const std::function<void()>& addEffect,
    int preTransformCount = 0, const EffectStackTransform* transform = nullptr,
    const std::function<void(const std::vector<int>& order, int newPreCount)>& onReorder = {},
    const std::function<void(int effectIndex)>& onRemoveEffect = {}) {
    while (QLayoutItem* item = body->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    const bool hasTransform = transform != nullptr && transform->buildBody != nullptr;
    const int preCount =
        hasTransform ? std::clamp(preTransformCount, 0, static_cast<int>(effects.size())) : 0;
    const int slotCount = static_cast<int>(effects.size()) + (hasTransform ? 1 : 0);

    auto* header = new QWidget(host);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(4);
    QString countText;
    if (hasTransform) {
        countText = effects.empty()
                        ? QStringLiteral("Transform - drag cards to reorder")
                        : QStringLiteral("%1 effect%2 + Transform - drag to reorder")
                              .arg(effects.size())
                              .arg(effects.size() == 1 ? QString() : QStringLiteral("s"));
    } else {
        countText = effects.empty()
                        ? QStringLiteral("No effects")
                        : QStringLiteral("%1 effect%2 - drag to reorder")
                              .arg(effects.size())
                              .arg(effects.size() == 1 ? QString() : QStringLiteral("s"));
    }
    auto* count = new QLabel(countText, header);
    ui::applyStoredStyle(count, QStringLiteral("color:%1;font-size:%2px;")
                             .arg(QLatin1String(resolume::kLabel))
                             .arg(resolume::kFontSmall));
    auto* add = new QPushButton(QStringLiteral("Add effect..."), header);
    add->setFixedHeight(20);
    ui::applyStoredStyle(add, QStringLiteral(
        "QPushButton{background:#1E1E1E;border:1px solid %1;color:#C8C8C8;"
        "font-size:%2px;padding:0 8px;}"
        "QPushButton:hover{background:#262626;color:#E8E8E8;}")
                           .arg(QLatin1String(resolume::kBorder))
                           .arg(resolume::kFontSmall));
    QObject::connect(add, &QPushButton::clicked, host, addEffect);
    headerLayout->addWidget(count, 1);
    headerLayout->addWidget(add);
    body->addWidget(header);

    if (effects.empty() && !hasTransform) {
        body->addWidget(new EmptyEffectHint(host, addEffect));
        return;
    }

    std::vector<EffectStackSlot> slotInfos;
    auto commitSlots = [edit, onReorder, refresh, host](
                           const std::vector<EffectStackSlot>& finalSlots) {
        std::vector<int> order;
        int newPre = 0;
        effectStackOrder(finalSlots, order, newPre);
        if (onReorder) {
            onReorder(order, newPre);
        } else {
            edit([order](std::vector<core::Effect>& list) {
                if (order.size() != list.size()) return;
                std::vector<core::Effect> next;
                next.reserve(order.size());
                for (int i : order) {
                    if (i < 0 || i >= static_cast<int>(list.size())) return;
                    next.push_back(list[static_cast<size_t>(i)]);
                }
                list = std::move(next);
            });
        }
        QTimer::singleShot(0, host, refresh);
    };

        auto addControl = [host, edit](QVBoxLayout* targetLayout, const QString& label,
                                       float minimum, float maximum, float defaultValue,
                                       const core::Param& paramValue,
                                       std::function<void(core::Effect&, const core::ModConfig&)> write,
                                       size_t index, const std::string& paramKey) {
            core::ModConfig cfg = paramValue.mod_config;
            cfg.base = paramValue.value;
            if (cfg.min == cfg.max || (cfg.min == 0.0f && cfg.max == 1.0f &&
                                       (minimum != 0.0f || maximum != 1.0f))) {
                cfg.min = minimum;
                cfg.max = maximum;
            }
            if (cfg.modMin == cfg.modMax || (cfg.modMin == 0.0f && cfg.modMax == 1.0f &&
                                             (minimum != 0.0f || maximum != 1.0f))) {
                cfg.modMin = minimum;
                cfg.modMax = maximum;
            }
            auto* slider = new ModSlider(host);
            slider->setLabel(label);
            slider->setRange(minimum, maximum);
            slider->setDefaultValue(defaultValue);
            slider->setConfig(cfg);
            slider->setProperty("fxIndex", static_cast<qulonglong>(index));
            slider->setProperty("fxParamKey", QString::fromStdString(paramKey));
            slider->setProperty("fxMin", minimum);
            slider->setProperty("fxMax", maximum);
            slider->setOnChange([edit, write, index](const core::ModConfig& nextCfg) {
                edit([write, index, nextCfg](std::vector<core::Effect>& list) {
                    if (index < list.size()) write(list[index], nextCfg);
                });
            });
            targetLayout->addWidget(slider);
        };

    const QString headerButtonStyle = QStringLiteral(
        "QToolButton{background:%1;border:none;color:%2;font-size:9px;"
        "font-weight:700;padding:0;}"
        "QToolButton:hover{background:#2F5B40;color:#E8FFF8;}"
        "QToolButton:checked{background:#12251A;color:#7FAE95;}")
                                            .arg(QLatin1String(resolume::kEffectButton))
                                            .arg(QLatin1String(resolume::kEffectButtonText));
    const QString collapseButtonStyle = QStringLiteral(
        "QToolButton{background:transparent;border:none;color:%1;padding:0;}"
        "QToolButton:hover{background:#2F5B40;color:#E8FFF8;}")
                                            .arg(QLatin1String(resolume::kEffectButtonText));
    // Copy the callback/state out of `transform`: it points to a caller-local struct that is
    // gone by the time the user clicks the card, so capturing the pointer would dangle.
    const bool transformCollapsedInitially = hasTransform && transform->collapsed;
    const std::function<void(bool)> transformCollapsedChanged =
        hasTransform ? transform->onCollapsedChanged : std::function<void(bool)>{};
    for (int vslot = 0; vslot < slotCount; ++vslot) {
        // The Transform entry sits between the effects that run before it and the effects
        // that run after it; dragging it (or an effect card) changes the execution order.
        if (hasTransform && vslot == preCount) {
            auto* card = new QWidget(host);
            ui::applyStoredStyle(card, QStringLiteral("QWidget{background:%1;border:none;}")
                                            .arg(QLatin1String(resolume::kRow)));
            auto* cardLayout = new QVBoxLayout(card);
            cardLayout->setContentsMargins(0, 0, 0, 2);
            cardLayout->setSpacing(0);
            auto* bodyWidget = new QWidget(card);
            auto* head = new QWidget(card);
            head->setFixedHeight(resolume::kEffectHeaderHeight);
            ui::applyStoredStyle(head, QStringLiteral("QWidget{background:%1;border:none;}")
                                            .arg(QLatin1String(resolume::kEffect)));
            auto* headLayout = new QHBoxLayout(head);
            headLayout->setContentsMargins(6, 0, 2, 0);
            headLayout->setSpacing(2);
            auto* collapse = new QToolButton(head);
            collapse->setArrowType(transformCollapsedInitially ? Qt::RightArrow : Qt::DownArrow);
            collapse->setToolTip(transformCollapsedInitially
                                     ? QStringLiteral("Expand Transform")
                                     : QStringLiteral("Collapse Transform"));
            collapse->setFixedSize(16, resolume::kEffectHeaderHeight);
            collapse->setFocusPolicy(Qt::NoFocus);
            collapse->setIconSize(QSize(8, 8));
            ui::applyStoredStyle(collapse, collapseButtonStyle);
            headLayout->addWidget(collapse);
            auto* grip = new QLabel(QStringLiteral("\u2261"), head);
            grip->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            ui::applyStoredStyle(grip, QStringLiteral("color:%1;font-size:12px;background:transparent;")
                                            .arg(QLatin1String(resolume::kEffectText)));
            headLayout->addWidget(grip);
            auto* title = new QLabel(QStringLiteral("Transform"), head);
            title->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            ui::applyStoredStyle(title, QStringLiteral("color:%1;font-size:%2px;font-weight:700;"
                                                       "background:transparent;")
                                             .arg(QLatin1String(resolume::kEffectText))
                                             .arg(resolume::kFontSmall));
            headLayout->addWidget(title, 1);
            if (transform->onReset) {
                auto* reset = new QToolButton(head);
                reset->setText(QStringLiteral("P"));
                reset->setToolTip(QStringLiteral("Reset transform"));
                reset->setFixedSize(resolume::kEffectButtonSize, resolume::kEffectButtonSize);
                ui::applyStoredStyle(reset, headerButtonStyle);
                QObject::connect(reset, &QToolButton::clicked, host, transform->onReset);
                headLayout->addWidget(reset);
            }
            head->setCursor(Qt::OpenHandCursor);
            head->setToolTip(QStringLiteral(
                "Clip transform. Drag to reorder: put effects above Transform to process the "
                "image before it is transformed."));
            auto collapsedState = std::make_shared<bool>(transformCollapsedInitially);
            auto toggleCollapse = [collapsedState, bodyWidget, collapse,
                                   transformCollapsedChanged] {
                *collapsedState = !*collapsedState;
                if (bodyWidget) bodyWidget->setVisible(!*collapsedState);
                if (collapse) {
                    collapse->setArrowType(*collapsedState ? Qt::RightArrow : Qt::DownArrow);
                    collapse->setToolTip(*collapsedState ? QStringLiteral("Expand Transform")
                                                         : QStringLiteral("Collapse Transform"));
                }
                if (transformCollapsedChanged) transformCollapsedChanged(*collapsedState);
            };
            QObject::connect(collapse, &QToolButton::clicked, host,
                             [toggleCollapse] { toggleCollapse(); });
            cardLayout->addWidget(head);
            auto* rowsLayout = new QVBoxLayout(bodyWidget);
            rowsLayout->setContentsMargins(2, 3, 4, 3);
            rowsLayout->setSpacing(2);
            transform->buildBody(rowsLayout);
            bodyWidget->setVisible(!transformCollapsedInitially);
            cardLayout->addWidget(bodyWidget);
            body->addWidget(card);
            slotInfos.push_back(EffectStackSlot{
                true, -1, card, head, [toggleCollapse] { toggleCollapse(); }});
            if (vslot + 1 < slotCount) {
                auto* separator = new QFrame(host);
                separator->setFixedHeight(1);
                ui::applyStoredStyle(separator, QStringLiteral("background:%1;border:none;")
                                                    .arg(QLatin1String(resolume::kBorder)));
                body->addWidget(separator);
            }
            continue;
        }
        const size_t index = static_cast<size_t>(
            hasTransform && vslot > preCount ? vslot - 1 : vslot);
        const core::Effect& effect = effects[index];
        const core::EffectSpec* spec = core::findEffectSpec(effect.kind);
        auto* card = new QWidget(host);
        ui::applyStoredStyle(card, QStringLiteral("QWidget{background:%1;border:none;}")
                                .arg(QLatin1String(resolume::kRow)));
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(0, 0, 0, 2);
        cardLayout->setSpacing(0);
        auto* bodyWidget = new QWidget(card);

        auto* head = new QWidget(card);
        head->setFixedHeight(resolume::kEffectHeaderHeight);
        ui::applyStoredStyle(head, 
            QStringLiteral("QWidget{background:%1;border:none;}")
                .arg(QLatin1String(effect.enabled ? resolume::kEffect
                                                  : resolume::kEffectOff)));
        auto* headLayout = new QHBoxLayout(head);
        headLayout->setContentsMargins(6, 0, 2, 0);
        headLayout->setSpacing(2);
        auto* collapse = new QToolButton(head);
        collapse->setArrowType(effect.collapsed ? Qt::RightArrow : Qt::DownArrow);
        collapse->setToolTip(effect.collapsed ? QStringLiteral("Expand effect")
                                              : QStringLiteral("Collapse effect"));
        collapse->setFixedSize(16, resolume::kEffectHeaderHeight);
        collapse->setFocusPolicy(Qt::NoFocus);
        collapse->setIconSize(QSize(8, 8));
        ui::applyStoredStyle(collapse, collapseButtonStyle);
        headLayout->addWidget(collapse);
        auto* grip = new QLabel(QStringLiteral("\u2261"), head);
        grip->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        ui::applyStoredStyle(grip, QStringLiteral("color:%1;font-size:12px;background:transparent;")
                                        .arg(QLatin1String(resolume::kEffectText)));
        headLayout->addWidget(grip);
        auto* title = new QLabel(
            spec ? QString::fromStdString(spec->label)
                 : QString::fromStdString(effect.kind),
            head);
        title->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        ui::applyStoredStyle(title, QStringLiteral("color:%1;font-size:%2px;font-weight:700;"
                                            "background:transparent;")
                                 .arg(QLatin1String(resolume::kEffectText))
                                 .arg(resolume::kFontSmall));
        headLayout->addWidget(title, 1);
        head->setCursor(Qt::OpenHandCursor);
        head->setToolTip(QStringLiteral("Drag to reorder"));
        // Collapse/expand happens in place (no inspector rebuild), so the scroll position
        // and the surrounding cards stay put while the stack becomes compact.
        auto collapsedState = std::make_shared<bool>(effect.collapsed);
        auto toggleCollapse = [collapsedState, bodyWidget, collapse, edit, index] {
            *collapsedState = !*collapsedState;
            if (bodyWidget) bodyWidget->setVisible(!*collapsedState);
            if (collapse) {
                collapse->setArrowType(*collapsedState ? Qt::RightArrow : Qt::DownArrow);
                collapse->setToolTip(*collapsedState ? QStringLiteral("Expand effect")
                                                     : QStringLiteral("Collapse effect"));
            }
            edit([index, next = *collapsedState](std::vector<core::Effect>& list) {
                if (index < list.size()) list[index].collapsed = next;
            });
        };
        QObject::connect(collapse, &QToolButton::clicked, host,
                         [toggleCollapse] { toggleCollapse(); });

        const QString& buttonStyle = headerButtonStyle;

        auto* bypass = new QToolButton(head);
        bypass->setText(QStringLiteral("B"));
        bypass->setToolTip(QStringLiteral("Bypass"));
        bypass->setCheckable(true);
        bypass->setChecked(!effect.enabled);
        bypass->setFixedSize(resolume::kEffectButtonSize, resolume::kEffectButtonSize);
        ui::applyStoredStyle(bypass, buttonStyle);
        headLayout->addWidget(bypass);

        auto* presets = new QToolButton(head);
        presets->setText(QStringLiteral("P"));
        presets->setToolTip(QStringLiteral("Effect presets"));
        presets->setFixedSize(resolume::kEffectButtonSize, resolume::kEffectButtonSize);
        ui::applyStoredStyle(presets, buttonStyle);
        auto* presetMenu = new QMenu(presets);
        if (spec && !spec->presets.empty()) {
            for (const core::EffectPresetSpec& preset : spec->presets) {
                QAction* action = presetMenu->addAction(QString::fromStdString(preset.name));
                const auto values = preset.values;
                QObject::connect(action, &QAction::triggered, host,
                                 [edit, refresh, index, values, host] {
                                     edit([index, values](std::vector<core::Effect>& list) {
                                         if (index >= list.size()) return;
                                         for (const auto& [key, value] : values) {
                                             if (list[index].params.count(key)) {
                                                 list[index].params[key].value = value;
                                                 if (list[index].params[key].mod_config.mode !=
                                                     core::ModMode::Basic)
                                                     list[index].params[key].mod_config.base =
                                                         value;
                                             }
                                         }
                                     });
                                     QTimer::singleShot(0, host, refresh);
                                 });
            }
            presets->setPopupMode(QToolButton::InstantPopup);
            presets->setMenu(presetMenu);
        } else {
            presets->setEnabled(false);
        }
        headLayout->addWidget(presets);

        auto* remove = new QToolButton(head);
        remove->setText(QStringLiteral("X"));
        remove->setToolTip(QStringLiteral("Remove"));
        remove->setFixedSize(resolume::kEffectButtonSize, resolume::kEffectButtonSize);
        ui::applyStoredStyle(remove, buttonStyle);
        headLayout->addWidget(remove);
        cardLayout->addWidget(head);

        auto* rowsLayout = new QVBoxLayout(bodyWidget);
        rowsLayout->setContentsMargins(2, 2, 4, 2);
        rowsLayout->setSpacing(2);
        if (spec) {
            for (const core::EffectParamSpec& param : spec->params) {
                const auto found = effect.params.find(param.key);
                core::Param currentParam;
                currentParam.value = param.default_value;
                currentParam.mod_config.base = param.default_value;
                if (found != effect.params.end()) currentParam = found->second;
                const std::string key = param.key;
                // The mask's Shape is a discrete choice, not a slider.
                if (spec->kind == "mask" && param.key == "shape") {
                    auto* shapeRow = new QWidget(host);
                    auto* shapeLayout = new QHBoxLayout(shapeRow);
                    shapeLayout->setContentsMargins(4, 1, 4, 1);
                    shapeLayout->setSpacing(6);
                    auto* shapeLabel = new QLabel(QStringLiteral("Shape"), shapeRow);
                    shapeLabel->setFixedWidth(72);
                    ui::applyStoredStyle(
                        shapeLabel,
                        QStringLiteral("color:%1;font-size:%2px;background:transparent;")
                            .arg(QLatin1String(resolume::kLabel))
                            .arg(resolume::kFontSmall));
                    auto* shapeCombo = new QComboBox(shapeRow);
                    shapeCombo->addItems({QStringLiteral("None (mask file only)"),
                                          QStringLiteral("Circle"),
                                          QStringLiteral("Rectangle"),
                                          QStringLiteral("Linear Wipe")});
                    shapeCombo->setCurrentIndex(std::clamp(
                        static_cast<int>(std::lround(currentParam.value)), 0,
                        shapeCombo->count() - 1));
                    ui::applyStoredStyle(
                        shapeCombo,
                        QStringLiteral(
                            "QComboBox{background:%1;border:1px solid %2;color:%3;"
                            "font-size:%4px;padding:1px 4px;}"
                            "QComboBox QAbstractItemView{background:%1;color:%3;"
                            "selection-background-color:%5;}")
                            .arg(QLatin1String(resolume::kPanel))
                            .arg(QLatin1String(resolume::kBorder))
                            .arg(QLatin1String(resolume::kLabel))
                            .arg(resolume::kFontSmall)
                            .arg(QLatin1String(resolume::kEffect)));
                    QObject::connect(
                        shapeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), host,
                        [edit, index](int choice) {
                            edit([index, choice](std::vector<core::Effect>& list) {
                                if (index >= list.size()) return;
                                auto& target = list[index];
                                if (auto it = target.params.find("shape");
                                    it != target.params.end())
                                    it->second.value = static_cast<float>(choice);
                            });
                        });
                    shapeLayout->addWidget(shapeLabel);
                    shapeLayout->addWidget(shapeCombo, 1);
                    rowsLayout->addWidget(shapeRow);
                    continue;
                }
                addControl(rowsLayout, QString::fromStdString(param.label), param.minimum,
                           param.maximum, param.default_value, currentParam,
                           [key](core::Effect& target, const core::ModConfig& nextCfg) {
                               target.params[key].value = nextCfg.base;
                               if (nextCfg.mode == core::ModMode::Basic && !nextCfg.drawer_open)
                                   target.params[key].mod_config = core::ModConfig{};
                               else
                                   target.params[key].mod_config = nextCfg;
                           },
                           index, key);
            }
        }
        if (spec && spec->kind == "mask") {
            // Mask file: SVG or raster image whose alpha / luminance multiplies the shape.
            const QString path = QString::fromStdString(effect.mask_path);
            const QFileInfo fileInfo(path);
            QString display = path.isEmpty() ? QStringLiteral("None (procedural shape only)")
                                             : fileInfo.fileName();
            if (!path.isEmpty() && !fileInfo.exists())
                display += QStringLiteral(" (missing)");
            auto* fileRow = new QWidget(host);
            auto* fileLayout = new QVBoxLayout(fileRow);
            fileLayout->setContentsMargins(4, 4, 4, 2);
            fileLayout->setSpacing(3);
            auto* fileLabel =
                new QLabel(QStringLiteral("Mask file: %1").arg(display), fileRow);
            fileLabel->setToolTip(path);
            fileLabel->setWordWrap(true);
            ui::applyStoredStyle(
                fileLabel, QStringLiteral("color:%1;font-size:%2px;background:transparent;")
                               .arg(QLatin1String(resolume::kLabel))
                               .arg(resolume::kFontSmall));
            auto* fileButtons = new QWidget(fileRow);
            auto* fileButtonsLayout = new QHBoxLayout(fileButtons);
            fileButtonsLayout->setContentsMargins(0, 0, 0, 0);
            fileButtonsLayout->setSpacing(4);
            const QString smallButtonStyle =
                QStringLiteral("QPushButton{background:#1E1E1E;border:1px solid %1;"
                               "color:#C8C8C8;font-size:%2px;padding:1px 8px;}"
                               "QPushButton:hover{background:#262626;color:#E8E8E8;}"
                               "QPushButton:disabled{color:#5A5A5E;}")
                    .arg(QLatin1String(resolume::kBorder))
                    .arg(resolume::kFontSmall);
            auto* browse = new QPushButton(QStringLiteral("Browse SVG / Image..."), fileButtons);
            browse->setFixedHeight(20);
            ui::applyStoredStyle(browse, smallButtonStyle);
            auto* clear = new QPushButton(QStringLiteral("Clear"), fileButtons);
            clear->setFixedHeight(20);
            clear->setEnabled(!path.isEmpty());
            ui::applyStoredStyle(clear, smallButtonStyle);
            fileButtonsLayout->addWidget(browse, 1);
            fileButtonsLayout->addWidget(clear);

            // Same SVG-Edit browser editor as the node `svg` node: edits are pushed live to
            // the mask file, so the clip mask updates while drawing.
            auto* editSvgButton = new QPushButton(QStringLiteral("Edit SVG..."), fileRow);
            editSvgButton->setFixedHeight(20);
            editSvgButton->setToolTip(QStringLiteral(
                "Open the SVG-Edit browser editor. Without an SVG mask file this creates a "
                "custom white-on-transparent SVG shape whose drawn areas reveal the clip; "
                "transparent areas hide it. Changes save live to the mask file."));
            ui::applyStoredStyle(editSvgButton, smallButtonStyle);
            QObject::connect(
                editSvgButton, &QPushButton::clicked, host,
                [edit, refresh, index, host, path] {
                    QString livePath;
                    QString document;
                    const QFileInfo current(path);
                    if (!path.isEmpty() && current.exists() && current.isFile() &&
                        path.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive)) {
                        QFile file(path);
                        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                            document = QString::fromUtf8(file.readAll());
                            if (!document.trimmed().isEmpty()) livePath = path;
                        }
                    }
                    const bool freshFile = livePath.isEmpty();
                    if (freshFile) {
                        // No SVG mask yet (empty or raster mask): start a new custom shape.
                        livePath = newLiveSvgFilePath(QStringLiteral("mask"));
                        document = defaultMaskSvg();
                    }
                    if (!writeLiveSvgFile(livePath, document, host->window())) return;
                    edit([index, livePath, freshFile](std::vector<core::Effect>& list) {
                        if (index >= list.size()) return;
                        core::Effect& target = list[index];
                        target.mask_path = livePath.toStdString();
                        // A new editor document defines the shape: drop the default Circle
                        // so it does not crop the drawing (Rectangle/Linear would still
                        // combine as an intersection, matching the Browse behavior).
                        if (freshFile) {
                            if (auto shape = target.params.find("shape");
                                shape != target.params.end() &&
                                std::lround(shape->second.value) <= 1)
                                shape->second.value = 0.0f;
                        }
                    });
                    QTimer::singleShot(0, host, refresh);
                    // Chessboard backdrop: mask SVGs are white shapes on transparency and
                    // SVG-Edit's default white page would hide them while drawing.
                    launchSvgLiveEditor(livePath, host->window(),
                                        QStringLiteral("chessboard"));
                });
            QObject::connect(
                browse, &QPushButton::clicked, host,
                [edit, refresh, index, host, path] {
                    QString startDir;
                    if (!path.isEmpty()) startDir = QFileInfo(path).absolutePath();
                    const QString file = QFileDialog::getOpenFileName(
                        host->window(), QStringLiteral("Choose mask file (SVG or image)"),
                        startDir,
                        QStringLiteral("Mask files (*.svg *.png *.jpg *.jpeg *.bmp *.webp);;"
                                       "SVG (*.svg);;"
                                       "Images (*.png *.jpg *.jpeg *.bmp *.webp);;"
                                       "All files (*)"));
                    if (file.isEmpty()) return;
                    edit([index, file](std::vector<core::Effect>& list) {
                        if (index >= list.size()) return;
                        core::Effect& target = list[index];
                        target.mask_path = file.toStdString();
                        // A picked mask file defines the shape unless a rectangle or
                        // linear wipe was chosen explicitly (then both are combined).
                        if (auto shape = target.params.find("shape");
                            shape != target.params.end() &&
                            std::lround(shape->second.value) <= 1)
                            shape->second.value = 0.0f;
                    });
                    QTimer::singleShot(0, host, refresh);
                });
            QObject::connect(clear, &QPushButton::clicked, host,
                             [edit, refresh, index, host] {
                                 edit([index](std::vector<core::Effect>& list) {
                                     if (index >= list.size()) return;
                                     core::Effect& target = list[index];
                                     target.mask_path.clear();
                                     // Do not leave the effect as an invisible no-op.
                                     if (auto shape = target.params.find("shape");
                                         shape != target.params.end() &&
                                         std::lround(shape->second.value) == 0)
                                         shape->second.value = 1.0f;
                                 });
                                 QTimer::singleShot(0, host, refresh);
                             });
            fileLayout->addWidget(fileLabel);
            fileLayout->addWidget(fileButtons);
            fileLayout->addWidget(editSvgButton);
            rowsLayout->addWidget(fileRow);
        }
        addControl(rowsLayout, QStringLiteral("Mix"), 0.0f, 1.0f, 1.0f, effect.mix,
                   [](core::Effect& target, const core::ModConfig& nextCfg) {
                       target.mix.value = nextCfg.base;
                       if (nextCfg.mode == core::ModMode::Basic && !nextCfg.drawer_open)
                           target.mix.mod_config = core::ModConfig{};
                       else
                           target.mix.mod_config = nextCfg;
                   },
                   index, "__mix__");
        bodyWidget->setVisible(!effect.collapsed);
        cardLayout->addWidget(bodyWidget);
        body->addWidget(card);
        slotInfos.push_back(EffectStackSlot{
            false, static_cast<int>(index), card, head,
            [toggleCollapse] { toggleCollapse(); }});

        QObject::connect(bypass, &QToolButton::toggled, host,
                         [edit, refresh, index, host](bool bypassed) {
                             edit([index, bypassed](std::vector<core::Effect>& list) {
                                 if (index < list.size())
                                     list[index].enabled = !bypassed;
                             });
                             QTimer::singleShot(0, host, refresh);
                         });
        QObject::connect(remove, &QToolButton::clicked, host,
                         [edit, refresh, index, host, onRemoveEffect] {
                             if (onRemoveEffect) {
                                 onRemoveEffect(static_cast<int>(index));
                             } else {
                                 edit([index](std::vector<core::Effect>& list) {
                                     if (index < list.size())
                                         list.erase(list.begin() + index);
                                 });
                             }
                             QTimer::singleShot(0, host, refresh);
                         });

        if (vslot + 1 < slotCount) {
            auto* separator = new QFrame(host);
            separator->setFixedHeight(1);
            ui::applyStoredStyle(separator, 
                QStringLiteral("background:%1;border:none;").arg(QLatin1String(resolume::kBorder)));
            body->addWidget(separator);
        }
    }

    // Context menu fallback for keyboard/precision reordering (drag is the primary way).
    for (int vslot = 0; vslot < static_cast<int>(slotInfos.size()); ++vslot) {
        if (slotInfos[static_cast<size_t>(vslot)].transform) continue;
        QWidget* head = slotInfos[static_cast<size_t>(vslot)].handle;
        if (!head) continue;
        head->setContextMenuPolicy(Qt::CustomContextMenu);
        const std::vector<EffectStackSlot> snapshot = slotInfos;
        QObject::connect(head, &QWidget::customContextMenuRequested, host,
                         [snapshot, vslot, head, host, commitSlots](const QPoint& position) {
                             QMenu menu(head);
                             QAction* up = menu.addAction(QStringLiteral("Move up"));
                             QAction* down = menu.addAction(QStringLiteral("Move down"));
                             up->setEnabled(vslot > 0);
                             down->setEnabled(vslot + 1 < static_cast<int>(snapshot.size()));
                             QAction* chosen = menu.exec(head->mapToGlobal(position));
                             if (!chosen) return;
                             std::vector<EffectStackSlot> next = snapshot;
                             if (chosen == up && vslot > 0)
                                 std::swap(next[static_cast<size_t>(vslot)],
                                           next[static_cast<size_t>(vslot) - 1]);
                             else if (chosen == down &&
                                      vslot + 1 < static_cast<int>(next.size()))
                                 std::swap(next[static_cast<size_t>(vslot)],
                                           next[static_cast<size_t>(vslot) + 1]);
                             else
                                 return;
                             commitSlots(next);
                         });
    }

    // Install the drag-and-drop reorder controller on the stack container. Counters are
    // parented to the long-lived host; controllers whose old container was deleted are
    // detached and destroyed here so their QPointers are already null.
    QWidget* container = body->parentWidget() ? body->parentWidget() : host;
    for (auto it = g_effectStackReorder.begin(); it != g_effectStackReorder.end();) {
        if (!it->second) {
            it = g_effectStackReorder.erase(it);
            continue;
        }
        if (!it->second->isAlive()) {
            EffectStackReorder* dead = it->second;
            dead->detach();
            delete dead;
            it = g_effectStackReorder.erase(it);
            continue;
        }
        ++it;
    }
    if (auto it = g_effectStackReorder.find(container); it != g_effectStackReorder.end()) {
        if (it->second) {
            it->second->detach();
            delete it->second;
        }
        g_effectStackReorder.erase(it);
    }
    if (slotInfos.size() >= 2) {
        auto* reorder = new EffectStackReorder(
            host, container, slotInfos,
            [commitSlots](const std::vector<EffectStackSlot>& ordered) { commitSlots(ordered); });
        g_effectStackReorder.emplace(container, reorder);
    }

    // Test hook: RONA_FX_TEST_REORDER moves the first effect that sits after Transform to
    // just before it, exercising the same commit path as a drag-and-drop reorder.
    if (hasTransform && !effects.empty() && qEnvironmentVariableIsSet("RONA_FX_TEST_REORDER")) {
        const std::vector<EffectStackSlot> snapshot = slotInfos;
        QTimer::singleShot(1200, host, [snapshot, commitSlots] {
            int transformPos = -1;
            int effectPos = -1;
            for (int i = 0; i < static_cast<int>(snapshot.size()); ++i) {
                if (snapshot[static_cast<size_t>(i)].transform) transformPos = i;
                else if (effectPos < 0) effectPos = i;
            }
            if (transformPos < 0 || effectPos < 0 || effectPos < transformPos) return;
            std::vector<EffectStackSlot> next = snapshot;
            EffectStackSlot moved = next[static_cast<size_t>(effectPos)];
            next.erase(next.begin() + effectPos);
            next.insert(next.begin() + transformPos, moved);
            commitSlots(next);
        });
    }
}

/// Clip resize modes are stored as ints (0 Fill, 1 Fit, 2 Stretch, 3 Original), while the
/// monitor menu speaks FitMode. Keep the two mappings in one place.
core::FitMode fitModeFromClipResize(int resize) {
    switch (resize) {
        case 0: return core::FitMode::Fill;
        case 2: return core::FitMode::Stretch;
        case 3: return core::FitMode::OneToOne;
        default: return core::FitMode::Fit;
    }
}

int clipResizeFromFitMode(core::FitMode mode) {
    switch (mode) {
        case core::FitMode::Fill: return 0;
        case core::FitMode::Stretch: return 2;
        case core::FitMode::OneToOne: return 3;
        default: return 1;
    }
}

/// Blank page used when an HTML source is created without a file or URL.
QString blankHtmlPage() {
    return QStringLiteral(
        "data:text/html,<body style='margin:0;background:%230E0E10;color:%234FE6DA;"
        "font:48px sans-serif;display:grid;place-items:center'>Rona HTML</body>");
}

/// CodePen-style starting point for an inline Website source.
QString codeTemplateHtml() {
    return QStringLiteral(R"(<div class="stage">
  <h1>RONA</h1>
  <p>HTML &middot; CSS &middot; JS</p>
</div>)");
}

QString codeTemplateCss() {
    return QStringLiteral(R"(html, body {
  margin: 0;
  height: 100%;
  background: transparent;
  overflow: hidden;
  font-family: "Segoe UI", sans-serif;
}
.stage {
  height: 100%;
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
}
h1 {
  margin: 0;
  font-size: 96px;
  letter-spacing: 6px;
  background: linear-gradient(90deg, #80FFD2, #6EC6FF);
  background-clip: text;
  -webkit-background-clip: text;
  color: transparent;
}
p {
  margin: 8px 0 0;
  letter-spacing: 3px;
  color: #8E8E93;
  font-size: 14px;
  text-transform: uppercase;
})");
}

QString codeTemplateJs() {
    return QStringLiteral(R"(const stage = document.querySelector('.stage');
let t = 0;
setInterval(() => {
  t += 0.016;
  stage.style.transform = `rotate(${Math.sin(t) * 3}deg)`;
}, 16);
console.log('website code running');)");
}

std::string fileUrl(const QString& path) {
    return QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString().toStdString();
}

core::Clip makeVideoClip(const QString& path) {
    core::Clip clip;
    clip.name = QFileInfo(path).completeBaseName().toStdString();
    core::json settings{{"is_local_file", true},
                        {"local_file", path.toStdString()},
                        {"looping", true},
                        {"restart_on_activate", false},
                        {"close_when_inactive", false},
                        {"clear_on_media_end", false},
                        {"hw_decode", true}};
    clip.source = core::json{
        {"type", "obs"}, {"id", "ffmpeg_source"}, {"settings", std::move(settings)}};
    return clip;
}

core::Clip makeImageClip(const QString& path) {
    core::Clip clip;
    clip.name = QFileInfo(path).completeBaseName().toStdString();
    clip.source = core::json{
        {"type", "obs"},
        {"id", "image_source"},
        {"settings", {{"file", path.toStdString()}, {"unload", false}}}};
    return clip;
}

/// Local .html file dropped on a cell: a browser clip pointing at that file.
core::Clip makeBrowserClip(const QString& path, int width, int height) {
    core::Clip clip;
    clip.name = QFileInfo(path).completeBaseName().toStdString();
    core::json settings{{"url", fileUrl(path)},
                        {"local_file", true},
                        {"width", width},
                        {"height", height},
                        {"fps_custom", false},
                        {"fps", 30},
                        {"shutdown_when_not_visible", true},
                        {"restart_when_active", true},
                        {"reroute_audio", false}};
    clip.source = core::json{
        {"type", "obs"}, {"id", "browser_source"}, {"settings", std::move(settings)}};
    return clip;
}
} // namespace

/// A collapsible card inside the Clip inspector, with a section header like Resolume's
/// clip panel sections.
class InspectorSection : public QWidget {
public:
    explicit InspectorSection(const QString& title, QWidget* parent = nullptr)
        : QWidget(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);

        auto* headerRow = new QWidget(this);
        headerRow->setFixedHeight(resolume::kSectionHeight);
        ui::applyStoredStyle(headerRow, 
            QStringLiteral("QWidget#ronaSectionHead{background:%1;"
                           "border-bottom:1px solid %2;}")
                .arg(QLatin1String(resolume::kSection))
                .arg(QLatin1String(resolume::kSectionBorder)));
        headerRow->setObjectName(QStringLiteral("ronaSectionHead"));
        auto* headerLayout = new QHBoxLayout(headerRow);
        headerLayout->setContentsMargins(0, 0, 2, 0);
        headerLayout->setSpacing(4);

        header_ = new QToolButton(headerRow);
        header_->setObjectName(QStringLiteral("ronaSectionButton"));
        header_->setText(title);
        header_->setCheckable(false);
        header_->setArrowType(Qt::RightArrow);
        header_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        header_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        header_->setCursor(Qt::PointingHandCursor);
        header_->setFixedHeight(resolume::kSectionHeight);
        header_->setIconSize(QSize(8, 8));
        ui::applyStoredStyle(header_, QStringLiteral(
            "QToolButton{border:none;background:transparent;"
            "color:%1;font-size:%2px;font-weight:600;padding:0 4px;text-align:left;}"
            "QToolButton:hover{color:#E8FFF8;}")
                                   .arg(QLatin1String(resolume::kSectionText))
                                   .arg(resolume::kFontSmall));
        headerLayout->addWidget(header_, 1);
        headerLayout_ = headerLayout;
        outer->addWidget(headerRow);

        body_ = new QWidget(this);
        bodyLayout_ = new QVBoxLayout(body_);
        bodyLayout_->setContentsMargins(2, 3, 0, 6);
        bodyLayout_->setSpacing(3);
        outer->addWidget(body_);

        QObject::connect(header_, &QToolButton::clicked, this, [this] {
            applyOpen(!open_);
            if (onToggle_) onToggle_(open_);
        });
         // Start compact: users expand only the inspector section they need.
         applyOpen(false);
    }

    /// Programmatic state change; does not notify the toggle callback.
    void setOpen(bool open) { applyOpen(open); }

    /// Called when the user expands or collapses the section.
    void setToggleCallback(std::function<void(bool)> callback) {
        onToggle_ = std::move(callback);
    }

    QVBoxLayout* body() const { return bodyLayout_; }
    QWidget* bodyWidget() const { return body_; }

    /// Adds a small control at the right of the section header (Timeline picker, P button).
    void addHeaderWidget(QWidget* widget) {
        if (!headerLayout_ || !widget) return;
        headerLayout_->addWidget(widget, 0, Qt::AlignVCenter);
    }

private:
    void applyOpen(bool open) {
        open_ = open;
        body_->setVisible(open);
        header_->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    }

    QToolButton* header_ = nullptr;
    QBoxLayout* headerLayout_ = nullptr;
    QWidget* body_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;
    std::function<void(bool)> onToggle_;
    bool open_ = true;
};

/// Deterministic decorative waveform for a source card. Real peak data is not cached for
/// media yet, so this keeps the Resolume card readable without faking playback state.
QPixmap waveformPixmap(const QString& seed, int width, int height, const QColor& color) {
    QPixmap pixmap(width, height);
    pixmap.fill(ui::themedColor("#121014"));
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    uint32_t hash = static_cast<uint32_t>(qHash(seed));
    const int mid = height / 2;
    painter.setPen(QPen(color, 1.0));
    for (int x = 0; x < width; ++x) {
        hash = hash * 1664525u + 1013904223u;
        const double noise = static_cast<double>((hash >> 16) & 0xFFFFu) / 65535.0;
        const int amplitude = std::max(
            1, static_cast<int>(std::lround((0.12 + noise * 0.38) * height)));
        painter.drawLine(x, mid - amplitude / 2, x, mid + amplitude / 2);
    }
    painter.setPen(QPen(ui::themedColor(QColor(255, 255, 255, 36)), 1.0));
    painter.drawLine(0, mid, width, mid);
    return pixmap;
}

/// Resolume's Audio/Video source card: a tinted header with a thumbnail, name, codec and
/// duration, a close button and an optional extra row of header buttons. The body collapses
/// when the header is clicked, so the panel folds like the reference.
class SourceCard : public QWidget {
public:
    SourceCard(const QString& background, const QString& border, const QString& textColor,
               const QString& title, const QString& subtitle, const QString& meta,
               const QPixmap& thumbnail, QWidget* parent = nullptr)
        : QWidget(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);

        head_ = new QWidget(this);
        head_->setFixedHeight(58);
        ui::applyStoredStyle(head_, QStringLiteral("QWidget{background:%1;border-bottom:1px solid %2;}")
                                 .arg(background, border));
        auto* headLayout = new QHBoxLayout(head_);
        headLayout->setContentsMargins(5, 4, 4, 4);
        headLayout->setSpacing(6);

        auto* image = new QLabel(head_);
        image->setFixedSize(58, 36);
        ui::applyStoredStyle(image, QStringLiteral("background:#0B0B0D;border:none;"));
        if (!thumbnail.isNull()) {
            const QPixmap scaled = thumbnail.scaled(58, 36, Qt::KeepAspectRatioByExpanding,
                                                    Qt::SmoothTransformation);
            image->setPixmap(scaled.copy((scaled.width() - 58) / 2,
                                         (scaled.height() - 36) / 2, 58, 36));
        }
        headLayout->addWidget(image);

        auto* text = new QVBoxLayout();
        text->setContentsMargins(0, 0, 0, 0);
        text->setSpacing(0);
        title_ = new QLabel(title, head_);
        ui::applyStoredStyle(title_, QStringLiteral("color:%1;font-size:11px;font-weight:700;"
                                             "background:transparent;border:none;")
                                  .arg(textColor));
        subtitle_ = new QLabel(subtitle, head_);
        ui::applyStoredStyle(subtitle_, QStringLiteral("color:%1;font-size:9px;"
                                                "background:transparent;border:none;")
                                     .arg(QString::fromLatin1(resolume::kValue)));
        meta_ = new QLabel(meta, head_);
        ui::applyStoredStyle(meta_, QStringLiteral("color:%1;font-size:9px;"
                                            "background:transparent;border:none;")
                                 .arg(QString::fromLatin1(resolume::kLabel)));
        title_->setTextInteractionFlags(Qt::NoTextInteraction);
        text->addWidget(title_);
        text->addWidget(subtitle_);
        text->addWidget(meta_);
        headLayout->addLayout(text, 1);

        close_ = new QToolButton(head_);
        close_->setText(QStringLiteral("\u2715"));
        close_->setFixedSize(16, 16);
        close_->setCursor(Qt::PointingHandCursor);
        ui::applyStoredStyle(close_, QStringLiteral(
            "QToolButton{border:none;background:transparent;color:#E8E8EC;font-size:10px;}"
            "QToolButton:hover{color:#FFFFFF;}"));
        QObject::connect(close_, &QToolButton::clicked, this, [this] {
            if (onClose_) onClose_();
        });
        headLayout->addWidget(close_, 0, Qt::AlignTop);

        outer->addWidget(head_);
        body_ = new QWidget(this);
        bodyLayout_ = new QVBoxLayout(body_);
        bodyLayout_->setContentsMargins(3, 3, 0, 5);
        bodyLayout_->setSpacing(3);
        outer->addWidget(body_);

        for (QWidget* watcher : {static_cast<QWidget*>(head_), static_cast<QWidget*>(image),
                                 static_cast<QWidget*>(title_), static_cast<QWidget*>(subtitle_),
                                 static_cast<QWidget*>(meta_)}) {
            watcher->installEventFilter(this);
            watcher->setCursor(Qt::PointingHandCursor);
        }
    }

    QVBoxLayout* body() const { return bodyLayout_; }
    void addHeaderWidget(QWidget* widget) {
        auto* layout = qobject_cast<QHBoxLayout*>(head_->layout());
        if (!layout || !widget) return;
        layout->insertWidget(layout->count() - 1, widget, 0, Qt::AlignVCenter);
    }
    void setOnClose(std::function<void()> callback) { onClose_ = std::move(callback); }
    void setOnToggle(std::function<void(bool)> callback) { onToggle_ = std::move(callback); }
    void setOpen(bool open) { open_ = open; body_->setVisible(open); }
    bool isOpen() const { return open_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::MouseButtonRelease) {
            open_ = !open_;
            body_->setVisible(open_);
            if (onToggle_) onToggle_(open_);
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    QWidget* head_ = nullptr;
    QWidget* body_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* subtitle_ = nullptr;
    QLabel* meta_ = nullptr;
    QToolButton* close_ = nullptr;
    std::function<void()> onClose_;
    std::function<void(bool)> onToggle_;
    bool open_ = true;
};

/// Resolume's cue-point row: six fixed slots. Each slot is a short cue button (coloured
/// once the slot holds a time) followed by a longer trigger button that launches the clip
/// from that cue. Empty slots mirror the reference's dark chevron placeholders.
class CueStrip : public QWidget {
public:
    explicit CueStrip(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(24);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    void setCues(const std::vector<float>& cues) {
        cues_ = cues;
        update();
    }

    std::function<void(int)> onSet;     ///< empty cue button: store the playhead there
    std::function<void(int)> onSelect;  ///< filled cue button: jump to the cue
    std::function<void(int)> onTrigger; ///< long button: trigger the clip from the cue
    std::function<void(int)> onRemove;  ///< right-click a filled cue button

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        for (int i = 0; i < kSlots; ++i) {
            const QRectF slot = slotRect(i);
            const QRectF cue = cueRect(i);
            const bool filled = i < static_cast<int>(cues_.size());
            const bool hover = hover_ == i;

            QPainterPath cuePath;
            cuePath.moveTo(cue.left() + 3.0, cue.top());
            cuePath.lineTo(cue.right() - 5.0, cue.top());
            cuePath.lineTo(cue.right(), cue.center().y());
            cuePath.lineTo(cue.right() - 5.0, cue.bottom());
            cuePath.lineTo(cue.left() + 3.0, cue.bottom());
            cuePath.quadTo(cue.left(), cue.bottom(), cue.left(), cue.bottom() - 3.0);
            cuePath.lineTo(cue.left(), cue.top() + 3.0);
            cuePath.quadTo(cue.left(), cue.top(), cue.left() + 3.0, cue.top());
            painter.setPen(filled ? QPen(Qt::NoPen)
                                  : QPen(ui::themedColor(QColor(hover ? "#4A4A52" : "#34343A")), 1.0));
            painter.setBrush(filled ? ui::token("accent")
                                    : ui::themedColor(QColor(hover ? "#2E2E34" : "#232327")));
            painter.drawPath(cuePath);

            QPainterPath triggerPath;
            const double tx = cue.right();
            const double ty = slot.top();
            const double tw = slot.right() - cue.right();
            const double th = slot.height();
            triggerPath.moveTo(tx + 5.0, ty);
            triggerPath.lineTo(tx + tw - 3.0, ty);
            triggerPath.quadTo(tx + tw, ty, tx + tw, ty + 3.0);
            triggerPath.lineTo(tx + tw, ty + th - 3.0);
            triggerPath.quadTo(tx + tw, ty + th, tx + tw - 3.0, ty + th);
            triggerPath.lineTo(tx + 5.0, ty + th);
            triggerPath.lineTo(tx, ty + th * 0.5);
            triggerPath.closeSubpath();
            painter.setPen(QPen(filled ? ui::token("accent").darker(190) : ui::themedColor("#2C2C31"), 1.0));
            painter.setBrush(filled ? ui::token("accent").darker(hover ? 140 : 165)
                                    : ui::themedColor(QColor(hover ? "#26262B" : "#1C1C20")));
            painter.drawPath(triggerPath);
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        const double x = event->position().x();
        const int slot = slotAt(x);
        if (slot < 0) return;
        const bool filled = slot < static_cast<int>(cues_.size());
        const bool trigger = x > cueRect(slot).right();
        if (event->button() == Qt::RightButton) {
            if (filled && !trigger && onRemove) onRemove(slot);
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        if (!filled) {
            if (onSet) onSet(slot);
            return;
        }
        if (trigger) {
            if (onTrigger) onTrigger(slot);
        } else if (onSelect) {
            onSelect(slot);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const int slot = slotAt(event->position().x());
        if (slot != hover_) {
            hover_ = slot;
            update();
        }
    }

    void leaveEvent(QEvent* event) override {
        hover_ = -1;
        update();
        QWidget::leaveEvent(event);
    }

private:
    static constexpr int kSlots = 6;

    double slotWidth() const {
        const double gap = 4.0;
        return std::max(8.0, (width() - 2.0 - gap * (kSlots - 1)) / kSlots);
    }
    QRectF slotRect(int index) const {
        const double gap = 4.0;
        const double w = slotWidth();
        return QRectF(1.0 + index * (w + gap), 2.0, w, height() - 4.0);
    }
    QRectF cueRect(int index) const {
        const QRectF slot = slotRect(index);
        return QRectF(slot.left(), slot.top(), slot.width() * 0.42, slot.height());
    }
    int slotAt(double x) const {
        for (int i = 0; i < kSlots; ++i)
            if (slotRect(i).contains(x, slotRect(i).center().y())) return i;
        return -1;
    }

    std::vector<float> cues_;
    int hover_ = -1;
};

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    comp_ = core::Composition::create_default();
    comp_.name = "Rona Set";
    // New projects author at 1080p; the core default stays 1280x720 for model parity and
    // projects bring their own canvas size.
    comp_.width = 1920;
    comp_.height = 1080;

    const int extraLayers = qEnvironmentVariableIntValue("RONA_LAYERS");
    while (extraLayers > 0 && static_cast<int>(comp_.layers.size()) < extraLayers) {
        core::Layer layer;
        layer.name = "Layer " + std::to_string(comp_.layers.size() + 1);
        layer.clips.resize(comp_.columns.size());
        comp_.layers.push_back(std::move(layer));
    }

    mix_.comp = &comp_;
    mix_.layers.assign(comp_.layers.size(), render::LayerRuntime{});
    errorColumn_.assign(comp_.layers.size(), std::nullopt);
    lastLayerColumn_.assign(comp_.layers.size(), -1);

    resolumeLink_ = new platform::ResolumeLink(this);
    connect(resolumeLink_, &platform::ResolumeLink::statusChanged, this,
            [this] { refreshResolumeUi(); });
    connect(resolumeLink_, &platform::ResolumeLink::topologyChanged, this, [this] {
        refreshResolumeUi();
        syncResolumeLink(true);
    });

    buildUi();
    elapsed_.start();
    applyResolumeUiSettings(true);

    // Pages are served from here so the injected scroll script can be delivered; the
    // listener must exist before any browser source is created.
    render::html::start();

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &MainWindow::tick);
    timer_->start(33);

    refreshGrid();
    setWindowTitle(QStringLiteral("Rona"));
    if (qEnvironmentVariableIsSet("RONA_REF_LAYOUT"))
        resize(1911, 1002);
    else
        resize(1900, 990);

    const QString autoSource = qEnvironmentVariable("RONA_ADD_SOURCE");
    if (!autoSource.isEmpty())
        QTimer::singleShot(0, this, [this, autoSource] { addCuratedSource(autoSource); });

    if (!layoutRestored_) QTimer::singleShot(0, this, &MainWindow::applyDefaultSizes);

    // Undo: snapshot when a gesture ends (global mouse release) and on a slow timer for
    // keyboard/menu edits. UndoState copies the document plus the playback mapping.
    undoBaseline_ = captureUndoState();
    undoBaselineValid_ = true;
    auto* undoTimer = new QTimer(this);
    connect(undoTimer, &QTimer::timeout, this, [this] { commitUndo(false, true); });
    undoTimer->start(500);
    qApp->installEventFilter(this);
    ExternalControlHub::instance().start();
}

MainWindow::~MainWindow() {
    if (timer_) timer_->stop();
    ExternalControlHub::instance().stop();
    MidiInput::instance().shutdown();
    destroyOutputs();
#if defined(RONA_HAVE_OBS)
    if (interactionSource_) {
        if (clipPreview_) clipPreview_->setInteractionSource(nullptr);
        obs_source_release(static_cast<obs_source_t*>(interactionSource_));
        interactionSource_ = nullptr;
    }
#endif
    delete clipPreview_;
    clipPreview_ = nullptr;
    delete preview_;
    preview_ = nullptr;
#if defined(RONA_HAVE_OBS)
    if (previewSource_) {
        obs_source_release(static_cast<obs_source_t*>(previewSource_));
        previewSource_ = nullptr;
    }
#endif
}

void MainWindow::buildUi() {
    // Dock headers are decided after tab groups settle, so layout changes debounce into a
    // single refresh instead of racing addDockWidget/tabifyDockWidget.
    dockHeaderTimer_ = new QTimer(this);
    dockHeaderTimer_->setSingleShot(true);
    // Debounce: dock headers only need refreshing after the layout settles, not on every
    // layout request the status bar produces.
    dockHeaderTimer_->setInterval(250);
    connect(dockHeaderTimer_, &QTimer::timeout, this, &MainWindow::refreshDockHeaders);

    // --- menus ---
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("File"));
    auto* newProjectAction = fileMenu->addAction(QStringLiteral("New"));
    newProjectAction->setShortcut(QKeySequence::New);
    connect(newProjectAction, &QAction::triggered, this, &MainWindow::resetProject);
    fileMenu->addSeparator();
    auto* open = fileMenu->addAction(QStringLiteral("Open..."));
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this, &MainWindow::openProject);
    auto* save = fileMenu->addAction(QStringLiteral("Save"));
    save->setShortcut(QKeySequence::Save);
    connect(save, &QAction::triggered, this, [this] { saveProject(false); });
    auto* saveAs = fileMenu->addAction(QStringLiteral("Save As..."));
    saveAs->setShortcut(QKeySequence::SaveAs);
    connect(saveAs, &QAction::triggered, this, [this] { saveProject(true); });
    QMenu* editMenu = menuBar()->addMenu(QStringLiteral("Edit"));
    undoAction_ = editMenu->addAction(QStringLiteral("Undo"));
    undoAction_->setShortcut(QKeySequence::Undo);
    connect(undoAction_, &QAction::triggered, this, &MainWindow::undo);
    redoAction_ = editMenu->addAction(QStringLiteral("Redo"));
    redoAction_->setShortcut(QKeySequence::Redo);
    connect(redoAction_, &QAction::triggered, this, &MainWindow::redo);
    undoAction_->setEnabled(false);
    redoAction_->setEnabled(false);

    QMenu* layerMenu = menuBar()->addMenu(QStringLiteral("Layer"));
    auto* newLayerAction = layerMenu->addAction(QStringLiteral("New Layer"));
    newLayerAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
    connect(newLayerAction, &QAction::triggered, this, [this] { addLayer(-1); });
    auto* insertAboveAction = layerMenu->addAction(QStringLiteral("Insert Layer Above"));
    connect(insertAboveAction, &QAction::triggered, this, [this] {
        addLayer(selectedLayer_ >= 0 ? selectedLayer_ : 0);
    });
    auto* insertBelowAction = layerMenu->addAction(QStringLiteral("Insert Layer Below"));
    connect(insertBelowAction, &QAction::triggered, this, [this] {
        addLayer(selectedLayer_ >= 0 ? selectedLayer_ + 1 : -1);
    });
    layerMenu->addSeparator();
    auto* dupLayerAction = layerMenu->addAction(QStringLiteral("Duplicate Layer"));
    connect(dupLayerAction, &QAction::triggered, this, [this] {
        duplicateLayer(selectedLayer_ >= 0 ? selectedLayer_ : 0);
    });
    auto* removeLayerAction = layerMenu->addAction(QStringLiteral("Remove Layer"));
    connect(removeLayerAction, &QAction::triggered, this, [this] {
        removeLayer(selectedLayer_ >= 0 ? selectedLayer_
                                        : static_cast<int>(comp_.layers.size()) - 1);
    });
    layerMenu->addSeparator();
    auto* clearLayerAction = layerMenu->addAction(QStringLiteral("Clear Layer"));
    connect(clearLayerAction, &QAction::triggered, this, [this] {
        if (selectedLayer_ >= 0) clearLayer(selectedLayer_);
    });

    QMenu* columnMenu = menuBar()->addMenu(QStringLiteral("Column"));
    auto* trigColAction = columnMenu->addAction(QStringLiteral("Trigger Column"));
    connect(trigColAction, &QAction::triggered, this, [this] {
        launchColumn(selectedColumn_ >= 0 ? selectedColumn_ : 0);
    });
    columnMenu->addSeparator();
    auto* newColAction = columnMenu->addAction(QStringLiteral("New Column"));
    newColAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+M")));
    connect(newColAction, &QAction::triggered, this, [this] { addColumn(-1); });
    auto* insertColBeforeAction = columnMenu->addAction(QStringLiteral("Insert Column Before"));
    connect(insertColBeforeAction, &QAction::triggered, this, [this] {
        addColumn(selectedColumn_ >= 0 ? selectedColumn_ : 0);
    });
    auto* insertColAfterAction = columnMenu->addAction(QStringLiteral("Insert Column After"));
    connect(insertColAfterAction, &QAction::triggered, this, [this] {
        addColumn(selectedColumn_ >= 0 ? selectedColumn_ + 1 : -1);
    });
    columnMenu->addSeparator();
    auto* renameColAction = columnMenu->addAction(QStringLiteral("Rename Column..."));
    connect(renameColAction, &QAction::triggered, this, [this] {
        renameColumn(selectedColumn_ >= 0 ? selectedColumn_ : 0);
    });
    auto* dupColAction = columnMenu->addAction(QStringLiteral("Duplicate Column"));
    connect(dupColAction, &QAction::triggered, this, [this] {
        duplicateColumn(selectedColumn_ >= 0 ? selectedColumn_ : 0);
    });
    auto* remColAction = columnMenu->addAction(QStringLiteral("Remove Column"));
    connect(remColAction, &QAction::triggered, this, [this] {
        removeColumn(selectedColumn_ >= 0 ? selectedColumn_
                                          : static_cast<int>(comp_.columns.size()) - 1);
    });
    columnMenu->addSeparator();
    auto* clearColAction = columnMenu->addAction(QStringLiteral("Clear Column"));
    connect(clearColAction, &QAction::triggered, this, [this] {
        clearColumn(selectedColumn_ >= 0 ? selectedColumn_ : 0);
    });

    QMenu* viewMenu = menuBar()->addMenu(QStringLiteral("View"));

    // --- toolbar ---
    auto* bar = addToolBar(QStringLiteral("Main"));
    bar->setObjectName(QStringLiteral("ronaHeaderToolBar"));
    bar->setMovable(false);

    auto* brand = new QLabel(QStringLiteral("Rona"), this);
    brand->setObjectName(QStringLiteral("ronaBrandLabel"));
    brand->setFont(ui::brandFont(18));
    ui::applyStoredStyle(brand, 
        QStringLiteral("color:%1;padding:0 4px;").arg(ui::token("accent").name()));
    bar->addWidget(brand);

    auto* alpha = new QLabel(QStringLiteral("alpha"), this);
    ui::applyStoredStyle(alpha, QStringLiteral("color:#6E6E73;font-size:9px;padding-right:6px;"));
    bar->addWidget(alpha);

    auto* compName = new QLabel(QString::fromStdString(comp_.name), this);
    ui::applyStoredStyle(compName, QStringLiteral("color:#8E8E93;padding-right:8px;"));
    bar->addWidget(compName);

    bar->addSeparator();

    // Global transport strip (moved from Layer Control into the header). BPM, nudges,
    // TAP, RESYNC and the metronome exist once here; no duplicate transport menu below.
    auto makeTransportButton = [this](const QString& text, const QString& tip) {
        auto* button = new QToolButton(this);
        button->setText(text);
        button->setToolTip(tip);
        button->setFixedSize(30, 24);
        return button;
    };
    auto* transportPlay = makeTransportButton(QStringLiteral("\u25b6"),
                                              QStringLiteral("Play (global transport)"));
    auto* transportPause = makeTransportButton(QStringLiteral("\u2161"),
                                               QStringLiteral("Pause all clips (global transport)"));
    auto* transportStop = makeTransportButton(QStringLiteral("\u25a0"),
                                              QStringLiteral("Stop all clips (global transport)"));
    layerTransportPlay_ = transportPlay;
    layerTransportPause_ = transportPause;
    layerTransportStop_ = transportStop;
    // State styling (hover / pressed / checked / disabled) comes from the themed
    // QToolBar#ronaHeaderToolBar QToolButton rules so every header button matches.
    transportPlay->setCheckable(true);
    transportPause->setCheckable(true);
    transportStop->setCheckable(false);
    bar->addWidget(transportPlay);
    bar->addWidget(transportPause);
    bar->addWidget(transportStop);
    connect(transportPlay, &QToolButton::clicked, this, [this] { globalTransportPlay(); });
    connect(transportPause, &QToolButton::clicked, this, [this] { globalTransportPause(); });
    connect(transportStop, &QToolButton::clicked, this, [this] { globalTransportStop(); });

    bpmBox_ = new QDoubleSpinBox(this);
    bpmBox_->setRange(20.0, 300.0);
    bpmBox_->setDecimals(1);
    bpmBox_->setValue(clock_.bpm());
    bpmBox_->setFixedWidth(92);
    bpmBox_->setToolTip(QStringLiteral("Global BPM"));
    connect(bpmBox_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        clock_.set_bpm(static_cast<float>(v));
        render::AudioEngine::instance().setMetronomeBpm(v);
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.bpm = static_cast<float>(v);
        }
        syncResolumeLink();
    });
    bar->addWidget(bpmBox_);

    auto* nudgeDown = makeTransportButton(QStringLiteral("\u2212"),
                                          QStringLiteral("Nudge BPM down 0.1"));
    auto* nudgeUp = makeTransportButton(QStringLiteral("+"),
                                        QStringLiteral("Nudge BPM up 0.1"));
    bar->addWidget(nudgeDown);
    bar->addWidget(nudgeUp);
    connect(nudgeDown, &QToolButton::clicked, this, [this] {
        if (bpmBox_) bpmBox_->setValue(bpmBox_->value() - 0.1);
    });
    connect(nudgeUp, &QToolButton::clicked, this, [this] {
        if (bpmBox_) bpmBox_->setValue(bpmBox_->value() + 0.1);
    });
    auto* halfBpm = makeTransportButton(QStringLiteral("/2"), QStringLiteral("Half BPM"));
    auto* doubleBpm = makeTransportButton(QStringLiteral("\u00d72"), QStringLiteral("Double BPM"));
    bar->addWidget(halfBpm);
    bar->addWidget(doubleBpm);
    connect(halfBpm, &QToolButton::clicked, this, [this] {
        if (bpmBox_) bpmBox_->setValue(bpmBox_->value() * 0.5);
    });
    connect(doubleBpm, &QToolButton::clicked, this, [this] {
        if (bpmBox_) bpmBox_->setValue(bpmBox_->value() * 2.0);
    });
    auto* tapBpm = makeTransportButton(QStringLiteral("TAP"), QStringLiteral("Tap tempo"));
    auto* resync = makeTransportButton(QStringLiteral("RESYNC"),
                                       QStringLiteral("Resync transport and layer phases"));
    resync->setFixedWidth(64);
    bar->addWidget(tapBpm);
    bar->addWidget(resync);
    connect(tapBpm, &QToolButton::clicked, this, [this] {
        if (!bpmBox_) return;
        bpmBox_->setValue(clock_.tap(time_));
        render::AudioEngine::instance().setMetronomeBpm(bpmBox_->value());
        render::AudioEngine::instance().syncLayerMasterBeat(clock_.beat(), true);
    });
    connect(resync, &QToolButton::clicked, this, [this] {
        render::AudioEngine::instance().syncLayerMasterBeat(clock_.beat(), true);
        if (selectedLayer_ >= 0) syncLayerToTransport(selectedLayer_);
        else setStatusNotice(QStringLiteral("Transport resynced"), 1.5);
    });
    auto* metronome = makeTransportButton(QStringLiteral("\u2669"), QStringLiteral("Metronome"));
    metronome->setCheckable(true);
    bar->addWidget(metronome);
    connect(metronome, &QToolButton::toggled, this, [this](bool on) {
        render::AudioEngine::instance().setMetronomeEnabled(on);
        setStatusNotice(on ? QStringLiteral("Metronome enabled") : QStringLiteral("Metronome disabled"), 1.5);
    });

    for (int i = 0; i < 4; ++i) {
        auto* dot = new QLabel(this);
        dot->setFixedSize(8, 8);
        ui::applyStoredStyle(dot, QStringLiteral("background:#353538;border-radius:4px;"));
        beatDots_[i] = dot;
        bar->addWidget(dot);
    }

    bar->addSeparator();
    bar->addWidget(new QLabel(QStringLiteral(" Quantise "), this));
    quantiseBox_ = new QComboBox(this);
    quantiseBox_->addItems({QStringLiteral("Off"), QStringLiteral("Beat"), QStringLiteral("Bar")});
    quantiseBox_->setCurrentIndex(static_cast<int>(comp_.launch_quantise));
    quantiseBox_->setToolTip(QStringLiteral("Launch quantise: when triggered clips/columns start"));
    connect(quantiseBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.launch_quantise = static_cast<core::LaunchQuantise>(index);
    });
    bar->addWidget(quantiseBox_);

    bar->addWidget(new QLabel(QStringLiteral(" Layer "), this));
    addLayerBox_ = new QComboBox(this);
    for (size_t i = 0; i < comp_.layers.size(); ++i)
        addLayerBox_->addItem(QStringLiteral("Layer %1").arg(i + 1));
    addLayerBox_->setToolTip(QStringLiteral("Layer that Add Media puts clips on"));
    bar->addWidget(addLayerBox_);

    auto* addLayerBtn = new QPushButton(QStringLiteral("+"), this);
    addLayerBtn->setFixedWidth(24);
    addLayerBtn->setToolTip(QStringLiteral("Add a new layer (Ctrl+Shift+N)"));
    connect(addLayerBtn, &QPushButton::clicked, this, [this] { addLayer(-1); });
    bar->addWidget(addLayerBtn);

    auto* add = new QPushButton(QStringLiteral("Add Media..."), this);
    add->setToolTip(QStringLiteral("Add media files as clips to the selected Layer"));
    connect(add, &QPushButton::clicked, this, &MainWindow::addVideosDialog);
    bar->addWidget(add);

    auto* spacer = new QWidget(this);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);

    auto* undoButton = makeTransportButton(QStringLiteral("\u21b6"), QStringLiteral("Undo"));
    auto* redoButton = makeTransportButton(QStringLiteral("\u21b7"), QStringLiteral("Redo"));
    headerUndoButton_ = undoButton;
    headerRedoButton_ = redoButton;
    undoButton->setEnabled(false);
    redoButton->setEnabled(false);
    bar->addWidget(undoButton);
    bar->addWidget(redoButton);
    connect(undoButton, &QToolButton::clicked, this, &MainWindow::undo);
    connect(redoButton, &QToolButton::clicked, this, &MainWindow::redo);
    auto* fftLabel = new QLabel(QStringLiteral("FFT\nGAIN"), this);
    fftLabel->setAlignment(Qt::AlignCenter);
    ui::applyStoredStyle(fftLabel, QStringLiteral("color:#C8C8CE;font-size:9px;font-weight:600;"));
    bar->addWidget(fftLabel);
    auto* fftGain = new QSlider(Qt::Horizontal, this);
    fftGain->setRange(0, 200);
    fftGain->setValue(100);
    fftGain->setFixedSize(78, 20);
    fftGain->setToolTip(QStringLiteral("FFT modulation gain"));
    bar->addWidget(fftGain);
    connect(fftGain, &QSlider::valueChanged, this, [this](int value) {
        render::AudioEngine::instance().setFftGain(value / 100.0f);
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.reactivity = std::clamp(value / 100.0f, 0.0f, 2.0f);
    });

    bar->addSeparator();
    auto* outputButton = new QPushButton(QStringLiteral("Output"), this);
    outputButton->setToolTip(
        QStringLiteral("Outputs: send the program to any screen in fullscreen"));
    connect(outputButton, &QPushButton::clicked, this, &MainWindow::showOutputsDialog);
    bar->addWidget(outputButton);

    auto* fullscreenButton = new QPushButton(QStringLiteral("Fullscreen"), this);
    fullscreenButton->setCheckable(true);
    fullscreenButton->setToolTip(
        QStringLiteral("Toggle a fullscreen program output on this screen (F11, Esc closes)"));
    fullscreenButton->setShortcut(QKeySequence(Qt::Key_F11));
    fullscreenHeaderButton_ = fullscreenButton;
    connect(fullscreenButton, &QPushButton::clicked, this, [this] {
        togglePrimaryFullscreen();
        if (!fullscreenHeaderButton_) return;
        QScreen* target = screen() ? screen() : QGuiApplication::primaryScreen();
        const QSignalBlocker block(fullscreenHeaderButton_);
        fullscreenHeaderButton_->setChecked(target && outputForScreen(target) != nullptr);
    });
    connect(this, &MainWindow::outputsChanged, this, [this] {
        if (!fullscreenHeaderButton_) return;
        QScreen* target = screen() ? screen() : QGuiApplication::primaryScreen();
        const QSignalBlocker block(fullscreenHeaderButton_);
        fullscreenHeaderButton_->setChecked(target && outputForScreen(target) != nullptr);
    });
    bar->addWidget(fullscreenButton);

    auto* settingsButton = new QPushButton(QStringLiteral("Settings"), this);
    settingsButton->setToolTip(
        QStringLiteral("Audio, MIDI, content and plugin preferences (Ctrl+,)"));
    settingsButton->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
    connect(settingsButton, &QPushButton::clicked, this, &MainWindow::openPreferences);
    bar->addWidget(settingsButton);

    // --- central: grid + deck bar (deck tabs sit below the clips, like Arena) ---
    auto* central = new QWidget(this);
    auto* centralLayout = new QVBoxLayout(central);
    centralLayout_ = centralLayout;
    centralLayout->setContentsMargins(6, 6, 6, 0);
    centralLayout->setSpacing(6);

    auto* deckBar = new QHBoxLayout();
    deckTabsHost_ = new QWidget(central);
    deckTabsLayout_ = new QHBoxLayout(deckTabsHost_);
    deckTabsLayout_->setContentsMargins(0, 0, 0, 0);
    deckTabsLayout_->setSpacing(4);
    deckBar->addWidget(deckTabsHost_);
    auto* addDeck = new QPushButton(QStringLiteral("+"), central);
    addDeck->setToolTip(QStringLiteral("Add a new Deck (right-click a Deck tab to Rename / Duplicate / Delete)"));
    addDeck->setFixedWidth(28);
    connect(addDeck, &QPushButton::clicked, this, [this] { addNewDeck(false); });
    deckBar->addWidget(addDeck);
    rebuildDeckBar();
    deckBar->addStretch();
    auto* addLayerBottomBtn = new QPushButton(QStringLiteral("+ Layer"), central);
    addLayerBottomBtn->setToolTip(QStringLiteral("Add a new layer (Ctrl+Shift+N)"));
    connect(addLayerBottomBtn, &QPushButton::clicked, this, [this] { addLayer(-1); });
    deckBar->addWidget(addLayerBottomBtn);
    auto* addColumnBottomBtn = new QPushButton(QStringLiteral("+ Column"), central);
    addColumnBottomBtn->setToolTip(QStringLiteral("Add a new column (Ctrl+Shift+M)"));
    connect(addColumnBottomBtn, &QPushButton::clicked, this, [this] { addColumn(-1); });
    deckBar->addWidget(addColumnBottomBtn);

    gridHost_ = new QWidget(central);
    centralLayout->addWidget(gridHost_, 0);
    centralLayout->addLayout(deckBar);
    // Bottom stretch: when the Layer Control dock is resized taller than its content, the
    // extra space lands below the deck bar instead of forcing a hard cap that fights the
    // user's resize. The deck bar keeps hugging the last row of clips.
    centralLayout->addStretch(1);

    // The mixer itself (deck bar, layer strips, cells, column headers) is a dock too, so
    // the whole layer-control surface can be moved, floated or tabbed with the monitors.
    // With no fixed central widget the dock areas share the full window.
    mixerDock_ = new QDockWidget(QStringLiteral("Layer Control"), this);
    mixerDock_->setObjectName(QStringLiteral("mixerDock"));
    mixerDock_->setFeatures(QDockWidget::DockWidgetMovable |
                            QDockWidget::DockWidgetFloatable |
                            QDockWidget::DockWidgetClosable);
    mixerDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
    mixerDock_->setWidget(central);
    styleDockTitle(mixerDock_);
    addDockWidget(Qt::LeftDockWidgetArea, mixerDock_);

    // Every inspector/browser tab is a dock, so panels can be reordered, tabbed together,
    // floated, or moved to any edge. The splitter between dock areas is the drag handle.
    setDockNestingEnabled(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks |
                   QMainWindow::AllowTabbedDocks);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    // Panel headers follow Resolume's tab strip: 26 px tall, quiet dark bar, centred label.
    ui::applyStoredStyle(this, QStringLiteral(
        "QTabBar{background:%1;}"
        "QTabBar::tab{background:%1;color:#A8A8A8;padding:5px 10px;border:none;"
        "border-right:1px solid %2;font-size:%3px;font-weight:600;min-height:16px;"
        "min-width:96px;}"
        "QTabBar::tab:selected{background:%4;color:#E8E8E8;}"
        "QTabBar::tab:hover{background:#202020;color:#D8D8D8;}")
                      .arg(QLatin1String(resolume::kPanelHeader))
                      .arg(QLatin1String(resolume::kBorder))
                      .arg(resolume::kFontHeader)
                      .arg(QLatin1String(resolume::kPanelHeaderSelected)));

    // --- right monitors: preview and composition are separate panels ---
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    auto makeMonitorDock = [this](const QString& title, const QString& objectName) {
        auto* dock = new QDockWidget(title, this);
        dock->setObjectName(objectName);
        dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                          QDockWidget::DockWidgetClosable);
        dock->setAllowedAreas(Qt::AllDockWidgetAreas);
        styleDockTitle(dock);
        return dock;
    };
    previewDock_ =
        makeMonitorDock(QStringLiteral("Preview Monitor"), QStringLiteral("previewDock"));
    programDock_ =
        makeMonitorDock(QStringLiteral("Composition Monitor"), QStringLiteral("programDock"));

    auto* previewPage = new QWidget(previewDock_);
    auto* previewLayout = new QVBoxLayout(previewPage);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(0);
    auto* programPage = new QWidget(programDock_);
    auto* programLayout = new QVBoxLayout(programPage);
    programLayout->setContentsMargins(0, 0, 0, 0);
    programLayout->setSpacing(0);

    // Legacy Live/Studio controls stay available from the View menu, not the default layout.
    liveButton_ = new QPushButton(QStringLiteral("Live"), previewPage);
    liveButton_->setCheckable(true);
    studioButton_ = new QPushButton(QStringLiteral("Studio"), previewPage);
    studioButton_->setCheckable(true);
    // Live and Studio are independent: both can be on, which is live editing (preview shows
    // the selection, program keeps following the live composition).
    liveButton_->setChecked(true);
    connect(liveButton_, &QPushButton::toggled, this, [this](bool on) { setLiveMode(on); });
    connect(studioButton_, &QPushButton::toggled, this, [this](bool on) { setStudioMode(on); });

    // Preview monitor: the dock title is the panel header, so the body starts with the
    // image. Apply Transform lives in the footer next to Live/Studio.
    applyTransformButton_ = new QPushButton(QStringLiteral("Apply Transform"), previewPage);
    applyTransformButton_->setFixedSize(112, 18);
    applyTransformButton_->setToolTip(
        QStringLiteral("Take the current transform into the program (Studio)"));
    ui::applyStoredStyle(applyTransformButton_, QStringLiteral(
        "QPushButton{background:#202020;border:1px solid #3A3B3F;border-radius:2px;"
        "color:#C8C8C8;font-size:10px;}"
        "QPushButton:hover{border-color:#80FFD2;color:#FFFFFF;}"
        "QPushButton:disabled{color:#6E6E73;border-color:#28282B;}"));
    applyTransformButton_->setEnabled(false);
    connect(applyTransformButton_, &QPushButton::clicked, this, [this] {
        if (liveMode_) return;
        render::takeProgram(mix_);
        setStatusNotice(QStringLiteral("Transform applied to program"), 2.0);
    });
    previewFrame_ = new QFrame(previewPage);
    previewFrame_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    ui::applyStoredStyle(previewFrame_, QStringLiteral("QFrame{background:#151514;border:none;}"));
    auto* previewFrameLayout = new QVBoxLayout(previewFrame_);
    previewFrameLayout->setContentsMargins(0, 0, 0, 0);
    previewFrameLayout->setSpacing(0);
    clipPreview_ = new PreviewDisplay(previewFrame_);
    clipPreview_->setMinimumHeight(120);
    clipPreview_->setBackgroundColor(0xFF151514u);
    previewFrameLayout->addWidget(clipPreview_);
    previewLayout->addWidget(previewFrame_, 1);

    auto* previewFooter = new QWidget(previewPage);
    previewFooter->setFixedHeight(metrics::kMonitorFooterHeight);
    ui::applyStoredStyle(previewFooter, QStringLiteral("background:#2A2A2A;"));
    auto* previewFooterLayout = new QHBoxLayout(previewFooter);
    previewFooterLayout->setContentsMargins(8, 0, 6, 0);
    previewFooterLayout->setSpacing(4);
    previewInfo_ = new QLabel(QStringLiteral("PREVIEW - Composition"), previewFooter);
    ui::applyStoredStyle(previewInfo_, 
        QStringLiteral("color:#C8C8C8;font-size:12px;background:transparent;"));
    previewFooterLayout->addWidget(previewInfo_, 1);
    for (QPushButton* button : {liveButton_, studioButton_}) {
        button->setFixedHeight(18);
        ui::applyStoredStyle(button, QStringLiteral(
            "QPushButton{background:transparent;border:1px solid #3A3B3F;border-radius:2px;"
            "color:#C8C8C8;font-size:10px;padding:0 6px;}"
            "QPushButton:checked{border-color:#80FFD2;color:#80FFD2;}"));
    }
    studioButton_->setFixedWidth(48);
    liveButton_->setFixedWidth(38);
    previewFooterLayout->addWidget(applyTransformButton_);
    previewFooterLayout->addWidget(liveButton_);
    previewFooterLayout->addWidget(studioButton_);
    // Fit / Fill / 1:1 / Stretch belongs to the previewed clip's resize mode, not to how the
    // monitor presents its canvas.
    previewFitButton_ = new QPushButton(QStringLiteral("Fit"), previewFooter);
    previewFitButton_->setFixedSize(48, 18);
    previewFitButton_->setToolTip(QStringLiteral("Resize mode of the previewed clip"));
    ui::applyStoredStyle(previewFitButton_, QStringLiteral(
        "QPushButton{background:transparent;border:1px solid #3A3B3F;border-radius:2px;"
        "color:#C8C8C8;font-size:10px;}QPushButton:hover{border-color:#80FFD2;}"));
    connect(previewFitButton_, &QPushButton::clicked, this, [this] {
        core::FitMode next = core::FitMode::Fit;
        switch (previewClipFit()) {
            case core::FitMode::Fit: next = core::FitMode::Fill; break;
            case core::FitMode::Fill: next = core::FitMode::OneToOne; break;
            case core::FitMode::OneToOne: next = core::FitMode::Stretch; break;
            default: next = core::FitMode::Fit; break;
        }
        setPreviewClipFit(next);
    });
    previewFooterLayout->addWidget(previewFitButton_);
    previewLayout->addWidget(previewFooter);

    // Composition (output) monitor: the dock title is the panel header.
    programFrame_ = new QFrame(programPage);
    programFrame_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    ui::applyStoredStyle(programFrame_, QStringLiteral("QFrame{background:#151514;border:none;}"));
    auto* programFrameLayout = new QVBoxLayout(programFrame_);
    programFrameLayout->setContentsMargins(0, 0, 0, 0);
    programFrameLayout->setSpacing(0);
    preview_ = new PreviewDisplay(programFrame_);
    preview_->setMinimumHeight(120);
    preview_->setBackgroundColor(0xFF151514u);
    programFrameLayout->addWidget(preview_);
    programLayout->addWidget(programFrame_, 1);

    auto* outputFooter = new QWidget(programPage);
    outputFooter->setFixedHeight(metrics::kMonitorFooterHeight);
    ui::applyStoredStyle(outputFooter, QStringLiteral("background:#2A2A2A;"));
    auto* outputFooterLayout = new QHBoxLayout(outputFooter);
    outputFooterLayout->setContentsMargins(8, 0, 6, 0);
    outputFooterLayout->setSpacing(4);
    outputRes_ = new QLabel(QStringLiteral("COMPOSITION 1920x1080"), outputFooter);
    ui::applyStoredStyle(outputRes_, 
        QStringLiteral("color:#C8C8C8;font-size:12px;background:transparent;"));
    outputFooterLayout->addWidget(outputRes_, 1);
    monitorFps_ = new QLabel(QStringLiteral("- fps"), outputFooter);
    ui::applyStoredStyle(monitorFps_, 
        QStringLiteral("color:#C8C8C8;font-size:11px;background:transparent;"));
    outputFooterLayout->addWidget(monitorFps_);
    programLayout->addWidget(outputFooter);

    auto* takeAction = new QAction(this);
    takeAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Return")));
    addAction(takeAction);
    connect(takeAction, &QAction::triggered, this, [this] {
        if (liveMode_) return;
        render::takeProgram(mix_);
        setStatusNotice(QStringLiteral("Taken to program"), 2.0);
    });

    previewDock_->setWidget(previewPage);
    programDock_->setWidget(programPage);
    addDockWidget(Qt::RightDockWidgetArea, previewDock_);
    addDockWidget(Qt::RightDockWidgetArea, programDock_);
    splitDockWidget(previewDock_, programDock_, Qt::Vertical);


    // --- inspector and browser panels ---
    // Each tab is its own dock; the default arrangement below tabifies them like the old
    // QTabWidget layout, but any panel can now be dragged out on its own.

    // --- Composition tab: the project canvas ---
    auto* compPage = new QWidget(this);
    auto* compLayout = new QVBoxLayout(compPage);
    compLayout->setContentsMargins(6, 6, 6, 6);
    compLayout->setSpacing(6);

    // --- Dashboard (8 Global Macro Links 1..8) â€” rotary knobs, top of the Composition panel ---
    auto* dashSection = new InspectorSection(QStringLiteral("Dashboard (Links 1â€“8)"), compPage);
    compLayout->addWidget(dashSection);
    QVBoxLayout* dashBody = dashSection->body();
    auto* dashRow = new QHBoxLayout();
    dashRow->setSpacing(4);
    for (int d = 0; d < 8; ++d) {
        auto* knob = new RotaryKnob(compPage);
        knob->setRange(0, 1000);
        knob->setTitle(QStringLiteral("Link %1").arg(d + 1));
        knob->setToolTip(QStringLiteral(
            "Global Dashboard Link %1 (0..100%%) â€” bind any slider via Gear â†’ Dashboard "
            "Â· drag up/down, Shift = fine, double-click = reset")
                             .arg(d + 1));
        knob->setValue(std::clamp(
            static_cast<int>(std::lround(comp_.dashboard[static_cast<size_t>(d)] * 1000.0f)), 0,
            1000));
        dashboardSliders_[static_cast<size_t>(d)] = knob;
        connect(knob, &RotaryKnob::valueChanged, this, [this, d](int v) {
            const float norm = std::clamp(v / 1000.0f, 0.0f, 1.0f);
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.dashboard[static_cast<size_t>(d)] = norm;
        });
        dashRow->addWidget(knob, 1);
    }
    dashBody->addLayout(dashRow);

    // Collapsible green sections, like Resolume's inspector groups.
    auto* canvasSection = new InspectorSection(QStringLiteral("Composition"), compPage);
    compLayout->addWidget(canvasSection);
    QVBoxLayout* canvasBody = canvasSection->body();

    auto* presetRow = new QHBoxLayout();
    auto* presetLabel = new QLabel(QStringLiteral("Preset"), compPage);
    presetLabel->setFixedWidth(76);
    ui::applyStoredStyle(presetLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
    canvasPreset_ = new QComboBox(compPage);
    canvasPreset_->addItem(QStringLiteral("16:9   1920x1080"), QSize(1920, 1080));
    canvasPreset_->addItem(QStringLiteral("16:9   1280x720"), QSize(1280, 720));
    canvasPreset_->addItem(QStringLiteral("9:16   1080x1920"), QSize(1080, 1920));
    canvasPreset_->addItem(QStringLiteral("4:3    1440x1080"), QSize(1440, 1080));
    canvasPreset_->addItem(QStringLiteral("1:1    1080x1080"), QSize(1080, 1080));
    canvasPreset_->addItem(QStringLiteral("21:9   2560x1080"), QSize(2560, 1080));
    canvasPreset_->addItem(QStringLiteral("Custom"), QVariant());
    presetRow->addWidget(presetLabel);
    presetRow->addWidget(canvasPreset_, 1);
    canvasBody->addLayout(presetRow);

    auto* sizeRow = new QHBoxLayout();
    auto* sizeLabel = new QLabel(QStringLiteral("Size"), compPage);
    sizeLabel->setFixedWidth(76);
    ui::applyStoredStyle(sizeLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
    canvasWidth_ = new QSpinBox(compPage);
    canvasWidth_->setRange(16, 7680);
    canvasWidth_->setValue(static_cast<int>(comp_.width));
    canvasWidth_->setSuffix(QStringLiteral(" px"));
    canvasHeight_ = new QSpinBox(compPage);
    canvasHeight_->setRange(16, 4320);
    canvasHeight_->setValue(static_cast<int>(comp_.height));
    canvasHeight_->setSuffix(QStringLiteral(" px"));
    sizeRow->addWidget(sizeLabel);
    sizeRow->addWidget(canvasWidth_, 1);
    sizeRow->addWidget(new QLabel(QStringLiteral("x"), compPage));
    sizeRow->addWidget(canvasHeight_, 1);
    canvasBody->addLayout(sizeRow);

    auto* masterOutputRow = new QHBoxLayout();
    auto* masterOutputLabel = new QLabel(QStringLiteral("Master Output"), compPage);
    masterOutputLabel->setFixedWidth(76);
    ui::applyStoredStyle(masterOutputLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
    masterOutputCombo_ = new QComboBox(compPage);
    const auto asioMasterChannels = render::AudioEngine::instance().asioOutputChannels();
    std::vector<int> masterPhysicalChannels;
    for (const auto& channel : asioMasterChannels) masterPhysicalChannels.push_back(channel.index);
    if (masterPhysicalChannels.empty())
        masterPhysicalChannels = Preferences::instance().audio.asioOutputChannels;
    std::sort(masterPhysicalChannels.begin(), masterPhysicalChannels.end());
    masterPhysicalChannels.erase(
        std::unique(masterPhysicalChannels.begin(), masterPhysicalChannels.end()),
        masterPhysicalChannels.end());
    for (size_t i = 0; i + 1 < masterPhysicalChannels.size(); i += 2) {
        const int first = masterPhysicalChannels[i];
        const int second = masterPhysicalChannels[i + 1];
        masterOutputCombo_->addItem(QStringLiteral("ASIO Output %1/%2")
                                         .arg(first + 1)
                                         .arg(second + 1),
                                     first / 2);
    }
    if (masterOutputCombo_->count() == 0) {
        masterOutputCombo_->addItem(QStringLiteral("Select ASIO outputs in Preferences"), -1);
        masterOutputCombo_->setToolTip(
            QStringLiteral("Choose ASIO output channels in Preferences â†’ Audio â†’ Output Configuration"));
        masterOutputCombo_->setEnabled(false);
    } else {
        const int savedPair = comp_.master_output_pair;
        const int savedIndex = masterOutputCombo_->findData(savedPair);
        masterOutputCombo_->setCurrentIndex(savedIndex >= 0 ? savedIndex : 0);
    }
    masterOutputRow->addWidget(masterOutputLabel);
    masterOutputRow->addWidget(masterOutputCombo_, 1);
    canvasBody->addLayout(masterOutputRow);
    connect(masterOutputCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) {
                if (!masterOutputCombo_ || index < 0) return;
                const int pair = masterOutputCombo_->itemData(index).toInt();
                if (pair < 0) return;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    comp_.master_output_pair = pair;
                }
                render::AudioEngine::instance().setMasterOutputPair(pair);
                setStatusNotice(QStringLiteral("Composition Master output: ASIO %1/%2")
                                    .arg(pair * 2 + 1)
                                    .arg(pair * 2 + 2),
                                3.0);
            });

    auto* compFxSection = new InspectorSection(QStringLiteral("Effects"), compPage);
    compLayout->addWidget(compFxSection);
    compEffectsBody_ = compFxSection->body();
    rebuildCompositionEffects();

    auto* canvasNote = new QLabel(
        QStringLiteral("Kanvas adalah frame output. Monitor hanya menampilkannya (Fit/Fill); "
                       "me-resize monitor tidak mengubah komposisi. Resize W/H pada clip "
                       "diskalakan saat ukuran kanvas berubah."),
        compPage);
    canvasNote->setWordWrap(true);
    ui::applyStoredStyle(canvasNote, QStringLiteral("color:#6E6E73;font-size:10px;"));
    canvasBody->addWidget(canvasNote);

    // Audio buses: layers route to a bus (Ableton-style track -> bus -> master). Master is
    // implicit; only the custom buses live here.
    auto* busSection = new InspectorSection(QStringLiteral("Audio Buses"), compPage);
    compLayout->addWidget(busSection);
    QVBoxLayout* busBody = busSection->body();

    auto* busRow = new QHBoxLayout();
    busList_ = new QListWidget(compPage);
    busList_->setFixedHeight(54);
    busRow->addWidget(busList_, 1);
    auto* busButtons = new QVBoxLayout();
    auto* busAdd = new QPushButton(QStringLiteral("Add"), compPage);
    busAdd->setFixedWidth(58);
    busRemoveButton_ = new QPushButton(QStringLiteral("Remove"), compPage);
    busRemoveButton_->setFixedWidth(58);
    busButtons->addWidget(busAdd);
    busButtons->addWidget(busRemoveButton_);
    busButtons->addStretch();
    busRow->addLayout(busButtons);
    busBody->addLayout(busRow);

    auto* busGrid = new QGridLayout();
    busGrid->setHorizontalSpacing(8);
    busGrid->setVerticalSpacing(3);
    const QString smallStyle = QStringLiteral("color:#8E8E93;font-size:10px;");
    busNameEdit_ = new QLineEdit(compPage);
    busNameEdit_->setPlaceholderText(QStringLiteral("Bus name"));
    busGrid->addWidget(busNameEdit_, 0, 0, 1, 3);

    auto* busVolumeText = new QLabel(QStringLiteral("Vol"), compPage);
    busVolumeText->setFixedWidth(30);
    ui::applyStoredStyle(busVolumeText, smallStyle);
    busVolumeSlider_ = new FlatSlider(Qt::Horizontal, compPage);
    busVolumeSlider_->setRange(0, 100);
    busVolumeSlider_->setValue(100);
    busGrid->addWidget(busVolumeText, 1, 0);
    busGrid->addWidget(busVolumeSlider_, 1, 1, 1, 2);

    auto* busPanText = new QLabel(QStringLiteral("Pan"), compPage);
    busPanText->setFixedWidth(30);
    ui::applyStoredStyle(busPanText, smallStyle);
    busPanSlider_ = new FlatSlider(Qt::Horizontal, compPage);
    busPanSlider_->setRange(-100, 100);
    busPanLabel_ = new QLabel(QStringLiteral("C"), compPage);
    busPanLabel_->setFixedWidth(34);
    busPanLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui::applyStoredStyle(busPanLabel_, smallStyle);
    busGrid->addWidget(busPanText, 2, 0);
    busGrid->addWidget(busPanSlider_, 2, 1);
    busGrid->addWidget(busPanLabel_, 2, 2);

    busMuteCheck_ = new QCheckBox(QStringLiteral("Mute bus"), compPage);
    ui::applyStoredStyle(busMuteCheck_, smallStyle);
    busGrid->addWidget(busMuteCheck_, 3, 1, 1, 2);
    busBody->addLayout(busGrid);

    // Composition Master Audio FX chain â€” same controls as Layer Audio FX, but processes the
    // summed master output before the physical Master Output.
    auto* compAudioFxSection = new InspectorSection(QStringLiteral("Audio FX"), compPage);
    compLayout->addWidget(compAudioFxSection);
    QVBoxLayout* compAudioFxBody = compAudioFxSection->body();

    auto* compAfxRow = new QHBoxLayout();
    compAfxRow->setSpacing(4);
    compAudioFxCombo_ = new QComboBox(compPage);
    compAudioFxCombo_->addItem(QStringLiteral("None"), QStringLiteral("none"));
    compAudioFxCombo_->addItem(QStringLiteral("Freeverb Hall"), QStringLiteral("reverb"));
    compAudioFxCombo_->addItem(QStringLiteral("Multitap Ping-Pong Delay"), QStringLiteral("multitap_delay"));
    compAudioFxCombo_->addItem(QStringLiteral("Sidechain Pumper"), QStringLiteral("pumper"));
    compAudioFxCombo_->addItem(QStringLiteral("Beat Stutter"), QStringLiteral("stutter"));
    compAudioFxCombo_->addItem(QStringLiteral("Live Granulator"), QStringLiteral("granulator"));
    compAudioFxCombo_->addItem(QStringLiteral("Transient Shaper"), QStringLiteral("transient_shaper"));
    compAudioFxCombo_->addItem(QStringLiteral("Browse VST Audio FXâ€¦"), QStringLiteral("browse_vst_fx"));
    compAudioFxCombo_->setVisible(false);
    compAudioFxAddBtn_ = new QPushButton(QStringLiteral("Add effectâ€¦"), compPage);
    compAudioFxAddBtn_->setFixedHeight(20);
    ui::applyStoredStyle(compAudioFxAddBtn_, QStringLiteral(
        "QPushButton{background:#1E1E1E;border:1px solid #3A3B3F;color:#C8C8C8;"
        "font-size:10px;padding:0 8px;}QPushButton:hover{background:#292929;color:#E8FFF8;}"));
    compAudioFxVstBtn_ = new QPushButton(QStringLiteral("VSTâ€¦"), compPage);
    compAudioFxVstBtn_->setFixedWidth(44);
    compAudioFxVstBtn_->setToolTip(QStringLiteral("Browse .vst3 or .dll Audio FX plugin"));
    compAudioFxGuiBtn_ = new QPushButton(QStringLiteral("GUI"), compPage);
    compAudioFxGuiBtn_->setFixedWidth(38);
    compAudioFxGuiBtn_->setToolTip(QStringLiteral("Open the selected VST Audio FX editor"));
    compAudioFxGuiBtn_->setEnabled(false);
    compAfxRow->addWidget(compAudioFxAddBtn_, 1);
    compAfxRow->addWidget(compAudioFxVstBtn_);
    compAfxRow->addWidget(compAudioFxGuiBtn_);
    compAudioFxBody->addLayout(compAfxRow);

    compAudioFxList_ = new QListWidget(compPage);
    compAudioFxList_->setMaximumHeight(74);
    compAudioFxBody->addWidget(compAudioFxList_);
    auto* compAfxButtons = new QHBoxLayout();
    compAudioFxRemoveBtn_ = new QPushButton(QStringLiteral("Remove"), compPage);
    compAudioFxMoveUpBtn_ = new QPushButton(QStringLiteral("Up"), compPage);
    compAudioFxMoveDownBtn_ = new QPushButton(QStringLiteral("Down"), compPage);
    compAudioFxBypassBtn_ = new QPushButton(QStringLiteral("Bypass"), compPage);
    for (auto* button : {compAudioFxRemoveBtn_, compAudioFxMoveUpBtn_,
                         compAudioFxMoveDownBtn_, compAudioFxBypassBtn_})
        button->setFixedHeight(18);
    compAfxButtons->addWidget(compAudioFxRemoveBtn_);
    compAfxButtons->addWidget(compAudioFxMoveUpBtn_);
    compAfxButtons->addWidget(compAudioFxMoveDownBtn_);
    compAfxButtons->addWidget(compAudioFxBypassBtn_);
    compAudioFxBody->addLayout(compAfxButtons);

    auto* compAfxNote = new QLabel(
        QStringLiteral("Memproses output master (gabungan semua layer dan bus) sebelum "
                       "keluar ke Master Output."),
        compPage);
    compAfxNote->setWordWrap(true);
    ui::applyStoredStyle(compAfxNote, smallStyle);
    compAudioFxBody->addWidget(compAfxNote);

    auto* compAfxAddMenu = new QMenu(compAudioFxAddBtn_);
    for (int i = 1; i < compAudioFxCombo_->count(); ++i) {
        QAction* action = compAfxAddMenu->addAction(compAudioFxCombo_->itemText(i));
        const int itemIndex = i;
        connect(action, &QAction::triggered, this, [this, itemIndex] {
            compAudioFxCombo_->setCurrentIndex(itemIndex);
            compAudioFxCombo_->activated(itemIndex);
        });
    }
    compAudioFxAddBtn_->setMenu(compAfxAddMenu);

    // RONA-as-master Resolume Link: OSC UDP trigger/clear/BPM + optional REST topology read.
    auto* resSection = new InspectorSection(QStringLiteral("Resolume Link (Master)"), compPage);
    compLayout->addWidget(resSection);
    QVBoxLayout* resBody = resSection->body();
    const auto& resPrefs = Preferences::instance().resolume;

    auto* resEnableRow = new QHBoxLayout();
    resEnableRow->setSpacing(6);
    resolumeEnableCheck_ = new QCheckBox(QStringLiteral("Link RONA â†’ Resolume"), compPage);
    resolumeEnableCheck_->setChecked(resPrefs.enabled);
    resolumeEnableCheck_->setToolTip(QStringLiteral(
        "RONA menjadi master: trigger clip/column, clear layer, dan BPM dikirim ke Resolume "
        "lewat OSC UDP. Bisa satu mesin (127.0.0.1) atau mesin lain (IP LAN)."));
    resolumeRefreshBtn_ = new QPushButton(QStringLiteral("Refresh Grid"), compPage);
    resolumeRefreshBtn_->setFixedHeight(20);
    resolumeRefreshBtn_->setToolTip(
        QStringLiteral("Baca ulang jumlah layer/column Resolume lewat Web API"));
    resEnableRow->addWidget(resolumeEnableCheck_, 1);
    resEnableRow->addWidget(resolumeRefreshBtn_);
    resBody->addLayout(resEnableRow);

    auto* resHostRow = new QHBoxLayout();
    resHostRow->setSpacing(4);
    auto* resHostLabel = new QLabel(QStringLiteral("Host"), compPage);
    ui::applyStoredStyle(resHostLabel, smallStyle);
    resolumeHostEdit_ = new QLineEdit(compPage);
    resolumeHostEdit_->setText(QString::fromStdString(
        resPrefs.host.empty() ? std::string("127.0.0.1") : resPrefs.host));
    resolumeHostEdit_->setPlaceholderText(QStringLiteral("127.0.0.1 or LAN IP"));
    resolumeHostEdit_->setToolTip(QStringLiteral(
        "127.0.0.1 = Resolume di mesin yang sama; isi IP LAN untuk mesin berbeda"));
    auto* resOscLabel = new QLabel(QStringLiteral("OSC"), compPage);
    ui::applyStoredStyle(resOscLabel, smallStyle);
    resolumeOscPortSpin_ = new QSpinBox(compPage);
    resolumeOscPortSpin_->setRange(1, 65535);
    resolumeOscPortSpin_->setValue(std::clamp(resPrefs.oscPort, 1, 65535));
    resolumeOscPortSpin_->setFixedWidth(84);
    resolumeOscPortSpin_->setToolTip(QStringLiteral("Port OSC input Resolume (default 7000)"));
    auto* resWebLabel = new QLabel(QStringLiteral("Web"), compPage);
    ui::applyStoredStyle(resWebLabel, smallStyle);
    resolumeWebPortSpin_ = new QSpinBox(compPage);
    resolumeWebPortSpin_->setRange(1, 65535);
    resolumeWebPortSpin_->setValue(std::clamp(resPrefs.webPort, 1, 65535));
    resolumeWebPortSpin_->setFixedWidth(84);
    resolumeWebPortSpin_->setToolTip(QStringLiteral(
        "Port Web API Resolume untuk membaca grid (default 8080; opsional)"));
    resHostRow->addWidget(resHostLabel);
    resHostRow->addWidget(resolumeHostEdit_, 1);
    resHostRow->addWidget(resOscLabel);
    resHostRow->addWidget(resolumeOscPortSpin_);
    resHostRow->addWidget(resWebLabel);
    resHostRow->addWidget(resolumeWebPortSpin_);
    resBody->addLayout(resHostRow);

    auto* resGridRow = new QHBoxLayout();
    resGridRow->setSpacing(4);
    auto* resGridLabel = new QLabel(QStringLiteral("Fallback grid"), compPage);
    ui::applyStoredStyle(resGridLabel, smallStyle);
    resolumeLayersSpin_ = new QSpinBox(compPage);
    resolumeLayersSpin_->setRange(1, 512);
    resolumeLayersSpin_->setValue(std::clamp(resPrefs.fallbackLayers, 1, 512));
    resolumeLayersSpin_->setFixedWidth(76);
    resolumeLayersSpin_->setToolTip(QStringLiteral(
        "Fixed-max grid Resolume jika Web API tidak tersedia"));
    auto* resGridX = new QLabel(QStringLiteral("x"), compPage);
    ui::applyStoredStyle(resGridX, smallStyle);
    resolumeColumnsSpin_ = new QSpinBox(compPage);
    resolumeColumnsSpin_->setRange(1, 1024);
    resolumeColumnsSpin_->setValue(std::clamp(resPrefs.fallbackColumns, 1, 1024));
    resolumeColumnsSpin_->setFixedWidth(84);
    resGridRow->addWidget(resGridLabel);
    resGridRow->addWidget(resolumeLayersSpin_);
    resGridRow->addWidget(resGridX);
    resGridRow->addWidget(resolumeColumnsSpin_);
    resGridRow->addStretch(1);
    resBody->addLayout(resGridRow);

    auto* resOptsRow = new QHBoxLayout();
    resOptsRow->setSpacing(8);
    resolumeTriggersCheck_ = new QCheckBox(QStringLiteral("Triggers"), compPage);
    resolumeTriggersCheck_->setChecked(resPrefs.linkTriggers);
    resolumeTriggersCheck_->setToolTip(
        QStringLiteral("Kirim trigger/clear clip per layer mengikuti RONA"));
    resolumeBpmCheck_ = new QCheckBox(QStringLiteral("BPM"), compPage);
    resolumeBpmCheck_->setChecked(resPrefs.linkBpm);
    resolumeBpmCheck_->setToolTip(QStringLiteral("Kirim BPM RONA ke /composition/tempo"));
    resolumeClearCheck_ = new QCheckBox(QStringLiteral("Clear Unused"), compPage);
    resolumeClearCheck_->setChecked(resPrefs.clearUnused);
    resolumeClearCheck_->setToolTip(QStringLiteral(
        "Layer Resolume di luar jumlah layer RONA di-clear"));
    resolumeTakeoverCheck_ = new QCheckBox(QStringLiteral("Take Over"), compPage);
    resolumeTakeoverCheck_->setChecked(resPrefs.takeOverOnConnect);
    resolumeTakeoverCheck_->setToolTip(QStringLiteral(
        "Saat connect, clear semua layer Resolume lalu mirror clip aktif RONA"));
    resOptsRow->addWidget(resolumeTriggersCheck_);
    resOptsRow->addWidget(resolumeBpmCheck_);
    resOptsRow->addWidget(resolumeClearCheck_);
    resOptsRow->addWidget(resolumeTakeoverCheck_);
    resOptsRow->addStretch(1);
    resBody->addLayout(resOptsRow);

    resolumeStatusLabel_ = new QLabel(QStringLiteral("Resolume Link: Off"), compPage);
    resolumeStatusLabel_->setWordWrap(true);
    ui::applyStoredStyle(resolumeStatusLabel_, QStringLiteral("color:#8E8E93;font-size:10px;"));
    resBody->addWidget(resolumeStatusLabel_);

    auto resSettingsChanged = [this] {
        if (resolumeLoadingUi_) return;
        applyResolumeUiSettings(false);
    };
    connect(resolumeEnableCheck_, &QCheckBox::toggled, this, resSettingsChanged);
    connect(resolumeHostEdit_, &QLineEdit::editingFinished, this, resSettingsChanged);
    connect(resolumeOscPortSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [resSettingsChanged](int) { resSettingsChanged(); });
    connect(resolumeWebPortSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [resSettingsChanged](int) { resSettingsChanged(); });
    connect(resolumeLayersSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [resSettingsChanged](int) { resSettingsChanged(); });
    connect(resolumeColumnsSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [resSettingsChanged](int) { resSettingsChanged(); });
    connect(resolumeTriggersCheck_, &QCheckBox::toggled, this, resSettingsChanged);
    connect(resolumeBpmCheck_, &QCheckBox::toggled, this, resSettingsChanged);
    connect(resolumeClearCheck_, &QCheckBox::toggled, this, resSettingsChanged);
    connect(resolumeTakeoverCheck_, &QCheckBox::toggled, this, resSettingsChanged);
    connect(resolumeRefreshBtn_, &QPushButton::clicked, this, [this] {
        if (!resolumeLink_) return;
        if (!resolumeLink_->enabled()) {
            setStatusNotice(QStringLiteral("Enable Resolume Link first"), 2.0);
            return;
        }
        resolumeLink_->requestTopology();
        refreshResolumeUi();
    });

    compLayout->addStretch();
    // (the Composition panel becomes a dock after all pages are built)

    auto editBus = [this](const std::function<void(core::AudioBus&)>& fn) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int row = busList_ ? busList_->currentRow() : -1;
        if (row < 0 || row >= static_cast<int>(comp_.audio_buses.size())) return;
        fn(comp_.audio_buses[row]);
    };
    connect(busAdd, &QPushButton::clicked, this, [this] {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            core::AudioBus bus;
            bus.name = QStringLiteral("Bus %1").arg(comp_.audio_buses.size() + 1).toStdString();
            comp_.audio_buses.push_back(bus);
        }
        refreshBusPanel();
        refreshLayerPanel();
        setStatusNotice(QStringLiteral("Audio bus added"), 1.5);
    });
    connect(busRemoveButton_, &QPushButton::clicked, this, [this] {
        int removed = -1;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            const int row = busList_ ? busList_->currentRow() : -1;
            if (row < 0 || row >= static_cast<int>(comp_.audio_buses.size())) return;
            comp_.audio_buses.erase(comp_.audio_buses.begin() + row);
            removed = row + 1; // 1-based route index
            for (core::Layer& layer : comp_.layers) {
                if (layer.audio_output == static_cast<size_t>(removed))
                    layer.audio_output = 0;
                else if (layer.audio_output > static_cast<size_t>(removed))
                    layer.audio_output--;
            }
        }
        refreshBusPanel();
        refreshLayerPanel();
        setStatusNotice(QStringLiteral("Audio bus removed; its layers route to Master"), 2.0);
    });
    connect(busList_, &QListWidget::currentRowChanged, this,
            [this](int) { refreshBusPanel(); });
    connect(busNameEdit_, &QLineEdit::editingFinished, this, [this, editBus] {
        const QString name = busNameEdit_->text().trimmed();
        if (name.isEmpty()) return;
        editBus([&name](core::AudioBus& bus) { bus.name = name.toStdString(); });
        refreshBusPanel();
        refreshLayerPanel();
    });
    connect(busVolumeSlider_, &QSlider::valueChanged, this, [this, editBus](int value) {
        editBus([value](core::AudioBus& bus) { bus.volume = static_cast<float>(value) / 100.0f; });
    });
    connect(busPanSlider_, &QSlider::valueChanged, this, [this, editBus](int value) {
        editBus([value](core::AudioBus& bus) { bus.pan = static_cast<float>(value) / 100.0f; });
        if (busPanLabel_)
            busPanLabel_->setText(value == 0 ? QStringLiteral("C")
                                             : QStringLiteral("%1%2")
                                                   .arg(value < 0 ? QStringLiteral("L")
                                                                  : QStringLiteral("R"))
                                                   .arg(std::abs(value)));
    });
    connect(busMuteCheck_, &QCheckBox::toggled, this, [this, editBus](bool on) {
        editBus([on](core::AudioBus& bus) { bus.mute = on; });
        refreshBusPanel();
    });

    // --- Composition Audio FX wiring ---
    auto editCompAudioFx =
        [this](const std::function<void(std::vector<core::LayerAudioFxSpec>&, int)>& fn) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (!compAudioFxList_) return;
            fn(comp_.audio_effects, compAudioFxList_->currentRow());
        };
    auto browseCompVstFx = [this]() {
        QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Load Composition VST Audio Effect"),
            QStringLiteral("C:/Program Files/Common Files/VST3"),
            QStringLiteral("VST Plugins (*.vst3 *.dll);;All files (*)"));
        if (file.isEmpty())
            file = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Select VST3 bundle"),
                QStringLiteral("C:/Program Files/Common Files/VST3"));
        if (file.isEmpty()) return;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            core::LayerAudioFxSpec fx;
            fx.kind = "vst";
            fx.plugin_path = file.toStdString();
            fx.plugin_name = QFileInfo(file).completeBaseName().toStdString();
            fx.enabled = true;
            comp_.audio_effects.push_back(fx);
        }
        commitUndo(true);
        refreshCompositionAudioFxPanel();
    };
    connect(compAudioFxCombo_, QOverload<int>::of(&QComboBox::activated), this,
            [this, browseCompVstFx](int index) {
                const QString token = compAudioFxCombo_->itemData(index).toString();
                if (token == QStringLiteral("browse_vst_fx")) {
                    browseCompVstFx();
                    return;
                }
                if (token.isEmpty() || token == QStringLiteral("none")) return;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    core::LayerAudioFxSpec fx;
                    if (token.startsWith(QStringLiteral("vst:"))) {
                        fx.kind = "vst";
                        fx.plugin_path = token.mid(4).toStdString();
                        fx.plugin_name = compAudioFxCombo_->itemText(index).toStdString();
                    } else {
                        fx.kind = token.toStdString();
                    }
                    comp_.audio_effects.push_back(fx);
                }
                commitUndo(true);
                refreshCompositionAudioFxPanel();
            });
    connect(compAudioFxRemoveBtn_, &QPushButton::clicked, this, [this, editCompAudioFx] {
        editCompAudioFx([](auto& list, int row) {
            if (row >= 0 && row < static_cast<int>(list.size()))
                list.erase(list.begin() + row);
        });
        commitUndo(true);
        refreshCompositionAudioFxPanel();
    });
    connect(compAudioFxMoveUpBtn_, &QPushButton::clicked, this, [this, editCompAudioFx] {
        editCompAudioFx([](auto& list, int row) {
            if (row > 0) std::swap(list[static_cast<size_t>(row)], list[static_cast<size_t>(row - 1)]);
        });
        commitUndo(true);
        refreshCompositionAudioFxPanel();
    });
    connect(compAudioFxMoveDownBtn_, &QPushButton::clicked, this, [this, editCompAudioFx] {
        editCompAudioFx([](auto& list, int row) {
            if (row >= 0 && row + 1 < static_cast<int>(list.size()))
                std::swap(list[static_cast<size_t>(row)], list[static_cast<size_t>(row + 1)]);
        });
        commitUndo(true);
        refreshCompositionAudioFxPanel();
    });
    connect(compAudioFxBypassBtn_, &QPushButton::clicked, this, [this, editCompAudioFx] {
        editCompAudioFx([](auto& list, int row) {
            if (row >= 0 && row < static_cast<int>(list.size()))
                list[static_cast<size_t>(row)].enabled = !list[static_cast<size_t>(row)].enabled;
        });
        commitUndo(true);
        refreshCompositionAudioFxPanel();
    });
    connect(compAudioFxList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!compAudioFxGuiBtn_) return;
        bool vst = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (row >= 0 && row < static_cast<int>(comp_.audio_effects.size()))
                vst = comp_.audio_effects[static_cast<size_t>(row)].kind == "vst";
        }
        compAudioFxGuiBtn_->setEnabled(vst);
    });
    connect(compAudioFxVstBtn_, &QPushButton::clicked, this, browseCompVstFx);
    connect(compAudioFxGuiBtn_, &QPushButton::clicked, this, [this] {
        const int fxIndex = compAudioFxList_ ? compAudioFxList_->currentRow() : -1;
        openCompositionAudioFxEditor(fxIndex);
    });

    connect(canvasWidth_, &QSpinBox::editingFinished, this,
            [this] { setCanvasSize(canvasWidth_->value(), canvasHeight_->value()); });
    connect(canvasHeight_, &QSpinBox::editingFinished, this,
            [this] { setCanvasSize(canvasWidth_->value(), canvasHeight_->value()); });
    connect(canvasPreset_, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) {
                const QVariant data = canvasPreset_->itemData(index);
                if (!data.isValid()) return; // "Custom": the spin boxes drive the size
                const QSize size = data.toSize();
                {
                    const QSignalBlocker blockWidth(canvasWidth_);
                    const QSignalBlocker blockHeight(canvasHeight_);
                    canvasWidth_->setValue(size.width());
                    canvasHeight_->setValue(size.height());
                }
                setCanvasSize(size.width(), size.height());
            });

    {
        layerPanel_ = new QWidget(this);
        auto* pageLayout = new QVBoxLayout(layerPanel_);
        pageLayout->setContentsMargins(6, 6, 6, 6);
        pageLayout->setSpacing(4);

        auto* layerSection = new InspectorSection(QStringLiteral("Layer"), layerPanel_);
        pageLayout->addWidget(layerSection);
        QVBoxLayout* layerBody = layerSection->body();
        layerBody_ = layerSection->bodyWidget();

        auto* layerFxSection = new InspectorSection(QStringLiteral("Effects"), layerPanel_);
        pageLayout->addWidget(layerFxSection);
        layerEffectsBody_ = layerFxSection->body();

        layerNameLabel_ = new QLabel(QStringLiteral("No layer selected"), layerPanel_);
        ui::applyStoredStyle(layerNameLabel_, 
            QStringLiteral("color:#FFFFFF;font-size:12px;font-weight:600;"));
        layerBody->addWidget(layerNameLabel_);

        auto* grid = new QGridLayout();
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        const QString labelStyle =
            QStringLiteral("color:#8E8E93;font-size:10px;");
        auto addSliderRow = [&](int row, const QString& label, QSlider*& slider, int minimum,
                                int maximum, int value) {
            auto* text = new QLabel(label, layerPanel_);
            text->setFixedWidth(52);
            ui::applyStoredStyle(text, labelStyle);
            slider = new FlatSlider(Qt::Horizontal, layerPanel_);
            slider->setRange(minimum, maximum);
            slider->setValue(value);
            grid->addWidget(text, row, 0);
            grid->addWidget(slider, row, 1);
        };
        addSliderRow(0, QStringLiteral("Opacity V"), layerOpacitySlider_, 0, 100, 100);
        addSliderRow(1, QStringLiteral("Volume A"), layerVolumeSlider_, 0, 100, 100);
        addSliderRow(2, QStringLiteral("Master M"), layerMasterSlider_, 0, 100, 100);
        addSliderRow(3, QStringLiteral("Pan"), layerPanSlider_, -100, 100, 0);

        layerPanLabel_ = new QLabel(QStringLiteral("C"), layerPanel_);
        layerPanLabel_->setFixedWidth(34);
        layerPanLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ui::applyStoredStyle(layerPanLabel_, labelStyle);
        grid->addWidget(layerPanLabel_, 3, 2);

        auto* blendText = new QLabel(QStringLiteral("Blend"), layerPanel_);
        blendText->setFixedWidth(52);
        ui::applyStoredStyle(blendText, labelStyle);
        layerBlendCombo_ = new QComboBox(layerPanel_);
        static const char* kLayerBlends[] = {"Normal", "Add",    "Screen", "Multiply",
                                             "Overlay", "Difference", "Lighten",
                                             "Darken", "Subtract"};
        for (int i = 0; i < 9; ++i)
            layerBlendCombo_->addItem(QString::fromLatin1(kLayerBlends[i]), i);
        grid->addWidget(blendText, 4, 0);
        grid->addWidget(layerBlendCombo_, 4, 1, 1, 2);

        auto* columnText = new QLabel(QStringLiteral("Column"), layerPanel_);
        columnText->setFixedWidth(52);
        ui::applyStoredStyle(columnText, labelStyle);
        layerColumnCombo_ = new QComboBox(layerPanel_);
        layerColumnCombo_->addItem(QStringLiteral("Layer Determined"), 0);
        layerColumnCombo_->addItem(QStringLiteral("Ignore Column"), 1);
        layerColumnCombo_->addItem(QStringLiteral("Never Ignore"), 2);
        grid->addWidget(columnText, 5, 0);
        grid->addWidget(layerColumnCombo_, 5, 1, 1, 2);

        auto* outText = new QLabel(QStringLiteral("Audio Out"), layerPanel_);
        outText->setFixedWidth(52);
        ui::applyStoredStyle(outText, labelStyle);
        layerAudioOutCombo_ = new QComboBox(layerPanel_);
        layerAudioOutCombo_->addItem(QStringLiteral("Master"), 0);
        grid->addWidget(outText, 6, 0);
        grid->addWidget(layerAudioOutCombo_, 6, 1, 1, 2);

        auto* instText = new QLabel(QStringLiteral("Instrument"), layerPanel_);
        instText->setFixedWidth(60);
        ui::applyStoredStyle(instText, labelStyle);
        auto* instRow = new QHBoxLayout();
        instRow->setSpacing(4);
        layerInstrumentCombo_ = new QComboBox(layerPanel_);
        layerInstrumentCombo_->addItem(QStringLiteral("None (Visual / Media Only)"), QStringLiteral("none"));
        layerInstrumentCombo_->addItem(QStringLiteral("808 Drum Player (WAV)"), QStringLiteral("drum_player"));
        layerInstrumentCombo_->addItem(QStringLiteral("Analog Drum Machine"), QStringLiteral("drum_synth"));
        layerInstrumentCombo_->addItem(QStringLiteral("Model D Moog Synth"), QStringLiteral("model_d"));
        layerInstrumentCombo_->addItem(QStringLiteral("Wavetable Synth"), QStringLiteral("wavetable"));
        layerInstrumentCombo_->addItem(QStringLiteral("Poly / Acid Synth"), QStringLiteral("poly_synth"));
        layerInstrumentCombo_->addItem(QStringLiteral("Karplus-Strong Pluck"), QStringLiteral("karplus_strong"));
        layerInstrumentCombo_->addItem(QStringLiteral("Metallic Gamelan"), QStringLiteral("metallic"));
        layerInstrumentCombo_->addItem(QStringLiteral("Node Instrument (MIDI Layer)"), QStringLiteral("node"));
        for (const auto& vp : VstHostManager::instance().availablePlugins(false)) {
            layerInstrumentCombo_->addItem(
                QStringLiteral("VST: %1").arg(QString::fromStdString(vp.name)),
                QStringLiteral("vst:") + QString::fromStdString(vp.path));
        }
        layerInstrumentCombo_->addItem(QStringLiteral("Browse VST3 / VST2â€¦"), QStringLiteral("browse_vst"));
        layerVstBrowseBtn_ = new QPushButton(QStringLiteral("VSTâ€¦"), layerPanel_);
        layerVstBrowseBtn_->setFixedWidth(44);
        layerVstBrowseBtn_->setToolTip(QStringLiteral("Browse .vst3 or .dll Instrument plugin"));
        layerVstGuiBtn_ = new QPushButton(QStringLiteral("GUI"), layerPanel_);
        layerVstGuiBtn_->setFixedWidth(38);
        layerVstGuiBtn_->setVisible(false);
        instRow->addWidget(layerInstrumentCombo_, 1);
        instRow->addWidget(layerVstBrowseBtn_);
        instRow->addWidget(layerVstGuiBtn_);
        grid->addWidget(instText, 7, 0);
        grid->addLayout(instRow, 7, 1, 1, 2);

        auto* midiOutText = new QLabel(QStringLiteral("MIDI Out"), layerPanel_);
        midiOutText->setFixedWidth(60);
        ui::applyStoredStyle(midiOutText, labelStyle);
        auto* midiOutRow = new QHBoxLayout();
        midiOutRow->setSpacing(4);
        layerMidiOutCombo_ = new QComboBox(layerPanel_);
        layerMidiOutCombo_->setToolTip(QStringLiteral(
            "Parallel external MIDI output: sends Layer MIDI Clip notes to hardware / loopback"));
        layerMidiOutCombo_->addItem(QStringLiteral("MIDI Out: Off"), QStringLiteral("off"));
        layerMidiOutCombo_->addItem(QStringLiteral("MIDI Out: Default"), QStringLiteral("__default__"));
        for (const std::string& md : MidiOutput::instance().devices()) {
            layerMidiOutCombo_->addItem(
                QStringLiteral("MIDI Out: %1").arg(QString::fromStdString(md)),
                QString::fromStdString(md));
        }
        layerMidiOutChanCombo_ = new QComboBox(layerPanel_);
        layerMidiOutChanCombo_->setFixedWidth(72);
        layerMidiOutChanCombo_->setToolTip(QStringLiteral(
            "External MIDI Out channel (Auto = Ch 1, or Ch 10 on Drum Grid)"));
        layerMidiOutChanCombo_->addItem(QStringLiteral("Auto"), 0);
        for (int ch = 1; ch <= 16; ++ch)
            layerMidiOutChanCombo_->addItem(QStringLiteral("Ch %1").arg(ch), ch);
        layerMidiOutOffsetSpin_ = new QSpinBox(layerPanel_);
        layerMidiOutOffsetSpin_->setRange(-200, 200);
        layerMidiOutOffsetSpin_->setSingleStep(1);
        layerMidiOutOffsetSpin_->setSuffix(QStringLiteral(" ms"));
        layerMidiOutOffsetSpin_->setFixedWidth(92);
        layerMidiOutOffsetSpin_->setToolTip(QStringLiteral(
            "MIDI Out timing offset: positive delays external MIDI to match RONA audio "
            "output; negative sends earlier"));
        midiOutRow->addWidget(layerMidiOutCombo_, 1);
        midiOutRow->addWidget(layerMidiOutChanCombo_);
        midiOutRow->addWidget(layerMidiOutOffsetSpin_);
        grid->addWidget(midiOutText, 8, 0);
        grid->addLayout(midiOutRow, 8, 1, 1, 2);

        auto* afxText = new QLabel(QStringLiteral("Audio FX"), layerPanel_);
        afxText->setFixedWidth(60);
        ui::applyStoredStyle(afxText, labelStyle);
        auto* afxRow = new QHBoxLayout();
        afxRow->setSpacing(4);
        layerAudioFxCombo_ = new QComboBox(layerPanel_);
        layerAudioFxCombo_->addItem(QStringLiteral("None"), QStringLiteral("none"));
        layerAudioFxCombo_->addItem(QStringLiteral("Freeverb Hall"), QStringLiteral("reverb"));
        layerAudioFxCombo_->addItem(QStringLiteral("Multitap Ping-Pong Delay"), QStringLiteral("multitap_delay"));
        layerAudioFxCombo_->addItem(QStringLiteral("Sidechain Pumper"), QStringLiteral("pumper"));
        layerAudioFxCombo_->addItem(QStringLiteral("Beat Stutter"), QStringLiteral("stutter"));
        layerAudioFxCombo_->addItem(QStringLiteral("Live Granulator"), QStringLiteral("granulator"));
        layerAudioFxCombo_->addItem(QStringLiteral("Transient Shaper"), QStringLiteral("transient_shaper"));
        layerAudioFxCombo_->addItem(QStringLiteral("Browse VST Audio FXâ€¦"), QStringLiteral("browse_vst_fx"));
        layerAudioFxCombo_->setVisible(false);
        layerAudioFxAddBtn_ = new QPushButton(QStringLiteral("Add effectâ€¦"), layerPanel_);
        layerAudioFxAddBtn_->setFixedHeight(20);
        ui::applyStoredStyle(layerAudioFxAddBtn_, QStringLiteral(
            "QPushButton{background:#1E1E1E;border:1px solid #3A3B3F;color:#C8C8C8;"
            "font-size:10px;padding:0 8px;}QPushButton:hover{background:#292929;color:#E8FFF8;}"));
        layerAudioFxVstBtn_ = new QPushButton(QStringLiteral("VSTâ€¦"), layerPanel_);
        layerAudioFxVstBtn_->setFixedWidth(44);
        layerAudioFxGuiBtn_ = new QPushButton(QStringLiteral("GUI"), layerPanel_);
        layerAudioFxGuiBtn_->setFixedWidth(38);
        layerAudioFxGuiBtn_->setToolTip(QStringLiteral("Open the selected VST Audio FX editor"));
        layerAudioFxGuiBtn_->setEnabled(false);
        afxRow->addWidget(layerAudioFxAddBtn_, 1);
        afxRow->addWidget(layerAudioFxVstBtn_);
        grid->addWidget(afxText, 9, 0);
        grid->addLayout(afxRow, 9, 1, 1, 2);

        layerAudioFxList_ = new QListWidget(layerPanel_);
        layerAudioFxList_->setMaximumHeight(74);
        grid->addWidget(layerAudioFxList_, 10, 1, 1, 2);
        auto* afxButtons = new QHBoxLayout();
        layerAudioFxRemoveBtn_ = new QPushButton(QStringLiteral("Remove"), layerPanel_);
        layerAudioFxMoveUpBtn_ = new QPushButton(QStringLiteral("Up"), layerPanel_);
        layerAudioFxMoveDownBtn_ = new QPushButton(QStringLiteral("Down"), layerPanel_);
        layerAudioFxBypassBtn_ = new QPushButton(QStringLiteral("Bypass"), layerPanel_);
        for (auto* button : {layerAudioFxRemoveBtn_, layerAudioFxMoveUpBtn_,
                             layerAudioFxMoveDownBtn_, layerAudioFxBypassBtn_})
            button->setFixedHeight(18);
        afxButtons->addWidget(layerAudioFxRemoveBtn_);
        afxButtons->addWidget(layerAudioFxMoveUpBtn_);
        afxButtons->addWidget(layerAudioFxMoveDownBtn_);
        afxButtons->addWidget(layerAudioFxBypassBtn_);
        afxButtons->addWidget(layerAudioFxGuiBtn_);
        grid->addLayout(afxButtons, 11, 1, 1, 2);

        auto* addMenu = new QMenu(layerAudioFxAddBtn_);
        for (int i = 1; i < layerAudioFxCombo_->count(); ++i) {
            QAction* action = addMenu->addAction(layerAudioFxCombo_->itemText(i));
            const int itemIndex = i;
            connect(action, &QAction::triggered, this, [this, itemIndex] {
                layerAudioFxCombo_->setCurrentIndex(itemIndex);
                layerAudioFxCombo_->activated(itemIndex);
            });
        }
        layerAudioFxAddBtn_->setMenu(addMenu);

        layerBody->addLayout(grid);

        auto* layerActions = new QHBoxLayout();
        layerActions->setSpacing(4);
        auto* addLayerPanelBtn = new QPushButton(QStringLiteral("+ Add Layer"), layerPanel_);
        addLayerPanelBtn->setToolTip(QStringLiteral("Add a new layer below the selected layer"));
        connect(addLayerPanelBtn, &QPushButton::clicked, this, [this] {
            addLayer(selectedLayer_ >= 0 ? selectedLayer_ + 1 : -1);
        });
        auto* dupLayerPanelBtn = new QPushButton(QStringLiteral("Duplicate"), layerPanel_);
        dupLayerPanelBtn->setToolTip(QStringLiteral("Duplicate the selected layer"));
        connect(dupLayerPanelBtn, &QPushButton::clicked, this, [this] {
            duplicateLayer(selectedLayer_ >= 0 ? selectedLayer_ : 0);
        });
        auto* remLayerPanelBtn = new QPushButton(QStringLiteral("Remove Layer"), layerPanel_);
        remLayerPanelBtn->setToolTip(QStringLiteral("Remove the selected layer"));
        connect(remLayerPanelBtn, &QPushButton::clicked, this, [this] {
            removeLayer(selectedLayer_ >= 0 ? selectedLayer_ : 0);
        });
        layerActions->addWidget(addLayerPanelBtn);
        layerActions->addWidget(dupLayerPanelBtn);
        layerActions->addWidget(remLayerPanelBtn);
        layerBody->addLayout(layerActions);

        auto* note = new QLabel(
            QStringLiteral("Pan menggeser audio layer kiri/kanan. Column mengatur apakah "
                           "layer ikut trigger kolom: clip menentukan, selalu diabaikan, "
                           "atau selalu ikut."),
            layerPanel_);
        note->setWordWrap(true);
        ui::applyStoredStyle(note, QStringLiteral("color:#6E6E73;font-size:10px;"));
        layerBody->addWidget(note);
        pageLayout->addStretch();
        // (the Layer panel becomes a dock below)

        auto editLayer = [this](const std::function<void(core::Layer&)>& fn) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (selectedLayer_ < 0 ||
                selectedLayer_ >= static_cast<int>(comp_.layers.size()))
                return;
            fn(comp_.layers[selectedLayer_]);
        };
        // Layer faders are live performance controls: update the model only. Rebuilding the
        // whole clip grid on every mouse step was a major UI-thread CPU spike during drags.
        connect(layerOpacitySlider_, &QSlider::valueChanged, this, [editLayer](int v) {
            editLayer([v](core::Layer& l) { l.opacity = static_cast<float>(v) / 100.0f; });
        });
        connect(layerVolumeSlider_, &QSlider::valueChanged, this, [editLayer](int v) {
            editLayer([v](core::Layer& l) { l.volume = static_cast<float>(v) / 100.0f; });
        });
        connect(layerMasterSlider_, &QSlider::valueChanged, this, [editLayer](int v) {
            editLayer([v](core::Layer& l) { l.master = static_cast<float>(v) / 100.0f; });
        });
        connect(layerPanSlider_, &QSlider::valueChanged, this, [this, editLayer](int v) {
            editLayer([v](core::Layer& l) { l.pan = static_cast<float>(v) / 100.0f; });
            if (layerPanLabel_)
                layerPanLabel_->setText(
                    v == 0 ? QStringLiteral("C")
                           : QStringLiteral("%1%2")
                                 .arg(v < 0 ? QStringLiteral("L") : QStringLiteral("R"))
                                 .arg(std::abs(v)));
        });
        connect(layerBlendCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer](int index) {
                    editLayer([index](core::Layer& l) {
                        l.blend = static_cast<core::BlendMode>(index);
                    });
                    refreshGrid();
                });
        connect(layerColumnCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer](int index) {
                    editLayer([index](core::Layer& l) { l.ignore_column = index; });
                    refreshGrid();
                });
        connect(layerAudioOutCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer](int index) {
                    const int output = layerAudioOutCombo_->itemData(index).toInt();
                    editLayer([output](core::Layer& l) {
                        l.audio_output = static_cast<size_t>(std::max(0, output));
                    });
                });
        connect(layerInstrumentCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer](int index) {
                    const QString token = layerInstrumentCombo_->itemData(index).toString();
                    if (token == QStringLiteral("browse_vst")) {
                        if (selectedLayer_ >= 0) browseLayerVstInstrument(selectedLayer_);
                        return;
                    }
                    const int layerIdx = selectedLayer_;
                    const int columnIdx = selectedColumn_;
                    editLayer([&](core::Layer& l) {
                        if (token.startsWith(QStringLiteral("vst:"))) {
                            l.instrument.kind = "vst";
                            l.instrument.plugin_path = token.mid(4).toStdString();
                            l.instrument.plugin_name =
                                layerInstrumentCombo_->itemText(index).toStdString();
                            l.instrument.state_b64.clear();
                        } else {
                            l.instrument.kind = token.toStdString();
                            l.instrument.plugin_path.clear();
                            l.instrument.plugin_name.clear();
                            l.instrument.state_b64.clear();
                        }
                        l.instrument.bypass = false;
                    });
                    if (token == QStringLiteral("node"))
                        ensureNodeInstrumentGraph(layerIdx, columnIdx);
                    commitUndo(true);
                    refreshLayerPanel();
                    refreshMidiClipPanel();
                    refreshGrid();
                });
        connect(layerMidiOutCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer](int index) {
                    if (!layerMidiOutCombo_ || index < 0) return;
                    const QString token = layerMidiOutCombo_->itemData(index).toString();
                    editLayer([&](core::Layer& l) {
                        if (token == QStringLiteral("off")) {
                            l.instrument.midi_out_enabled = false;
                        } else {
                            l.instrument.midi_out_enabled = true;
                            l.instrument.midi_out_device =
                                token == QStringLiteral("__default__")
                                    ? std::string("default")
                                    : token.toStdString();
                        }
                    });
                    commitUndo(true);
                    refreshLayerPanel();
                    refreshMidiClipPanel();
                });
        connect(layerMidiOutChanCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer](int index) {
                    if (!layerMidiOutChanCombo_ || index < 0) return;
                    const int channel =
                        std::clamp(layerMidiOutChanCombo_->itemData(index).toInt(), 0, 16);
                    editLayer([channel](core::Layer& l) {
                        l.instrument.midi_out_channel = channel;
                    });
                    commitUndo(true);
                    refreshLayerPanel();
                    refreshMidiClipPanel();
                });
        connect(layerMidiOutOffsetSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [this, editLayer](int value) {
                    if (!layerMidiOutOffsetSpin_) return;
                    const float offset = static_cast<float>(std::clamp(value, -200, 200));
                    bool changed = false;
                    editLayer([&](core::Layer& l) {
                        if (std::fabs(l.instrument.midi_out_offset_ms - offset) < 0.001f)
                            return;
                        l.instrument.midi_out_offset_ms = offset;
                        changed = true;
                    });
                    if (!changed) return;
                    commitUndo(true);
                    refreshLayerPanel();
                    refreshMidiClipPanel();
                });
        connect(layerVstBrowseBtn_, &QPushButton::clicked, this, [this] {
            if (selectedLayer_ >= 0) browseLayerVstInstrument(selectedLayer_);
        });
        connect(layerVstGuiBtn_, &QPushButton::clicked, this, [this] {
            if (selectedLayer_ >= 0) openLayerVstGui(selectedLayer_);
        });

        auto browseLayerVstFx = [this, editLayer]() {
            if (selectedLayer_ < 0) return;
            QString file = QFileDialog::getOpenFileName(
                this, QStringLiteral("Load Layer VST Audio Effect"),
                QStringLiteral("C:/Program Files/Common Files/VST3"),
                QStringLiteral("VST Plugins (*.vst3 *.dll);;All files (*)"));
            // Windows VST3 bundles are directories. If no file was selected, offer the
            // directory picker as a second step so both .dll and .vst3 formats work.
            if (file.isEmpty())
                file = QFileDialog::getExistingDirectory(
                    this, QStringLiteral("Select VST3 bundle"),
                    QStringLiteral("C:/Program Files/Common Files/VST3"));
            if (file.isEmpty()) return;
            if (file.isEmpty()) return;
            editLayer([&](core::Layer& l) {
                core::LayerAudioFxSpec fx;
                fx.kind = "vst";
                fx.plugin_path = file.toStdString();
                fx.plugin_name = QFileInfo(file).completeBaseName().toStdString();
                fx.enabled = true;
                l.audio_effects.push_back(fx);
            });
            commitUndo(true);
            refreshLayerPanel();
        };
        connect(layerAudioFxCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, editLayer, browseLayerVstFx](int index) {
                    const QString token = layerAudioFxCombo_->itemData(index).toString();
                    if (token == QStringLiteral("browse_vst_fx")) {
                        browseLayerVstFx();
                        return;
                    }
                    editLayer([&](core::Layer& l) {
                        if (token == QStringLiteral("none")) {
                            return;
                        } else if (token.startsWith(QStringLiteral("vst:"))) {
                            core::LayerAudioFxSpec fx;
                            fx.kind = "vst";
                            fx.plugin_path = token.mid(4).toStdString();
                            fx.plugin_name = layerAudioFxCombo_->itemText(index).toStdString();
                            l.audio_effects.push_back(fx);
                        } else {
                            core::LayerAudioFxSpec fx;
                            fx.kind = token.toStdString();
                            l.audio_effects.push_back(fx);
                        }
                    });
                    commitUndo(true);
                    refreshLayerPanel();
                });
        auto editAudioFx = [this](const std::function<void(std::vector<core::LayerAudioFxSpec>&,
                                                            int)>& fn) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (selectedLayer_ < 0 || selectedLayer_ >= static_cast<int>(comp_.layers.size()) ||
                !layerAudioFxList_)
                return;
            fn(comp_.layers[static_cast<size_t>(selectedLayer_)].audio_effects,
               layerAudioFxList_->currentRow());
        };
        connect(layerAudioFxRemoveBtn_, &QPushButton::clicked, this, [this, editAudioFx] {
            editAudioFx([](auto& list, int row) {
                if (row >= 0 && row < static_cast<int>(list.size()))
                    list.erase(list.begin() + row);
            });
            refreshLayerPanel();
        });
        connect(layerAudioFxMoveUpBtn_, &QPushButton::clicked, this, [this, editAudioFx] {
            editAudioFx([](auto& list, int row) {
                if (row > 0) std::swap(list[static_cast<size_t>(row)], list[static_cast<size_t>(row - 1)]);
            });
            refreshLayerPanel();
        });
        connect(layerAudioFxMoveDownBtn_, &QPushButton::clicked, this, [this, editAudioFx] {
            editAudioFx([](auto& list, int row) {
                if (row >= 0 && row + 1 < static_cast<int>(list.size()))
                    std::swap(list[static_cast<size_t>(row)], list[static_cast<size_t>(row + 1)]);
            });
            refreshLayerPanel();
        });
        connect(layerAudioFxBypassBtn_, &QPushButton::clicked, this, [this, editAudioFx] {
            editAudioFx([](auto& list, int row) {
                if (row >= 0 && row < static_cast<int>(list.size())) list[static_cast<size_t>(row)].enabled = !list[static_cast<size_t>(row)].enabled;
            });
            refreshLayerPanel();
        });
        connect(layerAudioFxList_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (!layerAudioFxGuiBtn_) return;
            bool vst = false;
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (selectedLayer_ >= 0 && selectedLayer_ < static_cast<int>(comp_.layers.size()) &&
                row >= 0 && row < static_cast<int>(comp_.layers[static_cast<size_t>(selectedLayer_)].audio_effects.size()))
                vst = comp_.layers[static_cast<size_t>(selectedLayer_)].audio_effects[static_cast<size_t>(row)].kind == "vst";
            layerAudioFxGuiBtn_->setVisible(true);
            layerAudioFxGuiBtn_->setEnabled(vst);
        });
        connect(layerAudioFxVstBtn_, &QPushButton::clicked, this, browseLayerVstFx);
        connect(layerAudioFxGuiBtn_, &QPushButton::clicked, this, [this] {
            std::string pluginPath;
            std::string stateB64;
            int lay = selectedLayer_;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                if (lay < 0 || lay >= static_cast<int>(comp_.layers.size())) return;
                const auto& fxList = comp_.layers[lay].audio_effects;
                const int fxIndex = layerAudioFxList_ ? layerAudioFxList_->currentRow() : 0;
                if (fxIndex < 0 || fxIndex >= static_cast<int>(fxList.size()) ||
                    fxList[static_cast<size_t>(fxIndex)].kind != "vst") return;
                pluginPath = fxList[static_cast<size_t>(fxIndex)].plugin_path;
                stateB64 = fxList[static_cast<size_t>(fxIndex)].state_b64;
                layerAudioFxList_->setProperty("editingFxIndex", fxIndex);
            }
            const int fxIndex = layerAudioFxList_ ? layerAudioFxList_->property("editingFxIndex").toInt() : 0;
            const std::string slotKey = "layer_fx_" + std::to_string(lay) + "_" + std::to_string(fxIndex);
            auto plugin = render::AudioEngine::instance().acquireUiVstPlugin(
                slotKey, pluginPath, stateB64);
            if (!plugin || !plugin->valid()) {
                setStatusNotice(QStringLiteral("Could not load VST Audio FX"), 4.0);
                return;
            }
            if (!VstHostManager::instance().openEditorWindow(
                    plugin, "Layer " + std::to_string(lay + 1) + " FX", this,
                     [this, lay, plugin, fxIndex] {
                        if (!plugin || !plugin->valid()) return;
                        const std::string saved = plugin->saveStateBase64();
                        if (saved.empty()) return;
                        {
                            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                            if (lay >= 0 && lay < static_cast<int>(comp_.layers.size())) {
                                auto& fxList = comp_.layers[static_cast<size_t>(lay)].audio_effects;
                                 if (fxIndex >= 0 && fxIndex < static_cast<int>(fxList.size()) &&
                                     fxList[static_cast<size_t>(fxIndex)].kind == "vst" &&
                                     fxList[static_cast<size_t>(fxIndex)].plugin_path == plugin->path()) {
                                     fxList[static_cast<size_t>(fxIndex)].state_b64 = saved;
                                }
                            }
                        }
                        commitUndo(true);
                    })) {
                setStatusNotice(QStringLiteral("VST Audio FX has no native GUI editor"), 4.0);
            }
        });
    }

    auto* clipPage = new ClipDropTargetWidget(this);
    auto* clipLayout = new QVBoxLayout(clipPage);
    clipLayout->setContentsMargins(6, 6, 6, 6);
    clipSelection_ = new QLabel(QStringLiteral("No clip selected"), clipPage);
    ui::applyStoredStyle(clipSelection_, QStringLiteral("color:#8E8E93;"));
    clipLayout->addWidget(clipSelection_);
    auto* clipScroll = new QScrollArea(clipPage);
    clipScroll_ = clipScroll;
    clipScroll->setWidgetResizable(true);
    clipScroll->setFrameShape(QFrame::NoFrame);
    clipScroll->setAcceptDrops(false);
    if (clipScroll->viewport()) clipScroll->viewport()->setAcceptDrops(false);
    clipBody_ = new QWidget();
    clipBody_->setAcceptDrops(false);
    clipForm_ = new QVBoxLayout(clipBody_);
    clipForm_->setContentsMargins(0, 0, 0, 0);
    clipForm_->setSpacing(2);
    clipScroll->setWidget(clipBody_);
    clipLayout->addWidget(clipScroll, 1);
    auto* clipHint = new QLabel(
        QStringLiteral("Drop audio, video, MIDI, source or effect onto a cell or right here."),
        clipPage);
    clipHint->setAlignment(Qt::AlignCenter);
    clipHint->setWordWrap(true);
    ui::applyStoredStyle(clipHint, QStringLiteral("color:#55555A;font-size:10px;padding:6px;"));
    clipLayout->addWidget(clipHint);

    auto resolveClipDropCell = [this]() -> std::pair<int, int> {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (lastCell_ && lastCell_->first >= 0 &&
            lastCell_->first < static_cast<int>(comp_.layers.size()) &&
            lastCell_->second >= 0 &&
            lastCell_->second < static_cast<int>(comp_.columns.size())) {
            return *lastCell_;
        }
        int lay = (selectedLayer_ >= 0 && selectedLayer_ < static_cast<int>(comp_.layers.size()))
                      ? selectedLayer_
                      : firstLayerWithEmptySlot();
        if (lay < 0) lay = 0;
        int col = (selectedColumn_ >= 0 && selectedColumn_ < static_cast<int>(comp_.columns.size()))
                      ? selectedColumn_
                      : firstEmptyColumn(lay);
        if (col < 0) col = 0;
        return {lay, col};
    };
    clipPage->onFilesDropped = [this, resolveClipDropCell](const QStringList& paths) {
        const auto [lay, col] = resolveClipDropCell();
        addFilesAt(paths, lay, col);
        selectCell(lay, col);
        rebuildInspector();
    };
    clipPage->onSourceDropped = [this, resolveClipDropCell](const QString& id) {
        const auto [lay, col] = resolveClipDropCell();
        QTimer::singleShot(0, this, [this, id, lay, col] {
            addCuratedSourceAt(id, lay, col);
            selectCell(lay, col);
            rebuildInspector();
        });
    };
    clipPage->onEffectDropped = [this, resolveClipDropCell](const QString& fxToken) {
        const auto [lay, col] = resolveClipDropCell();
        addEffectToClipAt(lay, col, fxToken);
    };
    // (the Clip panel becomes a dock below)

    {
        auto* page = new QWidget(this);
        auto* pageLayout = new QVBoxLayout(page);
        auto* placeholder = new QLabel(QStringLiteral("Group controls"), page);
        ui::applyStoredStyle(placeholder, QStringLiteral("color:#6E6E73;"));
        pageLayout->addWidget(placeholder);
        pageLayout->addStretch();
        groupPanel_ = page;
    }

    auto* sourcesPage = new QWidget(this);
    auto* sourcesLayout = new QVBoxLayout(sourcesPage);
    sourcesLayout->setContentsMargins(6, 6, 6, 6);
    auto* sourcesHint =
        new QLabel(QStringLiteral("Double-click or drag onto any cell or the Clip panel"),
                   sourcesPage);
    ui::applyStoredStyle(sourcesHint, QStringLiteral("color:#6E6E73;font-size:10px;"));
    sourcesLayout->addWidget(sourcesHint);
    auto* search = new QLineEdit(sourcesPage);
    sourceSearch_ = search;
    search->setPlaceholderText(QStringLiteral("Search sources"));
    search->setClearButtonEnabled(true);
    ui::applyStoredStyle(search, QStringLiteral(
        "QLineEdit{background:#141414;color:#D8D8D8;border:1px solid #2A2A2A;"
        "border-radius:3px;padding:4px 6px;font-size:10px;}"));
    sourcesLayout->addWidget(search);

    sourceList_ = new SourceTreeWidget(sourcesPage);
    sourceList_->setHeaderHidden(true);
    sourceList_->setIndentation(13);
    sourceList_->setExpandsOnDoubleClick(false);
    sourceList_->setUniformRowHeights(true);
    ui::applyStoredStyle(sourceList_, QStringLiteral(
        "QTreeWidget{background:#141414;color:#D8D8D8;border:1px solid #242424;}"
        "QTreeWidget::item{padding:3px 2px;}"
        "QTreeWidget::item:selected{background:#24382F;color:#E8FFF8;}"
        "QTreeWidget::item:hover{background:#1C1F1D;}"));
    sourceList_->setDragEnabled(true);
    sourceList_->setDragDropMode(QAbstractItemView::DragOnly);
    sourceList_->setDefaultDropAction(Qt::CopyAction);
    sourceList_->setContextMenuPolicy(Qt::CustomContextMenu);
    refreshSourceList();
    connect(sourceList_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) {
                if (!item) return;
                if (item->data(0, SourceKindRole).toString() == QStringLiteral("section")) {
                    item->setExpanded(!item->isExpanded());
                    return;
                }
                const QString token = item->data(0, SourceTokenRole).toString();
                if (token.isEmpty()) return;
                addCuratedSource(token);
            });
    connect(sourceList_, &QTreeWidget::customContextMenuRequested, this,
            &MainWindow::showSourceTreeMenu);
    connect(search, &QLineEdit::textChanged, this, &MainWindow::filterSourceTree);
    sourcesLayout->addWidget(sourceList_, 1);

    auto* effectsPage = new QWidget(this);
    auto* effectsLayout = new QVBoxLayout(effectsPage);
    effectsLayout->setContentsMargins(6, 6, 6, 6);
    effectsLayout->setSpacing(5);
    auto* effectsHint = new QLabel(
        QStringLiteral("Double-click or drag onto any clip cell or the Clip panel"), effectsPage);
    ui::applyStoredStyle(effectsHint, QStringLiteral("color:#6E6E73;font-size:10px;"));
    effectsLayout->addWidget(effectsHint);
    effectScopeLabel_ = new QLabel(QStringLiteral("Adds to: clip"), effectsPage);
    ui::applyStoredStyle(effectScopeLabel_, 
        QStringLiteral("color:#80FFD2;font-size:10px;font-weight:600;"));
    effectsLayout->addWidget(effectScopeLabel_);

    auto* fxTop = new QHBoxLayout();
    auto* fxSearch = new QLineEdit(effectsPage);
    fxSearch->setPlaceholderText(QStringLiteral("Search effects"));
    fxSearch->setClearButtonEnabled(true);
    ui::applyStoredStyle(fxSearch, QStringLiteral(
        "QLineEdit{background:#141414;color:#D8D8D8;border:1px solid #2A2A2A;"
        "border-radius:3px;padding:4px 6px;font-size:10px;}"));
    effectSearch_ = fxSearch;
    auto* fxAdd = new QPushButton(QStringLiteral("+"), effectsPage);
    fxAdd->setFixedWidth(26);
    fxAdd->setToolTip(QStringLiteral("Add the selected effect to the selected clip"));
    fxTop->addWidget(fxSearch, 1);
    fxTop->addWidget(fxAdd);
    effectsLayout->addLayout(fxTop);

    effectList_ = new SourceTreeWidget(effectsPage);
    effectList_->setHeaderHidden(true);
    effectList_->setIndentation(13);
    effectList_->setExpandsOnDoubleClick(false);
    effectList_->setUniformRowHeights(true);
    effectList_->setDragEnabled(true);
    effectList_->setDragDropMode(QAbstractItemView::DragOnly);
    effectList_->setDefaultDropAction(Qt::CopyAction);
    ui::applyStoredStyle(effectList_, QStringLiteral(
        "QTreeWidget{background:#141414;color:#D8D8D8;border:1px solid #242424;}"
        "QTreeWidget::item{padding:3px 2px;}"
        "QTreeWidget::item:selected{background:#24382F;color:#E8FFF8;}"
        "QTreeWidget::item:hover{background:#1C1F1D;}"));
    effectsLayout->addWidget(effectList_, 1);

    connect(effectList_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) {
                if (!item) return;
                if (item->data(0, SourceKindRole).toString() == QStringLiteral("section")) {
                    item->setExpanded(!item->isExpanded());
                    return;
                }
                const QString token = item->data(0, SourceTokenRole).toString();
                if (token.startsWith(QStringLiteral("fx:"))) {
                    const QString rest = token.mid(3);
                    const int slash = rest.indexOf(QLatin1Char('/'));
                    addEffectToSelectedTarget(slash < 0 ? rest : rest.left(slash),
                                              slash < 0 ? QString() : rest.mid(slash + 1));
                }
            });
    connect(fxSearch, &QLineEdit::textChanged, this, &MainWindow::filterEffectTree);
    refreshEffectList();
    connect(fxAdd, &QPushButton::clicked, this, [this] {
        QTreeWidgetItem* item = effectList_ ? effectList_->currentItem() : nullptr;
        if (!item) {
            setStatusNotice(QStringLiteral("Pick an effect in the browser first"));
            return;
        }
        const QString token = item->data(0, SourceTokenRole).toString();
        if (!token.startsWith(QStringLiteral("fx:"))) return;
        const QString rest = token.mid(3);
        const int slash = rest.indexOf(QLatin1Char('/'));
        addEffectToSelectedTarget(slash < 0 ? rest : rest.left(slash),
                                  slash < 0 ? QString() : rest.mid(slash + 1));
    });

    auto* filesPage = new FileBrowser(this);
    filesPage->setOnFileActivated([this](const QString& path) {
        if (isMediaFile(path))
            addVideo(path);
        else if (isImageFile(path))
            placeClip(makeImageClip(path));
        else if (isHtmlFile(path))
            placeClip(makeBrowserClip(path, static_cast<int>(comp_.width),
                                      static_cast<int>(comp_.height)));
    });

    auto makePanelDock = [this](const QString& title, const QString& objectName,
                                QWidget* content) {
        auto* dock = new QDockWidget(title, this);
        dock->setObjectName(objectName);
        dock->setFeatures(QDockWidget::DockWidgetMovable |
                          QDockWidget::DockWidgetFloatable |
                          QDockWidget::DockWidgetClosable);
        dock->setAllowedAreas(Qt::AllDockWidgetAreas);
        dock->setWidget(content);
        styleDockTitle(dock);
        // Header choice is decided after the layout settles: a tabbed panel shows the tab
        // bar only, while a lone dock gets its title bar back so it can still be moved.
        connect(dock, &QDockWidget::topLevelChanged, dock, [this](bool) {
            if (dockHeaderTimer_) dockHeaderTimer_->start();
        });
        connect(dock, &QDockWidget::visibilityChanged, dock, [this](bool) {
            if (dockHeaderTimer_) dockHeaderTimer_->start();
        });
        return dock;
    };

    for (QWidget* widget : compPage->findChildren<QWidget*>())
        widget->installEventFilter(this);
    for (QWidget* widget : layerPanel_->findChildren<QWidget*>())
        widget->installEventFilter(this);

    compositionDock_ = makePanelDock(QStringLiteral("Composition"),
                                     QStringLiteral("compositionDock"), compPage);
    layerDock_ =
        makePanelDock(QStringLiteral("Layer"), QStringLiteral("layerDock"), layerPanel_);
    clipDock_ = makePanelDock(QStringLiteral("Clip"), QStringLiteral("clipDock"), clipPage);

    midiClipPanel_ = new MidiClipPanel(this);
    midiClipPanel_->onCreateMidiClip = [this](int layer, int col,
                                              const core::MidiClipData& initData,
                                              const std::string& suggestedInst) {
        createMidiClipAt(layer, col, initData, suggestedInst);
    };
    midiClipPanel_->onCommitMidiClip = [this](uint64_t clipId, const core::MidiClipData& data,
                                              bool pushUndo) {
        bool isPureMidi = false;
        bool isNodesClip = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (auto& layer : comp_.layers) {
                for (auto& slot : layer.clips) {
                    if (!slot || slot->id != clipId) continue;
                    slot->midi_clip = data;
                    isPureMidi = core::isPureMidiClipSource(slot->source);
                    isNodesClip = (slot->source.value("id", std::string()) == "rona_nodes");
                    if (previewCell_ && mix_.preview.clip && mix_.preview.clip->id == clipId)
                        mix_.preview.clip = *slot;
                }
            }
        }
        if (pushUndo) {
            pendingNodeMidiClipId_ = 0;
            pendingNodeMidiData_.reset();
        }
        if (isNodesClip && clipId != 0) {
            if (pushUndo) {
                // Final commit / one-shot edit: flush now so node audio reflects it immediately.
#if defined(RONA_HAVE_OBS)
                for (bool prev : {false, true}) {
                    if (void* raw = render::acquireSource(clipId, prev)) {
                        render::setNodeGraphClipMidi(raw, data);
                        obs_source_release(static_cast<obs_source_t*>(raw));
                    }
                }
#endif
            } else {
                // Live drag: coalesce updates and flush once per UI tick instead of locking and
                // copying the node source on every mouse move.
                pendingNodeMidiClipId_ = clipId;
                pendingNodeMidiData_ = data;
            }
        }
        if (pushUndo) {
            if (isPureMidi) {
                setClipThumbnailImage(clipId, MidiClipPanel::renderPoster(data).toImage());
            }
            commitUndo(true);
            refreshGrid();
        }
    };
    midiClipPanel_->onLivePreviewChanged = [this](uint64_t clipId,
                                                  const core::MidiClipData* previewOrNull) {
        if (previewOrNull) {
            liveMidiPreviewClipId_ = clipId;
            liveMidiPreviewData_ = *previewOrNull;
        } else if (liveMidiPreviewClipId_ == clipId) {
            liveMidiPreviewClipId_ = 0;
            liveMidiPreviewData_.reset();
        }
    };
    midiClipPanel_->onLayerInstrumentChanged = [this](
                                                   int layer, int column,
                                                   const core::LayerInstrumentSpec& spec) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
            comp_.layers[layer].instrument = spec;
        }
        // The model update above is cheap and must stay immediate so audio follows the
        // slider. Undo snapshots, panel rebuilds and grid refresh are coalesced and run
        // once the drag pauses/releases instead of on every mouse-move event.
        const uint64_t token = ++instrumentUiRefreshToken_;
        const std::string kind = spec.kind;
        QTimer::singleShot(80, this, [this, token, layer, column, kind] {
            if (token != instrumentUiRefreshToken_) return;
            if (kind == "node") ensureNodeInstrumentGraph(layer, column);
            commitUndo(true);
            refreshLayerPanel();
            refreshMidiClipPanel();
            refreshGrid();
            applyPreviewSource();
        });
    };
    midiClipPanel_->onBrowseLayerVst = [this](int layer) { browseLayerVstInstrument(layer); };
    midiClipPanel_->onOpenLayerVstGui = [this](int layer) { openLayerVstGui(layer); };
    midiClipPanel_->onConnectNodeMidiIn = [this](uint64_t clipId) { connectNodeMidiIn(clipId); };
    midiClipPanel_->onOpenNodeEditor = [this](int layer, int column) {
        openNodeEditor(layer, column);
    };
    midiClipPanel_->onOpenVisualMenu = [this](int layer, int col, const QPoint& globalPos) {
        showAttachVisualMenu(layer, col, globalPos);
    };
    midiClipPanel_->onAuditionNote = [](int layer, int pitch, float vel, bool on) {
        if (layer >= 0)
            render::AudioEngine::instance().triggerAuditionNote(
                static_cast<size_t>(layer), pitch, vel, on, false);
    };
    midiClipPanel_->onComputerMidiNote = [](int layer, int pitch, float vel, bool on) {
        if (layer >= 0)
            render::AudioEngine::instance().triggerAuditionNote(
                static_cast<size_t>(layer), pitch, vel, on, true);
    };
    midiClipPanel_->onToggleClipPlay = [this](int layer, int col) {
        if (layer < 0 || col < 0) return;
        bool alreadyActive = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (static_cast<size_t>(layer) < mix_.layers.size() &&
                render::runtimeActiveInDeck(mix_.layers[static_cast<size_t>(layer)],
                                            comp_.current_deck, static_cast<size_t>(col))) {
                alreadyActive = true;
            }
        }
        if (alreadyActive) {
            ejectLayer(layer);
        } else {
            selectCell(layer, col);
            trigger(layer, col);
        }
        refreshMidiClipPanel();
    };
    midiClipPanel_->onSeekClipBeat = [this](int layer, int col, double beat) {
        if (layer < 0 || col < 0) return;
        bool alreadyActive = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (static_cast<size_t>(layer) < mix_.layers.size() &&
                render::runtimeActiveInDeck(mix_.layers[static_cast<size_t>(layer)],
                                            comp_.current_deck, static_cast<size_t>(col))) {
                alreadyActive = true;
            }
        }
        if (!alreadyActive) {
            selectCell(layer, col);
            trigger(layer, col);
        }
        render::AudioEngine::instance().seekLayerClipBeat(static_cast<size_t>(layer), beat);
    };
    midiClipDock_ =
        makePanelDock(QStringLiteral("MIDI Clip"), QStringLiteral("midiClipDock"), midiClipPanel_);

    audioClipPanel_ = new AudioClipPanel(this);
    audioClipPanel_->setTrimSnap(trimBpmSnap_, trimSnapBeats_);
    audioClipPanel_->onTrimSnapChanged = [this](bool enabled, double beats) {
        trimBpmSnap_ = enabled;
        trimSnapBeats_ = beats;
        if (!clipTrimBar_) return;
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (!lastCell_) return;
        const int layer = lastCell_->first;
        const int column = lastCell_->second;
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clipTrimBar_->setSnapGrid(trimSnapBeats_ * core::clipBeatSeconds(*clips[column], comp_.bpm),
                                  trimBpmSnap_);
        if (clipPanelVisible())
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
    };
    audioClipPanel_->onEdit = [this](uint64_t clipId, const AudioClipPanel::Edit& edit,
                                     bool commitUndo) {
        bool changed = false;
        bool found = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (core::Layer& layer : comp_.layers) {
                for (auto& slot : layer.clips) {
                    if (!slot || slot->id != clipId) continue;
                    if (edit.updateAudioEdit) {
                        slot->audio_edit = edit.audioEdit;
                        slot->audio_edit.source_sample_rate =
                            slot->audio_edit.source_sample_rate > 0.0
                                ? slot->audio_edit.source_sample_rate
                                : 48000.0;
                        if (slot->audio_edit.source_frames > 0 &&
                            slot->audio_edit.source_length_frames > 0) {
                            const double sr = slot->audio_edit.source_sample_rate;
                            const double startSec =
                                slot->audio_edit.source_offset_frames / sr;
                            const double endSec =
                                (slot->audio_edit.source_offset_frames +
                                 static_cast<double>(slot->audio_edit.source_length_frames)) /
                                sr;
                            const double totalSec =
                                static_cast<double>(slot->audio_edit.source_frames) / sr;
                            // Keep legacy seconds trim in sync for the existing playback
                            // path; full-region trims use the untrimmed -1 sentinel so
                            // OBS native looping stays enabled.
                            slot->in_point =
                                startSec > 0.005 ? static_cast<float>(startSec) : -1.0f;
                            slot->out_point =
                                endSec < totalSec - 0.005 ? static_cast<float>(endSec) : -1.0f;
                            if (slot->cue_point >= 0.0f)
                                slot->cue_point = static_cast<float>(
                                    std::clamp(static_cast<double>(slot->cue_point), startSec,
                                               endSec));
                        }
                    }
                    if (edit.updateCuePoints) {
                        std::vector<float> cues;
                        cues.reserve(edit.cuePoints.size());
                        const double duration = slot->media_secs.value_or(0.0);
                        for (float cue : edit.cuePoints) {
                            double value = static_cast<double>(cue);
                            if (!std::isfinite(value) || value < 0.0) continue;
                            if (duration > 0.0) value = std::clamp(value, 0.0, duration);
                            cues.push_back(static_cast<float>(value));
                        }
                        std::sort(cues.begin(), cues.end());
                        cues.erase(std::unique(cues.begin(), cues.end(),
                                               [](float a, float b) {
                                                   return std::fabs(a - b) < 0.001f;
                                               }),
                                   cues.end());
                        slot->cue_points = std::move(cues);
                    }
                    if (edit.updateSampleGain)
                        slot->sample_gain_db =
                            std::clamp(edit.sampleGainDb, -60.0f, 12.0f);
                    if (edit.updatePitch)
                        slot->pitch = std::clamp(edit.pitch, 0.25f, 4.0f);
                    if (edit.updateDirection)
                        slot->direction = std::clamp(edit.direction, 0, 3);
                    if (mix_.preview.clip && mix_.preview.clip->id == clipId)
                        mix_.preview.clip = *slot;
                    changed = true;
                    found = true;
                    break;
                }
                if (found) break;
            }
        }
        if (!changed) return;
        if (commitUndo) {
            // Mouse releases report while the button may still be marked down; defer the
            // undo commit so one gesture becomes exactly one snapshot.
            QTimer::singleShot(0, this, [this] {
                this->commitUndo(true);
                refreshGrid();
                rebuildInspector();
            });
        }
    };
    audioClipDock_ =
        makePanelDock(QStringLiteral("Audio Clip"), QStringLiteral("audioClipDock"),
                      audioClipPanel_);

    groupDock_ =
        makePanelDock(QStringLiteral("Group"), QStringLiteral("groupDock"), groupPanel_);
    sourcesDock_ =
        makePanelDock(QStringLiteral("Sources"), QStringLiteral("sourcesDock"), sourcesPage);
    effectsDock_ =
        makePanelDock(QStringLiteral("Effects"), QStringLiteral("effectsDock"), effectsPage);
    filesDock_ =
        makePanelDock(QStringLiteral("Files"), QStringLiteral("filesDock"), filesPage);

    dashboardPanel_ = new DashboardPanel(this);
    dashboardPanel_->setObjectName(QStringLiteral("dashboardPanel"));
    dashboardPanel_->setEditorAvailable(true);
    dashboardDock_ =
        makePanelDock(QStringLiteral("Dashboard"), QStringLiteral("dashboardDock"), dashboardPanel_);
    dashboardServer_ = new platform::DashboardServer(this);
    dashboardServer_->setStateProvider([this] { return dashboardEditorState(); });
    dashboardServer_->setApplyHandler(
        [this](const core::json& configValue, std::string* error) {
            return applyDashboardEditorConfig(configValue, error);
        });
    dashboardServer_->setLearnHandler(
        [this](uint64_t controlId, int cellIndex) {
            startDashboardMidiLearn(controlId, cellIndex);
        });
    connect(dashboardPanel_, &DashboardPanel::layoutSelected, this, [this](quint64 layoutId) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (comp_.dashboard_panel.findLayout(layoutId)) {
                comp_.dashboard_panel.active_layout = layoutId;
                normalizeDashboardConfig(comp_.dashboard_panel);
            }
        }
        syncDashboardPanel();
    });
    connect(dashboardPanel_, &DashboardPanel::controlValueEdited, this,
            [this](quint64 id, int cellIndex, float value) {
                handleDashboardControlValue(id, cellIndex, value);
            });
    connect(dashboardPanel_, &DashboardPanel::matrixPressed, this,
            [this](quint64 id, int cellIndex) {
                std::vector<core::DashboardMatrixTarget> targets;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    if (const core::DashboardControl* control =
                            comp_.dashboard_panel.findControl(id)) {
                        if (cellIndex >= 0 &&
                            cellIndex < static_cast<int>(control->cells.size()))
                            targets = control->cells[static_cast<size_t>(cellIndex)].actions;
                    }
                }
                if (!targets.empty()) triggerCells(targets);
            });
    connect(dashboardPanel_, &DashboardPanel::controlContextMenuRequested, this,
            [this](quint64 id, int cellIndex, QPoint globalPos) {
                showDashboardControlMenu(static_cast<uint64_t>(id), cellIndex, globalPos);
            });
    connect(dashboardPanel_, &DashboardPanel::editInBrowserRequested, this,
            &MainWindow::openDashboardEditor);
    connect(dashboardPanel_, &DashboardPanel::performanceModeToggled, this,
            &MainWindow::setDashboardPerformanceMode);

    // Group and Effects are still placeholders. Keeping the docks alive lets old layouts
    // and the float test hook reach them, but they must stay out of sight: a parented
    // QDockWidget that is never added to the main window paints itself over the menu bar.
    groupDock_->hide();
    effectsDock_->hide();

    // --- status bar ---
    status_ = new QLabel(QStringLiteral("Ready"), this);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusBar()->addWidget(status_, 1);
    auto* hints = new QLabel(
        QStringLiteral("1-9 columns  Â·  click triggers  Â·  double-click clip to edit  Â·  "
                       "Live: edits go to output  Â·  Studio: Take (Ctrl+Enter) sends preview to "
                       "program  Â·  right-click empty cell to add a source"),
        this);
    ui::applyStoredStyle(hints, QStringLiteral("color:#6E6E73;font-size:10px;"));
    statusBar()->addPermanentWidget(hints);
    fpsLabel_ = new QLabel(QStringLiteral("- fps"), this);
    fpsLabel_->setFixedWidth(48);
    fpsLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui::applyStoredStyle(fpsLabel_, QStringLiteral("color:#6E6E73;font-size:10px;"));
    statusBar()->addPermanentWidget(fpsLabel_);
    if (perf::perf().hudEnabled()) {
        perfLabel_ = new QLabel(QStringLiteral("PERF -"), this);
        perfLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ui::applyStoredStyle(perfLabel_, QStringLiteral("color:#6E6E73;font-size:10px;"));
        statusBar()->addPermanentWidget(perfLabel_);
    }

    // --- preview/output sources ---
#if defined(RONA_HAVE_OBS)
    // One composition for the whole project. Both monitors present the same composed frame,
    // so they can never disagree; the transform gizmo is an overlay drawn by the monitor
    // that owns the edit surface.
    obs_data_t* settings = obs_data_create();
    obs_data_set_int(settings, "width", comp_.width);
    obs_data_set_int(settings, "height", comp_.height);
    previewSource_ = obs_source_create_private("rona_composition", "Composition", settings);
    obs_data_release(settings);

    for (PreviewDisplay* display : {clipPreview_, preview_}) {
        display->setSource(previewSource_);
        display->setCompositionSize(comp_.width, comp_.height);
    }
    clipPreview_->setTransformEditing(false);
    preview_->setTransformEditing(false);
    preview_->setFitMode(core::FitMode::Fit);
    clipPreview_->setFitMode(core::FitMode::Fit);
    preview_->setOnFitModeChanged([this] { syncCanvasSize(); });
    if (preview_) preview_->setMonitorFitMenu(false);
    if (clipPreview_) {
        clipPreview_->setClipTransformMenu(true);
        clipPreview_->setClipFitModeProvider([this] { return previewClipFit(); });
        clipPreview_->setOnClipFitMode([this](core::FitMode mode) { setPreviewClipFit(mode); });
    }

    auto wireTransform = [this](PreviewDisplay* display) {
        display->setTransformHandlers(
            [this](const QPointF& point, Qt::KeyboardModifiers modifiers,
                   Qt::MouseButton button) { transformPress(point, modifiers, button); },
            [this](const QPointF& point, Qt::KeyboardModifiers modifiers, Qt::MouseButton) {
                transformMove(point, modifiers);
            },
            [this](const QPointF& point, Qt::KeyboardModifiers, Qt::MouseButton) {
                transformRelease(point);
            });
    };
    wireTransform(clipPreview_);
    wireTransform(preview_);

    // Lazy editor panels: only build MIDI/Audio context while their tab is actually shown.
    if (clipDock_) {
        connect(clipDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (visible) rebuildInspector();
        });
    }
    if (midiClipDock_) {
        connect(midiClipDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (visible && midiClipPanel_) refreshMidiClipPanel();
        });
    }
    if (audioClipDock_) {
        connect(audioClipDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
            if (visible && audioClipPanel_) refreshAudioClipPanel();
        });
    }

    setStudioMode(studioMode_);
#endif

    // --- View menu and layout defaults ---
    auto* panelsMenu = viewMenu->addMenu(QStringLiteral("Panels"));
    for (QDockWidget* dock :
         {mixerDock_, previewDock_, programDock_, compositionDock_, layerDock_, clipDock_,
          midiClipDock_, audioClipDock_, sourcesDock_, effectsDock_, filesDock_, dashboardDock_}) {
        if (!dock) continue;
        dock->toggleViewAction()->setText(dock->windowTitle());
        panelsMenu->addAction(dock->toggleViewAction());
    }
    auto* themeMenu = viewMenu->addMenu(QStringLiteral("Theme"));
    themeMenu->setObjectName(QStringLiteral("ronaThemeMenu"));
    auto* themeGroup = new QActionGroup(this);
    themeGroup->setExclusive(true);
    const QString activeTheme = ui::currentThemeId();
    const auto& themes = ui::availableThemes();
    for (size_t i = 0; i < themes.size(); ++i) {
        const QString id = QString::fromLatin1(themes[i].id);
        const QString label = (i == 0)
                                  ? QStringLiteral("%1 (Default)")
                                        .arg(QString::fromLatin1(themes[i].name))
                                  : QString::fromLatin1(themes[i].name);
        QPixmap swatch(12, 12);
        swatch.fill(Qt::transparent);
        {
            QPainter p(&swatch);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(QLatin1String(themes[i].accentHex)));
            p.drawEllipse(QPointF(6.0, 6.0), 4.5, 4.5);
        }
        QAction* act = themeMenu->addAction(QIcon(swatch), label);
        act->setCheckable(true);
        act->setData(id);
        act->setChecked(id.compare(activeTheme, Qt::CaseInsensitive) == 0);
        themeGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, id] { applyAppTheme(id); });
    }
    studioAction_ = viewMenu->addAction(QStringLiteral("Studio mode"));
    studioAction_->setCheckable(true);
    studioAction_->setChecked(studioMode_);
    connect(studioAction_, &QAction::toggled, this, [this](bool on) { setStudioMode(on); });
    viewMenu->addSeparator();
    auto* safeAreaAction = viewMenu->addAction(QStringLiteral("Safe Area Guide"));
    safeAreaAction->setCheckable(true);
    connect(safeAreaAction, &QAction::toggled, this, [this](bool on) {
        if (clipPreview_) clipPreview_->setShowSafeArea(on);
        if (preview_) preview_->setShowSafeArea(on);
    });
    viewMenu->addSeparator();
    dashboardPerformanceAction_ = viewMenu->addAction(QStringLiteral("Dashboard Performance Mode"));
    dashboardPerformanceAction_->setObjectName(QStringLiteral("dashboardPerformanceAction"));
    dashboardPerformanceAction_->setCheckable(true);
    dashboardPerformanceAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    connect(dashboardPerformanceAction_, &QAction::triggered, this,
            [this](bool on) { setDashboardPerformanceMode(on); });
    auto* reset = viewMenu->addAction(QStringLiteral("Reset layout"));
    connect(reset, &QAction::triggered, this, &MainWindow::resetLayout);
    viewMenu->addSeparator();
    auto* aboutAction = viewMenu->addAction(QStringLiteral("About RONA..."));
    aboutAction->setObjectName(QStringLiteral("aboutRonaAction"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAboutSplash);

    rebuildGrid();
    applyDefaultDockLayout();
    applyDefaultSizes();
    restoreLayout();
    // Layouts saved before the Effects panel existed do not know its dock; keep it in the
    // Sources tab group so the browser is always one click away.
    if (effectsDock_ && sourcesDock_) {
        tabifyDockWidget(sourcesDock_, effectsDock_);
        if (filesDock_) tabifyDockWidget(effectsDock_, filesDock_);
        effectsDock_->show();
    }
    if (midiClipDock_ && clipDock_) {
        if (!midiClipDock_->isFloating() &&
            dockWidgetArea(midiClipDock_) == Qt::NoDockWidgetArea) {
            tabifyDockWidget(clipDock_, midiClipDock_);
        }
        midiClipDock_->show();
    }
    if (audioClipDock_ && midiClipDock_) {
        if (!audioClipDock_->isFloating() &&
            dockWidgetArea(audioClipDock_) == Qt::NoDockWidgetArea) {
            tabifyDockWidget(midiClipDock_, audioClipDock_);
        }
        audioClipDock_->show();
    }
    // Layouts saved before the monitors were split do not know these docks.
    if (previewDock_) previewDock_->show();
    if (programDock_) programDock_->show();
    if (dashboardDock_) {
        if (!dashboardDock_->isFloating() &&
            dockWidgetArea(dashboardDock_) == Qt::NoDockWidgetArea) {
            addDockWidget(Qt::BottomDockWidgetArea, dashboardDock_);
        }
        if (!layoutRestored_) dashboardDock_->show();
    }
    syncDashboardPanel();
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    // If a monitor is reparented (dock move, tab change, float) its native window can be
    // recreated. Rebuild that monitor's swap chain after the layout has settled instead of
    // leaving a display attached to the old window.
    auto restartMonitors = [this] {
        if (clipPreview_) clipPreview_->restartDisplay();
        if (preview_) preview_->restartDisplay();
    };
    QTimer::singleShot(0, this, restartMonitors);
    // Docks are still settling after the first layout pass; recreate once more when the
    // window geometry is final so the swap chains match the real monitor size.
    QTimer::singleShot(600, this, restartMonitors);
    for (QDockWidget* dock : {previewDock_, programDock_}) {
        if (!dock) continue;
        connect(dock, &QDockWidget::dockLocationChanged, this,
                [restartMonitors](Qt::DockWidgetArea) {
                    QTimer::singleShot(0, restartMonitors);
                });
        connect(dock, &QDockWidget::topLevelChanged, this, [restartMonitors](bool) {
            QTimer::singleShot(0, restartMonitors);
        });
        connect(dock, &QDockWidget::visibilityChanged, this, [restartMonitors](bool visible) {
            if (visible) QTimer::singleShot(0, restartMonitors);
        });
    }
    if (qEnvironmentVariableIsSet("RONA_REF_LAYOUT")) {
        resize(1911, 1002);
        resizeDocks({mixerDock_}, {1240}, Qt::Horizontal);
        resizeDocks({previewDock_, programDock_}, {660, 660}, Qt::Horizontal);
        resizeDocks({compositionDock_}, {318}, Qt::Vertical);
    }
    if (qEnvironmentVariableIsSet("RONA_DASHBOARD_EDITOR")) {
        QTimer::singleShot(1200, this, [this] {
            if (!dashboardServer_) return;
            QString error;
            if (dashboardServer_->start(&error)) {
                std::fprintf(stderr, "rona-dashboard-editor=%s\n",
                             dashboardServer_->url().toUtf8().constData());
                std::fflush(stderr);
            } else {
                std::fprintf(stderr, "rona-dashboard-editor failed: %s\n",
                             error.toUtf8().constData());
            }
        });
    }
}

void MainWindow::applyDefaultSizes() {
    const bool reference = qEnvironmentVariableIsSet("RONA_REF_LAYOUT");
    resizeDocks({mixerDock_}, {reference ? 1240 : 1220}, Qt::Horizontal);
    resizeDocks({previewDock_, programDock_}, {reference ? 660 : 640, reference ? 660 : 640},
                Qt::Horizontal);
    resizeDocks({compositionDock_}, {318}, Qt::Vertical);
    resizeDocks({previewDock_, programDock_, sourcesDock_},
                {reference ? 340 : 330, reference ? 340 : 330, 220}, Qt::Vertical);
    if (dashboardDock_) resizeDocks({dashboardDock_}, {reference ? 260 : 260}, Qt::Vertical);
    resize(reference ? 1911 : 1900, reference ? 1002 : 990);
}

void MainWindow::applyDefaultDockLayout() {
    const QList<QDockWidget*> docks = {mixerDock_,       previewDock_,  programDock_,
                                       compositionDock_, layerDock_,    clipDock_,
                                       midiClipDock_,    audioClipDock_, sourcesDock_,
                                       effectsDock_,     filesDock_,    dashboardDock_};
    for (QDockWidget* dock : docks) {
        if (!dock) continue;
        dock->setFloating(false);
        removeDockWidget(dock);
    }

    addDockWidget(Qt::LeftDockWidgetArea, mixerDock_);
    addDockWidget(Qt::LeftDockWidgetArea, compositionDock_);
    splitDockWidget(mixerDock_, compositionDock_, Qt::Vertical);
    addDockWidget(Qt::LeftDockWidgetArea, layerDock_);
    addDockWidget(Qt::LeftDockWidgetArea, clipDock_);
    addDockWidget(Qt::LeftDockWidgetArea, midiClipDock_);
    addDockWidget(Qt::LeftDockWidgetArea, audioClipDock_);
    tabifyDockWidget(compositionDock_, layerDock_);
    tabifyDockWidget(layerDock_, clipDock_);
    tabifyDockWidget(clipDock_, midiClipDock_);
    tabifyDockWidget(midiClipDock_, audioClipDock_);

    addDockWidget(Qt::RightDockWidgetArea, previewDock_);
    addDockWidget(Qt::RightDockWidgetArea, programDock_);
    splitDockWidget(previewDock_, programDock_, Qt::Vertical);
    addDockWidget(Qt::RightDockWidgetArea, sourcesDock_);
    splitDockWidget(programDock_, sourcesDock_, Qt::Vertical);
    tabifyDockWidget(sourcesDock_, effectsDock_);
    tabifyDockWidget(effectsDock_, filesDock_);

    if (dashboardDock_) {
        addDockWidget(Qt::BottomDockWidgetArea, dashboardDock_);
    }

    for (QDockWidget* dock : docks)
        if (dock) dock->show();
    compositionDock_->raise();
    sourcesDock_->raise();
    refreshDockHeaders();
}

void MainWindow::showPanelDock(QDockWidget* dock) {
    if (!dock) return;
    dock->show();
    dock->raise();
    if (dock == midiClipDock_ && midiClipPanel_) refreshMidiClipPanel();
    else if (dock == audioClipDock_ && audioClipPanel_) refreshAudioClipPanel();
    if (dockHeaderTimer_) dockHeaderTimer_->start();
}

void MainWindow::refreshSourceList() {
    if (!sourceList_) return;
    sourceList_->clear();

    auto makeSection = [this](const QString& title) {
        auto* item = new QTreeWidgetItem(sourceList_);
        item->setText(0, title);
        item->setData(0, SourceKindRole, QStringLiteral("section"));
        item->setFlags(Qt::ItemIsEnabled);
        item->setFirstColumnSpanned(true);
        QFont font = item->font(0);
        font.setBold(true);
        item->setFont(0, font);
        item->setForeground(0, ui::themedColor("#7E8A86"));
        return item;
    };
    auto makeSubGroup = [](QTreeWidgetItem* parent, const QString& title) {
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, title);
        item->setData(0, SourceKindRole, QStringLiteral("section"));
        item->setFlags(Qt::ItemIsEnabled);
        item->setFirstColumnSpanned(true);
        QFont font = item->font(0);
        font.setBold(true);
        item->setFont(0, font);
        item->setForeground(0, ui::themedColor("#80FFD2"));
        return item;
    };
    auto makeRow = [](QTreeWidgetItem* parent, const QString& text, const QString& kind,
                      const QString& token, const QString& tip) {
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, text);
        item->setData(0, SourceKindRole, kind);
        item->setData(0, SourceTokenRole, token);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        if (!tip.isEmpty()) item->setToolTip(0, tip);
        return item;
    };
    auto populateSectionFamilies = [&](QTreeWidgetItem* parent, const char* secName) {
        for (const core::SourceFamily& family : core::sourceFamilies()) {
            if (family.section != secName) continue;
            const QString familyId = QString::fromStdString(family.id);
            auto* familyItem = makeRow(parent, QString::fromStdString(family.name),
                                       QStringLiteral("family"),
                                       QStringLiteral("family:") + familyId,
                                       QStringLiteral("Double-click to add the default preset"));
            QFont font = familyItem->font(0);
            font.setWeight(QFont::DemiBold);
            familyItem->setFont(0, font);
            for (const core::SourceFamilyPreset& entry : family.presets) {
                const QString presetId = QString::fromStdString(entry.id);
                makeRow(familyItem, QString::fromStdString(entry.name), QStringLiteral("preset"),
                        QStringLiteral("family:") + familyId + QLatin1Char('/') + presetId,
                        QStringLiteral("Preset of %1").arg(QString::fromStdString(family.name)));
            }
        }
    };

    // 0. DAW MIDI Clips (work directly on Layer / VST Track without opening Node Editor).
    QTreeWidgetItem* midiSection = makeSection(QStringLiteral("MIDI CLIPS (DAW TRACK)"));
    makeRow(midiSection, QStringLiteral("Empty MIDI Clip"), QStringLiteral("source"),
            QStringLiteral("midi_clip:empty"),
            QStringLiteral("Create an empty Piano Roll / Drum MIDI Clip on the Layer Track"));
    makeRow(midiSection, QStringLiteral("Random Drum Groove"), QStringLiteral("source"),
            QStringLiteral("midi_clip:drum"),
            QStringLiteral("Generate a multi-role 16th drum MIDI Clip for the Layer Track"));
    makeRow(midiSection, QStringLiteral("Random Bassline Clip"), QStringLiteral("source"),
            QStringLiteral("midi_clip:bassline"),
            QStringLiteral("Generate a scale-locked Bassline MIDI Clip for the Layer Track"));
    makeRow(midiSection, QStringLiteral("Random Pad Chords"), QStringLiteral("source"),
            QStringLiteral("midi_clip:pad"),
            QStringLiteral("Generate voice-led diatonic Pad Chords for the Layer Track"));
    makeRow(midiSection, QStringLiteral("Random Melody Motif"), QStringLiteral("source"),
            QStringLiteral("midi_clip:melody"),
            QStringLiteral("Generate a melodic motif MIDI Clip for the Layer Track"));
    midiSection->setExpanded(true);

    // 1. Audio Visual sources (MIDI instruments / sound-producing audiovisual graphs),
    // organized into Beat / Drum, Bassline, and Melody sub-groups.
    QTreeWidgetItem* audioVisual = makeSection(QStringLiteral("AUDIO VISUAL"));
    struct AvGroupDef {
        const char* section;
        const char* label;
    };
    static constexpr AvGroupDef kAvGroups[3] = {
        {"av_drum", "Beat / Drum"},
        {"av_bassline", "Bassline"},
        {"av_melody", "Melody"},
    };
    for (const AvGroupDef& grp : kAvGroups) {
        QTreeWidgetItem* sub = makeSubGroup(audioVisual, QString::fromLatin1(grp.label));
        populateSectionFamilies(sub, grp.section);
        sub->setExpanded(true);
    }
    audioVisual->setExpanded(true);

    // 2. Pure Video generators, grouped as family -> presets.
    QTreeWidgetItem* video = makeSection(QStringLiteral("VIDEO SOURCES"));
    populateSectionFamilies(video, "video");
    video->setExpanded(true);

    QTreeWidgetItem* capture = makeSection(QStringLiteral("CAPTURE DEVICES"));
    static const char* kCapture[] = {platform_sources::kCamera, platform_sources::kAudioInput,
                                     "window_capture", platform_sources::kMonitorCapture,
                                     "game_capture"};
    for (const char* id : kCapture) {
        QString label = QString::fromLatin1(id);
        for (const CuratedSource& entry : kCuratedSources)
            if (QLatin1String(entry.id) == QLatin1String(id))
                label = QString::fromLatin1(entry.label);
        makeRow(capture, label, QStringLiteral("source"), QString::fromLatin1(id), QString());
    }
    capture->setExpanded(true);

    QTreeWidgetItem* other = makeSection(QStringLiteral("OTHER SOURCES"));
    for (const char* id : {"browser_source", "rona_nodes"}) {
        QString label = QString::fromLatin1(id);
        for (const CuratedSource& entry : kCuratedSources)
            if (QLatin1String(entry.id) == QLatin1String(id))
                label = QString::fromLatin1(entry.label);
        makeRow(other, label, QStringLiteral("source"), QString::fromLatin1(id), QString());
    }
    other->setExpanded(true);

    QTreeWidgetItem* mine = makeSection(QStringLiteral("MY SOURCES"));
    const auto presets = core::loadUserPresets(Paths::presetsDir().toStdString());
    if (presets.empty()) {
        auto* hint = new QTreeWidgetItem(mine);
        hint->setText(0, QStringLiteral("Save a Website or Nodes clip as a preset"));
        hint->setFlags(Qt::NoItemFlags);
        hint->setForeground(0, ui::themedColor("#5E6A66"));
    } else {
        for (const core::UserSourcePreset& preset : presets) {
            const QString engine = QString::fromStdString(preset.engine);
            auto* item = makeRow(mine, QString::fromStdString(preset.name),
                                 QStringLiteral("user"),
                                 QStringLiteral("user:") + QString::fromStdString(preset.key),
                                 engine == QStringLiteral("website")
                                     ? QStringLiteral("Saved code page")
                                     : QStringLiteral("Saved node graph"));
        }
    }
    mine->setExpanded(true);

    filterSourceTree(sourceSearch_ ? sourceSearch_->text() : QString());
}

void MainWindow::updateDockDropBand(QDockWidget* dock, const QPoint& globalPos) {
    if (!dock || !dockDropBand_) return;
    QRect band;
    bool overSelf =
        (dock->isVisible() && dock->rect().contains(dock->mapFromGlobal(globalPos)));
    if (dragTabBar_ && dragTabBar_->isVisible() &&
        dragTabBar_->rect().contains(dragTabBar_->mapFromGlobal(globalPos)))
        overSelf = true;

    if (!overSelf) {
        QDockWidget* target = nullptr;
        for (QDockWidget* candidate : findChildren<QDockWidget*>()) {
            if (!candidate || candidate == dock || candidate->isFloating() ||
                !candidate->isVisible())
                continue;
            if (candidate->rect().contains(candidate->mapFromGlobal(globalPos))) {
                target = candidate;
                break;
            }
        }
        if (target) {
            band = QRect(target->mapTo(this, QPoint(0, 0)), target->size());
        } else if (rect().contains(mapFromGlobal(globalPos))) {
            const QPoint local = mapFromGlobal(globalPos);
            const int distances[4] = {local.x(), width() - local.x(), local.y(),
                                      height() - local.y()};
            int nearest = 0;
            for (int i = 1; i < 4; ++i)
                if (distances[i] < distances[nearest]) nearest = i;
            switch (nearest) {
                case 0: band = QRect(0, 0, width() / 4, height()); break;
                case 1: band = QRect(width() * 3 / 4, 0, width() / 4, height()); break;
                case 2: band = QRect(0, 0, width(), height() / 4); break;
                default: band = QRect(0, height() * 3 / 4, width(), height() / 4); break;
            }
        }
    }

    if (band.isNull()) {
        dockDropBand_->hide();
    } else {
        dockDropBand_->setGeometry(band);
        dockDropBand_->show();
    }
}

void MainWindow::finishDockTabDrag(QDockWidget* dock, const QPoint& globalPos) {
    if (!dock) return;
    if (!rect().contains(mapFromGlobal(globalPos))) {
        // Released outside the window: float it there. The native title bar comes back so
        // the window can be moved and docked again.
        QPoint target = globalPos - QPoint(dock->width() / 2, 12);
        if (QScreen* screen = QGuiApplication::screenAt(globalPos)) {
            const QRect area = screen->availableGeometry();
            target.setX(std::clamp(target.x(), area.left(),
                                   std::max(area.left(), area.right() - dock->width() + 1)));
            target.setY(std::clamp(target.y(), area.top(),
                                   std::max(area.top(), area.bottom() - dock->height() + 1)));
        }
        dock->setFloating(true);
        dock->setTitleBarWidget(nullptr);
        dock->move(target);
        dock->show();
        dock->raise();
        refreshDockHeaders();
        return;
    }

    bool overSelf =
        (dock->isVisible() && dock->rect().contains(dock->mapFromGlobal(globalPos)));
    if (dragTabBar_ && dragTabBar_->isVisible() &&
        dragTabBar_->rect().contains(dragTabBar_->mapFromGlobal(globalPos)))
        overSelf = true;
    if (overSelf) return;

    QDockWidget* target = nullptr;
    for (QDockWidget* candidate : findChildren<QDockWidget*>()) {
        if (!candidate || candidate == dock || candidate->isFloating() ||
            !candidate->isVisible())
            continue;
        if (candidate->rect().contains(candidate->mapFromGlobal(globalPos))) {
            target = candidate;
            break;
        }
    }

    if (target) {
        const Qt::DockWidgetArea area = dockWidgetArea(target);
        if (area != Qt::NoDockWidgetArea) {
            addDockWidget(area, dock);
            tabifyDockWidget(target, dock);
            dock->show();
            dock->raise();
            refreshDockHeaders();
            return;
        }
    }

    const QPoint local = mapFromGlobal(globalPos);
    const int distances[4] = {local.x(), width() - local.x(), local.y(),
                              height() - local.y()};
    int nearest = 0;
    for (int i = 1; i < 4; ++i)
        if (distances[i] < distances[nearest]) nearest = i;
    static const Qt::DockWidgetArea kAreas[4] = {
        Qt::LeftDockWidgetArea, Qt::RightDockWidgetArea, Qt::TopDockWidgetArea,
        Qt::BottomDockWidgetArea};
    addDockWidget(kAreas[nearest], dock);
    dock->show();
    dock->raise();
    refreshDockHeaders();
}

static int g_dockRefreshCount = 0;
static int g_statusSetCount = 0;

void MainWindow::refreshDockHeaders() {
    if (!compositionDock_) return;
    const QList<QDockWidget*> docks = {previewDock_,     programDock_,    compositionDock_,
                                       layerDock_,       clipDock_,       midiClipDock_,
                                       audioClipDock_,   sourcesDock_,    filesDock_,
                                       groupDock_,       effectsDock_};
    uint64_t topologyHash = 1469598103934665603ull;
    for (QDockWidget* dock : docks) {
        uint64_t state = 0;
        if (dock) {
            const bool floating = dock->isFloating();
            const int tabCount = floating ? 0 : tabifiedDockWidgets(dock).size();
            const bool hasTitle = dock->titleBarWidget() != nullptr;
            state = (floating ? 1ull : 0ull) | (dock->isVisible() ? 2ull : 0ull) |
                    (hasTitle ? 4ull : 0ull) | (static_cast<uint64_t>(tabCount) << 4);
        }
        topologyHash ^= state + 0x9e3779b97f4a7c15ull;
        topologyHash *= 1099511628211ull;
    }
    static uint64_t s_lastTopologyHash = 0;
    if (topologyHash == s_lastTopologyHash) return;
    s_lastTopologyHash = topologyHash;

    ++g_dockRefreshCount;
    // Walk the tab bars once, not once per dock.
    const QList<QTabBar*> tabBars = findChildren<QTabBar*>();
    for (QDockWidget* dock : docks) {
        if (!dock) continue;
        // Membership must come from the dock, not the tab text: the left inspector has a
        // "Composition" tab while the program monitor is also called Composition.
        const bool tabbed = !dock->isFloating() && !tabifiedDockWidgets(dock).isEmpty();
        if (tabbed) {
            for (QTabBar* bar : tabBars) {
                if (!bar || !bar->isVisible() ||
                    bar->metaObject()->className() != QLatin1String("QMainWindowTabBar"))
                    continue;
                bool ownsTab = false;
                for (int i = 0; i < bar->count(); ++i) {
                    if (bar->tabText(i) == dock->windowTitle()) {
                        ownsTab = true;
                        break;
                    }
                }
                if (!ownsTab) continue;
                // Resolume panel headers share the width evenly; Qt docks default to
                // content-width tabs, which leaves a long empty strip.
                bar->setExpanding(true);
                bar->setElideMode(Qt::ElideNone);
                break;
            }
        }
        QWidget* current = dock->titleBarWidget();
        if (tabbed) {
            if (!current) {
                auto* empty = new QWidget(dock);
                empty->setFixedHeight(0);
                dock->setTitleBarWidget(empty);
                dock->setProperty("ronaTitleStyled", false);
            }
        } else if (current) {
            dock->setTitleBarWidget(nullptr);
            // setStyleSheet re-polishes the whole dock subtree. Doing that on every layout
            // request (which the status bar tick triggers) burned a full core, so style the
            // title once and remember it.
            if (!dock->property("ronaTitleStyled").toBool()) {
                styleDockTitle(dock);
                dock->setProperty("ronaTitleStyled", true);
            }
        }
    }
}

bool MainWindow::clipPanelVisible() const { return clipDock_ && clipDock_->isVisible(); }

void MainWindow::saveLayout() {
    static constexpr int kLayoutStateVersion = 5;
    QSettings settings(QString::fromStdString(
                           (std::filesystem::path(rona::Paths::settingsDir().toStdString()) /
                            "layout.ini")
                               .string()),
                       QSettings::IniFormat);
    settings.setValue(QStringLiteral("geometry"), saveGeometry());
    settings.setValue(QStringLiteral("stateVersion"), kLayoutStateVersion);
    settings.setValue(QStringLiteral("state"), saveState(kLayoutStateVersion));
}

void MainWindow::restoreLayout() {
    static constexpr int kLayoutStateVersion = 5;
    QSettings settings(QString::fromStdString(
                           (std::filesystem::path(rona::Paths::settingsDir().toStdString()) /
                            "layout.ini")
                               .string()),
                       QSettings::IniFormat);
    if (settings.contains(QStringLiteral("geometry")))
        restoreGeometry(settings.value(QStringLiteral("geometry")).toByteArray());
    if (settings.contains(QStringLiteral("state"))) {
        const QByteArray state = settings.value(QStringLiteral("state")).toByteArray();
        // Older layout files predate the per-panel docks; restoring them would hide the
        // new panels, so fall back to the factory arrangement.
        if (restoreState(state, kLayoutStateVersion)) layoutRestored_ = true;
    }
    refreshDockHeaders();
}

void MainWindow::resetLayout() {
    QSettings settings(QString::fromStdString(
                           (std::filesystem::path(rona::Paths::settingsDir().toStdString()) /
                            "layout.ini")
                               .string()),
                       QSettings::IniFormat);
    settings.remove(QStringLiteral("geometry"));
    settings.remove(QStringLiteral("state"));
    settings.remove(QStringLiteral("stateVersion"));
    applyDefaultDockLayout();
    applyDefaultSizes();
    layoutRestored_ = false;
}

void MainWindow::showAboutSplash() {
    if (aboutSplash_) {
        aboutSplash_->raise();
        aboutSplash_->activateWindow();
        return;
    }
    QScreen* target = QGuiApplication::screenAt(mapToGlobal(rect().center()));
    auto* screen = new SplashScreen(nullptr, target);
    screen->setAttribute(Qt::WA_DeleteOnClose, true);
    screen->setAboutMode(true);
    screen->setStartupStatus(QStringLiteral("Tentang RONA AV Sequencer"));
    // The about window keeps the live update card of the startup splash.
    auto* checker = new UpdateChecker(screen);
    QObject::connect(checker, &UpdateChecker::infoChanged, screen,
                     [screen](const UpdateInfo& info) { screen->setUpdateInfo(info); });
    screen->show();
    screen->raise();
    screen->activateWindow();
    checker->check();
    aboutSplash_ = screen;
}


void MainWindow::closeEvent(QCloseEvent* event) {
    // Outputs are separate top-level windows; close them first or the app would stay alive
    // with nothing but the program on screen.
    closeAllOutputs();
    saveLayout();
    QMainWindow::closeEvent(event);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    // The monitors keep their 16:9 aspect and the edge indicators track the scroll viewport;
    // both used to wait for the 30 Hz UI tick, which made resize feel laggy and left the
    // Layer Control with a gap below the deck bar. Refresh them on the resize event itself.
    updateMonitorAspect();
    updateEdgeIndicators();
    if (dockHeaderTimer_) dockHeaderTimer_->start();

    // When the window grows, the vertical split hands the Layer Control extra height. Snap
    // it back to its content height (only when it is clearly too tall) so the deck bar keeps
    // hugging the last clip row and the inspector keeps the freed space.
    if (mixerContentHeight_ > 0 && mixerDock_ && !mixerDock_->isFloating() &&
        mixerDock_->height() > mixerContentHeight_ + 30) {
        if (!mixerSnapTimer_) {
            mixerSnapTimer_ = new QTimer(this);
            mixerSnapTimer_->setSingleShot(true);
            mixerSnapTimer_->setInterval(80);
            connect(mixerSnapTimer_, &QTimer::timeout, this, [this] {
                if (!mixerDock_ || mixerDock_->isFloating() || mixerContentHeight_ <= 0) return;
                if (mixerDock_->height() <= mixerContentHeight_ + 30) return;
                int chrome = mixerDock_->height();
                if (mixerDock_->widget()) chrome -= mixerDock_->widget()->height();
                if (chrome <= 0 || chrome > 60) chrome = 26;
                resizeDocks({mixerDock_}, {mixerContentHeight_ + chrome}, Qt::Vertical);
            });
        }
        mixerSnapTimer_->start();
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    // A docked panel shows only its tab, so the tab itself is the drag handle. Dragging a
    // tab moves that panel to another dock area (tabifying with the dock under the cursor)
    // or floats it when released outside the window.
    if (auto* bar = qobject_cast<QTabBar*>(watched);
        bar && bar->metaObject()->className() == QLatin1String("QMainWindowTabBar")) {
        const auto dockForTab = [this](const QString& title) -> QDockWidget* {
            for (QDockWidget* dock : findChildren<QDockWidget*>()) {
                if (!dock || dock->isFloating()) continue;
                if (dock->windowTitle() == title) return dock;
            }
            return nullptr;
        };
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                const int index = bar->tabAt(mouse->position().toPoint());
                dragTabBar_ = bar;
                dragTabDock_ = index >= 0 ? dockForTab(bar->tabText(index)) : nullptr;
                dragTabPress_ = mouse->globalPosition().toPoint();
                dragTabActive_ = false;
            }
        } else if (event->type() == QEvent::MouseMove && watched == dragTabBar_ &&
                   dragTabDock_) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->buttons() & Qt::LeftButton) {
                const QPoint global = mouse->globalPosition().toPoint();
                if (!dragTabActive_ &&
                    (global - dragTabPress_).manhattanLength() >=
                        QApplication::startDragDistance()) {
                    dragTabActive_ = true;
                    if (!dockDropBand_) {
                        dockDropBand_ = new QRubberBand(QRubberBand::Rectangle, this);
                        ui::applyStoredStyle(dockDropBand_, 
                            QStringLiteral("QRubberBand{border:2px solid #80FFD2;"
                                           "background:rgba(128,255,210,26);}"));
                    }
                }
                if (dragTabActive_) {
                    updateDockDropBand(dragTabDock_, global);
                    return true;
                }
            }
        } else if (event->type() == QEvent::MouseButtonRelease && watched == dragTabBar_) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            QDockWidget* dock = dragTabDock_;
            const bool dragged = dragTabActive_ && dock != nullptr;
            const QPoint global = mouse->globalPosition().toPoint();
            if (dragged) finishDockTabDrag(dock, global);
            dragTabDock_ = nullptr;
            dragTabBar_ = nullptr;
            dragTabActive_ = false;
            if (dockDropBand_) dockDropBand_->hide();
            if (dragged) return true;
        }
    }
    if (event->type() == QEvent::Wheel) {
        auto* wheel = static_cast<QWheelEvent*>(event);
        auto* widget = qobject_cast<QWidget*>(watched);
        // Shift + wheel over the clip grid scrolls horizontally across columns.
        if (widget && bodyScroll_ && (wheel->modifiers() & Qt::ShiftModifier) &&
            (widget == bodyScroll_ || bodyScroll_->isAncestorOf(widget)) &&
            widget->metaObject()->className() != QLatin1String("rona::ui::MiniFader")) {
            if (QScrollBar* hbar = bodyScroll_->horizontalScrollBar()) {
                const int delta = wheel->angleDelta().y() != 0 ? wheel->angleDelta().y()
                                                               : wheel->angleDelta().x();
                hbar->setValue(hbar->value() - delta);
                return true;
            }
        }
        // Any wheel inside the Clip inspector scrolls the panel; it must never change a
        // combo box or spin box value while mixing.
        if (widget && clipBody_ &&
            (widget == clipBody_ || clipBody_->isAncestorOf(widget))) {
            if (clipScroll_)
                QCoreApplication::sendEvent(clipScroll_->verticalScrollBar(), event);
            return true;
        }
        // In Composition and Layer panels, guard combo boxes and spin boxes from accidental
        // wheel changes unless the user explicitly clicked to focus the spin box.
        if (widget && (qobject_cast<QComboBox*>(widget) ||
                       (qobject_cast<QAbstractSpinBox*>(widget) && !widget->hasFocus()))) {
            return true;
        }
    }
    if (watched == this && event->type() == QEvent::LayoutRequest && dockHeaderTimer_)
        dockHeaderTimer_->start();
    if (watched == crossfader_ && event->type() == QEvent::MouseButtonDblClick) {
        crossfader_->setValue(50);
        return true;
    }
    if (watched == masterSlider_ && event->type() == QEvent::MouseButtonDblClick) {
        masterSlider_->setValue(100);
        return true;
    }
    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease ||
        event->type() == QEvent::Wheel || event->type() == QEvent::Drop) {
        ++uiActivityEpoch_;
    }
    if (event->type() == QEvent::MouseButtonRelease) {
        ++uiActivityEpoch_;
        // A drag is one undo step: commit once the gesture is over instead of per value.
        QTimer::singleShot(0, this, [this] { commitUndo(); });
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::clearAllLayers() {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    for (auto& rt : mix_.layers) {
        rt.active.reset();
        rt.clip_id = 0;
        rt.generation++;
        rt.active_deck = render::kNoActiveDeck;
        rt.queued.reset();
    }
    mix_.preview.clip.reset();
    mix_.preview.generation++;
    previewCell_.reset();
    mix_.activeColumn = -1;
    mix_.queuedColumn = -1;
    for (auto& error : errorColumn_) error.reset();
    refreshGrid();
    if (!liveMode_) render::takeProgram(mix_);
    applyPreviewSource();
}
LayerStrip* MainWindow::makeLayerStrip(int layer) {
    auto* strip = new LayerStrip(layer);

    auto edit = [this, layer](const std::function<void(core::Layer&)>& fn) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            fn(comp_.layers[layer]);
        }
    };

    connect(strip, &LayerStrip::selectRequested, this, [this, layer] { selectLayer(layer); });
    connect(strip, &LayerStrip::clearClicked, this, [this, layer] { clearLayer(layer); });
    connect(strip, &LayerStrip::bypassChanged, this, [this, layer, edit](bool on) {
        edit([on](core::Layer& l) { l.bypass = on; });
        refreshGrid();
    });
    connect(strip, &LayerStrip::soloChanged, this, [this, layer, edit](bool on) {
        edit([on](core::Layer& l) { l.solo = on; });
        refreshGrid();
    });
    connect(strip, &LayerStrip::blendChanged, this, [this, edit](int index) {
        edit([index](core::Layer& l) { l.blend = static_cast<core::BlendMode>(index); });
        refreshGrid();
    });
    connect(strip, &LayerStrip::masterChanged, this, [this, edit](int value) {
        edit([value](core::Layer& l) { l.master = static_cast<float>(value) / 100.0f; });
        refreshLayerPanel();
        refreshGrid();
    });
    connect(strip, &LayerStrip::audioChanged, this, [this, edit](int value) {
        edit([value](core::Layer& l) { l.volume = static_cast<float>(value) / 100.0f; });
        refreshLayerPanel();
        refreshGrid();
    });
    connect(strip, &LayerStrip::opacityChanged, this, [this, edit](int value) {
        edit([value](core::Layer& l) { l.opacity = static_cast<float>(value) / 100.0f; });
        refreshLayerPanel();
        refreshGrid();
    });
    connect(strip, &LayerStrip::crossfadeChanged, this, [this, edit](int side) {
        edit([side](core::Layer& l) { l.crossfade = static_cast<core::CrossfadeSide>(side); });
        refreshGrid();
    });
    connect(strip, &LayerStrip::transitionSecsChanged, this, [this, edit](float secs) {
        edit([secs](core::Layer& l) { l.transition_secs = secs; });
    });
    connect(strip, &LayerStrip::transitionBlendChanged, this, [this, edit](int index) {
        edit([index](core::Layer& l) {
            switch (index) {
                case 0: l.transition_blend.reset(); break;
                case 1: l.transition_blend = core::BlendMode::Normal; break;
                case 2: l.transition_blend = core::BlendMode::Add; break;
                case 3: l.transition_blend = core::BlendMode::Screen; break;
                case 4: l.transition_blend = core::BlendMode::Multiply; break;
                default: break;
            }
        });
        refreshGrid();
    });
    connect(strip, &LayerStrip::renameRequested, this,
            [this, layer](const QString& name) { renameLayerTo(layer, name); });
    connect(strip, &LayerStrip::colorChanged, this, [this, layer, edit](int color) {
        edit([color](core::Layer& l) { l.color = color; });
        refreshGrid();
    });
    connect(strip, &LayerStrip::layerMenuRequested, this,
            [this, layer](const QPoint& pos) { showLayerMenu(layer, pos); });
    connect(strip, &LayerStrip::syncToggled, this, [this, layer](bool) {
        syncLayerToTransport(layer);
    });
    connect(strip, &LayerStrip::gearClicked, this, [this, strip, layer] {
        showLayerMenu(layer, strip->mapToGlobal(QPoint(300, 22)));
    });
    connect(strip, &LayerStrip::autopilotClicked, this, [this, strip, layer] {
        showLayerAutopilotMenu(layer, strip->mapToGlobal(QPoint(346, 44)));
    });
    connect(strip, &LayerStrip::transportPrevious, this,
            [this, layer] { layerTransportStep(layer, -1); });
    connect(strip, &LayerStrip::transportNext, this,
            [this, layer] { layerTransportStep(layer, 1); });
    connect(strip, &LayerStrip::layerDropped, this,
            [this](int from, int to) { swapLayers(from, to); });
    connect(strip, &LayerStrip::transportPlayPause, this, [this, layer] {
        int active = -1;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer >= 0 && layer < static_cast<int>(mix_.layers.size()) &&
                render::runtimeActiveInCurrentDeck(mix_.layers[layer], comp_.current_deck))
                active = static_cast<int>(*mix_.layers[layer].active);
        }
        if (active >= 0) {
            trigger(layer, active);
            return;
        }
        int first = -1;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            const auto& clips = comp_.layers[layer].clips;
            for (int c = 0; c < static_cast<int>(clips.size()); ++c)
                if (clips[c]) {
                    first = c;
                    break;
                }
        }
        if (first >= 0) trigger(layer, first);
    });

    return strip;
}

void MainWindow::layerTransportStep(int layer, int direction) {
    int target = -1;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        std::vector<int> occupied;
        for (int c = 0; c < static_cast<int>(clips.size()); ++c)
            if (clips[c]) occupied.push_back(c);
        if (occupied.empty()) return;
        int active = -1;
        if (layer < static_cast<int>(mix_.layers.size()) &&
            render::runtimeActiveInCurrentDeck(mix_.layers[layer], comp_.current_deck))
            active = static_cast<int>(*mix_.layers[layer].active);
        const auto found = std::find(occupied.begin(), occupied.end(), active);
        if (found == occupied.end()) {
            target = direction > 0 ? occupied.front() : occupied.back();
        } else {
            const int index = static_cast<int>(std::distance(occupied.begin(), found));
            const int next = index + (direction > 0 ? 1 : -1);
            target = occupied[static_cast<size_t>((next % static_cast<int>(occupied.size()) +
                                                   static_cast<int>(occupied.size())) %
                                                  static_cast<int>(occupied.size()))];
        }
    }
    if (target >= 0) {
        selectCell(layer, target);
        trigger(layer, target);
    }
}

void MainWindow::renameLayerTo(int layer, const QString& name) {    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        comp_.layers[layer].name = name.toStdString();
    }
    refreshGrid();
}

void MainWindow::selectLayer(int layer) {
    int activeColumn = -1;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        selectedLayer_ = layer;
        selectedColumn_ = -1;
        if (layer < static_cast<int>(mix_.layers.size()) &&
            render::runtimeActiveInCurrentDeck(mix_.layers[layer], comp_.current_deck)) {
            activeColumn = static_cast<int>(*mix_.layers[layer].active);
            lastCell_ = std::make_pair(layer, activeColumn);
            const auto& clips = comp_.layers[layer].clips;
            if (activeColumn < static_cast<int>(clips.size()) && clips[activeColumn]) {
                mix_.preview.clip = *clips[activeColumn];
                mix_.preview.generation++;
            }
        } else {
            lastCell_.reset();
            mix_.preview.clip.reset();
            mix_.preview.generation++;
        }
        previewCell_.reset();
    }
    scheduleInspectorRebuild();
    refreshGrid();
    applyPreviewSource();
}

void MainWindow::selectCell(int layer, int column) {
    const bool sameSelection =
        lastCell_ && lastCell_->first == layer && lastCell_->second == column;
    bool hasClip = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size())) return;
        hasClip = clips[column].has_value();
        lastCell_ = std::make_pair(layer, column);
        selectedLayer_ = layer;
        selectedColumn_ = column;
    }
    if (!sameSelection) scheduleInspectorRebuild();
    refreshGrid();
    (void)hasClip;
}

void MainWindow::moveClip(int fromLayer, int fromColumn, int toLayer, int toColumn) {
    if (fromLayer == toLayer && fromColumn == toColumn) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int layerCount = static_cast<int>(comp_.layers.size());
        const int columnCount = static_cast<int>(comp_.columns.size());
        if (fromLayer < 0 || fromLayer >= layerCount || toLayer < 0 || toLayer >= layerCount)
            return;
        if (fromColumn < 0 || fromColumn >= columnCount || toColumn < 0 ||
            toColumn >= columnCount)
            return;

        auto& fromClips = comp_.layers[fromLayer].clips;
        auto& toClips = comp_.layers[toLayer].clips;
        if (fromClips.size() < static_cast<size_t>(columnCount))
            fromClips.resize(static_cast<size_t>(columnCount));
        if (toClips.size() < static_cast<size_t>(columnCount))
            toClips.resize(static_cast<size_t>(columnCount));
        if (!fromClips[fromColumn]) return;

        if (mix_.layers.size() < comp_.layers.size())
            mix_.layers.resize(comp_.layers.size());

        // A structural move must not leave a queued launch pointing at the wrong cell, but
        // queues on unrelated layers are not affected and keep counting down. A same-layer
        // swap follows its content; a cross-layer move drops only the two cells involved.
        if (fromLayer == toLayer) {
            auto& rt = mix_.layers[fromLayer];
            if (rt.queued) {
                if (*rt.queued == static_cast<size_t>(fromColumn))
                    rt.queued = static_cast<size_t>(toColumn);
                else if (*rt.queued == static_cast<size_t>(toColumn))
                    rt.queued = static_cast<size_t>(fromColumn);
            }
        } else {
            auto cancelLayer = [this](int layer) {
                if (layer < 0 || layer >= static_cast<int>(mix_.layers.size())) return;
                mix_.layers[layer].queued.reset();
                mix_.layers[layer].queuedClear = false;
            };
            cancelLayer(fromLayer);
            cancelLayer(toLayer);
        }
        if (errorColumn_.size() > static_cast<size_t>(fromLayer))
            errorColumn_[fromLayer].reset();
        if (errorColumn_.size() > static_cast<size_t>(toLayer))
            errorColumn_[toLayer].reset();
        autopilotBags_.erase(fromLayer);
        autopilotBags_.erase(toLayer);

        std::swap(fromClips[fromColumn], toClips[toColumn]);

        if (fromLayer == toLayer) {
            auto& rt = mix_.layers[fromLayer];
            if (render::runtimeActiveInCurrentDeck(rt, comp_.current_deck)) {
                if (rt.active == static_cast<size_t>(fromColumn)) {
                    rt.active = static_cast<size_t>(toColumn);
                    rt.active_deck = comp_.current_deck;
                } else if (rt.active == static_cast<size_t>(toColumn)) {
                    rt.active = static_cast<size_t>(fromColumn);
                    rt.active_deck = comp_.current_deck;
                }
                if (rt.active && *rt.active < fromClips.size() && fromClips[*rt.active])
                    rt.clip_id = fromClips[*rt.active]->id;
                else
                    rt.clip_id = 0;
            }
        } else {
            // Cross-layer moves carry playback with the clip: a playing clip keeps playing on
            // the layer it was dropped on, and a swapped-out playing clip keeps playing on
            // the source layer. Clips that were not playing stay silent. This keeps the
            // audience from losing a clip to a drag, while only one clip plays per layer.
            // Only clips from the visible/current deck participate; a clip still playing
            // from another deck is untouched by editing this deck's grid.
            auto& srcRt = mix_.layers[fromLayer];
            auto& dstRt = mix_.layers[toLayer];
            const bool fromWasActive =
                render::runtimeActiveInDeck(srcRt, comp_.current_deck,
                                            static_cast<size_t>(fromColumn));
            const bool toWasActive =
                render::runtimeActiveInDeck(dstRt, comp_.current_deck,
                                            static_cast<size_t>(toColumn));
            const double fromSince = srcRt.active_since;
            const double toSince = dstRt.active_since;
            const uint64_t movedId = toClips[toColumn] ? toClips[toColumn]->id : 0;
            const uint64_t otherId = fromClips[fromColumn] ? fromClips[fromColumn]->id : 0;

            if (fromWasActive || toWasActive) {
                if (toWasActive) {
                    srcRt.active = static_cast<size_t>(fromColumn);
                    srcRt.active_deck = comp_.current_deck;
                    srcRt.clip_id = otherId;
                    srcRt.active_since = toSince;
                    srcRt.carry_id = otherId;
                    srcRt.generation++;
                } else if (fromWasActive) {
                    srcRt.active.reset();
                    srcRt.active_deck = render::kNoActiveDeck;
                    srcRt.clip_id = 0;
                    srcRt.generation++;
                }
                if (fromWasActive) {
                    dstRt.active = static_cast<size_t>(toColumn);
                    dstRt.active_deck = comp_.current_deck;
                    dstRt.clip_id = movedId;
                    dstRt.active_since = fromSince;
                    dstRt.carry_id = movedId;
                    dstRt.generation++;
                } else if (toWasActive) {
                    dstRt.active.reset();
                    dstRt.active_deck = render::kNoActiveDeck;
                    dstRt.clip_id = 0;
                    dstRt.generation++;
                }
            }
        }

        if (!previewCell_ ||
            (previewCell_->first == static_cast<size_t>(fromLayer) &&
             previewCell_->second == static_cast<size_t>(fromColumn))) {
            previewCell_ = std::make_pair(static_cast<size_t>(toLayer),
                                          static_cast<size_t>(toColumn));
        } else if (previewCell_->first == static_cast<size_t>(toLayer) &&
                   previewCell_->second == static_cast<size_t>(toColumn)) {
            previewCell_ = std::make_pair(static_cast<size_t>(fromLayer),
                                          static_cast<size_t>(fromColumn));
        }
        lastCell_ = std::make_pair(toLayer, toColumn);
        selectedLayer_ = toLayer;
        selectedColumn_ = toColumn;

        if (previewCell_) {
            const auto& clips = comp_.layers[previewCell_->first].clips;
            const int column = previewCell_->second;
            if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column])
                mix_.preview.clip = *clips[column];
            else
                mix_.preview.clip.reset();
            mix_.preview.generation++;
        }
    }
    refreshGrid();
    rebuildInspector();
    applyPreviewSource();
}

void MainWindow::swapLayers(int fromLayer, int toLayer) {
    if (fromLayer == toLayer) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int layerCount = static_cast<int>(comp_.layers.size());
        if (fromLayer < 0 || fromLayer >= layerCount || toLayer < 0 || toLayer >= layerCount)
            return;

        cancelQueuesLocked();
        std::swap(comp_.layers[fromLayer], comp_.layers[toLayer]);
        if (mix_.layers.size() < comp_.layers.size())
            mix_.layers.resize(comp_.layers.size());
        std::swap(mix_.layers[fromLayer], mix_.layers[toLayer]);

        if (errorColumn_.size() < comp_.layers.size())
            errorColumn_.resize(comp_.layers.size(), std::nullopt);
        std::swap(errorColumn_[fromLayer], errorColumn_[toLayer]);
        autopilotBags_.erase(fromLayer);
        autopilotBags_.erase(toLayer);

        if (selectedLayer_ == fromLayer)
            selectedLayer_ = toLayer;
        else if (selectedLayer_ == toLayer)
            selectedLayer_ = fromLayer;

        if (lastCell_) {
            if (lastCell_->first == fromLayer)
                lastCell_->first = toLayer;
            else if (lastCell_->first == toLayer)
                lastCell_->first = fromLayer;
        }
        if (previewCell_) {
            if (previewCell_->first == static_cast<size_t>(fromLayer))
                previewCell_->first = static_cast<size_t>(toLayer);
            else if (previewCell_->first == static_cast<size_t>(toLayer))
                previewCell_->first = static_cast<size_t>(fromLayer);
        }
    }
    refreshGrid();
    rebuildInspector();
    applyPreviewSource();
}

void MainWindow::addLayer(int insertIndex) {
    QString createdName;
    int finalIndex = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int count = static_cast<int>(comp_.layers.size());
        if (insertIndex < 0 || insertIndex > count) insertIndex = count;

        int number = count + 1;
        std::string candidate;
        for (;;) {
            candidate = "Layer " + std::to_string(number);
            bool clash = false;
            for (const core::Layer& existing : comp_.layers) {
                if (existing.name == candidate) {
                    clash = true;
                    break;
                }
            }
            if (!clash) break;
            ++number;
        }

        core::Layer layer;
        layer.name = candidate;
        layer.clips.resize(comp_.columns.size());
        layer.color = insertIndex % 6;
        createdName = QString::fromStdString(layer.name);

        comp_.layers.insert(comp_.layers.begin() + insertIndex, std::move(layer));
        if (mix_.layers.size() < comp_.layers.size() - 1)
            mix_.layers.resize(comp_.layers.size() - 1);
        mix_.layers.insert(mix_.layers.begin() + insertIndex, render::LayerRuntime{});
        if (errorColumn_.size() < comp_.layers.size() - 1)
            errorColumn_.resize(comp_.layers.size() - 1);
        errorColumn_.insert(errorColumn_.begin() + insertIndex, std::nullopt);

        if (lastCell_ && lastCell_->first >= insertIndex) ++lastCell_->first;
        if (previewCell_ && static_cast<int>(previewCell_->first) >= insertIndex)
            ++previewCell_->first;
        selectedLayer_ = insertIndex;
        finalIndex = insertIndex;
    }
    rebuildGrid();
    if (addLayerBox_ && finalIndex >= 0 && finalIndex < addLayerBox_->count()) {
        const QSignalBlocker blocker(addLayerBox_);
        addLayerBox_->setCurrentIndex(finalIndex);
    }
    refreshGrid();
    rebuildInspector();
    refreshLayerPanel();
    commitUndo();
    setStatusNotice(QStringLiteral("Added %1").arg(createdName), 2.5);
}

void MainWindow::duplicateLayer(int layer) {
    QString copyName;
    int finalIndex = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        core::Layer copy = comp_.layers[layer];
        copy.name += " Copy";
        copyName = QString::fromStdString(copy.name);
        for (auto& slot : copy.clips) {
            if (slot) slot->id = comp_.next_id++;
        }
        const int insertIndex = layer + 1;
        comp_.layers.insert(comp_.layers.begin() + insertIndex, std::move(copy));
        if (mix_.layers.size() < comp_.layers.size() - 1)
            mix_.layers.resize(comp_.layers.size() - 1);
        mix_.layers.insert(mix_.layers.begin() + insertIndex, render::LayerRuntime{});
        if (errorColumn_.size() < comp_.layers.size() - 1)
            errorColumn_.resize(comp_.layers.size() - 1);
        errorColumn_.insert(errorColumn_.begin() + insertIndex, std::nullopt);

        if (lastCell_ && lastCell_->first >= insertIndex) ++lastCell_->first;
        if (previewCell_ && static_cast<int>(previewCell_->first) >= insertIndex)
            ++previewCell_->first;
        selectedLayer_ = insertIndex;
        finalIndex = insertIndex;
    }
    rebuildGrid();
    if (addLayerBox_ && finalIndex >= 0 && finalIndex < addLayerBox_->count()) {
        const QSignalBlocker blocker(addLayerBox_);
        addLayerBox_->setCurrentIndex(finalIndex);
    }
    refreshGrid();
    rebuildInspector();
    refreshLayerPanel();
    commitUndo();
    setStatusNotice(QStringLiteral("Duplicated to %1").arg(copyName), 2.5);
}

void MainWindow::removeLayer(int layer) {
    QString removedName;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (comp_.layers.size() <= 1 || layer < 0 ||
            layer >= static_cast<int>(comp_.layers.size()))
            return;
        removedName = QString::fromStdString(comp_.layers[layer].name);
        for (const auto& slot : comp_.layers[layer].clips) {
            if (slot) render::queueSilenceClip(slot->id);
        }
        comp_.layers.erase(comp_.layers.begin() + layer);
        if (layer < static_cast<int>(mix_.layers.size()))
            mix_.layers.erase(mix_.layers.begin() + layer);
        if (layer < static_cast<int>(errorColumn_.size()))
            errorColumn_.erase(errorColumn_.begin() + layer);
        if (selectedLayer_ >= static_cast<int>(comp_.layers.size()))
            selectedLayer_ = static_cast<int>(comp_.layers.size()) - 1;
        if (lastCell_) {
            if (lastCell_->first == layer)
                lastCell_.reset();
            else if (lastCell_->first > layer)
                --lastCell_->first;
        }
        if (previewCell_) {
            if (static_cast<int>(previewCell_->first) == layer)
                previewCell_.reset();
            else if (static_cast<int>(previewCell_->first) > layer)
                --previewCell_->first;
        }
    }
    rebuildGrid();
    refreshGrid();
    rebuildInspector();
    refreshLayerPanel();
    applyPreviewSource();
    commitUndo();
    setStatusNotice(QStringLiteral("Removed %1").arg(removedName), 2.5);
}

void MainWindow::showLayerMenu(int layer, const QPoint& globalPos) {
    QMenu menu(this);
    QAction* addNew = menu.addAction(QStringLiteral("New Layer"));
    connect(addNew, &QAction::triggered, this, [this] { addLayer(-1); });
    QAction* insertAbove = menu.addAction(QStringLiteral("Insert Layer Above"));
    connect(insertAbove, &QAction::triggered, this, [this, layer] { addLayer(layer); });
    QAction* insertBelow = menu.addAction(QStringLiteral("Insert Layer Below"));
    connect(insertBelow, &QAction::triggered, this, [this, layer] { addLayer(layer + 1); });
    menu.addSeparator();

    QAction* rename = menu.addAction(QStringLiteral("Rename Layer..."));
    connect(rename, &QAction::triggered, this, [this, layer] { renameLayer(layer); });

    QMenu* colours = menu.addMenu(QStringLiteral("Color"));
    for (int i = 0; i < 6; ++i) {
        QAction* action = colours->addAction(QStringLiteral("Color %1").arg(i + 1));
        connect(action, &QAction::triggered, this, [this, layer, i] {
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                comp_.layers[layer].color = i;
            }
            refreshGrid();
        });
    }

    QAction* duplicate = menu.addAction(QStringLiteral("Duplicate Layer"));
    connect(duplicate, &QAction::triggered, this, [this, layer] { duplicateLayer(layer); });
    if (comp_.layers.size() > 1) {
        QAction* remove = menu.addAction(QStringLiteral("Remove Layer"));
        connect(remove, &QAction::triggered, this, [this, layer] { removeLayer(layer); });
    }

    int ignore = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        ignore = comp_.layers[layer].ignore_column;
    }
    // Three states, like Resolume: the layer decides (clip flag), the layer always ignores a
    // column trigger, or the layer never ignores one even when its clips ask to.
    QMenu* columnMenu = menu.addMenu(QStringLiteral("Column Trigger"));
    static const char* kColumnNames[] = {"Layer Determined", "Ignore Column", "Never Ignore"};
    for (int mode = 0; mode < 3; ++mode) {
        QAction* action = columnMenu->addAction(QString::fromLatin1(kColumnNames[mode]));
        action->setCheckable(true);
        action->setChecked(ignore == mode);
        connect(action, &QAction::triggered, this, [this, layer, mode] {
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                comp_.layers[layer].ignore_column = mode;
            }
            refreshGrid();
        });
    }

    menu.addSeparator();
    QAction* clear = menu.addAction(QStringLiteral("Clear Layer"));
    connect(clear, &QAction::triggered, this, [this, layer] { clearLayer(layer); });
    menu.exec(globalPos);
}

void MainWindow::addColumn(int insertIndex) {
    QString createdName;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int count = static_cast<int>(comp_.columns.size());
        if (insertIndex < 0 || insertIndex > count) insertIndex = count;

        int number = count + 1;
        std::string candidate;
        for (;;) {
            candidate = "Column " + std::to_string(number);
            bool clash = false;
            for (const core::Column& existing : comp_.columns) {
                if (existing.name == candidate) {
                    clash = true;
                    break;
                }
            }
            if (!clash) break;
            ++number;
        }

        core::Column col;
        col.name = candidate;
        createdName = QString::fromStdString(col.name);
        comp_.columns.insert(comp_.columns.begin() + insertIndex, std::move(col));

        for (core::Layer& layer : comp_.layers) {
            if (static_cast<int>(layer.clips.size()) < count)
                layer.clips.resize(static_cast<size_t>(count));
            layer.clips.insert(layer.clips.begin() + insertIndex, std::nullopt);
        }
        for (render::LayerRuntime& rt : mix_.layers) {
            if (render::runtimeActiveInCurrentDeck(rt, comp_.current_deck) &&
                static_cast<int>(*rt.active) >= insertIndex)
                ++(*rt.active);
            if (rt.queued && static_cast<int>(*rt.queued) >= insertIndex) ++(*rt.queued);
        }
        for (auto& err : errorColumn_) {
            if (err && static_cast<int>(*err) >= insertIndex) ++(*err);
        }
        if (mix_.activeColumn >= insertIndex) ++mix_.activeColumn;
        if (mix_.queuedColumn >= insertIndex) ++mix_.queuedColumn;
        if (lastCell_ && lastCell_->second >= insertIndex) ++lastCell_->second;
        if (previewCell_ && static_cast<int>(previewCell_->second) >= insertIndex)
            ++previewCell_->second;
        selectedColumn_ = insertIndex;
    }
    rebuildGrid();
    refreshGrid();
    rebuildInspector();
    commitUndo();
    setStatusNotice(QStringLiteral("Added %1").arg(createdName), 2.5);
}

void MainWindow::duplicateColumn(int column) {
    QString copyName;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int count = static_cast<int>(comp_.columns.size());
        if (column < 0 || column >= count) return;
        const int insertIndex = column + 1;

        core::Column copyCol = comp_.columns[column];
        if (copyCol.name.empty())
            copyCol.name = "Column " + std::to_string(column + 1) + " Copy";
        else
            copyCol.name += " Copy";
        copyName = QString::fromStdString(copyCol.name);
        comp_.columns.insert(comp_.columns.begin() + insertIndex, std::move(copyCol));

        for (core::Layer& layer : comp_.layers) {
            if (static_cast<int>(layer.clips.size()) < count)
                layer.clips.resize(static_cast<size_t>(count));
            std::optional<core::Clip> cloned;
            if (column < static_cast<int>(layer.clips.size()) && layer.clips[column]) {
                core::Clip dup = *layer.clips[column];
                dup.id = comp_.next_id++;
                if (const auto thumbIt = thumbs_.find(layer.clips[column]->id);
                    thumbIt != thumbs_.end()) {
                    thumbs_[dup.id] = thumbIt->second;
                }
                if (const auto pngIt = thumbPng_.find(layer.clips[column]->id);
                    pngIt != thumbPng_.end()) {
                    thumbPng_[dup.id] = pngIt->second;
                }
                cloned = std::move(dup);
            }
            layer.clips.insert(layer.clips.begin() + insertIndex, std::move(cloned));
        }
        for (render::LayerRuntime& rt : mix_.layers) {
            if (render::runtimeActiveInCurrentDeck(rt, comp_.current_deck) &&
                static_cast<int>(*rt.active) >= insertIndex)
                ++(*rt.active);
            if (rt.queued && static_cast<int>(*rt.queued) >= insertIndex) ++(*rt.queued);
        }
        for (auto& err : errorColumn_) {
            if (err && static_cast<int>(*err) >= insertIndex) ++(*err);
        }
        if (mix_.activeColumn >= insertIndex) ++mix_.activeColumn;
        if (mix_.queuedColumn >= insertIndex) ++mix_.queuedColumn;
        if (lastCell_ && lastCell_->second >= insertIndex) ++lastCell_->second;
        if (previewCell_ && static_cast<int>(previewCell_->second) >= insertIndex)
            ++previewCell_->second;
        selectedColumn_ = insertIndex;
    }
    rebuildGrid();
    refreshGrid();
    rebuildInspector();
    commitUndo();
    setStatusNotice(QStringLiteral("Duplicated to %1").arg(copyName), 2.5);
}

void MainWindow::removeColumn(int column) {
    QString removedName;
    std::vector<uint64_t> removedIds;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int count = static_cast<int>(comp_.columns.size());
        if (count <= 1 || column < 0 || column >= count) return;
        removedName = QString::fromStdString(comp_.columns[column].name);
        if (removedName.trimmed().isEmpty())
            removedName = QStringLiteral("Column %1").arg(column + 1);
        comp_.columns.erase(comp_.columns.begin() + column);

        for (size_t l = 0; l < comp_.layers.size(); ++l) {
            auto& clips = comp_.layers[l].clips;
            if (column < static_cast<int>(clips.size())) {
                if (clips[column]) {
                    render::queueSilenceClip(clips[column]->id);
                    removedIds.push_back(clips[column]->id);
                }
                clips.erase(clips.begin() + column);
            }
            if (l < mix_.layers.size()) {
                auto& rt = mix_.layers[l];
                if (render::runtimeActiveInCurrentDeck(rt, comp_.current_deck)) {
                    const int act = static_cast<int>(*rt.active);
                    if (act == column) {
                        rt.active.reset();
                        rt.active_deck = render::kNoActiveDeck;
                        rt.clip_id = 0;
                        rt.generation++;
                    } else if (act > column) {
                        *rt.active = static_cast<size_t>(act - 1);
                    }
                }
                if (rt.queued) {
                    const int q = static_cast<int>(*rt.queued);
                    if (q == column)
                        rt.queued.reset();
                    else if (q > column)
                        *rt.queued = static_cast<size_t>(q - 1);
                }
            }
            if (l < errorColumn_.size() && errorColumn_[l]) {
                const int e = static_cast<int>(*errorColumn_[l]);
                if (e == column)
                    errorColumn_[l].reset();
                else if (e > column)
                    *errorColumn_[l] = static_cast<size_t>(e - 1);
            }
        }
        if (mix_.activeColumn == column)
            mix_.activeColumn = -1;
        else if (mix_.activeColumn > column)
            --mix_.activeColumn;

        if (mix_.queuedColumn == column)
            mix_.queuedColumn = -1;
        else if (mix_.queuedColumn > column)
            --mix_.queuedColumn;

        if (lastCell_) {
            if (lastCell_->second == column)
                lastCell_.reset();
            else if (lastCell_->second > column)
                --lastCell_->second;
        }
        if (previewCell_) {
            if (static_cast<int>(previewCell_->second) == column)
                previewCell_.reset();
            else if (static_cast<int>(previewCell_->second) > column)
                --previewCell_->second;
        }
        if (selectedColumn_ >= static_cast<int>(comp_.columns.size()))
            selectedColumn_ = static_cast<int>(comp_.columns.size()) - 1;
    }
    for (uint64_t id : removedIds) forgetClipState(id);
    rebuildGrid();
    refreshGrid();
    rebuildInspector();
    applyPreviewSource();
    commitUndo();
    setStatusNotice(QStringLiteral("Removed %1").arg(removedName), 2.5);
}

void MainWindow::renameColumn(int column) {
    QString current;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (column < 0 || column >= static_cast<int>(comp_.columns.size())) return;
        current = QString::fromStdString(comp_.columns[column].name);
        if (current.isEmpty()) current = QStringLiteral("Column %1").arg(column + 1);
    }
    bool ok = false;
    const QString next = QInputDialog::getText(
        this, QStringLiteral("Rename Column"),
        QStringLiteral("Column name (use # for column number):"), QLineEdit::Normal, current, &ok);
    if (!ok || next.trimmed().isEmpty()) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (column < 0 || column >= static_cast<int>(comp_.columns.size())) return;
        comp_.columns[column].name = next.trimmed().toStdString();
    }
    refreshGrid();
    commitUndo();
}

void MainWindow::clearColumn(int column) {
    std::vector<uint64_t> clearedIds;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (column < 0 || column >= static_cast<int>(comp_.columns.size())) return;
        for (size_t l = 0; l < comp_.layers.size(); ++l) {
            auto& clips = comp_.layers[l].clips;
            if (column < static_cast<int>(clips.size()) && clips[column]) {
                render::queueSilenceClip(clips[column]->id);
                clearedIds.push_back(clips[column]->id);
                clips[column].reset();
            }
            if (l < mix_.layers.size()) {
                auto& rt = mix_.layers[l];
                if (render::runtimeActiveInDeck(rt, comp_.current_deck,
                                                static_cast<size_t>(column))) {
                    rt.active.reset();
                    rt.active_deck = render::kNoActiveDeck;
                    rt.clip_id = 0;
                    rt.generation++;
                }
                if (rt.queued && static_cast<int>(*rt.queued) == column)
                    rt.queued.reset();
            }
            if (l < errorColumn_.size() && errorColumn_[l] &&
                static_cast<int>(*errorColumn_[l]) == column) {
                errorColumn_[l].reset();
            }
        }
        if (lastCell_ && lastCell_->second == column) lastCell_.reset();
        if (previewCell_ && static_cast<int>(previewCell_->second) == column)
            previewCell_.reset();
    }
    for (uint64_t id : clearedIds) forgetClipState(id);
    refreshGrid();
    rebuildInspector();
    applyPreviewSource();
    commitUndo();
    setStatusNotice(QStringLiteral("Cleared Column %1").arg(column + 1), 2.5);
}

void MainWindow::showColumnMenu(int column, const QPoint& globalPos) {
    QMenu menu(this);
    QAction* trig = menu.addAction(QStringLiteral("Trigger Column"));
    connect(trig, &QAction::triggered, this, [this, column] { launchColumn(column); });
    menu.addSeparator();

    QAction* addNew = menu.addAction(QStringLiteral("New Column"));
    connect(addNew, &QAction::triggered, this, [this] { addColumn(-1); });
    QAction* insertBefore = menu.addAction(QStringLiteral("Insert Column Before"));
    connect(insertBefore, &QAction::triggered, this, [this, column] { addColumn(column); });
    QAction* insertAfter = menu.addAction(QStringLiteral("Insert Column After"));
    connect(insertAfter, &QAction::triggered, this, [this, column] { addColumn(column + 1); });
    menu.addSeparator();

    QAction* rename = menu.addAction(QStringLiteral("Rename Column..."));
    connect(rename, &QAction::triggered, this, [this, column] { renameColumn(column); });
    QAction* duplicate = menu.addAction(QStringLiteral("Duplicate Column"));
    connect(duplicate, &QAction::triggered, this, [this, column] { duplicateColumn(column); });
    if (comp_.columns.size() > 1) {
        QAction* remove = menu.addAction(QStringLiteral("Remove Column"));
        connect(remove, &QAction::triggered, this, [this, column] { removeColumn(column); });
    }
    menu.addSeparator();
    QAction* clear = menu.addAction(QStringLiteral("Clear Column"));
    connect(clear, &QAction::triggered, this, [this, column] { clearColumn(column); });
    menu.exec(globalPos);
}

void MainWindow::rebuildGrid() {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);

    // The Add Media layer picker follows the project's layer count on load/new.
    if (addLayerBox_) {
        const int previous = addLayerBox_->currentIndex();
        const QSignalBlocker block(addLayerBox_);
        addLayerBox_->clear();
        for (size_t i = 0; i < comp_.layers.size(); ++i)
            addLayerBox_->addItem(QStringLiteral("Layer %1").arg(i + 1));
        if (addLayerBox_->count() > 0)
            addLayerBox_->setCurrentIndex(
                std::clamp(previous, 0, addLayerBox_->count() - 1));
    }

    const int layers = static_cast<int>(comp_.layers.size());
    const int cols = static_cast<int>(comp_.columns.size());

    if (gridHost_) {
        if (centralLayout_) centralLayout_->removeWidget(gridHost_);
        gridHost_->deleteLater();
        gridHost_ = nullptr;
    }

    cells_.assign(static_cast<size_t>(layers) * cols, nullptr);
    headers_.assign(cols, nullptr);
    strips_.assign(layers, nullptr);
    rowWidgets_.assign(layers, nullptr);
    if (selectedLayer_ < 0 || selectedLayer_ >= layers) selectedLayer_ = layers > 0 ? 0 : -1;
    if (selectedColumn_ >= cols) selectedColumn_ = -1;

    gridHost_ = new QWidget();
    ui::applyStoredStyle(gridHost_, QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
    auto* outer = new QVBoxLayout(gridHost_);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(metrics::kGapY);

    const int contentWidth = metrics::kGridStartX +
                             cols * metrics::kCellWidth +
                             (cols > 1 ? (cols - 1) * metrics::kGapX : 0);

    // Sticky column header: outside the vertical scroll, horizontally synced.
    headerScroll_ = new QScrollArea(gridHost_);
    // widgetResizable=false keeps the content at its full grid width so the horizontal
    // scrollbar (synced with the body) can appear when the Layer Control is narrowed.
    // widgetResizable=true would propagate the grid's minimum width up to the dock and the
    // main window, locking the window's width and blocking horizontal resize.
    headerScroll_->setWidgetResizable(false);
    headerScroll_->setFrameShape(QFrame::NoFrame);
    headerScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    headerScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    headerScroll_->setFixedHeight(metrics::kHeaderHeight);
    ui::applyStoredStyle(headerScroll_, QStringLiteral("background:%1;border:none;").arg(QLatin1String(resolume::kPanel)));
    ui::applyStoredStyle(headerScroll_->viewport(), QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
    headerContent_ = new QWidget();
    ui::applyStoredStyle(headerContent_, QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
    headerContent_->setMinimumWidth(contentWidth);
    auto* headerLayout = new QHBoxLayout(headerContent_);
    headerLayout->setSizeConstraint(QLayout::SetMinimumSize);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(0);

    // Top-left corner of the grid header: clear all plus the live master and crossfader,
    // all on the same line. They stay inside the strip width so the column headers keep
    // their alignment with the cells below.
    auto* corner = new QWidget(headerContent_);
    corner->setFixedSize(metrics::kGridStartX, metrics::kHeaderHeight);
    ui::applyStoredStyle(corner, QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
    auto* cornerLayout = new QHBoxLayout(corner);
    cornerLayout->setSizeConstraint(QLayout::SetNoConstraint);
    cornerLayout->setContentsMargins(6, 4, 6, 4);
    cornerLayout->setSpacing(6);

    auto* clearAll = new QPushButton(QStringLiteral("CLEAR ALL"), corner);
    clearAll->setFixedSize(74, 24);
    clearAll->setToolTip(QStringLiteral("Clear all layers (Esc x2)"));
    ui::applyStoredStyle(clearAll, QStringLiteral(
        "QPushButton{background:#2E2E2E;border:1px solid #4A4A4A;border-radius:3px;"
        "color:#C8C8C8;font-size:9px;}"
        "QPushButton:hover{background:#454545;color:#FFFFFF;}"));
    connect(clearAll, &QPushButton::clicked, this, &MainWindow::clearAllLayers);
    cornerLayout->addWidget(clearAll);

    auto* masterLabel = new QLabel(QStringLiteral("MASTER"), corner);
    ui::applyStoredStyle(masterLabel, 
        QStringLiteral("color:#C8C8C8;font-size:9px;background:transparent;"));
    cornerLayout->addWidget(masterLabel);

    masterSlider_ = new FlatSlider(Qt::Horizontal, corner);
    masterSlider_->setRange(0, 100);
    masterSlider_->setValue(static_cast<int>(comp_.master * 100.0f));
    masterSlider_->setMinimumWidth(50);
    masterSlider_->setToolTip(QStringLiteral("Composition master (double-click to reset 100%)"));
    connect(masterSlider_, &QSlider::valueChanged, this, [this](int v) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.master = static_cast<float>(v) / 100.0f;
        if (masterPct_) masterPct_->setText(QStringLiteral("%1%").arg(v));
    });
    masterSlider_->installEventFilter(this);
    cornerLayout->addWidget(masterSlider_, 1);

    masterPct_ = new QLabel(QStringLiteral("%1%").arg(masterSlider_->value()), corner);
    masterPct_->setFixedWidth(30);
    masterPct_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    ui::applyStoredStyle(masterPct_, 
        QStringLiteral("color:#FFFFFF;font-size:9px;background:transparent;"));
    cornerLayout->addWidget(masterPct_);

    auto* crossA = new QLabel(QStringLiteral("A"), corner);
    ui::applyStoredStyle(crossA, QStringLiteral("color:#C8C8C8;font-size:9px;background:transparent;"));
    cornerLayout->addWidget(crossA);

    crossfader_ = new FlatSlider(Qt::Horizontal, corner);
    crossfader_->setRange(0, 100);
    crossfader_->setValue(static_cast<int>(comp_.crossfader.position * 100.0f));
    crossfader_->setMinimumWidth(50);
    crossfader_->setToolTip(QStringLiteral("A/B crossfader (double-click to centre)"));
    connect(crossfader_, &QSlider::valueChanged, this, [this](int value) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.crossfader.position = static_cast<float>(value) / 100.0f;
    });
    crossfader_->installEventFilter(this);
    cornerLayout->addWidget(crossfader_, 1);

    auto* crossB = new QLabel(QStringLiteral("B"), corner);
    ui::applyStoredStyle(crossB, QStringLiteral("color:#C8C8C8;font-size:9px;background:transparent;"));
    cornerLayout->addWidget(crossB);

    headerLayout->addWidget(corner);

    for (int c = 0; c < cols; ++c) {
        auto* header = new ColumnHeader(c, headerContent_);
        if (c < static_cast<int>(comp_.columns.size()))
            header->setName(QString::fromStdString(comp_.columns[c].name));
        connect(header, &ColumnHeader::selected, this, [this, c] {
            selectedColumn_ = c;
            refreshGrid();
        });
        connect(header, &ColumnHeader::triggered, this, [this, c] { launchColumn(c); });
        connect(header, &ColumnHeader::menuRequested, this,
                [this, c](const QPoint& pos) { showColumnMenu(c, pos); });
        connect(header, &ColumnHeader::renameRequested, this, [this, c] { renameColumn(c); });
        headers_[c] = header;
        headerLayout->addWidget(header);
        if (c + 1 < cols) headerLayout->addSpacing(metrics::kGapX);
    }
    headerLayout->addStretch();
    headerLayout->activate();
    headerScroll_->setWidget(headerContent_);
    outer->addWidget(headerScroll_);

    // Scrollable layer rows with a fixed height.
    bodyScroll_ = new QScrollArea(gridHost_);
    // widgetResizable=false: the row content keeps its full grid width and the horizontal
    // scrollbar appears when the Layer Control / window is narrowed, so the main window can
    // actually be resized horizontally.
    bodyScroll_->setWidgetResizable(false);
    bodyScroll_->setFrameShape(QFrame::NoFrame);
    ui::applyStoredStyle(bodyScroll_, QStringLiteral("background:%1;border:none;").arg(QLatin1String(resolume::kPanel)));
    ui::applyStoredStyle(bodyScroll_->viewport(), QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
    rowContent_ = new QWidget();
    ui::applyStoredStyle(rowContent_, QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
    rowContent_->setMinimumWidth(contentWidth);
    rowsLayout_ = new QVBoxLayout(rowContent_);
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(metrics::kGapY);

    for (int r = 0; r < layers; ++r) {
        const int layer = layers - 1 - r; // top layer first
        auto* row = new QWidget(rowContent_);
        row->setFixedHeight(metrics::kCellHeight);
        ui::applyStoredStyle(row, QStringLiteral("background:%1;").arg(QLatin1String(resolume::kPanel)));
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setSizeConstraint(QLayout::SetMinimumSize);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(0);
        LayerStrip* strip = makeLayerStrip(layer);
        strip->setParent(row);
        strips_[layer] = strip;
        rowLayout->addWidget(strip);

        auto* divider = new QWidget(row);
        divider->setFixedSize(metrics::kGridDividerWidth, metrics::kCellHeight);
        ui::applyStoredStyle(divider, QStringLiteral("background:#000000;"));
        auto* accent = new QWidget(divider);
        accent->setGeometry(4, 0, 2, metrics::kCellHeight);
        ui::applyStoredStyle(accent, QStringLiteral("background:#925372;"));
        rowLayout->addWidget(divider);

        for (int c = 0; c < cols; ++c) {
            auto* cell = new ClipCell(row);
            cell->setGridPosition(layer, c);
            connect(cell, &ClipCell::playClicked, this, [this, layer, c] {
                bool hasClip = false;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    const auto& clips = comp_.layers[layer].clips;
                    hasClip = c >= 0 && c < static_cast<int>(clips.size()) && clips[c];
                }
                // trigger() already selects the cell and updates/restarts the preview once;
                // calling setPreview() again bumped the preview generation twice and made
                // the preview tear down and remount (a visible blink) on every click.
                if (hasClip) trigger(layer, c);
                else selectCell(layer, c);
            });
            connect(cell, &ClipCell::triggerPressed, this, [this, layer, c] {
                core::TriggerStyle style = core::TriggerStyle::Normal;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    const auto& clips = comp_.layers[layer].clips;
                    if (c >= 0 && c < static_cast<int>(clips.size()) && clips[c])
                        style = clips[c]->trigger;
                }
                if (style != core::TriggerStyle::Piano) return;
                selectCell(layer, c);
                trigger(layer, c);
            });
            connect(cell, &ClipCell::triggerReleased, this, [this, layer, c] {
                core::TriggerStyle style = core::TriggerStyle::Normal;
                bool activeHere = false;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    const auto& clips = comp_.layers[layer].clips;
                    if (c >= 0 && c < static_cast<int>(clips.size()) && clips[c])
                        style = clips[c]->trigger;
                    if (layer >= 0 && layer < static_cast<int>(mix_.layers.size())) {
                        const auto& rt = mix_.layers[layer];
                        activeHere = render::runtimeActiveInDeck(rt, comp_.current_deck,
                                                                 static_cast<size_t>(c));
                    }
                }
                if (style == core::TriggerStyle::Piano && activeHere) ejectLayer(layer);
            });
            connect(cell, &ClipCell::previewClicked, this, [this, layer, c] {
                showPanelDock(clipDock_);
                selectCell(layer, c);
                setPreview(layer, c);
            });
            connect(cell, &ClipCell::renameSubmitted, this,
                    [this, layer, c](const QString& name) { renameClipTo(layer, c, name); });
            connect(cell, &ClipCell::menuRequested, this,
                    [this, layer, c](const QPoint& pos) {
                        selectCell(layer, c);
                        showClipMenu(layer, c, pos);
                    });
            connect(cell, &ClipCell::openRequested, this,
                    [this, layer, c] { openClipEditor(layer, c); });
            connect(cell, &ClipCell::filesDropped, this,
                    [this, layer, c](const QStringList& paths) {
                        addFilesAt(paths, layer, c);
                    });
            connect(cell, &ClipCell::sourceDropped, this,
                    [this, layer, c](const QString& id) {
                        // Defer: the drag manager must finish before a file dialog opens.
                        QTimer::singleShot(0, this, [this, id, layer, c] {
                            addCuratedSourceAt(id, layer, c);
                        });
                    });
            connect(cell, &ClipCell::effectDropped, this,
                    [this, layer, c](const QString& fxToken) {
                        addEffectToClipAt(layer, c, fxToken);
                    });
            connect(cell, &ClipCell::clipDropped, this,
                    [this](int fromLayer, int fromColumn, int toLayer, int toColumn) {
                        moveClip(fromLayer, fromColumn, toLayer, toColumn);
                    });
            cells_[static_cast<size_t>(layer) * cols + c] = cell;
            rowLayout->addWidget(cell);
            if (c + 1 < cols) rowLayout->addSpacing(metrics::kGapX);
        }
        rowLayout->addStretch();
        rowLayout->activate();
        rowsLayout_->addWidget(row);
        rowWidgets_[layer] = row;
    }

    auto* spacer = new QWidget(rowContent_);
    spacer->setFixedHeight(0);
    rowsLayout_->addWidget(spacer);
    rowsLayout_->addStretch();

    bodyScroll_->setWidget(rowContent_);
    outer->addWidget(bodyScroll_, 1);

    // Layer Control follows its content height: the deck bar sits directly under the last
    // row, and adding/removing layers grows or shrinks the panel instead of leaving a gap.
    const int gridContentHeight = metrics::kHeaderHeight + metrics::kGapY + layers *
                                  metrics::kCellHeight + std::max(0, layers - 1) *
                                  metrics::kGapY;
    gridHost_->setMaximumHeight(gridContentHeight);
    gridHost_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    int contentTotal = 0;

    // Indicators for active layers scrolled out of view.
    topIndicator_ = new QLabel(bodyScroll_->viewport());
    bottomIndicator_ = new QLabel(bodyScroll_->viewport());
    for (QLabel* label : {topIndicator_, bottomIndicator_}) {
        ui::applyStoredStyle(label, QStringLiteral(
            "background:rgba(128,255,210,0.18);border:1px solid #80FFD2;color:#80FFD2;"
            "border-radius:3px;padding:1px 6px;font-size:9px;"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        label->hide();
    }

    connect(bodyScroll_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) { updateEdgeIndicators(); });
    connect(bodyScroll_->horizontalScrollBar(), &QScrollBar::valueChanged,
            headerScroll_->horizontalScrollBar(), &QScrollBar::setValue);
    connect(headerScroll_->horizontalScrollBar(), &QScrollBar::valueChanged,
            bodyScroll_->horizontalScrollBar(), &QScrollBar::setValue);

    if (centralLayout_) {
        centralLayout_->insertWidget(0, gridHost_, 0);
        centralLayout_->activate();
        if (QWidget* content = centralLayout_->parentWidget()) {
            int deckHeight = 0;
            for (int i = 1; i < centralLayout_->count(); ++i) {
                if (QLayoutItem* item = centralLayout_->itemAt(i)) {
                    if (item->layout()) deckHeight = item->sizeHint().height();
                }
            }
            const QMargins margins = centralLayout_->contentsMargins();
            const int spacing = centralLayout_->spacing();
            const int gaps = std::max(0, centralLayout_->count() - 1);
            contentTotal = margins.top() + margins.bottom() + gridContentHeight + deckHeight +
                           spacing * gaps;
            mixerContentHeight_ = contentTotal;
            // No hard maximum: the dock stays resizable and the bottom stretch absorbs any
            // extra height. The grid itself still hugs its rows via `gridHost_` above.
        }
    }
    // QMainWindow keeps the splitter allocation after a rebuild, which would leave the
    // stretch below the deck visible. Force the dock back to exactly the content height.
    if (contentTotal > 0 && mixerDock_) {
        QTimer::singleShot(0, this, [this, contentTotal] {
            if (!mixerDock_) return;
            if (mixerDock_->isFloating()) {
                mixerDock_->resize(mixerDock_->width(), contentTotal + 26);
                return;
            }
            int chrome = mixerDock_->height();
            if (mixerDock_->widget()) chrome -= mixerDock_->widget()->height();
            if (chrome <= 0 || chrome > 60) chrome = 26;
            resizeDocks({mixerDock_}, {contentTotal + chrome}, Qt::Vertical);
        });
    }
    QTimer::singleShot(0, this, &MainWindow::updateEdgeIndicators);
}

void MainWindow::updateEdgeIndicators() {
    if (!bodyScroll_ || rowWidgets_.empty()) return;
    std::vector<uint8_t> activeRows(rowWidgets_.size(), 0);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (size_t layer = 0; layer < rowWidgets_.size() && layer < mix_.layers.size(); ++layer)
            activeRows[layer] = mix_.layers[layer].active.has_value() ? 1 : 0;
    }

    const QRect view = bodyScroll_->viewport()->rect();
    const int top = bodyScroll_->verticalScrollBar()->value();
    int above = 0;
    int below = 0;
    for (size_t layer = 0; layer < rowWidgets_.size(); ++layer) {
        QWidget* row = rowWidgets_[layer];
        if (!row) continue;
        if (!activeRows[layer]) continue;
        const QRect geometry = row->geometry();
        if (geometry.bottom() < top)
            ++above;
        else if (geometry.top() > top + view.height())
            ++below;
    }

    auto place = [&](QLabel* label, int count, bool topEdge) {
        if (!label) return;
        if (count <= 0) {
            label->hide();
            return;
        }
        label->setText(topEdge ? QStringLiteral("^ %1 layer aktif di atas").arg(count)
                               : QStringLiteral("v %1 layer aktif di bawah").arg(count));
        label->adjustSize();
        label->move(qMax(0, (view.width() - label->width()) / 2),
                    topEdge ? 4 : view.height() - label->height() - 4);
        label->show();
        label->raise();
    };
    place(topIndicator_, above, true);
    place(bottomIndicator_, below, false);
}

void MainWindow::applyColumnLocked(int column) {
    if (column < 0) return;
    for (size_t l = 0; l < comp_.layers.size(); ++l) {
        if (mix_.layers.size() <= l) mix_.layers.resize(l + 1);
        auto& rt = mix_.layers[l];
        const auto& clips = comp_.layers[l].clips;
        if (comp_.layers[l].ignore_column == 1) {
            rt.queued.reset();
            rt.queuedClear = false;
            continue;
        }
        if (column < static_cast<int>(clips.size()) && clips[column]) {
            // Layer "Never Ignore" overrides the clip's own ignore flag.
            if (!core::columnTriggerApplies(comp_.layers[l].ignore_column,
                                            clips[column]->ignore_column))
                continue;
            rt.active = static_cast<size_t>(column);
            rt.active_deck = comp_.current_deck;
            rt.clip_id = clips[column]->id;
            rt.generation++;
            rt.active_since = time_;
        } else {
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
        }
        rt.queued.reset();
        rt.queuedClear = false;
        if (l < errorColumn_.size()) errorColumn_[l].reset();
    }
    mix_.activeColumn = column;
    mix_.queuedColumn = -1;
}

void MainWindow::cancelQueuesLocked() {
    for (auto& rt : mix_.layers) {
        rt.queued.reset();
        rt.queuedClear = false;
    }
    mix_.queuedColumn = -1;
}
void MainWindow::refreshGrid() {

    struct CellSnapshot {
        bool hasClip = false;
        bool active = false;
        bool queued = false;
        bool preview = false;
        bool selected = false;
        bool error = false;
        bool dim = false;
        int colorTag = 0;
        QString name;
        QString kind;
        QPixmap thumb;
    };
    struct LayerSnapshot {
        std::vector<CellSnapshot> cells;
        core::Layer strip;
        bool stripSelected = false;
        bool stripActive = false;
        bool stripAnySolo = false;
        QPixmap stripThumb;
    };
    struct HeaderSnapshot {
        QString name;
        bool active = false;
        bool queued = false;
        bool selected = false;
    };

    int cols = 0;
    std::vector<LayerSnapshot> layerSnapshots;
    std::vector<HeaderSnapshot> headerSnapshots;
    int activeColumn = -1;
    int queuedColumn = -1;
    // Snapshot everything the widgets need while holding mix_.mutex briefly, then release it
    // before touching Qt widgets. The old code updated every cell/strip/style under the
    // render mutex, stalling the 60 fps output thread for several ms per refresh.
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        cols = static_cast<int>(comp_.columns.size());
        bool anySolo = false;
        for (const auto& layer : comp_.layers) anySolo = anySolo || layer.solo;

        if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
        if (errorColumn_.size() < comp_.layers.size()) errorColumn_.resize(comp_.layers.size());

        layerSnapshots.resize(comp_.layers.size());
        for (size_t layer = 0; layer < comp_.layers.size(); ++layer) {
            const render::LayerRuntime& rt = mix_.layers[layer];
            const auto& clips = comp_.layers[layer].clips;
            LayerSnapshot& ls = layerSnapshots[layer];
            ls.cells.resize(static_cast<size_t>(cols));
            for (int c = 0; c < cols; ++c) {
                CellSnapshot& cs = ls.cells[static_cast<size_t>(c)];
                cs.active = render::runtimeActiveInDeck(rt, comp_.current_deck,
                                                        static_cast<size_t>(c));
                cs.queued = rt.queued == static_cast<size_t>(c);
                cs.preview = previewCell_ && previewCell_->first == layer &&
                             previewCell_->second == static_cast<size_t>(c);
                cs.error = errorColumn_[layer] && *errorColumn_[layer] == static_cast<size_t>(c);
                const bool hasSlot = c < static_cast<int>(clips.size()) && clips[c];
                cs.hasClip = hasSlot;
                const core::Clip* slot = hasSlot ? &*clips[c] : nullptr;
                cs.selected = lastCell_ && lastCell_->first == static_cast<int>(layer) &&
                              lastCell_->second == c;
                if (slot) {
                    cs.name = QString::fromStdString(slot->name);
                    cs.kind = kindOf(slot->source);
                    const auto foundThumb = thumbs_.find(slot->id);
                    if (foundThumb != thumbs_.end()) cs.thumb = foundThumb->second;
                    cs.colorTag = slot->color;
                }
                cs.dim = (anySolo && !comp_.layers[layer].solo) || comp_.layers[layer].bypass;
            }

            const core::Layer& src = comp_.layers[layer];
            core::Layer& dst = ls.strip;
            dst.name = src.name;
            dst.master = src.master;
            dst.volume = src.volume;
            dst.opacity = src.opacity;
            dst.blend = src.blend;
            dst.bypass = src.bypass;
            dst.solo = src.solo;
            dst.crossfade = src.crossfade;
            dst.color = src.color;
            dst.transition_secs = src.transition_secs;
            dst.transition_blend = src.transition_blend;
            ls.stripSelected = selectedLayer_ == static_cast<int>(layer);
            ls.stripActive = rt.active.has_value();
            ls.stripAnySolo = anySolo;
            if (const core::Clip* activeClip = render::activeClipFor(comp_, rt, layer)) {
                const auto found = thumbs_.find(activeClip->id);
                if (found != thumbs_.end()) ls.stripThumb = found->second;
            }
        }

        headerSnapshots.resize(comp_.columns.size());
        activeColumn = mix_.activeColumn;
        queuedColumn = mix_.queuedColumn;
        for (int c = 0; c < cols; ++c) {
            HeaderSnapshot& hs = headerSnapshots[static_cast<size_t>(c)];
            hs.name = QString::fromStdString(comp_.columns[static_cast<size_t>(c)].name);
            hs.active = activeColumn == c;
            hs.queued = queuedColumn == c;
            hs.selected = selectedColumn_ == c;
        }
    }

    for (size_t layer = 0; layer < layerSnapshots.size(); ++layer) {
        const LayerSnapshot& ls = layerSnapshots[layer];
        for (int c = 0; c < cols; ++c) {
            auto* cell = cells_[layer * static_cast<size_t>(cols) + static_cast<size_t>(c)];
            if (!cell) continue;
            const CellSnapshot& cs = ls.cells[static_cast<size_t>(c)];
            cell->setClip(cs.hasClip, cs.name, cs.kind, cs.thumb);
            cell->setState(cs.active, cs.queued, cs.preview, cs.selected, cs.error);
            cell->setColorTag(cs.colorTag);
            cell->setDimmed(cs.dim);
        }
        if (layer < strips_.size() && strips_[layer]) {
            strips_[layer]->setModel(ls.strip, ls.stripSelected, ls.stripActive,
                                     ls.stripAnySolo);
            strips_[layer]->setMonitorPixmap(ls.stripThumb);
        }
    }

    updateProgramLabel();

    for (int c = 0; c < cols; ++c) {
        if (headers_[static_cast<size_t>(c)]) {
            const HeaderSnapshot& hs = headerSnapshots[static_cast<size_t>(c)];
            headers_[static_cast<size_t>(c)]->setName(hs.name);
            headers_[static_cast<size_t>(c)]->setState(hs.active, hs.queued, hs.selected);
        }
    }

    updateEdgeIndicators();
}
void MainWindow::tick() {
    const bool perfTick = perf::perf().enabled();
    const auto perfTickStart =
        perfTick ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const bool prof = std::getenv("RONA_PROF") != nullptr;
    const auto profStart = std::chrono::steady_clock::now();
    double profAt = 0.0;
    auto profMs = [&] {
        const auto t = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t - profStart).count();
        const double since = ms - profAt;
        profAt = ms;
        return since;
    };
    double profMod = 0.0, profNode = 0.0, profVirt = 0.0, profSync = 0.0;
    double profTransport = 0.0, profEnforce = 0.0, profAudio = 0.0, profGate = 0.0;

    const double now = static_cast<double>(elapsed_.nsecsElapsed()) / 1e9;
    double dt = lastTick_ > 0.0 ? now - lastTick_ : 0.0;
    lastTick_ = now;
    dt = std::clamp(dt, 0.0, 0.25);

    time_ += dt;
    // Global transport pause freezes the BPM clock (queued launches and autopilot wait too).
    if (!transportPaused_) clock_.advance(dt);
    flushPendingNodeMidiGraphUpdate();
    updateMonitorAspect();

    bool changed = false;
    bool gotThumbs = false;
    int activeCount = 0;
    int queuedCount = 0;
    bool triggeredNow = false;

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.comp = &comp_;
        mix_.time = time_;
        mix_.beat = static_cast<float>(clock_.beat());
        mix_.transportPaused = transportPaused_;
        // One master: the composition model. The toolbar slider writes here.
        comp_.master = static_cast<float>(masterSlider_->value()) / 100.0f;

        const auto events = render::takeEvents(mix_);
        for (const auto& event : events) {
            if (event.kind == render::MixEventKind::Ended) {
                handleEndedLocked(event.layer, event.clip_id);
                if (event.layer < mix_.layers.size() &&
                    render::runtimeActiveInCurrentDeck(mix_.layers[event.layer],
                                                       comp_.current_deck)) {
                    const size_t column = *mix_.layers[event.layer].active;
                    if (event.layer < comp_.layers.size() &&
                        column < comp_.layers[event.layer].clips.size() &&
                        comp_.layers[event.layer].clips[column])
                        setPreview(static_cast<int>(event.layer), static_cast<int>(column));
                }
                changed = true;
                triggeredNow = true;
            } else if (event.kind == render::MixEventKind::Error) {
                if (event.layer < mix_.layers.size() && event.layer < errorColumn_.size())
                    errorColumn_[event.layer] = mix_.layers[event.layer].active;
                render::queueSilenceClip(event.clip_id);
                changed = true;
            }
        }

        if (!transportPaused_ && mix_.queuedColumn >= 0 &&
            clock_.beat() >= mix_.queuedColumnBeat) {
            applyColumnLocked(mix_.queuedColumn);
            changed = true;
            triggeredNow = true;
        }

        for (size_t l = 0; l < mix_.layers.size(); ++l) {
            auto& rt = mix_.layers[l];
            if (!transportPaused_ && rt.queuedClear && clock_.beat() >= rt.queued_beat) {
                rt.active.reset();
                rt.active_deck = render::kNoActiveDeck;
                rt.clip_id = 0;
                rt.generation++;
                rt.queuedClear = false;
                changed = true;
                triggeredNow = true;
            } else if (!transportPaused_ && rt.queued && clock_.beat() >= rt.queued_beat) {
                const int column = static_cast<int>(*rt.queued);
                applyTriggerLocked(static_cast<int>(l), column);
                setPreview(static_cast<int>(l), column);
                changed = true;
                triggeredNow = true;
            }
            activeCount += rt.active ? 1 : 0;
            queuedCount += (rt.queued || rt.queuedClear) ? 1 : 0;
        }

        // Clip autopilot duration for looping clips (beats or wall-clock seconds). Autopilot
        // only walks the visible deck's grid; a clip still playing from a deck the user
        // switched away from keeps looping untouched until a clip is triggered here.
        for (size_t l = 0; l < mix_.layers.size() && l < comp_.layers.size() && !transportPaused_;
             ++l) {
            auto& rt = mix_.layers[l];
            if (!render::runtimeActiveInCurrentDeck(rt, comp_.current_deck)) continue;
            if (!rt.active || *rt.active >= comp_.layers[l].clips.size()) continue;
            const auto& clip = comp_.layers[l].clips[*rt.active];
            if (!clip || clip->autopilot == core::Autopilot::Off) continue;
            const auto type = clip->autopilot_duration_type;
            if (type != core::AutopilotDuration::Beats &&
                type != core::AutopilotDuration::Seconds)
                continue;
            const double bpm = std::max(20.0, static_cast<double>(clock_.bpm()));
            const double length = type == core::AutopilotDuration::Beats
                                      ? static_cast<double>(clip->autopilot_duration) * 60.0 / bpm
                                      : static_cast<double>(clip->autopilot_duration);
            if (length > 0.05 && time_ - rt.active_since >= length) {
                advanceAutopilotLocked(l, *clip);
                if (rt.active && *rt.active < comp_.layers[l].clips.size() &&
                    comp_.layers[l].clips[*rt.active])
                    setPreview(static_cast<int>(l), static_cast<int>(*rt.active));
                changed = true;
                triggeredNow = true;
            }
        }

        if (!liveMode_ && triggeredNow) render::takeProgram(mix_);
    }

    // UI widget updates, stylesheet parsing, and zlib PNG thumbnail compression run OUTSIDE
    // `mix_.mutex` so the 60 fps D3D11 OBS video render thread is never stalled on UI work.
    if (time_ >= nextStatusUpdate_ || statusNoticeUntil_ > time_) {
        nextStatusUpdate_ = time_ + 0.1;
        const QString statusText =
            (statusNoticeUntil_ > time_ && !statusNotice_.isEmpty())
                ? statusNotice_
                : (QStringLiteral("BPM %1  Â·  beat %2  Â·  %3 aktif  Â·  %4 antre")
                       .arg(clock_.bpm(), 0, 'f', 1)
                       .arg(clock_.beat(), 0, 'f', 1)
                       .arg(activeCount)
                       .arg(queuedCount) +
                   audioStatusText());
        if (statusText != lastStatusText_) {
            lastStatusText_ = statusText;
            status_->setText(statusText);
            ++g_statusSetCount;
        }
    }

    if (beatDots_[0]) {
        const int lit = static_cast<int>(std::floor(clock_.beat())) & 3;
        if (lit != lastBeatDot_) {
            const QString litCss =
                QStringLiteral("background:%1;border-radius:4px;")
                    .arg(ui::token("accent").name());
            for (int i = 0; i < 4; ++i)
                ui::applyStoredStyle(beatDots_[i], 
                    i == lit ? litCss
                             : QStringLiteral("background:#353538;border-radius:4px;"));
            lastBeatDot_ = lit;
        }
    }
    if (masterPct_ && masterSlider_) {
        const int percent = masterSlider_->value();
        if (percent != lastMasterPct_) {
            masterPct_->setText(QStringLiteral("%1%").arg(percent));
            lastMasterPct_ = percent;
        }
    }

    const auto thumbs = render::takeThumbs(mix_);
    if (!thumbs.empty()) {
        for (const auto& thumb : thumbs) {
            if (thumb.width == 0 || thumb.height == 0) continue;
            QImage image(thumb.rgba.data(), static_cast<int>(thumb.width),
                         static_cast<int>(thumb.height), QImage::Format_RGBA8888);
            const QImage still = image.copy();
            thumbs_[thumb.clip_id] = QPixmap::fromImage(still);
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            if (still.save(&buffer, "PNG") && !png.isEmpty())
                thumbPng_[thumb.clip_id] = png;
            render::markThumbnailKnown(mix_, thumb.clip_id);
        }
        gotThumbs = true;
    }

    if (time_ >= nextFps_) {
        nextFps_ = time_ + 1.0;
#if defined(RONA_HAVE_OBS)
        if (fpsLabel_)
            fpsLabel_->setText(
                QStringLiteral("%1 fps").arg(obs_get_active_fps(), 0, 'f', 0));
        if (monitorFps_)
            monitorFps_->setText(
                QStringLiteral("%1 fps").arg(obs_get_active_fps(), 0, 'f', 1));
#endif
        if (perfLabel_)
            perfLabel_->setText(QString::fromStdString(
                perf::perf().hudLine(perf::perf().snapshot())));
    }
    perf::perf().logIfDue(stderr, now);

    if (changed || gotThumbs) refreshGrid();
    // Keep the Layer Control transport indicators truthful when playback is launched from
    // a cell, column header, shortcut, autopilot, or another panel (not only by clicking
    // the transport button itself). `activeCount` was computed under the tick lock above,
    // so avoid taking mix_.mutex a second time just to recount layers.
    updateTransportButtons(activeCount > 0);
    if (gotThumbs && clipPanelVisible() && lastCell_) {
        // The cards and the top strip show a still; pick up the capture once it exists.
        QTimer::singleShot(60, this, [this] {
            if (clipPanelVisible() && lastCell_) rebuildInspector();
        });
    }

    // Aggregate 3-band FFT across active clips and the AudioEngine bus so Clip FFT,
    // Composition FFT and External FFT modulation and BandMeters stay live at 30 Hz.
    // The same lock scope also snapshots the small modulation context for the selected
    // clip, so updateClipModulation() does not need a second lock acquisition per tick.
    ModTickState modState;
    {
        auto& engine = render::AudioEngine::instance();
        std::array<float, 3> compBands = engine.compositionFft();
        std::array<float, 3> extBands{0.0f, 0.0f, 0.0f};
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const core::Composition* activeComp = &comp_;
        const std::vector<render::LayerRuntime>* activeLayers = &mix_.layers;
        if (mix_.studioMode && mix_.program.valid) {
            activeComp = &mix_.program.comp;
            activeLayers = &mix_.program.layers;
        }
        std::vector<uint64_t> activeClipIds;
        activeClipIds.reserve(activeLayers->size() + 1);
        auto isActiveId = [&](uint64_t id) {
            return std::find(activeClipIds.begin(), activeClipIds.end(), id) !=
                   activeClipIds.end();
        };
        for (size_t l = 0; l < activeLayers->size() && l < activeComp->layers.size(); ++l) {
            const auto& rt = (*activeLayers)[l];
            const core::Clip* slot = render::activeClipFor(*activeComp, rt, l);
            if (!slot) continue;
            activeClipIds.push_back(slot->id);
            std::array<float, 3> cBands = engine.clipFft(slot->id);
            if (const auto it = mix_.clipFft.find(slot->id); it != mix_.clipFft.end()) {
                for (int b = 0; b < 3; ++b) cBands[b] = std::max(cBands[b], it->second[b]);
            }
            mix_.clipFft[slot->id] = cBands;
            const std::string sid = slot->source.value("id", std::string());
            if (platform_sources::isAudioInput(sid)) {
                for (int b = 0; b < 3; ++b) extBands[b] = std::max(extBands[b], cBands[b]);
            }
            for (int b = 0; b < 3; ++b) compBands[b] = std::max(compBands[b], cBands[b]);
        }
        if (mix_.preview.clip) activeClipIds.push_back(mix_.preview.clip->id);
        for (auto& [cid, bands] : mix_.clipFft) {
            if (!isActiveId(cid)) {
                for (float& b : bands) {
                    b *= 0.80f;
                    if (b < 0.002f) b = 0.0f;
                }
            }
        }
        if (extBands[0] == 0.0f && extBands[1] == 0.0f && extBands[2] == 0.0f)
            extBands = compBands;
        mix_.compositionFft = compBands;
        mix_.externalFft = extBands;

        modState.dashboard = comp_.dashboard;
        modState.crossfaderPhase = comp_.crossfader.position;
        modState.compFft = compBands;
        modState.extFft = extBands;
        if (selectedLayer_ >= 0 &&
            selectedLayer_ < static_cast<int>(comp_.layers.size()))
            modState.layer = &comp_.layers[selectedLayer_];
        if (lastCell_) {
            const int layer = lastCell_->first;
            const int column = lastCell_->second;
            if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                const auto& clips = comp_.layers[layer].clips;
                if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column]) {
                    modState.clip = &*clips[column];
                    if (const auto fit = mix_.clipFft.find(modState.clip->id);
                        fit != mix_.clipFft.end())
                        modState.clipFft = fit->second;
                }
                if (layer < static_cast<int>(mix_.layers.size()) &&
                    render::runtimeActiveInDeck(mix_.layers[layer], comp_.current_deck,
                                                static_cast<size_t>(column)))
                    modState.activeSince = mix_.layers[layer].active_since;
            }
        }
    }

    if (prof) profAt = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - profStart)
                                 .count();
    // Inspector modulation sliders / FFT meters only need a ~20 Hz visual refresh. The
    // renderer evaluates modulation at full frame rate; re-walking all inspector widgets
    // every 33 ms tick cost over 1 ms while the Clip panel was open.
    if (time_ - lastUiModulationUpdate_ >= 0.05) {
        lastUiModulationUpdate_ = time_;
        updateClipModulation(modState);
    }
    if (prof) profMod = profMs();
    updateNodeParamStream();
    if (prof) profNode = profMs();
    updateVirtualInput();
    if (prof) profVirt = profMs();
    syncTransformTarget();
    if (prof) profSync = profMs();
    updateClipTransport();
    if (prof) profTransport = profMs();
    syncProjectBpmToSources();
    enforceUiTransport();
    if (prof) profEnforce = profMs();
    syncAudioEngine();
    if (prof) profAudio = profMs();
    gateNativeAudio();
    if (prof) profGate = profMs();

    render::AudioEngine::instance().syncLayerMasterBeat(clock_.beat(), false);

    if (time_ >= nextMidiPollAt_) {
        nextMidiPollAt_ = time_ + 2.0;
        MidiInput::instance().pollDevices();
        dashboardMidiDevices_ = MidiInput::instance().devices();
    }
    pollDashboardMidi();
    if (dashboardUiDirty_ && time_ >= nextDashboardUiRefresh_) {
        nextDashboardUiRefresh_ = time_ + 0.08;
        dashboardUiDirty_ = false;
        refreshGrid();
    }
    {
        std::array<render::RecordedLayerMidiEvent, 64> recBuf{};
        const size_t recCount =
            render::AudioEngine::instance().drainRecordedLayerMidi(recBuf.data(), recBuf.size());
        if (recCount > 0 && midiClipPanel_ && midiClipPanel_->isRecordArmed()) {
            for (size_t ri = 0; ri < recCount; ++ri) {
                const auto& ev = recBuf[ri];
                midiClipPanel_->ingestRecordedMidi(static_cast<int>(ev.layerIndex), ev.pitch,
                                                   ev.velocity / 127.0f, ev.noteOn,
                                                   ev.clipBeatPos);
            }
        }
    }
    if (midiClipPanel_ && midiClipDock_ && midiClipDock_->isVisible()) {
        int edLay = lastCell_ ? lastCell_->first : selectedLayer_;
        int edCol = lastCell_ ? lastCell_->second : selectedColumn_;
        bool editedClipPlaying = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (edLay >= 0 && edLay < static_cast<int>(mix_.layers.size()) &&
                edLay < static_cast<int>(comp_.layers.size()) && edCol >= 0) {
                const auto& rt = mix_.layers[static_cast<size_t>(edLay)];
                if (render::runtimeActiveInDeck(rt, comp_.current_deck,
                                                static_cast<size_t>(edCol))) {
                    const auto& clips = comp_.layers[static_cast<size_t>(edLay)].clips;
                    if (edCol < static_cast<int>(clips.size()) && clips[static_cast<size_t>(edCol)]) {
                        editedClipPlaying = (clips[static_cast<size_t>(edCol)]->direction != 2);
                    }
                }
            }
        }
        if (edLay >= 0) {
            midiClipPanel_->setPlayheadBeat(
                render::AudioEngine::instance().layerClipBeat(static_cast<size_t>(edLay)),
                editedClipPlaying);
        }
    }
    if (audioClipPanel_ && audioClipDock_ && audioClipDock_->isVisible() &&
        audioClipPanel_->currentClipId() != 0) {
        const uint64_t panelClipId = audioClipPanel_->currentClipId();
        int edLay = lastCell_ ? lastCell_->first : selectedLayer_;
        int edCol = lastCell_ ? lastCell_->second : selectedColumn_;
        bool match = false;
        bool playing = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (edLay >= 0 && edLay < static_cast<int>(comp_.layers.size()) && edCol >= 0) {
                const auto& clips = comp_.layers[static_cast<size_t>(edLay)].clips;
                if (edCol < static_cast<int>(clips.size()) && clips[static_cast<size_t>(edCol)] &&
                    clips[static_cast<size_t>(edCol)]->id == panelClipId) {
                    match = true;
                    if (static_cast<size_t>(edLay) < mix_.layers.size()) {
                        playing = render::runtimeActiveInDeck(
                                      mix_.layers[static_cast<size_t>(edLay)],
                                      comp_.current_deck, static_cast<size_t>(edCol)) &&
                                  clips[static_cast<size_t>(edCol)]->direction != 2;
                    }
                }
            }
        }
        if (match) {
            double position = 0.0;
            if (playing) {
                const auto head = render::AudioEngine::instance().playhead(panelClipId);
                position = head.valid ? head.seconds : clipMediaPosition(panelClipId);
            }
            audioClipPanel_->setPlayhead(position, playing);
        }
    }

    syncResolumeLink();

    if (perfTick) {
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - perfTickStart)
                              .count();
        perf::perf().record(perf::Metric::UiTick, ms);
    }
    if (prof) {
        static double acc[9] = {};
        static int profFrames = 0;
        const double total = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - profStart)
                                 .count();
        acc[0] += total;
        acc[1] += profMod;
        acc[2] += profNode;
        acc[3] += profVirt;
        acc[4] += profSync;
        acc[5] += profTransport;
        acc[6] += profEnforce;
        acc[7] += profAudio;
        acc[8] += profGate;
        if (++profFrames >= 120) {
            std::fprintf(stderr,
                         "rona-prof tick=%.2f rest=%.2f mod=%.2f node=%.2f virt=%.2f "
                         "sync=%.2f transport=%.2f enforce=%.2f audio=%.2f gate=%.2f "
                         "dockRefresh=%d statusSet=%d\n",
                         acc[0] / profFrames, acc[0] / profFrames - (acc[1] + acc[2] + acc[3] +
                                                                     acc[4] + acc[5] + acc[6] +
                                                                     acc[7] + acc[8]) / profFrames,
                         acc[1] / profFrames, acc[2] / profFrames, acc[3] / profFrames,
                         acc[4] / profFrames, acc[5] / profFrames, acc[6] / profFrames,
                         acc[7] / profFrames, acc[8] / profFrames, g_dockRefreshCount,
                         g_statusSetCount);
            g_dockRefreshCount = 0;
            g_statusSetCount = 0;
            for (double& v : acc) v = 0.0;
            profFrames = 0;
        }
    }
}

void MainWindow::showClipMenu(int layer, int column, const QPoint& globalPos) {
    lastCell_ = std::make_pair(layer, column);
    rebuildInspector();
    core::PlayMode playMode = core::PlayMode::Loop;
    core::TriggerStyle triggerStyle = core::TriggerStyle::Normal;
    core::Autopilot autopilot = core::Autopilot::Off;
    int colorTag = 0;
    std::string localFile;
    bool empty = false;
    bool canSavePreset = false;
    bool hasClipGraph = false;
    bool canConvertToNode = false;

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size())) return;
        if (!clips[column]) {
            empty = true;
        } else {
            playMode = clips[column]->play_mode;
            triggerStyle = clips[column]->trigger;
            autopilot = clips[column]->autopilot;
            colorTag = clips[column]->color;
            if (clips[column]->source.contains("settings") &&
                clips[column]->source["settings"].is_object())
                localFile = stringSetting(clips[column]->source["settings"], "local_file");
            if (localFile.empty())
                localFile = clips[column]->source.value("path", std::string());
            const std::string sourceId = clips[column]->source.value("id", std::string());
            const bool codePage =
                clips[column]->source.contains("settings") &&
                clips[column]->source["settings"].is_object() &&
                clips[column]->source["settings"].value("mode", std::string("url")) == "code";
            canSavePreset = sourceId == "rona_nodes" ||
                            (sourceId == "browser_source" && codePage);
            hasClipGraph = clips[column]->clip_graph.has_value();
            canConvertToNode = !hasClipGraph && core::clipCanConvertToNode(*clips[column]);
        }
    }

    QMenu menu(this);

    if (empty) {
        QAction* newNodeClip = menu.addAction(QStringLiteral("New Node Clip"));
        newNodeClip->setToolTip(QStringLiteral("Create a visual/audio Node Editor clip"));
        newNodeClip->setData(QStringLiteral("rona_nodes"));
        menu.addSeparator();
        QMenu* midiMenu = menu.addMenu(QStringLiteral("New MIDI Clip (DAW)"));
        midiMenu->addAction(QStringLiteral("Empty MIDI Clip"))
            ->setData(QStringLiteral("midi_clip:empty"));
        midiMenu->addSeparator();
        midiMenu->addAction(QStringLiteral("Random Drum Groove"))
            ->setData(QStringLiteral("midi_clip:drum"));
        midiMenu->addAction(QStringLiteral("Random Bassline"))
            ->setData(QStringLiteral("midi_clip:bassline"));
        midiMenu->addAction(QStringLiteral("Random Pad Chords"))
            ->setData(QStringLiteral("midi_clip:pad"));
        midiMenu->addAction(QStringLiteral("Random Melody Motif"))
            ->setData(QStringLiteral("midi_clip:melody"));

        // Empty slot: offer the same source types as the Sources browser, loaded straight
        // into this cell instead of the first free slot of the selected layer.
        QMenu* add = menu.addMenu(QStringLiteral("Add source"));
        for (const CuratedSource& entry : availableSources()) {
            QAction* action = add->addAction(QString::fromLatin1(entry.label));
            action->setData(QString::fromLatin1(entry.id));
        }
        auto populateFamilyMenu = [](QMenu* targetMenu, const char* secName) {
            for (const core::SourceFamily& family : core::sourceFamilies()) {
                if (family.section != secName) continue;
                QMenu* familyMenu = targetMenu->addMenu(QString::fromStdString(family.name));
                QAction* plain = familyMenu->addAction(QStringLiteral("Default"));
                plain->setData(QStringLiteral("family:") + QString::fromStdString(family.id));
                for (const core::SourceFamilyPreset& preset : family.presets) {
                    QAction* action = familyMenu->addAction(QString::fromStdString(preset.name));
                    action->setData(QStringLiteral("family:") + QString::fromStdString(family.id) +
                                    QLatin1Char('/') + QString::fromStdString(preset.id));
                }
            }
        };
        QMenu* avMenu = add->addMenu(QStringLiteral("Audio Visual"));
        populateFamilyMenu(avMenu->addMenu(QStringLiteral("Beat / Drum")), "av_drum");
        populateFamilyMenu(avMenu->addMenu(QStringLiteral("Bassline")), "av_bassline");
        populateFamilyMenu(avMenu->addMenu(QStringLiteral("Melody")), "av_melody");

        QMenu* families = add->addMenu(QStringLiteral("Video sources"));
        populateFamilyMenu(families, "video");
        menu.addSeparator();
        if (clipboard_) {
            QAction* paste = menu.addAction(QStringLiteral("Paste clip"));
            connect(paste, &QAction::triggered, this,
                    [this, layer, column] { pasteClip(layer, column); });
        }
        QAction* eject = menu.addAction(QStringLiteral("Eject layer"));
        connect(eject, &QAction::triggered, this, [this, layer] { ejectLayer(layer); });

        const QAction* chosen = menu.exec(globalPos);
        if (!chosen) return;
        if (chosen->data().isValid())
            addCuratedSourceAt(chosen->data().toString(), layer, column);
        return;
    }

    menu.addAction(QStringLiteral("Preview clip"))
        ->setObjectName(QStringLiteral("preview"));
    menu.addAction(QStringLiteral("Trigger now"))->setObjectName(QStringLiteral("trigger"));
    QAction* editMidiAct = menu.addAction(QStringLiteral("Edit MIDI Clip"));
    connect(editMidiAct, &QAction::triggered, this, [this, layer, column] {
        selectCell(layer, column);
        showPanelDock(midiClipDock_);
    });
    if (!localFile.empty() && isMediaFile(QString::fromStdString(localFile))) {
        QAction* editAudioAct = menu.addAction(QStringLiteral("Edit Audio Clip"));
        connect(editAudioAct, &QAction::triggered, this, [this, layer, column] {
            selectCell(layer, column);
            showPanelDock(audioClipDock_);
            refreshAudioClipPanel();
        });
    }
    {
        bool isNodes = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer >= 0 && layer < static_cast<int>(comp_.layers.size()) &&
                column >= 0 && column < static_cast<int>(comp_.layers[layer].clips.size()) &&
                comp_.layers[layer].clips[column]) {
                isNodes =
                    (comp_.layers[layer].clips[column]->source.value("id", std::string()) ==
                     "rona_nodes");
            }
        }
        if (isNodes) {
            QAction* openNodesAct = menu.addAction(QStringLiteral("Open Node Editorâ€¦"));
            connect(openNodesAct, &QAction::triggered, this,
                    [this, layer, column] { openNodeEditor(layer, column); });
        }
    }
    if (hasClipGraph) {
        QAction* editNodesAct = menu.addAction(QStringLiteral("Edit Nodes..."));
        connect(editNodesAct, &QAction::triggered, this,
                [this, layer, column] { openNodeEditor(layer, column); });
    } else if (canConvertToNode) {
        QAction* convertAct = menu.addAction(QStringLiteral("Convert to Node"));
        convertAct->setToolTip(
            QStringLiteral("Convert this media clip into an editable node-composition clip"));
        connect(convertAct, &QAction::triggered, this, [this, layer, column] {
            convertClipToNode(layer, column);
        });
    }
    QAction* attachVisAct = menu.addAction(QStringLiteral("Attach / Change Visualâ€¦"));
    connect(attachVisAct, &QAction::triggered, this, [this, layer, column, globalPos] {
        showAttachVisualMenu(layer, column, globalPos);
    });

    menu.addSeparator();
    QAction* eject = menu.addAction(QStringLiteral("Eject layer"));
    connect(eject, &QAction::triggered, this, [this, layer] { ejectLayer(layer); });
    QAction* clearClipAction = menu.addAction(QStringLiteral("Clear clip"));
    connect(clearClipAction, &QAction::triggered, this,
            [this, layer, column] { this->clearClip(layer, column); });
    QAction* copy = menu.addAction(QStringLiteral("Copy clip"));
    connect(copy, &QAction::triggered, this, [this, layer, column] { copyClip(layer, column); });
    QAction* paste = menu.addAction(QStringLiteral("Paste clip"));
    paste->setEnabled(clipboard_.has_value());
    connect(paste, &QAction::triggered, this,
            [this, layer, column] { pasteClip(layer, column); });
    QAction* duplicate = menu.addAction(QStringLiteral("Duplicate clip"));
    connect(duplicate, &QAction::triggered, this,
            [this, layer, column] { duplicateClip(layer, column); });
    QAction* rename = menu.addAction(QStringLiteral("Rename..."));
    connect(rename, &QAction::triggered, this,
            [this, layer, column] { renameClip(layer, column); });
    QAction* savePreset = menu.addAction(QStringLiteral("Save as preset..."));
    savePreset->setEnabled(canSavePreset);
    savePreset->setToolTip(QStringLiteral(
        "Store this Website code page or node graph in the Sources browser"));
    connect(savePreset, &QAction::triggered, this,
            [this, layer, column] { saveSourcePreset(layer, column); });

    // Thumbnail stays a still. Updating it is an explicit action, never a timer.
    QMenu* thumbMenu = menu.addMenu(QStringLiteral("Thumbnail"));
    connect(thumbMenu->addAction(QStringLiteral("Update Thumbnail")), &QAction::triggered,
            this, [this, layer, column] { updateClipThumbnail(layer, column); });
    connect(thumbMenu->addAction(QStringLiteral("Custom Thumbnail...")), &QAction::triggered,
            this, [this, layer, column] { customClipThumbnail(layer, column); });

    QMenu* colorMenu = menu.addMenu(QStringLiteral("Color"));
    const char* colorNames[] = {"None", "Red", "Orange", "Yellow", "Green",
                                "Teal", "Blue", "Purple", "Pink"};
    for (int i = 0; i < 9; ++i) {
        QAction* action = colorMenu->addAction(QString::fromLatin1(colorNames[i]));
        action->setCheckable(true);
        action->setChecked(colorTag == i);
        connect(action, &QAction::triggered, this, [this, layer, column, i] {
            setClipColor(layer, column, i);
        });
    }

    menu.addSeparator();
    QAction* resetSpeed = menu.addAction(QStringLiteral("Reset speed"));
    connect(resetSpeed, &QAction::triggered, this,
            [this, layer, column] { resetClipSpeed(layer, column); });
    QAction* resetPosition = menu.addAction(QStringLiteral("Reset position"));
    connect(resetPosition, &QAction::triggered, this, [this, layer, column] {
        uint64_t id = 0;
        double start = 0.0;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
            const auto& clips = comp_.layers[layer].clips;
            if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                return;
            id = clips[column]->id;
            start = core::clipPlayStartSeconds(*clips[column],
                                               clips[column]->media_secs.value_or(0.0));
        }
        seekClipMedia(id, start);
    });
    QAction* showFile = menu.addAction(QStringLiteral("Show in File Explorer"));
    showFile->setEnabled(!localFile.empty());
    if (!localFile.empty()) {
        connect(showFile, &QAction::triggered, this, [localFile] {
            QDesktopServices::openUrl(
                QUrl::fromLocalFile(QFileInfo(QString::fromStdString(localFile))
                                        .absolutePath()));
        });
    }

    menu.addSeparator();

    QMenu* play = menu.addMenu(QStringLiteral("Play mode"));
    const std::pair<const char*, core::PlayMode> modes[] = {
        {"Loop", core::PlayMode::Loop},
        {"Ping-Pong", core::PlayMode::Bounce},
        {"Random", core::PlayMode::Random},
        {"Once & hold", core::PlayMode::OnceHold},
        {"Once & clear", core::PlayMode::OnceClear},
    };
    for (const auto& [name, mode] : modes) {
        auto* action = play->addAction(QString::fromLatin1(name));
        action->setCheckable(true);
        action->setChecked(playMode == mode);
        connect(action, &QAction::triggered, this, [this, layer, column, mode] {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            auto& clips = comp_.layers[layer].clips;
            if (column < static_cast<int>(clips.size()) && clips[column])
                clips[column]->play_mode = mode;
        });
    }

    QMenu* triggerMenu = menu.addMenu(QStringLiteral("Trigger style"));
    const std::pair<const char*, core::TriggerStyle> triggers[] = {
        {"Normal", core::TriggerStyle::Normal},
        {"Toggle", core::TriggerStyle::Toggle},
        {"Piano", core::TriggerStyle::Piano},
    };
    for (const auto& [name, style] : triggers) {
        auto* action = triggerMenu->addAction(QString::fromLatin1(name));
        action->setCheckable(true);
        action->setChecked(triggerStyle == style);
        connect(action, &QAction::triggered, this, [this, layer, column, style] {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            auto& clips = comp_.layers[layer].clips;
            if (column < static_cast<int>(clips.size()) && clips[column])
                clips[column]->trigger = style;
        });
    }

    QMenu* autoMenu = menu.addMenu(QStringLiteral("Autopilot"));
    const std::pair<const char*, core::Autopilot> autos[] = {
        {"Off", core::Autopilot::Off},           {"Next clip", core::Autopilot::Next},
        {"Previous clip", core::Autopilot::Previous}, {"Random clip", core::Autopilot::Random},
        {"First clip", core::Autopilot::First},  {"Last clip", core::Autopilot::Last},
    };
    for (const auto& [name, mode] : autos) {
        auto* action = autoMenu->addAction(QString::fromLatin1(name));
        action->setCheckable(true);
        action->setChecked(autopilot == mode);
        connect(action, &QAction::triggered, this, [this, layer, column, mode] {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            auto& clips = comp_.layers[layer].clips;
            if (column < static_cast<int>(clips.size()) && clips[column])
                clips[column]->autopilot = mode;
        });
    }

    const QAction* chosen = menu.exec(globalPos);
    if (chosen && chosen->objectName() == QStringLiteral("trigger"))
        trigger(layer, column);
    else if (chosen && chosen->objectName() == QStringLiteral("preview"))
        setPreview(layer, column);
}

void MainWindow::setPreviewStateLocked(int layer, int column) {
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    const auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size())) return;
    // Preview follows the triggered/selected clip without moving the edit selection
    // (lastCell_), so live triggering never forces a Clip inspector rebuild.
    if (!clips[column]) {
        mix_.preview.clip.reset();
        previewCell_.reset();
    } else {
        mix_.preview.clip = *clips[column];
        mix_.preview.generation++;
        previewCell_ =
            std::make_pair(static_cast<size_t>(layer), static_cast<size_t>(column));
    }
}

void MainWindow::setPreview(int layer, int column) {
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size())) return;
        setPreviewStateLocked(layer, column);
    }
    refreshGrid();
    applyPreviewSource();
}

void MainWindow::scheduleInspectorRebuild() {
    if (!inspectorRebuildTimer_) {
        inspectorRebuildTimer_ = new QTimer(this);
        inspectorRebuildTimer_->setSingleShot(true);
        // Coalesce rapid clip switching: during a live performance the inspector only
        // needs to catch up once the selection settles, never between trigger events.
        inspectorRebuildTimer_->setInterval(160);
        connect(inspectorRebuildTimer_, &QTimer::timeout, this,
                [this] { rebuildInspector(); });
    }
    inspectorRebuildTimer_->start();
}

bool MainWindow::previewClipTarget(int& layer, int& column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    const auto valid = [this](int l, int c) {
        if (l < 0 || l >= static_cast<int>(comp_.layers.size())) return false;
        const auto& clips = comp_.layers[l].clips;
        return c >= 0 && c < static_cast<int>(clips.size()) && clips[c];
    };
    // The monitor presents `mix_.preview.clip`; follow that id first, because the cell
    // bookkeeping can point somewhere else while the preview still shows an older clip.
    if (mix_.preview.clip) {
        const uint64_t id = mix_.preview.clip->id;
        for (size_t l = 0; l < comp_.layers.size(); ++l) {
            const auto& clips = comp_.layers[l].clips;
            for (size_t c = 0; c < clips.size(); ++c) {
                if (clips[c] && clips[c]->id == id) {
                    layer = static_cast<int>(l);
                    column = static_cast<int>(c);
                    return true;
                }
            }
        }
    }
    if (previewCell_) {
        layer = static_cast<int>(previewCell_->first);
        column = static_cast<int>(previewCell_->second);
        if (valid(layer, column)) return true;
    }
    layer = selectedLayer_;
    column = selectedColumn_;
    return valid(layer, column);
}

core::FitMode MainWindow::previewClipFit() {
    int layer = -1;
    int column = -1;
    if (!previewClipTarget(layer, column)) return core::FitMode::Fit;
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    return fitModeFromClipResize(comp_.layers[layer].clips[column]->resize_mode);
}

void MainWindow::setPreviewClipFit(core::FitMode mode) {
    int layer = -1;
    int column = -1;
    if (!previewClipTarget(layer, column)) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        core::Clip& clip = *comp_.layers[layer].clips[column];
        clip.resize_mode = clipResizeFromFitMode(mode);
        // An explicit Resize box wins over the mode in the renderer, so choosing a mode
        // clears the box; otherwise Fit/Fill/Stretch would look like nothing happened.
        clip.width = 0;
        clip.height = 0;
        // A manual gizmo resize writes scale, not width/height. Choosing a fit mode means
        // "size this clip by the mode", so the manual scale is reset to 100% as well.
        clip.scale_x = 100.0f;
        clip.scale_y = 100.0f;
        // Fit modes are canvas-relative: recentre the clip so the mode's rectangle sits on
        // the canvas instead of at the position left behind by a manual gizmo drag.
        clip.pos_x = 0.0f;
        clip.pos_y = 0.0f;
        clip.anchor_x = 0.0f;
        clip.anchor_y = 0.0f;
        for (const char* key : {"transform/scale", "transform/scale_x", "transform/scale_y",
                                "transform/pos_x", "transform/pos_y"}) {
            const auto it = clip.modulation.find(key);
            if (it == clip.modulation.end()) continue;
            it->second.base =
                (std::strcmp(key, "transform/scale") == 0 ||
                 std::strcmp(key, "transform/scale_x") == 0 ||
                 std::strcmp(key, "transform/scale_y") == 0)
                    ? 100.0f
                    : 0.0f;
        }
        // The monitor renders the preview copy, not the grid cell: refresh it by id so the
        // resize is visible even when the cell bookkeeping is stale.
        if (!mix_.preview.clip || mix_.preview.clip->id == clip.id)
            mix_.preview.clip = clip;
    }
    updatePreviewFitButton();
    rebuildInspector();
    setStatusNotice(QStringLiteral("Clip resize: %1")
                        .arg(QString::fromLatin1(core::fitModeName(mode))),
                    2.0);
}

void MainWindow::updatePreviewFitButton() {
    if (!previewFitButton_) return;
    int layer = -1;
    int column = -1;
    const bool have = previewClipTarget(layer, column);
    previewFitButton_->setEnabled(have);
    previewFitButton_->setText(
        QString::fromLatin1(core::fitModeName(have ? previewClipFit() : core::FitMode::Fit)));
}

void MainWindow::applyPreviewSource() {
    if (!clipPreview_) return;
    bool hasPreviewClip = false;
    QString clipName;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        hasPreviewClip = mix_.preview.clip.has_value();
        if (hasPreviewClip) clipName = QString::fromStdString(mix_.preview.clip->name);
    }
    // Studio preview is the selection only; Live shows the selection when one exists and
    // falls back to the composition. There is no source selector any more.
    clipPreview_->setSelectionCanvas(studioMode_ || hasPreviewClip);
    clipPreview_->setProgramCanvas(false);
    updatePreviewFitButton();
    if (previewInfo_) {
        QString text = QStringLiteral("PREVIEW - ");
        if (hasPreviewClip) {
            text += QStringLiteral("Selection - %1").arg(clipName);
        } else if (studioMode_) {
            text += QStringLiteral("No selection");
        } else {
            text += QStringLiteral("Composition");
        }
        text += QStringLiteral(" - %1x%2").arg(comp_.width).arg(comp_.height);
        previewInfo_->setText(text);
    }
}

void MainWindow::renameClipTo(int layer, int column, const QString& name) {
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clips[column]->name = name.toStdString();
        if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
            previewCell_->second == static_cast<size_t>(column))
            mix_.preview.clip = *clips[column];
    }
    refreshGrid();
    rebuildInspector();
}


float MainWindow::clipProgressFor(uint64_t clipId, const core::ModConfig& config) {
    // Only ClipPosition reads ModContext::clipProgress. Other modulation modes used to
    // trigger an OBS media-time query on every UI tick for every modulated parameter even
    // though the result was discarded.
    if (config.mode != core::ModMode::ClipPosition) return 0.0f;

    // Prefer the audio engine's authoritative playhead: it is a cheap in-memory read and
    // covers every stretched/native media clip without touching an OBS source mutex. The
    // clip's cached media duration comes from the model (media_secs), not from OBS.
    const auto head = render::AudioEngine::instance().playhead(clipId);
    if (head.valid) {
        double duration = 0.0;
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (mix_.preview.clip && mix_.preview.clip->id == clipId)
            duration = mix_.preview.clip->media_secs.value_or(
                mix_.preview.clip->duration.value_or(0.0));
        if (duration <= 0.0) {
            for (const auto& layer : comp_.layers) {
                for (const auto& slot : layer.clips) {
                    if (!slot || slot->id != clipId) continue;
                    duration = slot->media_secs.value_or(slot->duration.value_or(0.0));
                    break;
                }
                if (duration > 0.0) break;
            }
        }
        if (duration > 0.05) {
            return static_cast<float>(
                std::clamp(head.sourceSeconds / duration, 0.0, 1.0));
        }
    }

    // Media clips follow their own playhead. Everything else (HTML, image, text, generator)
    // has no duration, so Timeline mode runs over a window from the moment the clip went
    // live; without that, every Timeline slider is frozen at 0.
    const double duration = clipMediaDuration(clipId);
    if (duration > 0.0) {
        const double position = clipMediaPosition(clipId);
        return static_cast<float>(std::clamp(position / duration, 0.0, 1.0));
    }
    double activeSince = -1.0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const auto& layer : mix_.layers) {
            if (layer.clip_id != clipId) continue;
            if (layer.active_since > 0.0) activeSince = layer.active_since;
            break;
        }
    }
    if (activeSince < 0.0) return 0.0f;
    const double window = config.timelineSeconds > 0.05f ? config.timelineSeconds : 4.0;
    const double elapsed = std::max(0.0, time_ - activeSince);
    return static_cast<float>(std::fmod(elapsed / window, 1.0));
}

void MainWindow::updateClipModulation(const ModTickState& state) {
    core::ModContext context;
    context.time = time_;
    context.beat = clock_.beat();
    context.clipProgress = 0.0f;
    context.crossfaderPhase = state.crossfaderPhase;
    context.dashboard = state.dashboard;
    context.compositionFft = state.compFft;
    context.externalFft = state.extFft;
    context.clipFft = state.clipFft;
    context.envelopeElapsed = state.activeSince >= 0.0 ? time_ - state.activeSince : -1.0;

    auto bandsForMode = [&](core::ModMode mode, const core::ModContext& ctx) -> const std::array<float, 3>& {
        if (mode == core::ModMode::ClipFft) return ctx.clipFft;
        if (mode == core::ModMode::ExternalFft) return ctx.externalFft;
        return ctx.compositionFft;
    };

    auto updateEffectSlidersIn = [&](QWidget* container, const std::vector<core::Effect>& fxList,
                                     const core::ModContext& baseCtx, uint64_t ownerClipId) {
        if (!container || fxList.empty() || !container->isVisible()) return;
        for (ModSlider* slider : container->findChildren<ModSlider*>()) {
            if (!slider || !slider->isVisible() || !slider->property("fxParamKey").isValid())
                continue;
            const size_t idx = static_cast<size_t>(slider->property("fxIndex").toULongLong());
            if (idx >= fxList.size()) continue;
            const std::string key = slider->property("fxParamKey").toString().toStdString();
            const float minimum = slider->property("fxMin").toFloat();
            const float maximum = slider->property("fxMax").toFloat();
            const core::Effect& fx = fxList[idx];
            const core::Param* param = nullptr;
            if (key == "__mix__") {
                param = &fx.mix;
            } else {
                const auto it = fx.params.find(key);
                if (it != fx.params.end()) param = &it->second;
            }
            if (!param) continue;
            if (param->mod_config.mode == core::ModMode::Basic) continue;
            core::ModContext local = baseCtx;
            // Only Clip Position consumes clipProgress; probing OBS media time for every
            // Basic/FFT/BPM slider was an expensive per-tick source lookup.
            local.clipProgress =
                (ownerClipId != 0 && param->mod_config.mode == core::ModMode::ClipPosition)
                    ? clipProgressFor(ownerClipId, param->mod_config)
                    : 0.0f;
            slider->setBandLevels(bandsForMode(param->mod_config.mode, local));
            slider->setEffective(core::evaluateParam(*param, minimum, maximum, local));
        }
    };

    // Update Composition and Layer effect sliders only while their panel is visible and
    // expanded; hidden/collapsed panels no longer pay slider evaluation every tick.
    if (compEffectsBody_) {
        if (QWidget* host = compEffectsBody_->parentWidget(); host && host->isVisible()) {
            core::ModContext compCtx = context;
            compCtx.clipFft = state.compFft;
            updateEffectSlidersIn(host, comp_.effects, compCtx, 0);
        }
    }
    if (layerPanel_ && state.layer && layerPanel_->isVisible()) {
        core::ModContext layerCtx = context;
        layerCtx.clipFft = state.compFft;
        updateEffectSlidersIn(layerPanel_, state.layer->effects, layerCtx, 0);
    }

    if (!state.clip || !clipPanelVisible() || !clipBody_ || !clipBody_->isVisible()) return;
    const core::Clip& clip = *state.clip;

    updateEffectSlidersIn(clipBody_, clip.effects, context, clip.id);

    if (clipOpacitySlider_ && clipOpacitySlider_->isVisible()) {
        const auto mod = clip.modulation.find("video/opacity");
        if (mod != clip.modulation.end() && mod->second.mode != core::ModMode::Basic) {
            core::ModContext local = context;
            local.clipProgress = mod->second.mode == core::ModMode::ClipPosition
                                     ? clipProgressFor(clip.id, mod->second)
                                     : 0.0f;
            clipOpacitySlider_->setBandLevels(bandsForMode(mod->second.mode, local));
            clipOpacitySlider_->setEffective(
                core::evaluateModulationInRange(mod->second, 0.0f, 1.0f, local));
        }
    }
    if (clipSpeedSlider_ && clipSpeedSlider_->isVisible()) {
        clipSpeedSlider_->setEffective(clip.speed);
    }
    for (const auto& [key, slider] : clipInputSliders_) {
        if (!slider || !slider->isVisible()) continue;
        const auto it = clip.modulation.find(key);
        if (it == clip.modulation.end() || it->second.mode == core::ModMode::Basic) continue;
        core::ModContext local = context;
        local.clipProgress = it->second.mode == core::ModMode::ClipPosition
                                 ? clipProgressFor(clip.id, it->second)
                                 : 0.0f;
        slider->setBandLevels(bandsForMode(it->second.mode, local));
        slider->setEffective(core::evaluateModulationInRange(
            it->second, slider->minimum(), slider->maximum(), local));
    }
}

void MainWindow::updateNodeParamStream() {
    struct Candidate {
        uint64_t id = 0;
        const core::Clip* clip = nullptr;
        double activeSince = -1.0;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(4);
    std::array<float, 8> dashboard{};
    float crossfaderPhase = 0.5f;
    std::array<float, 3> compFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> extFft{0.0f, 0.0f, 0.0f};
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        dashboard = comp_.dashboard;
        crossfaderPhase = comp_.crossfader.position;
        compFft = mix_.compositionFft;
        extFft = mix_.externalFft;
        auto addCandidate = [&](const core::Clip& clip, double activeSince) {
            if (clip.source.value("id", std::string()) != "rona_nodes") return;
            for (const Candidate& taken : candidates)
                if (taken.id == clip.id) return;
            candidates.push_back({clip.id, &clip, activeSince});
        };
        if (previewCell_ && mix_.preview.clip) {
            double since = -1.0;
            const int layer = previewCell_->first;
            if (layer >= 0 && layer < static_cast<int>(mix_.layers.size()) &&
                render::runtimeActiveInDeck(mix_.layers[static_cast<size_t>(layer)],
                                            comp_.current_deck, previewCell_->second))
                since = mix_.layers[static_cast<size_t>(layer)].active_since;
            addCandidate(*mix_.preview.clip, since);
        }
        for (size_t l = 0; l < mix_.layers.size() && l < comp_.layers.size(); ++l) {
            const core::Clip* activeClip = render::activeClipFor(comp_, mix_.layers[l], l);
            if (!activeClip) continue;
            addCandidate(*activeClip, mix_.layers[l].active_since);
        }
        if (lastCell_) {
            const int layer = lastCell_->first;
            const int column = lastCell_->second;
            if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                const auto& clips = comp_.layers[layer].clips;
                if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column]) {
                    double since = -1.0;
                    if (layer < static_cast<int>(mix_.layers.size()) &&
                        render::runtimeActiveInDeck(mix_.layers[static_cast<size_t>(layer)],
                                                    comp_.current_deck,
                                                    static_cast<size_t>(column)))
                        since = mix_.layers[static_cast<size_t>(layer)].active_since;
                    addCandidate(*clips[column], since);
                }
            }
        }
    }
    if (candidates.empty()) return;

    struct Target {
        uint64_t id = 0;
        const core::NodeGraph* graph = nullptr;
        std::vector<std::pair<std::string, core::ModConfig>> mods;
        double activeSince = -1.0;
        int width = 1280;
        int height = 720;
        int speedPercent = 100;
    };
    std::vector<Target> targets;
    targets.reserve(candidates.size());
    // Parse graph JSON and collect modulations outside mix_.mutex: the render thread must
    // never wait behind JSON parsing on the UI thread.
    for (const Candidate& candidate : candidates) {
        const core::Clip& clip = *candidate.clip;
        bool hasActiveParamMod = false;
        for (const auto& [k, cfg] : clip.modulation) {
            if (cfg.mode != core::ModMode::Basic && k.rfind("param/", 0) == 0) {
                hasActiveParamMod = true;
                break;
            }
        }
        if (!hasActiveParamMod) continue;
        if (!clip.source.contains("settings") || !clip.source["settings"].is_object())
            continue;
        const core::json& settings = clip.source["settings"];
        if (!settings.contains("graph")) continue;
        const core::json& storedGraph = settings["graph"];
        std::string rawGraph;
        if (storedGraph.is_string()) {
            rawGraph = storedGraph.get<std::string>();
        } else if (storedGraph.is_object()) {
            rawGraph = storedGraph.dump();
        } else {
            continue;
        }
        // Cache the parsed graph per clip: previously every 30 Hz tick reparsed the whole
        // graph JSON, mutated it and serialized it back through OBS, forcing a full graph
        // recompile + audio-plan rebuild on the video thread for just a few parameter values.
        auto& cache = nodeParamGraphCache_[clip.id];
        if (cache.raw != rawGraph) {
            core::NodeGraph parsedGraph;
            if (storedGraph.is_object()) {
                parsedGraph = core::NodeGraph::fromJson(storedGraph);
            } else {
                const core::json parsed =
                    core::json::parse(rawGraph, nullptr, false);
                if (!parsed.is_discarded()) parsedGraph = core::NodeGraph::fromJson(parsed);
            }
            cache.graph = std::move(parsedGraph);
            cache.raw = std::move(rawGraph);
            // Graph contents changed: the renderer recompiles the full graph, so the next
            // evaluated patch must be sent again even if its numeric values match the old one.
            nodeParamPatchCache_.erase(clip.id);
        }
        const core::NodeGraph& graph = cache.graph;
        if (graph.exposed.empty()) continue;
        Target target;
        target.id = clip.id;
        target.graph = &cache.graph;
        target.activeSince = candidate.activeSince;
        target.width = settings.value("width", 1280);
        target.height = settings.value("height", 720);
        target.speedPercent = settings.value("speed_percent", 100);
        for (const core::NodeGraphExposed& entry : target.graph->exposed) {
            const std::string key = "param/" + std::to_string(entry.node) + ":" + entry.key;
            const auto it = clip.modulation.find(key);
            if (it == clip.modulation.end() || it->second.mode == core::ModMode::Basic)
                continue;
            target.mods.emplace_back(key, it->second);
        }
        if (target.mods.empty()) continue;
        targets.push_back(std::move(target));
    }
    if (targets.empty()) return;

    // Copy only the FFT bands needed by these targets, not the whole clip map.
    std::unordered_map<uint64_t, std::array<float, 3>> targetClipFft;
    targetClipFft.reserve(targets.size());
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const Target& target : targets) {
            if (const auto fit = mix_.clipFft.find(target.id); fit != mix_.clipFft.end())
                targetClipFft.emplace(target.id, fit->second);
        }
    }

    core::ModContext context;
    context.time = time_;
    context.beat = clock_.beat();
    context.dashboard = dashboard;
    context.crossfaderPhase = crossfaderPhase;
    context.compositionFft = compFft;
    context.externalFft = extFft;

    for (Target& target : targets) {
        std::array<float, 3> targetClipFftBands{0.0f, 0.0f, 0.0f};
        if (const auto fit = targetClipFft.find(target.id); fit != targetClipFft.end())
            targetClipFftBands = fit->second;
        core::json patch = core::json::object();
        bool anyPatch = false;
        for (const auto& [key, config] : target.mods) {
            const size_t colon = key.find(':');
            if (colon == std::string::npos || colon <= 6) continue;
            uint32_t nodeId = 0;
            try {
                nodeId = static_cast<uint32_t>(std::stoul(key.substr(6, colon - 6)));
            } catch (...) {
                continue;
            }
            const std::string paramKey = key.substr(colon + 1);
            core::ModContext local = context;
            local.clipFft = targetClipFftBands;
            local.envelopeElapsed =
                target.activeSince >= 0.0 ? time_ - target.activeSince : -1.0;
            if (config.mode == core::ModMode::ClipPosition)
                local.clipProgress = clipProgressFor(target.id, config);
            float minimum = 0.0f;
            float maximum = 1.0f;
            bool haveRange = false;
            if (const core::NodeGraphNode* node = target.graph->findNode(nodeId)) {
                if (const core::NodeTypeSpec* spec = core::findNodeType(node->type)) {
                    for (const core::NodeParamSpec& param : spec->params) {
                        if (param.key == paramKey &&
                            param.type == core::NodeParamSpec::Type::Float) {
                            minimum = param.minimum;
                            maximum = param.maximum;
                            haveRange = true;
                            break;
                        }
                    }
                }
            }
            const float value =
                haveRange ? core::evaluateModulationInRange(config, minimum, maximum, local)
                          : core::evaluateModulation(config, local);
            const std::string nodeKey = std::to_string(nodeId);
            if (!patch.contains(nodeKey) || !patch[nodeKey].is_object())
                patch[nodeKey] = core::json::object();
            patch[nodeKey][paramKey] = value;
            anyPatch = true;
        }
        if (!anyPatch) continue;
        const std::string patchText = patch.dump();
        std::string patchKey = patchText;
        patchKey += '|';
        patchKey += std::to_string(target.width);
        patchKey += '|';
        patchKey += std::to_string(target.height);
        patchKey += '|';
        patchKey += std::to_string(target.speedPercent);
        patchKey += '|';
        patchKey += std::to_string(comp_.bpm);
        auto& lastPatch = nodeParamPatchCache_[target.id];
        if (lastPatch == patchKey) continue;
        lastPatch = patchKey;
        // Lightweight patch update: topology is untouched, so the source only copies its
        // compiled graph and updates the modulated parameter values (no JSON graph parse,
        // no full recompilation, no full graph serialization per tick).
        core::json settings = core::json::object();
        settings["param_patch"] = patchText;
        settings["width"] = target.width;
        settings["height"] = target.height;
        settings["speed_percent"] = target.speedPercent;
        settings["bpm"] = comp_.bpm;
        render::SourceUpdate update;
        update.clip_id = target.id;
        update.id = "rona_nodes";
        update.settings = std::move(settings);
        render::sendSourceUpdate(mix_, std::move(update));
    }
}

void MainWindow::updateVirtualInput() {
#if defined(RONA_HAVE_OBS)
    const double now = time_;
    const double dt = virtualInputLast_ > 0.0
                          ? std::clamp(now - virtualInputLast_, 0.0, 0.25)
                          : 0.033;
    virtualInputLast_ = now;

    struct Target {
        uint64_t id = 0;
        // Pointer into comp_/the preview clip; stable for this UI-thread pass.
        const core::Clip* clip = nullptr;
        bool preview = false;
        double activeSince = -1.0;
    };
    std::vector<Target> targets;
    targets.reserve(8);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const size_t layers = std::min(mix_.layers.size(), comp_.layers.size());
        for (size_t l = 0; l < layers; ++l) {
            const auto& rt = mix_.layers[l];
            const core::Clip* slot = render::activeClipFor(comp_, rt, l);
            if (slot) targets.push_back({slot->id, slot, false, rt.active_since});
        }
        if (mix_.preview.clip) {
            const uint64_t previewId = mix_.preview.clip->id;
            const bool alreadyActive =
                std::any_of(targets.begin(), targets.end(),
                            [&](const Target& t) { return t.id == previewId; });
            if (!alreadyActive) {
                double since = -1.0;
                for (const auto& rt : mix_.layers) {
                    if (rt.clip_id == previewId && rt.active_since > 0.0) {
                        since = rt.active_since;
                        break;
                    }
                }
                targets.push_back({previewId, &*mix_.preview.clip, true, since});
            }
        }
    }

    auto needsInput = [](const core::Clip& clip) {
        if (clip.input_recording.is_object() &&
            clip.input_recording.value("enabled", false))
            return true;
        for (const auto& entry : clip.modulation)
            if (entry.first.rfind("input/", 0) == 0) return true;
        return false;
    };
    bool anyNeedsInput = false;
    for (const Target& target : targets) {
        if (needsInput(*target.clip)) {
            anyNeedsInput = true;
            break;
        }
    }
    if (!anyNeedsInput) {
        // No interactive clip is on screen: drop stale held-button state and skip the
        // context/FFT map snapshot entirely (the common case costs no allocations).
        virtualInputs_.clear();
        return;
    }

    std::array<float, 8> dashboard{};
    float crossfaderPhase = 0.5f;
    std::array<float, 3> compFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> extFft{0.0f, 0.0f, 0.0f};
    std::unordered_map<uint64_t, std::array<float, 3>> clipFftMap;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        dashboard = comp_.dashboard;
        crossfaderPhase = comp_.crossfader.position;
        compFft = mix_.compositionFft;
        extFft = mix_.externalFft;
        for (const Target& target : targets) {
            if (!needsInput(*target.clip)) continue;
            if (const auto fit = mix_.clipFft.find(target.id); fit != mix_.clipFft.end())
                clipFftMap.emplace(target.id, fit->second);
        }
    }

    std::unordered_set<uint64_t> seen;
    for (const Target& target : targets) {
        // Most clips have no virtual mouse/scroll bindings and no recorded take. Do not
        // acquire their OBS source thirty times a second just to discover that.
        if (!needsInput(*target.clip)) continue;

        // One composition context now owns sources for both the output and the preview
        // monitor (selection preview included), so ask the primary context first regardless
        // of whether the clip is only selected in preview.
        void* live = render::acquireSource(target.id, false);
        if (!live) live = render::acquireSource(target.id, true);
        if (!live) continue;
        auto* source = static_cast<obs_source_t*>(live);
        if (!(obs_source_get_output_flags(source) & OBS_SOURCE_INTERACTION)) {
            obs_source_release(source);
            continue;
        }

        seen.insert(target.id);
        VirtualInputState& state = virtualInputs_[target.id];
        const int width = std::max(2, static_cast<int>(obs_source_get_width(source)));
        const int height = std::max(2, static_cast<int>(obs_source_get_height(source)));

        core::ModContext context;
        context.time = now;
        context.beat = clock_.beat();
        context.dashboard = dashboard;
        context.crossfaderPhase = crossfaderPhase;
        context.compositionFft = compFft;
        context.externalFft = extFft;
        if (const auto fit = clipFftMap.find(target.id); fit != clipFftMap.end())
            context.clipFft = fit->second;
        context.clipProgress = 0.0f;
        context.envelopeElapsed =
            target.activeSince > 0.0 ? now - target.activeSince : -1.0;

        auto sendMove = [&](int32_t x, int32_t y) {
            if (state.x == x && state.y == y) return;
            state.x = x;
            state.y = y;
            obs_mouse_event event{};
            event.x = x;
            event.y = y;
            obs_source_send_mouse_move(source, &event, false);
        };
        auto sendClick = [&](int32_t button, bool up) {
            obs_mouse_event event{};
            event.x = state.x;
            event.y = state.y;
            obs_source_send_mouse_click(source, &event, button, up, 1);
        };
        auto sendWheel = [&](int delta) {
            obs_mouse_event event{};
            event.x = state.x;
            event.y = state.y;
            obs_source_send_mouse_wheel(source, &event, 0, delta);
        };

        // A recorded take wins over the sliders, so a performance can be replayed as an
        // animation while the sliders stay untouched.
        const core::json& recording = target.clip->input_recording;
        const bool hasRecording =
            recording.is_object() && recording.contains("events") &&
            recording["events"].is_array() && !recording["events"].empty() &&
            recording.value("enabled", false);
        if (hasRecording) {
            const core::json& events = recording["events"];
            const bool loop = recording.value("loop", true);
            const double duration = std::max(
                0.1, events.back().value("t", 0.0));
            state.replayTime += dt;
            if (state.replayTime > duration) {
                if (loop) {
                    state.replayTime = std::fmod(state.replayTime, duration);
                    state.nextEvent = 0;
                } else {
                    state.replayTime = duration;
                }
            }
            while (state.nextEvent < events.size() &&
                   events[state.nextEvent].value("t", 0.0) <= state.replayTime) {
                const core::json& item = events[state.nextEvent++];
                const std::string type = item.value("type", std::string());
                if (type == "move") {
                    sendMove(std::clamp(item.value("x", 0), 0, width - 1),
                             std::clamp(item.value("y", 0), 0, height - 1));
                } else if (type == "down" || type == "up") {
                    sendClick(item.value("button", (int)MOUSE_LEFT), type == "up");
                } else if (type == "wheel") {
                    sendWheel(item.value("delta", 0));
                }
            }
        } else {
            auto value = [&](const char* key, float fallback) {
                const auto it = target.clip->modulation.find(key);
                if (it == target.clip->modulation.end()) return fallback;
                // Timeline runs over each slider's own window, so the context is per key.
                core::ModContext local = context;
                if (it->second.mode == core::ModMode::ClipPosition)
                    local.clipProgress = clipProgressFor(target.id, it->second);
                return core::evaluateModulation(it->second, local);
            };
            const int32_t px = static_cast<int32_t>(std::lround(
                std::clamp(value("input/mouse_x", 0.5f), 0.0f, 1.0f) * (width - 1)));
            const int32_t py = static_cast<int32_t>(std::lround(
                std::clamp(value("input/mouse_y", 0.5f), 0.0f, 1.0f) * (height - 1)));
            sendMove(px, py);

            // Scroll is an absolute page position: 0 = top, 1 = bottom. Pages served by
            // Rona's own server receive it through the injected script and call scrollTo,
            // which is the only exact mapping possible (obs-browser exposes no JS API).
            const double scrollValue =
                std::clamp(value("input/scroll", 0.0f), 0.0f, 1.0f);
            if (render::html::serves(target.id)) {
                render::html::setScroll(target.id, scrollValue);
            } else {
                // A page loaded from the network cannot be told a position; scrub it by
                // sending wheel deltas proportional to how far the slider moved.
                if (state.scrollValue >= 0.0) {
                    const double moved = scrollValue - state.scrollValue;
                    if (std::fabs(moved) > 0.0005) {
                        state.scrollAccum += moved * 4000.0;
                        const int wheel = static_cast<int>(state.scrollAccum);
                        if (wheel != 0) {
                            sendWheel(-wheel);
                            state.scrollAccum -= wheel;
                        }
                    }
                }
            }
            state.scrollValue = scrollValue;

            auto button = [&](const char* key, bool& held, int32_t type) {
                const bool down = value(key, 0.0f) >= 0.5f;
                if (down == held) return;
                held = down;
                sendClick(type, !down);
            };
            button("input/click_left", state.left, MOUSE_LEFT);
            button("input/click_right", state.right, MOUSE_RIGHT);
            button("input/click_middle", state.middle, MOUSE_MIDDLE);
        }

        obs_source_release(source);
    }

    // Forget state for clips that are gone so a stale button cannot stay "held".
    for (auto it = virtualInputs_.begin(); it != virtualInputs_.end();) {
        if (!seen.count(it->first))
            it = virtualInputs_.erase(it);
        else
            ++it;
    }
#endif
}

core::TransformRect MainWindow::clipTransformRectFor(const core::Clip& clip) {
    float sourceW = static_cast<float>(comp_.width);
    float sourceH = static_cast<float>(comp_.height);
    if (void* live = render::acquireSource(clip.id, false)) {
        auto* source = static_cast<obs_source_t*>(live);
        sourceW = static_cast<float>(obs_source_get_width(source));
        sourceH = static_cast<float>(obs_source_get_height(source));
        obs_source_release(source);
    }
    if (sourceW <= 0.0f) sourceW = static_cast<float>(comp_.width);
    if (sourceH <= 0.0f) sourceH = static_cast<float>(comp_.height);
    return core::clipItemRect(clip, static_cast<float>(comp_.width),
                              static_cast<float>(comp_.height), sourceW, sourceH);
}

void MainWindow::writeTransform(uint64_t clipId, const core::TransformRect& rect,
                                bool applyScale) {
    const float compW = static_cast<float>(comp_.width);
    const float compH = static_cast<float>(comp_.height);
    if (compW <= 0.0f || compH <= 0.0f) return;

    float sourceW = compW;
    float sourceH = compH;
    if (void* live = render::acquireSource(clipId, false)) {
        auto* source = static_cast<obs_source_t*>(live);
        sourceW = static_cast<float>(obs_source_get_width(source));
        sourceH = static_cast<float>(obs_source_get_height(source));
        obs_source_release(source);
    }

    const float posX = (rect.cx - compW * 0.5f) / compW * 100.0f;
    const float posY = (rect.cy - compH * 0.5f) / compH * 100.0f;

    float baseW = 0.0f;
    float baseH = 0.0f;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (auto& layer : comp_.layers) {
            for (auto& slot : layer.clips) {
                if (!slot || slot->id != clipId) continue;
                baseW = 0.0f;
                baseH = 0.0f;
                core::clipBaseSize(*slot, compW, compH, sourceW, sourceH, baseW, baseH);
                break;
            }
        }
    }
    const float scaleX = baseW > 0.0f ? rect.w / baseW * 100.0f : 100.0f;
    const float scaleY = baseH > 0.0f ? rect.h / baseH * 100.0f : 100.0f;

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (auto& layer : comp_.layers) {
            for (auto& slot : layer.clips) {
                if (!slot || slot->id != clipId) continue;
                slot->pos_x = posX;
                slot->pos_y = posY;
                if (applyScale) {
                    slot->scale_x = scaleX;
                    slot->scale_y = scaleY;
                }
                // The inspector sliders read the modulation base, so keep it in step while
                // dragging, otherwise the bar would not follow the gizmo.
                auto setBase = [&](const char* key, float value) {
                    const auto it = slot->modulation.find(key);
                    if (it != slot->modulation.end()) it->second.base = value;
                };
                setBase("transform/pos_x", slot->pos_x);
                setBase("transform/pos_y", slot->pos_y);
                setBase("transform/scale", slot->scale_x);
                setBase("transform/scale_x", slot->scale_x);
                setBase("transform/scale_y", slot->scale_y);
                // The preview monitor renders its own copy of the clip, so refresh it here
                // as well: otherwise the gizmo moves but the preview picture stays stale.
                if (mix_.preview.clip && mix_.preview.clip->id == clipId)
                    mix_.preview.clip = *slot;
            }
        }
    }

    const std::map<std::string, float> values{{"transform/pos_x", posX},
                                              {"transform/pos_y", posY},
                                              {"transform/scale", scaleX},
                                              {"transform/scale_x", scaleX},
                                              {"transform/scale_y", scaleY}};
    for (auto& [key, slider] : clipInputSliders_) {
        const auto it = values.find(key);
        if (it == values.end() || !slider) continue;
        core::ModConfig config = slider->config();
        config.base = it->second;
        slider->setConfig(config);
        slider->setEffective(it->second);
    }
}


namespace {
Qt::CursorShape cursorForHandle(core::TransformHandle handle) {
    using core::TransformHandle;
    switch (handle) {
    case TransformHandle::NW:
    case TransformHandle::SE: return Qt::SizeFDiagCursor;
    case TransformHandle::NE:
    case TransformHandle::SW: return Qt::SizeBDiagCursor;
    case TransformHandle::N:
    case TransformHandle::S: return Qt::SizeVerCursor;
    case TransformHandle::E:
    case TransformHandle::W: return Qt::SizeHorCursor;
    case TransformHandle::Move: return Qt::SizeAllCursor;
    default: return Qt::ArrowCursor;
    }
}
} // namespace

PreviewDisplay* MainWindow::editDisplay() const {
    // The preview monitor is always the edit surface (gizmo); in Live the program shows the
    // same live canvas, in Studio it shows the taken snapshot.
    return clipPreview_;
}

void MainWindow::syncCanvasSize() {
    const int width = static_cast<int>(comp_.width);
    const int height = static_cast<int>(comp_.height);
    if (clipPreview_) clipPreview_->setCompositionSize(width, height);
    if (preview_) preview_->setCompositionSize(width, height);
    for (OutputWindow* output : outputs_)
        if (PreviewDisplay* display = output->display())
            display->setCompositionSize(width, height);
    if (canvasWidth_ && canvasWidth_->value() != width) {
        const QSignalBlocker block(canvasWidth_);
        canvasWidth_->setValue(width);
    }
    if (canvasHeight_ && canvasHeight_->value() != height) {
        const QSignalBlocker block(canvasHeight_);
        canvasHeight_->setValue(height);
    }
    if (canvasPreset_) {
        int match = -1;
        for (int i = 0; i < canvasPreset_->count(); ++i) {
            const QVariant data = canvasPreset_->itemData(i);
            if (!data.isValid()) continue;
            const QSize size = data.toSize();
            if (size.width() == width && size.height() == height) {
                match = i;
                break;
            }
        }
        if (match < 0) match = canvasPreset_->count() - 1; // "Custom"
        const QSignalBlocker block(canvasPreset_);
        canvasPreset_->setCurrentIndex(match);
    }
    // The aspect changed: let the monitors recompute their height from the new ratio.
    if (clipPreview_) clipPreview_->setProperty("aspectWidth", 0);
    if (preview_) preview_->setProperty("aspectWidth", 0);
    updateMonitorAspect();
    updateProgramLabel();
#if defined(RONA_HAVE_OBS)
    if (previewSource_) {
        obs_data_t* settings = obs_data_create();
        obs_data_set_int(settings, "width", width);
        obs_data_set_int(settings, "height", height);
        obs_source_update(static_cast<obs_source_t*>(previewSource_), settings);
        obs_data_release(settings);
    }
#endif
}

void MainWindow::updateProgramLabel() {
    if (!outputRes_) return;
    const QString fit = QString::fromLatin1(
        core::fitModeName(preview_ ? preview_->fitMode() : core::FitMode::Fit));
    const QString label =
        liveMode_ ? QStringLiteral("COMPOSITION") : QStringLiteral("PROGRAM");
    outputRes_->setText(
        QStringLiteral("%1  %2x%3 - %4").arg(label).arg(comp_.width).arg(comp_.height).arg(fit));
}

void MainWindow::updateMonitorAspect() {
    const double aspect = comp_.height > 0
                              ? static_cast<double>(comp_.width) /
                                    static_cast<double>(comp_.height)
                              : 16.0 / 9.0;
    auto fit = [aspect](PreviewDisplay* display, QFrame* frame) {
        if (!display || !frame) return;
        const int width = display->width();
        if (width <= 0) return;
        if (display->property("aspectWidth").toInt() == width) return;
        display->setProperty("aspectWidth", width);
        const int height =
            std::clamp(static_cast<int>(std::lround(width / aspect)), 120, 1600);
        display->setMaximumHeight(height);
        // The border lives on the frame: cap it too, so it hugs the image instead of
        // floating around a shorter widget.
        frame->setMaximumHeight(height + 4);
    };
    fit(clipPreview_, previewFrame_);
    fit(preview_, programFrame_);
}

OutputWindow* MainWindow::outputForScreen(QScreen* screen) const {
    if (!screen) return nullptr;
    for (OutputWindow* output : outputs_)
        if (output->targetScreen() == screen) return output;
    return nullptr;
}

void MainWindow::toggleOutputOn(QScreen* screen, core::FitMode mode, bool fullscreen) {
    if (!screen) return;
    if (OutputWindow* existing = outputForScreen(screen)) {
        existing->close();
        return;
    }
#if defined(RONA_HAVE_OBS)
    auto* output = new OutputWindow(previewSource_, static_cast<int>(comp_.width),
                                    static_cast<int>(comp_.height));
    output->setAttribute(Qt::WA_DeleteOnClose);
    output->setFitMode(mode);
    if (PreviewDisplay* display = output->display())
        display->setProgramCanvas(!liveMode_);
    outputs_.push_back(output);
    connect(output, &OutputWindow::closed, this, [this, output] {
        outputs_.erase(std::remove(outputs_.begin(), outputs_.end(), output), outputs_.end());
        emit outputsChanged();
    });
    output->openOn(screen, fullscreen);
    emit outputsChanged();
    const QSize size = screen->geometry().size();
    setStatusNotice(QStringLiteral("Output %1x%2 Â· %3")
                        .arg(size.width())
                        .arg(size.height())
                        .arg(QString::fromLatin1(core::fitModeName(mode))),
                    3.0);
#else
    (void)mode;
    (void)fullscreen;
#endif
}

void MainWindow::togglePrimaryFullscreen() {
    QScreen* target = screen();
    if (!target) target = QGuiApplication::primaryScreen();
    if (OutputWindow* existing = outputForScreen(target)) {
        existing->close();
        return;
    }
    toggleOutputOn(target, preview_ ? preview_->fitMode() : core::FitMode::Fit, true);
}

void MainWindow::closeAllOutputs() {
    const std::vector<OutputWindow*> outputs = outputs_;
    for (OutputWindow* output : outputs) output->close();
}

void MainWindow::destroyOutputs() {
    const std::vector<OutputWindow*> outputs = outputs_;
    outputs_.clear();
    for (OutputWindow* output : outputs) {
        output->hide();
        delete output;
    }
}

void MainWindow::showOutputsDialog() {
    if (outputsDialog_) {
        outputsDialog_->raise();
        outputsDialog_->activateWindow();
        return;
    }

    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Outputs"));
    dialog->setMinimumWidth(520);
    outputsDialog_ = dialog;

    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* title = new QLabel(
        QStringLiteral("PROGRAM  %1x%2").arg(comp_.width).arg(comp_.height), dialog);
    ui::applyStoredStyle(title, QStringLiteral("color:#F2F2F7;font-weight:600;"));
    layout->addWidget(title);

    auto* note = new QLabel(
        QStringLiteral("Kanvas dirender sekali pada resolusi project. Tiap output hanya "
                       "menampilkannya penuh di layar yang dipilih, sebagai window berbingkai "
                       "atau fullscreen (Fit = letterbox), jadi resolusi layar tidak mengubah "
                       "komposisi. Di output: F11 / double-click mengganti window/fullscreen, "
                       "Esc menutup."),
        dialog);
    note->setWordWrap(true);
    ui::applyStoredStyle(note, QStringLiteral("color:#6E6E73;font-size:10px;"));
    layout->addWidget(note);

    struct Row {
        QScreen* screen = nullptr;
        QCheckBox* open = nullptr;
        QComboBox* mode = nullptr;
        QComboBox* fit = nullptr;
    };
    std::vector<Row> rows;

    const QList<QScreen*> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        QScreen* screen = screens[i];
        auto* rowLayout = new QHBoxLayout();
        const QSize size = screen->geometry().size();
        auto* open = new QCheckBox(
            QStringLiteral("Screen %1 Â· %2x%3").arg(i + 1).arg(size.width()).arg(size.height()),
            dialog);
        auto* mode = new QComboBox(dialog);
        mode->addItem(QStringLiteral("Fullscreen"), 0);
        mode->addItem(QStringLiteral("Window"), 1);
        auto* fit = new QComboBox(dialog);
        fit->addItem(QStringLiteral("Fit"), static_cast<int>(core::FitMode::Fit));
        fit->addItem(QStringLiteral("Fill"), static_cast<int>(core::FitMode::Fill));
        fit->addItem(QStringLiteral("1:1"), static_cast<int>(core::FitMode::OneToOne));
        fit->addItem(QStringLiteral("Stretch"), static_cast<int>(core::FitMode::Stretch));

        OutputWindow* existing = outputForScreen(screen);
        open->setChecked(existing != nullptr);
        if (existing) {
            mode->setCurrentIndex(existing->fullscreen() ? 0 : 1);
            const int index = fit->findData(static_cast<int>(existing->fitMode()));
            if (index >= 0) fit->setCurrentIndex(index);
        }

        rowLayout->addWidget(open, 1);
        rowLayout->addWidget(mode);
        rowLayout->addWidget(fit);
        layout->addLayout(rowLayout);
        rows.push_back(Row{screen, open, mode, fit});

        connect(open, &QCheckBox::toggled, dialog, [this, screen, mode, fit](bool on) {
            if (on) {
                toggleOutputOn(screen, static_cast<core::FitMode>(fit->currentData().toInt()),
                               mode->currentData().toInt() == 0);
            } else if (OutputWindow* window = outputForScreen(screen)) {
                window->close();
            }
        });
        connect(fit, QOverload<int>::of(&QComboBox::activated), dialog,
                [this, screen, fit](int) {
                    if (OutputWindow* window = outputForScreen(screen))
                        window->setFitMode(
                            static_cast<core::FitMode>(fit->currentData().toInt()));
                });
        connect(mode, QOverload<int>::of(&QComboBox::activated), dialog,
                [this, screen, mode](int) {
                    if (OutputWindow* window = outputForScreen(screen))
                        window->setFullscreen(mode->currentData().toInt() == 0);
                });
    }

    auto* hint = new QLabel(
        QStringLiteral("Mapping (slice warp) menyusul; output saat ini adalah fullscreen "
                       "per layar."),
        dialog);
    hint->setWordWrap(true);
    ui::applyStoredStyle(hint, QStringLiteral("color:#6E6E73;font-size:10px;"));
    layout->addWidget(hint);

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto* closeAll = new QPushButton(QStringLiteral("Close all"), dialog);
    connect(closeAll, &QPushButton::clicked, this, &MainWindow::closeAllOutputs);
    buttons->addWidget(closeAll);
    auto* closeButton = new QPushButton(QStringLiteral("Close"), dialog);
    connect(closeButton, &QPushButton::clicked, dialog, &QDialog::close);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);

    // Keep the checkboxes truthful when an output is closed with Esc while this is open.
    connect(this, &MainWindow::outputsChanged, dialog, [this, rows] {
        for (const Row& row : rows) {
            const QSignalBlocker block(row.open);
            row.open->setChecked(outputForScreen(row.screen) != nullptr);
        }
    });

    dialog->show();
}

void MainWindow::setCanvasSize(int width, int height) {
    width = std::clamp(width, 16, 7680);
    height = std::clamp(height, 16, 4320);
    bool changed = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int oldW = static_cast<int>(comp_.width);
        const int oldH = static_cast<int>(comp_.height);
        if (oldW == width && oldH == height) {
            changed = false;
        } else if (oldW > 0 && oldH > 0) {
            const float sx = static_cast<float>(width) / static_cast<float>(oldW);
            const float sy = static_cast<float>(height) / static_cast<float>(oldH);
            comp_.width = static_cast<uint32_t>(width);
            comp_.height = static_cast<uint32_t>(height);
            // Normalised values (pos %, scale %, anchor) need no change; only the explicit
            // Resize box is in canvas pixels.
            for (auto& layer : comp_.layers) {
                for (auto& slot : layer.clips) {
                    if (!slot) continue;
                    if (slot->width > 0)
                        slot->width = std::max(1, static_cast<int>(std::lround(slot->width * sx)));
                    if (slot->height > 0)
                        slot->height =
                            std::max(1, static_cast<int>(std::lround(slot->height * sy)));
                }
            }
            for (auto& layer : comp_.layers)
                for (auto& slot : layer.clips)
                    if (slot) core::applyCanvasSize(*slot, width, height);
            if (mix_.preview.clip) {
                for (const auto& layer : comp_.layers)
                    for (const auto& slot : layer.clips)
                        if (slot && slot->id == mix_.preview.clip->id)
                            mix_.preview.clip = *slot;
            }
            changed = true;
        }
    }
    if (!changed) return;

    // Live sources keep their old texture until told otherwise; queue the new size for every
    // clip that renders at the canvas resolution.
    std::vector<render::SourceUpdate> updates;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const auto& layer : comp_.layers) {
            for (const auto& slot : layer.clips) {
                if (!slot) continue;
                const std::string id = slot->source.value("id", std::string());
                if (!core::sourceFollowsCanvas(id)) continue;
                render::SourceUpdate update;
                update.clip_id = slot->id;
                update.id = id;
                update.settings = slot->source.value("settings", core::json::object());
                updates.push_back(std::move(update));
            }
        }
    }
    for (render::SourceUpdate& update : updates)
        render::sendSourceUpdate(mix_, std::move(update));

    syncCanvasSize();
    refreshGrid();
    rebuildInspector();
    setStatusNotice(QStringLiteral("Canvas %1x%2").arg(width).arg(height), 2.5);
}

void MainWindow::setStudioMode(bool on) {
    studioMode_ = on;
    if (!on && !liveMode_) setLiveMode(true);
    if (studioButton_ && studioButton_->isChecked() != on) {
        QSignalBlocker block(studioButton_);
        studioButton_->setChecked(on);
    }
    if (studioAction_ && studioAction_->isChecked() != on) {
        QSignalBlocker block(studioAction_);
        studioAction_->setChecked(on);
    }
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        // `studioMode` in the mix state means "program is a taken snapshot", which is now
        // the inverse of Live, not of Studio.
        mix_.studioMode = !liveMode_;
        mix_.transformEdit.drag = 0;
        mix_.transformEdit.hover = 0;
    }
    if (applyTransformButton_) applyTransformButton_->setEnabled(!liveMode_);
    if (clipPreview_) clipPreview_->setTransformEditing(on);
    if (preview_) preview_->setTransformEditing(false);
    if (clipPreview_) {
        clipPreview_->setProgramCanvas(false);
        applyPreviewSource();
    }
    if (preview_) preview_->setProgramCanvas(!liveMode_);
    updateProgramLabel();
    for (OutputWindow* output : outputs_)
        if (PreviewDisplay* display = output->display())
            display->setProgramCanvas(!liveMode_);
    if (!liveMode_) render::takeProgram(mix_);
    transformDragActive_ = false;
    transformDrag_ = core::TransformHandle::None;
    if (auto* edit = editDisplay()) edit->setCursor(Qt::ArrowCursor);
}

void MainWindow::setLiveMode(bool on) {
    if (!on && !studioMode_) {
        // Both off would leave the program with no defined source; keep Studio on instead.
        setStudioMode(true);
    }
    liveMode_ = on;
    if (liveButton_ && liveButton_->isChecked() != on) {
        QSignalBlocker block(liveButton_);
        liveButton_->setChecked(on);
    }
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.studioMode = !liveMode_;
    }
    if (applyTransformButton_) applyTransformButton_->setEnabled(!liveMode_);
    if (preview_) preview_->setProgramCanvas(!liveMode_);
    for (OutputWindow* output : outputs_)
        if (PreviewDisplay* display = output->display())
            display->setProgramCanvas(!liveMode_);
    if (!liveMode_) {
        // Freeze the current live frame as the program when leaving Live.
        render::takeProgram(mix_);
    }
    updateProgramLabel();
    applyPreviewSource();
}

void MainWindow::transformPress(const QPointF& point, Qt::KeyboardModifiers modifiers,
                                Qt::MouseButton button) {
    (void)modifiers;
    PreviewDisplay* display = editDisplay();
    if (button != Qt::LeftButton || !display) return;
    float x = 0.0f;
    float y = 0.0f;
    if (!display->mapToComposition(point.toPoint(), x, y)) return;

    const float compW = static_cast<float>(comp_.width);
    const float compH = static_cast<float>(comp_.height);
    const core::FitRegion region =
        display->canvasRegion(static_cast<float>(display->width()),
                              static_cast<float>(display->height()));
    const float pxScale = region.w > 1.0f ? compW / region.w : 1.0f;
    const float tolerance = std::max(4.0f, 10.0f * pxScale);

    auto startDrag = [&](const core::Clip& clip) {
        const core::TransformRect rect = clipTransformRectFor(clip);
        const core::TransformHandle handle = core::hitTest(rect, x, y, tolerance);
        if (handle == core::TransformHandle::None) return;
        transformClipId_ = clip.id;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            mix_.transformEdit.clip_id = clip.id;
            mix_.transformEdit.drag = static_cast<int>(handle);
        }
        transformDragActive_ = true;
        transformDrag_ = handle;
        transformStartRect_ = rect;
        transformStartX_ = x;
        transformStartY_ = y;
        display->setCursor(cursorForHandle(handle));
    };

    // 1. The clip that already owns the gizmo.
    if (transformClipId_ != 0) {
        core::Clip selected;
        bool found = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (const auto& layer : comp_.layers)
                for (const auto& slot : layer.clips)
                    if (slot && slot->id == transformClipId_) {
                        selected = *slot;
                        found = true;
                    }
        }
        if (found &&
            core::hitTest(clipTransformRectFor(selected), x, y, tolerance) !=
                core::TransformHandle::None) {
            startDrag(selected);
            return;
        }
    }

    // 2. OBS behaviour: clicking picks the topmost clip under the pointer.
    int hitLayer = -1;
    int hitColumn = -1;
    uint64_t hitId = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (int layer = static_cast<int>(comp_.layers.size()) - 1; layer >= 0; --layer) {
            if (layer >= static_cast<int>(mix_.layers.size())) continue;
            const auto& runtime = mix_.layers[layer];
            const auto& clips = comp_.layers[layer].clips;
            if (!render::runtimeActiveInCurrentDeck(runtime, comp_.current_deck)) continue;
            if (!runtime.active || *runtime.active >= clips.size()) continue;
            const auto& slot = clips[*runtime.active];
            if (!slot) continue;
            if (core::hitTest(clipTransformRectFor(*slot), x, y, tolerance) ==
                core::TransformHandle::None)
                continue;
            hitLayer = layer;
            hitColumn = static_cast<int>(*runtime.active);
            hitId = slot->id;
            break;
        }
    }
    if (hitLayer < 0 || hitId == 0) return;

    lastCell_ = std::make_pair(hitLayer, hitColumn);
    rebuildInspector();
    core::Clip selected;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const auto& clips = comp_.layers[hitLayer].clips;
        if (hitColumn >= 0 && hitColumn < static_cast<int>(clips.size()) && clips[hitColumn])
            selected = *clips[hitColumn];
    }
    transformClipId_ = hitId;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.transformEdit.clip_id = hitId;
    }
    startDrag(selected);
}

void MainWindow::transformMove(const QPointF& point, Qt::KeyboardModifiers modifiers) {
    PreviewDisplay* display = editDisplay();
    if (!display) return;
    float x = 0.0f;
    float y = 0.0f;
    if (!display->mapToComposition(point.toPoint(), x, y)) return;

    const float compW = static_cast<float>(comp_.width);
    const float compH = static_cast<float>(comp_.height);
    if (compW <= 0.0f || compH <= 0.0f) return;
    const core::FitRegion region =
        display->canvasRegion(static_cast<float>(display->width()),
                              static_cast<float>(display->height()));
    const float pxScale = region.w > 1.0f ? compW / region.w : 1.0f;
    const float tolerance = std::max(4.0f, 10.0f * pxScale);

    if (!transformDragActive_) {
        if (transformClipId_ == 0) {
            display->setCursor(Qt::ArrowCursor);
            return;
        }
        core::Clip selected;
        bool found = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (const auto& layer : comp_.layers)
                for (const auto& slot : layer.clips)
                    if (slot && slot->id == transformClipId_) {
                        selected = *slot;
                        found = true;
                    }
        }
        if (!found) return;
        const core::TransformRect rect = clipTransformRectFor(selected);
        const core::TransformHandle handle = core::hitTest(rect, x, y, tolerance);
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            mix_.transformEdit.hover = static_cast<int>(handle);
        }
        display->setCursor(cursorForHandle(handle));
        return;
    }

    if (transformDrag_ == core::TransformHandle::Move) {
        core::TransformRect rect = transformStartRect_;
        rect.cx += x - static_cast<float>(transformStartX_);
        rect.cy += y - static_cast<float>(transformStartY_);
        if (!(modifiers & Qt::ControlModifier)) {
            const core::SnapOffset snap =
                core::snapOffset(rect, compW, compH, compW * 0.012f);
            rect.cx += snap.dx;
            rect.cy += snap.dy;
        }
        writeTransform(transformClipId_, rect, false);
    } else {
        const core::TransformRect rect = core::scaleRect(
            transformStartRect_, transformDrag_, x, y, modifiers & Qt::ShiftModifier,
            modifiers & Qt::AltModifier);
        writeTransform(transformClipId_, rect, true);
    }
}

void MainWindow::transformRelease(const QPointF& point) {
    (void)point;
    transformDragActive_ = false;
    transformDrag_ = core::TransformHandle::None;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.transformEdit.drag = 0;
    }
    if (auto* display = editDisplay()) display->setCursor(Qt::ArrowCursor);
}

void MainWindow::syncTransformTarget() {
    uint64_t id = 0;
    if (lastCell_) {
        const int layer = lastCell_->first;
        const int column = lastCell_->second;
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer >= 0 && layer < static_cast<int>(comp_.layers.size()) &&
            layer < static_cast<int>(mix_.layers.size())) {
            const auto& clips = comp_.layers[layer].clips;
            if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column])
                id = clips[column]->id;
        }
    }
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (transformClipId_ != id) {
            transformClipId_ = id;
            transformDragActive_ = false;
            transformDrag_ = core::TransformHandle::None;
            mix_.transformEdit.drag = 0;
            mix_.transformEdit.hover = 0;
        }
        mix_.transformEdit.clip_id = id;
    }
}

bool MainWindow::previewedClip(core::Clip& out) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (!mix_.preview.clip) return false;
    out = *mix_.preview.clip;
    return true;
}

void MainWindow::selectClipById(uint64_t clipId) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    for (size_t layer = 0; layer < comp_.layers.size(); ++layer) {
        const auto& clips = comp_.layers[layer].clips;
        for (size_t column = 0; column < clips.size(); ++column) {
            if (!clips[column] || clips[column]->id != clipId) continue;
            lastCell_ = std::make_pair(static_cast<int>(layer), static_cast<int>(column));
            rebuildInspector();
            return;
        }
    }
}

void MainWindow::setStatusNotice(const QString& text, double seconds) {
    statusNotice_ = text;
    statusNoticeUntil_ = time_ + seconds;
    if (status_) status_->setText(text);
}

void MainWindow::updateClipTransport() {
    if (!clipTrimBar_ || !lastCell_) return;
    const bool dragging = clipTrimBar_->isDragging();

    // comp_ is UI-thread owned (the renderer only reads snapshots under mix_.mutex), so
    // the selected clip lookup does not need a render-mutex acquisition every tick.
    const int layer = lastCell_->first;
    const int column = lastCell_->second;
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    const auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
    const core::Clip& clip = *clips[column];

    const bool panelVisible = clipPanelVisible();
    // The trim bar / playhead widgets are UI-only. Outside the Clip panel the only job
    // here is the one-time duration probe for untriggered media; skip OBS media queries
    // every tick once that duration is known.
    if (!panelVisible && clip.media_secs.has_value() && *clip.media_secs > 0.0) return;

    // Wait until the video thread has finished opening/restarting this clip's source before
    // calling obs_source_media_* on the UI thread; otherwise decoder startup blocks the UI.
    bool sourceBusy = false;
    bool sourceActiveOrPreview = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        auto scanLayers = [&](const core::Composition& c,
                              const std::vector<render::LayerRuntime>& lr,
                              const std::vector<uint64_t>* ready) {
            const size_t n = std::min(c.layers.size(), lr.size());
            for (size_t l = 0; l < n; ++l) {
                const core::Clip* slot = render::activeClipFor(c, lr[l], l);
                if (!slot || slot->id != clip.id) continue;
                sourceActiveOrPreview = true;
                if (ready) {
                    if (l >= ready->size() || (*ready)[l] != lr[l].generation) sourceBusy = true;
                }
            }
        };
        scanLayers(comp_, mix_.layers, &mix_.readyLayerGenerations);
        if (mix_.studioMode && mix_.program.valid) {
            // Program readiness is generation-scoped; treat any mismatch as busy.
            const size_t n = std::min(mix_.program.comp.layers.size(),
                                      mix_.program.layers.size());
            for (size_t l = 0; l < n; ++l) {
                const core::Clip* slot =
                    render::activeClipFor(mix_.program.comp, mix_.program.layers[l], l);
                if (!slot || slot->id != clip.id) continue;
                sourceActiveOrPreview = true;
                if (mix_.readyProgramGeneration != mix_.program.generation) sourceBusy = true;
            }
        }
        if (mix_.preview.clip && mix_.preview.clip->id == clip.id) {
            sourceActiveOrPreview = true;
            if (mix_.readyPreviewGeneration != mix_.preview.generation) sourceBusy = true;
        }
    }
    if (sourceBusy) return;

    double duration = clip.media_secs.value_or(0.0);
    if (duration <= 0.0) duration = clip.duration.value_or(0.0);
    double playhead = 0.0;
    if (const auto head = render::AudioEngine::instance().playhead(clip.id); head.valid) {
        playhead = head.sourceSeconds;
        if (duration <= 0.0) duration = clipMediaDuration(clip.id);
    } else if (sourceActiveOrPreview || panelVisible) {
        // A native (non-stretched) media source: read its clock only when its decoder is
        // ready/idle. Probe duration once and keep it in the clip model.
        if (duration <= 0.0) {
            const double liveDuration = clipMediaDuration(clip.id);
            if (liveDuration > 0.0) {
                duration = liveDuration;
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                auto& clipSlots = comp_.layers[layer].clips;
                if (column >= 0 && column < static_cast<int>(clipSlots.size()) &&
                    clipSlots[column]) {
                    clipSlots[column]->media_secs = liveDuration;
                    if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
                        previewCell_->second == static_cast<size_t>(column))
                        mix_.preview.clip = *clipSlots[column];
                }
                absorbUndoMetadata(clip.id, liveDuration);
                if (clipPanelVisible() && inspectorClipId_ == clip.id)
                    QTimer::singleShot(0, this, [this] { rebuildInspector(); });
            }
        }
        if (duration > 0.0) playhead = clipMediaPosition(clip.id);
    }
    if (duration <= 0.0) return;
    // The trim/playhead widgets are only visible in the Clip panel; skip their per-tick
    // updates while the user is on another panel (the duration probe above still runs).
    if (!panelVisible) return;

    const double trimIn = core::clipTrimInSeconds(clip, duration);
    const double trimOut = core::clipTrimOutSeconds(clip, duration);
    const double playStart = core::clipPlayStartSeconds(clip, duration);

    if (!dragging) {
        clipTrimBar_->setDuration(duration);
        clipTrimBar_->setRange(trimIn, trimOut);
        clipTrimBar_->setSnapGrid(trimSnapBeats_ * core::clipBeatSeconds(clip, comp_.bpm),
                                  trimBpmSnap_);
        clipTrimBar_->setStart(clip.cue_point >= 0.0f
                                   ? std::clamp(static_cast<double>(clip.cue_point), trimIn, trimOut)
                                   : -1.0);
        clipTrimBar_->setCuePoints(clip.cue_points);

        if (clipCueSpin_ && !clipCueSpin_->hasFocus()) {
            if (std::fabs(clipCueSpin_->minimum() - trimIn) > 1e-3 ||
                std::fabs(clipCueSpin_->maximum() - trimOut) > 1e-3 ||
                std::fabs(clipCueSpin_->value() - playStart) > 1e-3) {
                const QSignalBlocker block(clipCueSpin_);
                clipCueSpin_->setRange(trimIn, trimOut);
                clipCueSpin_->setValue(playStart);
            }
        }
        if (clipInSpin_ && !clipInSpin_->hasFocus()) {
            if (std::fabs(clipInSpin_->maximum() - duration) > 1e-3 ||
                std::fabs(clipInSpin_->value() - trimIn) > 1e-3) {
                const QSignalBlocker block(clipInSpin_);
                clipInSpin_->setRange(0.0, duration);
                clipInSpin_->setValue(trimIn);
            }
        }
        if (clipOutSpin_ && !clipOutSpin_->hasFocus()) {
            if (std::fabs(clipOutSpin_->maximum() - duration) > 1e-3 ||
                std::fabs(clipOutSpin_->value() - trimOut) > 1e-3) {
                const QSignalBlocker block(clipOutSpin_);
                clipOutSpin_->setRange(0.0, duration);
                clipOutSpin_->setValue(trimOut);
            }
        }
    }

    // Always keep the playhead live, even while an In/Out handle is being dragged, but
    // never pull it away from the mouse during a playhead scrub.
    if (!uiScrubActive_) clipTrimBar_->setPlayhead(playhead);
    if (clipPositionSlider_ && !uiScrubActive_ && duration > 0.0) {
        const int targetVal =
            static_cast<int>(std::clamp(playhead / duration * 1000.0, 0.0, 1000.0));
        if (clipPositionSlider_->value() != targetVal) {
            const QSignalBlocker block(clipPositionSlider_);
            clipPositionSlider_->setValue(targetVal);
        }
    }
    if (!uiScrubActive_ && clipPlayheadLabel_) {
        const QString text =
            QStringLiteral("%1 / %2 s").arg(playhead, 0, 'f', 2).arg(duration, 0, 'f', 2);
        if (clipPlayheadLabel_->text() != text) clipPlayheadLabel_->setText(text);
    }
}

QString MainWindow::audioStatusText() {
    if (time_ - audioStatusAt_ < 0.25) return audioStatusCache_;
    audioStatusAt_ = time_;
    uint64_t clipId = 0;
    const core::Clip* clipPtr = nullptr;
    bool found = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        // Prefer the clip selected in the Inspector when it is playing, so the readout
        // matches what the user is looking at.
        if (lastCell_ && lastCell_->first >= 0 &&
            lastCell_->first < static_cast<int>(mix_.layers.size()) &&
            lastCell_->first < static_cast<int>(comp_.layers.size())) {
            const int layer = lastCell_->first;
            const int column = lastCell_->second;
            const auto& rt = mix_.layers[layer];
            const auto& clips = comp_.layers[layer].clips;
            if (render::runtimeActiveInDeck(rt, comp_.current_deck,
                                            static_cast<size_t>(std::max(0, column))) &&
                column >= 0 && column < static_cast<int>(clips.size()) && clips[column]) {
                clipPtr = &*clips[column];
                found = true;
            }
        }
        if (!found) {
            for (size_t l = 0; l < mix_.layers.size(); ++l) {
                clipPtr = render::activeClipFor(comp_, mix_.layers[l], l);
                if (clipPtr) {
                    found = true;
                    break;
                }
            }
        }
    }
    if (!found || !clipPtr) {
        audioStatusCache_.clear();
        return audioStatusCache_;
    }
    const core::Clip& clip = *clipPtr;
    clipId = clip.id;

#if defined(RONA_HAVE_OBS)
    const auto status = render::AudioEngine::instance().status(clipId);
    const float projectBpm = comp_.bpm;
    const double rate = static_cast<double>(core::clipPlaybackRate(clip, projectBpm));
    QString state;
    const bool hasFile = !clipMediaFile(clip).empty();
    if (!hasFile) {
        // Browser/generator/camera clips have no PCM we can stretch: OBS handles them.
        state = QStringLiteral("native");
    } else if (!core::clipNeedsStretch(clip, projectBpm)) {
        state = QStringLiteral("native (speed %1, clock %2)")
                    .arg(rate, 0, 'f', 2)
                    .arg(clip.transport_mode);
    } else if (status.playing) {
        state = QStringLiteral("stretch %1x").arg(rate, 0, 'f', 2);
    } else if (status.pending) {
        state = QStringLiteral("decodeâ€¦ (speed %1)").arg(rate, 0, 'f', 2);
    } else {
        state = QStringLiteral("GAGAL decode, native (speed %1)").arg(rate, 0, 'f', 2);
    }
    audioStatusCache_ = QStringLiteral("  â€¢  audio: ") + state;
    return audioStatusCache_;
#else
    audioStatusCache_.clear();
    return audioStatusCache_;
#endif
}

void MainWindow::gateNativeAudio() {
    // Small vector + linear lookup: layer counts are tiny and this runs every UI tick, so
    // avoid allocating an unordered_set bucket array thirty times a second.
    std::vector<uint64_t> activeIds;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const core::Composition* comp = &comp_;
        const std::vector<render::LayerRuntime>* layers = &mix_.layers;
        if (mix_.studioMode && mix_.program.valid) {
            comp = &mix_.program.comp;
            layers = &mix_.program.layers;
        }
        activeIds.reserve(std::min(layers->size(), comp->layers.size()));
        for (size_t l = 0; l < layers->size() && l < comp->layers.size(); ++l) {
            const core::Clip* slot = render::activeClipFor(*comp, (*layers)[l], l);
            if (!slot) continue;
            if (std::find(activeIds.begin(), activeIds.end(), slot->id) == activeIds.end())
                activeIds.push_back(slot->id);
        }
    }
    // Anything that was on the output and is now gone must not keep playing its native
    // audio: the video item is removed, but the cached OBS source would otherwise still be
    // monitored and audible.
    const bool unchanged = activeIds == lastOutputClipIds_;
    if (unchanged) return;
    for (uint64_t id : lastOutputClipIds_) {
        if (std::find(activeIds.begin(), activeIds.end(), id) != activeIds.end()) continue;
        render::queueSilenceClip(id);
        audioLog("native silenced clip=%llu", static_cast<unsigned long long>(id));
    }
    lastOutputClipIds_ = std::move(activeIds);
}

void MainWindow::syncAudioEngine() {
#if defined(RONA_HAVE_OBS)
    auto& engine = render::AudioEngine::instance();
    if (!engine.running()) {
        // No engine, no authoritative playhead: the sources run their own clock instead of
        // freezing on a stale position from a previous session.
        render::clearExternalPlayheads();
        return;
    }
    engine.setMasterOutputPair(comp_.master_output_pair);

    struct Pending {
        // The clip lives in comp_ or the program snapshot and stays put while this function
        // runs (both are UI-thread owned), so a pointer avoids copying the full clip
        // (including its JSON) thirty times a second.
        const core::Clip* clip = nullptr;
        uint64_t generation = 0;
        float volume = 1.0f;
        float pan = 0.0f;
        int layerIndex = -1;
        bool routeToLayerFx = false;
        int directOutputPair = -1;
    };
    std::vector<Pending> pending;   // clips that need stretching
    std::vector<Pending> active;    // every active output clip, for the diagnostic log
    pending.reserve(8);
    active.reserve(8);
    // The engine applies the composition master once per voice. Master and crossfader are
    // performance controls and stay live in Studio too, exactly like ProgramView, so audio
    // and video never disagree while the program is a snapshot.
    float master = comp_.master;
    core::Crossfader performanceCrossfader = comp_.crossfader;
    // Diagnostic switch: force every clip through the stretcher so the audio path can be
    // validated without changing the project's speed.
    const bool forceStretch = qEnvironmentVariableIsSet("RONA_AUDIO_STRETCH");
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        // In Studio the audience hears the program (the taken snapshot), not the preview.
        // Otherwise a trigger that has not been taken would swap the audio while the
        // program still shows the old clip.
        const core::Composition* audioComp = &comp_;
        const std::vector<render::LayerRuntime>* audioLayers = &mix_.layers;
        if (mix_.studioMode && mix_.program.valid) {
            audioComp = &mix_.program.comp;
            audioLayers = &mix_.program.layers;
        }
        master = comp_.master;
        performanceCrossfader = comp_.crossfader;
        bool anySolo = false;
        for (size_t l = 0; l < audioComp->layers.size(); ++l) {
            const core::Layer& perf = l < comp_.layers.size() ? comp_.layers[l]
                                                               : audioComp->layers[l];
            anySolo = anySolo || perf.solo;
        }
        const size_t layers = std::min(audioLayers->size(), audioComp->layers.size());
        for (size_t l = 0; l < layers; ++l) {
            const auto& rt = (*audioLayers)[l];
            const core::Clip* slot = render::activeClipFor(*audioComp, rt, l);
            if (!slot) continue;
            uint64_t generation = rt.generation;
            // A retrigger of the same clip restarts the shared source, so the program video
            // restarts too; follow the live generation so the audio is re-seated with it.
            if (audioComp != &comp_ && l < mix_.layers.size()) {
                const auto& liveRt = mix_.layers[l];
                if (liveRt.active && liveRt.active == rt.active &&
                    liveRt.active_deck == rt.active_deck)
                    generation = std::max(generation, liveRt.generation);
            }
            active.push_back({slot, generation});
            // Layer M/A, gate, bus/crossfader, layer+clip pan and clip dB all come from the
            // shared helper. Layer Control faders/gates are live performance controls even in
            // Studio, so take them from the live composition at the same layer index. The
            // engine applies the composition master itself, so pass 1.0f here to avoid
            // multiplying it twice.
            const core::Layer& perfLayer =
                l < comp_.layers.size() ? comp_.layers[l] : audioComp->layers[l];
            const core::LayerGain baseGain =
                core::layerGain(perfLayer, performanceCrossfader, 1.0f, &*slot, anySolo);
            // Route into the layer's audio bus. Bus settings are performance controls, so they
            // come from the live composition even when the program is a Studio snapshot.
            const int directPair = core::directAudioOutputPair(perfLayer.audio_output);
            const core::LayerGain gain = directPair >= 0
                                             ? baseGain
                                             : core::routeThroughAudioBus(
                                                   baseGain, comp_.audio_buses,
                                                   perfLayer.audio_output);
            active.back().volume = gain.audio;
            active.back().pan = gain.pan;
            // Native clips always get an engine voice: the engine owns the playhead, so
            // video, audio and every monitor share one clock, pausing works, and a clip at
            // 1x is not silent (the source never renders its own audio).
            const std::string sourceKeyId = slot->source.value("id", std::string());
            const bool nativeMedia = sourceKeyId == "rona_media";
            // Every file-backed media clip (legacy ffmpeg/vlc sources or split ClipGraph
            // audio lanes) is voiced by AudioEngine; nativeShouldBeMuted then silences the
            // source's own audio to avoid doubles. Muted audio lanes are excluded.
            const bool engineAudio = core::clipNeedsEngineAudio(*slot);
            bool layerHasActiveFx = false;
            for (const auto& afx : audioComp->layers[l].audio_effects) {
                if (afx.active()) {
                    layerHasActiveFx = true;
                    break;
                }
            }
            if (!core::isPureMidiClipSource(slot->source) &&
                 !slot->midi_clip.mute_media_audio &&
                 (nativeMedia || engineAudio || directPair >= 0 || forceStretch ||
                  layerHasActiveFx || core::clipNeedsStretch(*slot, comp_.bpm) ||
                  core::clipNeedsPreciseTrimLoop(*slot) ||
                  core::clipGraphHasAudioLane(*slot) ||
                  core::clipUsesAudioEditor(slot->audio_edit))) {
                 // Sample gain is applied only to the clip's own audio voice, never to the
                 // layer gain that also feeds the layer's MIDI instrument track.
                 float pendingVolume =
                     gain.audio * core::sampleGainLinear(slot->sample_gain_db);
                 float pendingPan = gain.pan;
                 syntetika::media::MediaLaneConfig audioLane;
                 if (core::clipGraphAudioLane(*slot, comp_.bpm, audioLane)) {
                     // Split ClipGraph: apply the media.audio node's own clip gain/pan
                     // (layer/bus/master gains from layerGain stay untouched).
                     const float mirrorClipGain =
                         std::pow(10.0f, std::clamp(slot->volume_db, -60.0f, 12.0f) / 20.0f);
                     const float nodeClipGain =
                         std::pow(10.0f, std::clamp(audioLane.volumeDb, -60.0f, 12.0f) / 20.0f);
                     pendingVolume =
                         (mirrorClipGain > 1e-6f ? gain.audio * (nodeClipGain / mirrorClipGain)
                                                 : gain.audio * nodeClipGain) *
                         core::sampleGainLinear(audioLane.sampleGainDb);
                     pendingPan = std::clamp(gain.pan - slot->pan + audioLane.pan, -1.0f, 1.0f);
                 }
                 pending.push_back({&*slot, generation, pendingVolume, pendingPan,
                                    static_cast<int>(l), layerHasActiveFx, directPair});
            }
        }
        // A selected preview-only warped video clip needs the engine clock too so its
        // Preview Monitor retimes to the warp map before it is triggered onto a layer.
        // The voice is silent (volume 0): it only publishes the source-time playhead.
        if (mix_.preview.clip && core::clipVideoFollowsWarp(*mix_.preview.clip)) {
            const uint64_t previewId = mix_.preview.clip->id;
            bool alreadyActive = false;
            for (const Pending& item : active) {
                if (item.clip && item.clip->id == previewId) {
                    alreadyActive = true;
                    break;
                }
            }
            if (!alreadyActive) {
                Pending item;
                item.clip = &*mix_.preview.clip;
                item.generation = mix_.preview.generation;
                item.volume = 0.0f;
                item.pan = 0.0f;
                item.layerIndex = -1;
                pending.push_back(item);
            }
        }
    }

    // Sync DAW Layer Instrument Tracks (Built-in Synths/Drums & VST Instruments + Layer Audio FX)
    // Fingerprinted per tick so idle 30 Hz ticks do 0 heap allocations, 0 `MidiClipData` copies,
    // and 0 mutex acquisitions on `LayerSynthEngine` / `NodeGraphSource`.
    {
        auto hashMix = [](uint64_t& h, uint64_t v) {
            h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        };
        auto hashStr = [&](uint64_t& h, const std::string& s) {
            uint64_t sh = 14695981039346656037ULL;
            for (unsigned char c : s) {
                sh ^= c;
                sh *= 1099511628211ULL;
            }
            hashMix(h, sh);
        };
        auto hashFloat = [&](uint64_t& h, float f) {
            uint32_t bits = 0;
            std::memcpy(&bits, &f, sizeof(bits));
            hashMix(h, bits);
        };
        auto hashMidiData = [&](const core::MidiClipData& mc) -> uint64_t {
            uint64_t mh = 14695981039346656037ULL;
            hashFloat(mh, mc.length_beats);
            hashMix(mh, static_cast<uint64_t>(mc.scale_root));
            hashMix(mh, static_cast<uint64_t>(mc.scale_mode));
            hashMix(mh, mc.mute_media_audio ? 1ULL : 0ULL);
            hashMix(mh, mc.notes.size());
            for (const auto& n : mc.notes) {
                hashMix(mh, static_cast<uint64_t>(n.pitch & 0xFF));
                hashFloat(mh, static_cast<float>(n.start));
                hashFloat(mh, static_cast<float>(n.length));
                hashFloat(mh, n.velocity);
                hashFloat(mh, n.chance);
            }
            return mh == 0 ? 1ULL : mh;
        };

        std::vector<render::LayerTrackSpec> layerTracks;
        render::CompositionAudioFxChain masterFxChain;
        double trackBpm = 120.0;
        bool needTrackPublish = false;
        uint64_t previewPushHash = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            const core::Composition* audioComp =
                (mix_.studioMode && mix_.program.valid) ? &mix_.program.comp : &comp_;
            const std::vector<render::LayerRuntime>* audioLayers =
                (mix_.studioMode && mix_.program.valid) ? &mix_.program.layers : &mix_.layers;
            trackBpm = std::max(1.0, static_cast<double>(clock_.bpm()));

            bool anySolo = false;
            for (size_t l = 0; l < audioComp->layers.size(); ++l) {
                const core::Layer& perf = l < comp_.layers.size() ? comp_.layers[l]
                                                                   : audioComp->layers[l];
                anySolo = anySolo || perf.solo;
            }

            uint64_t syncHash = 14695981039346656037ULL;
            hashFloat(syncHash, static_cast<float>(trackBpm));
            hashMix(syncHash, transportPaused_ ? 1ULL : 0ULL);
            hashMix(syncHash, audioComp->layers.size());
            hashMix(syncHash, audioComp->audio_effects.size());
            for (const auto& fx : audioComp->audio_effects) {
                hashStr(syncHash, fx.kind);
                hashStr(syncHash, fx.plugin_path);
                hashMix(syncHash, fx.enabled ? 1ULL : 0ULL);
                hashFloat(syncHash, fx.mix);
                if (!fx.params.is_null() && !fx.params.empty())
                    hashStr(syncHash, fx.params.dump());
            }
            if (cachedLayerMidi_.size() < audioComp->layers.size()) {
                cachedLayerMidi_.resize(audioComp->layers.size());
            }

            std::vector<uint64_t> perLayerMidiHashes(audioComp->layers.size(), 0);
            for (size_t l = 0; l < audioComp->layers.size(); ++l) {
                const core::Layer& lay = audioComp->layers[l];
                if (!lay.instrument.active() && !lay.instrument.midi_out_enabled &&
                    lay.audio_effects.empty())
                    continue;

                hashMix(syncHash, l);
                hashStr(syncHash, lay.instrument.kind);
                hashStr(syncHash, lay.instrument.plugin_path);
                hashMix(syncHash, lay.instrument.bypass ? 1 : 0);
                hashFloat(syncHash, lay.instrument.gain);
                hashMix(syncHash, static_cast<uint64_t>(lay.instrument.midi_channel));
                hashMix(syncHash, lay.instrument.midi_out_enabled ? 1ULL : 0ULL);
                hashStr(syncHash, lay.instrument.midi_out_device);
                hashMix(syncHash, static_cast<uint64_t>(lay.instrument.midi_out_channel));
                hashFloat(syncHash, lay.instrument.midi_out_offset_ms);
                if (!lay.instrument.params.is_null() && !lay.instrument.params.empty())
                    hashStr(syncHash, lay.instrument.params.dump());

                hashMix(syncHash, lay.audio_effects.size());
                for (const auto& fx : lay.audio_effects) {
                    hashStr(syncHash, fx.kind);
                    hashStr(syncHash, fx.plugin_path);
                    hashMix(syncHash, fx.enabled ? 1ULL : 0ULL);
                    hashFloat(syncHash, fx.mix);
                    if (!fx.params.is_null() && !fx.params.empty())
                        hashStr(syncHash, fx.params.dump());
                }

                const core::Clip* activeClip = nullptr;
                if (l < audioLayers->size()) {
                    const auto& rt = (*audioLayers)[l];
                    activeClip = render::activeClipFor(*audioComp, rt, l);
                    if (activeClip) {
                        hashMix(syncHash, activeClip->id);
                        hashMix(syncHash, rt.generation);
                        hashMix(syncHash,
                                (activeClip->direction != 2 && !transportPaused_) ? 1 : 0);
                        const core::MidiClipData* midiSrc = &activeClip->midi_clip;
                        if (liveMidiPreviewData_ && liveMidiPreviewClipId_ == activeClip->id) {
                            midiSrc = &*liveMidiPreviewData_;
                        }
                        const uint64_t mHash = hashMidiData(*midiSrc);
                        perLayerMidiHashes[l] = mHash;
                        hashMix(syncHash, mHash);
                    }
                }
                const core::Layer& perf =
                    l < comp_.layers.size() ? comp_.layers[l] : audioComp->layers[l];
                const core::LayerGain baseGain =
                    core::layerGain(perf, performanceCrossfader, 1.0f, activeClip, anySolo);
                const int directPair = core::directAudioOutputPair(perf.audio_output);
                const core::LayerGain routedGain = directPair >= 0
                                                       ? baseGain
                                                       : core::routeThroughAudioBus(
                                                             baseGain, comp_.audio_buses,
                                                             perf.audio_output);
                hashFloat(syncHash, routedGain.audio);
                hashFloat(syncHash, routedGain.pan);
                hashMix(syncHash, static_cast<uint64_t>(directPair + 1));
                hashMix(syncHash, (static_cast<int>(l) == selectedLayer_) ? 1 : 0);
            }

            if (syncHash == 0) syncHash = 1ULL;
            if (syncHash != lastLayerTracksSyncHash_) {
                lastLayerTracksSyncHash_ = syncHash;
                needTrackPublish = true;
                masterFxChain.audioFx = audioComp->audio_effects;
                masterFxChain.vstAudioFx.resize(masterFxChain.audioFx.size());
                for (size_t f = 0; f < masterFxChain.audioFx.size(); ++f) {
                    const auto& fx = masterFxChain.audioFx[f];
                    if ((fx.kind == "vst" || !fx.plugin_path.empty()) && !fx.plugin_path.empty()) {
                        masterFxChain.vstAudioFx[f] = engine.acquireUiVstPlugin(
                            "comp_fx_" + std::to_string(f), fx.plugin_path, fx.state_b64);
                    }
                }
                layerTracks.reserve(audioComp->layers.size());
                for (size_t l = 0; l < audioComp->layers.size(); ++l) {
                    const core::Layer& lay = audioComp->layers[l];
                    if (!lay.instrument.active() && !lay.instrument.midi_out_enabled &&
                        lay.audio_effects.empty())
                        continue;

                    render::LayerTrackSpec tr;
                    tr.layerIndex = l;
                    tr.instrument = lay.instrument;
                    if (tr.instrument.kind == "vst" && !tr.instrument.plugin_path.empty()) {
                        tr.vstInstrument = engine.acquireUiVstPlugin(
                            "layer_inst_" + std::to_string(l), tr.instrument.plugin_path,
                            tr.instrument.state_b64);
                    }
                    tr.audioFx = lay.audio_effects;
                    tr.vstAudioFx.resize(tr.audioFx.size());
                    for (size_t f = 0; f < tr.audioFx.size(); ++f) {
                        if ((tr.audioFx[f].kind == "vst" || !tr.audioFx[f].plugin_path.empty()) &&
                            !tr.audioFx[f].plugin_path.empty()) {
                            tr.vstAudioFx[f] = engine.acquireUiVstPlugin(
                                "layer_fx_" + std::to_string(l) + "_" + std::to_string(f),
                                tr.audioFx[f].plugin_path, tr.audioFx[f].state_b64);
                        }
                    }

                    const core::Clip* activeClip = nullptr;
                    if (l < audioLayers->size()) {
                        const auto& rt = (*audioLayers)[l];
                        activeClip = render::activeClipFor(*audioComp, rt, l);
                        if (activeClip) {
                            tr.activeClipId = activeClip->id;
                            tr.clipGeneration = rt.generation;
                            tr.playing = !transportPaused_ && activeClip->direction != 2;
                            const core::MidiClipData* midiSrc = &activeClip->midi_clip;
                            if (liveMidiPreviewData_ && liveMidiPreviewClipId_ == activeClip->id) {
                                midiSrc = &*liveMidiPreviewData_;
                            }
                            const uint64_t mHash = perLayerMidiHashes[l];
                            auto& cacheSlot = cachedLayerMidi_[l];
                            if (!cacheSlot.ptr || cacheSlot.clipId != activeClip->id ||
                                cacheSlot.contentHash != mHash) {
                                cacheSlot.clipId = activeClip->id;
                                cacheSlot.contentHash = mHash;
                                cacheSlot.ptr = std::make_shared<core::MidiClipData>(*midiSrc);
                            }
                            tr.midiClipRevision = mHash;
                            tr.midiClip = cacheSlot.ptr;
                        }
                    }
                    const core::Layer& perf =
                        l < comp_.layers.size() ? comp_.layers[l] : audioComp->layers[l];
                    const core::LayerGain baseGain =
                        core::layerGain(perf, performanceCrossfader, 1.0f, activeClip, anySolo);
                    const int directPair = core::directAudioOutputPair(perf.audio_output);
                    const core::LayerGain routedGain = directPair >= 0
                                                           ? baseGain
                                                           : core::routeThroughAudioBus(
                                                                 baseGain, comp_.audio_buses,
                                                                 perf.audio_output);
                    tr.volume = routedGain.audio;
                    tr.pan = routedGain.pan;
                    tr.directOutputPair = directPair;
                    tr.receiveHardwareMidi = (static_cast<int>(l) == selectedLayer_);
                    layerTracks.push_back(std::move(tr));
                }
            }

            if (liveMidiPreviewData_ && liveMidiPreviewClipId_ != 0) {
                previewPushHash = hashMidiData(*liveMidiPreviewData_);
                hashMix(previewPushHash, liveMidiPreviewClipId_);
                if (previewPushHash == 0) previewPushHash = 1ULL;
            }
        }
        if (needTrackPublish) {
            engine.setLayerTracks(std::move(layerTracks), trackBpm, std::move(masterFxChain));
        }

        // If a live preview is running on a `rona_nodes` clip with `MIDI In`, push only when modified!
        if (liveMidiPreviewData_ && liveMidiPreviewClipId_ != 0) {
            if (previewPushHash != lastLivePreviewNodeMidiHash_) {
                lastLivePreviewNodeMidiHash_ = previewPushHash;
                if (void* raw = render::acquireSource(liveMidiPreviewClipId_, false)) {
                    render::setNodeGraphClipMidi(raw, *liveMidiPreviewData_);
                    obs_source_release(static_cast<obs_source_t*>(raw));
                }
            }
        } else {
            lastLivePreviewNodeMidiHash_ = 0;
        }
    }

    const double observedAt = render::AudioEngine::nowSeconds();
    const bool transportPaused = transportPaused_;
    std::vector<render::AudioClipSpec> specs;
    specs.reserve(pending.size());
    for (const Pending& item : pending) {
        render::AudioClipSpec spec;
        spec.clipId = item.clip->id;
        spec.generation = item.generation;
        syntetika::media::MediaLaneConfig graphAudioLane;
        const bool splitGraph = core::clipHasSplitMediaGraph(*item.clip);
        const bool hasGraphAudioLane = splitGraph && core::clipGraphAudioLane(*item.clip, comp_.bpm, graphAudioLane);
        if (splitGraph && !hasGraphAudioLane) continue; // muted or video-only split graph
        spec.path = hasGraphAudioLane ? graphAudioLane.asset.path
                                      : core::clipPlaybackAudioFile(*item.clip);
        if (!splitGraph &&
            item.clip->source.value("id", std::string()) == "rona_media" &&
            !core::audioWarpValid(item.clip->audio_edit)) {
            // Decoded by the source itself; the engine must not spawn ffmpeg for it.
            // Warped clips always use the file audio cache so the warp map can be built.
            spec.nativeClipId = item.clip->id;
            spec.path.clear();
        }
        if (spec.path.empty() && spec.nativeClipId == 0) continue;

        spec.rate = core::clipPlaybackRate(*item.clip, comp_.bpm);
        if (item.clip->transport_mode == 2) spec.rate = 0.0f; // manual: frozen frame
        if (item.clip->direction == 2 || transportPaused) spec.rate = 0.0f; // paused
        // A voice only reads `position` when it is (re)seated: on trigger (generation bump),
        // after a decode finishes, or on an explicit seek. That start position is the clip's
        // cue/play start (independent from trim In/Out), clamped into the trim window.
        spec.position = core::clipPlayStartSeconds(
            *item.clip, item.clip->media_secs.value_or(0.0));
        // Right after a speed change OBS restarts its decoder and its media time dips.
        // Keep the engine on the position captured before the change so the audio does
        // not jump backwards and then forwards again.
        if (const auto changedAt = speedChangedAt_.find(item.clip->id);
            spec.nativeClipId == 0 && changedAt != speedChangedAt_.end() &&
            time_ - changedAt->second < 0.8) {
            const auto before = speedBefore_.find(item.clip->id);
            if (before != speedBefore_.end() && before->second > 0.02) {
                // Predict where the audio should be now, so the engine does not pull
                // backwards when the stale observation arrives.
                spec.position =
                    before->second + (time_ - changedAt->second) * spec.rate;
            }
        }
        spec.observedAt = observedAt;
        spec.in = item.clip->in_point >= 0.0f ? item.clip->in_point : 0.0;
        spec.out = item.clip->out_point > 0.0f ? item.clip->out_point : 0.0;
        {
            const core::ClipAudioEdit& edit = item.clip->audio_edit;
            spec.adsr = edit.adsr;
            spec.volumeEnvelope = edit.volume_envelope;
            spec.panEnvelope = edit.pan_envelope;
            const double trimSeconds =
                spec.out > 0.0
                    ? std::max(0.0, spec.out - spec.in)
                    : std::max(0.0, item.clip->media_secs.value_or(0.0) - spec.in);
            spec.clipLengthBeats = edit.clip_length_beats > 0.0
                                       ? edit.clip_length_beats
                                       : trimSeconds * static_cast<double>(comp_.bpm) / 60.0;
        }
        // Diagnostic override, so the rate can be exercised without touching the project.
        if (qEnvironmentVariableIsSet("RONA_AUDIO_RATE"))
            spec.rate = qEnvironmentVariable("RONA_AUDIO_RATE").toFloat();
        spec.direction = item.clip->direction == 1 ? -1 : 1;
        spec.pitch = item.clip->pitch;
        spec.volume = item.volume;
        spec.pan = item.pan;
        spec.avOffsetMs = static_cast<int>(std::lround(item.clip->av_offset_ms));
        spec.clockMode = static_cast<int>(item.clip->play_mode);
        if (hasGraphAudioLane) {
            // Media Core lane policy is authoritative for the converted audio node:
            // asset, trim/cue, speed/BPM rate, direction, pitch, clock mode and A/V offset.
            const syntetika::media::PlaybackPolicy& policy = graphAudioLane.policy;
            const double duration = item.clip->media_secs.value_or(0.0);
            spec.rate = syntetika::media::playbackRate(policy, comp_.bpm);
            if (policy.transport_mode == syntetika::media::kTransportManual) spec.rate = 0.0f;
            if (policy.direction == 2 || transportPaused) spec.rate = 0.0f;
            spec.position = syntetika::media::playStartSeconds(policy, duration);
            spec.in = syntetika::media::trimInSeconds(policy, duration);
            spec.out = policy.out_point > 0.0f
                           ? static_cast<double>(policy.out_point)
                           : 0.0;
            spec.direction = policy.direction == 1 ? -1 : 1;
            spec.pitch = policy.pitch;
            spec.avOffsetMs = static_cast<int>(std::lround(graphAudioLane.avOffsetMs));
            spec.clockMode = static_cast<int>(
                syntetika::media::clockModeFor(policy.play_mode));
        }
        spec.layerIndex = item.layerIndex;
        spec.routeToLayerFx = item.routeToLayerFx;
        spec.directOutputPair = item.directOutputPair;
        {
            const core::ClipAudioEdit& edit = item.clip->audio_edit;
            const bool warped = core::audioWarpValid(edit) && spec.nativeClipId == 0 &&
                                !spec.path.empty();
            if (warped) {
                // Warped clips play a background-rendered cache: the cache itself spans the
                // played beat window at the project tempo, already pitch shaped.
                spec.warpEnabled = true;
                spec.warpMode = edit.warp_mode.empty() ? "stretch" : edit.warp_mode;
                spec.warpMarkers = edit.warp_markers;
                spec.warpPlayStart = std::max(0.0, edit.warp_play_start);
                spec.warpPlayEnd = core::audioWarpPlayEnd(edit);
                spec.warpBeats = edit.warp_markers.back().beat;
                spec.projectBpm = std::clamp(static_cast<double>(comp_.bpm), 1.0, 400.0);
                spec.warpPitch = item.clip->pitch;
                const double playBeats = std::max(0.05, spec.warpPlayEnd - spec.warpPlayStart);
                spec.clipLengthBeats = playBeats;
                spec.rate = (item.clip->transport_mode == 2 || item.clip->direction == 2 ||
                             transportPaused)
                                ? 0.0f
                                : 1.0f;
                spec.in = 0.0;
                spec.out = playBeats * 60.0 / spec.projectBpm;
                // Start at the cue mapped through the warp markers into cache time. With no
                // cue this is the start of the played window (trim In), legacy behavior.
                {
                    const double startSource = core::clipPlayStartSeconds(
                        *item.clip, item.clip->media_secs.value_or(0.0));
                    const double cacheStart = core::audioWarpCacheSecondsAtSource(
                        edit.warp_markers, spec.warpPlayStart, spec.warpPlayEnd,
                        spec.projectBpm, startSource, 48000.0);
                    spec.position = std::clamp(cacheStart, 0.0, spec.out);
                }
                spec.pitch = 1.0f; // clip pitch is baked into the warp cache
            }
        }
        specs.push_back(std::move(spec));
    }

    // One master: read it from the composition model, the same value the renderer uses.
    const int specCount = static_cast<int>(specs.size());

    // The engine extrapolates a running voice from its clock; it only reads spec.position
    // when a voice is (re)seated. Send the scene again when anything else changes, or while
    // a decode is still pending (so a late voice seats at the current playhead). In steady
    // playback this skips ~30 scene allocations a second.
    uint64_t sceneHash = 1469598103934665603ull;
    auto hashAdd = [&sceneHash](uint64_t value) {
        sceneHash ^= value + 0x9e3779b97f4a7c15ull;
        sceneHash *= 1099511628211ull;
    };
    auto quantize = [](double value, double scale) {
        return static_cast<uint64_t>(std::llround(value * scale));
    };
    bool pendingAny = false;
    for (const render::AudioClipSpec& spec : specs) {
        if (engine.status(spec.clipId).pending) pendingAny = true;
        hashAdd(spec.clipId);
        hashAdd(spec.generation);
        hashAdd(static_cast<uint64_t>(std::hash<std::string>{}(spec.path)));
        hashAdd(static_cast<uint64_t>(spec.nativeClipId));
        hashAdd(quantize(spec.volume, 10000.0));
        hashAdd(quantize(spec.pan, 10000.0));
        hashAdd(quantize(spec.rate, 10000.0));
        hashAdd(static_cast<uint64_t>(spec.direction + 2));
        hashAdd(quantize(spec.pitch, 10000.0));
        hashAdd(quantize(spec.in, 1000.0));
        hashAdd(quantize(spec.out, 1000.0));
        hashAdd(quantize(spec.position, 1000.0));
        hashAdd(static_cast<uint64_t>(spec.avOffsetMs + 100000));
        hashAdd(static_cast<uint64_t>(spec.clockMode));
        hashAdd(static_cast<uint64_t>(spec.layerIndex + 16));
        hashAdd(spec.routeToLayerFx ? 1ULL : 0ULL);
        // Audio-editor shape: live ADSR/envelope edits must trigger a new scene.
        hashAdd(quantize(spec.adsr.attack_beats, 1000.0));
        hashAdd(quantize(spec.adsr.decay_beats, 1000.0));
        hashAdd(quantize(spec.adsr.release_beats, 1000.0));
        hashAdd(quantize(spec.adsr.sustain, 10000.0));
        hashAdd(quantize(spec.clipLengthBeats, 1000.0));
        auto hashEnvelope = [&](const std::vector<core::AudioEnvelopePoint>& points) {
            hashAdd(points.size());
            for (const core::AudioEnvelopePoint& p : points) {
                hashAdd(quantize(p.beat, 1000.0));
                hashAdd(quantize(p.value, 10000.0));
                hashAdd(quantize(p.curve, 1000.0));
            }
        };
        hashEnvelope(spec.volumeEnvelope);
        hashEnvelope(spec.panEnvelope);
        // Warp playback: any marker/window/mode/tempo edit must publish a new scene so
        // the engine renders a fresh background cache.
        hashAdd(spec.warpEnabled ? 1ULL : 0ULL);
        hashAdd(static_cast<uint64_t>(std::hash<std::string>{}(spec.warpMode)));
        hashAdd(quantize(spec.warpPlayStart, 1000.0));
        hashAdd(quantize(spec.warpPlayEnd, 1000.0));
        hashAdd(quantize(spec.warpBeats, 1000.0));
        hashAdd(quantize(spec.projectBpm, 1000.0));
        hashAdd(quantize(spec.warpPitch, 10000.0));
        hashAdd(spec.warpMarkers.size());
        for (const core::AudioWarpMarker& marker : spec.warpMarkers) {
            hashAdd(quantize(marker.source_frame, 100.0));
            hashAdd(quantize(marker.beat, 1000.0));
        }
    }
    hashAdd(quantize(master, 10000.0));

    if (pendingAny) audioSceneHashValid_ = false;
    if (!audioSceneHashValid_ || sceneHash != lastAudioSceneHash_) {
        engine.setScene(std::move(specs), master);
        lastAudioSceneHash_ = sceneHash;
        audioSceneHashValid_ = true;
    }

    {
        static double nextLog = 0.0;
        if (time_ >= nextLog) {
            nextLog = time_ + 1.0;
            audioLog("need=%d specs=%d voices=%d peak=%.3f offset=%.0fms master=%.3f",
                     static_cast<int>(pending.size()), specCount,
                     engine.activeVoices(), engine.peak(), engine.takeMaxOffsetMs(),
                     static_cast<double>(master));
            const auto bus = engine.busDiagnostics();
            audioLog("video drift max=%.0fms", videoDriftMs_);
            videoDriftMs_ = 0.0;
            audioLog("bus device=%s pending=%d pushed=%llums source=%llums lag=%lldms",
                     bus.device.empty() ? "?" : bus.device.c_str(), bus.pending ? 1 : 0,
                     static_cast<unsigned long long>(bus.pushedNs / 1000000ull),
                     static_cast<unsigned long long>(bus.sourceNs / 1000000ull),
                     static_cast<long long>(bus.sourceNs / 1000000ull) -
                         static_cast<long long>(bus.pushedNs / 1000000ull));
            // One line per active clip: enough to see why a clip does or does not take
            // the stretcher (speed/transport mode/direction are the whole decision).
            for (const Pending& item : active) {
                const core::Clip& clip = *item.clip;
                const auto head = engine.playhead(clip.id);
                audioLog("out clip=%llu speed=%.2f mode=%d clock=%d dir=%d need=%d edit=%d "
                         "warp=%d muted=%d vol=%.3f pan=%.2f "
                         "pos=%.2f vel=%.2f out=%.2f ended=%d",
                         static_cast<unsigned long long>(clip.id), clip.speed,
                         clip.transport_mode, static_cast<int>(clip.play_mode), clip.direction,
                         core::clipNeedsStretch(clip, comp_.bpm) ? 1 : 0,
                         core::clipUsesAudioEditor(clip.audio_edit) ? 1 : 0,
                         core::audioWarpValid(clip.audio_edit) ? 1 : 0,
                         engine.nativeShouldBeMuted(clip.id) ? 1 : 0, item.volume, item.pan,
                         head.seconds, head.velocity, static_cast<double>(clip.out_point),
                         engine.status(clip.id).ended ? 1 : 0);
            }
            // A preview clip that is not also active plays its own native audio, which the
            // engine does not stretch. Log it so that case is visible.
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (mix_.preview.clip) {
                const bool alsoActive =
                    std::any_of(active.begin(), active.end(), [&](const Pending& item) {
                        return item.clip->id == mix_.preview.clip->id;
                    }) ||
                    std::any_of(pending.begin(), pending.end(), [&](const Pending& item) {
                        return item.clip->id == mix_.preview.clip->id;
                    });
                if (!alsoActive) {
                    const core::Clip& clip = *mix_.preview.clip;
                    audioLog("preview clip=%llu speed=%.2f mode=%d need=%d (native audio)",
                             static_cast<unsigned long long>(clip.id), clip.speed,
                             clip.transport_mode,
                             core::clipNeedsStretch(clip, comp_.bpm) ? 1 : 0);
                }
            }
        }
    }

    // A stretched clip ends in the engine's clock, not in OBS (OBS loops natively), so
    // once-hold/once-clear and autopilot have to be driven from here.
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (size_t l = 0; l < mix_.layers.size() && l < comp_.layers.size(); ++l) {
            const auto& rt = mix_.layers[l];
            const core::Clip* activeClip = render::activeClipFor(comp_, rt, l);
            if (!activeClip) continue;
            const uint64_t id = activeClip->id;
            if (!engine.status(id).ended) {
                endedHandled_.erase(id);
                continue;
            }
            if (!endedHandled_.insert(id).second) continue;
            audioLog("engine ended clip=%llu", static_cast<unsigned long long>(id));
            handleEndedLocked(l, id);
        }
    }
#endif
}

void MainWindow::syncProjectBpmToSources() {
#if defined(RONA_HAVE_OBS)
    // Live BPM changes must also reach already-created video sources. Audio reads the rate
    // directly from clipPlaybackRate() every tick; OBS/native video sources store it in
    // their settings ("speed_percent" and, for node graphs, "bpm"). Debounce the source
    // update so holding +/- or tapping doesn't tear down an FFmpeg decoder every frame.
    const float projectBpm = std::clamp(static_cast<float>(clock_.bpm()), 1.0f, 400.0f);
    std::vector<uint64_t> pending;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        auto consider = [&](const core::Clip* clip) {
            if (!clip || clip->id == 0) return;
            if (bpmRateTokens_.count(clip->id) > 0) return;
            const std::string id = clip->source.value("id", std::string());
            const std::string type = clip->source.value("type", std::string());
            const bool usesSpeed = id == "ffmpeg_source" || id == "vlc_source" ||
                                   id == "rona_media" || id == "rona_nodes" ||
                                   type == "video";
            const bool nodes = id == "rona_nodes";
            if (!usesSpeed && !nodes) return;
            if (clip->transport_mode != 1 && !nodes) return;
            const core::json* settings = nullptr;
            if (clip->source.contains("settings") && clip->source["settings"].is_object())
                settings = &clip->source["settings"];
            auto readNumber = [settings](const char* key, double fallback) {
                if (!settings) return fallback;
                const auto it = settings->find(key);
                return (it != settings->end() && it->is_number()) ? it->get<double>() : fallback;
            };
            bool needs = false;
            if (usesSpeed && clip->transport_mode == 1) {
                const int desired = core::clipSpeedPercent(*clip, projectBpm);
                const int stored = static_cast<int>(std::lround(readNumber("speed_percent", 100.0)));
                if (stored != desired) needs = true;
            }
            if (nodes) {
                const double storedBpm = readNumber("bpm", 0.0);
                if (std::fabs(storedBpm - static_cast<double>(projectBpm)) > 0.01) needs = true;
            }
            if (needs) pending.push_back(clip->id);
        };
        for (size_t l = 0; l < mix_.layers.size() && l < comp_.layers.size(); ++l)
            consider(render::activeClipFor(comp_, mix_.layers[l], l));
        if (mix_.preview.clip) consider(&*mix_.preview.clip);
    }
    if (pending.empty()) return;
    std::sort(pending.begin(), pending.end());
    pending.erase(std::unique(pending.begin(), pending.end()), pending.end());
    for (uint64_t clipId : pending) {
        const int token = ++bpmRateTokens_[clipId];
        QTimer::singleShot(140, this, [this, clipId, token] {
            const auto active = bpmRateTokens_.find(clipId);
            if (active == bpmRateTokens_.end() || active->second != token) return;
            bpmRateTokens_.erase(active);

            bool usesSpeed = false;
            bool speedTracked = false;
            bool nodes = false;
            bool speedNeedsSeek = false;
            int desiredPct = 100;
            float currentBpm = 120.0f;
            std::string sourceId;
            core::json settings;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                currentBpm = std::clamp(static_cast<float>(clock_.bpm()), 1.0f, 400.0f);
                core::Clip* clip = nullptr;
                for (core::Layer& layer : comp_.layers) {
                    for (auto& slot : layer.clips) {
                        if (slot && slot->id == clipId) {
                            clip = &*slot;
                            break;
                        }
                    }
                    if (clip) break;
                }
                if (!clip) {
                    for (core::Deck& deck : comp_.decks) {
                        for (auto& row : deck.clips) {
                            for (auto& slot : row) {
                                if (slot && slot->id == clipId) {
                                    clip = &*slot;
                                    break;
                                }
                            }
                            if (clip) break;
                        }
                        if (clip) break;
                    }
                }
                if (!clip) return;
                sourceId = clip->source.value("id", std::string());
                const std::string type = clip->source.value("type", std::string());
                usesSpeed = sourceId == "ffmpeg_source" || sourceId == "vlc_source" ||
                            sourceId == "rona_media" || sourceId == "rona_nodes" ||
                            type == "video";
                nodes = sourceId == "rona_nodes";
                if (!usesSpeed && !nodes) return;
                if (clip->transport_mode != 1 && !nodes) return;
                settings = (clip->source.contains("settings") && clip->source["settings"].is_object())
                               ? clip->source["settings"]
                               : core::json::object();
                bool changed = false;
                if (usesSpeed && clip->transport_mode == 1) {
                    speedTracked = true;
                    desiredPct = core::clipSpeedPercent(*clip, currentBpm);
                    const int stored = settings.value("speed_percent", 100);
                    if (stored != desiredPct) {
                        settings["speed_percent"] = desiredPct;
                        speedNeedsSeek = sourceId == "ffmpeg_source" ||
                                         sourceId == "vlc_source" || type == "video";
                        changed = true;
                    }
                }
                if (nodes) {
                    const double storedBpm = settings.value("bpm", 0.0);
                    if (std::fabs(storedBpm - static_cast<double>(currentBpm)) > 0.01) {
                        settings["bpm"] = currentBpm;
                        changed = true;
                    }
                }
                if (!changed) return;
                clip->source["settings"] = settings;
                if (mix_.preview.clip && mix_.preview.clip->id == clipId)
                    mix_.preview.clip->source["settings"] = settings;
            }

            // A freshly created source may already carry the new tempo (createClipSource
            // computes it from comp.bpm); skip the update/seek in that case.
            bool alreadyApplied = false;
            if (void* raw = render::acquireSource(clipId, false)) {
                auto* src = static_cast<obs_source_t*>(raw);
                obs_data_t* cur = obs_source_get_settings(src);
                const int curPct = static_cast<int>(obs_data_get_int(cur, "speed_percent"));
                const double curBpm = obs_data_get_double(cur, "bpm");
                obs_data_release(cur);
                alreadyApplied = true;
                if (speedTracked && desiredPct != 0 && curPct != desiredPct) alreadyApplied = false;
                if (nodes && std::fabs(curBpm - static_cast<double>(currentBpm)) > 0.01)
                    alreadyApplied = false;
                obs_source_release(src);
            }
            if (alreadyApplied) return;

            const double before = clipMediaPosition(clipId);
            speedChangedAt_[clipId] = time_;
            speedBefore_[clipId] = before;
            render::SourceUpdate update;
            update.clip_id = clipId;
            update.id = sourceId;
            update.settings = std::move(settings);
            render::sendSourceUpdate(mix_, std::move(update));
            if (speedNeedsSeek && before > 0.02) {
                QTimer::singleShot(220, this, [this, clipId] {
                    double target = clipMediaPosition(clipId);
                    const auto head = render::AudioEngine::instance().playhead(clipId);
                    if (head.valid) target = head.sourceSeconds;
                    if (target > 0.0) seekClipMedia(clipId, target);
                });
            }
        });
    }
#endif
}

void MainWindow::enforceUiTransport() {
#if defined(RONA_HAVE_OBS)
    struct Entry {
        int layer = -1;
        bool preview = false;
        uint64_t generation = 0;
        bool ready = false; // render thread finished opening/restarting this source
        // Pointer into comp_/the preview clip; both stay alive for this UI-thread pass.
        const core::Clip* clip = nullptr;
    };
    std::vector<Entry> entries;
    entries.reserve(8);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const size_t layers = std::min(mix_.layers.size(), comp_.layers.size());
        std::vector<uint64_t> outputIds;
        outputIds.reserve(8);
        for (size_t l = 0; l < layers; ++l) {
            const auto& rt = mix_.layers[l];
            const core::Clip* slot = render::activeClipFor(comp_, rt, l);
            if (!slot) continue;
            const bool ready = l < mix_.readyLayerGenerations.size() &&
                               mix_.readyLayerGenerations[l] == rt.generation;
            entries.push_back({static_cast<int>(l), false, rt.generation, ready, slot});
            outputIds.push_back(slot->id);
        }
        if (mix_.preview.clip) {
            const uint64_t previewId = mix_.preview.clip->id;
            if (std::find(outputIds.begin(), outputIds.end(), previewId) ==
                outputIds.end())
                entries.push_back({-1, true, mix_.preview.generation,
                                   mix_.readyPreviewGeneration == mix_.preview.generation,
                                   &*mix_.preview.clip});
        }
        // Studio: the audience output comes from the program snapshot, which may hold
        // clips that are no longer in the live layer runtime. Transport enforcement
        // (global pause/stop, play modes) must cover those sources too.
        if (mix_.studioMode && mix_.program.valid) {
            const auto& pcomp = mix_.program.comp;
            const size_t pcount = std::min(mix_.program.layers.size(), pcomp.layers.size());
            for (size_t l = 0; l < pcount; ++l) {
                const auto& rt = mix_.program.layers[l];
                const core::Clip* slot = render::activeClipFor(pcomp, rt, l);
                if (!slot) continue;
                if (std::find(outputIds.begin(), outputIds.end(), slot->id) !=
                    outputIds.end())
                    continue;
                entries.push_back({static_cast<int>(l), false, rt.generation,
                                   mix_.readyProgramGeneration == mix_.program.generation,
                                   slot});
                outputIds.push_back(slot->id);
            }
        }
    }

    float compMaster = 1.0f;
    bool anySolo = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        compMaster = comp_.master;
        for (const core::Layer& layer : comp_.layers) anySolo = anySolo || layer.solo;
    }

    const double now = time_;
    double dt = lastTransportTick_ > 0.0 ? now - lastTransportTick_ : 0.033;
    dt = std::clamp(dt, 0.0, 0.25);
    lastTransportTick_ = now;
    const double bpm = std::max(1.0, static_cast<double>(clock_.bpm()));
    const float syncBpm = static_cast<float>(bpm);
    static const double kBeatDivisions[] = {1.0, 1.0, 0.5, 0.25, 0.125, 0.0625};

    auto beatLoopSpan = [&](const core::Clip& clip) {
        if (clip.beat_loop <= 0) return 0.0;
        const double loopBeats =
            std::max(0.001f, clip.beats) *
            kBeatDivisions[std::clamp(clip.beat_loop, 0, 5)];
        return loopBeats * 60.0 / bpm;
    };

    std::vector<std::pair<int, uint64_t>> ended;
    for (const Entry& entry : entries) {
        // Never touch an OBS source from the UI thread while the video thread is still
        // opening/restarting it: obs_source_media_* blocks on the decoder mutex and froze
        // the UI for hundreds of milliseconds on every clip switch.
        if (!entry.ready) continue;
        const core::Clip& clip = *entry.clip;
        const std::string srcId = clip.source.value("id", std::string());
        const bool nodeGraphSource = srcId == "rona_nodes";
        const bool clipPaused = transportPaused_ || clip.direction == 2;
        NativeAudioCache& audioCache = nativeAudioCache_[clip.id];
        const bool audioCacheValid = audioCache.initialized &&
                                     audioCache.generation == entry.generation &&
                                     audioCache.preview == entry.preview;
        bool needAudioSource = false;
        if (!audioCacheValid) {
            needAudioSource = true;
        } else if (audioCache.audioCapable) {
            bool wantMuted = false;
            bool wantMonitoring = false;
            bool manageVolume = false;
            bool manageNode = false;
            float wantVolume = 0.0f;
            float wantPan = 0.0f;
            float wantNodeGain = 0.0f;
            float wantNodePan = 0.0f;
            bool wantNodeAudible = false;
            if (entry.preview) {
                wantMuted = true;
                wantMonitoring = false;
                manageVolume = true;
                manageNode = nodeGraphSource;
            } else {
                const bool audioInput = platform_sources::isAudioInput(srcId);
                const bool stretched =
                    clip.midi_clip.mute_media_audio ||
                    core::clipMuteNativeMediaAudio(clip) ||
                    render::AudioEngine::instance().nativeShouldBeMuted(clip.id);
                if (audioInput && !Preferences::instance().audio.monitorInputs) {
                    wantMuted = false;
                    wantMonitoring = false;
                } else if (stretched) {
                    wantMuted = true;
                    wantMonitoring = false;
                    manageVolume = true;
                    wantVolume = 0.0f;
                    manageNode = nodeGraphSource;
                } else {
                    wantMuted = false;
                    wantMonitoring = true;
                    manageVolume = true;
                    core::LayerGain gain;
                    gain.audio = compMaster;
                    if (entry.layer >= 0 && entry.layer < static_cast<int>(comp_.layers.size())) {
                        gain = core::layerGain(comp_.layers[entry.layer], comp_.crossfader,
                                               compMaster, &clip, anySolo);
                        gain = core::routeThroughAudioBus(gain, comp_.audio_buses,
                                                          comp_.layers[entry.layer].audio_output);
                    }
                    wantVolume = gain.audio * core::sampleGainLinear(clip.sample_gain_db);
                    wantPan = gain.pan;
                    manageNode = nodeGraphSource;
                    wantNodeGain = wantVolume;
                    wantNodePan = wantPan;
                    wantNodeAudible = true;
                }
            }
            if (audioCache.muted != wantMuted || audioCache.monitoring != wantMonitoring)
                needAudioSource = true;
            if (manageVolume != audioCache.manageVolume ||
                (manageVolume && (std::fabs(audioCache.volume - wantVolume) > 0.002f ||
                                  std::fabs(audioCache.pan - wantPan) > 0.005f)))
                needAudioSource = true;
            if (manageNode != audioCache.manageNode ||
                (manageNode && (std::fabs(audioCache.nodeGain - wantNodeGain) > 0.002f ||
                                std::fabs(audioCache.nodePan - wantNodePan) > 0.005f ||
                                audioCache.nodeAudible != wantNodeAudible)))
                needAudioSource = true;
        }
        const bool needNodePause =
            nodeGraphSource && (!audioCacheValid || !audioCache.nodePauseKnown ||
                                audioCache.nodeLastPaused != clipPaused);

        // Decide whether the media transport really needs to touch the OBS source this tick.
        // The old code acquired every active source and queried state/time 30 times a second
        // even for plain native loops that OBS already loops by itself. Each source call can
        // block on the decoder mutex, so the steady state is now zero OBS calls between
        // throttled probes.
        const auto head = render::AudioEngine::instance().playhead(clip.id);
        const bool warpVideo =
            core::clipVideoFollowsWarp(clip) || core::clipUsesEngineLoopVideo(clip);
        const uint64_t transportKey =
            clip.id ^ (entry.preview ? 0x8000000000000000ull : 0ull);
        VideoSync* videoSync = nullptr;
        bool needHeadProbe = false;
        if (head.valid && !warpVideo) {
            VideoSync& sync = videoSync_[clip.id];
            videoSync = &sync;
            needHeadProbe = sync.generation != entry.generation ||
                            now >= sync.nextProbeAt ||
                            (sync.pausedKnown && sync.lastPaused != clipPaused);
        }
        TransportRuntime* transport = nullptr;
        bool canFastSkip = false;
        if (!head.valid && !warpVideo) {
            transport = &transportRuntime_[transportKey];
            const double mediaDuration = clip.media_secs.value_or(0.0);
            const bool simpleNativeLoop =
                clip.play_mode == core::PlayMode::Loop && clip.direction == 0 &&
                (clip.transport_mode == 0 || clip.transport_mode == 1) &&
                !(clip.transport_mode == 1 && clip.bpm_multiplier <= 0.0f) &&
                clip.beat_loop == 0 && clip.in_point <= 0.015f &&
                (clip.out_point <= 0.0f ||
                 (mediaDuration > 0.0 &&
                  static_cast<double>(clip.out_point) >= mediaDuration - 0.04)) &&
                (clip.cue_point < 0.0f || clip.cue_point <= clip.in_point + 0.015f);
            canFastSkip = transport->fastLoopReady && simpleNativeLoop &&
                          transport->generation == entry.generation &&
                          transport->playMode == static_cast<int>(clip.play_mode) &&
                          transport->direction == clip.direction &&
                          transport->transportMode == clip.transport_mode &&
                          transport->beatLoop == clip.beat_loop &&
                          transport->nativeLoop == 1 && transport->pausedKnown &&
                          transport->lastPaused == clipPaused && now < transport->nextProbeAt;
        }
        const bool needTransport = (head.valid && !warpVideo && needHeadProbe) ||
                                   (!head.valid && !warpVideo && !canFastSkip);
        if (!needAudioSource && !needNodePause && !needTransport) continue;
        void* live = render::acquireSource(clip.id, entry.preview);
        if (!live) continue;
        auto* source = static_cast<obs_source_t*>(live);
        // WASAPI monitoring is created on the calling thread's COM apartment, so enable
        // it here on the UI thread rather than in the render thread that creates sources.
        if (needAudioSource) {
            if (!audioCacheValid) {
                const bool capable = (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) != 0;
                audioCache = NativeAudioCache{};
                audioCache.generation = entry.generation;
                audioCache.preview = entry.preview;
                audioCache.initialized = true;
                audioCache.audioCapable = capable;
            }
            if (!audioCache.audioCapable) {
                // No audio track on this source; cache the fact and don't query again.
            } else {
                bool wantMuted = false;
                bool wantMonitoring = false;
                bool manageVolume = false;
                bool manageNode = false;
                float wantVolume = 0.0f;
                float wantPan = 0.0f;
                float wantNodeGain = 0.0f;
                float wantNodePan = 0.0f;
                bool wantNodeAudible = false;
                if (entry.preview) {
                    // A preview-only clip must never be monitored: it is not part of output.
                    wantMuted = true;
                    wantMonitoring = false;
                    manageVolume = true;
                    manageNode = nodeGraphSource;
                } else {
                    const bool audioInput = platform_sources::isAudioInput(srcId);
                    const bool stretched =
                        clip.midi_clip.mute_media_audio ||
                        core::clipMuteNativeMediaAudio(clip) ||
                        render::AudioEngine::instance().nativeShouldBeMuted(clip.id);
                    if (audioInput && !Preferences::instance().audio.monitorInputs) {
                        wantMuted = false;
                        wantMonitoring = false;
                    } else if (stretched) {
                        // Mute *and* zero the fader: mute covers the mixer, the fader covers
                        // any monitoring path that is post-fader, so no pitch-shifted copy
                        // can leak while the stretcher owns this clip.
                        wantMuted = true;
                        wantMonitoring = false;
                        manageVolume = true;
                        wantVolume = 0.0f;
                        manageNode = nodeGraphSource;
                    } else {
                        wantMuted = false;
                        wantMonitoring = true;
                        manageVolume = true;
                        core::LayerGain gain;
                        gain.audio = compMaster;
                        if (entry.layer >= 0 &&
                            entry.layer < static_cast<int>(comp_.layers.size())) {
                            gain = core::layerGain(comp_.layers[entry.layer], comp_.crossfader,
                                                   compMaster, &clip, anySolo);
                            gain = core::routeThroughAudioBus(
                                gain, comp_.audio_buses,
                                comp_.layers[entry.layer].audio_output);
                        }
                        wantVolume =
                            gain.audio * core::sampleGainLinear(clip.sample_gain_db);
                        wantPan = gain.pan;
                        manageNode = nodeGraphSource;
                        wantNodeGain = wantVolume;
                        wantNodePan = wantPan;
                        wantNodeAudible = true;
                    }
                }
                obs_source_set_muted(source, wantMuted);
                obs_source_set_monitoring_enabled(source, wantMonitoring);
                if (manageVolume) {
                    obs_source_set_volume(source, wantVolume);
                    obs_source_set_balance_value(source, wantPan);
                }
                if (manageNode)
                    render::setNodeGraphAudioLevels(source, wantNodeGain, wantNodePan,
                                                    wantNodeAudible);
                if (wantMuted && !audioCache.muted) {
                    if (nativeMutedIds_.insert(clip.id).second) {
                        audioLog("native muted clip=%llu (stretcher owns)",
                                 static_cast<unsigned long long>(clip.id));
                    }
                } else if (!wantMuted && audioCache.muted) {
                    if (nativeMutedIds_.erase(clip.id) > 0) {
                        audioLog("native restored clip=%llu (native playback)",
                                 static_cast<unsigned long long>(clip.id));
                    }
                } else if (!audioCacheValid && wantMuted) {
                    nativeMutedIds_.insert(clip.id);
                } else if (!audioCacheValid && !wantMuted) {
                    nativeMutedIds_.erase(clip.id);
                }
                audioCache.muted = wantMuted;
                audioCache.monitoring = wantMonitoring;
                audioCache.manageVolume = manageVolume;
                audioCache.volume = wantVolume;
                audioCache.pan = wantPan;
                audioCache.manageNode = manageNode;
                audioCache.nodeGain = wantNodeGain;
                audioCache.nodePan = wantNodePan;
                audioCache.nodeAudible = wantNodeAudible;
            }
        }
        // The engine owns this clip's playhead: the video follows it, not the other way
        // round. Loop/bounce/trim/scrub are already handled by the clock, so the old
        // per-tick logic below is skipped for this clip.
        if (needNodePause) {
            obs_source_media_play_pause(source, clipPaused);
            audioCache.nodePauseKnown = true;
            audioCache.nodeLastPaused = clipPaused;
        }
        if (warpVideo) {
            // Warped video is rendered through rona_media, which follows the engine's
            // source-time playhead per frame (external playheads). OBS media calls do not
            // apply to it; the engine clock already handles loop/pause/trim.
            obs_source_release(source);
            continue;
        }
        if (head.valid) {
            if (needHeadProbe) {
                VideoSync& sync = *videoSync;
                sync.nextProbeAt = now + 0.08;
                if (sync.generation != entry.generation) {
                    // New trigger: let syncAudioEngine seat the engine voice at the clip's
                    // cue/play start first, then force video onto that position next tick.
                    sync = VideoSync{};
                    sync.generation = entry.generation;
                    sync.forceSeek = true;
                    sync.nextProbeAt = now + 0.03;
                    obs_source_release(source);
                    continue;
                }
                if (clipPaused || head.velocity == 0.0) {
                    if (!sync.pausedKnown || !sync.lastPaused)
                        obs_source_media_play_pause(source, true);
                    sync.pausedKnown = true;
                    sync.lastPaused = true;
                } else {
                    const int stateNow = static_cast<int>(obs_source_media_get_state(source));
                    if (stateNow == OBS_MEDIA_STATE_PAUSED ||
                        stateNow == OBS_MEDIA_STATE_STOPPED ||
                        stateNow == OBS_MEDIA_STATE_ENDED)
                        obs_source_media_play_pause(source, false);
                    sync.pausedKnown = true;
                    sync.lastPaused = false;
                    const double position =
                        static_cast<double>(obs_source_media_get_time(source)) / 1000.0;
                    const double drift = head.sourceSeconds - position;

                    // OBS reports the frame currently in its pipeline and the engine reports
                    // the audio it just queued, so a constant offset of a few frames is
                    // normal, not desync. Measure it once per trigger, then only correct what
                    // moves away from that baseline.
                    const bool seekCooledDown = (now - sync.lastSeekAt >= 0.55);
                    if (sync.forceSeek) {
                        sync.forceSeek = false;
                        if (std::fabs(drift) > 0.04) {
                            obs_source_media_set_time(
                                source, static_cast<int64_t>(
                                            std::llround(head.sourceSeconds * 1000.0)));
                            sync.lastSeekAt = now;
                        }
                    } else if (std::fabs(drift) > 1.5) {
                        if (seekCooledDown) {
                            obs_source_media_set_time(
                                source, static_cast<int64_t>(
                                            std::llround(head.sourceSeconds * 1000.0)));
                            VideoSync reset;
                            reset.generation = entry.generation;
                            reset.lastSeekAt = now;
                            reset.nextProbeAt = sync.nextProbeAt;
                            sync = reset;
                        }
                    } else if (sync.samples < 15) {
                        if (now - sync.lastSeekAt >= 0.12) {
                            sync.bias += drift;
                            ++sync.samples;
                            if (sync.samples == 15) sync.bias /= 15.0;
                        }
                    } else {
                        const double error = drift - sync.bias;
                        videoDriftMs_ = std::max(videoDriftMs_, std::fabs(error) * 1000.0);
                        if (std::fabs(error) > 0.28 && seekCooledDown) {
                            obs_source_media_set_time(
                                source, static_cast<int64_t>(
                                            std::llround(head.sourceSeconds * 1000.0)));
                            VideoSync reset;
                            reset.generation = entry.generation;
                            reset.lastSeekAt = now;
                            reset.nextProbeAt = sync.nextProbeAt;
                            sync = reset;
                        }
                    }
                }
            }
            obs_source_release(source);
            continue;
        }

        // The user is dragging the timeline playhead: do not fight the seek with
        // loop-boundary or resume logic until the drag ends.
        if (uiScrubActive_ && entry.clip->id == scrubClipId_) {
            obs_source_release(source);
            continue;
        }
        const int64_t durationMs = obs_source_media_get_duration(source);
        if (durationMs <= 0) {
            obs_source_release(source);
            continue;
        }
        const double duration = static_cast<double>(durationMs) / 1000.0;
        const double in =
            entry.clip->in_point >= 0.0f
                ? std::clamp(static_cast<double>(entry.clip->in_point), 0.0, duration)
                : 0.0;
        double out = entry.clip->out_point > 0.0f
                         ? std::clamp(static_cast<double>(entry.clip->out_point), 0.0, duration)
                         : duration;
        if (out - in < 0.05) out = std::min(duration, in + 0.05);

        const uint64_t key =
            entry.clip->id ^ (entry.preview ? 0x8000000000000000ull : 0ull);
        TransportRuntime& state = transportRuntime_[key];

        if (state.generation != entry.generation) {
            state.generation = entry.generation;
            state.manualTime = -1.0;
            state.dirSign = 0;
            state.ended = false;
            state.awaitingIn = false;
            state.needStartSeek = true;
            state.fastLoopReady = false;
            state.pausedKnown = false;
            state.lastPaused = false;
            state.nextProbeAt = 0.0;
        }
        if (state.playMode != static_cast<int>(entry.clip->play_mode)) {
            state.playMode = static_cast<int>(entry.clip->play_mode);
            state.manualTime = -1.0;
            state.dirSign = 0;
            state.ended = false;
            state.awaitingIn = false;
            state.fastLoopReady = false;
        }
        if (state.direction != entry.clip->direction) {
            state.direction = entry.clip->direction;
            state.manualTime = -1.0;
            state.dirSign = 0;
            state.ended = false;
            state.awaitingIn = false;
            state.fastLoopReady = false;
        }
        if (state.transportMode != entry.clip->transport_mode) {
            state.transportMode = entry.clip->transport_mode;
            state.ended = false;
            state.awaitingIn = false;
            state.fastLoopReady = false;
        }
        if (state.beatLoop != entry.clip->beat_loop) {
            state.beatLoop = entry.clip->beat_loop;
            state.ended = false;
            state.awaitingIn = false;
            state.fastLoopReady = false;
        }

        // Forward timeline/BPM loops keep the source's own looping enabled even when In/Out
        // trims are set. The trim window is handled by the out-boundary seek below; if the
        // source reaches the end of the file while seeking it must keep running instead of
        // stopping at ENDED (trimmed Out or In-only trims otherwise appear to stop looping).
        // Only plain untrimmed loops can skip the boundary logic entirely.
        const bool hasCustomTrim = (in > 0.015) || (out < duration - 0.04);
        // Playback start/cue: trigger starts here, independent from the In/Out trim loop.
        const double start =
            std::clamp(core::clipPlayStartSeconds(*entry.clip, duration), in, out);
        const bool hasCustomStart = std::fabs(start - in) > 0.015;
        const bool nativeLoop = entry.clip->play_mode == core::PlayMode::Loop &&
                                entry.clip->direction == 0 &&
                                (entry.clip->transport_mode == 0 ||
                                 entry.clip->transport_mode == 1) &&
                                entry.clip->beat_loop == 0;
        // A custom start point has to seek on trigger, so it cannot skip the UI transport
        // logic and let the source loop natively from 0.
        const bool untrimmedNativeLoop = nativeLoop && !hasCustomTrim && !hasCustomStart;
        if (untrimmedNativeLoop) state.needStartSeek = false;
        if (state.nativeLoop < 0) {
            // Seed initial state from the source's actual setting so the first UI tick after
            // trigger does NOT fire a redundant `SourceUpdate` that restarts the decoder 33ms in!
            obs_data_t* curData = obs_source_get_settings(source);
            state.nativeLoop = obs_data_get_bool(curData, "looping") ? 1 : 0;
            obs_data_release(curData);
        }
        if (state.nativeLoop != static_cast<int>(nativeLoop)) {
            state.nativeLoop = nativeLoop ? 1 : 0;
            const std::string id = entry.clip->source.value("id", std::string());
            const std::string type = entry.clip->source.value("type", std::string());
            if (id == "ffmpeg_source" || type == "video") {
                core::json settings = core::json::object();
                if (entry.clip->source.contains("settings") &&
                    entry.clip->source["settings"].is_object())
                    settings = entry.clip->source["settings"];
                if (settings.empty()) {
                    settings["is_local_file"] = true;
                    settings["local_file"] =
                        entry.clip->source.value("path", std::string());
                    settings["hw_decode"] = true;
                    settings["restart_on_activate"] = false;
                }
                settings["looping"] = nativeLoop;
                settings["clear_on_media_end"] = false;
                settings["speed_percent"] = core::clipSpeedPercent(*entry.clip, syncBpm);
                render::SourceUpdate update;
                update.clip_id = entry.clip->id;
                update.id = "ffmpeg_source";
                update.settings = std::move(settings);
                render::sendSourceUpdate(mix_, std::move(update));
            }
        }

        if (clipPaused) {
            if (!state.pausedKnown || !state.lastPaused)
                obs_source_media_play_pause(source, true);
            state.pausedKnown = true;
            state.lastPaused = true;
            if (state.fastLoopReady) state.nextProbeAt = now + 0.5;
            state.awaitingIn = false;
            state.ended = false;
            obs_source_release(source);
            continue;
        }

        // Manual clock: hold the current frame and let the trim bar scrub it.
        if (entry.clip->transport_mode == 2) {
            obs_source_media_play_pause(source, true);
            const double position =
                static_cast<double>(obs_source_media_get_time(source)) / 1000.0;
            if (position < in || position > out) {
                obs_source_media_set_time(
                    source, static_cast<int64_t>(std::llround(in * 1000.0)));
            }
            obs_source_release(source);
            continue;
        }

        // BPM clock follows RONA's tempo: clipPlaybackRate() scales both audio and video
        // by (BPM / 120) x multiplier, and the beat-loop segment is sized from BPM too.

        // Multiplier 0 freezes the clip at its current frame.
        if (entry.clip->transport_mode == 1 && entry.clip->bpm_multiplier <= 0.0f) {
            obs_source_media_play_pause(source, true);
            state.fastLoopReady = false;
            obs_source_release(source);
            continue;
        }

        double effOut = out;
        if (const double span = beatLoopSpan(*entry.clip); span > 0.0)
            effOut = std::clamp(in + span, in + 0.05, out);
        const double playStart = std::clamp(start, in, std::max(in, effOut));

        const bool manual =
            entry.clip->direction != 0 || entry.clip->play_mode == core::PlayMode::Bounce;
        if (manual) {
            obs_source_media_play_pause(source, true);
            const double speed = std::clamp(
                static_cast<double>(core::clipPlaybackRate(*entry.clip, syncBpm)), 0.0, 2.0);
            if (state.manualTime < in - 0.001 || state.manualTime > effOut + 0.001)
                state.manualTime = entry.clip->direction == 1 ? effOut : playStart;
            if (state.dirSign == 0)
                state.dirSign =
                    entry.clip->direction == 1
                        ? -1
                        : (entry.clip->direction == 3 && (std::rand() & 1)) ? -1 : 1;

            state.manualTime += state.dirSign * dt * speed;
            if (state.manualTime > effOut) {
                if (entry.clip->play_mode == core::PlayMode::Bounce) {
                    state.manualTime = effOut;
                    state.dirSign = -1;
                } else if (entry.clip->play_mode == core::PlayMode::Loop) {
                    state.manualTime = in;
                    if (entry.clip->direction == 3)
                        state.dirSign = (std::rand() & 1) ? -1 : 1;
                } else if (entry.clip->play_mode == core::PlayMode::Random) {
                    const double r =
                        static_cast<double>(std::rand() % 1000) / 1000.0;
                    state.manualTime = in + r * (effOut - in);
                    if (entry.clip->direction == 3)
                        state.dirSign = (std::rand() & 1) ? -1 : 1;
                } else {
                    state.manualTime = effOut;
                    if (!state.ended) {
                        state.ended = true;
                        if (!entry.preview && entry.layer >= 0)
                            ended.emplace_back(entry.layer, entry.clip->id);
                    }
                }
            } else if (state.manualTime < in) {
                if (entry.clip->play_mode == core::PlayMode::Bounce) {
                    state.manualTime = in;
                    state.dirSign = 1;
                } else if (entry.clip->play_mode == core::PlayMode::Loop) {
                    state.manualTime = effOut;
                    if (entry.clip->direction == 3)
                        state.dirSign = (std::rand() & 1) ? -1 : 1;
                } else {
                    state.manualTime = in;
                }
            }
            const int64_t targetMs = static_cast<int64_t>(std::llround(state.manualTime * 1000.0));
            if (targetMs != state.lastManualMs && (now - state.lastSeekAt >= 0.040)) {
                obs_source_media_set_time(source, targetMs);
                state.lastManualMs = targetMs;
                state.lastSeekAt = now;
            }
            obs_source_release(source);
            continue;
        }

        const int mediaState =
            static_cast<int>(obs_source_media_get_state(source));
        if (!state.ended && (mediaState == OBS_MEDIA_STATE_PAUSED ||
                             mediaState == OBS_MEDIA_STATE_STOPPED)) {
            obs_source_media_play_pause(source, false);
        }
        state.pausedKnown = true;
        state.lastPaused = false;

        // When `untrimmedNativeLoop` is active, let `obs-ffmpeg`'s internal demuxer loop
        // wrap seamlessly at the packet level without ANY UI-thread seeks! Trimmed clips
        // also keep source looping enabled, but still run the In/Out seek logic below.
        if (untrimmedNativeLoop) {
            state.awaitingIn = false;
            state.ended = false;
            state.fastLoopReady = true;
            state.nextProbeAt = now + 0.5;
            obs_source_release(source);
            continue;
        }
        state.fastLoopReady = false;

        double position =
            static_cast<double>(obs_source_media_get_time(source)) / 1000.0;
        if (state.needStartSeek) {
            state.needStartSeek = false;
            state.ended = false;
            if (std::fabs(position - playStart) > 0.04) {
                audioLog("transport start clip=%llu pos=%.2f -> start=%.2f (in=%.2f out=%.2f)",
                         static_cast<unsigned long long>(entry.clip->id), position, playStart,
                         in, effOut);
                obs_source_media_set_time(
                    source, static_cast<int64_t>(std::llround(playStart * 1000.0)));
                state.awaitingIn = true;
                state.lastSeekAt = now;
                position = playStart;
                const int after =
                    static_cast<int>(obs_source_media_get_state(source));
                if (after == OBS_MEDIA_STATE_ENDED || after == OBS_MEDIA_STATE_STOPPED)
                    obs_source_media_play_pause(source, false);
            }
        }
        const bool seekReady = (!state.awaitingIn) || (now - state.lastSeekAt >= 0.40);
        // Seek once at the boundary; re-seeking every tick restarts decoding and looks
        // chaotic because libobs only seeks to the previous keyframe.
        if (position >= effOut - 0.02) {
            if (entry.clip->play_mode == core::PlayMode::Loop) {
                if (seekReady) {
                    obs_source_media_set_time(
                        source, static_cast<int64_t>(std::llround(in * 1000.0)));
                    state.awaitingIn = true;
                    state.lastSeekAt = now;
                    state.ended = false;
                    const int after =
                        static_cast<int>(obs_source_media_get_state(source));
                    if (after == OBS_MEDIA_STATE_ENDED ||
                        after == OBS_MEDIA_STATE_STOPPED)
                        obs_source_media_play_pause(source, false);
                }
            } else if (entry.clip->play_mode == core::PlayMode::Random) {
                if (seekReady) {
                    const double r =
                        static_cast<double>(std::rand() % 1000) / 1000.0;
                    const double target = in + r * std::max(0.0, effOut - in);
                    obs_source_media_set_time(
                        source, static_cast<int64_t>(std::llround(target * 1000.0)));
                    state.awaitingIn = true;
                    state.lastSeekAt = now;
                    state.ended = false;
                    const int after =
                        static_cast<int>(obs_source_media_get_state(source));
                    if (after == OBS_MEDIA_STATE_ENDED ||
                        after == OBS_MEDIA_STATE_STOPPED)
                        obs_source_media_play_pause(source, false);
                }
            } else if (!state.ended) {
                obs_source_media_play_pause(source, true);
                state.ended = true;
                if (!entry.preview && entry.layer >= 0)
                    ended.emplace_back(entry.layer, entry.clip->id);
            }
        } else if (position < in - 0.1) {
            if (seekReady) {
                obs_source_media_set_time(
                    source, static_cast<int64_t>(std::llround(in * 1000.0)));
                state.awaitingIn = true;
                state.lastSeekAt = now;
            }
        } else {
            state.awaitingIn = false;
            if (state.ended && position < effOut - 0.2) state.ended = false;
        }
        obs_source_release(source);
    }

    if (!ended.empty()) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (const auto& [layer, clipId] : ended)
                handleEndedLocked(static_cast<size_t>(layer), clipId);
        }
        refreshGrid();
    }
#endif
}
void MainWindow::scheduleTrimSnap() {
#if defined(RONA_HAVE_OBS)
    if (!lastCell_) return;
    const int token = ++trimSnapToken_;
    QTimer::singleShot(350, this, [this, token] {
        if (token != trimSnapToken_ || !lastCell_) return;
        core::Clip clip;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            const int layer = lastCell_->first;
            const int column = lastCell_->second;
            if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
            const auto& clips = comp_.layers[layer].clips;
            if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                return;
            clip = *clips[column];
        }
        // Nothing to snap until the user has actually set a non-zero In point (0.0s is
        // always an IDR keyframe!). Also never pause a live playing output clip for 320 ms!
        if (clip.in_point <= 0.005f) return;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (size_t l = 0; l < mix_.layers.size() && l < comp_.layers.size(); ++l) {
                const core::Clip* slot = render::activeClipFor(comp_, mix_.layers[l], l);
                if (slot && slot->id == clip.id && clip.direction != 2) {
                    return; // Live on output: do not pause for 320 ms keyframe probe!
                }
            }
        }
        void* live = render::acquireSource(clip.id, false);
        if (!live) live = render::acquireSource(clip.id, true);
        if (!live) return;
        auto* source = static_cast<obs_source_t*>(live);
        const int64_t durationMs = obs_source_media_get_duration(source);
        if (durationMs <= 0) {
            obs_source_release(source);
            return;
        }
        const double requested = static_cast<double>(clip.in_point);
        const bool wasPlaying =
            obs_source_media_get_state(source) == OBS_MEDIA_STATE_PLAYING;
        // Pause while probing so the reported time is the seek result, not playback drift.
        if (wasPlaying) obs_source_media_play_pause(source, true);
        obs_source_media_set_time(source, static_cast<int64_t>(requested * 1000.0));
        obs_source_release(source);

        QTimer::singleShot(320, this, [this, token, clipId = clip.id, requested,
                                      wasPlaying,
                                      duration = static_cast<double>(durationMs) / 1000.0] {
            void* again = render::acquireSource(clipId, false);
            if (!again) again = render::acquireSource(clipId, true);
            if (!again) return;
            auto* source = static_cast<obs_source_t*>(again);
            const double landed =
                static_cast<double>(obs_source_media_get_time(source)) / 1000.0;
            if (wasPlaying) obs_source_media_play_pause(source, false);
            obs_source_release(source);
            if (token != trimSnapToken_ || !lastCell_) return;
            if (std::fabs(landed - requested) < 0.03) return;

            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const int layer = lastCell_->first;
                const int column = lastCell_->second;
                if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
                auto& clips = comp_.layers[layer].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                    return;
                auto& target = *clips[column];
                target.in_point = static_cast<float>(std::clamp(landed, 0.0, duration));
                if (target.out_point > 0.0f &&
                    target.out_point <= target.in_point + 0.05f) {
                    target.out_point =
                        static_cast<float>(std::min(duration, target.in_point + 0.05));
                }
                if (target.cue_point >= 0.0f) {
                    const double outBound = target.out_point > 0.0f
                                                ? static_cast<double>(target.out_point)
                                                : duration;
                    target.cue_point = static_cast<float>(std::clamp(
                        static_cast<double>(target.cue_point),
                        static_cast<double>(target.in_point), outBound));
                }
                if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
                    previewCell_->second == static_cast<size_t>(column))
                    mix_.preview.clip = target;
            }
            if (clipInSpin_) {
                const QSignalBlocker block(clipInSpin_);
                clipInSpin_->setValue(landed);
            }
            if (clipTrimBar_) {
                const double out = clipOutSpin_ ? clipOutSpin_->value() : duration;
                clipTrimBar_->setRange(landed, out);
            }
            if (clipCueSpin_ && !clipCueSpin_->hasFocus()) {
                const double out = clipOutSpin_ ? clipOutSpin_->value() : duration;
                const double cue = std::clamp(clipCueSpin_->value(), landed, out);
                const QSignalBlocker block(clipCueSpin_);
                clipCueSpin_->setRange(landed, out);
                clipCueSpin_->setValue(cue);
            }
            if (status_)
                setStatusNotice(
                    QStringLiteral("In snapped to %1 s (nearest seekable keyframe)")
                        .arg(landed, 0, 'f', 2));
        });
    });
#endif
}

void MainWindow::ensureProxyForClip(uint64_t clipId, const std::string& path) {
    if (clipId == 0 || path.empty()) return;
    if (isAudioFile(QString::fromStdString(path))) return;
    if (status_) setStatusNotice(QStringLiteral("Building proxy for clip %1...").arg(clipId), 2.0);
    const QPointer<MainWindow> guard(this);
    const uint64_t token = proxyToken_;
    media::ensureProxy(clipId, path, Paths::cacheDir().toStdString(),
                       [this, guard, clipId, token](uint64_t id, std::string proxy) {
                           if (proxy.empty() || !guard) return;
                           QMetaObject::invokeMethod(
                               guard.data(),
                               [this, guard, id, proxy, token] {
                                   if (!guard || token != proxyToken_) return;
                                   // The clip may have been patched while the proxy was
                                   // building; only accept a proxy for its current file.
                                   std::string currentFile;
                                   {
                                       std::lock_guard<std::recursive_mutex> lock(
                                           mix_.mutex);
                                       for (const auto& layer : comp_.layers) {
                                           for (const auto& slot : layer.clips) {
                                               if (!slot || slot->id != id) continue;
                                               const std::string sid = slot->source.value(
                                                   "id", std::string());
                                               const std::string type = slot->source.value(
                                                   "type", std::string());
                                               if (sid != "ffmpeg_source" &&
                                                   sid != "vlc_source" && type != "video")
                                                   continue;
                                               if (slot->source.contains("settings") &&
                                                   slot->source["settings"].is_object())
                                                   currentFile =
                                                       slot->source["settings"].value(
                                                           "local_file", std::string());
                                               if (currentFile.empty())
                                                   currentFile = slot->source.value(
                                                       "path", std::string());
                                           }
                                       }
                                   }
                                   if (currentFile.empty()) return;
                                   if (proxy != media::proxyPathFor(
                                                    currentFile,
                                                    Paths::cacheDir().toStdString()))
                                       return;
                                   render::setProxy(id, proxy);
                                   if (status_)
                                       setStatusNotice(
                                           QStringLiteral("Proxy ready for clip %1")
                                               .arg(id));
                                   // Re-snap In: it may have been snapped to a coarse
                                   // keyframe before the dense proxy existed.
                                   if (lastCell_) {
                                       const int layer = lastCell_->first;
                                       const int column = lastCell_->second;
                                       uint64_t current = 0;
                                       {
                                           std::lock_guard<std::recursive_mutex> lock(
                                               mix_.mutex);
                                           if (layer >= 0 && layer < static_cast<int>(
                                                                     comp_.layers.size())) {
                                               const auto& clips =
                                                   comp_.layers[layer].clips;
                                               if (column >= 0 && column < static_cast<int>(
                                                                           clips.size()) &&
                                                   clips[column])
                                                   current = clips[column]->id;
                                           }
                                       }
                                       if (current == id) scheduleTrimSnap();
                                   }
                               },
                               Qt::QueuedConnection);
                       });
}

void MainWindow::ensureProxyForLastClip(const std::string& path) {
    if (!lastCell_) return;
    uint64_t clipId = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int layer = lastCell_->first;
        const int column = lastCell_->second;
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clipId = clips[column]->id;
    }
    ensureProxyForClip(clipId, path);
}

void MainWindow::openInteractWindow(int layer, int column, bool record) {
#if defined(RONA_HAVE_OBS)
    uint64_t clipId = 0;
    QString name = QStringLiteral("Interact");
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clipId = clips[column]->id;
        name = QString::fromStdString(clips[column]->name);
    }

    void* source = render::acquireSource(clipId);
    if (!source) {
        setStatusNotice(QStringLiteral("Preview or trigger the clip first"));
        return;
    }
    if (!(obs_source_get_output_flags(static_cast<obs_source_t*>(source)) &
          OBS_SOURCE_INTERACTION)) {
        obs_source_release(static_cast<obs_source_t*>(source));
        setStatusNotice(QStringLiteral("This source is not interactive"));
        return;
    }

    auto saveTake = [this, layer, column](const std::string& take) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        if (take.empty()) {
            clips[column]->input_recording = core::json::object();
            setStatusNotice(QStringLiteral("Rekaman dihapus"));
        } else {
            clips[column]->input_recording = core::json::parse(take, nullptr, false);
            setStatusNotice(QStringLiteral("Rekaman disimpan ke clip (loop aktif)"));
        }
        if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
            previewCell_->second == static_cast<size_t>(column) && clips[column])
            mix_.preview.clip = *clips[column];
    };

    auto* window = new InteractWindow(this, source,
                                      name.isEmpty() ? QStringLiteral("Interact") : name,
                                      saveTake, record, clipId);
    window->show();
    window->raise();
#else
    (void)layer;
    (void)column;
    (void)record;
#endif
}

void MainWindow::resetProject() {
    closeNodeEditor();
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_ = core::Composition::create_default();
        comp_.width = 1920;
        comp_.height = 1080;
        mix_.layers.assign(comp_.layers.size(), render::LayerRuntime{});
        lastLayerColumn_.assign(comp_.layers.size(), -1);
        pendingNodeMidiClipId_ = 0;
        pendingNodeMidiData_.reset();
        liveMidiPreviewClipId_ = 0;
        liveMidiPreviewData_.reset();
        mix_.preview.clip.reset();
        mix_.preview.generation++;
        mix_.resetGeneration++;
        mix_.transportPaused = false;
        transportPaused_ = false;
        previewStoppedByTransport_ = false;
        errorColumn_.assign(comp_.layers.size(), std::nullopt);
        previewCell_.reset();
        lastCell_.reset();
        mix_.activeColumn = -1;
        mix_.queuedColumn = -1;
        selectedLayer_ = -1;
        selectedColumn_ = -1;
        projectPath_.clear();
        ++proxyToken_;
        transportRuntime_.clear();
        autopilotBags_.clear();
        clipboard_.reset();
        render::clearProxies();
        render::AudioEngine::instance().clearCache();
        audioSceneHashValid_ = false;
        // Clip ids restart from 1 in a new project; stale per-id state from the previous
        // project would leak into the new one (thumbnails, ended flags, pan cache).
        thumbs_.clear();
        thumbPng_.clear();
        nativeMutedIds_.clear();
        nativePan_.clear();
        videoSync_.clear();
        endedHandled_.clear();
        speedChangedAt_.clear();
        speedBefore_.clear();
        bpmRateTokens_.clear();
        virtualInputs_.clear();
        audioStatusCache_.clear();
        audioStatusAt_ = -1.0;
        mix_.events.clear();
        mix_.thumbs.clear();
        mix_.knownThumbs.clear();
        mix_.thumbRequests.clear();
        mix_.previewCommands.clear();
        mix_.sourceUpdates.clear();
        mix_.compositionFft = {0.0f, 0.0f, 0.0f};
        mix_.externalFft = {0.0f, 0.0f, 0.0f};
        mix_.clipFft.clear();
        render::clearExternalPlayheads();
    }
    rebuildDeckBar();
    refreshDashboardPanel();
    rebuildGrid();
    refreshGrid();
    rebuildInspector();
    setWindowTitle(QStringLiteral("Rona"));
    syncCanvasSize();
    render::takeProgram(mix_);
    applyPreviewSource();
    if (masterSlider_) masterSlider_->setValue(100);
    if (crossfader_) {
        const QSignalBlocker block(crossfader_);
        crossfader_->setValue(50);
    }
    clock_.set_bpm(comp_.bpm);
    if (bpmBox_) {
        const QSignalBlocker block(bpmBox_);
        bpmBox_->setValue(comp_.bpm);
    }
    if (quantiseBox_) {
        const QSignalBlocker block(quantiseBox_);
        quantiseBox_->setCurrentIndex(static_cast<int>(comp_.launch_quantise));
    }
    resetUndoHistory();
}

void MainWindow::openProject() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open project"), QString(),
        QStringLiteral("Rona project (*.rona);;All files (*)"));
    if (path.isEmpty()) return;
    openProjectPath(path);
}

void MainWindow::openProjectPath(const QString& path) {
    core::Composition loaded;
    core::ThumbnailMap loadedThumbs;
    const auto result = core::loadProject(path.toStdString(), loaded, &loadedThumbs);
    if (!result.ok) {
        std::fprintf(stderr, "rona: open failed: %s\n", result.error.c_str());
        setStatusNotice(QStringLiteral("Open failed: %1")
                            .arg(QString::fromStdString(result.error)),
                        6.0);
        return;
    }
    std::fprintf(stderr, "rona: opened %s (%zu layers)\n", path.toUtf8().constData(),
                 loaded.layers.size());
    closeNodeEditor();
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_ = std::move(loaded);
        lastLayerColumn_.assign(comp_.layers.size(), -1);
        pendingNodeMidiClipId_ = 0;
        pendingNodeMidiData_.reset();
        liveMidiPreviewClipId_ = 0;
        liveMidiPreviewData_.reset();
        for (auto& layer : comp_.layers)
            for (auto& slot : layer.clips)
                if (slot)
                    core::applyCanvasSize(*slot, static_cast<int>(comp_.width),
                                          static_cast<int>(comp_.height));
        mix_.layers.assign(comp_.layers.size(), render::LayerRuntime{});
        mix_.preview.clip.reset();
        mix_.preview.generation++;
        mix_.resetGeneration++;
        mix_.transportPaused = false;
        transportPaused_ = false;
        previewStoppedByTransport_ = false;
        mix_.events.clear();
        mix_.thumbs.clear();
        mix_.knownThumbs.clear();
        mix_.thumbRequests.clear();
        mix_.previewCommands.clear();
        mix_.sourceUpdates.clear();
        mix_.compositionFft = {0.0f, 0.0f, 0.0f};
        mix_.externalFft = {0.0f, 0.0f, 0.0f};
        mix_.clipFft.clear();
        mix_.activeColumn = -1;
        mix_.queuedColumn = -1;
        selectedLayer_ = -1;
        selectedColumn_ = -1;
        errorColumn_.assign(comp_.layers.size(), std::nullopt);
        previewCell_.reset();
        lastCell_.reset();
    }

    ++proxyToken_;
    transportRuntime_.clear();
    autopilotBags_.clear();
    clipboard_.reset();
    render::clearProxies();
    render::AudioEngine::instance().clearCache();
    audioSceneHashValid_ = false;
    // Inline Website pages are served from memory; register the loaded code before any
    // clip is triggered so the browser source has something to load.
    syncCodePages();
    // Composition effects live on the composition, not on a clip; the panel was built
    // before the project existed.
    rebuildCompositionEffects();
    // Clip ids restart from 1 in a loaded project; clear per-id state from the previous one.
    thumbs_.clear();
    thumbPng_.clear();
    // Restore the stills stored in the package, so the grid looks like it did on save and
    // the renderer never re-captures a clip that already has one.
    for (const auto& [clipId, png] : loadedThumbs) {
        if (png.empty()) continue;
        const QByteArray bytes(reinterpret_cast<const char*>(png.data()),
                               static_cast<int>(png.size()));
        const QImage image = QImage::fromData(bytes, "PNG");
        if (image.isNull()) continue;
        thumbPng_[clipId] = bytes;
        thumbs_[clipId] = QPixmap::fromImage(image);
        render::markThumbnailKnown(mix_, clipId);
    }
    nativeMutedIds_.clear();
    nativePan_.clear();
    videoSync_.clear();
    endedHandled_.clear();
    speedChangedAt_.clear();
    speedBefore_.clear();
    bpmRateTokens_.clear();
    virtualInputs_.clear();
    audioStatusCache_.clear();
    audioStatusAt_ = -1.0;
                render::clearExternalPlayheads();
    projectPath_ = path.toStdString();
    // The toolbar master fader writes comp_.master every tick, so a loaded project value
    // must be pushed into the slider or the next tick would replace it with the old one.
    if (masterSlider_)
        masterSlider_->setValue(
            std::clamp(static_cast<int>(std::lround(comp_.master * 100.0f)), 0, 100));
    if (masterOutputCombo_) {
        const QSignalBlocker block(masterOutputCombo_);
        const int index = masterOutputCombo_->findData(comp_.master_output_pair);
        if (index >= 0) masterOutputCombo_->setCurrentIndex(index);
    }
    if (crossfader_) {
        const QSignalBlocker block(crossfader_);
        crossfader_->setValue(std::clamp(
            static_cast<int>(std::lround(comp_.crossfader.position * 100.0f)), 0, 100));
    }
    // BPM and launch quantise are project fields too; the toolbar widgets must follow the
    // loaded values instead of keeping the previous project's.
    clock_.set_bpm(comp_.bpm);
    if (bpmBox_) {
        const QSignalBlocker block(bpmBox_);
        bpmBox_->setValue(comp_.bpm);
    }
    if (quantiseBox_) {
        const QSignalBlocker block(quantiseBox_);
        quantiseBox_->setCurrentIndex(static_cast<int>(comp_.launch_quantise));
    }
    rebuildDeckBar();
    refreshDashboardPanel();
    rebuildGrid();
    refreshGrid();
    lastCell_.reset();
    rebuildInspector();
    refreshLayerPanel();
    refreshBusPanel();
    refreshCompositionAudioFxPanel();
    applyPreviewSource();
    syncCanvasSize();
    render::takeProgram(mix_);
    setWindowTitle(QStringLiteral("Rona - %1").arg(QFileInfo(path).fileName()));
    setStatusNotice(QStringLiteral("Opened %1").arg(QFileInfo(path).fileName()));
    // A freshly opened project starts with a clean history.
    resetUndoHistory();

    // Test hook: start the first clip of the project immediately, so playback paths can be
    // exercised without driving the grid by hand.
    if (qEnvironmentVariableIsSet("RONA_AUTOTRIGGER")) {
        QTimer::singleShot(400, this, [this] {
            livePreview_ = false; // a trigger must go to the output for this test hook
            const bool allLayers = qEnvironmentVariableIsSet("RONA_TRIGGER_ALL");
            {
                std::vector<std::pair<int, int>> targets;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    for (size_t l = 0; l < comp_.layers.size(); ++l) {
                        const auto& clips = comp_.layers[l].clips;
                        for (size_t c = 0; c < clips.size(); ++c) {
                            if (!clips[c]) continue;
                            targets.emplace_back(static_cast<int>(l), static_cast<int>(c));
                            break;
                        }
                        if (!targets.empty() && !allLayers) break;
                    }
                }
                for (const auto& [l, c] : targets) {
                    {
                        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                        lastCell_ = std::make_pair(l, c);
                        selectedLayer_ = l;
                        selectedColumn_ = c;
                    }
                    trigger(l, c);
                }
            }
            // A grid trigger lands in the preview in studio mode; take it so the hook shows a
            // live program like a performance would.
            if (!qEnvironmentVariableIsSet("RONA_TAKE_OFF")) render::takeProgram(mix_);
        });
    }

    // Test hook: open the Node Editor on the first Nodes clip, so editor work can be
    // verified without driving the grid by hand. RONA_NODES_OPEN=1
    if (qEnvironmentVariableIsSet("RONA_NODES_OPEN")) {
        QTimer::singleShot(1200, this, [this] {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (size_t l = 0; l < comp_.layers.size(); ++l) {
                const auto& clips = comp_.layers[l].clips;
                for (size_t c = 0; c < clips.size(); ++c) {
                    if (!clips[c]) continue;
                    if (clips[c]->source.value("id", std::string()) != "rona_nodes") continue;
                    openNodeEditor(static_cast<int>(l), static_cast<int>(c));
                    return;
                }
            }
        });
    }
    // Test hook: trigger the View -> About RONA action without driving the native menu bar.
    // RONA_TEST_ABOUT=1
    if (qEnvironmentVariableIsSet("RONA_TEST_ABOUT")) {
        auto* aboutProbe = new QTimer(this);
        aboutProbe->setSingleShot(true);
        QObject::connect(aboutProbe, &QTimer::timeout, this, [this] {
            if (auto* action = findChild<QAction*>(QStringLiteral("aboutRonaAction")))
                action->trigger();
        });
        aboutProbe->start(1200);
    }

    // Test hook: move/scale/rotate the selected clip after the take, to check that the
    // program keeps the taken state (OBS studio behaviour).
    if (qEnvironmentVariableIsSet("RONA_XFORM")) {
        QTimer::singleShot(2600, this, [this] {
            if (!lastCell_) return;
            const auto cell = *lastCell_;
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (cell.first < 0 || cell.first >= static_cast<int>(comp_.layers.size())) return;
            auto& clips = comp_.layers[cell.first].clips;
            if (cell.second < 0 || cell.second >= static_cast<int>(clips.size()) ||
                !clips[cell.second])
                return;
            core::Clip& clip = *clips[cell.second];
            clip.scale_x = 50.0f;
            clip.scale_y = 50.0f;
            clip.rotation_z = 25.0f;
            if (mix_.preview.clip) mix_.preview.clip = clip;
        });
    }
    // Test hook: open the interact window for the first clip, to check that a second
    // display does not change the preview or the output.
    // Test hook: drive selection/trigger without synthetic mouse input.
    // RONA_UI_PROBE="layer,column,mode" where mode is trigger|preview|layer|column.
    if (const QByteArray probe = qgetenv("RONA_UI_PROBE"); !probe.isEmpty()) {
        QTimer::singleShot(1200, this, [this, probe] {
            const QStringList parts = QString::fromUtf8(probe).split(QLatin1Char(','));
            if (parts.size() < 3) return;
            const int layer = parts[0].toInt();
            const int column = parts[1].toInt();
            const QString mode = parts[2];
            if (mode == QStringLiteral("preview")) {
                selectCell(layer, column);
                setPreview(layer, column);
            } else if (mode == QStringLiteral("editor")) {
                selectCell(layer, column);
                openClipEditor(layer, column);
            } else if (mode == QStringLiteral("trigger")) {
                selectCell(layer, column);
                trigger(layer, column);
            } else if (mode == QStringLiteral("layer")) {
                selectLayer(layer);
            } else if (mode == QStringLiteral("column")) {
                selectedColumn_ = column;
                launchColumn(column);
            } else if (mode == QStringLiteral("bypass")) {
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    comp_.layers[layer].bypass = true;
                }
                refreshGrid();
            } else if (mode == QStringLiteral("solo")) {
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    comp_.layers[layer].solo = true;
                }
                refreshGrid();
            } else if (mode == QStringLiteral("queued")) {
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    comp_.launch_quantise = core::LaunchQuantise::Bar;
                }
                trigger(layer, column);
            } else if (mode == QStringLiteral("queuedhold")) {
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    if (mix_.layers.size() <= static_cast<size_t>(layer))
                        mix_.layers.resize(layer + 1);
                    mix_.layers[layer].queued = static_cast<size_t>(column);
                    mix_.layers[layer].queued_beat = 1.0e9;
                }
                refreshGrid();
            } else if (mode == QStringLiteral("follow")) {
                trigger(layer, column);
            } else if (mode == QStringLiteral("twostep")) {
                // Trigger one clip, then preview another: program must keep the trigger.
                selectCell(layer, column);
                trigger(layer, column);
                const int other = column > 0 ? column - 1 : column + 1;
                selectCell(layer, other);
                setPreview(layer, other);
            }
        });
    }

    // Test hook: move/swap a clip without a synthetic drag: RONA_MOVE_CLIP="fl,fc,tl,tc".
    if (const QByteArray move = qgetenv("RONA_MOVE_CLIP"); !move.isEmpty()) {
        QTimer::singleShot(1500, this, [this, move] {
            const QStringList parts = QString::fromUtf8(move).split(QLatin1Char(','));
            if (parts.size() != 4) return;
            moveClip(parts[0].toInt(), parts[1].toInt(), parts[2].toInt(), parts[3].toInt());
        });
    }

    // Test hook: undo/redo without synthetic keys, in milliseconds: RONA_UNDO="2500".
    if (const QByteArray ms = qgetenv("RONA_UNDO"); !ms.isEmpty()) {
        QTimer::singleShot(std::max(0, ms.toInt()), this, [this] { undo(); });
    }
    if (const QByteArray ms = qgetenv("RONA_REDO"); !ms.isEmpty()) {
        QTimer::singleShot(std::max(0, ms.toInt()), this, [this] { redo(); });
    }

    // Test hook: swap two layers without a synthetic drag: RONA_SWAP_LAYERS="a,b".
    if (const QByteArray swap = qgetenv("RONA_SWAP_LAYERS"); !swap.isEmpty()) {
        QTimer::singleShot(1500, this, [this, swap] {
            const QStringList parts = QString::fromUtf8(swap).split(QLatin1Char(','));
            if (parts.size() != 2) return;
            swapLayers(parts[0].toInt(), parts[1].toInt());
        });
    }

    if (qEnvironmentVariableIsSet("RONA_OPEN_INTERACT")) {
        QTimer::singleShot(1500, this, [this] {
            if (!lastCell_) return;
            openInteractWindow(lastCell_->first, lastCell_->second);
        });
    }

    // Test hook: open the HTML settings popup for the first HTML clip, so the dialog can be
    // inspected without driving the inspector by hand.
    if (qEnvironmentVariableIsSet("RONA_OPEN_HTML_SETTINGS")) {
        QTimer::singleShot(1500, this, [this] {
            int foundLayer = -1;
            int foundColumn = -1;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                for (size_t l = 0; l < comp_.layers.size() && foundLayer < 0; ++l) {
                    const auto& clips = comp_.layers[l].clips;
                    for (size_t c = 0; c < clips.size(); ++c) {
                        if (!clips[c]) continue;
                        if (clips[c]->source.value("id", std::string()) != "browser_source")
                            continue;
                        foundLayer = static_cast<int>(l);
                        foundColumn = static_cast<int>(c);
                        break;
                    }
                }
            }
            if (foundLayer >= 0) openHtmlSettings(foundLayer, foundColumn);
        });
    }

    // Test hook: open Preferences, so the audio device list can be inspected headlessly.
    if (qEnvironmentVariableIsSet("RONA_OPEN_PREFERENCES")) {
        QTimer::singleShot(1200, this, [this] { openPreferences(); });
    }
    if (const QByteArray wantTheme = qgetenv("RONA_THEME"); !wantTheme.isEmpty()) {
        QTimer::singleShot(1100, this, [this, wantTheme] {
            const QString spec = QString::fromUtf8(wantTheme);
            if (spec == QStringLiteral("cycle")) {
                bool ok = (ui::availableThemes().size() >= 7);
                for (const ui::ThemeInfo& info : ui::availableThemes()) {
                    applyAppTheme(QString::fromLatin1(info.id));
                    if (ui::currentThemeId() != QString::fromLatin1(info.id) ||
                        ui::token("accent").name().compare(QString::fromLatin1(info.accentHex),
                                                           Qt::CaseInsensitive) != 0) {
                        ok = false;
                    }
                }
                applyAppTheme(QStringLiteral("rona_monochrome"));
                ok = ok && (ui::currentThemeId() == QStringLiteral("rona_monochrome")) &&
                     (Preferences::instance().theme == "rona_monochrome");
                std::fprintf(stderr, "rona-theme cycle %s themes=%zu current=%s accent=%s\n",
                             ok ? "ok" : "FAIL", ui::availableThemes().size(),
                             ui::currentThemeId().toUtf8().constData(),
                             ui::token("accent").name().toUtf8().constData());
            } else {
                applyAppTheme(spec);
                std::fprintf(stderr, "rona-theme set current=%s name=%s accent=%s\n",
                             ui::currentThemeId().toUtf8().constData(),
                             ui::currentThemeName().toUtf8().constData(),
                             ui::token("accent").name().toUtf8().constData());
            }
        });
    }
    if (qEnvironmentVariableIsSet("RONA_LAYER_OPS")) {
        QTimer::singleShot(1100, this, [this] {
            const size_t baseCount = comp_.layers.size();
            addLayer(-1);
            const size_t afterAdd = comp_.layers.size();
            addLayer(0);
            const size_t afterInsertTop = comp_.layers.size();
            duplicateLayer(0);
            const size_t afterDup = comp_.layers.size();
            removeLayer(0);
            removeLayer(0);
            removeLayer(static_cast<int>(comp_.layers.size()) - 1);
            const size_t afterRem = comp_.layers.size();
            const bool ok = (afterAdd == baseCount + 1) &&
                            (afterInsertTop == baseCount + 2) &&
                            (afterDup == baseCount + 3) &&
                            (afterRem == baseCount) &&
                            (mix_.layers.size() == baseCount) &&
                            (strips_.size() == baseCount);
            std::fprintf(stderr,
                         "rona-layers ops %s base=%zu add=%zu insert=%zu dup=%zu final=%zu\n",
                         ok ? "ok" : "FAIL", baseCount, afterAdd, afterInsertTop, afterDup,
                         afterRem);
        });
    }
    if (qEnvironmentVariableIsSet("RONA_COLUMN_OPS")) {
        QTimer::singleShot(1100, this, [this] {
            const int initHdrX = (!headers_.empty() && headers_[0]) ? headers_[0]->x() : -1;
            const int initCellX = (!cells_.empty() && cells_[0]) ? cells_[0]->x() : -1;
            const int initHdrGridX = (!headers_.empty() && headers_[0] && gridHost_)
                                         ? headers_[0]->mapTo(gridHost_, QPoint(0, 0)).x()
                                         : -1;
            const int initCellGridX = (!cells_.empty() && cells_[0] && gridHost_)
                                          ? cells_[0]->mapTo(gridHost_, QPoint(0, 0)).x()
                                          : -1;
            const size_t baseCols = comp_.columns.size();
            addColumn(-1);
            const size_t afterAdd = comp_.columns.size();
            addColumn(0);
            const size_t afterInsert = comp_.columns.size();
            duplicateColumn(1);
            const size_t afterDup = comp_.columns.size();
            headerContent_->layout()->activate();
            rowContent_->layout()->activate();
            bool nineAligned = (headers_.size() == afterDup && cells_.size() >= afterDup);
            for (size_t c = 0; c < headers_.size() && nineAligned; ++c) {
                if (!headers_[c] || !cells_[c] || headers_[c]->x() != cells_[c]->x())
                    nineAligned = false;
            }
            clearColumn(2);
            removeColumn(0);
            removeColumn(1);
            removeColumn(static_cast<int>(comp_.columns.size()) - 1);
            const size_t afterRem = comp_.columns.size();
            QTimer::singleShot(150, this, [this, baseCols, afterAdd, afterInsert, afterDup, afterRem,
                                           initHdrX, initCellX, initHdrGridX, initCellGridX,
                                           nineAligned] {
                bool clipsAligned = true;
                for (const core::Layer& l : comp_.layers) {
                    if (l.clips.size() != afterRem) clipsAligned = false;
                }
                bool xAligned = nineAligned && (headers_.size() == afterRem && cells_.size() >= afterRem);
                for (size_t c = 0; c < headers_.size() && xAligned; ++c) {
                    if (!headers_[c] || !cells_[c] ||
                        headers_[c]->mapTo(gridHost_, QPoint(0, 0)).x() !=
                            cells_[c]->mapTo(gridHost_, QPoint(0, 0)).x())
                        xAligned = false;
                }
                const bool ok = (afterAdd == baseCols + 1) &&
                                (afterInsert == baseCols + 2) &&
                                (afterDup == baseCols + 3) &&
                                (afterRem == baseCols) &&
                                (headers_.size() == baseCols) &&
                                clipsAligned && xAligned &&
                                (initHdrGridX == initCellGridX);
                std::fprintf(stderr,
                             "rona-columns ops %s base=%zu add=%zu insert=%zu dup=%zu final=%zu "
                             "init_hdr=%d/%d init_cell=%d/%d x_aligned=%d col0_x=%d cell0_x=%d "
                             "hscroll=%d bscroll=%d\n",
                             ok ? "ok" : "FAIL", baseCols, afterAdd, afterInsert, afterDup, afterRem,
                             initHdrX, initHdrGridX, initCellX, initCellGridX,
                             xAligned ? 1 : 0,
                             !headers_.empty() && headers_[0] ? headers_[0]->x() : -1,
                             !cells_.empty() && cells_[0] ? cells_[0]->x() : -1,
                             headerScroll_ ? headerScroll_->horizontalScrollBar()->value() : -1,
                             bodyScroll_ ? bodyScroll_->horizontalScrollBar()->value() : -1);
            });
        });
    }

    // Test hook: open the node editor for the first Nodes clip, so the graph canvas can be
    // inspected without driving the inspector by hand.
    if (qEnvironmentVariableIsSet("RONA_OPEN_NODES")) {
        QTimer::singleShot(1500, this, [this] {
            int foundLayer = -1;
            int foundColumn = -1;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                for (size_t l = 0; l < comp_.layers.size() && foundLayer < 0; ++l) {
                    const auto& clips = comp_.layers[l].clips;
                    for (size_t c = 0; c < clips.size(); ++c) {
                        if (!clips[c]) continue;
                        if (clips[c]->source.value("id", std::string()) != "rona_nodes")
                            continue;
                        foundLayer = static_cast<int>(l);
                        foundColumn = static_cast<int>(c);
                        break;
                    }
                }
            }
            if (foundLayer >= 0) openNodeEditor(foundLayer, foundColumn);
        });
    }

    // Test hook: float a panel without dragging, to check the dock shell/layout state.
    // RONA_DOCK_FLOAT="monitors|composition|layer|clip|group|sources|effects|files".
    if (const QByteArray name = qgetenv("RONA_DOCK_FLOAT"); !name.isEmpty()) {
        QTimer::singleShot(1400, this, [this, name] {
            QDockWidget* dock = nullptr;
            if (name == "mixer") dock = mixerDock_;
            else if (name == "monitors" || name == "preview") dock = previewDock_;
            else if (name == "program") dock = programDock_;
            else if (name == "composition") dock = compositionDock_;
            else if (name == "layer") dock = layerDock_;
            else if (name == "clip") dock = clipDock_;
            else if (name == "group") dock = groupDock_;
            else if (name == "sources") dock = sourcesDock_;
            else if (name == "effects") dock = effectsDock_;
            else if (name == "files") dock = filesDock_;
            if (!dock) return;
            dock->setFloating(true);
            dock->move(80, 80);
            dock->resize(420, 520);
            dock->show();
        });
    }

    // Test hook: show the Clip tab, so the inspector can be inspected without clicking.
    if (qEnvironmentVariableIsSet("RONA_CLIP_TAB")) {
        QTimer::singleShot(1200, this, [this] {
            showPanelDock(clipDock_);
            if (clipScroll_ && clipScroll_->verticalScrollBar())
                clipScroll_->verticalScrollBar()->setValue(
                    clipScroll_->verticalScrollBar()->maximum());
        });
    }


    // Test hook: drive one transform drag on the preview monitor, then report both copies.
    if (qEnvironmentVariableIsSet("RONA_XFORM_DRAG")) {
        QTimer::singleShot(3500, this, [this] {
            if (!clipPreview_) return;
            core::Clip preview;
            if (!previewedClip(preview)) {
                std::fprintf(stderr, "xform-drag: no preview clip\n");
                std::fflush(stderr);
                return;
            }
            const core::TransformRect rect = clipTransformRectFor(preview);
            const float compW = static_cast<float>(comp_.width);
            const float compH = static_cast<float>(comp_.height);
            const int w = clipPreview_->width();
            const int h = clipPreview_->height();
            const double compAspect = static_cast<double>(compW) / compH;
            const double viewAspect = static_cast<double>(w) / h;
            double dw = w, dh = h, ox = 0.0, oy = 0.0;
            if (viewAspect > compAspect) {
                dw = h * compAspect;
                ox = (w - dw) * 0.5;
            } else {
                dh = w / compAspect;
                oy = (h - dh) * 0.5;
            }
            auto toWidget = [&](float cx, float cy) {
                return QPointF(ox + cx * dw / compW, oy + cy * dh / compH);
            };
            transformPress(toWidget(rect.cx, rect.cy), Qt::NoModifier, Qt::LeftButton);
            transformMove(toWidget(rect.cx + compW * 0.10f, rect.cy - compH * 0.10f),
                          Qt::NoModifier);
            transformRelease(toWidget(rect.cx, rect.cy));
            core::Clip after;
            previewedClip(after);
            std::fprintf(stderr, "xform-drag preview pos=%.2f,%.2f\n", after.pos_x,
                         after.pos_y);
            std::fflush(stderr);
        });
    }

    // Test hook: start in non-studio mode (single program monitor).
    if (qEnvironmentVariableIsSet("RONA_STUDIO_OFF")) {
        QTimer::singleShot(800, this, [this] {
            setLiveMode(true);
            setStudioMode(false);
        });
    }
    // Test hook: force Studio (Live is the default).
    if (qEnvironmentVariableIsSet("RONA_STUDIO_ON")) {
        QTimer::singleShot(800, this, [this] {
            setLiveMode(false);
            setStudioMode(true);
        });
    }
    // Test hook: trigger another column after the take, to check that Studio audio stays on
    // the program (RONA_LATE_TRIGGER=<1-based column>).
    if (const QByteArray late = qgetenv("RONA_LATE_TRIGGER"); !late.isEmpty()) {
        const int column = late.toInt() - 1;
        QTimer::singleShot(3000, this, [this, column] {
            if (column >= 0) trigger(0, column);
        });
    }

    // Test hook: open a program output on this screen (RONA_OUTPUT=1 fullscreen,
    // RONA_OUTPUT=window framed).
    if (const QByteArray outputMode = qgetenv("RONA_OUTPUT"); !outputMode.isEmpty()) {
        QTimer::singleShot(1200, this, [this, outputMode] {
            QScreen* target = screen();
            if (!target) target = QGuiApplication::primaryScreen();
            if (OutputWindow* existing = outputForScreen(target)) {
                existing->close();
                return;
            }
            toggleOutputOn(target, preview_ ? preview_->fitMode() : core::FitMode::Fit,
                           outputMode != QByteArray("window"));
        });
    }
    if (qEnvironmentVariableIsSet("RONA_OUTPUTS_UI")) {
        QTimer::singleShot(1200, this, [this] { showOutputsDialog(); });
    }

    // Test hook: open clip inspector sections, for screenshots of the full panel.
    // RONA_SECTIONS_OPEN=1 (or "all") opens everything; a comma list opens those names.
    if (const QByteArray open = qgetenv("RONA_SECTIONS_OPEN"); !open.isEmpty()) {
        QStringList names = QString::fromLatin1(open).split(QLatin1Char(','), Qt::SkipEmptyParts);
        if (names.contains(QStringLiteral("1")) || names.contains(QStringLiteral("all")))
            names = QStringList{QStringLiteral("Source"), QStringLiteral("Video"),
                                QStringLiteral("Audio"), QStringLiteral("Transport"),
                                QStringLiteral("Transform"), QStringLiteral("Virtual Input")};
        for (const QString& name : names) inspectorSectionOpen_[name.toStdString()] = true;
    }
    // Test hook: show the Composition tab and/or set a canvas size without clicking.
    if (qEnvironmentVariableIsSet("RONA_COMP_TAB")) {
        QTimer::singleShot(800, this, [this] {
            showPanelDock(compositionDock_);
        });
    }
    // Test hook: show the Layer tab (value is the layer index to select first).
    if (const QByteArray layerTab = qgetenv("RONA_LAYER_TAB"); !layerTab.isEmpty()) {
        QTimer::singleShot(900, this, [this, layerTab] {
            selectLayer(layerTab.toInt());
            showPanelDock(layerDock_);
        });
    }
    if (const QByteArray canvas = qgetenv("RONA_CANVAS"); !canvas.isEmpty()) {
        const QList<QByteArray> parts = canvas.split('x');
        if (parts.size() == 2) {
            const int width = parts[0].toInt();
            const int height = parts[1].toInt();
            if (width > 0 && height > 0) {
                QTimer::singleShot(900, this, [this, width, height] {
                    setCanvasSize(width, height);
                });
            }
        }
    }

    // Rebuild/attach proxies for media clips from the loaded project.
    std::vector<std::pair<uint64_t, std::string>> media;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const auto& layer : comp_.layers) {
            for (const auto& slot : layer.clips) {
                if (!slot) continue;
                const std::string id = slot->source.value("id", std::string());
                const std::string type = slot->source.value("type", std::string());
                if (id != "ffmpeg_source" && id != "vlc_source" && type != "video")
                    continue;
                std::string file;
                if (slot->source.contains("settings") &&
                    slot->source["settings"].is_object())
                    file = stringSetting(slot->source["settings"], "local_file");
                if (file.empty()) file = slot->source.value("path", std::string());
                if (!file.empty()) media.emplace_back(slot->id, file);
            }
        }
    }
    for (const auto& [id, file] : media) ensureProxyForClip(id, file);
}

void MainWindow::saveProject(bool saveAs) {
    QString path = QString::fromStdString(projectPath_);
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Save project"), QStringLiteral("Untitled.rona"),
             QStringLiteral("Rona project (*.rona)"));
        if (path.isEmpty()) return;
        if (!path.endsWith(QStringLiteral(".rona"), Qt::CaseInsensitive))
            path += QStringLiteral(".rona");
    }

    core::Composition snapshot;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        syncCurrentDeckSnapshotLocked();
        syncConvertedClipGraphsLocked();
        for (size_t l = 0; l < comp_.layers.size(); ++l) {
            core::Layer& lay = comp_.layers[l];
            if (lay.instrument.kind == "vst" && !lay.instrument.plugin_path.empty()) {
                if (auto plug = render::AudioEngine::instance().acquireUiVstPlugin(
                        "layer_inst_" + std::to_string(l), lay.instrument.plugin_path,
                        lay.instrument.state_b64)) {
                    const std::string saved = plug->saveStateBase64();
                    if (!saved.empty()) lay.instrument.state_b64 = saved;
                }
            }
            for (size_t f = 0; f < lay.audio_effects.size(); ++f) {
                auto& fx = lay.audio_effects[f];
                if (fx.kind == "vst" && !fx.plugin_path.empty()) {
                    if (auto plug = render::AudioEngine::instance().acquireUiVstPlugin(
                            "layer_fx_" + std::to_string(l) + "_" + std::to_string(f),
                            fx.plugin_path, fx.state_b64)) {
                        const std::string saved = plug->saveStateBase64();
                        if (!saved.empty()) fx.state_b64 = saved;
                    }
                }
            }
        }
        for (size_t f = 0; f < comp_.audio_effects.size(); ++f) {
            auto& fx = comp_.audio_effects[f];
            if (fx.kind == "vst" && !fx.plugin_path.empty()) {
                if (auto plug = render::AudioEngine::instance().acquireUiVstPlugin(
                        "comp_fx_" + std::to_string(f), fx.plugin_path, fx.state_b64)) {
                    const std::string saved = plug->saveStateBase64();
                    if (!saved.empty()) fx.state_b64 = saved;
                }
            }
        }
        // Browser SVG edits only touch the live SVG file; fold them into the graph before
        // the project snapshot is written so the saved project is self-contained.
        auto syncClipGraphSvg = [](core::Clip& clip) {
            auto settingsIt = clip.source.find("settings");
            if (settingsIt == clip.source.end() || !settingsIt->is_object()) return;
            auto graphIt = settingsIt->find("graph");
            if (graphIt != settingsIt->end()) core::syncSvgDocumentsFromFiles(*graphIt);
        };
        for (core::Layer& lay : comp_.layers)
            for (auto& slot : lay.clips)
                if (slot) syncClipGraphSvg(*slot);
        for (core::Deck& deck : comp_.decks)
            for (auto& column : deck.clips)
                for (auto& slot : column)
                    if (slot) syncClipGraphSvg(*slot);
        snapshot = comp_;
    }

    core::ThumbnailMap thumbnails;
    for (const auto& [clipId, png] : thumbPng_) {
        if (png.isEmpty()) continue;
        const auto* bytes = reinterpret_cast<const uint8_t*>(png.constData());
        thumbnails[clipId] = std::vector<uint8_t>(bytes, bytes + png.size());
    }
    const auto result = core::saveProject(path.toStdString(), snapshot,
                                          thumbnails.empty() ? nullptr : &thumbnails);
    if (!result.ok) {
        setStatusNotice(QStringLiteral("Save failed: %1")
                            .arg(QString::fromStdString(result.error)),
                        6.0);
        return;
    }

    projectPath_ = path.toStdString();
    setWindowTitle(QStringLiteral("Rona â€” %1").arg(QFileInfo(path).fileName()));
    setStatusNotice(QStringLiteral("Saved %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::openPreferences() {
    PreferencesDialog dialog(this, [this](const QString& themeId) { applyAppTheme(themeId); });
    dialog.exec();
}

void MainWindow::applyAppTheme(const QString& themeId) {
    ui::setTheme(themeId);
    const QString resolvedId = ui::currentThemeId();
    Preferences::instance().theme = resolvedId.toStdString();
    Preferences::instance().save();

    if (auto* themeMenu = findChild<QMenu*>(QStringLiteral("ronaThemeMenu"))) {
        for (QAction* act : themeMenu->actions()) {
            if (!act) continue;
            const QSignalBlocker blocker(act);
            act->setChecked(act->data().toString().compare(resolvedId, Qt::CaseInsensitive) == 0);
        }
    }

    const QString accentHex = ui::token("accent").name();
    ui::applyStoredStyle(this, QStringLiteral(
        "QTabBar{background:%1;}"
        "QTabBar::tab{background:%1;color:#A8A8A8;padding:5px 10px;border:none;"
        "border-right:1px solid %2;font-size:%3px;font-weight:600;min-height:16px;"
        "min-width:96px;}"
        "QTabBar::tab:selected{background:%4;color:#E8E8E8;}"
        "QTabBar::tab:hover{background:#202020;color:#D8D8D8;}")
                      .arg(QLatin1String(resolume::kPanelHeader))
                      .arg(QLatin1String(resolume::kBorder))
                      .arg(resolume::kFontHeader)
                      .arg(QLatin1String(resolume::kPanelHeaderSelected)));

    if (auto* brand = findChild<QLabel*>(QStringLiteral("ronaBrandLabel"))) {
        ui::applyStoredStyle(brand, QStringLiteral("color:%1;padding:0 4px;").arg(accentHex));
    }
    if (auto* deck1 = findChild<QPushButton*>(QStringLiteral("ronaDeck1Button"))) {
        ui::applyStoredStyle(deck1, 
            QStringLiteral("QPushButton{background:#1A1A1C;border:1px solid %1;color:%1;"
                           "border-radius:4px;padding:3px 12px;}")
                .arg(accentHex));
    }
    for (QDockWidget* dock :
         {mixerDock_, previewDock_, programDock_, compositionDock_, layerDock_, clipDock_,
          sourcesDock_, effectsDock_, filesDock_, groupDock_}) {
        if (dock) {
            styleDockTitle(dock);
            dock->setProperty("ronaTitleStyled", true);
        }
    }
    const QString secHeadCss =
        QStringLiteral("QWidget#ronaSectionHead{background:%1;border-bottom:1px solid %2;}")
            .arg(QLatin1String(resolume::kSection))
            .arg(QLatin1String(resolume::kSectionBorder));
    for (QWidget* head : findChildren<QWidget*>(QStringLiteral("ronaSectionHead"))) {
        if (head) ui::applyStoredStyle(head, secHeadCss);
    }
    const QString secBtnCss =
        QStringLiteral("QToolButton{border:none;background:transparent;"
                       "color:%1;font-size:%2px;font-weight:600;padding:0 4px;text-align:left;}"
                       "QToolButton:hover{color:#FFFFFF;}")
            .arg(QLatin1String(resolume::kSectionText))
            .arg(resolume::kFontSmall);
    for (QToolButton* btn : findChildren<QToolButton*>(QStringLiteral("ronaSectionButton"))) {
        if (btn) ui::applyStoredStyle(btn, secBtnCss);
    }

    lastBeatDot_ = -1;
    rebuildDeckBar();
    refreshDashboardPanel();
    rebuildInspector();
    refreshLayerPanel();
    refreshBusPanel();
    refreshGrid();
    update();
    for (QWidget* w : findChildren<QWidget*>()) {
        if (w) w->update();
    }
    setStatusNotice(QStringLiteral("Theme: %1").arg(ui::currentThemeName()), 2.5);
}

void MainWindow::closeNodeEditor() {
    if (nodeEditor_) {
        nodeEditor_->close();
        nodeEditor_ = nullptr;
    }
    nodeEditorClipId_ = 0;
}

void MainWindow::openClipEditor(int layer, int column) {
    std::string sourceId;
    std::string sourceType;
    std::string mediaPath;
    bool hasMidiClipNotes = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        const core::Clip& clip = *clips[column];
        sourceId = clip.source.value("id", std::string());
        sourceType = clip.source.value("type", std::string());
        hasMidiClipNotes = !clip.midi_clip.notes.empty();
        mediaPath = clipMediaFile(clip);
    }
    if (sourceType == "midi_clip" || sourceId == "rona_midi_clip" || hasMidiClipNotes) {
        selectCell(layer, column);
        showPanelDock(midiClipDock_);
        return;
    }
    if (!mediaPath.empty() && isMediaFile(QString::fromStdString(mediaPath))) {
        selectCell(layer, column);
        showPanelDock(audioClipDock_);
        refreshAudioClipPanel();
        return;
    }
    if (sourceId == "rona_nodes") {
        openNodeEditor(layer, column);
        return;
    }
    if (sourceId == "browser_source") {
        openHtmlSettings(layer, column);
        return;
    }
    // No dedicated editor for this kind: bring its clip inspector forward.
    selectCell(layer, column);
    rebuildInspector();
}

bool MainWindow::convertClipToNode(int layer, int column) {
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return false;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
            return false;
        core::Clip& clip = *clips[column];
        if (clip.clip_graph || !core::clipCanConvertToNode(clip)) return false;
        clip.clip_graph = core::clipGraphFromClip(clip);
        syncClipGraphFromClip(clip);
        if (previewCell_ && mix_.preview.clip && mix_.preview.clip->id == clip.id)
            mix_.preview.clip = clip;
    }
    commitUndo(true);
    refreshGrid();
    rebuildInspector();
    applyPreviewSource();
    setStatusNotice(
        QStringLiteral("Converted to node composition. Right-click the cell -> Edit Nodes."),
        3.0);
    return true;
}

void MainWindow::syncConvertedClipGraphsLocked() {
    for (core::Layer& layer : comp_.layers)
        for (auto& slot : layer.clips)
            if (slot && slot->clip_graph) core::syncClipGraphFromClip(*slot);
    for (core::Deck& deck : comp_.decks)
        for (auto& column : deck.clips)
            for (auto& slot : column)
                if (slot && slot->clip_graph) core::syncClipGraphFromClip(*slot);
}

void MainWindow::openNodeEditor(int layer, int column) {
    core::NodeGraph graph;
    uint64_t clipId = 0;
    int outputWidth = 1280;
    int outputHeight = 720;
    QString outputFormat;
    bool clipGraphMode = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        core::Clip& clip = *clips[column];
        clipId = clip.id;
        if (clip.clip_graph) {
            // Converted clip: edit its ClipGraph through the same Node Editor window.
            clipGraphMode = true;
            syncClipGraphFromClip(clip);
            graph = clip.clip_graph->graph;
        } else if (clip.source.contains("settings") && clip.source["settings"].is_object()) {
            const core::json& settings = clip.source["settings"];
            if (settings.contains("width") && settings["width"].is_number())
                outputWidth = static_cast<int>(std::lround(settings["width"].get<double>()));
            if (settings.contains("height") && settings["height"].is_number())
                outputHeight = static_cast<int>(std::lround(settings["height"].get<double>()));
            if (settings.contains("output_format") && settings["output_format"].is_string())
                outputFormat = QString::fromStdString(
                    settings["output_format"].get<std::string>());
            if (settings.contains("graph")) {
                if (settings["graph"].is_object()) {
                    graph = core::NodeGraph::fromJson(settings["graph"]);
                } else if (settings["graph"].is_string()) {
                    const core::json parsed = core::json::parse(
                        settings["graph"].get<std::string>(), nullptr, false);
                    if (!parsed.is_discarded()) graph = core::NodeGraph::fromJson(parsed);
                }
            }
        }
    }
    if (clipId == 0) return;
    if (graph.nodes.empty()) {
        if (clipGraphMode) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (core::Layer& lay : comp_.layers) {
                for (auto& slot : lay.clips) {
                    if (slot && slot->id == clipId && slot->clip_graph) {
                        syncClipGraphFromClip(*slot);
                        graph = slot->clip_graph->graph;
                    }
                }
            }
        } else {
            graph = core::NodeGraph::createDefault();
        }
    }
    nodeEditorExposed_ = graph.exposed;

    closeNodeEditor();
    auto* editor = new NodeEditorWindow(graph, this);
    editor->setCompositionSize(static_cast<int>(comp_.width), static_cast<int>(comp_.height));
    editor->setOutputConfig(outputWidth, outputHeight, outputFormat);
    editor->setAttribute(Qt::WA_DeleteOnClose);
    nodeEditor_ = editor;
    nodeEditorClipId_ = clipId;
    if (!clipGraphMode) {
        editor->setOnOutputChanged(
            [this, clipId](int width, int height, const QString& format) {
                width = std::clamp(width, 16, 4096);
                height = std::clamp(height, 16, 4096);
                core::json settings = core::json::object();
                bool found = false;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    for (core::Layer& layer : comp_.layers) {
                        for (auto& slot : layer.clips) {
                            if (!slot || slot->id != clipId) continue;
                            settings = slot->source.contains("settings") &&
                                               slot->source["settings"].is_object()
                                           ? slot->source["settings"]
                                           : core::json::object();
                            settings["width"] = width;
                            settings["height"] = height;
                            settings["output_format"] = format.toStdString();
                            settings["bpm"] = comp_.bpm;
                            settings["speed_percent"] =
                                core::clipSpeedPercent(*slot, comp_.bpm);
                            slot->source["settings"] = settings;
                            if (mix_.preview.clip && mix_.preview.clip->id == clipId)
                                mix_.preview.clip = *slot;
                            found = true;
                            break;
                        }
                        if (found) break;
                    }
                }
                if (!found) return;
                render::SourceUpdate update;
                update.clip_id = clipId;
                update.id = "rona_nodes";
                update.settings = std::move(settings);
                render::sendSourceUpdate(mix_, std::move(update));
                setStatusNotice(QStringLiteral("Node visual output: %1 \u00d7 %2 (%3)")
                                    .arg(width)
                                    .arg(height)
                                    .arg(format),
                                2.0);
                refreshGrid();
                applyPreviewSource();
            });
    }
    editor->setOnChanged([this, clipId, clipGraphMode](const core::NodeGraph& changed) {
        if (clipGraphMode) {
            bool found = false;
            bool pushMediaRange = false;
            bool pushSourceUpdate = false;
            std::string sourceUpdateId;
            core::json sourceUpdateSettings = core::json::object();
            core::json mediaSettings = core::json::object();
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                for (core::Layer& layer : comp_.layers) {
                    for (auto& slot : layer.clips) {
                        if (!slot || slot->id != clipId || !slot->clip_graph) continue;
                        const core::json oldSource = slot->source;
                        slot->clip_graph->graph = changed;
                        // Node Editor edits flow into the legacy mirror so the existing
                        // engine/Clip Panel stay in sync; other nodes in the graph are kept.
                        core::syncClipFromClipGraph(*slot);
                        if (previewCell_ && mix_.preview.clip &&
                            mix_.preview.clip->id == clipId)
                            mix_.preview.clip = *slot;
                        if (slot->source != oldSource) {
                            const std::string id =
                                slot->source.value("id", std::string());
                            if (!id.empty()) {
                                pushSourceUpdate = true;
                                sourceUpdateId = id;
                                sourceUpdateSettings =
                                    slot->source.contains("settings") &&
                                            slot->source["settings"].is_object()
                                        ? slot->source["settings"]
                                        : core::json::object();
                                sourceUpdateSettings["bpm"] = comp_.bpm;
                                sourceUpdateSettings["speed_percent"] =
                                    core::clipSpeedPercent(*slot, comp_.bpm);
                            }
                        }
                        if (slot->source.value("id", std::string()) == "rona_media") {
                            pushMediaRange = true;
                            mediaSettings = core::json::object();
                            mediaSettings["clip_id"] =
                                static_cast<long long>(slot->id);
                            mediaSettings["in_point"] =
                                static_cast<double>(slot->in_point);
                            mediaSettings["out_point"] =
                                static_cast<double>(slot->out_point);
                            mediaSettings["play_mode"] =
                                static_cast<int>(slot->play_mode);
                            mediaSettings["speed_percent"] =
                                core::clipSpeedPercent(*slot, comp_.bpm);
                        }
                        found = true;
                        break;
                    }
                    if (found) break;
                }
            }
            if (!found) {
                closeNodeEditor();
                return;
            }
            if (pushSourceUpdate) {
                render::SourceUpdate update;
                update.clip_id = clipId;
                update.id = sourceUpdateId;
                update.settings = std::move(sourceUpdateSettings);
                render::sendSourceUpdate(mix_, std::move(update));
            }
            if (pushMediaRange) {
                render::SourceUpdate update;
                update.clip_id = clipId;
                update.id = "rona_media";
                update.settings = std::move(mediaSettings);
                render::sendSourceUpdate(mix_, std::move(update));
            }
            if (changed.exposed != nodeEditorExposed_) {
                nodeEditorExposed_ = changed.exposed;
                rebuildInspector();
            }
            refreshGrid();
            applyPreviewSource();
            return;
        }
        core::json settings = core::json::object();
        bool found = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (core::Layer& layer : comp_.layers) {
                for (auto& slot : layer.clips) {
                    if (!slot || slot->id != clipId) continue;
                    settings = slot->source.contains("settings") &&
                                       slot->source["settings"].is_object()
                                   ? slot->source["settings"]
                                   : core::json::object();
                    core::json graphJson = changed.toJson();
                    core::syncSvgDocumentsFromFiles(graphJson);
                    settings["graph"] = std::move(graphJson);
                    settings["bpm"] = comp_.bpm;
                    settings["speed_percent"] = core::clipSpeedPercent(*slot, comp_.bpm);
                    slot->source["settings"] = settings;
                    if (previewCell_ && mix_.preview.clip &&
                        mix_.preview.clip->id == clipId)
                        mix_.preview.clip = *slot;
                    found = true;
                    break;
                }
                if (found) break;
            }
        }
        if (!found) {
            closeNodeEditor();
            return;
        }
        render::SourceUpdate update;
        update.clip_id = clipId;
        update.id = "rona_nodes";
        update.settings = std::move(settings);
        render::sendSourceUpdate(mix_, std::move(update));
        if (std::getenv("RONA_NODES_DEBUG"))
            std::fprintf(stderr, "rona-nodes editor change clip=%llu\n",
                         static_cast<unsigned long long>(clipId));
        // The clip panel only lists pinned parameters, so it has to be rebuilt when the
        // pin list changes ? and once more when the editor closes.
        if (changed.exposed != nodeEditorExposed_) {
            nodeEditorExposed_ = changed.exposed;
            rebuildInspector();
        }
        refreshGrid();
        applyPreviewSource();
    });
    connect(editor, &QDialog::finished, this, [this](int) {
        // The whole Node Editor session collapses into one app-level undo snapshot.
        nodeEditor_ = nullptr;
        QTimer::singleShot(0, this, [this] { commitUndo(true); });
        rebuildInspector();
    });
    editor->show();
}

void MainWindow::openHtmlSettings(int layer, int column) {
    core::Clip clip;
    core::json settings;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clip = *clips[column];
        settings = (clip.source.contains("settings") && clip.source["settings"].is_object())
                       ? clip.source["settings"]
                       : core::json::object();
    }

    // Only the source's own settings are touched here; the clip model is written through
    // `change`, which also refreshes the preview monitor if this clip is cued there.
    /// One update for one or more keys: a browser source reloads its page when `url` or
    /// `css` changes, so writing two keys in two updates would load it twice.
    auto applyValues = [this, layer, column](const core::json& values) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        core::Clip& target = *clips[column];
        if (!target.source.contains("settings") || !target.source["settings"].is_object())
            target.source["settings"] = core::json::object();
        if (values.is_object())
            for (const auto& [key, value] : values.items())
                target.source["settings"][key] = value;
        render::SourceUpdate update;
        update.clip_id = target.id;
        update.id = target.source.value("id", std::string());
        update.settings = target.source["settings"];
        render::sendSourceUpdate(mix_, std::move(update));
    };
    auto apply = [applyValues](const std::string& key, const core::json& value) {
        applyValues(core::json{{key, value}});
    };
    auto change = [this, layer, column](const std::function<void(core::Clip&)>& edit) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        edit(*clips[column]);
        if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
            previewCell_->second == static_cast<size_t>(column))
            mix_.preview.clip = *clips[column];
    };

    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Website Settings"));
    dialog->resize(430, 680);
    auto* outer = new QVBoxLayout(dialog);
    outer->setContentsMargins(0, 0, 0, 8);
    auto* tabs = new QTabWidget(dialog);
    ui::applyStoredStyle(tabs, QStringLiteral(
        "QTabBar::tab{background:#17191C;color:#9AA0A6;padding:6px 14px;"
        "border:1px solid #2A2E32;border-bottom:none;}"
        "QTabBar::tab:selected{background:#1E2B25;color:#E8FFF8;}"));
    outer->addWidget(tabs, 1);
    auto* scroll = new QScrollArea(dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* host = new QWidget(scroll);
    auto* body = new QVBoxLayout(host);
    body->setContentsMargins(12, 12, 12, 12);
    body->setSpacing(8);
    scroll->setWidget(host);
    tabs->addTab(scroll, QStringLiteral("URL / File"));

    auto group = [host, body](const QString& title) {
        auto* label = new QLabel(title, host);
        ui::applyStoredStyle(label, 
            QStringLiteral("color:#80FFD2;font-weight:600;font-size:10px;padding-top:10px;"));
        body->addWidget(label);
    };
    auto row = [host, body](const QString& label, QWidget* widget) {
        auto* line = new QHBoxLayout();
        auto* text = new QLabel(label, host);
        text->setFixedWidth(76);
        ui::applyStoredStyle(text, QStringLiteral("color:#8E8E93;font-size:10px;"));
        line->addWidget(text);
        line->addWidget(widget, 1);
        body->addLayout(line);
    };
    auto note = [host, body](const QString& text) {
        auto* label = new QLabel(text, host);
        label->setWordWrap(true);
        ui::applyStoredStyle(label, QStringLiteral("color:#6E6E73;font-size:10px;"));
        body->addWidget(label);
    };
    auto check = [host, body, apply, settings](const QString& label, const std::string& key,
                                               bool fallback) {
        auto* box = new QCheckBox(label, host);
        box->setChecked(settings.value(key, fallback));
        QObject::connect(box, &QCheckBox::toggled, host,
                         [apply, key](bool on) { apply(key, on); });
        body->addWidget(box);
    };
    auto number = [host, row, apply, settings](const QString& label, const std::string& key,
                                               int fallback, int min, int max) {
        auto* spin = new QSpinBox(host);
        spin->setRange(min, max);
        spin->setValue(settings.value(key, fallback));
        QObject::connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), host,
                         [apply, key](int value) { apply(key, value); });
        row(label, spin);
    };

    group(QStringLiteral("Halaman"));
    const std::string savedLocation = settings.value("url", std::string());
    QString pageLocation = QString::fromStdString(savedLocation);
    if (settings.value("local_file", false) && pageLocation.startsWith(QStringLiteral("file:")))
        pageLocation = QDir::toNativeSeparators(QUrl(pageLocation).toLocalFile());
    auto* url = new QLineEdit(pageLocation, host);
    QObject::connect(url, &QLineEdit::editingFinished, host,
                         [applyValues, url, savedLocation] {
        const QString text = url->text().trimmed();
        if (text.isEmpty()) return;
        const bool remote = text.contains(QStringLiteral("://")) &&
                            !text.startsWith(QStringLiteral("file:"));
        const std::string target =
            (remote || text.startsWith(QStringLiteral("file:")))
                ? text.toStdString()
                : QUrl::fromLocalFile(QDir::fromNativeSeparators(text)).toString().toStdString();
        // One update, and only when the page really changes: a browser source reloads on
        // any url edit, so a focus-out must not cost a reload.
        if (target == savedLocation) return;
        // Editing the address leaves the inline CodePen page: without this the project would
        // keep serving its stored code and silently ignore the new URL on the next load.
        applyValues(core::json{{"local_file", !remote}, {"url", target}, {"mode", "url"}});
    });
    row(QStringLiteral("URL"), url);

    auto* css = new QPlainTextEdit(QString::fromStdString(settings.value("css", std::string())),
                                   host);
    css->setFixedHeight(64);
    row(QStringLiteral("CSS"), css);
    auto* applyCss = new QPushButton(QStringLiteral("Apply CSS"), host);
    QObject::connect(applyCss, &QPushButton::clicked, host, [apply, css] {
        apply("css", css->toPlainText().toStdString());
    });
    body->addWidget(applyCss);
    note(QStringLiteral("Mengubah CSS atau URL memuat ulang halaman: obs-browser membuat "
                        "ulang browsernya setiap nilai itu berubah."));

    number(QStringLiteral("Width"), "width", 1280, 16, 7680);
    number(QStringLiteral("Height"), "height", 720, 16, 4320);
    number(QStringLiteral("FPS"), "fps", 30, 1, 120);
    check(QStringLiteral("Custom FPS"), "fps_custom", false);
    check(QStringLiteral("Restart when active"), "restart_when_active", true);
    check(QStringLiteral("Shutdown when hidden"), "shutdown_when_not_visible", true);

    group(QStringLiteral("Video"));
    auto* channels = new QHBoxLayout();
    channels->setSpacing(4);
    for (int channel = 0; channel < 4; ++channel) {
        static const char* names[] = {"R", "G", "B", "A"};
        auto* toggle = new QCheckBox(QString::fromLatin1(names[channel]), host);
        toggle->setChecked(clip.channels[channel]);
        QObject::connect(toggle, &QCheckBox::toggled, host,
                         [change, channel](bool on) {
                             change([on, channel](core::Clip& c) { c.channels[channel] = on; });
                         });
        channels->addWidget(toggle);
    }
    channels->addStretch();
    body->addLayout(channels);

    auto boxNumber = [host, row, change](const QString& label, int value, int max,
                                         void (*setter)(core::Clip&, int)) {
        auto* spin = new QSpinBox(host);
        spin->setRange(0, max);
        spin->setSpecialValueText(QStringLiteral("Auto"));
        spin->setToolTip(QStringLiteral("Scene-item size on the output; Auto fits the frame"));
        spin->setValue(value);
        QObject::connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), host,
                         [change, setter](int v) { change([setter, v](core::Clip& c) { setter(c, v); }); });
        row(label, spin);
    };
    boxNumber(QStringLiteral("Box W"), clip.width, 7680,
              [](core::Clip& c, int v) { c.width = v; });
    boxNumber(QStringLiteral("Box H"), clip.height, 4320,
              [](core::Clip& c, int v) { c.height = v; });

    // --- CodePen-style inline page (HTML / CSS / JS) ------------------------
    core::json code = settings.contains("code") && settings["code"].is_object()
                          ? settings["code"]
                          : core::json::object();
    std::string codeToken = settings.value("code_token", std::string());
    if (codeToken.empty())
        codeToken = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    const uint64_t codeClipId = clip.id;

    auto* codePage = new QWidget(dialog);
    auto* codeLayout = new QVBoxLayout(codePage);
    codeLayout->setContentsMargins(8, 8, 8, 8);
    codeLayout->setSpacing(6);

    auto* codeBar = new QHBoxLayout();
    codeBar->setSpacing(6);
    auto* liveBox = new QCheckBox(QStringLiteral("Live"), codePage);
    liveBox->setChecked(true);
    liveBox->setToolTip(QStringLiteral("Apply 450 ms after you stop typing"));
    auto* runButton = new QPushButton(QStringLiteral("Run"), codePage);
    runButton->setToolTip(QStringLiteral("Reload the page now (Ctrl+Enter in an editor)"));
    auto* openButton = new QPushButton(QStringLiteral("Open in browser"), codePage);
    auto* resetButton = new QPushButton(QStringLiteral("Reset template"), codePage);
    auto* codeStatus = new QLabel(codePage);
    ui::applyStoredStyle(codeStatus, QStringLiteral("color:#6E6E73;font-size:10px;"));
    codeBar->addWidget(liveBox);
    codeBar->addWidget(runButton);
    codeBar->addWidget(openButton);
    codeBar->addWidget(resetButton);
    codeBar->addStretch(1);
    codeBar->addWidget(codeStatus);
    codeLayout->addLayout(codeBar);

    auto* editorSplit = new QSplitter(Qt::Horizontal, codePage);
    editorSplit->setChildrenCollapsible(false);
    auto* htmlEditor = new CodeEditor(CodeLanguage::Html, editorSplit);
    auto* cssEditor = new CodeEditor(CodeLanguage::Css, editorSplit);
    auto* jsEditor = new CodeEditor(CodeLanguage::Js, editorSplit);
    htmlEditor->setPlainText(QString::fromStdString(
        code.value("html", codeTemplateHtml().toStdString())));
    cssEditor->setPlainText(QString::fromStdString(
        code.value("css", codeTemplateCss().toStdString())));
    jsEditor->setPlainText(QString::fromStdString(
        code.value("js", codeTemplateJs().toStdString())));
    editorSplit->addWidget(htmlEditor);
    editorSplit->addWidget(cssEditor);
    editorSplit->addWidget(jsEditor);
    editorSplit->setSizes({400, 400, 400});
    codeLayout->addWidget(editorSplit, 1);

    auto* consoleBar = new QHBoxLayout();
    auto* consoleTitle = new QLabel(QStringLiteral("Console"), codePage);
    ui::applyStoredStyle(consoleTitle, QStringLiteral("color:#80FFD2;font-size:10px;font-weight:600;"));
    auto* consoleClear = new QPushButton(QStringLiteral("Clear"), codePage);
    consoleBar->addWidget(consoleTitle);
    consoleBar->addStretch(1);
    consoleBar->addWidget(consoleClear);
    codeLayout->addLayout(consoleBar);
    auto* console = new QPlainTextEdit(codePage);
    console->setReadOnly(true);
    console->setMaximumBlockCount(400);
    console->setMaximumHeight(120);
    QFont consoleFont(QStringLiteral("Consolas"));
    consoleFont.setStyleHint(QFont::Monospace);
    consoleFont.setPixelSize(11);
    console->setFont(consoleFont);
    ui::applyStoredStyle(console, QStringLiteral(
        "QPlainTextEdit{background:#0E1012;color:#B8C0C4;border:1px solid #2A2E32;}")); 
    console->setPlaceholderText(QStringLiteral("console.log / errors from the page"));
    codeLayout->addWidget(console);

    auto lastSignature = std::make_shared<QString>();
    auto codeVersion = std::make_shared<uint64_t>(
        static_cast<uint64_t>(settings.value("code_version", 1)));

    auto applyCode = [this, applyValues, codeClipId, codeToken, htmlEditor, cssEditor,
                      jsEditor, codeStatus, lastSignature, codeVersion](bool force) {
        const QString html = htmlEditor->toPlainText();
        const QString css = cssEditor->toPlainText();
        const QString js = jsEditor->toPlainText();
        const QString signature = html + QChar(0x1f) + css + QChar(0x1f) + js;
        if (!force && *lastSignature == signature) return std::string();
        *lastSignature = signature;
        ++(*codeVersion);
        const std::string url = render::html::serveCode(
            codeClipId, codeToken, html.toStdString(), css.toStdString(), js.toStdString(),
            *codeVersion);
        // Without the local server there is no page to point the source at; keep the old one.
        if (url.empty()) return std::string();
        applyValues(core::json{{"mode", "code"},
                               {"code", core::json{{"html", html.toStdString()},
                                                   {"css", css.toStdString()},
                                                   {"js", js.toStdString()}}},
                               {"code_token", codeToken},
                               {"code_version", *codeVersion},
                               {"url", url},
                               {"local_file", false}});
        if (codeStatus)
            codeStatus->setText(QStringLiteral("%1 KB  \u00b7  v%2")
                                    .arg((html.size() + css.size() + js.size()) / 1024.0, 0,
                                         'f', 1)
                                    .arg(*codeVersion));
        return url;
    };

    auto* debounce = new QTimer(dialog);
    debounce->setSingleShot(true);
    debounce->setInterval(450);
    QObject::connect(debounce, &QTimer::timeout, dialog, [applyCode] { applyCode(false); });
    for (CodeEditor* editor : {htmlEditor, cssEditor, jsEditor}) {
        QObject::connect(editor, &QPlainTextEdit::textChanged, debounce, [debounce, liveBox] {
            if (liveBox->isChecked()) debounce->start();
        });
        QObject::connect(editor, &CodeEditor::runRequested, dialog,
                         [applyCode] { applyCode(true); });
    }
    QObject::connect(runButton, &QPushButton::clicked, dialog,
                     [applyCode] { applyCode(true); });
    QObject::connect(openButton, &QPushButton::clicked, dialog, [this, applyCode] {
        const std::string url = applyCode(true);
        if (!url.empty()) QDesktopServices::openUrl(QUrl(QString::fromStdString(url)));
    });
    QObject::connect(resetButton, &QPushButton::clicked, dialog,
                     [htmlEditor, cssEditor, jsEditor] {
                         htmlEditor->setPlainText(codeTemplateHtml());
                         cssEditor->setPlainText(codeTemplateCss());
                         jsEditor->setPlainText(codeTemplateJs());
                     });

    auto shownLogs = std::make_shared<int>(0);
    auto* poll = new QTimer(dialog);
    poll->setInterval(400);
    QObject::connect(poll, &QTimer::timeout, dialog,
                     [console, codeClipId, shownLogs] {
                         const std::vector<std::string> lines = render::html::logs(codeClipId);
                         if (static_cast<int>(lines.size()) < *shownLogs) *shownLogs = 0;
                         for (size_t i = static_cast<size_t>(*shownLogs); i < lines.size(); ++i)
                             console->appendPlainText(QString::fromStdString(lines[i]));
                         if (static_cast<int>(lines.size()) > *shownLogs) {
                             *shownLogs = static_cast<int>(lines.size());
                             console->verticalScrollBar()->setValue(
                                 console->verticalScrollBar()->maximum());
                         }
                     });
    poll->start();
    QObject::connect(consoleClear, &QPushButton::clicked, dialog,
                     [console, codeClipId, shownLogs] {
                         console->clear();
                         render::html::clearLogs(codeClipId);
                         *shownLogs = 0;
                     });

    tabs->insertTab(0, codePage, QStringLiteral("Code"));
    const bool codeMode = settings.value("mode", std::string("url")) == "code";
    tabs->setCurrentIndex(codeMode ? 0 : 1);
    dialog->resize(1120, 720);

    auto* close = new QPushButton(QStringLiteral("Close"), dialog);
    QObject::connect(close, &QPushButton::clicked, dialog, &QDialog::close);
    outer->addWidget(close, 0, Qt::AlignRight);
    dialog->show();
}

MainWindow::UndoState MainWindow::captureUndoState() {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    UndoState state;
    state.comp = comp_;
    state.layers = mix_.layers;
    state.lastCell = lastCell_;
    state.selectedLayer = selectedLayer_;
    state.selectedColumn = selectedColumn_;
    return state;
}

bool MainWindow::sameStructure(const core::Composition& a, const core::Composition& b) {
    if (a.layers.size() != b.layers.size() || a.columns.size() != b.columns.size())
        return false;
    for (size_t i = 0; i < a.layers.size(); ++i) {
        const auto& clipsA = a.layers[i].clips;
        const auto& clipsB = b.layers[i].clips;
        if (clipsA.size() != clipsB.size()) return false;
        for (size_t c = 0; c < clipsA.size(); ++c) {
            if (static_cast<bool>(clipsA[c]) != static_cast<bool>(clipsB[c])) return false;
            if (clipsA[c] && clipsB[c] && clipsA[c]->id != clipsB[c]->id) return false;
        }
    }
    return true;
}

void MainWindow::resetUndoHistory() {
    undoStack_.clear();
    undoLabels_.clear();
    redoStack_.clear();
    redoLabels_.clear();
    undoBaseline_ = captureUndoState();
    undoBaselineValid_ = true;
    updateUndoActions();
}

void MainWindow::commitUndo(bool force, bool pollOnly) {
    if (applyingUndo_) return;
    // The Node Editor keeps its own local history. App-level undo must not snapshot
    // every click inside it: the entire editing session becomes one snapshot when the
    // editor closes (the finished handler forces that commit).
    if (nodeEditor_ && !force) return;
    // While a drag is in progress, wait for the release: one gesture must be one undo step.
    if (QGuiApplication::mouseButtons() &
        (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton))
        return;
    // Fast idle gate on the 500 ms background poll timer: if no keyboard/mouse/wheel/drop
    // event occurred since the last check, skip locking `mix_.mutex` and deep-comparing
    // megabytes of `comp_` JSON / MIDI / VST chunk data completely.
    if (pollOnly && !force && undoBaselineValid_ && lastUndoPollEpoch_ == uiActivityEpoch_) {
        return;
    }
    lastUndoPollEpoch_ = uiActivityEpoch_;
    // Cheap idle check first: a full snapshot copies every clip (and its JSON). Most timer
    // ticks happen while nothing is being edited, so do not allocate in that case.
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (undoBaselineValid_ && comp_ == undoBaseline_.comp) return;
    }
    UndoState current = captureUndoState();
    if (!undoBaselineValid_) {
        undoBaseline_ = current;
        undoBaselineValid_ = true;
        return;
    }
    if (current.comp == undoBaseline_.comp) return;

    const bool structural = !sameStructure(undoBaseline_.comp, current.comp);
    UndoState entry = undoBaseline_;
    if (!structural) {
        // A property edit does not rewind playback: keep the current transport mapping.
        entry.layers = current.layers;
        entry.lastCell = current.lastCell;
        entry.selectedLayer = current.selectedLayer;
        entry.selectedColumn = current.selectedColumn;
    }
    undoStack_.push_back(std::move(entry));
    undoLabels_.push_back(structural ? QStringLiteral("Layout")
                                     : QStringLiteral("Properties"));
    while (undoStack_.size() > 40) {
        undoStack_.pop_front();
        undoLabels_.pop_front();
    }
    redoStack_.clear();
    redoLabels_.clear();
    undoBaseline_ = current;
    updateUndoActions();
}

void MainWindow::restoreUndoState(const UndoState& state) {
    std::vector<render::SourceUpdate> nodeUpdates;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_ = state.comp;
        if (state.layers.size() == comp_.layers.size())
            mix_.layers = state.layers;
        else
            mix_.layers.assign(comp_.layers.size(), render::LayerRuntime{});
        // Restoring a snapshot swaps the clip JSON back; node graphs are a source setting,
        // so the live source must be told or it keeps rendering the undone graph.
        for (const core::Layer& layer : comp_.layers) {
            for (const auto& slot : layer.clips) {
                if (!slot) continue;
                if (slot->source.value("id", std::string()) != "rona_nodes") continue;
                render::SourceUpdate update;
                update.clip_id = slot->id;
                update.id = "rona_nodes";
                update.settings = slot->source.contains("settings") &&
                                          slot->source["settings"].is_object()
                                      ? slot->source["settings"]
                                      : core::json::object();
                update.settings["bpm"] = comp_.bpm;
                update.settings["speed_percent"] = core::clipSpeedPercent(*slot, comp_.bpm);
                nodeUpdates.push_back(std::move(update));
            }
        }
        selectedLayer_ = state.selectedLayer;
        selectedColumn_ = state.selectedColumn;
        lastCell_ = state.lastCell;
        errorColumn_.assign(comp_.layers.size(), std::nullopt);
        mix_.preview.clip.reset();
        mix_.preview.generation++;
        previewCell_.reset();
        if (lastCell_) {
            const int layer = lastCell_->first;
            const int column = lastCell_->second;
            if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                auto& clips = comp_.layers[layer].clips;
                if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column]) {
                    mix_.preview.clip = *clips[column];
                    previewCell_ = lastCell_;
                }
            }
        }
    }
    for (render::SourceUpdate& update : nodeUpdates)
        render::sendSourceUpdate(mix_, std::move(update));
    // The toolbar faders are authoritative (the tick writes comp_.master from the slider).
    // Pull them back to the restored value so an undo of a master/crossfader move sticks.
    if (masterSlider_) {
        const int percent =
            std::clamp(static_cast<int>(std::lround(comp_.master * 100.0f)), 0, 100);
        const QSignalBlocker block(masterSlider_);
        masterSlider_->setValue(percent);
        lastMasterPct_ = percent;
        if (masterPct_) masterPct_->setText(QStringLiteral("%1%").arg(percent));
    }
    if (crossfader_) {
        const int position =
            std::clamp(static_cast<int>(std::lround(comp_.crossfader.position * 100.0f)), 0,
                       100);
        const QSignalBlocker block(crossfader_);
        crossfader_->setValue(position);
    }
    clock_.set_bpm(comp_.bpm);
    if (bpmBox_) {
        const QSignalBlocker block(bpmBox_);
        bpmBox_->setValue(comp_.bpm);
    }
    if (quantiseBox_) {
        const QSignalBlocker block(quantiseBox_);
        quantiseBox_->setCurrentIndex(static_cast<int>(comp_.launch_quantise));
    }
    // Undo usually restores the same grid shape; recreating every strip and cell there is
    // both slow and a chance to lose focus. Only rebuild the widgets when the shape changed.
    const size_t layers = comp_.layers.size();
    const size_t columns = comp_.columns.size();
    const bool sameShape = gridHost_ && strips_.size() == layers &&
                           headers_.size() == columns &&
                           cells_.size() == layers * columns;
    rebuildDeckBar();
    refreshDashboardPanel();
    if (!sameShape) rebuildGrid();
    refreshGrid();
    rebuildInspector();
    syncCanvasSize();
    if (!liveMode_) render::takeProgram(mix_);
    applyPreviewSource();
    // Playback state jumped: drop per-id sync/rate observations so old bias or a speed
    // change prediction cannot leak into the restored clip.
    videoSync_.clear();
    speedChangedAt_.clear();
    speedBefore_.clear();
    bpmRateTokens_.clear();
    audioSceneHashValid_ = false;
}

void MainWindow::undo() {
    if (applyingUndo_) return;
    closeNodeEditor();
    UndoState current = captureUndoState();
    while (!undoStack_.empty()) {
        UndoState previous = std::move(undoStack_.back());
        undoStack_.pop_back();
        const QString label = undoLabels_.back();
        undoLabels_.pop_back();
        if (previous.comp == current.comp) continue; // nothing to revert (no-op entry)
        redoStack_.push_back(std::move(current));
        redoLabels_.push_back(label);
        undoBaseline_ = previous;
        undoBaselineValid_ = true;
        applyingUndo_ = true;
        restoreUndoState(previous);
        applyingUndo_ = false;
        setStatusNotice(QStringLiteral("Undo: %1").arg(label), 1.5);
        updateUndoActions();
        return;
    }
    updateUndoActions();
}

void MainWindow::redo() {
    if (applyingUndo_) return;
    closeNodeEditor();
    UndoState current = captureUndoState();
    while (!redoStack_.empty()) {
        UndoState next = std::move(redoStack_.back());
        redoStack_.pop_back();
        const QString label = redoLabels_.back();
        redoLabels_.pop_back();
        if (next.comp == current.comp) continue;
        undoStack_.push_back(std::move(current));
        undoLabels_.push_back(label);
        undoBaseline_ = next;
        undoBaselineValid_ = true;
        applyingUndo_ = true;
        restoreUndoState(next);
        applyingUndo_ = false;
        setStatusNotice(QStringLiteral("Redo: %1").arg(label), 1.5);
        updateUndoActions();
        return;
    }
    updateUndoActions();
}

void MainWindow::absorbUndoMetadata(uint64_t clipId, double mediaSecs) {
    if (!undoBaselineValid_ || clipId == 0) return;
    for (core::Layer& layer : undoBaseline_.comp.layers) {
        for (auto& slot : layer.clips) {
            if (!slot || slot->id != clipId) continue;
            const auto current = slot->media_secs;
            if (!current || std::fabs(*current - mediaSecs) > 0.001) slot->media_secs = mediaSecs;
            return;
        }
    }
}

void MainWindow::forgetClipState(uint64_t clipId) {
    if (clipId == 0) return;
    // A removed clip must not keep its native audio running while the source is cached.
    render::queueSilenceClip(clipId);
    if (clipId == nodeEditorClipId_) closeNodeEditor();
    thumbs_.erase(clipId);
    thumbPng_.erase(clipId);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.knownThumbs.erase(clipId);
    }
    nativeMutedIds_.erase(clipId);
    nativePan_.erase(clipId);
    videoSync_.erase(clipId);
    endedHandled_.erase(clipId);
    speedChangedAt_.erase(clipId);
    speedBefore_.erase(clipId);
    bpmRateTokens_.erase(clipId);
    virtualInputs_.erase(clipId);
    transportRuntime_.erase(clipId);
    transportRuntime_.erase(clipId | 0x8000000000000000ull);
    if (scrubClipId_ == clipId) {
        scrubClipId_ = 0;
        uiScrubActive_ = false;
    }
}

void MainWindow::updateUndoActions() {    if (undoAction_) {
        undoAction_->setEnabled(!undoStack_.empty());
        undoAction_->setText(undoStack_.empty()
                                 ? QStringLiteral("Undo")
                                 : QStringLiteral("Undo %1").arg(undoLabels_.back()));
    }
    if (redoAction_) {
        redoAction_->setEnabled(!redoStack_.empty());
        redoAction_->setText(redoStack_.empty()
                                 ? QStringLiteral("Redo")
                                 : QStringLiteral("Redo %1").arg(redoLabels_.back()));
    }
    if (headerUndoButton_) {
        headerUndoButton_->setEnabled(!undoStack_.empty());
        headerUndoButton_->setToolTip(undoAction_ ? undoAction_->text() : QStringLiteral("Undo"));
    }
    if (headerRedoButton_) {
        headerRedoButton_->setEnabled(!redoStack_.empty());
        headerRedoButton_->setToolTip(redoAction_ ? redoAction_->text() : QStringLiteral("Redo"));
    }
}

void MainWindow::refreshBusPanel() {
    if (!busList_) return;
    std::vector<core::AudioBus> buses;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        buses = comp_.audio_buses;
    }

    const int previous = busList_->currentRow();
    {
        const QSignalBlocker blockList(busList_);
        busList_->clear();
        for (const core::AudioBus& bus : buses) {
            QString text = QString::fromStdString(bus.name);
            if (bus.mute) text += QStringLiteral(" (muted)");
            busList_->addItem(text);
        }
        if (!buses.empty()) {
            const int row = std::clamp(previous < 0 ? 0 : previous, 0,
                                       static_cast<int>(buses.size()) - 1);
            busList_->setCurrentRow(row);
        }
    }

    const int row = busList_->currentRow();
    const bool have = row >= 0 && row < static_cast<int>(buses.size());
    busNameEdit_->setEnabled(have);
    busVolumeSlider_->setEnabled(have);
    busPanSlider_->setEnabled(have);
    busMuteCheck_->setEnabled(have);
    if (busRemoveButton_) busRemoveButton_->setEnabled(have);

    const QSignalBlocker blockName(busNameEdit_);
    const QSignalBlocker blockVolume(busVolumeSlider_);
    const QSignalBlocker blockPan(busPanSlider_);
    const QSignalBlocker blockMute(busMuteCheck_);
    if (!have) {
        busNameEdit_->clear();
        busVolumeSlider_->setValue(100);
        busPanSlider_->setValue(0);
        busMuteCheck_->setChecked(false);
        if (busPanLabel_) busPanLabel_->setText(QStringLiteral("C"));
        return;
    }

    const core::AudioBus& bus = buses[row];
    busNameEdit_->setText(QString::fromStdString(bus.name));
    busVolumeSlider_->setValue(
        std::clamp(static_cast<int>(std::lround(bus.volume * 100.0f)), 0, 100));
    const int pan = std::clamp(static_cast<int>(std::lround(bus.pan * 100.0f)), -100, 100);
    busPanSlider_->setValue(pan);
    if (busPanLabel_)
        busPanLabel_->setText(pan == 0 ? QStringLiteral("C")
                                       : QStringLiteral("%1%2")
                                             .arg(pan < 0 ? QStringLiteral("L")
                                                          : QStringLiteral("R"))
                                             .arg(std::abs(pan)));
    busMuteCheck_->setChecked(bus.mute);
}

void MainWindow::applyResolumeUiSettings(bool restartLink) {
    if (!resolumeLink_) return;
    ResolumePreferences prefs;
    if (resolumeHostEdit_) prefs.host = resolumeHostEdit_->text().trimmed().toStdString();
    if (prefs.host.empty()) prefs.host = "127.0.0.1";
    if (resolumeOscPortSpin_) prefs.oscPort = std::clamp(resolumeOscPortSpin_->value(), 1, 65535);
    if (resolumeWebPortSpin_) prefs.webPort = std::clamp(resolumeWebPortSpin_->value(), 1, 65535);
    if (resolumeLayersSpin_) prefs.fallbackLayers = std::clamp(resolumeLayersSpin_->value(), 1, 512);
    if (resolumeColumnsSpin_)
        prefs.fallbackColumns = std::clamp(resolumeColumnsSpin_->value(), 1, 1024);
    if (resolumeTriggersCheck_) prefs.linkTriggers = resolumeTriggersCheck_->isChecked();
    if (resolumeBpmCheck_) prefs.linkBpm = resolumeBpmCheck_->isChecked();
    if (resolumeClearCheck_) prefs.clearUnused = resolumeClearCheck_->isChecked();
    if (resolumeTakeoverCheck_) prefs.takeOverOnConnect = resolumeTakeoverCheck_->isChecked();
    if (resolumeEnableCheck_) prefs.enabled = resolumeEnableCheck_->isChecked();
    Preferences::instance().resolume = prefs;
    Preferences::instance().save();

    platform::ResolumeLinkConfig config;
    config.host = QString::fromStdString(prefs.host);
    config.oscPort = prefs.oscPort;
    config.webPort = prefs.webPort;
    config.fallbackLayers = prefs.fallbackLayers;
    config.fallbackColumns = prefs.fallbackColumns;
    config.linkTriggers = prefs.linkTriggers;
    config.linkBpm = prefs.linkBpm;
    config.clearUnused = prefs.clearUnused;
    config.takeOverOnConnect = prefs.takeOverOnConnect;
    resolumeLink_->setConfig(config);
    resolumeLink_->setEnabled(prefs.enabled);
    (void)restartLink;
    if (resolumeLink_->enabled()) syncResolumeLink(true);
    refreshResolumeUi();
}

void MainWindow::saveResolumePreferences() {
    applyResolumeUiSettings(false);
}

void MainWindow::syncResolumeLink(bool force) {
    if (!resolumeLink_ || !resolumeLink_->enabled()) return;
    platform::ResolumeLinkState state;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        state.layerCount = static_cast<int>(comp_.layers.size());
        state.columnCount = static_cast<int>(comp_.columns.size());
        state.bpm = static_cast<float>(clock_.bpm());
        const size_t count = mix_.layers.size();
        state.activeColumn.assign(count, -1);
        state.generation.assign(count, 0);
        for (size_t l = 0; l < count; ++l) {
            const render::LayerRuntime& rt = mix_.layers[l];
            if (!rt.active) continue;
            if (!render::activeClipFor(comp_, rt, l)) continue;
            const size_t col = *rt.active;
            state.activeColumn[l] = static_cast<int>(col);
            state.generation[l] = rt.generation;
            if (col + 1 > static_cast<size_t>(state.columnCount))
                state.columnCount = static_cast<int>(col + 1);
        }
    }
    (void)force;
    resolumeLink_->applyState(state);
}

void MainWindow::refreshResolumeUi() {
    if (!resolumeStatusLabel_ || !resolumeLink_) return;
    QString text;
    if (!resolumeLink_->enabled()) {
        text = QStringLiteral("Resolume Link: Off");
    } else {
        text = QStringLiteral("Resolume Link: %1").arg(resolumeLink_->statusText());
        if (resolumeTriggersCheck_ && !resolumeTriggersCheck_->isChecked())
            text += QStringLiteral(" Â· triggers off");
        if (resolumeBpmCheck_ && !resolumeBpmCheck_->isChecked())
            text += QStringLiteral(" Â· BPM off");
    }
    resolumeStatusLabel_->setText(text);
    if (resolumeStatusLabel_->styleSheet() !=
        (resolumeLink_->enabled()
             ? QStringLiteral("color:#80FFD2;font-size:10px;")
             : QStringLiteral("color:#8E8E93;font-size:10px;"))) {
        ui::applyStoredStyle(resolumeStatusLabel_, 
            resolumeLink_->enabled() ? QStringLiteral("color:#80FFD2;font-size:10px;")
                                     : QStringLiteral("color:#8E8E93;font-size:10px;"));
    }
}

void MainWindow::refreshCompositionAudioFxPanel() {
    if (!compAudioFxList_) return;
    std::vector<core::LayerAudioFxSpec> fxList;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        fxList = comp_.audio_effects;
    }

    const int previous = compAudioFxList_->currentRow();
    {
        const QSignalBlocker blockList(compAudioFxList_);
        compAudioFxList_->clear();
        for (size_t fxIndex = 0; fxIndex < fxList.size(); ++fxIndex) {
            const auto& fx = fxList[fxIndex];
            QString label = !fx.plugin_name.empty()
                                ? QString::fromStdString(fx.plugin_name)
                                : QString::fromStdString(fx.kind);
            if (!fx.enabled) label += QStringLiteral(" (Bypassed)");
            auto* item = new QListWidgetItem(compAudioFxList_);
            item->setSizeHint(QSize(0, 24));
            auto* row = new QWidget(compAudioFxList_);
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(6, 1, 2, 1);
            rowLayout->setSpacing(4);
            auto* title = new QLabel(label, row);
            ui::applyStoredStyle(title, QStringLiteral("color:#D8D8DC;font-size:10px;"));
            rowLayout->addWidget(title, 1);
            auto* gui = new QPushButton(QStringLiteral("GUI"), row);
            gui->setFixedSize(38, 18);
            const bool isVst = fx.kind == "vst" || !fx.plugin_path.empty();
            gui->setToolTip(isVst ? QStringLiteral("Open this VST effect editor")
                                  : QStringLiteral("Open effect controls"));
            connect(gui, &QPushButton::clicked, this, [this, fxIndex] {
                openCompositionAudioFxEditor(static_cast<int>(fxIndex));
            });
            rowLayout->addWidget(gui);
            compAudioFxList_->setItemWidget(item, row);
        }
        if (!fxList.empty()) {
            const int row = std::clamp(previous < 0 ? 0 : previous, 0,
                                       static_cast<int>(fxList.size()) - 1);
            compAudioFxList_->setCurrentRow(row);
        }
    }

    const int row = compAudioFxList_->currentRow();
    const bool hasFx = !fxList.empty();
    const bool validRow = row >= 0 && row < static_cast<int>(fxList.size());
    if (compAudioFxRemoveBtn_) compAudioFxRemoveBtn_->setEnabled(hasFx && validRow);
    if (compAudioFxMoveUpBtn_) compAudioFxMoveUpBtn_->setEnabled(validRow && row > 0);
    if (compAudioFxMoveDownBtn_)
        compAudioFxMoveDownBtn_->setEnabled(validRow && row + 1 < static_cast<int>(fxList.size()));
    if (compAudioFxBypassBtn_) compAudioFxBypassBtn_->setEnabled(hasFx && validRow);
    if (compAudioFxGuiBtn_) {
        const bool vst = validRow && (fxList[static_cast<size_t>(row)].kind == "vst" ||
                                      !fxList[static_cast<size_t>(row)].plugin_path.empty());
        compAudioFxGuiBtn_->setEnabled(vst);
    }
}

void MainWindow::refreshLayerPanel() {
    inspectorLayerPanel_ = selectedLayer_;
    if (!layerPanel_ || !layerNameLabel_) return;

    core::Layer layer;
    std::vector<core::AudioBus> buses;
    bool have = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        buses = comp_.audio_buses;
        if (selectedLayer_ >= 0 && selectedLayer_ < static_cast<int>(comp_.layers.size())) {
            // Copy only the fields the panel shows; a Layer owns its clips and effects.
            const core::Layer& src = comp_.layers[selectedLayer_];
            layer.name = src.name;
            layer.opacity = src.opacity;
            layer.volume = src.volume;
            layer.master = src.master;
            layer.pan = src.pan;
            layer.blend = src.blend;
            layer.ignore_column = src.ignore_column;
            layer.audio_output = src.audio_output;
            layer.effects = src.effects;
            layer.instrument = src.instrument;
            layer.audio_effects = src.audio_effects;
            have = true;
        }
    }

    // Disable the controls, not the section header: the green panel must stay collapsible
    // even when no layer is selected.
    if (layerBody_) layerBody_->setEnabled(have);
    layerNameLabel_->setText(have ? QString::fromStdString(layer.name)
                                  : QStringLiteral("No layer selected"));
    const QSignalBlocker blockOpacity(layerOpacitySlider_);
    const QSignalBlocker blockVolume(layerVolumeSlider_);
    const QSignalBlocker blockMaster(layerMasterSlider_);
    const QSignalBlocker blockPan(layerPanSlider_);
    const QSignalBlocker blockBlend(layerBlendCombo_);
    const QSignalBlocker blockColumn(layerColumnCombo_);
    rebuildLayerEffects();
    if (!have) return;

    layerOpacitySlider_->setValue(
        std::clamp(static_cast<int>(std::lround(layer.opacity * 100.0f)), 0, 100));
    layerVolumeSlider_->setValue(
        std::clamp(static_cast<int>(std::lround(layer.volume * 100.0f)), 0, 100));
    layerMasterSlider_->setValue(
        std::clamp(static_cast<int>(std::lround(layer.master * 100.0f)), 0, 100));
    const int pan = std::clamp(static_cast<int>(std::lround(layer.pan * 100.0f)), -100, 100);
    layerPanSlider_->setValue(pan);
    if (layerPanLabel_)
        layerPanLabel_->setText(pan == 0 ? QStringLiteral("C")
                                         : QStringLiteral("%1%2")
                                               .arg(pan < 0 ? QStringLiteral("L")
                                                            : QStringLiteral("R"))
                                               .arg(std::abs(pan)));
    layerBlendCombo_->setCurrentIndex(std::clamp(static_cast<int>(layer.blend), 0, 8));
    layerColumnCombo_->setCurrentIndex(std::clamp(layer.ignore_column, 0, 2));
    if (layerAudioOutCombo_) {
        const QSignalBlocker blockOut(layerAudioOutCombo_);
        layerAudioOutCombo_->clear();
        layerAudioOutCombo_->addItem(QStringLiteral("Master"), 0);
        for (size_t i = 0; i < buses.size(); ++i)
            layerAudioOutCombo_->addItem(QString::fromStdString(buses[i].name),
                                         static_cast<int>(i + 1));
        for (int pair = 0; pair < 8; ++pair) {
            const int first = pair * 2 + 1;
            layerAudioOutCombo_->addItem(
                QStringLiteral("Direct Ch %1/%2").arg(first).arg(first + 1),
                static_cast<int>(core::kDirectAudioOutputBase + pair));
        }
        const int index = layerAudioOutCombo_->findData(static_cast<int>(layer.audio_output));
        layerAudioOutCombo_->setCurrentIndex(index >= 0 ? index : 0);
    }
    if (layerInstrumentCombo_) {
        const QSignalBlocker blockInst(layerInstrumentCombo_);
        if (layer.instrument.kind == "vst" && !layer.instrument.plugin_path.empty()) {
            const QString token =
                QStringLiteral("vst:") + QString::fromStdString(layer.instrument.plugin_path);
            int idx = layerInstrumentCombo_->findData(token);
            if (idx < 0) {
                const QString disp = layer.instrument.plugin_name.empty()
                                         ? QStringLiteral("VST Plugin")
                                         : QString::fromStdString(layer.instrument.plugin_name);
                layerInstrumentCombo_->insertItem(layerInstrumentCombo_->count() - 1,
                                                  QStringLiteral("VST: %1").arg(disp), token);
                idx = layerInstrumentCombo_->count() - 2;
            }
            layerInstrumentCombo_->setCurrentIndex(std::max(0, idx));
        } else {
            const QString kindStr = layer.instrument.kind.empty()
                                        ? QStringLiteral("none")
                                        : QString::fromStdString(layer.instrument.kind);
            const int idx = layerInstrumentCombo_->findData(kindStr);
            layerInstrumentCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
        }
    }
    if (layerVstGuiBtn_) {
        layerVstGuiBtn_->setVisible(layer.instrument.kind == "vst" &&
                                    !layer.instrument.plugin_path.empty());
    }
    if (layerMidiOutCombo_) {
        const QSignalBlocker blockOut(layerMidiOutCombo_);
        QString token = QStringLiteral("off");
        if (layer.instrument.midi_out_enabled) {
            const std::string dev = layer.instrument.midi_out_device;
            if (dev.empty() || dev == "default") {
                token = QStringLiteral("__default__");
            } else {
                token = QString::fromStdString(dev);
                if (layerMidiOutCombo_->findData(token) < 0)
                    layerMidiOutCombo_->addItem(
                        QStringLiteral("MIDI Out: %1").arg(token), token);
            }
        }
        const int idx = layerMidiOutCombo_->findData(token);
        layerMidiOutCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (layerMidiOutChanCombo_) {
        const QSignalBlocker blockChan(layerMidiOutChanCombo_);
        const int chIdx = layerMidiOutChanCombo_->findData(
            std::clamp(layer.instrument.midi_out_channel, 0, 16));
        layerMidiOutChanCombo_->setCurrentIndex(chIdx >= 0 ? chIdx : 0);
        layerMidiOutChanCombo_->setEnabled(layer.instrument.midi_out_enabled);
    }
    if (layerMidiOutOffsetSpin_) {
        const QSignalBlocker blockOffset(layerMidiOutOffsetSpin_);
        layerMidiOutOffsetSpin_->setValue(std::clamp(
            static_cast<int>(std::lround(layer.instrument.midi_out_offset_ms)), -200, 200));
        layerMidiOutOffsetSpin_->setEnabled(layer.instrument.midi_out_enabled);
    }
    if (layerAudioFxCombo_) {
        const QSignalBlocker blockFx(layerAudioFxCombo_);
        if (layer.audio_effects.empty()) {
            layerAudioFxCombo_->setCurrentIndex(0);
        } else {
            const auto& fx = layer.audio_effects.front();
            if (fx.kind == "vst" && !fx.plugin_path.empty()) {
                const QString token =
                    QStringLiteral("vst:") + QString::fromStdString(fx.plugin_path);
                int idx = layerAudioFxCombo_->findData(token);
                if (idx < 0) {
                    const QString disp = fx.plugin_name.empty()
                                             ? QStringLiteral("VST FX")
                                             : QString::fromStdString(fx.plugin_name);
                    layerAudioFxCombo_->insertItem(layerAudioFxCombo_->count() - 1,
                                                   QStringLiteral("VST FX: %1").arg(disp), token);
                    idx = layerAudioFxCombo_->count() - 2;
                }
                layerAudioFxCombo_->setCurrentIndex(std::max(0, idx));
            } else {
                const int idx = layerAudioFxCombo_->findData(QString::fromStdString(fx.kind));
                layerAudioFxCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
            }
        }
    }
    if (layerAudioFxList_) {
        const QSignalBlocker blockFxList(layerAudioFxList_);
        layerAudioFxList_->clear();
        for (size_t fxIndex = 0; fxIndex < layer.audio_effects.size(); ++fxIndex) {
            const auto& fx = layer.audio_effects[fxIndex];
            QString label = !fx.plugin_path.empty() && !fx.plugin_name.empty()
                                ? QString::fromStdString(fx.plugin_name)
                                : QString::fromStdString(fx.kind);
            if (!fx.enabled) label += QStringLiteral(" (Bypassed)");
            auto* item = new QListWidgetItem(layerAudioFxList_);
            item->setSizeHint(QSize(0, 24));
            auto* row = new QWidget(layerAudioFxList_);
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(6, 1, 2, 1);
            rowLayout->setSpacing(4);
            auto* title = new QLabel(label, row);
            ui::applyStoredStyle(title, QStringLiteral("color:#D8D8DC;font-size:10px;"));
            rowLayout->addWidget(title, 1);
            auto* gui = new QPushButton(QStringLiteral("GUI"), row);
            gui->setFixedSize(38, 18);
            const bool isVst = !fx.plugin_path.empty() || fx.kind == "vst" ||
                               QString::fromStdString(fx.plugin_path).endsWith(
                                   QStringLiteral(".vst3"), Qt::CaseInsensitive) ||
                               QString::fromStdString(fx.plugin_path).endsWith(
                                   QStringLiteral(".dll"), Qt::CaseInsensitive);
            gui->setEnabled(true);
            gui->setToolTip(isVst
                                ? QStringLiteral("Open this VST effect editor")
                                : QStringLiteral("Open effect controls"));
            connect(gui, &QPushButton::clicked, this, [this, fxIndex] {
                openLayerAudioFxEditor(static_cast<int>(fxIndex));
            });
            rowLayout->addWidget(gui);
            layerAudioFxList_->setItemWidget(item, row);
        }
        const bool hasFx = !layer.audio_effects.empty();
        if (layerAudioFxRemoveBtn_) layerAudioFxRemoveBtn_->setEnabled(hasFx);
        if (layerAudioFxMoveUpBtn_)
            layerAudioFxMoveUpBtn_->setEnabled(hasFx && layerAudioFxList_->currentRow() > 0);
        if (layerAudioFxMoveDownBtn_)
            layerAudioFxMoveDownBtn_->setEnabled(hasFx && layerAudioFxList_->currentRow() + 1 < layerAudioFxList_->count());
        if (layerAudioFxBypassBtn_) layerAudioFxBypassBtn_->setEnabled(hasFx);
    }
    if (layerAudioFxList_ && !layer.audio_effects.empty()) {
        if (layerAudioFxList_->currentRow() < 0) layerAudioFxList_->setCurrentRow(0);
    }
    if (layerAudioFxGuiBtn_) {
        const int row = layerAudioFxList_ ? layerAudioFxList_->currentRow() : 0;
        layerAudioFxGuiBtn_->setVisible(true);
        layerAudioFxGuiBtn_->setEnabled(row >= 0 && row < static_cast<int>(layer.audio_effects.size()) &&
                                       layer.audio_effects[static_cast<size_t>(row)].kind == "vst");
    }
}

void MainWindow::openLayerAudioFxEditor(int fxIndex) {
    std::string pluginPath;
    std::string stateB64;
    const int layerIndex = selectedLayer_;
    bool builtIn = false;
    float currentMix = 1.0f;
    std::string builtInKind;
    core::json builtInParams = core::json::object();
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layerIndex < 0 || layerIndex >= static_cast<int>(comp_.layers.size())) return;
        const auto& list = comp_.layers[static_cast<size_t>(layerIndex)].audio_effects;
        if (fxIndex < 0 || fxIndex >= static_cast<int>(list.size()))
            return;
        const auto& selectedFx = list[static_cast<size_t>(fxIndex)];
        const bool isVst = !selectedFx.plugin_path.empty() || selectedFx.kind == "vst" ||
                           QString::fromStdString(selectedFx.plugin_path).endsWith(
                               QStringLiteral(".vst3"), Qt::CaseInsensitive) ||
                           QString::fromStdString(selectedFx.plugin_path).endsWith(
                               QStringLiteral(".dll"), Qt::CaseInsensitive);
        if (!isVst) {
            builtIn = true;
            builtInKind = selectedFx.kind;
            builtInParams = selectedFx.params;
            currentMix = list[static_cast<size_t>(fxIndex)].mix;
        } else {
        pluginPath = selectedFx.plugin_path;
        stateB64 = selectedFx.state_b64;
        }
    }
    if (builtIn) {
        const QString title = QStringLiteral("%1 Controls").arg(QString::fromStdString(builtInKind));
        QDialog dialog(this);
        dialog.setWindowTitle(title);
        dialog.setMinimumWidth(280);
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(QStringLiteral("Effect Mix"), &dialog));
        auto* mixSlider = new QSlider(Qt::Horizontal, &dialog);
        mixSlider->setRange(0, 100);
        mixSlider->setValue(static_cast<int>(std::lround(std::clamp(currentMix, 0.0f, 1.0f) * 100.0f)));
        auto* stutterWet = new QSlider(Qt::Horizontal, &dialog);
        auto* stutterChance = new QSlider(Qt::Horizontal, &dialog);
        if (builtInKind == "stutter") {
            layout->addWidget(new QLabel(QStringLiteral("Stutter Wet"), &dialog));
            stutterWet->setRange(0, 100);
            stutterWet->setValue(static_cast<int>(builtInParams.value("wet", 1.0) * 100.0));
            layout->addWidget(stutterWet);
            layout->addWidget(new QLabel(QStringLiteral("Auto Chance"), &dialog));
            stutterChance->setRange(0, 100);
            stutterChance->setValue(static_cast<int>(builtInParams.value("chance", 0.35) * 100.0));
            layout->addWidget(stutterChance);
        }
        auto* close = new QPushButton(QStringLiteral("Apply"), &dialog);
        layout->addWidget(mixSlider);
        layout->addWidget(close);
        connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
        if (dialog.exec() == QDialog::Accepted) {
            {
                std::lock_guard<std::recursive_mutex> editLock(mix_.mutex);
                if (layerIndex >= 0 && layerIndex < static_cast<int>(comp_.layers.size()) &&
                    fxIndex < static_cast<int>(comp_.layers[static_cast<size_t>(layerIndex)].audio_effects.size())) {
                    auto& target = comp_.layers[static_cast<size_t>(layerIndex)].audio_effects[static_cast<size_t>(fxIndex)];
                    target.mix = mixSlider->value() / 100.0f;
                    if (builtInKind == "stutter") {
                        target.params["wet"] = stutterWet->value() / 100.0f;
                        target.params["chance"] = stutterChance->value() / 100.0f;
                    }
                }
            }
            commitUndo(true);
            refreshLayerPanel();
        }
        return;
    }
    auto plugin = render::AudioEngine::instance().acquireUiVstPlugin(
        "layer_fx_" + std::to_string(layerIndex) + "_" + std::to_string(fxIndex),
        pluginPath, stateB64);
    if (!plugin || !plugin->valid()) {
        setStatusNotice(QStringLiteral("Could not load VST Audio FX"), 4.0);
        return;
    }
    VstHostManager::instance().openEditorWindow(
        plugin, "Layer " + std::to_string(layerIndex + 1) + " FX", this,
        [this, layerIndex, fxIndex, plugin] {
            if (!plugin || !plugin->valid()) return;
            const std::string saved = plugin->saveStateBase64();
            if (saved.empty()) return;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                if (layerIndex >= 0 && layerIndex < static_cast<int>(comp_.layers.size())) {
                    auto& list = comp_.layers[static_cast<size_t>(layerIndex)].audio_effects;
                    if (fxIndex >= 0 && fxIndex < static_cast<int>(list.size()) &&
                        list[static_cast<size_t>(fxIndex)].plugin_path == plugin->path())
                        list[static_cast<size_t>(fxIndex)].state_b64 = saved;
                }
            }
            commitUndo(true);
        });
}

void MainWindow::openCompositionAudioFxEditor(int fxIndex) {
    std::string pluginPath;
    std::string stateB64;
    bool builtIn = false;
    float currentMix = 1.0f;
    std::string builtInKind;
    core::json builtInParams = core::json::object();
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (fxIndex < 0 || fxIndex >= static_cast<int>(comp_.audio_effects.size())) return;
        const auto& selectedFx = comp_.audio_effects[static_cast<size_t>(fxIndex)];
        const bool isVst = !selectedFx.plugin_path.empty() || selectedFx.kind == "vst";
        if (!isVst) {
            builtIn = true;
            builtInKind = selectedFx.kind;
            builtInParams = selectedFx.params;
            currentMix = selectedFx.mix;
        } else {
            pluginPath = selectedFx.plugin_path;
            stateB64 = selectedFx.state_b64;
        }
    }
    if (builtIn) {
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Composition FX: %1 Controls")
                                  .arg(QString::fromStdString(builtInKind)));
        dialog.setMinimumWidth(280);
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(QStringLiteral("Effect Mix"), &dialog));
        auto* mixSlider = new QSlider(Qt::Horizontal, &dialog);
        mixSlider->setRange(0, 100);
        mixSlider->setValue(static_cast<int>(std::lround(std::clamp(currentMix, 0.0f, 1.0f) * 100.0f)));
        layout->addWidget(mixSlider);
        auto* stutterWet = new QSlider(Qt::Horizontal, &dialog);
        auto* stutterChance = new QSlider(Qt::Horizontal, &dialog);
        if (builtInKind == "stutter") {
            layout->addWidget(new QLabel(QStringLiteral("Stutter Wet"), &dialog));
            stutterWet->setRange(0, 100);
            stutterWet->setValue(static_cast<int>(builtInParams.value("wet", 1.0) * 100.0));
            layout->addWidget(stutterWet);
            layout->addWidget(new QLabel(QStringLiteral("Auto Chance"), &dialog));
            stutterChance->setRange(0, 100);
            stutterChance->setValue(static_cast<int>(builtInParams.value("chance", 0.35) * 100.0));
            layout->addWidget(stutterChance);
        }
        auto* apply = new QPushButton(QStringLiteral("Apply"), &dialog);
        layout->addWidget(apply);
        connect(apply, &QPushButton::clicked, &dialog, &QDialog::accept);
        if (dialog.exec() == QDialog::Accepted) {
            {
                std::lock_guard<std::recursive_mutex> editLock(mix_.mutex);
                if (fxIndex >= 0 &&
                    fxIndex < static_cast<int>(comp_.audio_effects.size())) {
                    auto& target = comp_.audio_effects[static_cast<size_t>(fxIndex)];
                    target.mix = mixSlider->value() / 100.0f;
                    if (builtInKind == "stutter") {
                        target.params["wet"] = stutterWet->value() / 100.0f;
                        target.params["chance"] = stutterChance->value() / 100.0f;
                    }
                }
            }
            commitUndo(true);
            refreshCompositionAudioFxPanel();
        }
        return;
    }
    auto plugin = render::AudioEngine::instance().acquireUiVstPlugin(
        "comp_fx_" + std::to_string(fxIndex), pluginPath, stateB64);
    if (!plugin || !plugin->valid()) {
        setStatusNotice(QStringLiteral("Could not load VST Audio FX"), 4.0);
        return;
    }
    if (!VstHostManager::instance().openEditorWindow(
            plugin, "Composition FX", this, [this, fxIndex, plugin] {
                if (!plugin || !plugin->valid()) return;
                const std::string saved = plugin->saveStateBase64();
                if (saved.empty()) return;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    if (fxIndex >= 0 &&
                        fxIndex < static_cast<int>(comp_.audio_effects.size())) {
                        auto& fx = comp_.audio_effects[static_cast<size_t>(fxIndex)];
                        if (fx.plugin_path == plugin->path()) fx.state_b64 = saved;
                    }
                }
                commitUndo(true);
            })) {
        setStatusNotice(QStringLiteral("VST Audio FX has no native GUI editor"), 4.0);
    }
}

void MainWindow::buildMediaClipPanel(
    int layer, int column, const core::Clip& clip, const core::json& settings, bool audioOnly,
    const std::function<void(const std::function<void(core::Clip&)>&)>& updateClipProps) {
    const uint64_t clipId = clip.id;
    const QString filePath = QString::fromStdString(
        settings.value("local_file", clip.source.value("path", std::string())));
    const QString fileName =
        filePath.isEmpty() ? QString::fromStdString(clip.name) : QFileInfo(filePath).fileName();

    double duration = clip.media_secs.value_or(0.0);
    if (duration <= 0.0) duration = clip.duration.value_or(0.0);
    if (duration <= 0.0) duration = 1.0;
    // Never query the OBS media source synchronously from the UI thread here: opening or
    // restarting a decoder holds the source mutex and would freeze the inspector build.
    double playhead = 0.0;
    if (const auto head = render::AudioEngine::instance().playhead(clipId); head.valid)
        playhead = std::clamp(head.sourceSeconds, 0.0, duration);
    const double trimIn = core::clipTrimInSeconds(clip, duration);
    const double trimOut = core::clipTrimOutSeconds(clip, duration);
    const double playStart = core::clipPlayStartSeconds(clip, duration);

    auto timecode = [](double seconds) {
        const int ms = static_cast<int>(std::lround(std::max(0.0, seconds) * 1000.0));
        return QStringLiteral("%1:%2:%3.%4")
            .arg(ms / 3600000, 2, 10, QLatin1Char('0'))
            .arg((ms / 60000) % 60, 2, 10, QLatin1Char('0'))
            .arg((ms / 1000) % 60, 2, 10, QLatin1Char('0'))
            .arg(ms % 1000, 3, 10, QLatin1Char('0'));
    };
    auto secondsText = [](double seconds) {
        return QStringLiteral("%1 s").arg(seconds, 0, 'f', 2);
    };

    const QString accentHex = ui::token("accent").name();
    const QString smallButtonStyle =
        QStringLiteral("QToolButton{border:1px solid #2A2A2E;border-radius:3px;background:#151518;"
                       "color:#C8C8CC;font-size:10px;padding:0;}"
                       "QToolButton:hover{color:%1;border-color:%1;}"
                       "QToolButton:checked{background:%2;color:%1;border-color:%1;}")
            .arg(accentHex, QLatin1String(resolume::kSection));
    const QString headerButtonStyle = QStringLiteral(
        "QToolButton{border:none;background:transparent;color:#C8C8CC;font-size:12px;}"
        "QToolButton:hover{color:#FFFFFF;}");

    auto compactButton = [](QWidget* parent, const QString& text, const QString& tip,
                            const QString& style) {
        auto* button = new QToolButton(parent);
        button->setText(text);
        button->setToolTip(tip);
        button->setFixedSize(16, 16);
        ui::applyStoredStyle(button, style);
        return button;
    };

    const QStringList mediaKeys = {
        QStringLiteral("media:Transport"), QStringLiteral("media:Cue Points"),
        QStringLiteral("media:Transition"), QStringLiteral("media:Audio"),
        QStringLiteral("media:Video"),     QStringLiteral("media:Transform"),
        QStringLiteral("media:Advanced"),  QStringLiteral("media:Effects")};
    // --- top strip: clip name, still, search and panel settings -----------------
    {
        auto* strip = new QWidget(clipBody_);
        ui::applyStoredStyle(strip, QStringLiteral(
            "QWidget{background:#101012;border-bottom:1px solid #232326;}"));
        auto* layout = new QHBoxLayout(strip);
        layout->setContentsMargins(0, 0, 0, 5);
        layout->setSpacing(3);

        auto* nameEdit = new QLineEdit(QString::fromStdString(clip.name), strip);
        nameEdit->setFixedWidth(150);
        nameEdit->setFixedHeight(30);
        ui::applyStoredStyle(nameEdit, QStringLiteral(
            "QLineEdit{background:#1B1B1E;border:none;color:#E8E8EC;"
            "font-size:12px;padding:2px 6px;}"));
        nameEdit->setToolTip(QStringLiteral("Clip name"));
        QObject::connect(nameEdit, &QLineEdit::editingFinished, this,
                         [this, layer, column, nameEdit] {
                             std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                             if (layer < 0 || layer >= static_cast<int>(comp_.layers.size()))
                                 return;
                             auto& clips = comp_.layers[layer].clips;
                             if (column < 0 || column >= static_cast<int>(clips.size()) ||
                                 !clips[column])
                                 return;
                             clips[column]->name = nameEdit->text().toStdString();
                             refreshGrid();
                         });
        layout->addWidget(nameEdit);

        auto* still = new QLabel(strip);
        still->setFixedHeight(52);
        still->setMinimumWidth(120);
        still->setAlignment(Qt::AlignCenter);
        ui::applyStoredStyle(still, QStringLiteral("background:#0B0B0D;border:none;"));
        const auto thumbIt = thumbs_.find(clip.id);
        if (thumbIt != thumbs_.end() && !thumbIt->second.isNull()) {
            const QPixmap scaled = thumbIt->second.scaled(
                200, 52, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            still->setPixmap(scaled.copy((scaled.width() - 200) / 2,
                                         (scaled.height() - 52) / 2, 200, 52));
        }
        layout->addWidget(still, 1);

        auto* search = compactButton(strip, QStringLiteral("\u2315"),
                                     QStringLiteral("Search sources"), headerButtonStyle);
        search->setFixedSize(22, 22);
        ui::applyStoredStyle(search, 
            QStringLiteral("QToolButton{border:none;background:transparent;color:#B8B8BC;"
                           "font-size:15px;}"
                           "QToolButton:hover{color:#FFFFFF;}"));
        QObject::connect(search, &QToolButton::clicked, this, [this] {
            showPanelDock(sourcesDock_);
            if (sourceSearch_) {
                sourceSearch_->setFocus();
                sourceSearch_->selectAll();
            }
        });
        layout->addWidget(search);

        auto* gear = compactButton(strip, QStringLiteral("\u2699"),
                                   QStringLiteral("Clip panel settings"), headerButtonStyle);
        gear->setFixedSize(22, 22);
        ui::applyStoredStyle(gear, 
            QStringLiteral("QToolButton{border:none;background:transparent;color:#B8B8BC;"
                           "font-size:15px;}"
                           "QToolButton:hover{color:#FFFFFF;}"));
        auto* gearMenu = new QMenu(gear);
        QAction* expandAll = gearMenu->addAction(QStringLiteral("Expand all sections"));
        QAction* collapseAll = gearMenu->addAction(QStringLiteral("Collapse all sections"));
        gearMenu->addSeparator();
        QAction* resetLayout = gearMenu->addAction(QStringLiteral("Reset clip panel layout"));
        gear->setPopupMode(QToolButton::InstantPopup);
        gear->setMenu(gearMenu);
        QObject::connect(expandAll, &QAction::triggered, this, [this, mediaKeys] {
            for (const QString& key : mediaKeys)
                inspectorSectionOpen_[key.toStdString()] = true;
            rebuildInspector();
        });
        QObject::connect(collapseAll, &QAction::triggered, this, [this, mediaKeys] {
            for (const QString& key : mediaKeys)
                inspectorSectionOpen_[key.toStdString()] = false;
            rebuildInspector();
        });
        QObject::connect(resetLayout, &QAction::triggered, this, [this, mediaKeys] {
            for (const QString& key : mediaKeys)
                inspectorSectionOpen_.erase(key.toStdString());
            rebuildInspector();
        });
        layout->addWidget(gear);
        clipForm_->addWidget(strip);
    }

    auto addSection = [this](const QString& title, bool openByDefault) -> InspectorSection* {
        auto* section = new InspectorSection(title, clipBody_);
        const std::string key = "media:" + title.toStdString();
        const auto stored = inspectorSectionOpen_.find(key);
        section->setOpen(stored == inspectorSectionOpen_.end() ? openByDefault
                                                               : stored->second);
        section->setToggleCallback(
            [this, key](bool open) { inspectorSectionOpen_[key] = open; });
        clipForm_->addWidget(section);
        return section;
    };

    struct CompactRow {
        QWidget* row = nullptr;
        QLabel* value = nullptr;
        FlatSlider* slider = nullptr;
    };
    auto addCompactRow = [&](QVBoxLayout* target, const QString& label, double value,
                             double minimum, double maximum, double step, const QString& suffix,
                             bool withSlider,
                             std::function<void(double)> write) -> CompactRow {
        auto* wrap = new QWidget(clipBody_);
        auto* grid = new QGridLayout(wrap);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(4);
        grid->setVerticalSpacing(0);

        auto* name = new QLabel(label, wrap);
        name->setFixedWidth(64);
        name->setFixedHeight(18);
        ui::applyStoredStyle(name, QStringLiteral("color:#8E8E93;font-size:10px;"));
        auto format = [suffix, step](double v) {
            const int decimals = step < 0.095 ? 2 : (step < 0.95 ? 1 : 0);
            return QString::number(v, 'f', decimals) + suffix;
        };
        auto* valueLabel = new QLabel(format(value), wrap);
        valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        valueLabel->setFixedWidth(52);
        ui::applyStoredStyle(valueLabel, QStringLiteral("color:#E8E8EC;font-size:10px;"));

        auto* minus = compactButton(wrap, QStringLiteral("\u2212"), label, smallButtonStyle);
        auto* plus = compactButton(wrap, QStringLiteral("+"), label, smallButtonStyle);
        auto current = std::make_shared<double>(value);
        FlatSlider* slider = nullptr;
        if (withSlider) {
            slider = new FlatSlider(Qt::Horizontal, wrap);
            slider->setRange(0, 1000);
            slider->setFixedHeight(18);
            const QSignalBlocker block(slider);
            slider->setValue(maximum > minimum
                                 ? static_cast<int>(std::lround(
                                       (value - minimum) / (maximum - minimum) * 1000.0))
                                 : 0);
        }
        grid->addWidget(name, 0, 0);
        grid->addWidget(valueLabel, 0, 1);
        grid->addWidget(minus, 0, 2);
        grid->addWidget(plus, 0, 3);
        if (slider) grid->addWidget(slider, 0, 4);
        grid->setColumnStretch(4, 1);

        auto setValue = [current, valueLabel, format, minimum, maximum, slider,
                         write](double next) {
            const double low = std::min(minimum, maximum);
            const double high = std::max(minimum, maximum);
            *current = std::clamp(next, low, high);
            if (slider) {
                const QSignalBlocker block(slider);
                slider->setValue(high > low ? static_cast<int>(std::lround(
                                                 (*current - low) / (high - low) * 1000.0))
                                            : 0);
            }
            write(*current);
            valueLabel->setText(format(*current));
        };
        if (slider) {
            QObject::connect(slider, &QSlider::valueChanged, wrap,
                             [setValue, minimum, maximum](int pos) {
                                 setValue(minimum + (maximum - minimum) * (pos / 1000.0));
                             });
        }
        QObject::connect(minus, &QToolButton::clicked, wrap,
                         [setValue, current, step] { setValue(*current - step); });
        QObject::connect(plus, &QToolButton::clicked, wrap,
                         [setValue, current, step] { setValue(*current + step); });
        target->addWidget(wrap);
        return {wrap, valueLabel, slider};
    };
    // --- transport -----------------------------------------------------------
        auto* transportSection = addSection(QStringLiteral("Transport"), false);
    auto* modeBox = new QComboBox(transportSection);
    modeBox->addItems({QStringLiteral("Timeline"), QStringLiteral("BPM"),
                       QStringLiteral("Manual")});
    modeBox->setCurrentIndex(std::clamp(clip.transport_mode, 0, 2));
    modeBox->setFixedHeight(18);
    ui::applyStoredStyle(modeBox, QStringLiteral(
        "QComboBox{background:#151518;border:1px solid #2A2A2E;color:#D8D8DC;"
        "font-size:10px;padding:0 4px;}"
        "QComboBox::drop-down{border:none;}"));
    transportSection->addHeaderWidget(modeBox);
    QObject::connect(modeBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                     [this, updateClipProps](int index) {
                         updateClipProps([index](core::Clip& c) {
                             c.transport_mode = std::clamp(index, 0, 2);
                         });
                         QTimer::singleShot(0, this, [this] { rebuildInspector(); });
                     });
    QVBoxLayout* transport = transportSection->body();

    {
        auto* timeRow = new QHBoxLayout();
        timeRow->setSpacing(6);
        clipPlayheadLabel_ = new QLabel(timecode(playhead), clipBody_);
        clipPlayheadLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        ui::applyStoredStyle(clipPlayheadLabel_, 
            QStringLiteral("color:%1;font-size:10px;").arg(accentHex));
        timeRow->addStretch();
        timeRow->addWidget(clipPlayheadLabel_);
        transport->addLayout(timeRow);
    }
    // Keeps a trimmed-Loop clip's native rona_media source in sync with live In/Out edits
    // (important for video-only files where no engine voice drives the playhead).
    auto pushEngineLoopRange = [this, clipId](double in, double out) {
        int playMode = 0;
        int speedPct = 100;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            for (const auto& lay : comp_.layers) {
                bool found = false;
                for (const auto& slot : lay.clips) {
                    if (!slot || slot->id != clipId) continue;
                    playMode = static_cast<int>(slot->play_mode);
                    speedPct = core::clipSpeedPercent(*slot, comp_.bpm);
                    found = true;
                    break;
                }
                if (found) break;
            }
        }
        core::json settings = core::json::object();
        settings["clip_id"] = static_cast<long long>(clipId);
        settings["in_point"] = in;
        settings["out_point"] = out;
        settings["play_mode"] = playMode;
        settings["speed_percent"] = speedPct;
        render::SourceUpdate update;
        update.clip_id = clipId;
        update.id = "rona_media";
        update.settings = std::move(settings);
        render::sendSourceUpdate(mix_, std::move(update));
    };
    clipTrimBar_ = new TrimBar(clipBody_);
    clipTrimBar_->setDuration(duration);
    clipTrimBar_->setRange(trimIn, trimOut);
    clipTrimBar_->setSnapGrid(trimSnapBeats_ * core::clipBeatSeconds(clip, comp_.bpm),
                              trimBpmSnap_);
    clipTrimBar_->setPlayhead(playhead);
    clipTrimBar_->setStart(clip.cue_point >= 0.0f
                               ? std::clamp(static_cast<double>(clip.cue_point), trimIn, trimOut)
                               : -1.0);
    clipTrimBar_->setCuePoints(clip.cue_points);
    {
        auto beginScrub = [this, clipId] {
            scrubClipId_ = clipId;
            uiScrubActive_ = true;
            scrubWasPlaying_ = clipMediaPlaying(clipId);
            scrubPending_ = -1.0;
            scrubLastSeek_ = -1.0;
            if (scrubWasPlaying_) setClipMediaPaused(clipId, true);
        };
        auto endScrub = [this, clipId] {
            if (scrubClipId_ == clipId && scrubPending_ >= 0.0)
                seekClipMedia(clipId, scrubPending_);
            uiScrubActive_ = false;
            scrubClipId_ = 0;
            scrubWasPlaying_ = false;
            scrubPending_ = -1.0;
            scrubLastSeek_ = -1.0;
        };
        auto scrubSeek = [this, clipId](double seconds) {
            if (clipTrimBar_) clipTrimBar_->setPlayhead(seconds);
            if (clipPlayheadLabel_)
                clipPlayheadLabel_->setText(QStringLiteral("%1").arg(seconds, 0, 'f', 3));
            if (uiScrubActive_ && scrubClipId_ == clipId) {
                scrubPending_ = seconds;
                const double now = time_;
                if (scrubLastSeek_ < 0.0 || now - scrubLastSeek_ >= 0.033) {
                    scrubLastSeek_ = now;
                    seekClipMedia(clipId, seconds);
                }
                return;
            }
            seekClipMedia(clipId, seconds);
        };
        clipTrimBar_->onScrub = [beginScrub, endScrub](bool active) {
            if (active)
                beginScrub();
            else
                endScrub();
        };
        clipTrimBar_->onSeek = scrubSeek;
        clipTrimBar_->onStartChanged = [this, updateClipProps](double seconds) {
            updateClipProps([seconds](core::Clip& c) {
                c.cue_point = static_cast<float>(seconds);
            });
            if (clipCueSpin_) {
                const QSignalBlocker block(clipCueSpin_);
                clipCueSpin_->setValue(seconds);
            }
        };
        clipTrimBar_->onCueMoved = [this, updateClipProps](int index, double seconds,
                                                           bool commit) {
            updateClipProps([index, seconds](core::Clip& c) {
                if (index >= 0 && index < static_cast<int>(c.cue_points.size()))
                    c.cue_points[static_cast<size_t>(index)] = static_cast<float>(seconds);
            });
            if (commit) {
                QTimer::singleShot(0, this, [this] {
                    commitUndo(true);
                    rebuildInspector();
                    refreshAudioClipPanel();
                });
            }
        };
        clipTrimBar_->onRangeChanged = [this, updateClipProps, layer, column,
                                        pushEngineLoopRange, clip](double in, double out,
                                                                   bool inChanged) {
            updateClipProps([in, out](core::Clip& c) {
                c.in_point = static_cast<float>(in);
                c.out_point = static_cast<float>(out);
                if (c.cue_point >= 0.0f)
                    c.cue_point = static_cast<float>(
                        std::clamp(static_cast<double>(c.cue_point), in, out));
            });
            double cue = -1.0;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                    const auto& clips = comp_.layers[layer].clips;
                    if (column >= 0 && column < static_cast<int>(clips.size()) &&
                        clips[column] && clips[column]->cue_point >= 0.0f)
                        cue = std::clamp(static_cast<double>(clips[column]->cue_point), in, out);
                }
            }
            if (clipCueSpin_) {
                const QSignalBlocker block(clipCueSpin_);
                clipCueSpin_->setRange(in, out);
                clipCueSpin_->setValue(cue >= 0.0 ? cue : in);
            }
            if (clipTrimBar_) clipTrimBar_->setStart(cue);
            pushEngineLoopRange(in, out);
            // rona_media decodes frame-accurately; the OBS keyframe probe only applies to
            // ffmpeg_source clips and would pull a BPM-snapped In off the beat grid.
            if (inChanged && !core::clipNeedsPreciseTrimLoop(clip)) scheduleTrimSnap();
        };
        clipTrimBar_->onCueToggled = [this, updateClipProps, clipTrimBar = clipTrimBar_,
                                      layer, column](double seconds) {
            std::vector<float> cues;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const auto& clips = comp_.layers[layer].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                    return;
                cues = clips[column]->cue_points;
            }
            bool removed = false;
            for (auto it = cues.begin(); it != cues.end();) {
                if (std::fabs(static_cast<double>(*it) - seconds) < 0.2) {
                    it = cues.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
            if (!removed) cues.push_back(static_cast<float>(seconds));
            std::sort(cues.begin(), cues.end());
            updateClipProps([cues](core::Clip& c) { c.cue_points = cues; });
            if (clipTrimBar_) clipTrimBar_->setCuePoints(cues);
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
        };
    }
    transport->addWidget(clipTrimBar_);
    {
        auto* snapRow = new QHBoxLayout();
        snapRow->setSpacing(4);
        auto* snapToggle = new QToolButton(clipBody_);
        snapToggle->setObjectName(QStringLiteral("trimBpmSnap"));
        snapToggle->setCheckable(true);
        snapToggle->setChecked(trimBpmSnap_);
        snapToggle->setText(QStringLiteral("BPM Snap"));
        snapToggle->setToolTip(QStringLiteral(
            "Snap video trim to the project BPM: In snaps to the beat grid and Out snaps to "
            "a whole number of beats from In, so the loop length always follows the tempo. "
            "Hold Alt while dragging a handle to bypass the snap."));
        ui::applyStoredStyle(snapToggle, smallButtonStyle +
            QStringLiteral("QToolButton{padding:2px 6px;font-size:10px;}"));
        auto* snapGridBox = new QComboBox(clipBody_);
        snapGridBox->setObjectName(QStringLiteral("trimBpmGrid"));
        snapGridBox->addItem(QStringLiteral("1/32 beat"), 0.03125);
        snapGridBox->addItem(QStringLiteral("1/16 beat"), 0.0625);
        snapGridBox->addItem(QStringLiteral("1/8 beat"), 0.125);
        snapGridBox->addItem(QStringLiteral("1/4 beat"), 0.25);
        snapGridBox->addItem(QStringLiteral("1/2 beat"), 0.5);
        snapGridBox->addItem(QStringLiteral("1 beat"), 1.0);
        snapGridBox->addItem(QStringLiteral("2 beats"), 2.0);
        snapGridBox->addItem(QStringLiteral("1 bar (4)"), 4.0);
        {
            int best = 0;
            double bestDiff = 1e9;
            for (int i = 0; i < snapGridBox->count(); ++i) {
                const double diff = std::fabs(snapGridBox->itemData(i).toDouble() - trimSnapBeats_);
                if (diff < bestDiff) {
                    bestDiff = diff;
                    best = i;
                }
            }
            snapGridBox->setCurrentIndex(best);
        }
        snapGridBox->setFixedHeight(18);
        snapGridBox->setToolTip(QStringLiteral("BPM snap grid step for trim handles and duration buttons"));
        ui::applyStoredStyle(snapGridBox, QStringLiteral(
            "QComboBox{background:#151518;border:1px solid #2A2A2E;color:#D8D8DC;"
            "font-size:10px;padding:0 4px;}QComboBox::drop-down{border:none;}"));
        snapGridBox->setEnabled(trimBpmSnap_);
        snapRow->addWidget(snapToggle);
        snapRow->addWidget(snapGridBox);
        snapRow->addStretch();
        transport->addLayout(snapRow);
        QObject::connect(snapToggle, &QToolButton::toggled, this,
                         [this, snapGridBox, clip](bool on) {
                             trimBpmSnap_ = on;
                             snapGridBox->setEnabled(on);
                             if (clipTrimBar_)
                                 clipTrimBar_->setSnapGrid(
                                     trimSnapBeats_ * core::clipBeatSeconds(clip, comp_.bpm),
                                     trimBpmSnap_);
                             if (audioClipPanel_)
                                 audioClipPanel_->setTrimSnap(trimBpmSnap_, trimSnapBeats_);
                         });
        QObject::connect(snapGridBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
                         this, [this, snapGridBox, clip](int) {
                             trimSnapBeats_ = snapGridBox->currentData().toDouble();
                             if (clipTrimBar_)
                                 clipTrimBar_->setSnapGrid(
                                     trimSnapBeats_ * core::clipBeatSeconds(clip, comp_.bpm),
                                     trimBpmSnap_);
                             if (audioClipPanel_)
                                 audioClipPanel_->setTrimSnap(trimBpmSnap_, trimSnapBeats_);
                         });
    }

    // Playback start / cue start: independent from the In/Out trim window. The green marker
    // on the bar above can be dragged; these controls give exact seconds and quick actions.
    {
        auto* cueStartRow = new QHBoxLayout();
        cueStartRow->setSpacing(4);
        auto* startLabel = new QLabel(QStringLiteral("Start"), clipBody_);
        startLabel->setFixedWidth(34);
        startLabel->setToolTip(QStringLiteral(
            "Where playback begins when the clip is triggered. Independent from trim In/Out; "
            "the loop still plays the whole In-to-Out region."));
        ui::applyStoredStyle(startLabel, QStringLiteral("color:#A6FF5C;font-size:10px;"));
        clipCueSpin_ = new QDoubleSpinBox(clipBody_);
        clipCueSpin_->setRange(trimIn, trimOut);
        clipCueSpin_->setDecimals(2);
        clipCueSpin_->setSingleStep(0.05);
        clipCueSpin_->setSuffix(QStringLiteral(" s"));
        clipCueSpin_->setValue(playStart);
        clipCueSpin_->setFixedWidth(88);
        clipCueSpin_->setFixedHeight(20);
        clipCueSpin_->setToolTip(QStringLiteral(
            "Cue / play start in source seconds (clamped to In..Out). Drag the green marker on "
            "the timeline or press Set to use the current playhead."));
        ui::applyStoredStyle(clipCueSpin_, QStringLiteral(
            "QDoubleSpinBox{background:#151518;border:1px solid #2A2A2E;color:#D8D8DC;"
            "font-size:10px;padding:0 3px;}QDoubleSpinBox::up-button,QDoubleSpinBox::down-button{"
            "width:10px;}"));
        const QString cueBtnStyle =
            QStringLiteral("QToolButton{border:1px solid #232326;border-radius:3px;"
                           "background:#101012;color:#D8D8DC;font-size:10px;padding:2px 5px;}"
                           "QToolButton:hover{color:#A6FF5C;border-color:#A6FF5C;}");
        auto* setCueBtn = new QToolButton(clipBody_);
        setCueBtn->setText(QStringLiteral("Set"));
        setCueBtn->setToolTip(QStringLiteral("Set the play start to the current playhead"));
        ui::applyStoredStyle(setCueBtn, cueBtnStyle);
        auto* goCueBtn = new QToolButton(clipBody_);
        goCueBtn->setText(QStringLiteral("Go"));
        goCueBtn->setToolTip(QStringLiteral("Move the playhead to the play start"));
        ui::applyStoredStyle(goCueBtn, cueBtnStyle);
        auto* resetCueBtn = new QToolButton(clipBody_);
        resetCueBtn->setText(QStringLiteral("In"));
        resetCueBtn->setToolTip(QStringLiteral("Reset play start to follow trim In"));
        ui::applyStoredStyle(resetCueBtn, cueBtnStyle);
        cueStartRow->addWidget(startLabel);
        cueStartRow->addWidget(clipCueSpin_);
        cueStartRow->addWidget(setCueBtn);
        cueStartRow->addWidget(goCueBtn);
        cueStartRow->addWidget(resetCueBtn);
        cueStartRow->addStretch();
        transport->addLayout(cueStartRow);

        auto currentTrim = [this, layer, column, duration](core::Clip& outClip,
                                                         double& in, double& out) {
            outClip = core::Clip{};
            in = 0.0;
            out = duration;
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return false;
            const auto& clips = comp_.layers[layer].clips;
            if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                return false;
            outClip = *clips[column];
            in = core::clipTrimInSeconds(outClip, duration);
            out = core::clipTrimOutSeconds(outClip, duration);
            return true;
        };
        QObject::connect(clipCueSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                         this, [this, updateClipProps](double value) {
            updateClipProps([value](core::Clip& c) {
                c.cue_point = static_cast<float>(value);
            });
            if (clipTrimBar_) clipTrimBar_->setStart(value);
        });
        QObject::connect(setCueBtn, &QToolButton::clicked, this,
                         [this, clipId, currentTrim, updateClipProps] {
            core::Clip current;
            double in = 0.0, out = 0.0;
            if (!currentTrim(current, in, out)) return;
            const double seconds =
                std::clamp(clipMediaPosition(clipId), in, out);
            updateClipProps([seconds](core::Clip& c) {
                c.cue_point = static_cast<float>(seconds);
            });
            if (clipCueSpin_) {
                const QSignalBlocker block(clipCueSpin_);
                clipCueSpin_->setValue(seconds);
            }
            if (clipTrimBar_) clipTrimBar_->setStart(seconds);
            setStatusNotice(QStringLiteral("Play start set to %1 s").arg(seconds, 0, 'f', 2),
                            1.5);
        });
        QObject::connect(goCueBtn, &QToolButton::clicked, this,
                         [this, clipId, currentTrim, duration] {
            core::Clip current;
            double in = 0.0, out = 0.0;
            if (!currentTrim(current, in, out)) return;
            const double start = core::clipPlayStartSeconds(current, duration);
            seekClipMedia(clipId, start);
            if (clipTrimBar_) clipTrimBar_->setPlayhead(start);
            if (clipPlayheadLabel_)
                clipPlayheadLabel_->setText(
                    QStringLiteral("%1").arg(start, 0, 'f', 3));
        });
        QObject::connect(resetCueBtn, &QToolButton::clicked, this,
                         [this, currentTrim, updateClipProps] {
            core::Clip current;
            double in = 0.0, out = 0.0;
            if (!currentTrim(current, in, out)) return;
            updateClipProps([](core::Clip& c) { c.cue_point = -1.0f; });
            if (clipCueSpin_) {
                const QSignalBlocker block(clipCueSpin_);
                clipCueSpin_->setValue(in);
            }
            if (clipTrimBar_) clipTrimBar_->setStart(-1.0);
            setStatusNotice(QStringLiteral("Play start follows trim In (%1 s)")
                                .arg(in, 0, 'f', 2),
                            1.5);
        });
    }

    {
        auto* playbackRow = new QHBoxLayout();
        playbackRow->setSpacing(4);
        const QString playStyle =
            QStringLiteral("QToolButton{border:1px solid #232326;border-radius:3px;background:#101012;"
                           "color:#D8D8DC;font-size:11px;min-width:30px;padding:2px 6px;}"
                           "QToolButton:hover{color:%1;border-color:%1;}")
                .arg(accentHex);
        auto* reverse = new QToolButton(clipBody_);
        reverse->setText(QStringLiteral("\u25c0"));
        reverse->setToolTip(QStringLiteral("Play reverse"));
        ui::applyStoredStyle(reverse, playStyle);
        auto* pause = new QToolButton(clipBody_);
        pause->setText(QStringLiteral("II"));
        pause->setToolTip(QStringLiteral("Pause"));
        ui::applyStoredStyle(pause, playStyle);
        auto* play = new QToolButton(clipBody_);
        play->setText(QStringLiteral("\u25b6"));
        play->setToolTip(QStringLiteral("Play forward"));
        ui::applyStoredStyle(play, playStyle + QStringLiteral("QToolButton{color:%1;}").arg(accentHex));
        auto* restart = new QToolButton(clipBody_);
        restart->setText(QStringLiteral("\u21ba"));
        restart->setToolTip(QStringLiteral("Restart from play start (cue, or In when unset)"));
        ui::applyStoredStyle(restart, playStyle);
        auto* eject = new QToolButton(clipBody_);
        eject->setText(QStringLiteral("\u23cf"));
        eject->setToolTip(QStringLiteral("Eject layer"));
        ui::applyStoredStyle(eject, playStyle);

        auto setDirection = [updateClipProps](int direction) {
            updateClipProps([direction](core::Clip& c) { c.direction = direction; });
        };
        QObject::connect(reverse, &QToolButton::clicked, this, [setDirection, clipId] {
            setDirection(1);
            setClipMediaPaused(clipId, false);
        });
        QObject::connect(pause, &QToolButton::clicked, this, [setDirection, clipId] {
            setDirection(2);
            setClipMediaPaused(clipId, true);
        });
        QObject::connect(play, &QToolButton::clicked, this, [setDirection, clipId] {
            setDirection(0);
            setClipMediaPaused(clipId, false);
        });
        QObject::connect(restart, &QToolButton::clicked, this,
                         [this, setDirection, clipId, layer, column, duration] {
                             double start = 0.0;
                             {
                                 std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                                 if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                                     const auto& clips = comp_.layers[layer].clips;
                                     if (column >= 0 &&
                                         column < static_cast<int>(clips.size()) &&
                                         clips[column])
                                         start = core::clipPlayStartSeconds(*clips[column],
                                                                            duration);
                                 }
                             }
                             setDirection(0);
                             seekClipMedia(clipId, start);
                             setClipMediaPaused(clipId, false);
                         });
        QObject::connect(eject, &QToolButton::clicked, this, [this, layer] { ejectLayer(layer); });
        playbackRow->addWidget(reverse);
        playbackRow->addWidget(pause);
        playbackRow->addWidget(play);
        playbackRow->addWidget(restart);
        playbackRow->addWidget(eject);
        playbackRow->addStretch();
        transport->addLayout(playbackRow);
    }

    auto applySpeedSetting = [this, layer, column](float speed, float multiplier,
                                                   bool speedChanged) {
        uint64_t id = 0;
        std::string sourceId;
        core::json snapshot;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
            auto& clips = comp_.layers[layer].clips;
            if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                return;
            core::Clip& c = *clips[column];
            if (speedChanged)
                c.speed = std::clamp(speed, 0.01f, 4.0f);
            else
                c.bpm_multiplier = std::clamp(multiplier, 0.0f, 2.0f);
            id = c.id;
            sourceId = c.source.value("id", std::string());
            if (c.source.contains("settings") && c.source["settings"].is_object())
                snapshot = c.source["settings"];
            snapshot["speed_percent"] = core::clipSpeedPercent(c, comp_.bpm);
            if (sourceId == "rona_nodes") snapshot["bpm"] = comp_.bpm;
            snapshot["looping"] = c.play_mode == core::PlayMode::Loop && c.direction == 0 &&
                                  (c.transport_mode == 0 || c.transport_mode == 1) &&
                                  c.beat_loop == 0;
            snapshot["clear_on_media_end"] = false;
            c.source["settings"] = snapshot;
            bpmRateTokens_.erase(id);
            if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
                previewCell_->second == static_cast<size_t>(column))
                mix_.preview.clip = c;
        }
        const int token = ++speedTokens_[id];
        QTimer::singleShot(140, this, [this, id, sourceId, snapshot, token] {
            const auto active = speedTokens_.find(id);
            if (active == speedTokens_.end() || active->second != token) return;
            render::SourceUpdate update;
            update.clip_id = id;
            update.id = sourceId;
            update.settings = snapshot;
            render::sendSourceUpdate(mix_, std::move(update));
        });
    };

    {
        CompactRow speedRow = addCompactRow(
            transport, QStringLiteral("Speed"), clip.speed, 0.01, 2.0, 0.01, QString(), true,
            [applySpeedSetting, clip](double value) {
                applySpeedSetting(static_cast<float>(value), clip.bpm_multiplier, true);
            });
        speedRow.row->setVisible(clip.transport_mode == 0);

        CompactRow bpmRow = addCompactRow(
            transport, QStringLiteral("Multiplier"), clip.bpm_multiplier, 0.0, 2.0, 0.01,
            QString(), true, [applySpeedSetting, clip](double value) {
                applySpeedSetting(clip.speed, static_cast<float>(value), false);
            });
        bpmRow.row->setVisible(clip.transport_mode == 1);

        auto* durationWrap = new QWidget(clipBody_);
        auto* grid = new QGridLayout(durationWrap);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(4);
        grid->setVerticalSpacing(0);
        auto* label = new QLabel(QStringLiteral("Duration"), durationWrap);
        label->setFixedWidth(64);
        ui::applyStoredStyle(label, QStringLiteral("color:#8E8E93;font-size:10px;"));
        const double beatSecondsAtBuild = core::clipBeatSeconds(clip, comp_.bpm);
        auto durationText = [beatSecondsAtBuild](double seconds) {
            if (beatSecondsAtBuild > 1e-6)
                return QStringLiteral("%1 s \u00b7 %2 bt")
                    .arg(seconds, 0, 'f', 2)
                    .arg(seconds / beatSecondsAtBuild, 0, 'f', 2);
            return QStringLiteral("%1 s").arg(seconds, 0, 'f', 2);
        };
        auto* valueLabel = new QLabel(durationText(trimOut - trimIn), durationWrap);
        valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        valueLabel->setFixedWidth(94);
        valueLabel->setToolTip(QStringLiteral(
            "Loop length in seconds and in beats at the current project BPM"));
        ui::applyStoredStyle(valueLabel, QStringLiteral("color:#E8E8EC;font-size:10px;"));
        auto* minus = compactButton(durationWrap, QStringLiteral("\u2212"),
                                    QStringLiteral("Shorter (one snap step when BPM snap is on)"),
                                    smallButtonStyle);
        auto* plus = compactButton(durationWrap, QStringLiteral("+"),
                                   QStringLiteral("Longer (one snap step when BPM snap is on)"),
                                   smallButtonStyle);
        auto* half = compactButton(durationWrap, QStringLiteral("/2"),
                                   QStringLiteral("Halve duration"), smallButtonStyle);
        half->setFixedSize(24, 16);
        auto* twice = compactButton(durationWrap, QStringLiteral("x2"),
                                    QStringLiteral("Double duration"), smallButtonStyle);
        twice->setFixedSize(24, 16);
        grid->addWidget(label, 0, 0);
        grid->addWidget(valueLabel, 0, 1);
        grid->addWidget(minus, 0, 2);
        grid->addWidget(plus, 0, 3);
        grid->addWidget(half, 0, 4);
        grid->addWidget(twice, 0, 5);
        grid->setColumnStretch(6, 1);
        auto currentDuration = std::make_shared<double>(trimOut - trimIn);
        auto applyDuration = [this, updateClipProps, valueLabel, trimIn, duration,
                              secondsText, currentDuration, durationText, beatSecondsAtBuild,
                              pushEngineLoopRange](double seconds) {
            const double maxDur = std::max(0.05, duration - trimIn);
            double next = std::clamp(seconds, 0.05, maxDur);
            if (trimBpmSnap_ && trimSnapBeats_ > 0.0 && beatSecondsAtBuild > 1e-6) {
                // Keep the loop an exact number of beats: round the requested length to the
                // nearest whole grid step from In (duration buttons step by one grid too).
                const double gridSec = trimSnapBeats_ * beatSecondsAtBuild;
                const double minSteps = std::max(1.0, std::ceil(0.05 / gridSec));
                double steps = std::max(minSteps, std::round((next - trimIn) / gridSec));
                while (steps > minSteps && trimIn + steps * gridSec > duration + 1e-9)
                    steps -= 1.0;
                const double snapped = trimIn + steps * gridSec;
                if (snapped <= maxDur + 1e-9) next = snapped;
            }
            next = std::clamp(next, 0.05, maxDur);
            *currentDuration = std::max(0.0, next - trimIn);
            updateClipProps([next, trimIn](core::Clip& c) {
                c.out_point = static_cast<float>(next);
                c.duration = static_cast<float>(next);
                if (c.cue_point >= 0.0f)
                    c.cue_point = static_cast<float>(
                        std::clamp(static_cast<double>(c.cue_point), trimIn, next));
            });
            valueLabel->setText(durationText(*currentDuration));
            if (clipTrimBar_) clipTrimBar_->setRange(trimIn, next);
            pushEngineLoopRange(trimIn, next);
        };
        auto durationStep = [this, beatSecondsAtBuild]() {
            if (trimBpmSnap_ && trimSnapBeats_ > 0.0 && beatSecondsAtBuild > 1e-6)
                return trimSnapBeats_ * beatSecondsAtBuild;
            return 0.5;
        };
        QObject::connect(minus, &QToolButton::clicked, durationWrap,
                         [applyDuration, currentDuration, trimIn, durationStep] {
                             applyDuration(trimIn + *currentDuration - durationStep());
                         });
        QObject::connect(plus, &QToolButton::clicked, durationWrap,
                         [applyDuration, currentDuration, trimIn, durationStep] {
                             applyDuration(trimIn + *currentDuration + durationStep());
                         });
        QObject::connect(half, &QToolButton::clicked, durationWrap,
                         [applyDuration, currentDuration, trimIn] {
                             applyDuration(trimIn + *currentDuration * 0.5);
                         });
        QObject::connect(twice, &QToolButton::clicked, durationWrap,
                         [applyDuration, currentDuration, trimIn] {
                             applyDuration(trimIn + *currentDuration * 2.0);
                         });
        transport->addWidget(durationWrap);
    }
    // --- cue points ----------------------------------------------------------
    {
        auto* cueSection = addSection(QStringLiteral("Cue Points"), false);
        auto* strip = new CueStrip(cueSection->bodyWidget());
        strip->setCues(clip.cue_points);
        auto mutateCues = [this, updateClipProps, strip, layer, column](
                              const std::function<void(std::vector<float>&)>& change) {
            std::vector<float> cues;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const auto& clips = comp_.layers[layer].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                    return;
                cues = clips[column]->cue_points;
            }
            change(cues);
            std::sort(cues.begin(), cues.end());
            updateClipProps([cues](core::Clip& c) { c.cue_points = cues; });
            strip->setCues(cues);
            if (clipTrimBar_) clipTrimBar_->setCuePoints(cues);
        };
        auto cueAt = [this, layer, column](int slot, double& seconds) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return false;
            const auto& clips = comp_.layers[layer].clips;
            if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                return false;
            const auto& cues = clips[column]->cue_points;
            if (slot < 0 || slot >= static_cast<int>(cues.size())) return false;
            seconds = cues[static_cast<size_t>(slot)];
            return true;
        };
        strip->onSet = [this, clipId, duration, mutateCues](int) {
            const double seconds = std::clamp(clipMediaPosition(clipId), 0.0, duration);
            mutateCues([seconds](std::vector<float>& cues) {
                for (float cue : cues)
                    if (std::fabs(static_cast<double>(cue) - seconds) < 0.2) return;
                cues.push_back(static_cast<float>(seconds));
            });
        };
        strip->onSelect = [this, clipId, cueAt](int slot) {
            double seconds = 0.0;
            if (cueAt(slot, seconds)) seekClipMedia(clipId, seconds);
        };
        strip->onTrigger = [this, layer, column, clipId, cueAt,
                            updateClipProps](int slot) {
            double seconds = 0.0;
            if (!cueAt(slot, seconds)) return;
            updateClipProps([seconds](core::Clip& c) {
                c.direction = 0;
                c.playhead = seconds;
            });
            bool active = false;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                active = layer >= 0 && layer < static_cast<int>(mix_.layers.size()) &&
                         render::runtimeActiveInDeck(mix_.layers[layer], comp_.current_deck,
                                                     static_cast<size_t>(column));
                if (!active) applyTriggerLocked(layer, column);
            }
            syncResolumeLink();
            // The renderer creates the source on the next frame; give it a moment before
            // seeking, otherwise the seek would land on the previous object.
            auto jump = [this, clipId, seconds] {
                seekClipMedia(clipId, seconds);
                setClipMediaPaused(clipId, false);
            };
            if (active)
                jump();
            else
                QTimer::singleShot(160, this, jump);
            setStatusNotice(QStringLiteral("Trigger cue %1").arg(slot + 1), 1.2);
        };
        strip->onRemove = [mutateCues](int slot) {
            mutateCues([slot](std::vector<float>& cues) {
                if (slot >= 0 && slot < static_cast<int>(cues.size()))
                    cues.erase(cues.begin() + slot);
            });
        };
        cueSection->body()->addWidget(strip);
    }
    // --- transition ----------------------------------------------------------
    {
        auto* section = addSection(QStringLiteral("Transition"), false);
        QVBoxLayout* body = section->body();
        auto* blend = new QComboBox(clipBody_);
        blend->addItem(QStringLiteral("Layer Determined"));
        int blendIndex = 0;
        for (int i = 0; i < kClipBlendCount; ++i) {
            blend->addItem(QString::fromLatin1(kClipBlends[i].label));
            if (clip.transition_blend && *clip.transition_blend == kClipBlends[i].mode)
                blendIndex = i + 1;
        }
        blend->setCurrentIndex(blendIndex);
        QObject::connect(blend, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                         [updateClipProps](int index) {
                             updateClipProps([index](core::Clip& c) {
                                 if (index <= 0)
                                     c.transition_blend.reset();
                                 else
                                     c.transition_blend =
                                         kClipBlends[std::min(index - 1, kClipBlendCount - 1)]
                                             .mode;
                             });
                         });
        auto* blendRow = new QHBoxLayout();
        auto* blendLabel = new QLabel(QStringLiteral("Blend Mode"), clipBody_);
        blendLabel->setFixedWidth(64);
        ui::applyStoredStyle(blendLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        blendRow->addWidget(blendLabel);
        blendRow->addWidget(blend, 1);
        body->addLayout(blendRow);

        auto* durationWrap = new QWidget(clipBody_);
        auto* grid = new QGridLayout(durationWrap);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(4);
        grid->setVerticalSpacing(0);
        auto* label = new QLabel(QStringLiteral("Duration"), durationWrap);
        label->setFixedWidth(64);
        ui::applyStoredStyle(label, QStringLiteral("color:#8E8E93;font-size:10px;"));
        const bool layerDefault = clip.transition_secs < 0.0f;
        auto* valueLabel =
            new QLabel(secondsText(layerDefault ? 0.0 : clip.transition_secs), durationWrap);
        valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        valueLabel->setFixedWidth(56);
        ui::applyStoredStyle(valueLabel, QStringLiteral("color:#E8E8EC;font-size:10px;"));
        auto* minus = compactButton(durationWrap, QStringLiteral("\u2212"),
                                    QStringLiteral("Shorter"), smallButtonStyle);
        auto* plus = compactButton(durationWrap, QStringLiteral("+"),
                                   QStringLiteral("Longer"), smallButtonStyle);
        auto* half = compactButton(durationWrap, QStringLiteral("/2"), QStringLiteral("Halve"),
                                   smallButtonStyle);
        half->setFixedSize(24, 16);
        auto* twice = compactButton(durationWrap, QStringLiteral("x2"), QStringLiteral("Double"),
                                    smallButtonStyle);
        twice->setFixedSize(24, 16);
        auto* layerBox = new QCheckBox(QStringLiteral("Layer Determined"), durationWrap);
        layerBox->setChecked(layerDefault);
        grid->addWidget(label, 0, 0);
        grid->addWidget(valueLabel, 0, 1);
        grid->addWidget(minus, 0, 2);
        grid->addWidget(plus, 0, 3);
        grid->addWidget(half, 0, 4);
        grid->addWidget(twice, 0, 5);
        grid->addWidget(layerBox, 0, 6);
        grid->setColumnStretch(7, 1);
        auto current = std::make_shared<double>(layerDefault ? 0.0 : clip.transition_secs);
        auto writeDuration = [updateClipProps, valueLabel, current, layerBox, secondsText](double value) {
            const double next = std::clamp(value, 0.0, 10.0);
            *current = next;
            const QSignalBlocker block(layerBox);
            layerBox->setChecked(false);
            updateClipProps([next](core::Clip& c) {
                c.transition_secs = static_cast<float>(next);
            });
            valueLabel->setText(secondsText(next));
        };
        QObject::connect(layerBox, &QCheckBox::toggled, durationWrap,
                         [updateClipProps, valueLabel, current, secondsText](bool on) {
                             if (on) {
                                 updateClipProps([](core::Clip& c) {
                                     c.transition_secs = -1.0f;
                                 });
                                 valueLabel->setText(secondsText(0.0));
                             } else {
                                 const double next = std::clamp(*current, 0.0, 10.0);
                                 updateClipProps([next](core::Clip& c) {
                                     c.transition_secs = static_cast<float>(next);
                                 });
                                 valueLabel->setText(secondsText(next));
                             }
                         });
        QObject::connect(minus, &QToolButton::clicked, durationWrap,
                         [writeDuration, current] { writeDuration(*current - 0.05); });
        QObject::connect(plus, &QToolButton::clicked, durationWrap,
                         [writeDuration, current] { writeDuration(*current + 0.05); });
        QObject::connect(half, &QToolButton::clicked, durationWrap,
                         [writeDuration, current] { writeDuration(*current * 0.5); });
        QObject::connect(twice, &QToolButton::clicked, durationWrap,
                         [writeDuration, current] { writeDuration(*current * 2.0); });
        body->addWidget(durationWrap);
    }
    // --- audio card ----------------------------------------------------------
    {
        const bool isMono = (ui::currentThemeId() == QStringLiteral("rona_monochrome"));
        const QColor waveColor = isMono ? ui::themedColor("#D8D8DE") : ui::token("fader.audio").lighter(145);
        const QPixmap wave = waveformPixmap(fileName, 58, 36, waveColor);
        const QString audioCardBg = isMono ? QStringLiteral("#26262A")
                                           : ui::token("fader.audio").darker(230).name();
        const QString audioCardBorder = isMono ? QStringLiteral("#36363C")
                                               : ui::token("fader.audio").darker(310).name();
        const QString audioCardText = isMono ? QStringLiteral("#EAEAEF") : QStringLiteral("#FFD9E8");
        auto* card = new SourceCard(
            audioCardBg, audioCardBorder,
            audioCardText, fileName,
            QStringLiteral("FFMPEG Audio Decoder, 48.000kHz, Stereo"),
            QStringLiteral("%1, %2 BPM")
                .arg(timecode(duration))
                .arg(clock_.bpm(), 0, 'f', 2),
            wave, clipBody_);
        const std::string key = "media:Audio";
        const auto stored = inspectorSectionOpen_.find(key);
        card->setOpen(stored == inspectorSectionOpen_.end() ? true : stored->second);
        card->setOnToggle([this, key](bool open) { inspectorSectionOpen_[key] = open; });
        card->setOnClose([this, updateClipProps, clip] {
            updateClipProps([volume = clip.volume_db](core::Clip& c) {
                c.volume_db = volume <= -59.0f ? 0.0f : -60.0f;
            });
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
        });
        clipForm_->addWidget(card);
        QVBoxLayout* body = card->body();
        addCompactRow(body, QStringLiteral("Volume"), clip.volume_db, -60.0, 12.0, 1.0,
                      QStringLiteral(" dB"), true, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.volume_db = static_cast<float>(value);
                          });
                      });
        addCompactRow(body, QStringLiteral("Pan"), clip.pan * 100.0, -100.0, 100.0, 1.0,
                      QString(), true, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.pan = static_cast<float>(value / 100.0);
                          });
                      });
    }
    // --- video card ----------------------------------------------------------
    if (!audioOnly) {
        const QPixmap thumb = [this, clip] {
            const auto found = thumbs_.find(clip.id);
            return found == thumbs_.end() ? QPixmap() : found->second;
        }();
        const int shownWidth = clip.width > 0 ? clip.width : static_cast<int>(comp_.width);
        const int shownHeight = clip.height > 0 ? clip.height : static_cast<int>(comp_.height);
        auto* card = new SourceCard(
            QString::fromLatin1(resolume::kSection),
            QString::fromLatin1(resolume::kSectionBorder),
            QString::fromLatin1(resolume::kSectionText), fileName,
            QStringLiteral("MF H264, %1x%2").arg(shownWidth).arg(shownHeight),
            timecode(duration), thumb, clipBody_);
        const std::string key = "media:Video";
        const auto stored = inspectorSectionOpen_.find(key);
        card->setOpen(stored == inspectorSectionOpen_.end() ? true : stored->second);
        card->setOnToggle([this, key](bool open) { inspectorSectionOpen_[key] = open; });

        auto addChannelButton = [&](const QString& text, const QColor& color, int index) {
            auto* button = new QToolButton(card);
            button->setText(text);
            button->setCheckable(true);
            button->setChecked(clip.channels[static_cast<size_t>(index)]);
            button->setFixedSize(16, 16);
            button->setCursor(Qt::PointingHandCursor);
            button->setStyleSheet(
                QStringLiteral("QToolButton{border:1px solid #2A2A2E;border-radius:2px;"
                               "background:#101012;color:%1;font-size:9px;font-weight:700;"
                               "padding:0;}"
                               "QToolButton:checked{border-color:%1;color:%1;"
                               "background:#17302B;}")
                    .arg(color.name()));
            QObject::connect(button, &QToolButton::toggled, this,
                             [updateClipProps, index](bool on) {
                                 updateClipProps([on, index](core::Clip& c) {
                                     c.channels[static_cast<size_t>(index)] = on;
                                 });
                             });
            card->addHeaderWidget(button);
        };
        addChannelButton(QStringLiteral("R"), ui::themedColor("#FF6E6E"), 0);
        addChannelButton(QStringLiteral("G"), ui::themedColor("#80FFD2"), 1);
        addChannelButton(QStringLiteral("B"), ui::themedColor("#6EA8FF"), 2);

        // Resolume's diagonal-arrow "fit" button, right of the R/G/B toggles: clears the
        // manual box/scale/position so the clip sits in the canvas by the Fit mode.
        auto* fit = new QToolButton(card);
        fit->setToolTip(QStringLiteral("Fit clip to canvas"));
        fit->setFixedSize(18, 18);
        fit->setCursor(Qt::PointingHandCursor);
        {
            QPixmap icon(16, 16);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(QPen(ui::themedColor("#C8C8CC"), 1.6));
            painter.drawLine(QPointF(3.5, 12.5), QPointF(12.5, 3.5));
            painter.drawLine(QPointF(12.5, 3.5), QPointF(8.0, 3.5));
            painter.drawLine(QPointF(12.5, 3.5), QPointF(12.5, 8.0));
            painter.drawLine(QPointF(3.5, 12.5), QPointF(8.0, 12.5));
            painter.drawLine(QPointF(3.5, 12.5), QPointF(3.5, 8.0));
            fit->setIcon(QIcon(icon));
            fit->setIconSize(QSize(14, 14));
        }
        ui::applyStoredStyle(fit, QStringLiteral(
            "QToolButton{border:none;background:transparent;padding:0;}"
            "QToolButton:hover{background:#2A4A38;border-radius:3px;}"));
        QObject::connect(fit, &QToolButton::clicked, this, [this, updateClipProps] {
            updateClipProps([](core::Clip& c) {
                c.resize_mode = 1; // Fit
                c.width = 0;
                c.height = 0;
                c.scale_x = 100.0f;
                c.scale_y = 100.0f;
                c.pos_x = 0.0f;
                c.pos_y = 0.0f;
                c.anchor_x = 0.0f;
                c.anchor_y = 0.0f;
                for (const char* key : {"transform/scale", "transform/scale_x", "transform/scale_y",
                                        "transform/pos_x", "transform/pos_y"}) {
                    const auto it = c.modulation.find(key);
                    if (it == c.modulation.end()) continue;
                    it->second.base = (std::strcmp(key, "transform/scale") == 0 ||
                                       std::strcmp(key, "transform/scale_x") == 0 ||
                                       std::strcmp(key, "transform/scale_y") == 0)
                                          ? 100.0f
                                          : 0.0f;
                }
            });
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
            setStatusNotice(QStringLiteral("Clip fit to canvas"), 2.0);
        });
        card->addHeaderWidget(fit);
        card->setOnClose([this, updateClipProps, clip] {
            updateClipProps([opacity = clip.opacity](core::Clip& c) {
                c.opacity = opacity <= 0.001f ? 1.0f : 0.0f;
            });
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
        });
        clipForm_->addWidget(card);
        QVBoxLayout* body = card->body();

        core::ModConfig opacityConfig;
        if (const auto it = clip.modulation.find("video/opacity");
            it != clip.modulation.end()) {
            opacityConfig = it->second;
        } else {
            opacityConfig.base = clip.opacity;
            opacityConfig.min = 0.0f;
            opacityConfig.max = 1.0f;
        }
        clipOpacitySlider_ = new ModSlider(clipBody_);
        clipOpacitySlider_->setLabel(QStringLiteral("Opacity"));
        clipOpacitySlider_->setRange(0.0f, 1.0f);
        clipOpacitySlider_->setDisplay(100.0f, QStringLiteral("%"));
        clipOpacitySlider_->setDefaultValue(1.0f);
        clipOpacitySlider_->setConfig(opacityConfig);
        clipOpacitySlider_->setOnChange([updateClipProps](const core::ModConfig& config) {
            updateClipProps([config](core::Clip& c) {
                c.opacity = config.base;
                c.modulation["video/opacity"] = config;
            });
        });
        body->addWidget(clipOpacitySlider_);

        addCompactRow(body, QStringLiteral("Width"), shownWidth, 0.0, 7680.0, 8.0, QString(),
                      false, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.width = static_cast<int>(std::lround(value));
                          });
                      });
        addCompactRow(body, QStringLiteral("Height"), shownHeight, 0.0, 4320.0, 8.0,
                      QString(), false, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.height = static_cast<int>(std::lround(value));
                          });
                      });

        auto* blend = new QComboBox(clipBody_);
        blend->addItem(QStringLiteral("Layer Determined"));
        int blendIndex = 0;
        for (int i = 0; i < kClipBlendCount; ++i) {
            blend->addItem(QString::fromLatin1(kClipBlends[i].label));
            if (clip.blend && *clip.blend == kClipBlends[i].mode) blendIndex = i + 1;
        }
        blend->setCurrentIndex(blendIndex);
        QObject::connect(blend, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                         [updateClipProps](int index) {
                             updateClipProps([index](core::Clip& c) {
                                 if (index <= 0)
                                     c.blend.reset();
                                 else
                                     c.blend =
                                         kClipBlends[std::min(index - 1, kClipBlendCount - 1)]
                                             .mode;
                             });
                         });
        auto* blendRow = new QHBoxLayout();
        auto* blendLabel = new QLabel(QStringLiteral("Blend Mode"), clipBody_);
        blendLabel->setFixedWidth(64);
        ui::applyStoredStyle(blendLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        blendRow->addWidget(blendLabel);
        blendRow->addWidget(blend, 1);
        body->addLayout(blendRow);
    }
    // --- transform: built into the Transform card of the unified effect pipeline below ---
    QWidget* transformContent = nullptr;
    QVBoxLayout* xform = nullptr;
    std::function<void()> resetTransformAction;
    if (!audioOnly) {
        transformContent = new QWidget(clipBody_);
        xform = new QVBoxLayout(transformContent);
        xform->setContentsMargins(0, 0, 0, 0);
        xform->setSpacing(3);
        resetTransformAction = [this, updateClipProps] {
            updateClipProps([](core::Clip& c) {
                c.pos_x = 0.0f;
                c.pos_y = 0.0f;
                c.scale_x = 100.0f;
                c.scale_y = 100.0f;
                c.rotation_z = 0.0f;
                c.anchor_x = 0.0f;
                c.anchor_y = 0.0f;
                for (const char* key : {"transform/pos_x", "transform/pos_y",
                                        "transform/scale", "transform/scale_x", "transform/scale_y",
                                        "transform/rotation"})
                    c.modulation.erase(key);
            });
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
        };

        auto makeTransform = [&](const QString& label, const std::string& key, float fallback,
                                 float minimum, float maximum, const QString& suffix,
                                 std::function<void(core::Clip&, float)> write) -> ModSlider* {
            core::ModConfig config;
            if (const auto it = clip.modulation.find(key); it != clip.modulation.end())
                config = it->second;
            else {
                config.base = fallback;
                config.min = minimum;
                config.max = maximum;
            }
            // A non-unit slider must default its modulation handles to the full parameter
            // range; ModConfig's 0..1 default would otherwise clamp the live value into a
            // tiny slice near zero (older saved projects are migrated here too).
            if (config.modMin == 0.0f && config.modMax == 1.0f &&
                (minimum != 0.0f || maximum != 1.0f)) {
                config.modMin = minimum;
                config.modMax = maximum;
            }
            auto* slider = new ModSlider(clipBody_);
            slider->setLabel(label);
            slider->setRange(minimum, maximum);
            slider->setDisplay(1.0f, suffix);
            slider->setDefaultValue(fallback);
            slider->setConfig(config);
            slider->setOnChange(
                [updateClipProps, key, write = std::move(write)](const core::ModConfig& c) {
                    updateClipProps([key, c, write](core::Clip& target) {
                        target.modulation[key] = c;
                        write(target, c.base);
                    });
                });
            xform->addWidget(slider);
            clipInputSliders_.emplace_back(key, slider);
            return slider;
        };
        makeTransform(QStringLiteral("Position X"), "transform/pos_x", clip.pos_x, -200.0f,
                      200.0f, QString(),
                      [](core::Clip& c, float value) { c.pos_x = value; });
        makeTransform(QStringLiteral("Position Y"), "transform/pos_y", clip.pos_y, -200.0f,
                      200.0f, QString(),
                      [](core::Clip& c, float value) { c.pos_y = value; });

        auto scaleMasterPtr = std::make_shared<QPointer<ModSlider>>();
        auto scaleWPtr = std::make_shared<QPointer<ModSlider>>();
        auto scaleHPtr = std::make_shared<QPointer<ModSlider>>();
        *scaleMasterPtr = makeTransform(
            QStringLiteral("Scale"), "transform/scale", clip.scale_x, 0.0f, 400.0f,
            QStringLiteral("%"), [scaleWPtr, scaleHPtr](core::Clip& c, float value) {
                c.scale_x = value;
                c.scale_y = value;
                if (auto it = c.modulation.find("transform/scale_x");
                    it != c.modulation.end()) {
                    it->second.base = value;
                }
                if (auto it = c.modulation.find("transform/scale_y");
                    it != c.modulation.end()) {
                    it->second.base = value;
                }
                if (*scaleWPtr) {
                    core::ModConfig cfg = (*scaleWPtr)->config();
                    cfg.base = value;
                    (*scaleWPtr)->setConfig(cfg);
                    (*scaleWPtr)->setEffective(value);
                }
                if (*scaleHPtr) {
                    core::ModConfig cfg = (*scaleHPtr)->config();
                    cfg.base = value;
                    (*scaleHPtr)->setConfig(cfg);
                    (*scaleHPtr)->setEffective(value);
                }
            });
        *scaleWPtr = makeTransform(
            QStringLiteral("Scale W"), "transform/scale_x", clip.scale_x, 0.0f, 400.0f,
            QStringLiteral("%"), [scaleMasterPtr](core::Clip& c, float value) {
                c.scale_x = value;
                if (auto it = c.modulation.find("transform/scale");
                    it != c.modulation.end()) {
                    it->second.base = value;
                }
                if (*scaleMasterPtr) {
                    core::ModConfig cfg = (*scaleMasterPtr)->config();
                    cfg.base = value;
                    (*scaleMasterPtr)->setConfig(cfg);
                    (*scaleMasterPtr)->setEffective(value);
                }
            });
        *scaleHPtr = makeTransform(QStringLiteral("Scale H"), "transform/scale_y",
                                   clip.scale_y, 0.0f, 400.0f, QStringLiteral("%"),
                                   [](core::Clip& c, float value) { c.scale_y = value; });
        makeTransform(QStringLiteral("Rotation"), "transform/rotation", clip.rotation_z,
                      -180.0f, 180.0f, QStringLiteral("\u00B0"),
                      [](core::Clip& c, float value) { c.rotation_z = value; });
        auto* anchorLabel = new QLabel(QStringLiteral("Anchor"), clipBody_);
        ui::applyStoredStyle(anchorLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        auto* anchorRow = new QHBoxLayout();
        anchorRow->addWidget(anchorLabel);
        anchorRow->addStretch();
        xform->addLayout(anchorRow);
        auto* anchorGrid = new QGridLayout();
        anchorGrid->setSpacing(2);
        struct AnchorButton {
            QToolButton* button = nullptr;
            int x = 0;
            int y = 0;
        };
        std::vector<AnchorButton> anchorButtons;
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                const int ax = col - 1;
                const int ay = row - 1;
                auto* button = new QToolButton(clipBody_);
                button->setCheckable(true);
                button->setFixedSize(22, 18);
                ui::applyStoredStyle(button, smallButtonStyle);
                button->setChecked(static_cast<int>(std::lround(clip.anchor_x)) == ax &&
                                   static_cast<int>(std::lround(clip.anchor_y)) == ay);
                QObject::connect(button, &QToolButton::clicked, this,
                                 [updateClipProps, ax, ay] {
                                     updateClipProps([ax, ay](core::Clip& c) {
                                         c.anchor_x = static_cast<float>(ax);
                                         c.anchor_y = static_cast<float>(ay);
                                     });
                                 });
                anchorGrid->addWidget(button, row, col);
                anchorButtons.push_back({button, ax, ay});
            }
        }
        for (const AnchorButton& entry : anchorButtons) {
            QObject::connect(entry.button, &QToolButton::clicked, this,
                             [anchorButtons, ax = entry.x, ay = entry.y] {
                                 for (const AnchorButton& other : anchorButtons)
                                     if (other.button)
                                         other.button->setChecked(other.x == ax &&
                                                                  other.y == ay);
                             });
        }
        auto* anchorWrap = new QWidget(clipBody_);
        auto* anchorLayout = new QHBoxLayout(anchorWrap);
        anchorLayout->setContentsMargins(0, 0, 0, 0);
        anchorLayout->addLayout(anchorGrid);
        anchorLayout->addStretch();
        xform->addWidget(anchorWrap);
    }
    // Unified clip pipeline stack: effect cards and the Transform card share one list, so
    // effects can be dragged above or below Transform (image -> mask -> transform -> ...).
    {
        auto* effectsSection = addSection(QStringLiteral("Effects"), true);
        QVBoxLayout* fxBody = effectsSection->body();
        auto editClipEffects =
            [updateClipProps](const std::function<void(std::vector<core::Effect>&)>& change) {
                updateClipProps([change](core::Clip& c) { change(c.effects); });
            };
        auto reorderClip = [updateClipProps](const std::vector<int>& order, int newPreCount) {
            updateClipProps([order, newPreCount](core::Clip& c) {
                std::vector<core::Effect> next;
                next.reserve(order.size());
                for (int i : order) {
                    if (i >= 0 && i < static_cast<int>(c.effects.size()))
                        next.push_back(c.effects[static_cast<size_t>(i)]);
                }
                c.effects = std::move(next);
                c.pre_transform_count =
                    std::clamp(newPreCount, 0, static_cast<int>(c.effects.size()));
            });
        };
        EffectStackTransform transformEntry;
        transformEntry.collapsed = transformStackCollapsed_;
        transformEntry.onCollapsedChanged = [this](bool collapsed) {
            transformStackCollapsed_ = collapsed;
        };
        if (xform && transformContent) {
            transformEntry.buildBody = [transformContent](QVBoxLayout* target) {
                target->addWidget(transformContent);
            };
            transformEntry.onReset = resetTransformAction;
        }
        auto removeClipEffect = [updateClipProps](int effectIndex) {
            updateClipProps([effectIndex](core::Clip& c) {
                if (effectIndex < 0 || effectIndex >= static_cast<int>(c.effects.size())) return;
                c.effects.erase(c.effects.begin() + effectIndex);
                // Removing an effect that ran before Transform keeps Transform in the same
                // relative spot among the remaining effects.
                if (effectIndex < c.pre_transform_count) --c.pre_transform_count;
                c.pre_transform_count =
                    std::clamp(c.pre_transform_count, 0, static_cast<int>(c.effects.size()));
            });
        };
        buildEffectScopeStack(
            clipBody_, fxBody, clip.effects, editClipEffects,
            [this] { rebuildInspector(); },
            [this] {
                setEffectScope(EffectScope::Clip);
                if (effectsDock_) showPanelDock(effectsDock_);
            },
            core::clipPreTransformCount(clip),
            transformEntry.buildBody ? &transformEntry : nullptr, reorderClip, removeClipEffect);
    }
    // --- advanced playback: folded by default, keeps the controls the compact Resolume
    // layout does not show (play mode, beat loop, pitch, calibration, resize, flips).
    {
        auto* section = addSection(QStringLiteral("Advanced"), false);
        QVBoxLayout* body = section->body();

        auto addComboRow = [this](QVBoxLayout* target, const QString& label,
                                  QComboBox* combo) {
            auto* row = new QHBoxLayout();
            row->setSpacing(4);
            auto* text = new QLabel(label, clipBody_);
            text->setFixedWidth(64);
            ui::applyStoredStyle(text, QStringLiteral("color:#8E8E93;font-size:10px;"));
            row->addWidget(text);
            row->addWidget(combo, 1);
            target->addLayout(row);
        };

        auto* playMode = new QComboBox(clipBody_);
        playMode->addItems({QStringLiteral("Loop"), QStringLiteral("Ping-Pong"),
                            QStringLiteral("Random"), QStringLiteral("Play once & hold"),
                            QStringLiteral("Play once & clear")});
        const int playIndex =
            clip.play_mode == core::PlayMode::Loop        ? 0
            : clip.play_mode == core::PlayMode::Bounce    ? 1
            : clip.play_mode == core::PlayMode::Random    ? 2
            : clip.play_mode == core::PlayMode::OnceHold  ? 3
            : 4;
        playMode->setCurrentIndex(playIndex);
        QObject::connect(playMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                         [updateClipProps](int index) {
                             updateClipProps([index](core::Clip& c) {
                                 c.play_mode = index == 0   ? core::PlayMode::Loop
                                               : index == 1 ? core::PlayMode::Bounce
                                               : index == 2 ? core::PlayMode::Random
                                               : index == 3 ? core::PlayMode::OnceHold
                                                            : core::PlayMode::OnceClear;
                             });
                         });
        addComboRow(body, QStringLiteral("Play mode"), playMode);

        auto* beatLoop = new QComboBox(clipBody_);
        beatLoop->addItems({QStringLiteral("Off"), QStringLiteral("1 beat"),
                            QStringLiteral("1/2"), QStringLiteral("1/4"),
                            QStringLiteral("1/8"), QStringLiteral("1/16")});
        beatLoop->setCurrentIndex(std::clamp(clip.beat_loop, 0, 5));
        QObject::connect(beatLoop, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                         [updateClipProps](int index) {
                             updateClipProps([index](core::Clip& c) {
                                 c.beat_loop = std::clamp(index, 0, 5);
                             });
                         });
        addComboRow(body, QStringLiteral("Beat loop"), beatLoop);

        auto* resize = new QComboBox(clipBody_);
        resize->addItems({QStringLiteral("Fill"), QStringLiteral("Fit"),
                          QStringLiteral("Stretch"), QStringLiteral("Original")});
        resize->setCurrentIndex(std::clamp(clip.resize_mode, 0, 3));
        QObject::connect(resize, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                         [updateClipProps](int index) {
                             updateClipProps(
                                 [index](core::Clip& c) { c.resize_mode = index; });
                         });
        addComboRow(body, QStringLiteral("Resize"), resize);

        auto* stretch = new QComboBox(clipBody_);
        stretch->addItems({QStringLiteral("Auto"), QStringLiteral("Off"),
                           QStringLiteral("Always")});
        stretch->setCurrentIndex(std::clamp(clip.stretch_mode, 0, 2));
        QObject::connect(stretch, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                         [updateClipProps](int index) {
                             updateClipProps([index](core::Clip& c) {
                                 c.stretch_mode = std::clamp(index, 0, 2);
                             });
                         });
        addComboRow(body, QStringLiteral("Stretch"), stretch);

        addCompactRow(body, QStringLiteral("Beats"), clip.beats, 1.0, 32.0, 1.0, QString(),
                      false, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.beats = static_cast<float>(value);
                          });
                      });
        addCompactRow(body, QStringLiteral("Pitch"), clip.pitch, 0.25, 4.0, 0.01, QString(),
                      true, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.pitch = static_cast<float>(value);
                          });
                      });
        addCompactRow(body, QStringLiteral("A/V offset"), clip.av_offset_ms, -200.0, 200.0,
                      1.0, QStringLiteral(" ms"), true, [updateClipProps](double value) {
                          updateClipProps([value](core::Clip& c) {
                              c.av_offset_ms = static_cast<float>(value);
                          });
                      });

        auto* flipRow = new QHBoxLayout();
        flipRow->setSpacing(8);
        auto* flipH = new QCheckBox(QStringLiteral("Flip H"), clipBody_);
        flipH->setChecked(clip.flip_h);
        QObject::connect(flipH, &QCheckBox::toggled, this, [updateClipProps](bool on) {
            updateClipProps([on](core::Clip& c) { c.flip_h = on; });
        });
        auto* flipV = new QCheckBox(QStringLiteral("Flip V"), clipBody_);
        flipV->setChecked(clip.flip_v);
        QObject::connect(flipV, &QCheckBox::toggled, this, [updateClipProps](bool on) {
            updateClipProps([on](core::Clip& c) { c.flip_v = on; });
        });
        flipRow->addWidget(flipH);
        flipRow->addWidget(flipV);
        flipRow->addStretch();
        body->addLayout(flipRow);
    }
    //Push collapsed headers/cards tightly to the top so collapsing sections does not
    // distribute the leftover viewport height as wide empty gaps between green headers.
    clipForm_->addStretch();
}


void MainWindow::rebuildInspector() {
    if (inspectorRebuildTimer_) inspectorRebuildTimer_->stop();
    // Only panels whose content depends on the selected layer/clip are refreshed here.
    // The mixer bus/effect lists are selection-independent and refresh on their own edits;
    // the MIDI/Audio editors only load/decode data while their dock is actually visible.
    if (inspectorLayerPanel_ != selectedLayer_) refreshLayerPanel();
    if (midiClipDock_ && midiClipDock_->isVisible()) refreshMidiClipPanel();
    if (audioClipDock_ && audioClipDock_->isVisible()) refreshAudioClipPanel();
    if (!clipForm_ || !clipSelection_) return;
    // Building the Clip inspector is expensive (media clips create hundreds of styled
    // controls). Never do it while its dock/tab is hidden; the visibility hook rebuilds it
    // lazily the moment the user opens the Clip tab.
    if (clipDock_ && !clipDock_->isVisible()) return;

    while (QLayoutItem* item = clipForm_->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            // Hidden immediately so an empty slot never shows the previous clip while
            // deleteLater drains.
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    // A control parented to the body but never placed in the form (one that only applies to
    // some sources) would float at the top-left corner and survive the rebuild, drawing over
    // the first section header. Sweep them here.
    const auto strays =
        clipBody_->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
    for (QWidget* stray : strays) {
        stray->hide();
        stray->deleteLater();
    }
    clipOpacitySlider_ = nullptr;
    clipSpeedSlider_ = nullptr;
    clipInputSliders_.clear();
    clipTrimBar_ = nullptr;
    clipInSpin_ = nullptr;
    clipOutSpin_ = nullptr;
    clipCueSpin_ = nullptr;
    clipPlayheadLabel_ = nullptr;
    clipMultiplierCombo_ = nullptr;
    clipPositionSlider_ = nullptr;
    clipCueCombo_ = nullptr;
    clipSelection_->setVisible(true);
    clipSelection_->setText(QStringLiteral("No clip selected"));

    if (!lastCell_) {
        inspectorClipId_ = 0;
        return;
    }
    const int layer = lastCell_->first;
    const int column = lastCell_->second;
    core::Clip clip;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) {
            inspectorClipId_ = 0;
            clipSelection_->setText(
                QStringLiteral("Empty slot. Double-click a source to fill it."));
            return;
        }
        clip = *clips[column];
    }

    const QString sourceId = QString::fromStdString(clip.source.value("id", std::string()));
    const QString type = QString::fromStdString(clip.source.value("type", std::string()));
    const QString kind = kindOf(clip.source);
    core::json settings = (clip.source.contains("settings") && clip.source["settings"].is_object())
                              ? clip.source["settings"]
                              : core::json::object();

    clipSelection_->setVisible(false);

    // Show the clip panel only when the selection actually changes; otherwise the inspector
    // rebuild (canvas change, autopilot refresh) would steal focus from another panel.
    const bool sameInspectorClip = (clip.id == inspectorClipId_);
    const int savedInspectorScroll =
        (sameInspectorClip && clipScroll_) ? clipScroll_->verticalScrollBar()->value() : 0;
    if (!sameInspectorClip) {
        inspectorClipId_ = clip.id;
        transformStackCollapsed_ = false;
    }

    auto addRow = [this](QVBoxLayout* target, const QString& label, QWidget* widget) {
        auto* row = new QHBoxLayout();
        auto* text = new QLabel(label, clipBody_);
        text->setFixedWidth(76);
        ui::applyStoredStyle(text, QStringLiteral("color:#8E8E93;font-size:10px;"));
        row->addWidget(text);
        row->addWidget(widget, 1);
        target->addLayout(row);
    };

    auto addSection = [this](const QString& title, bool openByDefault = false) {
        auto* section = new InspectorSection(title, clipBody_);
        const std::string key = title.toStdString();
        const auto stored = inspectorSectionOpen_.find(key);
        // Sections stay folded unless the user opened them; the source section is the one
        // exception because it holds everything a clip actually is.
        section->setOpen(stored == inspectorSectionOpen_.end() ? openByDefault
                                                               : stored->second);
        section->setToggleCallback(
            [this, key](bool open) { inspectorSectionOpen_[key] = open; });
        clipForm_->addWidget(section);
        return section;
    };
    auto addNote = [this](QVBoxLayout* target, const QString& text) {
        auto* note = new QLabel(text, clipBody_);
        note->setWordWrap(true);
        ui::applyStoredStyle(note, QStringLiteral("color:#6E6E73;font-size:10px;"));
        target->addWidget(note);
    };

    /// Writes one or more source settings in a single update. A browser source destroys and
    /// recreates its page whenever `url` or `css` changes, so two updates in a row would
    /// load the page twice and flash the old one in between.
    auto applyValues = [this, layer, column](const core::json& values) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        core::Clip& clip = *clips[column];
        if (!clip.source.contains("settings") || !clip.source["settings"].is_object())
            clip.source["settings"] = core::json::object();
        core::json& settings = clip.source["settings"];
        const std::string id = clip.source.value("id", std::string());
        const std::string type = clip.source.value("type", std::string());
        const bool media = id == "ffmpeg_source" || id == "vlc_source" || type == "video";

        if (media && settings.empty()) {
            settings["is_local_file"] = true;
            settings["local_file"] = clip.source.value("path", std::string());
            settings["hw_decode"] = true;
            settings["restart_on_activate"] = false;
        } else if (type == "image" && settings.empty()) {
            settings["file"] = clip.source.value("path", std::string());
            settings["unload"] = false;
        }
        if (values.is_object())
            for (const auto& [key, value] : values.items()) settings[key] = value;
        if (media) {
            // Keep the stored transport flags in sync with the clip's play mode so a
            // later settings update cannot silently re-enable looping or clear the frame.
            settings["looping"] = clip.play_mode == core::PlayMode::Loop &&
                                  clip.direction == 0 &&
                                  (clip.transport_mode == 0 || clip.transport_mode == 1) &&
                                  clip.beat_loop == 0;
            settings["clear_on_media_end"] = false;
            if (id == "ffmpeg_source" || type == "video") {
                settings["is_local_file"] = true;
                settings["speed_percent"] = core::clipSpeedPercent(clip, comp_.bpm);
            }
        }
        render::SourceUpdate update;
        update.clip_id = clip.id;
        update.id = id;
        update.settings = settings;
        render::sendSourceUpdate(mix_, std::move(update));
    };
    auto applySetting = [applyValues](const std::string& key, const core::json& value) {
        applyValues(core::json{{key, value}});
    };

    /// Property edits (opacity, size, blend, transition) must not restart media or bump
    /// the preview generation; the renderer reads them every frame.
    auto updateClipProps = [this, layer,
                            column](const std::function<void(core::Clip&)>& change) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        change(*clips[column]);
        if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
            previewCell_->second == static_cast<size_t>(column)) {
            mix_.preview.clip = *clips[column];
        }
    };

    // These three are copied into popups that outlive this function, so they capture by
    // value only (the clip and its settings are snapshots; the writers re-read the clip).
    auto addBool = [this, settings, applySetting](QVBoxLayout* target, const QString& label,
                                                  const std::string& key, bool fallback) {
        auto* box = new QCheckBox(label, clipBody_);
        box->setChecked(settings.value(key, fallback));
        connect(box, &QCheckBox::toggled, this, [applySetting, key](bool on) {
            applySetting(key, on);
        });
        target->addWidget(box);
    };

    auto addInt = [this, settings, applySetting, addRow](QVBoxLayout* target,
                                                         const QString& label,
                                                         const std::string& key, int fallback,
                                                         int min, int max) {
        auto* spin = new QSpinBox(clipBody_);
        spin->setRange(min, max);
        spin->setValue(settings.value(key, fallback));
        connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [applySetting, key](int value) { applySetting(key, value); });
        addRow(target, label, spin);
    };

    auto addText = [this, settings, applySetting, addRow](QVBoxLayout* target,
                                                          const QString& label,
                                                          const std::string& key,
                                                          const QString& fallback) {
        auto* edit = new QLineEdit(
            QString::fromStdString(settings.value(key, fallback.toStdString())), clipBody_);
        connect(edit, &QLineEdit::editingFinished, this, [applySetting, key, edit] {
            applySetting(key, edit->text().toStdString());
        });
        addRow(target, label, edit);
    };

    auto addPatch = [&](QVBoxLayout* target, const QString& label, const QString& filter,
                        auto apply) {
        auto* button = new QPushButton(label, clipBody_);
        button->setMinimumHeight(27);
        ui::applyStoredStyle(button, QStringLiteral(
            "QPushButton{background:#132320;border:1px solid #80FFD2;border-radius:4px;"
            "color:#80FFD2;font-weight:600;}"
            "QPushButton:hover{background:#17302B;}"));
        connect(button, &QPushButton::clicked, this, [this, filter, apply] {
            const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Patch file"),
                                                              QString(), filter);
            if (!file.isEmpty()) apply(file);
        });
        target->addWidget(button);
        return button;
    };

    const bool mediaClip = sourceId == QStringLiteral("ffmpeg_source") ||
                           sourceId == QStringLiteral("vlc_source") ||
                           type == QStringLiteral("video");
    const QString mediaPath =
        mediaClip ? QString::fromStdString(settings.value(
                        "local_file", clip.source.value("path", std::string())))
                  : QString();
    const bool audioOnly = mediaClip && isAudioFile(mediaPath);

    // Media clips get the Resolume panel: transport, cue points, transition and the
    // Audio/Video source cards. Everything else keeps the generic source inspector.
    if (mediaClip) {
        buildMediaClipPanel(layer, column, clip, settings, audioOnly, updateClipProps);
        if (clip.clip_graph) {
            auto* editNodes = new QPushButton(QStringLiteral("Edit Nodes..."), clipBody_);
            editNodes->setToolTip(
                QStringLiteral("Open this clip's node-composition graph in the Node Editor"));
            ui::applyStoredStyle(editNodes, QStringLiteral(
                "QPushButton{background:#132320;border:1px solid #80FFD2;border-radius:4px;"
                "color:#80FFD2;font-weight:600;padding:5px;}"
                "QPushButton:hover{background:#17302B;}"));
            connect(editNodes, &QPushButton::clicked, this,
                    [this, layer, column] { openNodeEditor(layer, column); });
            clipForm_->insertWidget(std::max(0, clipForm_->count() - 1), editNodes);
        }
        for (QWidget* widget : clipBody_->findChildren<QWidget*>())
            widget->installEventFilter(this);
        if (clipScroll_) {
            QTimer::singleShot(0, this, [this, savedInspectorScroll] {
                if (clipScroll_) clipScroll_->verticalScrollBar()->setValue(savedInspectorScroll);
            });
        }
        return;
    }

    // Compact header: what is selected, at a glance. The section headers below stay
    // collapsed until opened, so without this the tab looked empty.
    {
        auto* summary = new QWidget(clipBody_);
        ui::applyStoredStyle(summary, QStringLiteral(
            "QWidget{background:transparent;border-bottom:1px solid #232326;}"));
        auto* summaryLayout = new QVBoxLayout(summary);
        summaryLayout->setContentsMargins(2, 0, 2, 5);
        summaryLayout->setSpacing(1);
        auto* nameLabel = new QLabel(
            clip.name.empty() ? QStringLiteral("Untitled clip")
                              : QString::fromStdString(clip.name),
            summary);
        ui::applyStoredStyle(nameLabel, QStringLiteral("color:#E8E8EC;font-size:12px;font-weight:600;"));
        nameLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        summaryLayout->addWidget(nameLabel);
        const QString sourceLabel = sourceTypeLabel(clip.source);
        const QString clipName =
            clip.name.empty() ? QString() : QString::fromStdString(clip.name);
        QString meta = QStringLiteral("Layer %1 Â· Column %2").arg(layer + 1).arg(column + 1);
        if (!sourceLabel.isEmpty() && sourceLabel.compare(clipName, Qt::CaseInsensitive) != 0)
            meta += QStringLiteral(" Â· ") + sourceLabel;
        auto* metaLabel = new QLabel(meta, summary);
        ui::applyStoredStyle(metaLabel, QStringLiteral("color:#6E6E73;font-size:10px;"));
        summaryLayout->addWidget(metaLabel);
        clipForm_->addWidget(summary);
    }

    // Requested order: Source, Transport, Transform. Trigger and Autopilot live on the
    // grid/column controls, not in the clip panel.
    InspectorSection* sourceSection = addSection(
        mediaClip ? (audioOnly ? QStringLiteral("Audio") : QStringLiteral("Video"))
                  : QStringLiteral("Source"),
        true);
    QVBoxLayout* src = sourceSection->body();
    // Node parameters pinned in the editor show up here, so they can be edited and
    // modulated from the clip panel without opening the Node Editor.
    InspectorSection* paramSection = addSection(QStringLiteral("Parameters"), false);
    paramSection->setVisible(false);
    QVBoxLayout* paramBody = paramSection->body();

    // The Transform controls are built into the Transform card of the unified effect stack
    // below, so effects and Transform share one drag-reorderable pipeline.
    QWidget* transformContent = nullptr;
    QVBoxLayout* xform = nullptr;
    std::function<void()> resetTransformAction;
    if (!audioOnly) {
        transformContent = new QWidget(clipBody_);
        xform = new QVBoxLayout(transformContent);
        xform->setContentsMargins(0, 0, 0, 0);
        xform->setSpacing(3);
        resetTransformAction = [this, updateClipProps] {
            updateClipProps([](core::Clip& c) {
                c.pos_x = 0.0f;
                c.pos_y = 0.0f;
                c.scale_x = 100.0f;
                c.scale_y = 100.0f;
                c.rotation_z = 0.0f;
                c.anchor_x = 0.0f;
                c.anchor_y = 0.0f;
                for (const char* key : {"transform/pos_x", "transform/pos_y",
                                        "transform/scale", "transform/scale_x", "transform/scale_y",
                                        "transform/rotation"})
                    c.modulation.erase(key);
            });
            QTimer::singleShot(0, this, [this] { rebuildInspector(); });
        };
    }

    InspectorSection* effectsSection = addSection(QStringLiteral("Effects"), true);
    QVBoxLayout* fxBody = effectsSection->body();
    {
        auto editClipEffects =
            [updateClipProps](const std::function<void(std::vector<core::Effect>&)>& change) {
                updateClipProps([change](core::Clip& c) { change(c.effects); });
            };
        auto reorderClip = [updateClipProps](const std::vector<int>& order, int newPreCount) {
            updateClipProps([order, newPreCount](core::Clip& c) {
                std::vector<core::Effect> next;
                next.reserve(order.size());
                for (int i : order) {
                    if (i >= 0 && i < static_cast<int>(c.effects.size()))
                        next.push_back(c.effects[static_cast<size_t>(i)]);
                }
                c.effects = std::move(next);
                c.pre_transform_count =
                    std::clamp(newPreCount, 0, static_cast<int>(c.effects.size()));
            });
        };
        EffectStackTransform transformEntry;
        transformEntry.collapsed = transformStackCollapsed_;
        transformEntry.onCollapsedChanged = [this](bool collapsed) {
            transformStackCollapsed_ = collapsed;
        };
        if (xform && transformContent) {
            transformEntry.buildBody = [transformContent](QVBoxLayout* target) {
                target->addWidget(transformContent);
            };
            transformEntry.onReset = resetTransformAction;
        }
        auto removeClipEffect = [updateClipProps](int effectIndex) {
            updateClipProps([effectIndex](core::Clip& c) {
                if (effectIndex < 0 || effectIndex >= static_cast<int>(c.effects.size())) return;
                c.effects.erase(c.effects.begin() + effectIndex);
                if (effectIndex < c.pre_transform_count) --c.pre_transform_count;
                c.pre_transform_count =
                    std::clamp(c.pre_transform_count, 0, static_cast<int>(c.effects.size()));
            });
        };
        buildEffectScopeStack(
            clipBody_, fxBody, clip.effects, editClipEffects,
            [this] { rebuildInspector(); },
            [this] {
                setEffectScope(EffectScope::Clip);
                if (effectsDock_) showPanelDock(effectsDock_);
            },
            core::clipPreTransformCount(clip),
            transformEntry.buildBody ? &transformEntry : nullptr, reorderClip, removeClipEffect);
    }

    QVBoxLayout* transport = addSection(QStringLiteral("Transport"))->body();
    // Timeline controls only make sense for media. They live in a container that is
    // hidden for images, text, browser and solid sources.
    auto* mediaBox = new QWidget(clipBody_);
    auto* mediaLayout = new QVBoxLayout(mediaBox);
    mediaLayout->setContentsMargins(0, 0, 0, 0);
    mediaLayout->setSpacing(3);
    transport->addWidget(mediaBox);
    mediaBox->setVisible(mediaClip);
    if (!mediaClip)
        addNote(transport, QStringLiteral(
                              "This source has no timeline. Play mode and transition "
                              "still apply; trim, clock, speed and beat loop are for media."));
    // Opacity is created here but added to the Transform drawer further down, so it sits
    // inside that collapsible section with the rest of the transform controls.
    if (!audioOnly) {
        core::ModConfig opacityConfig;
        if (const auto it = clip.modulation.find("video/opacity");
            it != clip.modulation.end()) {
            opacityConfig = it->second;
        } else {
            opacityConfig.base = clip.opacity;
            opacityConfig.min = 0.0f;
            opacityConfig.max = 1.0f;
        }
        clipOpacitySlider_ = new ModSlider(clipBody_);
        clipOpacitySlider_->setLabel(QStringLiteral("Opacity"));
        clipOpacitySlider_->setRange(0.0f, 1.0f);
        clipOpacitySlider_->setDisplay(100.0f, QStringLiteral("%"));
        clipOpacitySlider_->setDefaultValue(1.0f);
        clipOpacitySlider_->setConfig(opacityConfig);
        clipOpacitySlider_->setOnChange([updateClipProps](const core::ModConfig& config) {
            updateClipProps([config](core::Clip& c) {
                c.opacity = config.base;
                c.modulation["video/opacity"] = config;
            });
        });
    }

    const bool htmlSource = sourceId == QStringLiteral("browser_source");

    // --- transform controls, shared by every visual source -----------------
    // Captured by value on purpose: the HTML settings popup keeps copies of these after
    // this function returns, so nothing may point at a local by reference.
    auto addResizeRow = [this, clip, updateClipProps, addRow](QVBoxLayout* target) {
        auto* resizeMode = new QComboBox(clipBody_);
        resizeMode->addItem(QStringLiteral("Fill"));
        resizeMode->addItem(QStringLiteral("Fit"));
        resizeMode->addItem(QStringLiteral("Stretch"));
        resizeMode->addItem(QStringLiteral("Original"));
        resizeMode->setCurrentIndex(std::clamp(clip.resize_mode, 0, 3));
        connect(resizeMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [updateClipProps](int index) {
                    updateClipProps([index](core::Clip& c) { c.resize_mode = index; });
                });
        addRow(target, QStringLiteral("Resize"), resizeMode);
    };

    auto addFlipRow = [this, clip, updateClipProps, addRow](QVBoxLayout* target) {
        auto* wrap = new QWidget(clipBody_);
        auto* row = new QHBoxLayout(wrap);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(10);
        auto* flipH = new QCheckBox(QStringLiteral("Flip H"), wrap);
        flipH->setChecked(clip.flip_h);
        connect(flipH, &QCheckBox::toggled, this, [updateClipProps](bool on) {
            updateClipProps([on](core::Clip& c) { c.flip_h = on; });
        });
        auto* flipV = new QCheckBox(QStringLiteral("Flip V"), wrap);
        flipV->setChecked(clip.flip_v);
        connect(flipV, &QCheckBox::toggled, this, [updateClipProps](bool on) {
            updateClipProps([on](core::Clip& c) { c.flip_v = on; });
        });
        row->addWidget(flipH);
        row->addWidget(flipV);
        row->addStretch(1);
        addRow(target, QStringLiteral("Flip"), wrap);
    };

    auto addChannelsRow = [this, clip, updateClipProps](QVBoxLayout* target) {
        auto* channelRow = new QHBoxLayout();
        channelRow->setSpacing(4);
        for (int channel = 0; channel < 4; ++channel) {
            static const char* names[] = {"R", "G", "B", "A"};
            auto* toggle = new QCheckBox(QString::fromLatin1(names[channel]), clipBody_);
            toggle->setChecked(clip.channels[channel]);
            connect(toggle, &QCheckBox::toggled, this, [updateClipProps, channel](bool on) {
                updateClipProps([on, channel](core::Clip& c) { c.channels[channel] = on; });
            });
            channelRow->addWidget(toggle);
        }
        channelRow->addStretch();
        target->addLayout(channelRow);
    };

    auto addBoxRows = [this, clip, updateClipProps, addRow](QVBoxLayout* target) {
        auto* videoWidth = new QSpinBox(clipBody_);
        videoWidth->setRange(0, 7680);
        videoWidth->setSpecialValueText(QStringLiteral("Auto"));
        videoWidth->setToolTip(QStringLiteral("Scene-item width on the output; Auto fits the frame"));
        videoWidth->setValue(clip.width);
        connect(videoWidth, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [updateClipProps](int value) {
                    updateClipProps([value](core::Clip& c) { c.width = value; });
                });
        addRow(target, QStringLiteral("Box W"), videoWidth);

        auto* videoHeight = new QSpinBox(clipBody_);
        videoHeight->setRange(0, 4320);
        videoHeight->setSpecialValueText(QStringLiteral("Auto"));
        videoHeight->setToolTip(QStringLiteral("Scene-item height on the output; Auto fits the frame"));
        videoHeight->setValue(clip.height);
        connect(videoHeight, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [updateClipProps](int value) {
                    updateClipProps([value](core::Clip& c) { c.height = value; });
                });
        addRow(target, QStringLiteral("Box H"), videoHeight);
    };

    // Blend belongs at the end of the visible stack, right before the source's own buttons,
    // for every source.
    auto addBlendRow = [this, clip, updateClipProps, addRow](QVBoxLayout* target) {
        auto* videoBlend = new QComboBox(clipBody_);
        videoBlend->addItem(QStringLiteral("Layer Determined"));
        int blendIndex = 0;
        for (int i = 0; i < kClipBlendCount; ++i) {
            videoBlend->addItem(QString::fromLatin1(kClipBlends[i].label));
            if (clip.blend && *clip.blend == kClipBlends[i].mode) blendIndex = i + 1;
        }
        videoBlend->setCurrentIndex(blendIndex);
        connect(videoBlend, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [updateClipProps](int index) {
                    updateClipProps([index](core::Clip& c) {
                        if (index <= 0)
                            c.blend.reset();
                        else
                            c.blend = kClipBlends[std::min(index - 1, kClipBlendCount - 1)].mode;
                    });
                });
        addRow(target, QStringLiteral("Blend"), videoBlend);
    };

    auto addVideoExtras = [addChannelsRow, addBoxRows, addBlendRow](QVBoxLayout* target) {
        addChannelsRow(target);
        addBoxRows(target);
        addBlendRow(target);
    };

    // --- transform: position, scale and rotation on top of the base fit ---------
    if (xform) {
        // Opacity sits at the top of the Transform drawer.
        if (clipOpacitySlider_) xform->addWidget(clipOpacitySlider_);

        auto makeTransform = [&](const QString& label, const std::string& key, float fallback,
                                 float minimum, float maximum, const QString& suffix,
                                 std::function<void(core::Clip&, float)> write) -> ModSlider* {
            core::ModConfig config;
            if (const auto it = clip.modulation.find(key); it != clip.modulation.end())
                config = it->second;
            else {
                config.base = fallback;
                config.min = minimum;
                config.max = maximum;
            }
            // A non-unit slider must default its modulation handles to the full parameter
            // range; ModConfig's 0..1 default would otherwise clamp the live value into a
            // tiny slice near zero (older saved projects are migrated here too).
            if (config.modMin == 0.0f && config.modMax == 1.0f &&
                (minimum != 0.0f || maximum != 1.0f)) {
                config.modMin = minimum;
                config.modMax = maximum;
            }
            auto* slider = new ModSlider(clipBody_);
            slider->setLabel(label);
            slider->setRange(minimum, maximum);
            slider->setDisplay(1.0f, suffix);
            slider->setDefaultValue(fallback);
            slider->setConfig(config);
            slider->setOnChange(
                [updateClipProps, key, write = std::move(write)](const core::ModConfig& c) {
                    updateClipProps([key, c, write](core::Clip& target) {
                        target.modulation[key] = c;
                        write(target, c.base);
                    });
                });
            xform->addWidget(slider);
            clipInputSliders_.emplace_back(key, slider);
            return slider;
        };

        makeTransform(QStringLiteral("Position X"), "transform/pos_x", clip.pos_x, -200.0f,
                      200.0f, QString(),
                      [](core::Clip& c, float value) { c.pos_x = value; });
        makeTransform(QStringLiteral("Position Y"), "transform/pos_y", clip.pos_y, -200.0f,
                      200.0f, QString(),
                      [](core::Clip& c, float value) { c.pos_y = value; });

        auto scaleMasterPtr = std::make_shared<QPointer<ModSlider>>();
        auto scaleWPtr = std::make_shared<QPointer<ModSlider>>();
        auto scaleHPtr = std::make_shared<QPointer<ModSlider>>();
        *scaleMasterPtr = makeTransform(
            QStringLiteral("Scale"), "transform/scale", clip.scale_x, 0.0f, 400.0f,
            QStringLiteral("%"), [scaleWPtr, scaleHPtr](core::Clip& c, float value) {
                c.scale_x = value;
                c.scale_y = value;
                if (auto it = c.modulation.find("transform/scale_x");
                    it != c.modulation.end()) {
                    it->second.base = value;
                }
                if (auto it = c.modulation.find("transform/scale_y");
                    it != c.modulation.end()) {
                    it->second.base = value;
                }
                if (*scaleWPtr) {
                    core::ModConfig cfg = (*scaleWPtr)->config();
                    cfg.base = value;
                    (*scaleWPtr)->setConfig(cfg);
                    (*scaleWPtr)->setEffective(value);
                }
                if (*scaleHPtr) {
                    core::ModConfig cfg = (*scaleHPtr)->config();
                    cfg.base = value;
                    (*scaleHPtr)->setConfig(cfg);
                    (*scaleHPtr)->setEffective(value);
                }
            });
        *scaleWPtr = makeTransform(
            QStringLiteral("Scale W"), "transform/scale_x", clip.scale_x, 0.0f, 400.0f,
            QStringLiteral("%"), [scaleMasterPtr](core::Clip& c, float value) {
                c.scale_x = value;
                if (auto it = c.modulation.find("transform/scale");
                    it != c.modulation.end()) {
                    it->second.base = value;
                }
                if (*scaleMasterPtr) {
                    core::ModConfig cfg = (*scaleMasterPtr)->config();
                    cfg.base = value;
                    (*scaleMasterPtr)->setConfig(cfg);
                    (*scaleMasterPtr)->setEffective(value);
                }
            });
        *scaleHPtr = makeTransform(QStringLiteral("Scale H"), "transform/scale_y",
                                   clip.scale_y, 0.0f, 400.0f, QStringLiteral("%"),
                                   [](core::Clip& c, float value) { c.scale_y = value; });

        makeTransform(QStringLiteral("Rotation"), "transform/rotation", clip.rotation_z, -180.0f,
                      180.0f, QStringLiteral("\u00B0"),
                      [](core::Clip& c, float value) { c.rotation_z = value; });

        // Anchor: the scene item's pivot, so rotation and scaling happen around it.
        auto* anchorGrid = new QGridLayout();
        anchorGrid->setSpacing(3);
        auto* anchorLabel = new QLabel(QStringLiteral("Anchor"), clipBody_);
        ui::applyStoredStyle(anchorLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        xform->addWidget(anchorLabel);
        struct AnchorButton {
            QToolButton* button = nullptr;
            int x = 0;
            int y = 0;
        };
        std::vector<AnchorButton> anchorButtons;
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                const int ax = col - 1;
                const int ay = row - 1;
                auto* button = new QToolButton(clipBody_);
                button->setCheckable(true);
                button->setFixedSize(24, 20);
                button->setToolTip(QStringLiteral("Anchor %1 / %2")
                                       .arg(ax)
                                       .arg(ay));
                ui::applyStoredStyle(button, QStringLiteral(
                    "QToolButton{border:1px solid #232326;border-radius:3px;"
                    "background:#101012;}"
                    "QToolButton:checked{border-color:#80FFD2;background:#17302B;}"));
                button->setChecked(static_cast<int>(std::lround(clip.anchor_x)) == ax &&
                                   static_cast<int>(std::lround(clip.anchor_y)) == ay);
                connect(button, &QToolButton::clicked, this, [updateClipProps, ax, ay] {
                    updateClipProps([ax, ay](core::Clip& c) {
                        c.anchor_x = static_cast<float>(ax);
                        c.anchor_y = static_cast<float>(ay);
                    });
                });
                anchorGrid->addWidget(button, row, col);
                anchorButtons.push_back({button, ax, ay});
            }
        }
        xform->addLayout(anchorGrid);
        // Keep the highlight in sync when a different button is pressed; pressing a
        // checkable button does not uncheck its siblings on its own.
        for (const AnchorButton& entry : anchorButtons) {
            QObject::connect(entry.button, &QToolButton::clicked, this,
                             [anchorButtons, ax = entry.x, ay = entry.y] {
                                 for (const AnchorButton& other : anchorButtons)
                                     if (other.button)
                                         other.button->setChecked(other.x == ax && other.y == ay);
                             });
        }

        auto* reset = new QPushButton(QStringLiteral("Reset transform"), clipBody_);
        reset->setMinimumHeight(26);
        connect(reset, &QPushButton::clicked, this, resetTransformAction);
        xform->addWidget(reset);
        addNote(xform, QStringLiteral("Resize / Box W/H stays the base fit; position, scale "
                                      "and rotation apply on top. Drag the clip in the "
                                      "preview monitor to move or scale it."));
    }

    // Website sources share the virtual pointer: sliders plus a
    // recorded take can drive the page without a real mouse.
    auto addVirtualInput = [this, clip, updateClipProps, addSection, addNote, layer, column] {
        // --- virtual mouse: sliders (and a recorded take) instead of a real pointer ---
        QVBoxLayout* virtualInput = addSection(QStringLiteral("Virtual Input"))->body();
        addNote(virtualInput,
                QStringLiteral("Slider ini menggerakkan mouse di dalam halaman HTML dan "
                               "bisa dianimasikan lewat mode modulasi (Timeline, BPM, "
                               "Envelope, FFT, ...). Scroll 0% = atas halaman, 100% = bawah."));
        auto makeVirtual = [this, clip, updateClipProps](QVBoxLayout* target,
                                                         const QString& label,
                                                         const std::string& key, float fallback,
                                                         float displayScale,
                                                         const QString& suffix, bool trigger) {
            core::ModConfig config;
            if (const auto it = clip.modulation.find(key); it != clip.modulation.end())
                config = it->second;
            else {
                config.base = fallback;
                config.min = 0.0f;
                config.max = 1.0f;
            }
            auto* slider = new ModSlider(clipBody_);
            slider->setLabel(label);
            slider->setRange(0.0f, 1.0f);
            slider->setDisplay(displayScale, suffix);
            slider->setDefaultValue(fallback);
            slider->setConfig(config);
            slider->setTrigger(trigger);
            slider->setOnChange([updateClipProps, key](const core::ModConfig& c) {
                updateClipProps([key, c](core::Clip& target) {
                    target.modulation[key] = c;
                });
            });
            if (target) target->addWidget(slider);
            clipInputSliders_.emplace_back(key, slider);
            return slider;
        };
        // Requested order: scroll first, then the pointer, then the three buttons in one row.
        makeVirtual(virtualInput, QStringLiteral("Scroll"), "input/scroll", 0.0f, 100.0f,
                    QStringLiteral("%"), false);
        makeVirtual(virtualInput, QStringLiteral("Mouse X"), "input/mouse_x", 0.5f, 100.0f,
                    QStringLiteral("%"), false);
        makeVirtual(virtualInput, QStringLiteral("Mouse Y"), "input/mouse_y", 0.5f, 100.0f,
                    QStringLiteral("%"), false);

        auto* clickRow = new QHBoxLayout();
        clickRow->setSpacing(6);
        clickRow->addWidget(makeVirtual(nullptr, QStringLiteral("Click left"), "input/click_left",
                                        0.0f, 1.0f, QString(), true));
        clickRow->addWidget(makeVirtual(nullptr, QStringLiteral("Click middle"),
                                        "input/click_middle", 0.0f, 1.0f, QString(), true));
        clickRow->addWidget(makeVirtual(nullptr, QStringLiteral("Click right"),
                                        "input/click_right", 0.0f, 1.0f, QString(), true));
        virtualInput->addLayout(clickRow);
        addNote(virtualInput,
                QStringLiteral("Klik = tombol sesaat: ditekan = 1, dilepas = 0. Mode di drawer "
                               "tetap bisa Basic, BPM, Timeline, Envelope, FFT."));

        // --- recorded take ---
        const core::json recording =
            clip.input_recording.is_object() ? clip.input_recording : core::json::object();
        int recorded = 0;
        double recordedSecs = 0.0;
        if (recording.contains("events") && recording["events"].is_array()) {
            const auto& events = recording["events"];
            recorded = static_cast<int>(events.size());
            if (!events.empty()) recordedSecs = events.back().value("t", 0.0);
        }
        auto* playRecording = new QCheckBox(QStringLiteral("Play recording"), clipBody_);
        playRecording->setChecked(recording.value("enabled", false));
        playRecording->setEnabled(recorded > 0);
        auto* loopRecording = new QCheckBox(QStringLiteral("Loop recording"), clipBody_);
        loopRecording->setChecked(recording.value("loop", true));
        loopRecording->setEnabled(recorded > 0);
        connect(playRecording, &QCheckBox::toggled, this, [updateClipProps](bool on) {
            updateClipProps([on](core::Clip& target) {
                if (!target.input_recording.is_object())
                    target.input_recording = core::json::object();
                target.input_recording["enabled"] = on;
            });
        });
        connect(loopRecording, &QCheckBox::toggled, this, [updateClipProps](bool on) {
            updateClipProps([on](core::Clip& target) {
                if (!target.input_recording.is_object())
                    target.input_recording = core::json::object();
                target.input_recording["loop"] = on;
            });
        });
        auto* recordRow = new QHBoxLayout();
        auto* recordButton = new QPushButton(QStringLiteral("Record mouse motionâ€¦"), clipBody_);
        recordButton->setMinimumHeight(26);
        connect(recordButton, &QPushButton::clicked, this, [this, layer, column] {
            openInteractWindow(layer, column, true);
        });
        recordRow->addWidget(recordButton);
        virtualInput->addWidget(playRecording);
        virtualInput->addWidget(loopRecording);
        virtualInput->addLayout(recordRow);
        addNote(virtualInput,
                recorded > 0
                    ? QStringLiteral("%1 gerakan terekam Â· %2 s")
                          .arg(recorded)
                          .arg(recordedSecs, 0, 'f', 2)
                    : QStringLiteral("Belum ada rekaman. Buka jendela interaktif lalu rekam."));
    };

    // HTML gets its own short stack (see below), so the generic video controls are not
    // added here for it.
    if (audioOnly) {
        addNote(src, QStringLiteral("Audio-only media. Video controls are hidden; use "
                                    "Transport for trim, loop and beat sync."));
    } else if (!htmlSource) {
        if (xform) {
            addResizeRow(xform);
            addFlipRow(xform);
            addVideoExtras(xform);
        }
    }
    if (std::getenv("RONA_INSPECT_DUMP")) {
        std::fprintf(stderr, "inspector dump for clip %llu\n",
                     static_cast<unsigned long long>(clip.id));
        for (QComboBox* combo : clipBody_->findChildren<QComboBox*>()) {
            if (!combo->isVisible()) continue;
            std::fprintf(stderr, "  combo '%s' '%s' at %d,%d %dx%d\n",
                         combo->objectName().toStdString().c_str(),
                         combo->currentText().toStdString().c_str(), combo->x(), combo->y(),
                         combo->width(), combo->height());
        }
        std::fflush(stderr);
    }

    if (std::getenv("RONA_WIDGET_AT")) {
        QTimer::singleShot(1500, this, [this] {
            auto describe = [](QWidget* widget) {
                if (!widget) return std::string("null");
                std::string chain = widget->metaObject()->className();
                chain += " '";
                chain += widget->property("text").toString().toStdString();
                chain += "' name='";
                chain += widget->objectName().toStdString();
                chain += "' at ";
                chain += std::to_string(widget->x()) + "," + std::to_string(widget->y());
                QWidget* parent = widget->parentWidget();
                int depth = 0;
                while (parent && depth++ < 4) {
                    chain += " <- ";
                    chain += parent->metaObject()->className();
                    parent = parent->parentWidget();
                }
                return chain;
            };
            if (clipScroll_ && clipScroll_->viewport()) {
                for (const QPoint point : {QPoint(10, 5), QPoint(10, 20), QPoint(60, 12)}) {
                    std::fprintf(stderr, "widgetAt viewport %d,%d: %s\n", point.x(), point.y(),
                                 describe(clipScroll_->viewport()->childAt(point)).c_str());
                }
                std::fprintf(stderr, "viewport children: %d\n",
                             static_cast<int>(clipScroll_->viewport()->children().size()));
            }
            std::fflush(stderr);
        });
    }

    if (htmlSource) {
        // Requested order: file path, interactive, resize, flip, blend, settings last.
        const std::string currentLocation = settings.value("url", std::string());
        auto resolveLocation = [](const QString& text, bool& local) {
            const QString trimmed = text.trimmed();
            local = !(trimmed.contains(QStringLiteral("://")) &&
                      !trimmed.startsWith(QStringLiteral("file:")));
            if (!local || trimmed.startsWith(QStringLiteral("file:"))) return trimmed.toStdString();
            return QUrl::fromLocalFile(QDir::fromNativeSeparators(trimmed)).toString().toStdString();
        };
        auto applyHtmlPath = [applyValues, currentLocation, resolveLocation](const QString& text) {
            if (text.trimmed().isEmpty()) return;
            bool local = true;
            const std::string url = resolveLocation(text, local);
            // Focus-out on the field must not reload the page: only a real change does.
            if (url == currentLocation) return;
            applyValues(core::json{{"local_file", local}, {"url", url}});
        };

        const std::string rawLocation = settings.value("url", std::string());
        // Show a local file as a real path (the settings keep the file:// URL CEF needs).
        QString location = QString::fromStdString(rawLocation);
        const bool localFile = settings.value("local_file", false);
        if (localFile && location.startsWith(QStringLiteral("file:")))
            location = QDir::toNativeSeparators(QUrl(location).toLocalFile());
        auto* pathWrap = new QWidget(clipBody_);
        auto* pathLayout = new QHBoxLayout(pathWrap);
        pathLayout->setContentsMargins(0, 0, 0, 0);
        pathLayout->setSpacing(4);
        auto* pathEdit = new QLineEdit(location, pathWrap);
        pathEdit->setPlaceholderText(QStringLiteral("Website URL or .html file"));
        pathLayout->addWidget(pathEdit, 1);
        auto* browseButton = new QPushButton(QStringLiteral("â€¦"), pathWrap);
        browseButton->setFixedWidth(28);
        browseButton->setToolTip(QStringLiteral("Patch HTML file"));
        pathLayout->addWidget(browseButton);
        addRow(src, QStringLiteral("File"), pathWrap);

        connect(browseButton, &QPushButton::clicked, this,
                [this, applyHtmlPath, location, pathEdit] {
                    const QString startDir =
                        QFileInfo(location).isAbsolute() ? QFileInfo(location).absolutePath()
                                                         : QString();
                    const QString file = QFileDialog::getOpenFileName(
                        this, QStringLiteral("Patch HTML file"), startDir,
                        QStringLiteral("HTML (*.html *.htm);;All files (*)"));
                    if (file.isEmpty()) return;
                    pathEdit->setText(file);
                    applyHtmlPath(file);
                });
        connect(pathEdit, &QLineEdit::editingFinished, this, [applyHtmlPath, pathEdit] {
            applyHtmlPath(pathEdit->text());
        });

        auto* openInteract = new QPushButton(QStringLiteral("Interactive"), clipBody_);
        openInteract->setMinimumHeight(27);
        connect(openInteract, &QPushButton::clicked, this, [this, layer, column] {
            openInteractWindow(layer, column);
        });
        src->addWidget(openInteract);

        if (xform) {
            addResizeRow(xform);
            addFlipRow(xform);
            addBlendRow(xform);
        }

        // Everything else the HTML source can do lives in this popup, so the panel above
        // stays a short, ordered list.
        auto* settingsButton = new QPushButton(QStringLiteral("Website Settingsâ€¦"), clipBody_);
        settingsButton->setMinimumHeight(27);
        src->addWidget(settingsButton);
        connect(settingsButton, &QPushButton::clicked, this, [this, layer, column] {
            openHtmlSettings(layer, column);
        });
        if (settings.value("mode", std::string("url")) == "code") {
            auto* savePresetButton = new QPushButton(QStringLiteral("Save as preset..."),
                                                     clipBody_);
            savePresetButton->setMinimumHeight(27);
            savePresetButton->setToolTip(
                QStringLiteral("Add this code page to MY SOURCES in the Sources browser"));
            connect(savePresetButton, &QPushButton::clicked, this,
                    [this, layer, column] { saveSourcePreset(layer, column); });
            src->addWidget(savePresetButton);
        }
        addVirtualInput();
    } else if (sourceId == QStringLiteral("ffmpeg_source") || type == QStringLiteral("video")) {
        auto applyMediaPath = [this, layer, column, applySetting,
                               clipId = clip.id](const QString& file) {
            if (file.trimmed().isEmpty()) return;
            render::setProxy(clipId, std::string());
            applySetting("is_local_file", true);
            applySetting("local_file", file.toStdString());
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                auto& clips = comp_.layers[layer].clips;
                if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column] &&
                    clips[column]->source.value("type", std::string()) == "video")
                    clips[column]->source["path"] = file.toStdString();
            }
            ensureProxyForClip(clipId, file.toStdString());
        };
        addPatch(src, QStringLiteral("Patch media file..."),
                 QStringLiteral("Media (*.mov *.mp4 *.mkv *.webm *.avi *.mxf *.mp3 "
                                "*.wav *.ogg *.aac *.flac *.m4a);;All files (*)"),
                 applyMediaPath);
        auto* fileEdit = new QLineEdit(mediaPath, clipBody_);
        connect(fileEdit, &QLineEdit::editingFinished, this,
                [applyMediaPath, fileEdit, mediaPath] {
                    if (fileEdit->text() == mediaPath) return;
                    applyMediaPath(fileEdit->text());
                });
        addRow(src, QStringLiteral("File"), fileEdit);
        addBool(src, QStringLiteral("Restart on activate"), "restart_on_activate", false);
        if (!audioOnly)
            addBool(src, QStringLiteral("Hardware decode"), "hw_decode", true);
        addBool(src, QStringLiteral("Close when inactive"), "close_when_inactive", false);
    } else if (sourceId == QStringLiteral("image_source") || type == QStringLiteral("image")) {
        auto applyImagePath = [this, layer, column, applySetting](const QString& file) {
            if (file.trimmed().isEmpty()) return;
            applySetting("file", file.toStdString());
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                auto& clips = comp_.layers[layer].clips;
                if (column >= 0 && column < static_cast<int>(clips.size()) && clips[column] &&
                    clips[column]->source.value("type", std::string()) == "image")
                    clips[column]->source["path"] = file.toStdString();
            }
        };
        addPatch(src, QStringLiteral("Patch image file..."),
                 QStringLiteral("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp);;All files (*)"),
                 applyImagePath);
        const QString imagePath = QString::fromStdString(
            settings.value("file", clip.source.value("path", std::string())));
        auto* imageEdit = new QLineEdit(imagePath, clipBody_);
        connect(imageEdit, &QLineEdit::editingFinished, this,
                [applyImagePath, imageEdit, imagePath] {
                    if (imageEdit->text() == imagePath) return;
                    applyImagePath(imageEdit->text());
                });
        addRow(src, QStringLiteral("File"), imageEdit);
        addBool(src, QStringLiteral("Unload when hidden"), "unload", false);
    } else if (sourceId == QStringLiteral("text_ft2_source_v2")) {
        addPatch(src, QStringLiteral("Patch font file..."),
                 QStringLiteral("Fonts (*.ttf *.otf);;All files (*)"),
                 [applySetting, settings](const QString& file) {
                     const int id = QFontDatabase::addApplicationFont(file);
                     if (id < 0) return;
                     const QStringList families = QFontDatabase::applicationFontFamilies(id);
                     if (families.isEmpty()) return;
                     core::json font = settings.contains("font") ? settings["font"]
                                                                 : core::json::object();
                     font["face"] = families.first().toStdString();
                     applySetting("font", font);
                 });
        addText(src, QStringLiteral("Text"), "text", QString());
        core::json font = settings.contains("font") ? settings["font"] : core::json::object();
        auto* face = new QLineEdit(QString::fromStdString(font.value("face", std::string())),
                                   clipBody_);
        connect(face, &QLineEdit::editingFinished, this, [applySetting, font, face]() mutable {
            core::json updated = font;
            updated["face"] = face->text().toStdString();
            applySetting("font", updated);
        });
        addRow(src, QStringLiteral("Font"), face);
        auto* size = new QSpinBox(clipBody_);
        size->setRange(6, 400);
        size->setValue(font.value("size", 72));
        connect(size, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [applySetting, font](int value) mutable {
                    core::json updated = font;
                    updated["size"] = value;
                    applySetting("font", updated);
                });
        addRow(src, QStringLiteral("Size"), size);
        const long long packed = settings.value("color1", static_cast<long long>(0xFFFFFFFF));
        QColor textColor(static_cast<int>(packed & 0xFF), static_cast<int>((packed >> 8) & 0xFF),
                         static_cast<int>((packed >> 16) & 0xFF),
                         static_cast<int>((packed >> 24) & 0xFF));
        auto* colorEdit = new QLineEdit(textColor.name(), clipBody_);
        connect(colorEdit, &QLineEdit::editingFinished, this, [applySetting, colorEdit] {
            QColor chosen(colorEdit->text());
            if (!chosen.isValid()) return;
            const long long value = (chosen.alpha() << 24) | (chosen.blue() << 16) |
                                    (chosen.green() << 8) | chosen.red();
            applySetting("color1", value);
        });
        addRow(src, QStringLiteral("Color"), colorEdit);
    } else if (sourceId == QStringLiteral("color_source")) {
        const long long packed = settings.value("color", static_cast<long long>(0xFFFFFFFF));
        QColor color(static_cast<int>(packed & 0xFF), static_cast<int>((packed >> 8) & 0xFF),
                     static_cast<int>((packed >> 16) & 0xFF),
                     static_cast<int>((packed >> 24) & 0xFF));
        auto* colorEdit = new QLineEdit(color.name(), clipBody_);
        connect(colorEdit, &QLineEdit::editingFinished, this, [applySetting, colorEdit] {
            QColor chosen(colorEdit->text());
            if (!chosen.isValid()) return;
            const long long value = (chosen.alpha() << 24) | (chosen.blue() << 16) |
                                    (chosen.green() << 8) | chosen.red();
            applySetting("color", value);
        });
        addRow(src, QStringLiteral("Color"), colorEdit);
        addInt(src, QStringLiteral("Width"), "width", 1280, 16, 7680);
        addInt(src, QStringLiteral("Height"), "height", 720, 16, 4320);
    } else if (sourceId == QStringLiteral("rona_nodes")) {
        addNote(src, QStringLiteral(
                        "Node graph source. Edit the graph to build visuals and sound; the "
                        "result is mixed through the layer like any other clip."));
        auto* edit = new QPushButton(QStringLiteral("Edit Nodes..."), clipBody_);
        connect(edit, &QPushButton::clicked, this,
                [this, layer, column] { openNodeEditor(layer, column); });
        addRow(src, QStringLiteral("Graph"), edit);
        auto* savePresetButton = new QPushButton(QStringLiteral("Save as preset..."),
                                                 clipBody_);
        savePresetButton->setMinimumHeight(27);
        savePresetButton->setToolTip(
            QStringLiteral("Add this graph to MY SOURCES in the Sources browser"));
        connect(savePresetButton, &QPushButton::clicked, this,
                [this, layer, column] { saveSourcePreset(layer, column); });
        src->addWidget(savePresetButton);
        addInt(src, QStringLiteral("Width"), "width", 1280, 16, 4096);
        addInt(src, QStringLiteral("Height"), "height", 720, 16, 4096);

        core::NodeGraph graph;
        if (settings.contains("graph")) {
            if (settings["graph"].is_object()) {
                graph = core::NodeGraph::fromJson(settings["graph"]);
            } else if (settings["graph"].is_string()) {
                const core::json parsed = core::json::parse(
                    settings["graph"].get<std::string>(), nullptr, false);
                if (!parsed.is_discarded()) graph = core::NodeGraph::fromJson(parsed);
            }
        }
        if (!graph.exposed.empty()) {
            // Re-read the graph inside the edit so two sliders never overwrite each other
            // with a stale copy.
            auto editGraph = [this, layer, column](
                                 const std::function<void(core::NodeGraph&)>& mutate) {
                core::json settingsOut;
                uint64_t clipId = 0;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
                    auto& clips = comp_.layers[layer].clips;
                    if (column < 0 || column >= static_cast<int>(clips.size()) ||
                        !clips[column])
                        return;
                    core::Clip& target = *clips[column];
                    clipId = target.id;
                    core::json current =
                        target.source.contains("settings") &&
                                target.source["settings"].is_object()
                            ? target.source["settings"]
                            : core::json::object();
                    core::NodeGraph live;
                    if (current.contains("graph")) {
                        if (current["graph"].is_object()) {
                            live = core::NodeGraph::fromJson(current["graph"]);
                        } else if (current["graph"].is_string()) {
                            const core::json parsed = core::json::parse(
                                current["graph"].get<std::string>(), nullptr, false);
                            if (!parsed.is_discarded())
                                live = core::NodeGraph::fromJson(parsed);
                        }
                    }
                    mutate(live);
                    current["graph"] = live.toJson();
                    current["bpm"] = comp_.bpm;
                    target.source["settings"] = current;
                    settingsOut = current;
                    if (previewCell_ && mix_.preview.clip &&
                        mix_.preview.clip->id == clipId)
                        mix_.preview.clip = target;
                }
                render::SourceUpdate update;
                update.clip_id = clipId;
                update.id = "rona_nodes";
                update.settings = std::move(settingsOut);
                render::sendSourceUpdate(mix_, std::move(update));
                applyPreviewSource();
            };

            int pinned = 0;
            // Group sliders by node with a small header, so the owner is obvious without
            // repeating the node name in every label.
            std::vector<uint32_t> nodeOrder;
            for (const core::NodeGraphExposed& entry : graph.exposed) {
                if (std::find(nodeOrder.begin(), nodeOrder.end(), entry.node) ==
                    nodeOrder.end())
                    nodeOrder.push_back(entry.node);
            }
            for (const uint32_t nodeId : nodeOrder) {
                const core::NodeGraphNode* node = graph.findNode(nodeId);
                if (!node) continue;
                const core::NodeTypeSpec* nodeSpec = core::findNodeType(node->type);
                if (!nodeSpec) continue;

                int sameLabel = 0;
                for (const uint32_t other : nodeOrder) {
                    const core::NodeGraphNode* peer = graph.findNode(other);
                    const core::NodeTypeSpec* peerSpec =
                        peer ? core::findNodeType(peer->type) : nullptr;
                    if (peerSpec && peerSpec->label == nodeSpec->label) ++sameLabel;
                }
                QString headerText = QString::fromStdString(nodeSpec->label);
                if (sameLabel > 1) headerText += QStringLiteral(" %1").arg(nodeId);

                bool headerAdded = false;
                for (const core::NodeGraphExposed& entry : graph.exposed) {
                    if (entry.node != nodeId) continue;
                    const core::NodeParamSpec* paramSpec = nullptr;
                    for (const core::NodeParamSpec& candidate : nodeSpec->params)
                        if (candidate.key == entry.key) paramSpec = &candidate;
                    if (!paramSpec) continue;

                    if (!headerAdded) {
                        auto* header = new QLabel(headerText, clipBody_);
                        ui::applyStoredStyle(header, QStringLiteral(
                            "color:#80FFD2;font-size:9px;font-weight:600;"
                            "padding-top:4px;"));
                        paramBody->addWidget(header);
                        headerAdded = true;
                    }

                    const QString rowLabel = QString::fromStdString(paramSpec->label);
                    const std::string modKey =
                        "param/" + std::to_string(entry.node) + ":" + entry.key;
                    const core::json& current = node->params;
                    auto setParam = [editGraph, entry](const core::json& value) {
                        editGraph([entry, value](core::NodeGraph& g) {
                            if (core::NodeGraphNode* target = g.findNode(entry.node))
                                target->params[entry.key] = value;
                        });
                    };

                    // Floats get the full modulation row; the other types get the control
                    // that matches how they are edited in the node panel.
                    if (paramSpec->type == core::NodeParamSpec::Type::Float) {
                        core::ModConfig config;
                        const auto stored = clip.modulation.find(modKey);
                        if (stored != clip.modulation.end()) {
                            config = stored->second;
                        } else {
                            config.base =
                                current.value(entry.key, paramSpec->default_value);
                            config.min = paramSpec->minimum;
                            config.max = paramSpec->maximum;
                            config.modMin = config.min;
                            config.modMax = config.max;
                        }

                        auto* slider = new ModSlider(clipBody_);
                        slider->setLabel(rowLabel);
                        slider->setToolTip(QStringLiteral("%1 (node %2) \u00b7 %3")
                                               .arg(headerText)
                                               .arg(entry.node)
                                               .arg(rowLabel));
                        slider->setRange(paramSpec->minimum, paramSpec->maximum);
                        slider->setDefaultValue(paramSpec->default_value);
                        slider->setConfig(config);
                        slider->setOnChange([editGraph, updateClipProps, modKey, entry](
                                                const core::ModConfig& cfg) {
                            editGraph([entry, cfg](core::NodeGraph& g) {
                                if (core::NodeGraphNode* target = g.findNode(entry.node))
                                    target->params[entry.key] = cfg.base;
                            });
                            updateClipProps([modKey, cfg](core::Clip& c) {
                                c.modulation[modKey] = cfg;
                            });
                        });
                        paramBody->addWidget(slider);
                        clipInputSliders_.emplace_back(modKey, slider);
                    } else if (paramSpec->type == core::NodeParamSpec::Type::Choice) {
                        auto* combo = new QComboBox(clipBody_);
                        for (const std::string& choice : paramSpec->choices)
                            combo->addItem(QString::fromStdString(choice));
                        combo->setCurrentText(QString::fromStdString(
                            current.value(entry.key, paramSpec->default_text)));
                        connect(combo, &QComboBox::currentTextChanged, this,
                                [setParam](const QString& text) {
                                    setParam(core::json(text.toStdString()));
                                });
                        addRow(paramBody, rowLabel, combo);
                    } else if (paramSpec->type == core::NodeParamSpec::Type::Text) {
                        auto* edit = new QLineEdit(
                            QString::fromStdString(
                                current.value(entry.key, paramSpec->default_text)),
                            clipBody_);
                        ui::applyStoredStyle(edit, QStringLiteral(
                            "QLineEdit{background:#0F1113;color:#E4E7EA;"
                            "border:1px solid #343638;border-radius:3px;"
                            "padding:2px 4px;font-size:11px;}"
                            "QLineEdit:focus{border:1px solid #80FFD2;}"));
                        connect(edit, &QLineEdit::editingFinished, this,
                                [edit, setParam] {
                                    setParam(core::json(edit->text().toStdString()));
                                });
                        addRow(paramBody, rowLabel, edit);
                    } else if (paramSpec->type == core::NodeParamSpec::Type::Bool) {
                        auto* check = new QCheckBox(clipBody_);
                        check->setChecked(current.value(entry.key, paramSpec->default_bool));
                        ui::applyStoredStyle(check, QStringLiteral(
                            "QCheckBox::indicator{width:16px;height:16px;"
                            "border-radius:3px;background:#26292C;"
                            "border:1px solid #343638;}"
                            "QCheckBox::indicator:checked{background:#3E9E88;"
                            "border:1px solid #4FB79E;}"));
                        connect(check, &QCheckBox::toggled, this, [setParam](bool on) {
                            setParam(core::json(on));
                        });
                        addRow(paramBody, rowLabel, check);
                    } else {
                        const QString hex = QString::fromStdString(
                            current.value(entry.key, paramSpec->default_text));
                        auto* swatch = new QPushButton(hex, clipBody_);
                        const auto paintSwatch = [swatch](const QString& value) {
                            const QColor color(value);
                            const double luminance =
                                (0.299 * color.red() + 0.587 * color.green() +
                                 0.114 * color.blue()) /
                                255.0;
                            swatch->setText(value);
                            swatch->setStyleSheet(
                                QStringLiteral("QPushButton{background:%1;color:%2;"
                                               "border:1px solid #444;border-radius:3px;"
                                               "padding:3px;font-size:10px;}")
                                    .arg(value, luminance > 0.55 ? QStringLiteral("#101012")
                                                                 : QStringLiteral("#F5F5F5")));
                        };
                        paintSwatch(hex);
                        connect(swatch, &QPushButton::clicked, this,
                                [this, swatch, paintSwatch, hex, setParam] {
                                    const QColor chosen =
                                        QColorDialog::getColor(QColor(hex), this);
                                    if (!chosen.isValid()) return;
                                    paintSwatch(chosen.name());
                                    setParam(core::json(chosen.name().toStdString()));
                                });
                        addRow(paramBody, rowLabel, swatch);
                    }
                    ++pinned;
                }
            }

            paramSection->setVisible(pinned > 0);
        }
    } else if (platform_sources::isAudioInput(sourceId.toStdString())) {
        addText(src, QStringLiteral("Device ID"), "device_id", QString());
        const AudioPreferences& audio = Preferences::instance().audio;
        addNote(src, QStringLiteral(
                        "Audio input uses the device from Preferences by default. "
                        "Monitoring is off unless \"Monitor audio inputs\" is enabled there. "
                        "Selected input: %1")
                        .arg(audio.inputDeviceName.empty()
                                 ? QStringLiteral("System default")
                                 : QString::fromStdString(audio.inputDeviceName)));
    } else if (platform_sources::isCamera(sourceId.toStdString())) {
        addText(src, QStringLiteral("Device ID"), "video_device_id", QString());
        addNote(src, QStringLiteral(
                        "Camera device picker (list) comes next; paste the OBS device id here "
                        "for now."));
    } else if (sourceId == QStringLiteral("window_capture")) {
        addText(src, QStringLiteral("Window"), "window", QString());
        addNote(src, QStringLiteral(
                        "Window picker (list) comes next; paste the OBS window id here for "
                        "now."));
    } else if (platform_sources::isMonitorCapture(sourceId.toStdString())) {
        addInt(src, QStringLiteral("Monitor ID"), "monitor_id", 0, 0, 64);
        addBool(src, QStringLiteral("Capture cursor"), "capture_cursor", true);
    } else if (sourceId == QStringLiteral("game_capture")) {
        addNote(src, QStringLiteral(
                        "Game Capture uses OBS properties (window/game picker) that come "
                        "next."));
    } else if (sourceId == QStringLiteral("vlc_source")) {
        addPatch(src, QStringLiteral("Patch media file..."),
                 QStringLiteral("Media (*.mov *.mp4 *.mkv *.webm *.avi *.mp3 *.wav "
                                "*.ogg *.aac *.flac *.m4a);;All files (*)"),
                 [applySetting](const QString& file) {
                     applySetting("local_file", file.toStdString());
                 });
        addText(src, QStringLiteral("File"), "local_file", QString());
    } else {
        addNote(src, QStringLiteral("No editor yet for %1")
                         .arg(sourceId.isEmpty() ? type : sourceId));
    }

    // --- transport: how the clip plays over time ---
    {
        double duration = clip.media_secs.value_or(0.0);
        if (duration <= 0.0) duration = clip.duration.value_or(0.0);
        const double liveDuration = clipMediaDuration(clip.id);
        double playhead = 0.0;
        if (liveDuration > 0.0) {
            duration = liveDuration;
            playhead = clipMediaPosition(clip.id);
        }
        if (duration <= 0.0) duration = 1.0;
        const double trimIn =
            clip.in_point >= 0.0f ? std::clamp(static_cast<double>(clip.in_point), 0.0, duration)
                                  : 0.0;
        const double trimOut =
            clip.out_point > 0.0f ? std::clamp(static_cast<double>(clip.out_point), 0.0, duration)
                                  : duration;

        clipCueCombo_ = new QComboBox(clipBody_);
        clipCueCombo_->setToolTip(QStringLiteral("Jump to a cue point"));
        auto refreshCues = [this](const std::vector<float>& cues) {
            if (!clipCueCombo_) return;
            const QSignalBlocker block(clipCueCombo_);
            clipCueCombo_->clear();
            for (float cue : cues) {
                clipCueCombo_->addItem(QStringLiteral("%1 s").arg(cue, 0, 'f', 2),
                                       static_cast<double>(cue));
            }
            if (clipCueCombo_->count() == 0)
                clipCueCombo_->addItem(QStringLiteral("No cues"));
        };
        refreshCues(clip.cue_points);

        clipTrimBar_ = new TrimBar(clipBody_);
        clipTrimBar_->setDuration(duration);
        clipTrimBar_->setRange(trimIn, trimOut);
        clipTrimBar_->setPlayhead(playhead);
        clipTrimBar_->setStart(clip.cue_point >= 0.0f
                                   ? std::clamp(static_cast<double>(clip.cue_point), trimIn,
                                                trimOut)
                                   : -1.0);
        clipTrimBar_->setCuePoints(clip.cue_points);
        const uint64_t trimClipId = clip.id;
        auto beginScrub = [this, trimClipId] {
            scrubClipId_ = trimClipId;
            uiScrubActive_ = true;
            scrubWasPlaying_ = clipMediaPlaying(trimClipId);
            scrubPending_ = -1.0;
            scrubLastSeek_ = -1.0;
            if (scrubWasPlaying_) setClipMediaPaused(trimClipId, true);
        };
        auto endScrub = [this, trimClipId] {
            if (scrubClipId_ == trimClipId && scrubPending_ >= 0.0)
                seekClipMedia(trimClipId, scrubPending_);
            uiScrubActive_ = false;
            scrubClipId_ = 0;
            scrubWasPlaying_ = false;
            scrubPending_ = -1.0;
            scrubLastSeek_ = -1.0;
        };
        auto scrubSeek = [this, trimClipId, updateClipProps,
                          duration](double seconds) {
            if (clipTrimBar_) clipTrimBar_->setPlayhead(seconds);
            if (clipPlayheadLabel_)
                clipPlayheadLabel_->setText(
                    QStringLiteral("%1 / %2 s").arg(seconds, 0, 'f', 2).arg(duration, 0, 'f', 2));
            updateClipProps([seconds](core::Clip& c) { c.playhead = seconds; });
            if (uiScrubActive_ && scrubClipId_ == trimClipId) {
                scrubPending_ = seconds;
                const double now = time_;
                if (scrubLastSeek_ < 0.0 || now - scrubLastSeek_ >= 0.033) {
                    scrubLastSeek_ = now;
                    seekClipMedia(trimClipId, seconds);
                }
                return;
            }
            seekClipMedia(trimClipId, seconds);
        };
        clipTrimBar_->onScrub = [beginScrub, endScrub](bool active) {
            if (active)
                beginScrub();
            else
                endScrub();
        };
        clipTrimBar_->onSeek = scrubSeek;
        clipTrimBar_->onStartChanged = [this, updateClipProps](double seconds) {
            updateClipProps([seconds](core::Clip& c) {
                c.cue_point = static_cast<float>(seconds);
            });
        };
        clipTrimBar_->onCueMoved = [this, updateClipProps](int index, double seconds,
                                                           bool commit) {
            updateClipProps([index, seconds](core::Clip& c) {
                if (index >= 0 && index < static_cast<int>(c.cue_points.size()))
                    c.cue_points[static_cast<size_t>(index)] = static_cast<float>(seconds);
            });
            if (commit) {
                QTimer::singleShot(0, this, [this] {
                    commitUndo(true);
                    rebuildInspector();
                    refreshAudioClipPanel();
                });
            }
        };
        clipTrimBar_->onRangeChanged = [this, updateClipProps](double in, double out,
                                                              bool inChanged) {
            updateClipProps([in, out](core::Clip& c) {
                c.in_point = static_cast<float>(in);
                c.out_point = static_cast<float>(out);
                if (c.cue_point >= 0.0f)
                    c.cue_point = static_cast<float>(
                        std::clamp(static_cast<double>(c.cue_point), in, out));
            });
            if (inChanged) scheduleTrimSnap();
        };
        clipTrimBar_->onCueToggled = [this, updateClipProps, layer, column,
                                      refreshCues](double seconds) {
            std::vector<float> cues;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const auto& clips = comp_.layers[layer].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                    return;
                cues = clips[column]->cue_points;
            }
            bool removed = false;
            for (auto it = cues.begin(); it != cues.end();) {
                if (std::fabs(static_cast<double>(*it) - seconds) < 0.2) {
                    it = cues.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
            if (!removed) cues.push_back(static_cast<float>(seconds));
            std::sort(cues.begin(), cues.end());
            updateClipProps([cues](core::Clip& c) { c.cue_points = cues; });
            if (clipTrimBar_) clipTrimBar_->setCuePoints(cues);
            refreshCues(cues);
        };
        auto* playbackRow = new QHBoxLayout();
        playbackRow->setSpacing(4);
        const QString playbackStyle = QStringLiteral(
            "QToolButton{border:1px solid #232326;border-radius:3px;background:#101012;"
            "color:#D8D8DC;font-size:11px;min-width:28px;padding:2px 6px;}"
            "QToolButton:hover{color:#80FFD2;border-color:#80FFD2;}");
        auto* reverseButton = new QToolButton(clipBody_);
        reverseButton->setText(QStringLiteral("\u25c0"));
        reverseButton->setToolTip(QStringLiteral("Play reverse"));
        ui::applyStoredStyle(reverseButton, playbackStyle);
        auto* pauseButton = new QToolButton(clipBody_);
        pauseButton->setText(QStringLiteral("II"));
        pauseButton->setToolTip(QStringLiteral("Pause"));
        ui::applyStoredStyle(pauseButton, playbackStyle);
        auto* playButton = new QToolButton(clipBody_);
        playButton->setText(QStringLiteral("\u25b6"));
        playButton->setToolTip(QStringLiteral("Play forward"));
        ui::applyStoredStyle(playButton, playbackStyle);
        auto* restartButton = new QToolButton(clipBody_);
        restartButton->setText(QStringLiteral("\u21ba"));
        restartButton->setToolTip(
            QStringLiteral("Restart from play start (cue, or In when unset)"));
        ui::applyStoredStyle(restartButton, playbackStyle);

        auto setDirection = [this, updateClipProps, trimClipId](int direction) {
            updateClipProps([direction](core::Clip& c) { c.direction = direction; });
            if (auto* combo = clipBody_->findChild<QComboBox*>(
                    QStringLiteral("transportDirection"))) {
                const QSignalBlocker block(combo);
                combo->setCurrentIndex(direction);
            }
        };
        connect(reverseButton, &QToolButton::clicked, this, [setDirection] {
            setDirection(1);
        });
        connect(pauseButton, &QToolButton::clicked, this, [setDirection, trimClipId] {
            setDirection(2);
            setClipMediaPaused(trimClipId, true);
        });
        connect(playButton, &QToolButton::clicked, this, [setDirection, trimClipId] {
            setDirection(0);
            setClipMediaPaused(trimClipId, false);
        });
        connect(restartButton, &QToolButton::clicked, this,
                [this, setDirection, trimClipId, layer, column, duration] {
                    double start = 0.0;
                    {
                        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                        if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                            const auto& clips = comp_.layers[layer].clips;
                            if (column >= 0 && column < static_cast<int>(clips.size()) &&
                                clips[column])
                                start = core::clipPlayStartSeconds(*clips[column], duration);
                        }
                    }
                    setDirection(0);
                    seekClipMedia(trimClipId, start);
                    setClipMediaPaused(trimClipId, false);
                });
        playbackRow->addWidget(reverseButton);
        playbackRow->addWidget(pauseButton);
        playbackRow->addWidget(playButton);
        playbackRow->addWidget(restartButton);
        playbackRow->addStretch();
        mediaLayout->addLayout(playbackRow);

        auto* positionRow = new QHBoxLayout();
        positionRow->setSpacing(6);
        auto* positionLabel = new QLabel(QStringLiteral("Position"), clipBody_);
        positionLabel->setFixedWidth(56);
        ui::applyStoredStyle(positionLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        clipPositionSlider_ = new FlatSlider(Qt::Horizontal, clipBody_);
        clipPositionSlider_->setRange(0, 1000);
        clipPositionSlider_->setValue(
            static_cast<int>(duration > 0.0 ? playhead / duration * 1000.0 : 0.0));
        clipPlayheadLabel_ = new QLabel(
            QStringLiteral("%1 / %2 s").arg(playhead, 0, 'f', 2).arg(duration, 0, 'f', 2),
            clipBody_);
        ui::applyStoredStyle(clipPlayheadLabel_, 
            QStringLiteral("color:#80FFD2;font-size:10px;"));
        connect(clipPositionSlider_, &QSlider::sliderPressed, this, beginScrub);
        connect(clipPositionSlider_, &QSlider::sliderMoved, this,
                [scrubSeek, duration](int value) {
                    scrubSeek((value / 1000.0) * duration);
                });
        connect(clipPositionSlider_, &QSlider::sliderReleased, this,
                [this, scrubSeek, endScrub, duration] {
                    scrubSeek((clipPositionSlider_->value() / 1000.0) * duration);
                    endScrub();
                });
        positionRow->addWidget(positionLabel);
        positionRow->addWidget(clipPositionSlider_, 1);
        positionRow->addWidget(clipPlayheadLabel_);
        mediaLayout->addLayout(positionRow);

        mediaLayout->addWidget(clipTrimBar_);
        auto* trimHint = new QLabel(
            QStringLiteral("Drag the white playhead to seek Â· drag In/Out to trim Â· "
                           "double-click for cue\n"
                           "In snaps to the nearest seekable keyframe (proxy â‰ˆ0.25 s)"),
            clipBody_);
        ui::applyStoredStyle(trimHint, QStringLiteral("color:#6E6E73;font-size:9px;"));
        mediaLayout->addWidget(trimHint);

        auto* trimRow = new QHBoxLayout();
        trimRow->setSpacing(5);

        auto makeTimeSpin = [this, duration](double value) {
            auto* spin = new QDoubleSpinBox(clipBody_);
            spin->setRange(0.0, duration);
            spin->setDecimals(2);
            spin->setSingleStep(0.05);
            spin->setSuffix(QStringLiteral(" s"));
            spin->setValue(value);
            return spin;
        };

        auto* inLabel = new QLabel(QStringLiteral("In"), clipBody_);
        ui::applyStoredStyle(inLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        trimRow->addWidget(inLabel);
        clipInSpin_ = makeTimeSpin(trimIn);
        clipInSpin_->setFixedWidth(104);
        trimRow->addWidget(clipInSpin_);

        auto* outLabel = new QLabel(QStringLiteral("Out"), clipBody_);
        ui::applyStoredStyle(outLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        trimRow->addWidget(outLabel);
        clipOutSpin_ = makeTimeSpin(trimOut);
        clipOutSpin_->setFixedWidth(104);
        trimRow->addWidget(clipOutSpin_);

        auto* resetTrim = new QPushButton(QStringLiteral("Reset"), clipBody_);
        resetTrim->setFixedHeight(22);
        trimRow->addWidget(resetTrim);

        auto* addCue = new QPushButton(QStringLiteral("Cue"), clipBody_);
        addCue->setFixedHeight(22);
        addCue->setToolTip(QStringLiteral("Add a cue at the current playhead"));
        trimRow->addWidget(addCue);

        trimRow->addStretch();
        mediaLayout->addLayout(trimRow);

        auto* cueRow = new QHBoxLayout();
        cueRow->setSpacing(4);
        auto* cuePrev = new QToolButton(clipBody_);
        cuePrev->setText(QStringLiteral("|<"));
        cuePrev->setToolTip(QStringLiteral("Previous cue"));
        ui::applyStoredStyle(cuePrev, playbackStyle);
        auto* cueNext = new QToolButton(clipBody_);
        cueNext->setText(QStringLiteral(">|"));
        cueNext->setToolTip(QStringLiteral("Next cue"));
        ui::applyStoredStyle(cueNext, playbackStyle);
        auto* cueLabel = new QLabel(QStringLiteral("Cues"), clipBody_);
        cueLabel->setFixedWidth(32);
        ui::applyStoredStyle(cueLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        auto* cueRemove = new QToolButton(clipBody_);
        cueRemove->setText(QStringLiteral("\u2212"));
        cueRemove->setToolTip(QStringLiteral("Remove selected cue"));
        ui::applyStoredStyle(cueRemove, playbackStyle);
        cueRow->addWidget(cuePrev);
        cueRow->addWidget(cueNext);
        cueRow->addWidget(cueLabel);
        cueRow->addWidget(clipCueCombo_, 1);
        cueRow->addWidget(cueRemove);
        mediaLayout->addLayout(cueRow);

        auto jumpCue = [this, trimClipId](int direction) {
            core::Clip current;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const int layer = lastCell_ ? lastCell_->first : -1;
                const int column = lastCell_ ? lastCell_->second : -1;
                if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
                const auto& clips = comp_.layers[layer].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                    return;
                current = *clips[column];
            }
            if (current.cue_points.empty()) return;
            const double position = clipMediaPosition(trimClipId);
            double target = -1.0;
            if (direction < 0) {
                for (float cue : current.cue_points)
                    if (static_cast<double>(cue) < position - 0.05) target = cue;
            } else {
                for (float cue : current.cue_points)
                    if (static_cast<double>(cue) > position + 0.05) {
                        target = cue;
                        break;
                    }
            }
            if (target < 0.0) return;
            seekClipMedia(trimClipId, target);
            if (clipTrimBar_) clipTrimBar_->setPlayhead(target);
            if (clipPlayheadLabel_)
                clipPlayheadLabel_->setText(
                    QStringLiteral("%1 / %2 s").arg(target, 0, 'f', 2).arg(
                        clipTrimBar_ ? clipTrimBar_->duration() : 0.0, 0, 'f', 2));
        };
        connect(cuePrev, &QToolButton::clicked, this, [jumpCue] { jumpCue(-1); });
        connect(cueNext, &QToolButton::clicked, this, [jumpCue] { jumpCue(1); });
        connect(clipCueCombo_, QOverload<int>::of(&QComboBox::activated), this,
                [this, trimClipId](int index) {
                    if (!clipCueCombo_ || index < 0) return;
                    const double target = clipCueCombo_->itemData(index).toDouble();
                    seekClipMedia(trimClipId, target);
                    if (clipTrimBar_) clipTrimBar_->setPlayhead(target);
                });
        connect(cueRemove, &QToolButton::clicked, this,
                [this, updateClipProps, refreshCues, layer, column] {
                    if (!clipCueCombo_ || clipCueCombo_->count() == 0) return;
                    const double target =
                        clipCueCombo_->currentData().toDouble();
                    std::vector<float> cues;
                    {
                        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                        const auto& clips = comp_.layers[layer].clips;
                        if (column < 0 || column >= static_cast<int>(clips.size()) ||
                            !clips[column])
                            return;
                        cues = clips[column]->cue_points;
                    }
                    cues.erase(std::remove_if(cues.begin(), cues.end(),
                                              [target](float cue) {
                                                  return std::fabs(static_cast<double>(cue) -
                                                                   target) < 0.2;
                                              }),
                               cues.end());
                    updateClipProps([cues](core::Clip& c) { c.cue_points = cues; });
                    if (clipTrimBar_) clipTrimBar_->setCuePoints(cues);
                    refreshCues(cues);
                });

        connect(clipInSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, updateClipProps](double value) {
                    const double out = clipOutSpin_ ? clipOutSpin_->value() : value + 0.05;
                    const double in = std::clamp(value, 0.0, out - 0.05);
                    if (clipInSpin_ && std::fabs(in - value) > 0.0001) {
                        const QSignalBlocker block(clipInSpin_);
                        clipInSpin_->setValue(in);
                    }
                    updateClipProps([in, out](core::Clip& c) {
                        c.in_point = static_cast<float>(in);
                        if (c.cue_point >= 0.0f)
                            c.cue_point = static_cast<float>(
                                std::clamp(static_cast<double>(c.cue_point), in, out));
                    });
                    if (clipTrimBar_) clipTrimBar_->setRange(in, out);
                    scheduleTrimSnap();
                });
        connect(clipOutSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, updateClipProps, duration](double value) {
                    const double in = clipInSpin_ ? clipInSpin_->value() : 0.0;
                    const double out = std::clamp(value, in + 0.05, duration);
                    if (clipOutSpin_ && std::fabs(out - value) > 0.0001) {
                        const QSignalBlocker block(clipOutSpin_);
                        clipOutSpin_->setValue(out);
                    }
                    updateClipProps([in, out](core::Clip& c) {
                        c.out_point = static_cast<float>(out);
                        if (c.cue_point >= 0.0f)
                            c.cue_point = static_cast<float>(
                                std::clamp(static_cast<double>(c.cue_point), in, out));
                    });
                    if (clipTrimBar_) clipTrimBar_->setRange(in, out);
                });
        connect(resetTrim, &QPushButton::clicked, this, [this, updateClipProps, duration] {
            updateClipProps([duration](core::Clip& c) {
                c.in_point = 0.0f;
                c.out_point = static_cast<float>(duration);
            });
            if (clipInSpin_) {
                const QSignalBlocker block(clipInSpin_);
                clipInSpin_->setValue(0.0);
            }
            if (clipOutSpin_) {
                const QSignalBlocker block(clipOutSpin_);
                clipOutSpin_->setValue(duration);
            }
            if (clipTrimBar_) clipTrimBar_->setRange(0.0, duration);
        });
        connect(addCue, &QPushButton::clicked, this, [this, updateClipProps, trimClipId,
                                                     layer, column, refreshCues] {
            double seconds = clipMediaPosition(trimClipId);
            std::vector<float> cues;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const auto& clips = comp_.layers[layer].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column])
                    return;
                cues = clips[column]->cue_points;
            }
            const bool exists = std::any_of(cues.begin(), cues.end(), [seconds](float cue) {
                return std::fabs(static_cast<double>(cue) - seconds) < 0.2;
            });
            if (!exists) cues.push_back(static_cast<float>(seconds));
            std::sort(cues.begin(), cues.end());
            updateClipProps([cues](core::Clip& c) { c.cue_points = cues; });
            if (clipTrimBar_) clipTrimBar_->setCuePoints(cues);
            refreshCues(cues);
        });

        auto* transportMode = new QComboBox(clipBody_);
        transportMode->addItem(QStringLiteral("Timeline"));
        transportMode->addItem(QStringLiteral("BPM"));
        transportMode->addItem(QStringLiteral("Slider / Manual"));
        transportMode->setToolTip(QStringLiteral(
            "Timeline uses Speed. BPM follows RONA's tempo: playback rate = multiplier Ã— "
            "RONA BPM / 120 (pitch-locked audio), with beat loop sized in beats. "
            "Manual holds the frame for scrubbing."));
        transportMode->setCurrentIndex(std::clamp(clip.transport_mode, 0, 2));
        addRow(mediaLayout, QStringLiteral("Clock"), transportMode);

        auto* cycle = new QDoubleSpinBox(clipBody_);
        cycle->setRange(0.25, 64.0);
        cycle->setDecimals(2);
        cycle->setSingleStep(0.25);
        cycle->setSuffix(QStringLiteral(" beats"));
        cycle->setValue(static_cast<double>(clip.beats));
        connect(cycle, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [updateClipProps](double value) {
                    updateClipProps([value](core::Clip& c) {
                        c.beats = static_cast<float>(value);
                    });
                });
        auto* cycleRow = new QWidget(clipBody_);
        auto* cycleLayout = new QHBoxLayout(cycleRow);
        cycleLayout->setContentsMargins(0, 0, 0, 0);
        cycleLayout->setSpacing(5);
        auto* cycleLabel = new QLabel(QStringLiteral("Cycle"), cycleRow);
        cycleLabel->setFixedWidth(56);
        ui::applyStoredStyle(cycleLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        cycleLayout->addWidget(cycleLabel);
        cycleLayout->addWidget(cycle, 1);
        mediaLayout->addWidget(cycleRow);
        cycleRow->setVisible(clip.transport_mode == 1 || clip.beat_loop > 0);

        auto applyRateUpdate = [this, applySetting, trimClipId] {
            const double before = clipMediaPosition(trimClipId);
            bpmRateTokens_.erase(trimClipId);
            const int token = ++speedTokens_[trimClipId];
            speedBefore_[trimClipId] = before;
            speedChangedAt_[trimClipId] = time_;
            applySetting("speed_percent", 0);
            if (before <= 0.02) return;
            QTimer::singleShot(220, this, [this, trimClipId, before, token] {
                const auto active = speedTokens_.find(trimClipId);
                if (active == speedTokens_.end() || active->second != token) return;
                seekClipMedia(trimClipId, before);
            });
        };

        auto* bpmRow = new QWidget(clipBody_);
        auto* bpmLayout = new QHBoxLayout(bpmRow);
        bpmLayout->setContentsMargins(0, 0, 0, 0);
        bpmLayout->setSpacing(5);
        auto* bpmLabel = new QLabel(QStringLiteral("Multiplier"), bpmRow);
        bpmLabel->setFixedWidth(56);
        ui::applyStoredStyle(bpmLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
        auto* multiplier = new QComboBox(bpmRow);
        const struct {
            const char* label;
            double value;
        } kMultipliers[] = {
            {"Freeze", 0.0}, {"1/16", 0.0625}, {"1/8", 0.125}, {"1/4", 0.25},
            {"1/2", 0.5},    {"1", 1.0},        {"2", 2.0},     {"4", 4.0},
            {"8", 8.0},      {"16", 16.0},
        };
        for (const auto& entry : kMultipliers)
            multiplier->addItem(QString::fromLatin1(entry.label), entry.value);
        if (auto* itemModel = qobject_cast<QStandardItemModel*>(multiplier->model())) {
            for (int i = 0; i < multiplier->count(); ++i) {
                const double value = multiplier->itemData(i).toDouble();
                if (value > 2.0) {
                    if (QStandardItem* item = itemModel->item(i)) {
                        item->setEnabled(false);
                        item->setToolTip(QStringLiteral(
                            "OBS media source is limited to 2x; higher multipliers need "
                            "a custom decoder."));
                    }
                }
            }
        }
        multiplier->setToolTip(QStringLiteral(
            "BPM Sync multiplier. OBS media playback supports 0.01xâ€“2x; 4x+ is "
            "reserved for a future custom decoder."));
        int multiplierIndex = multiplier->findData(static_cast<double>(clip.bpm_multiplier));
        if (multiplierIndex < 0) multiplierIndex = multiplier->findData(1.0);
        multiplier->setCurrentIndex(multiplierIndex);
        auto* resync = new QPushButton(QStringLiteral("Resync"), bpmRow);
        resync->setFixedHeight(22);
        resync->setToolTip(QStringLiteral("Jump back to In and restart this clip's beat phase"));
        ui::applyStoredStyle(resync, QStringLiteral(
            "QPushButton{background:#101012;border:1px solid #232326;border-radius:3px;"
            "color:#D8D8DC;font-size:10px;padding:0 6px;}"
            "QPushButton:hover{color:#80FFD2;border-color:#80FFD2;}"));
        auto* nudgeDown = new QToolButton(bpmRow);
        nudgeDown->setText(QStringLiteral("\u2212"));
        nudgeDown->setToolTip(QStringLiteral("Nudge BPM down 0.1"));
        ui::applyStoredStyle(nudgeDown, playbackStyle);
        auto* nudgeUp = new QToolButton(bpmRow);
        nudgeUp->setText(QStringLiteral("+"));
        nudgeUp->setToolTip(QStringLiteral("Nudge BPM up 0.1"));
        ui::applyStoredStyle(nudgeUp, playbackStyle);
        auto nudgeBpm = [this](float delta) {
            clock_.set_bpm(clock_.bpm() + delta);
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                comp_.bpm = clock_.bpm();
            }
            if (bpmBox_) {
                const QSignalBlocker block(bpmBox_);
                bpmBox_->setValue(clock_.bpm());
            }
            syncResolumeLink();
        };
        connect(nudgeDown, &QToolButton::clicked, this, [nudgeBpm] { nudgeBpm(-0.1f); });
        connect(nudgeUp, &QToolButton::clicked, this, [nudgeBpm] { nudgeBpm(0.1f); });
        bpmLayout->addWidget(bpmLabel);
        bpmLayout->addWidget(multiplier, 1);
        bpmLayout->addWidget(resync);
        bpmLayout->addWidget(nudgeDown);
        bpmLayout->addWidget(nudgeUp);
        mediaLayout->addWidget(bpmRow);
        clipMultiplierCombo_ = multiplier;
        bpmRow->setVisible(clip.transport_mode == 1);

        connect(multiplier, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, updateClipProps, applyRateUpdate, trimClipId](int index) {
                    const double value = clipMultiplierCombo_
                                             ? clipMultiplierCombo_->itemData(index).toDouble()
                                             : 1.0;
                    updateClipProps([value](core::Clip& c) { c.bpm_multiplier = value; });
                    if (value <= 0.0) setClipMediaPaused(trimClipId, true);
                    applyRateUpdate();
                });
        connect(resync, &QPushButton::clicked, this,
                [this, updateClipProps, trimClipId, trimIn, multiplier] {
                    updateClipProps([](core::Clip& c) { c.direction = 0; });
                    seekClipMedia(trimClipId, trimIn);
                    setClipMediaPaused(trimClipId,
                                       multiplier->currentData().toDouble() <= 0.0);
                });

        ModSlider* speedSlider = nullptr;
        if (mediaClip) {
            core::ModConfig speedConfig;
            speedConfig.base = std::clamp(clip.speed, 0.1f, 2.0f);
            speedConfig.min = 0.1f;
            speedConfig.max = 2.0f;
            speedConfig.modMin = 0.1f;
            speedConfig.modMax = 2.0f;
            auto* speed = new ModSlider(clipBody_);
            speed->setLabel(QStringLiteral("Speed"));
            speed->setRange(0.1f, 2.0f);
            speed->setDisplay(1.0f, QStringLiteral("x"));
            speed->setDefaultValue(1.0f);
            speed->setConfig(speedConfig);
            // OBS media speed is a source setting (10-200%) and cannot be modulated
            // without restarting the decoder every frame. Keep the slider honest.
            speed->setModulatable(false);
            speed->setOnChange(
                [this, updateClipProps, applySetting, clipId = clip.id,
                 transportMode = clip.transport_mode, direction = clip.direction,
                 playMode = clip.play_mode](const core::ModConfig& config) {
                    const float value = std::clamp(config.base, 0.1f, 2.0f);
                    const int percent =
                        std::clamp(static_cast<int>(std::lround(value * 100.0f)), 10, 200);
                    const bool restore =
                        transportMode != 2 && direction == 0 &&
                        playMode != core::PlayMode::Bounce;
                    bpmRateTokens_.erase(clipId);
                    const int token = ++speedTokens_[clipId];
                    speedBefore_[clipId] =
                        restore ? clipMediaPosition(clipId) : 0.0;
                    speedChangedAt_[clipId] = time_;
                    updateClipProps([value](core::Clip& c) { c.speed = value; });
                    // Debounce the source update: OBS restarts the decoder whenever
                    // speed_percent changes, so applying every drag step would stutter.
                    QTimer::singleShot(
                        180, this,
                        [this, applySetting, clipId, percent, restore, token] {
                            const auto active = speedTokens_.find(clipId);
                            if (active == speedTokens_.end() || active->second != token)
                                return;
                            const double before = speedBefore_[clipId];
                            applySetting("speed_percent", percent);
                            if (!restore || before <= 0.02) return;
                            // OBS restarted the media; put the playhead back.
                            QTimer::singleShot(220, this, [this, clipId, before, token] {
                                const auto now = speedTokens_.find(clipId);
                                if (now == speedTokens_.end() || now->second != token)
                                    return;
                                seekClipMedia(clipId, before);
                            });
                        });
                });
            speedSlider = speed;
            clipSpeedSlider_ = speed;
            mediaLayout->addWidget(speed);
            speed->setVisible(clip.transport_mode == 0);
        }

        connect(transportMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, updateClipProps, cycleRow, speedSlider, bpmRow,
                 applyRateUpdate](int index) {
                    updateClipProps([index](core::Clip& c) { c.transport_mode = index; });
                    auto* loop = clipBody_
                                     ? clipBody_->findChild<QComboBox*>(
                                           QStringLiteral("transportBeatLoop"))
                                     : nullptr;
                    cycleRow->setVisible(index == 1 || (loop && loop->currentIndex() > 0));
                    bpmRow->setVisible(index == 1);
                    if (speedSlider) speedSlider->setVisible(index == 0);
                    if (index == 0 || index == 1) applyRateUpdate();
                });

        if (mediaClip) {
            auto* playMode = new QComboBox(clipBody_);
            playMode->addItem(QStringLiteral("Loop"));
            playMode->addItem(QStringLiteral("Ping-Pong"));
            playMode->addItem(QStringLiteral("Random"));
            playMode->addItem(QStringLiteral("Play once & hold"));
            playMode->addItem(QStringLiteral("Play once & clear"));
            playMode->setCurrentIndex(
                clip.play_mode == core::PlayMode::Loop       ? 0
                : clip.play_mode == core::PlayMode::Bounce   ? 1
                : clip.play_mode == core::PlayMode::Random   ? 2
                : clip.play_mode == core::PlayMode::OnceHold ? 3
                                                             : 4);
            connect(playMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [updateClipProps](int index) {
                        updateClipProps([index](core::Clip& c) {
                            c.play_mode = index == 0   ? core::PlayMode::Loop
                                          : index == 1 ? core::PlayMode::Bounce
                                          : index == 2 ? core::PlayMode::Random
                                          : index == 3 ? core::PlayMode::OnceHold
                                                       : core::PlayMode::OnceClear;
                        });
                    });
            addRow(transport, QStringLiteral("Play mode"), playMode);
        }

        if (mediaClip) {
            auto* playAway = new QComboBox(clipBody_);
            playAway->addItem(QStringLiteral("Restart"));
            playAway->addItem(QStringLiteral("Continue"));
            playAway->addItem(QStringLiteral("Relative"));
            playAway->setCurrentIndex(
                clip.play_mode_away == core::PlayModeAway::Restart    ? 0
                : clip.play_mode_away == core::PlayModeAway::Continue ? 1
                                                                      : 2);
            playAway->setToolTip(QStringLiteral(
                "What happens when this clip is triggered again while active."));
            connect(playAway, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [updateClipProps](int index) {
                        updateClipProps([index](core::Clip& c) {
                            c.play_mode_away = index == 0   ? core::PlayModeAway::Restart
                                               : index == 1 ? core::PlayModeAway::Continue
                                                            : core::PlayModeAway::Relative;
                        });
                    });
            addRow(transport, QStringLiteral("Away"), playAway);
        }

        auto* direction = new QComboBox(clipBody_);
        direction->setObjectName(QStringLiteral("transportDirection"));
        direction->addItem(QStringLiteral("Forward"));
        direction->addItem(QStringLiteral("Reverse"));
        direction->addItem(QStringLiteral("Pause"));
        direction->addItem(QStringLiteral("Random"));
        direction->setCurrentIndex(std::clamp(clip.direction, 0, 3));
        connect(direction, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [updateClipProps](int index) {
                    updateClipProps([index](core::Clip& c) { c.direction = index; });
                });
        addRow(mediaLayout, QStringLiteral("Direction"), direction);

        auto* beatLoop = new QComboBox(clipBody_);
        beatLoop->setObjectName(QStringLiteral("transportBeatLoop"));
        beatLoop->addItem(QStringLiteral("Off"));
        beatLoop->addItem(QStringLiteral("1/1"));
        beatLoop->addItem(QStringLiteral("1/2"));
        beatLoop->addItem(QStringLiteral("1/4"));
        beatLoop->addItem(QStringLiteral("1/8"));
        beatLoop->addItem(QStringLiteral("1/16"));
        beatLoop->setCurrentIndex(std::clamp(clip.beat_loop, 0, 5));
        connect(beatLoop, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [updateClipProps, cycleRow, transportMode](int index) {
                    updateClipProps([index](core::Clip& c) { c.beat_loop = index; });
                    cycleRow->setVisible(index > 0 || transportMode->currentIndex() == 1);
                });
        addRow(mediaLayout, QStringLiteral("Beat loop"), beatLoop);

        auto* transitionDuration = new QDoubleSpinBox(clipBody_);
        transitionDuration->setRange(-1.0, 10.0);
        transitionDuration->setSingleStep(0.05);
        transitionDuration->setDecimals(2);
        transitionDuration->setSuffix(QStringLiteral(" s"));
        transitionDuration->setSpecialValueText(QStringLiteral("Layer default"));
        transitionDuration->setValue(clip.transition_secs);
        connect(transitionDuration, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [updateClipProps](double value) {
                    updateClipProps([value](core::Clip& c) {
                        c.transition_secs = static_cast<float>(value);
                    });
                });
        addRow(transport, QStringLiteral("Transition"), transitionDuration);
    }

    clipForm_->addStretch();
    // Wheel must scroll the inspector, never change controls (combo boxes, spin boxes,
    // sliders). Filter every freshly built widget in the panel.
    for (QWidget* widget : clipBody_->findChildren<QWidget*>())
        widget->installEventFilter(this);
    if (clipScroll_) {
        QTimer::singleShot(0, this, [this, savedInspectorScroll] {
            if (clipScroll_) clipScroll_->verticalScrollBar()->setValue(savedInspectorScroll);
        });
    }
}

void MainWindow::keyPressEvent(QKeyEvent* event) {
    QWidget* focus = QApplication::focusWidget();
    const bool textField = qobject_cast<QLineEdit*>(focus) != nullptr ||
                           qobject_cast<QAbstractSpinBox*>(focus) != nullptr;
    if (event->matches(QKeySequence::Undo)) {
        if (!textField) undo();
        return;
    }
    if (event->matches(QKeySequence::Redo)) {
        if (!textField) redo();
        return;
    }
    if (!textField && event->key() >= Qt::Key_1 && event->key() <= Qt::Key_9) {
        const int column = event->key() - Qt::Key_1;
        if (column < static_cast<int>(comp_.columns.size())) {
            selectedColumn_ = column;
            launchColumn(column);
            refreshGrid();
        }
        return;
    }
    if (!textField && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right ||
                       event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
        const int layers = static_cast<int>(comp_.layers.size());
        const int cols = static_cast<int>(comp_.columns.size());
        if (layers > 0 && cols > 0) {
            int l = lastCell_ ? lastCell_->first
                              : (selectedLayer_ >= 0 ? selectedLayer_ : layers - 1);
            int c = lastCell_ ? lastCell_->second
                              : (selectedColumn_ >= 0 ? selectedColumn_ : 0);
            l = std::clamp(l, 0, layers - 1);
            c = std::clamp(c, 0, cols - 1);
            // Visual row 0 is the top layer (layers - 1), so Up increments layer index and
            // Down decrements it.
            if (event->key() == Qt::Key_Left) c = std::max(0, c - 1);
            else if (event->key() == Qt::Key_Right) c = std::min(cols - 1, c + 1);
            else if (event->key() == Qt::Key_Up) l = std::min(layers - 1, l + 1);
            else if (event->key() == Qt::Key_Down) l = std::max(0, l - 1);
            selectCell(l, c);
            bool hasClip = false;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                const auto& clips = comp_.layers[l].clips;
                hasClip = c >= 0 && c < static_cast<int>(clips.size()) && clips[c];
            }
            if (hasClip) setPreview(l, c);
            if (bodyScroll_) {
                const size_t idx = static_cast<size_t>(l) * cols + c;
                if (idx < cells_.size() && cells_[idx])
                    bodyScroll_->ensureWidgetVisible(cells_[idx], 16, 16);
            }
            event->accept();
            return;
        }
    }
    if (!textField && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        !(event->modifiers() & Qt::ControlModifier) && lastCell_) {
        const int l = lastCell_->first;
        const int c = lastCell_->second;
        trigger(l, c);
        bool hasClip = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (l >= 0 && l < static_cast<int>(comp_.layers.size())) {
                const auto& clips = comp_.layers[l].clips;
                hasClip = c >= 0 && c < static_cast<int>(clips.size()) && clips[c];
            }
        }
        if (hasClip) setPreview(l, c);
        event->accept();
        return;
    }
    if (!textField && (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) &&
        lastCell_) {
        clearClip(lastCell_->first, lastCell_->second);
        event->accept();
        return;
    }
    if (!textField && event->key() == Qt::Key_F2 && lastCell_) {
        const int cols = static_cast<int>(comp_.columns.size());
        const size_t idx =
            static_cast<size_t>(lastCell_->first) * cols + lastCell_->second;
        if (idx < cells_.size() && cells_[idx]) {
            renameClip(lastCell_->first, lastCell_->second);
            event->accept();
            return;
        }
    }
    if (!textField && event->key() == Qt::Key_P && lastCell_) {
        setPreview(lastCell_->first, lastCell_->second);
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        bool hadPreview = false;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            hadPreview = mix_.preview.clip.has_value();
            if (hadPreview) {
                mix_.preview.clip.reset();
                previewCell_.reset();
            }
        }
        if (hadPreview) {
            lastEsc_ = -1.0;
            refreshGrid();
            applyPreviewSource();
            return;
        }
        if (lastEsc_ >= 0.0 && time_ - lastEsc_ < 0.8) {
            clearAllLayers();
            lastEsc_ = -1.0;
        } else {
            lastEsc_ = time_;
        }
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::advanceAutopilotLocked(size_t layer, const core::Clip& clip) {
    if (clip.autopilot == core::Autopilot::Off) return;
    auto& rt = mix_.layers[layer];
    if (!rt.active) return;
    const auto& clips = comp_.layers[layer].clips;
    std::vector<size_t> occupied;
    occupied.reserve(clips.size());
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i]) occupied.push_back(i);
    if (occupied.empty()) return;

    std::optional<size_t> target;
    if (clip.autopilot == core::Autopilot::Random) {
        if (clip.autopilot_random == core::AutopilotRandom::Other) {
            std::vector<size_t> candidates;
            for (size_t i : occupied)
                if (i != *rt.active) candidates.push_back(i);
            if (candidates.empty()) candidates = occupied;
            target = candidates[static_cast<size_t>(std::rand()) % candidates.size()];
        } else if (clip.autopilot_random == core::AutopilotRandom::Bag) {
            auto& bag = autopilotBags_[static_cast<int>(layer)];
            bag.erase(std::remove(bag.begin(), bag.end(), *rt.active), bag.end());
            if (bag.empty()) bag = occupied;
            if (!bag.empty()) {
                const size_t pick = static_cast<size_t>(std::rand()) % bag.size();
                target = bag[pick];
                bag.erase(bag.begin() + static_cast<std::ptrdiff_t>(pick));
            }
        } else {
            target = occupied[static_cast<size_t>(std::rand()) % occupied.size()];
        }
    } else {
        std::vector<bool> has;
        has.reserve(clips.size());
        for (const auto& c : clips) has.push_back(static_cast<bool>(c));
        if (!clip.autopilot_loop &&
            (clip.autopilot == core::Autopilot::Next ||
             clip.autopilot == core::Autopilot::Previous)) {
            if (clip.autopilot == core::Autopilot::Next) {
                for (size_t i : occupied)
                    if (i > *rt.active) {
                        target = i;
                        break;
                    }
            } else {
                for (size_t i : occupied)
                    if (i < *rt.active) target = i;
            }
        } else {
            const double r = static_cast<double>(std::rand() % 1000) / 1000.0;
            target = core::autopilot_column(has, *rt.active, clip.autopilot, r);
            if (!target && clip.autopilot_loop) {
                if (clip.autopilot == core::Autopilot::First) target = occupied.back();
                else if (clip.autopilot == core::Autopilot::Last) target = occupied.front();
            }
        }
    }
    if (target && (*target >= clips.size() || !clips[*target])) target.reset();
    if (!target) {
        rt.active_since = time_;
        return;
    }

    rt.active = *target;
    rt.active_deck = comp_.current_deck;
    rt.clip_id = clips[*target] ? clips[*target]->id : 0;
    rt.generation++;
    rt.active_since = time_;
    rt.queued.reset();
    rt.queuedClear = false;
    if (layer < errorColumn_.size()) errorColumn_[layer].reset();
}

void MainWindow::handleEndedLocked(size_t layer, uint64_t clipId) {
    if (layer >= mix_.layers.size() || layer >= comp_.layers.size()) return;
    auto& rt = mix_.layers[layer];
    if (rt.clip_id != clipId || !rt.active) return;

    const core::Clip* active = render::activeClipFor(comp_, rt, layer);
    if (!active) return;
    const core::Clip& clip = *active;

    if (clip.play_mode == core::PlayMode::OnceClear) {
        rt.active.reset();
        rt.active_deck = render::kNoActiveDeck;
        rt.clip_id = 0;
        rt.generation++;
        return;
    }
    // Autopilot walks the visible deck's grid; a clip still playing from a deck the user
    // switched away from is left alone instead of being replaced by a clip from this deck.
    if (render::runtimeActiveInCurrentDeck(rt, comp_.current_deck))
        advanceAutopilotLocked(layer, clip);
}
void MainWindow::addVideo(const QString& path) {
    if (placeClip(makeVideoClip(path))) ensureProxyForLastClip(path.toStdString());
}

bool MainWindow::placeClip(core::Clip clip) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());

    int layer = addLayerBox_ ? addLayerBox_->currentIndex() : 0;
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) layer = 0;

    // A layer may have fewer slots than the composition columns (older projects); loading a
    // clip must use the existing empty grid slots before adding another column.
    for (auto& l : comp_.layers)
        if (l.clips.size() < comp_.columns.size()) l.clips.resize(comp_.columns.size());

    int col = firstEmptyColumn(layer);
    if (col < 0) {
        layer = firstLayerWithEmptySlot();
        if (layer < 0) {
            comp_.columns.push_back(
                core::Column{"Column " + std::to_string(comp_.columns.size() + 1)});
            for (auto& l : comp_.layers) l.clips.push_back(std::nullopt);
            layer = 0;
            rebuildGrid();
        }
        col = firstEmptyColumn(layer);
    }
    if (col < 0) return false;

    clip.id = comp_.next_id++;
    comp_.layers[layer].clips[col] = std::move(clip);
    lastCell_ = std::make_pair(layer, col);
    selectedLayer_ = layer;
    selectedColumn_ = col;
    refreshGrid();
    // Loading a source into a cell must not start it: the composition monitor stays as it
    // is until the user triggers the cell.
    rebuildInspector();
    return true;
}

bool MainWindow::placeClipAt(int layer, int column, core::Clip clip, bool fire) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return false;
    if (column < 0 || column >= static_cast<int>(comp_.columns.size())) return false;

    auto& clips = comp_.layers[layer].clips;
    if (clips.size() < comp_.columns.size()) clips.resize(comp_.columns.size());
    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());

    clip.id = comp_.next_id++;
    const bool hadExistingMidi =
        clips[column] && (core::isPureMidiClipSource(clips[column]->source) ||
                          !clips[column]->midi_clip.notes.empty());
    const bool wasActiveHere =
        mix_.layers.size() > static_cast<size_t>(layer) &&
        render::runtimeActiveInDeck(mix_.layers[layer], comp_.current_deck,
                                    static_cast<size_t>(column));
    if (hadExistingMidi && clip.midi_clip.notes.empty() &&
        !core::isPureMidiClipSource(clip.source)) {
        // Dropping a Visual / Video Source / Media File onto an existing MIDI Clip attaches
        // the visual while preserving all existing MIDI notes!
        clip.midi_clip = clips[column]->midi_clip;
        if (core::isPureMidiClipSource(clips[column]->source) && !clips[column]->name.empty()) {
            clip.name = clips[column]->name + " + " + clip.name;
        }
        // If a pure visual node-graph generator was dropped onto a MIDI Clip, auto-wire a
        // `MIDI In (env)` modulator so the visual pulses to the MIDI Clip notes immediately!
        if (clip.source.value("id", std::string()) == "rona_nodes" &&
            clip.source.contains("settings") && clip.source["settings"].is_object() &&
            clip.source["settings"].contains("graph")) {
            core::NodeGraph g;
            const auto& gj = clip.source["settings"]["graph"];
            if (gj.is_object()) g = core::NodeGraph::fromJson(gj);
            else if (gj.is_string()) {
                const auto p = core::json::parse(gj.get<std::string>(), nullptr, false);
                if (!p.is_discarded()) g = core::NodeGraph::fromJson(p);
            }
            bool hasAudioOrMidiIn = false;
            for (const auto& n : g.nodes) {
                if (n.type == "midi_in" || n.type == "audio_output") hasAudioOrMidiIn = true;
            }
            if (!hasAudioOrMidiIn && !g.nodes.empty()) {
                uint32_t maxId = 0;
                uint32_t visId = 0;
                std::string modPort;
                static constexpr const char* kReactivePorts[] = {
                    "pulse", "morph", "size", "scale", "growth", "amp", "amount", "count", "glow"};
                for (const auto& n : g.nodes) {
                    maxId = std::max(maxId, n.id);
                    if (visId == 0 && n.type != "output" && n.type != "frame") {
                        if (const auto* spec = core::findNodeType(n.type)) {
                            for (const char* cand : kReactivePorts) {
                                for (const auto& inp : spec->inputs) {
                                    if (inp.name == cand &&
                                        inp.type == core::NodePortType::Float) {
                                        visId = n.id;
                                        modPort = cand;
                                        break;
                                    }
                                }
                                if (!modPort.empty()) break;
                            }
                        }
                    }
                }
                core::NodeGraphNode mIn;
                mIn.id = maxId + 1;
                mIn.type = "midi_in";
                mIn.x = 40.0f;
                mIn.y = 260.0f;
                if (const auto* mSpec = core::findNodeType("midi_in"))
                    mIn.params = core::defaultParams(*mSpec);
                g.nodes.push_back(mIn);
                if (visId != 0 && !modPort.empty()) {
                    g.cables.push_back(core::NodeGraphCable{mIn.id, "env", visId, modPort});
                }
                clip.source["settings"]["graph"] = g.toJson();
            }
        }
        if (wasActiveHere) fire = true;
    }
    const uint64_t replacedId = clips[column] ? clips[column]->id : 0;
    clips[column] = std::move(clip);
    forgetClipState(replacedId);
    if (mix_.layers.size() > static_cast<size_t>(layer)) {
        auto& rt = mix_.layers[layer];
        if (rt.queued && *rt.queued == static_cast<size_t>(column)) rt.queued.reset();
        if (render::runtimeActiveInDeck(rt, comp_.current_deck,
                                        static_cast<size_t>(column))) {
            // Replacing the playing cell must not silently start the new clip.
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
        }
    }
    lastCell_ = std::make_pair(layer, column);
    selectedLayer_ = layer;
    selectedColumn_ = column;
    if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
        previewCell_->second == static_cast<size_t>(column)) {
        mix_.preview.clip = *clips[column];
        mix_.preview.generation++;
    }
    refreshGrid();
    if (fire) trigger(layer, column);
    rebuildInspector();
    return true;
}

void MainWindow::filterSourceTree(const QString& text) {
    if (!sourceList_) return;
    const QString needle = text.trimmed().toLower();
    auto filterItem = [&](auto& self, QTreeWidgetItem* item, bool ancestorMatched) -> bool {
        const bool isSection =
            item->data(0, SourceKindRole).toString() == QStringLiteral("section");
        const bool selfMatch =
            !isSection && !needle.isEmpty() && item->text(0).toLower().contains(needle);
        const bool passDown = ancestorMatched || selfMatch;

        if (item->childCount() == 0) {
            const bool show = needle.isEmpty() || passDown;
            item->setHidden(!show);
            return show;
        }

        bool anyChild = false;
        for (int c = 0; c < item->childCount(); ++c) {
            if (self(self, item->child(c), passDown)) {
                anyChild = true;
            }
        }
        const bool show = needle.isEmpty() || passDown || anyChild;
        item->setHidden(!show);
        if (isSection || (!needle.isEmpty() && (selfMatch || anyChild))) {
            item->setExpanded(true);
        }
        return show;
    };

    for (int s = 0; s < sourceList_->topLevelItemCount(); ++s) {
        filterItem(filterItem, sourceList_->topLevelItem(s), false);
    }
}

void MainWindow::refreshEffectList() {
    if (!effectList_) return;
    effectList_->clear();

    auto* section = new QTreeWidgetItem(effectList_);
    section->setText(0, QStringLiteral("VIDEO EFFECTS"));
    section->setFlags(Qt::ItemIsEnabled);
    section->setFirstColumnSpanned(true);
    QFont sectionFont = section->font(0);
    sectionFont.setBold(true);
    section->setFont(0, sectionFont);
    section->setForeground(0, ui::themedColor("#7E8A86"));

    auto makeRow = [](QTreeWidgetItem* parent, const QString& text, const QString& kind,
                      const QString& token, const QString& tip) {
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, text);
        item->setData(0, SourceKindRole, kind);
        item->setData(0, SourceTokenRole, token);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        if (!tip.isEmpty()) item->setToolTip(0, tip);
        return item;
    };

    for (const core::EffectSpec& spec : core::effectSpecs()) {
        const QString kind = QString::fromStdString(spec.kind);
        const QString label = QString::fromStdString(spec.label);
        const QString token = QStringLiteral("fx:") + kind;
        if (spec.presets.empty()) {
            makeRow(section, label, QStringLiteral("effect"), token,
                    QString::fromStdString(spec.category));
            continue;
        }
        auto* family = makeRow(section, label, QStringLiteral("effect"), token,
                               QStringLiteral("Double-click for the default settings"));
        QFont familyFont = family->font(0);
        familyFont.setWeight(QFont::DemiBold);
        family->setFont(0, familyFont);
        for (const core::EffectPresetSpec& preset : spec.presets) {
            makeRow(family, QString::fromStdString(preset.name), QStringLiteral("effectpreset"),
                    token + QLatin1Char('/') + QString::fromStdString(preset.id),
                    QStringLiteral("Preset of %1").arg(label));
        }
    }
    section->setExpanded(true);
    filterEffectTree(effectSearch_ ? effectSearch_->text() : QString());
}

void MainWindow::filterEffectTree(const QString& text) {
    if (!effectList_) return;
    const QString needle = text.trimmed().toLower();
    for (int s = 0; s < effectList_->topLevelItemCount(); ++s) {
        QTreeWidgetItem* section = effectList_->topLevelItem(s);
        bool any = false;
        for (int i = 0; i < section->childCount(); ++i) {
            QTreeWidgetItem* row = section->child(i);
            const bool self = row->text(0).toLower().contains(needle);
            bool childMatch = false;
            for (int c = 0; c < row->childCount(); ++c) {
                QTreeWidgetItem* child = row->child(c);
                const bool match =
                    needle.isEmpty() || self || child->text(0).toLower().contains(needle);
                child->setHidden(!match);
                childMatch = childMatch || match;
                if (!needle.isEmpty() && match) row->setExpanded(true);
            }
            const bool show = needle.isEmpty() || self || childMatch;
            row->setHidden(!show);
            any = any || show;
            if (!needle.isEmpty() && self) row->setExpanded(true);
        }
        section->setHidden(!any);
        section->setExpanded(true);
    }
}

void MainWindow::setEffectScope(EffectScope scope) {
    effectScope_ = scope;
    if (!effectScopeLabel_) return;
    effectScopeLabel_->setText(
        scope == EffectScope::Clip
            ? QStringLiteral("Adds to: selected clip")
            : scope == EffectScope::Layer ? QStringLiteral("Adds to: selected layer")
                                          : QStringLiteral("Adds to: composition"));
}

void MainWindow::rebuildLayerEffects() {
    if (!layerEffectsBody_) return;
    std::vector<core::Effect> effects;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (selectedLayer_ >= 0 &&
            selectedLayer_ < static_cast<int>(comp_.layers.size()))
            effects = comp_.layers[selectedLayer_].effects;
    }
    auto edit = [this](const std::function<void(std::vector<core::Effect>&)>& change) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (selectedLayer_ < 0 || selectedLayer_ >= static_cast<int>(comp_.layers.size()))
            return;
        change(comp_.layers[selectedLayer_].effects);
    };
    buildEffectScopeStack(
        layerPanel_, layerEffectsBody_, effects, edit,
        [this] { refreshLayerPanel(); }, [this] {
            setEffectScope(EffectScope::Layer);
            if (effectsDock_) showPanelDock(effectsDock_);
        });
}

void MainWindow::rebuildCompositionEffects() {
    if (!compEffectsBody_) return;
    std::vector<core::Effect> effects;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        effects = comp_.effects;
    }
    auto edit = [this](const std::function<void(std::vector<core::Effect>&)>& change) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        change(comp_.effects);
    };
    QWidget* host = compEffectsBody_->parentWidget() ? compEffectsBody_->parentWidget()
                                                     : this;
    buildEffectScopeStack(
        host, compEffectsBody_, effects, edit,
        [this] { rebuildCompositionEffects(); }, [this] {
            setEffectScope(EffectScope::Composition);
            if (effectsDock_) showPanelDock(effectsDock_);
        });
}

void MainWindow::addEffectToSelectedTarget(const QString& kind, const QString& presetId) {
    const core::EffectSpec* spec = core::findEffectSpec(kind.toStdString());
    if (!spec) return;
    core::Effect effect = core::makeEffect(*spec, presetId.toStdString());

    if (effectScope_ == EffectScope::Layer) {
        if (selectedLayer_ < 0) {
            setStatusNotice(QStringLiteral("Select a layer first"));
            return;
        }
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (selectedLayer_ >= static_cast<int>(comp_.layers.size())) return;
            comp_.layers[selectedLayer_].effects.push_back(effect);
        }
        refreshLayerPanel();
        setStatusNotice(QStringLiteral("Effect added to layer: %1")
                            .arg(QString::fromStdString(spec->label)));
        return;
    }

    if (effectScope_ == EffectScope::Composition) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.effects.push_back(effect);
        }
        rebuildCompositionEffects();
        setStatusNotice(QStringLiteral("Effect added to composition: %1")
                            .arg(QString::fromStdString(spec->label)));
        return;
    }

    if (selectedLayer_ < 0 || selectedColumn_ < 0) {
        setStatusNotice(QStringLiteral("Select a clip first"));
        return;
    }
    bool added = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (selectedLayer_ >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[selectedLayer_].clips;
        if (selectedColumn_ >= static_cast<int>(clips.size()) || !clips[selectedColumn_])
            return;
        core::Clip& clip = *clips[selectedColumn_];
        clip.effects.push_back(effect);
        if (previewCell_ && previewCell_->first == static_cast<size_t>(selectedLayer_) &&
            previewCell_->second == static_cast<size_t>(selectedColumn_))
            mix_.preview.clip = clip;
        added = true;
    }
    if (!added) {
        setStatusNotice(QStringLiteral("Select a clip first"));
        return;
    }
    rebuildInspector();
    setStatusNotice(QStringLiteral("Effect added to clip: %1")
                        .arg(QString::fromStdString(spec->label)));
}

void MainWindow::addEffectToClipAt(int layer, int column, const QString& effectToken) {
    const int slash = effectToken.indexOf(QLatin1Char('/'));
    const QString kind = slash < 0 ? effectToken : effectToken.left(slash);
    const QString presetId = slash < 0 ? QString() : effectToken.mid(slash + 1);
    const core::EffectSpec* spec = core::findEffectSpec(kind.toStdString());
    if (!spec) return;
    core::Effect effect = core::makeEffect(*spec, presetId.toStdString());

    bool added = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[static_cast<size_t>(layer)].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) ||
            !clips[static_cast<size_t>(column)]) {
            setStatusNotice(QStringLiteral("Drop or load a clip on this slot first before adding an effect"));
            return;
        }
        core::Clip& clip = *clips[static_cast<size_t>(column)];
        clip.effects.push_back(effect);
        if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
            previewCell_->second == static_cast<size_t>(column)) {
            mix_.preview.clip = clip;
        }
        lastCell_ = std::make_pair(layer, column);
        selectedLayer_ = layer;
        selectedColumn_ = column;
        added = true;
    }
    if (!added) return;
    commitUndo(true);
    refreshGrid();
    rebuildInspector();
    if (clipDock_) showPanelDock(clipDock_);
    setStatusNotice(QStringLiteral("Effect added to clip: %1")
                        .arg(QString::fromStdString(spec->label)));
}

void MainWindow::showSourceTreeMenu(const QPoint& position) {
    if (!sourceList_) return;
    QTreeWidgetItem* item = sourceList_->itemAt(position);
    if (!item) return;
    const QString kind = item->data(0, SourceKindRole).toString();
    if (kind.isEmpty() || kind == QStringLiteral("section")) return;
    const QString token = item->data(0, SourceTokenRole).toString();

    QMenu menu(this);
    QAction* add = menu.addAction(QStringLiteral("Add to selected layer"));
    QAction* rename = nullptr;
    QAction* remove = nullptr;
    if (kind == QStringLiteral("user")) {
        menu.addSeparator();
        rename = menu.addAction(QStringLiteral("Rename\u2026"));
        remove = menu.addAction(QStringLiteral("Delete\u2026"));
    }
    QAction* chosen = menu.exec(sourceList_->viewport()->mapToGlobal(position));
    if (!chosen) return;
    if (chosen == add) {
        addCuratedSource(token);
        return;
    }

    if (kind != QStringLiteral("user")) return;
    const std::string key = token.mid(5).toStdString();
    const std::string dir = Paths::presetsDir().toStdString();
    auto presets = core::loadUserPresets(dir);
    auto found = std::find_if(presets.begin(), presets.end(),
                              [&](const core::UserSourcePreset& preset) {
                                  return preset.key == key;
                              });
    if (found == presets.end()) return;

    if (chosen == rename) {
        bool ok = false;
        const QString name = QInputDialog::getText(
            this, QStringLiteral("Rename preset"), QStringLiteral("Preset name"),
            QLineEdit::Normal, QString::fromStdString(found->name), &ok);
        if (!ok || name.trimmed().isEmpty()) return;
        found->name = name.trimmed().toStdString();
        std::string error;
        if (!core::saveUserPreset(dir, *found, &error)) {
            QMessageBox::warning(this, QStringLiteral("Preset"),
                                 QString::fromStdString(error));
            return;
        }
        refreshSourceList();
        setStatusNotice(QStringLiteral("Preset renamed"));
    } else if (chosen == remove) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Delete preset"),
            QStringLiteral("Delete \"%1\"? This removes the stored preset file.")
                .arg(QString::fromStdString(found->name)));
        if (answer != QMessageBox::Yes) return;
        core::deleteUserPreset(dir, key);
        refreshSourceList();
        setStatusNotice(QStringLiteral("Preset deleted"));
    }
}

void MainWindow::addFamilyAt(const QString& familyId, const QString& presetId, int layer,
                             int column) {
    const core::SourceFamily* family = core::findSourceFamily(familyId.toStdString());
    if (!family) return;
    core::json settings = core::familySettings(*family, presetId.toStdString(), comp_.bpm,
                                               static_cast<int>(comp_.width),
                                               static_cast<int>(comp_.height));
    core::json source{{"id", "rona_nodes"},
                      {"type", "obs"},
                      {"label", family->name},
                      {"settings", std::move(settings)}};
    core::Clip clip;
    clip.name = core::familyClipName(*family, presetId.toStdString());
    clip.source = std::move(source);
    if (layer >= 0 && column >= 0)
        placeClipAt(layer, column, std::move(clip), false);
    else
        placeClip(std::move(clip));
}

void MainWindow::addUserPresetAt(const QString& key, int layer, int column) {
    const std::string dir = Paths::presetsDir().toStdString();
    const auto presets = core::loadUserPresets(dir);
    auto found = std::find_if(presets.begin(), presets.end(),
                              [&](const core::UserSourcePreset& preset) {
                                  return preset.key == key.toStdString();
                              });
    if (found == presets.end()) {
        setStatusNotice(QStringLiteral("Preset not found"));
        return;
    }
    core::json source;
    std::string error;
    if (!core::instantiateUserPreset(*found, source, &error)) {
        QMessageBox::warning(this, QStringLiteral("Preset"),
                             QString::fromStdString(error));
        return;
    }
    core::Clip clip;
    clip.name = found->name;
    clip.source = std::move(source);
    const bool placed = layer >= 0 && column >= 0
                            ? placeClipAt(layer, column, std::move(clip), false)
                            : placeClip(std::move(clip));
    if (placed) syncCodePages();
}

void MainWindow::saveSourcePreset(int layer, int column) {
    core::Clip snapshot;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        snapshot = *clips[column];
    }
    core::UserSourcePreset preset;
    std::string error;
    if (!core::captureUserPreset(snapshot, preset, &error)) {
        QMessageBox::warning(this, QStringLiteral("Save preset"),
                             QString::fromStdString(error));
        return;
    }

    const std::string dir = Paths::presetsDir().toStdString();
    const auto existing = core::loadUserPresets(dir);
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Save source preset"), QStringLiteral("Preset name"),
        QLineEdit::Normal, QString::fromStdString(preset.name), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    preset.name = name.trimmed().toStdString();
    for (const core::UserSourcePreset& entry : existing) {
        if (QString::fromStdString(entry.name).compare(name.trimmed(),
                                                       Qt::CaseInsensitive) != 0)
            continue;
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Overwrite preset"),
            QStringLiteral("A preset named \"%1\" already exists. Replace it?").arg(name));
        if (answer != QMessageBox::Yes) return;
        preset.key = entry.key;
        break;
    }
    if (!core::saveUserPreset(dir, preset, &error)) {
        QMessageBox::warning(this, QStringLiteral("Save preset"),
                             QString::fromStdString(error));
        return;
    }
    refreshSourceList();
    setStatusNotice(QStringLiteral("Preset saved: %1").arg(name));
}

void MainWindow::addCuratedSource(const QString& id) { addCuratedSourceAt(id, -1, -1); }

void MainWindow::addCuratedSourceAt(const QString& id, int layer, int column) {
    if (id.startsWith(QStringLiteral("midi_clip:"))) {
        const QString sub = id.mid(10);
        int targetLayer = layer >= 0 ? layer : (selectedLayer_ >= 0 ? selectedLayer_ : firstLayerWithEmptySlot());
        if (targetLayer < 0) targetLayer = 0;
        int targetCol = column >= 0 ? column : firstEmptyColumn(targetLayer);
        if (targetCol < 0) targetCol = 0;

        core::MidiClipData init;
        init.length_beats = 4.0f;
        std::string suggestedInst = "poly_synth";
        QString title = QStringLiteral("MIDI Clip");
        static uint32_t sQuickSeed = 101;
        sQuickSeed += 37;

        if (sub == QStringLiteral("drum")) {
            init.view_mode = 1;
            core::DrumPatternGenOptions dopts;
            dopts.genre_a = "house";
            dopts.density = 0.55;
            dopts.variation = 0.25;
            init.notes = core::generateDrumPattern(core::defaultDrumPadVoices(false), 4.0, 4, dopts, sQuickSeed);
            suggestedInst = "drum_player";
            title = QStringLiteral("Drum Groove");
        } else if (sub == QStringLiteral("bassline")) {
            core::MidiPartGenOptions popts;
            popts.part = core::MidiPartKind::Bassline;
            popts.genre_a = "techno";
            popts.density = 0.55;
            popts.variation = 0.30;
            // Cycle the eight kick/bass style profiles so repeated quick adds yield
            // different genre-aware basslines instead of always the same techno part.
            const auto& bassStyles = core::midiBassStyles();
            if (!bassStyles.empty()) {
                const size_t styleIdx = ((sQuickSeed / 37u) % bassStyles.size());
                popts.bass_style = bassStyles[styleIdx].id;
                title = QStringLiteral("Bassline - %1").arg(QString::fromLatin1(bassStyles[styleIdx].name));
            } else {
                title = QStringLiteral("Bassline");
            }
            init.notes = core::generateMidiPart(8.0, 4, popts, sQuickSeed);
            init.length_beats = 8.0f;
            suggestedInst = "model_d";
        } else if (sub == QStringLiteral("pad")) {
            init.length_beats = 8.0f;
            core::MidiPartGenOptions popts;
            popts.part = core::MidiPartKind::Pad;
            popts.genre_a = "deep-house";
            popts.density = 0.60;
            init.notes = core::generateMidiPart(8.0, 4, popts, sQuickSeed);
            suggestedInst = "wavetable";
            title = QStringLiteral("Pad Chords");
        } else if (sub == QStringLiteral("melody")) {
            init.length_beats = 8.0f;
            core::MidiPartGenOptions popts;
            popts.part = core::MidiPartKind::Melody;
            popts.genre_a = "house";
            popts.density = 0.60;
            init.notes = core::generateMidiPart(8.0, 4, popts, sQuickSeed);
            suggestedInst = "poly_synth";
            title = QStringLiteral("Melody Motif");
        }
        createMidiClipAt(targetLayer, targetCol, init, suggestedInst, title);
        showPanelDock(midiClipDock_);
        return;
    }
    if (id.startsWith(QStringLiteral("family:"))) {
        const QString rest = id.mid(7);
        const int slash = rest.indexOf(QLatin1Char('/'));
        addFamilyAt(slash < 0 ? rest : rest.left(slash),
                    slash < 0 ? QString() : rest.mid(slash + 1), layer, column);
        return;
    }
    if (id.startsWith(QStringLiteral("user:"))) {
        addUserPresetAt(id.mid(5), layer, column);
        return;
    }
    core::json source = core::json::object();
    source["type"] = "obs";
    source["id"] = id.toStdString();
    core::json settings = core::json::object();
    QString name = id;
    if (id == QStringLiteral("ffmpeg_source")) {
        const QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Add media"), QString(),
            QStringLiteral("Media (*.mov *.mp4 *.mkv *.webm *.avi *.mxf *.mp3 *.wav "
                           "*.ogg *.aac *.flac *.m4a);;All files (*)"));
        if (file.isEmpty()) return;
        settings["is_local_file"] = true;
        settings["local_file"] = file.toStdString();
        settings["looping"] = true;
        settings["restart_on_activate"] = false;
        settings["clear_on_media_end"] = false;
        settings["hw_decode"] = true;
        name = QFileInfo(file).completeBaseName();
    } else if (id == QStringLiteral("rona_media")) {
        const QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Add media (native decoder)"), QString(),
            QStringLiteral("Media (*.mov *.mp4 *.mkv *.webm *.avi);;All files (*)"));
        if (file.isEmpty()) return;
        settings["local_file"] = file.toStdString();
        name = QFileInfo(file).completeBaseName();
    } else if (id == QStringLiteral("image_source")) {
        const QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Add image"), QString(),
            QStringLiteral("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp);;All files (*)"));
        if (file.isEmpty()) return;
        settings["file"] = file.toStdString();
        settings["unload"] = false;
        name = QFileInfo(file).completeBaseName();
    } else if (id == QStringLiteral("browser_source")) {
        QString target = blankHtmlPage();
        bool local = false;
        bool codePage = false;
        const QString testUrl = qEnvironmentVariable("RONA_BROWSER_URL");
        if (!testUrl.isEmpty()) {
            target = testUrl;
            local = testUrl.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive);
        } else {
            QMessageBox box(this);
            box.setWindowTitle(QStringLiteral("Website"));
            box.setText(QStringLiteral("Tambahkan Website dari mana?"));
            QPushButton* fromFile =
                box.addButton(QStringLiteral("File .htmlâ€¦"), QMessageBox::AcceptRole);
            QPushButton* fromUrl =
                box.addButton(QStringLiteral("URLâ€¦"), QMessageBox::ActionRole);
            QPushButton* fromCode = box.addButton(
                QStringLiteral("Kode (HTML/CSS/JS)"), QMessageBox::ActionRole);
            box.addButton(QStringLiteral("Halaman kosong"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == fromFile) {
                const QString file = QFileDialog::getOpenFileName(
                    this, QStringLiteral("Pilih file website"), QString(),
                    QStringLiteral("HTML (*.html *.htm);;All files (*)"));
                if (file.isEmpty()) return;
                target = QString::fromStdString(fileUrl(file));
                local = true;
                name = QFileInfo(file).completeBaseName();
            } else if (box.clickedButton() == fromCode) {
                codePage = true;
                name = QStringLiteral("Website");
            } else if (box.clickedButton() == fromUrl) {
                bool ok = false;
                const QString url = QInputDialog::getText(
                    this, QStringLiteral("Website URL"), QStringLiteral("URL"),
                    QLineEdit::Normal, QStringLiteral("https://"), &ok);
                if (!ok || url.trimmed().isEmpty()) return;
                target = url.trimmed();
                name = QStringLiteral("Website");
            }
        }
        settings["url"] = target.toStdString();
        settings["local_file"] = local;
        settings["width"] = static_cast<int>(comp_.width);
        settings["height"] = static_cast<int>(comp_.height);
        settings["fps_custom"] = false;
        settings["fps"] = 30;
        settings["shutdown_when_not_visible"] = true;
        settings["restart_when_active"] = true;
        if (codePage) {
            // CodePen-style page: HTML/CSS/JS live in the project, served by Rona.
            settings["mode"] = "code";
            settings["local_file"] = false;
            settings["code"] = core::json{{"html", codeTemplateHtml().toStdString()},
                                          {"css", codeTemplateCss().toStdString()},
                                          {"js", codeTemplateJs().toStdString()}};
            settings["code_token"] =
                QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            settings["code_version"] = 1;
        }
        settings["reroute_audio"] = false;
        if (name == id) name = QStringLiteral("Website");
    } else if (id == QStringLiteral("rona_text")) {
        core::NodeGraph graph;
        core::NodeGraphNode textNode;
        textNode.id = 1;
        textNode.type = "text";
        if (const core::NodeTypeSpec* spec = core::findNodeType("text"))
            textNode.params = core::defaultParams(*spec);
        textNode.x = 70.0f;
        textNode.y = 100.0f;
        core::NodeGraphNode outNode;
        outNode.id = 2;
        outNode.type = "output";
        outNode.x = 400.0f;
        outNode.y = 120.0f;
        graph.nodes = {textNode, outNode};
        graph.cables.push_back(core::NodeGraphCable{1, "out", 2, "in"});
        source["type"] = "obs";
        source["id"] = "rona_nodes";
        source["label"] = "Text";
        settings["graph"] = graph.toJson();
        settings["width"] = static_cast<int>(comp_.width);
        settings["height"] = static_cast<int>(comp_.height);
        settings["bpm"] = comp_.bpm;
        settings["speed_percent"] = 100;
        name = QStringLiteral("Text");
    } else if (id == QStringLiteral("text_ft2_source_v2")) {
        settings["text"] = "Rona";
        settings["font"] = core::json{{"face", "Segoe UI"}, {"size", 72}, {"flags", 0}};
        settings["color1"] = static_cast<long long>(0xFFFFFFFFull);
        name = QStringLiteral("Text");
    } else if (id == QStringLiteral("color_source")) {
        settings["color"] = static_cast<long long>(0xFF00AAFFull);
        settings["width"] = static_cast<int>(comp_.width);
        settings["height"] = static_cast<int>(comp_.height);
        name = QStringLiteral("Color");
    } else if (id == QStringLiteral("rona_nodes")) {
        source["type"] = "obs";
        source["id"] = "rona_nodes";
        settings["graph"] = core::NodeGraph::createDefault().toJson();
        settings["width"] = static_cast<int>(comp_.width);
        settings["height"] = static_cast<int>(comp_.height);
        settings["bpm"] = comp_.bpm;
        settings["speed_percent"] = 100;
        name = QStringLiteral("Nodes");
    } else if (platform_sources::isAudioInput(id.toStdString())) {
        const AudioPreferences& audio = Preferences::instance().audio;
        if (!audio.inputDeviceId.empty()) settings["device_id"] = audio.inputDeviceId;
        name = QStringLiteral("Audio Input");
    } else if (platform_sources::isMonitorCapture(id.toStdString())) {
        settings["capture_cursor"] = true;
        settings["method"] = 0;
        name = QStringLiteral("Monitor");
    } else if (id == QStringLiteral("window_capture")) {
        settings["cursor"] = true;
        name = QStringLiteral("Window");
    } else if (id == QStringLiteral("game_capture")) {
        settings["capture_cursor"] = true;
        name = QStringLiteral("Game");
    } else if (platform_sources::isCamera(id.toStdString())) {
        name = QStringLiteral("Camera");
    }

    source["settings"] = settings;
    core::Clip clip;
    clip.name = name.toStdString();
    clip.source = source;
    const bool mediaSource =
        id == QStringLiteral("ffmpeg_source") || id == QStringLiteral("vlc_source");
    const std::string localFile = stringSetting(settings, "local_file");

    const bool placed = layer >= 0 && column >= 0
                            ? placeClipAt(layer, column, std::move(clip), false)
                            : placeClip(std::move(clip));
    if (placed && mediaSource && !localFile.empty()) ensureProxyForLastClip(localFile);
    syncCodePages();
}

void MainWindow::syncCodePages() {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    for (core::Layer& layer : comp_.layers) {
        for (auto& slot : layer.clips) {
            if (!slot) continue;
            core::Clip& clip = *slot;
            if (clip.source.value("id", std::string()) != "browser_source") continue;
            if (!clip.source.contains("settings") || !clip.source["settings"].is_object())
                continue;
            core::json& settings = clip.source["settings"];
            if (settings.value("mode", std::string("url")) != "code") continue;

            std::string token = settings.value("code_token", std::string());
            if (token.empty()) {
                token = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                settings["code_token"] = token;
            }
            const core::json code = settings.contains("code") && settings["code"].is_object()
                                        ? settings["code"]
                                        : core::json::object();
            const uint64_t version =
                static_cast<uint64_t>(settings.value("code_version", 1));
            const std::string url = render::html::serveCode(
                clip.id, token, code.value("html", std::string()),
                code.value("css", std::string()), code.value("js", std::string()), version);
            if (!url.empty()) {
                settings["url"] = url;
                settings["local_file"] = false;
            }
        }
    }
}

void MainWindow::addFilesAt(const QStringList& paths, int layer, int column) {
    if (paths.isEmpty() || layer < 0 || column < 0) return;
    if (layer >= static_cast<int>(comp_.layers.size())) return;

    int slot = column;
    bool firstFile = true;
    for (const QString& path : paths) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        const bool midiFile = (suffix == QStringLiteral("mid") || suffix == QStringLiteral("midi"));
        const bool media = isMediaFile(path);
        const bool html = isHtmlFile(path);
        if (!midiFile && !media && !isImageFile(path) && !html) continue;

        if (!firstFile) {
            // Extra files fill the next free cells; never overwrite other clips.
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            const auto& clips = comp_.layers[layer].clips;
            while (slot < static_cast<int>(clips.size()) && clips[slot]) ++slot;
            if (slot >= static_cast<int>(clips.size())) break;
        }

        if (midiFile) {
            core::MidiSong song;
            std::string err;
            if (core::loadMidiFile(path.toStdString(), song, &err)) {
                core::MidiClipData imported;
                const double bars = std::ceil(std::max(4.0, song.lengthBeats) / 4.0);
                imported.length_beats = static_cast<float>(std::clamp(bars * 4.0, 4.0, 64.0));
                imported.notes.reserve(song.notes.size());
                for (const auto& n : song.notes) {
                    if (n.start >= imported.length_beats) continue;
                    imported.notes.push_back({std::clamp(n.pitch, 0, 127),
                                              std::max(0.0, n.start),
                                              std::max(0.03125, n.length),
                                              std::clamp(n.velocity / 127.0f, 0.05f, 1.0f),
                                              1.0f});
                }
                imported.notes = core::deoverlapMidiClipNotes(imported.notes, imported.length_beats);
                createMidiClipAt(layer, slot, imported, "poly_synth",
                                 QFileInfo(path).completeBaseName());
                firstFile = false;
                ++slot;
            } else {
                setStatusNotice(QStringLiteral("Could not import MIDI file: %1")
                                    .arg(QString::fromStdString(err)),
                                4.0);
            }
            continue;
        }

        core::Clip clip = html
                               ? makeBrowserClip(path, static_cast<int>(comp_.width),
                                                 static_cast<int>(comp_.height))
                               : media ? makeVideoClip(path) : makeImageClip(path);
        if (!placeClipAt(layer, slot, std::move(clip), false)) break;
        if (media) ensureProxyForLastClip(path.toStdString());
        firstFile = false;
        ++slot;
    }
    // No trigger: dropping or adding files preloads the cells only.
}

void MainWindow::addVideosDialog() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add media"), QStringLiteral("%USERPROFILE%/Videos"),
        QStringLiteral("Media (*.mov *.mp4 *.m4v *.mkv *.webm *.avi *.mxf *.mp3 *.wav "
                       "*.ogg *.aac *.flac *.m4a);;All files (*)"));
    for (const QString& file : files) addVideo(file);
}

void MainWindow::trigger(int layer, int column) {
    bool queued = false;
    bool hadClip = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
        if (lastLayerColumn_.size() < comp_.layers.size())
            lastLayerColumn_.resize(comp_.layers.size(), -1);

        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size())) return;
        lastLayerColumn_[static_cast<size_t>(layer)] = column;

        cancelQueuesLocked();
        mix_.activeColumn = -1;

        if (!clips[column]) {
            auto& rt = mix_.layers[layer];
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
            rt.queued.reset();
            rt.queuedClear = false;
            errorColumn_[layer].reset();
        } else if (clips[column]->beat_snap < 0 ||
                   (comp_.launch_quantise == core::LaunchQuantise::Off &&
                    clips[column]->beat_snap == 0)) {
            applyTriggerLocked(layer, column);
        } else {
            queued = true;
            auto& rt = mix_.layers[layer];
            rt.queued = static_cast<size_t>(column);
            rt.queued_beat = clips[column]->beat_snap > 0
                                 ? clipSnapBoundary(clock_.beat(), clips[column]->beat_snap)
                                 : core::next_launch_beat(clock_.beat(), comp_.launch_quantise);
        }

        // A trigger is a switch: the preview follows it immediately, and Studio applies the
        // result to the program right away. Only the separate preview hit target stays private.
        if (clips[column]) {
            setPreviewStateLocked(layer, column);
            hadClip = true;
        }
        if (!liveMode_ && !queued) render::takeProgram(mix_);
    }
    // All widget work happens after releasing mix_.mutex. Triggering is intentionally
    // decoupled from edit selection (lastCell_): the Clip inspector is NOT rebuilt here, so
    // switching cells during a performance never stalls the UI/render pipeline.
    refreshGrid();
    if (hadClip) applyPreviewSource();
    syncResolumeLink();
}

void MainWindow::applyTriggerLocked(int layer, int column) {
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;

    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
    if (lastLayerColumn_.size() < comp_.layers.size())
        lastLayerColumn_.resize(comp_.layers.size(), -1);
    lastLayerColumn_[static_cast<size_t>(layer)] = column;
    auto& rt = mix_.layers[layer];
    const core::Clip& clip = *clips[column];

    if (render::runtimeActiveInDeck(rt, comp_.current_deck, static_cast<size_t>(column)) &&
        clip.trigger == core::TriggerStyle::Toggle) {
        rt.active.reset();
        rt.active_deck = render::kNoActiveDeck;
        rt.clip_id = 0;
        rt.generation++;
        rt.queued.reset();
        errorColumn_[layer].reset();
        return;
    }

    rt.active = static_cast<size_t>(column);
    rt.active_deck = comp_.current_deck;
    rt.clip_id = clip.id;
    rt.generation++;
    rt.queued.reset();
    rt.queuedClear = false;
    rt.active_since = time_;
    mix_.activeColumn = -1;
    mix_.queuedColumn = -1;
    errorColumn_[layer].reset();
}
void MainWindow::launchColumn(int column) {
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (column < 0 || column >= static_cast<int>(comp_.columns.size())) return;
        if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
        selectedColumn_ = column;

        if (comp_.launch_quantise == core::LaunchQuantise::Off) {
            applyColumnLocked(column);
            if (!liveMode_) render::takeProgram(mix_);
        } else {
            const double boundary =
                core::next_launch_beat(clock_.beat(), comp_.launch_quantise);
            for (size_t l = 0; l < comp_.layers.size(); ++l) {
                auto& rt = mix_.layers[l];
                const auto& clips = comp_.layers[l].clips;
                rt.queued.reset();
                rt.queuedClear = false;
                if (comp_.layers[l].ignore_column == 1) continue;
                if (column < static_cast<int>(clips.size()) && clips[column]) {
                    if (!core::columnTriggerApplies(comp_.layers[l].ignore_column,
                                                    clips[column]->ignore_column))
                        continue;
                    rt.queued = static_cast<size_t>(column);
                } else {
                    rt.queuedClear = true;
                }
                rt.queued_beat = boundary;
            }
            mix_.queuedColumn = column;
            mix_.queuedColumnBeat = boundary;
        }
    }
    refreshGrid();
    syncResolumeLink();
}
void MainWindow::clearLayer(int layer) {
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        cancelQueuesLocked();
        mix_.activeColumn = -1;
        if (layer >= 0 && layer < static_cast<int>(mix_.layers.size())) {
            auto& rt = mix_.layers[layer];
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
            rt.queued.reset();
            rt.queuedClear = false;
            if (layer < static_cast<int>(errorColumn_.size())) errorColumn_[layer].reset();
        }
    }
    refreshGrid();
    if (!liveMode_) render::takeProgram(mix_);
    syncResolumeLink();
}
void MainWindow::renameLayer(int layer) {
    QString current;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        current = QString::fromStdString(comp_.layers[layer].name);
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("Rename Layer"),
                                               QStringLiteral("Layer name:"), QLineEdit::Normal,
                                               current, &ok);
    if (!ok) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.layers[layer].name = name.trimmed().toStdString();
    }
    refreshGrid();
}
int MainWindow::firstLayerWithEmptySlot() const {
    for (size_t layer = 0; layer < comp_.layers.size(); ++layer)
        for (const auto& slot : comp_.layers[layer].clips)
            if (!slot) return static_cast<int>(layer);
    return -1;
}

int MainWindow::firstEmptyColumn(int layer) const {
    const auto& clips = comp_.layers[layer].clips;
    for (size_t c = 0; c < clips.size(); ++c)
        if (!clips[c]) return static_cast<int>(c);
    return -1;
}

void MainWindow::ejectLayer(int layer) {
    uint64_t oldClip = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(mix_.layers.size())) return;
        auto& rt = mix_.layers[layer];
        if (const core::Clip* activeClip = render::activeClipFor(comp_, rt, layer))
            oldClip = activeClip->id;
        rt.active.reset();
        rt.active_deck = render::kNoActiveDeck;
        rt.clip_id = 0;
        rt.generation++;
        rt.queued.reset();
        rt.queuedClear = false;
        if (layer < static_cast<int>(errorColumn_.size())) errorColumn_[layer].reset();
    }
    if (oldClip) render::queueSilenceClip(oldClip);
    refreshGrid();
    if (!liveMode_) render::takeProgram(mix_);
    syncResolumeLink();
}

void MainWindow::updateTransportButtons() {
    if (!layerTransportPlay_ && !layerTransportPause_) return;
    bool anyActive = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const auto& rt : mix_.layers) {
            if (rt.active) {
                anyActive = true;
                break;
            }
        }
    }
    updateTransportButtons(anyActive);
}

void MainWindow::updateTransportButtons(bool anyActive) {
    if (!layerTransportPlay_ && !layerTransportPause_) return;
    if (layerTransportPlay_) {
        const QSignalBlocker block(layerTransportPlay_);
        layerTransportPlay_->setChecked(anyActive && !transportPaused_);
    }
    if (layerTransportPause_) {
        const QSignalBlocker block(layerTransportPause_);
        layerTransportPause_->setChecked(transportPaused_);
    }
}

void MainWindow::globalTransportPlay() {
    const bool wasPaused = transportPaused_;
    bool anyActive = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const auto& rt : mix_.layers) {
            if (rt.active) {
                anyActive = true;
                break;
            }
        }
        // A preview frozen by Stop resumes from its frame; triggering a column below
        // replaces the preview via the normal selection path.
        if (previewStoppedByTransport_) {
            if (mix_.preview.clip && mix_.preview.clip->direction == 2) {
                mix_.preview.clip->direction = 0;
                mix_.preview.generation++;
            }
            previewStoppedByTransport_ = false;
        }
        transportPaused_ = false;
        mix_.transportPaused = false;
    }
    // After a stop (no active layer) Play launches the selected column again, like before.
    // While paused it only resumes: active clips keep their playhead instead of restarting.
    if (!wasPaused && !anyActive)
        launchColumn(selectedColumn_ >= 0 ? selectedColumn_ : 0);
    setStatusNotice(wasPaused ? QStringLiteral("Transport resumed (all layers)")
                              : QStringLiteral("Transport playing"),
                    1.5);
    refreshGrid();
    updateTransportButtons();
}

void MainWindow::globalTransportPause() {
    bool anyActive = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const auto& rt : mix_.layers) {
            if (rt.active) {
                anyActive = true;
                break;
            }
        }
        if (mix_.preview.clip) anyActive = true;
    }
    if (!anyActive) {
        setStatusNotice(QStringLiteral("Nothing playing to pause"), 1.5);
        return;
    }
    transportPaused_ = true;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.transportPaused = true;
    }
    setStatusNotice(QStringLiteral("All clips paused"), 1.5);
    updateTransportButtons();
}

void MainWindow::globalTransportStop() {
    transportPaused_ = false;
    bool hadClip = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        cancelQueuesLocked();
        mix_.activeColumn = -1;
        mix_.transportPaused = false;
        if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
        for (size_t l = 0; l < mix_.layers.size(); ++l) {
            auto& rt = mix_.layers[l];
            if (rt.active) hadClip = true;
            if (l < comp_.layers.size()) {
                if (const core::Clip* activeClip = render::activeClipFor(comp_, rt, l)) {
                    render::queueSilenceClip(activeClip->id);
                    hadClip = true;
                }
            }
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
            rt.queued.reset();
            rt.queuedClear = false;
            rt.carry_id = 0;
            if (l < errorColumn_.size()) errorColumn_[l].reset();
        }
        // Stop the preview monitor too: freeze its clip so no clip keeps running anywhere.
        if (mix_.preview.clip) {
            mix_.preview.clip->direction = 2;
            previewStoppedByTransport_ = true;
            hadClip = true;
        }
    }
    refreshGrid();
    if (!liveMode_) render::takeProgram(mix_);
    syncResolumeLink();
    setStatusNotice(hadClip ? QStringLiteral("All clips stopped")
                            : QStringLiteral("Already stopped"),
                    1.5);
    updateTransportButtons();
}

void MainWindow::clearClip(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size())) return;
    const uint64_t removedId = clips[column] ? clips[column]->id : 0;
    if (removedId != 0 && nodeEditorClipId_ == removedId) closeNodeEditor();
    if (layer < static_cast<int>(mix_.layers.size())) {
        auto& rt = mix_.layers[layer];
        if (render::runtimeActiveInDeck(rt, comp_.current_deck,
                                        static_cast<size_t>(column))) {
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
        }
    }
    clips[column].reset();
    forgetClipState(removedId);
    if (layer < static_cast<int>(mix_.layers.size())) {
        auto& rt = mix_.layers[layer];
        // A pending launch for this cell must not fire an empty slot.
        if (rt.queued && *rt.queued == static_cast<size_t>(column)) rt.queued.reset();
    }
    if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
        previewCell_->second == static_cast<size_t>(column)) {
        previewCell_.reset();
        mix_.preview.clip.reset();
        mix_.preview.generation++;
    }
    if (lastCell_ && lastCell_->first == layer && lastCell_->second == column)
        lastCell_.reset();
    refreshGrid();
    rebuildInspector();
    applyPreviewSource();
    syncResolumeLink();
}

void MainWindow::copyClip(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    const auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
    clipboard_ = *clips[column];
    setStatusNotice(QStringLiteral("Clip copied"));
}

void MainWindow::pasteClip(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (!clipboard_) return;
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size())) return;
    core::Clip pasted = *clipboard_;
    if (mix_.layers.size() > static_cast<size_t>(layer)) {
        auto& rt = mix_.layers[layer];
        // The cell content changes, so a pending launch of the old clip is dropped.
        if (rt.queued && *rt.queued == static_cast<size_t>(column)) rt.queued.reset();
        if (clips[column] &&
            render::runtimeActiveInDeck(rt, comp_.current_deck, static_cast<size_t>(column))) {
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
        }
    }
    pasted.id = comp_.next_id++;
    const uint64_t replacedId = clips[column] ? clips[column]->id : 0;
    clips[column] = pasted;
    forgetClipState(replacedId);
    lastCell_ = std::make_pair(layer, column);
    selectedLayer_ = layer;
    selectedColumn_ = column;
    if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
        previewCell_->second == static_cast<size_t>(column)) {
        mix_.preview.clip = pasted;
        mix_.preview.generation++;
    }
    std::string file;
    if (pasted.source.contains("settings") && pasted.source["settings"].is_object())
        file = stringSetting(pasted.source["settings"], "local_file");
    if (file.empty()) file = pasted.source.value("path", std::string());
    if (!file.empty() && isMediaFile(QString::fromStdString(file)))
        ensureProxyForClip(pasted.id, file);
    refreshGrid();
    rebuildInspector();
    setStatusNotice(QStringLiteral("Clip pasted"));
}

void MainWindow::duplicateClip(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    if (column < 0 || column >= static_cast<int>(comp_.layers[layer].clips.size()) ||
        !comp_.layers[layer].clips[column])
        return;
    core::Clip copy = *comp_.layers[layer].clips[column];
    int target = -1;
    for (int c = 0; c < static_cast<int>(comp_.layers[layer].clips.size()); ++c) {
        if (!comp_.layers[layer].clips[c]) {
            target = c;
            break;
        }
    }
    if (target < 0) {
        comp_.columns.push_back(core::Column{
            "Column " + std::to_string(comp_.columns.size() + 1)});
        for (auto& l : comp_.layers) l.clips.push_back(std::nullopt);
        target = static_cast<int>(comp_.columns.size()) - 1;
        rebuildGrid();
    }
    copy.id = comp_.next_id++;
    comp_.layers[layer].clips[target] = copy;
    lastCell_ = std::make_pair(layer, target);
    selectedLayer_ = layer;
    selectedColumn_ = target;
    if (previewCell_ && previewCell_->first == static_cast<size_t>(layer) &&
        previewCell_->second == static_cast<size_t>(target)) {
        mix_.preview.clip = copy;
        mix_.preview.generation++;
    }
    std::string file;
    if (copy.source.contains("settings") && copy.source["settings"].is_object())
        file = stringSetting(copy.source["settings"], "local_file");
    if (file.empty()) file = copy.source.value("path", std::string());
    if (!file.empty() && isMediaFile(QString::fromStdString(file)))
        ensureProxyForClip(copy.id, file);
    refreshGrid();
    rebuildInspector();
    setStatusNotice(QStringLiteral("Clip duplicated"));
}

void MainWindow::renameClip(int layer, int column) {
    std::string current;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        current = clips[column]->name;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Rename clip"), QStringLiteral("Name"),
        QLineEdit::Normal, QString::fromStdString(current), &ok);
    if (!ok) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clips[column]->name = name.toStdString();
    }
    refreshGrid();
    rebuildInspector();
}

void MainWindow::setClipColor(int layer, int column, int color) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
    clips[column]->color = std::clamp(color, 0, 8);
    refreshGrid();
}

void MainWindow::updateClipThumbnail(int layer, int column) {
    uint64_t clipId = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clipId = clips[column]->id;
    }
    if (clipId == 0) return;
    render::requestThumbnail(mix_, clipId);
    setStatusNotice(QStringLiteral("Capturing thumbnail from the running source..."), 2.5);
}

void MainWindow::customClipThumbnail(int layer, int column) {
    uint64_t clipId = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        clipId = clips[column]->id;
    }
    if (clipId == 0) return;
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Custom thumbnail"), QString(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.bmp *.webp);;All files (*)"));
    if (file.isEmpty()) return;
    const QImage image(file);
    if (image.isNull()) {
        setStatusNotice(QStringLiteral("Could not read %1").arg(QFileInfo(file).fileName()),
                        4.0);
        return;
    }
    setClipThumbnailImage(clipId, image);
    setStatusNotice(QStringLiteral("Custom thumbnail set"), 2.5);
}

void MainWindow::setClipThumbnailImage(uint64_t clipId, const QImage& image) {
    if (clipId == 0 || image.isNull()) return;
    // Thumbnails are 16:9 stills, filled the way Resolume fills a clip cell.
    constexpr int kThumbW = 160;
    constexpr int kThumbH = 90;
    const QImage scaled = image.scaled(kThumbW, kThumbH, Qt::KeepAspectRatioByExpanding,
                                       Qt::SmoothTransformation);
    const QImage cell =
        scaled.copy((scaled.width() - kThumbW) / 2, (scaled.height() - kThumbH) / 2,
                    kThumbW, kThumbH)
            .convertToFormat(QImage::Format_RGBA8888);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!cell.save(&buffer, "PNG") || png.isEmpty()) return;
    thumbPng_[clipId] = png;
    thumbs_[clipId] = QPixmap::fromImage(cell);
    render::markThumbnailKnown(mix_, clipId);
    refreshGrid();
}

void MainWindow::resetClipSpeed(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
    auto& clip = *clips[column];
    clip.speed = 1.0f;
    clip.bpm_multiplier = 1.0f;
    core::json settings = clip.source.contains("settings") &&
                                  clip.source["settings"].is_object()
                              ? clip.source["settings"]
                              : core::json::object();
    settings["speed_percent"] = core::clipSpeedPercent(clip, comp_.bpm);
    if (clip.source.value("id", std::string()) == "rona_nodes") settings["bpm"] = comp_.bpm;
    clip.source["settings"] = settings;
    bpmRateTokens_.erase(clip.id);
    render::SourceUpdate update;
    update.clip_id = clip.id;
    update.id = clip.source.value("id", std::string());
    update.settings = settings;
    render::sendSourceUpdate(mix_, std::move(update));
    rebuildInspector();
}

void MainWindow::flushPendingNodeMidiGraphUpdate() {
    if (pendingNodeMidiClipId_ == 0 || !pendingNodeMidiData_) return;
    const uint64_t clipId = pendingNodeMidiClipId_;
    core::MidiClipData data = std::move(*pendingNodeMidiData_);
    pendingNodeMidiData_.reset();
    pendingNodeMidiClipId_ = 0;
#if defined(RONA_HAVE_OBS)
    for (bool prev : {false, true}) {
        if (void* raw = render::acquireSource(clipId, prev)) {
            render::setNodeGraphClipMidi(raw, data);
            obs_source_release(static_cast<obs_source_t*>(raw));
        }
    }
#else
    (void)clipId;
    (void)data;
#endif
}

void MainWindow::refreshMidiClipPanel() {
    if (!midiClipPanel_) return;
    MidiClipPanel::Context pctx;
    auto cachedDrumVoices = [&](const std::string& key, const core::json& params,
                                const core::json& data) {
        if (key == midiDrumVoicesCacheKey_ && !midiDrumVoicesCache_.empty())
            return midiDrumVoicesCache_;
        core::DrumPlayerEngine dp;
        dp.configure(core::drumPlayerConfigFromJson(params, data));
        std::vector<core::DrumPadVoice> voices;
        voices.reserve(16);
        for (int p = 0; p < 16; ++p)
            voices.push_back({p, dp.padSampleName(static_cast<size_t>(p))});
        midiDrumVoicesCacheKey_ = key;
        midiDrumVoicesCache_ = voices;
        return voices;
    };
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int lay = lastCell_ ? lastCell_->first : selectedLayer_;
        const int col = lastCell_ ? lastCell_->second : selectedColumn_;
        if (lay >= 0 && lay < static_cast<int>(comp_.layers.size())) {
            const core::Layer& lModel = comp_.layers[static_cast<size_t>(lay)];
            pctx.layerIndex = lay;
            pctx.columnIndex = col;
            pctx.layerName = lModel.name;
            pctx.layerInstrument = lModel.instrument;

            if (lModel.instrument.kind == "drum_player") {
                const std::string key =
                    "layer|" + lModel.instrument.params.dump() + "|" + lModel.instrument.kind;
                pctx.drumVoices =
                    cachedDrumVoices(key, lModel.instrument.params, core::json::object());
            }

            if (col >= 0 && col < static_cast<int>(lModel.clips.size()) &&
                lModel.clips[static_cast<size_t>(col)]) {
                const core::Clip& clip = *lModel.clips[static_cast<size_t>(col)];
                pctx.hasClip = true;
                if (static_cast<size_t>(lay) < mix_.layers.size() &&
                    render::runtimeActiveInDeck(mix_.layers[static_cast<size_t>(lay)],
                                                comp_.current_deck, static_cast<size_t>(col))) {
                    pctx.isPlaying = (clip.direction != 2);
                }
                pctx.clipId = clip.id;
                pctx.clipName = clip.name;
                pctx.midi = clip.midi_clip;
                pctx.isPureMidiClip = core::isPureMidiClipSource(clip.source);
                pctx.isNodeGraphClip =
                    (clip.source.value("id", std::string()) == "rona_nodes");
                if (!pctx.isPureMidiClip) {
                    pctx.visualLabel = clip.source.value("label", std::string());
                    if (pctx.visualLabel.empty())
                        pctx.visualLabel = kindOf(clip.source).toStdString();
                }

                if (pctx.isNodeGraphClip && clip.source.contains("settings") &&
                    clip.source["settings"].is_object() &&
                    clip.source["settings"].contains("graph")) {
                    core::json parsedGraph;
                    const core::json* graphJson = nullptr;
                    const auto& gj = clip.source["settings"]["graph"];
                    if (gj.is_object()) {
                        graphJson = &gj;
                    } else if (gj.is_string()) {
                        parsedGraph = core::json::parse(gj.get<std::string>(), nullptr, false);
                        if (!parsedGraph.is_discarded() && parsedGraph.is_object())
                            graphJson = &parsedGraph;
                    }
                    if (graphJson) {
                        const auto nodesIt = graphJson->find("nodes");
                        if (nodesIt != graphJson->end() && nodesIt->is_array()) {
                            for (const auto& nodeJson : *nodesIt) {
                                if (!nodeJson.is_object()) continue;
                                const std::string type =
                                    nodeJson.value("type", std::string());
                                if (type == "midi_in" || type == "midi_layer")
                                    pctx.nodeGraphHasMidiIn = true;
                                if (type == "drum_player" && pctx.drumVoices.empty()) {
                                    const core::json params =
                                        nodeJson.contains("params") && nodeJson["params"].is_object()
                                            ? nodeJson["params"]
                                            : core::json::object();
                                    const core::json data =
                                        nodeJson.contains("data") && nodeJson["data"].is_object()
                                            ? nodeJson["data"]
                                            : core::json::object();
                                    const std::string key =
                                        "node|" + params.dump() + "|" + data.dump();
                                    pctx.drumVoices = cachedDrumVoices(key, params, data);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if (pctx.drumVoices.empty()) {
        pctx.drumVoices = core::defaultDrumPadVoices(false);
    }
    midiClipPanel_->setContext(pctx);
    if (audioClipPanel_ && audioClipDock_ && audioClipDock_->isVisible())
        refreshAudioClipPanel();
}

void MainWindow::refreshAudioClipPanel() {
    if (!audioClipPanel_) return;
    AudioClipPanel::Context ctx;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        const int lay = lastCell_ ? lastCell_->first : selectedLayer_;
        const int col = lastCell_ ? lastCell_->second : selectedColumn_;
        if (lay >= 0 && lay < static_cast<int>(comp_.layers.size()) && col >= 0) {
            const core::Layer& layer = comp_.layers[static_cast<size_t>(lay)];
            if (col < static_cast<int>(layer.clips.size()) && layer.clips[static_cast<size_t>(col)]) {
                const core::Clip& clip = *layer.clips[static_cast<size_t>(col)];
                ctx.hasClip = true;
                ctx.layerIndex = lay;
                ctx.columnIndex = col;
                ctx.clipId = clip.id;
                ctx.clipName = clip.name;
                ctx.clip = clip;
                ctx.mediaPath = clipMediaFile(clip);
                ctx.mediaDuration =
                    clip.media_secs.value_or(clip.duration.value_or(0.0));
                ctx.projectBpm = comp_.bpm;
                ctx.isAudioClip =
                    !ctx.mediaPath.empty() &&
                    isMediaFile(QString::fromStdString(ctx.mediaPath));
                if (static_cast<size_t>(lay) < mix_.layers.size()) {
                    const bool activeHere = render::runtimeActiveInDeck(
                        mix_.layers[static_cast<size_t>(lay)], comp_.current_deck,
                        static_cast<size_t>(col));
                    ctx.isPlaying = activeHere && clip.direction != 2;
                }
            }
        }
    }
    audioClipPanel_->setContext(ctx);
}

void MainWindow::createMidiClipAt(int layer, int column, const core::MidiClipData& initialData,
                                  const std::string& suggestedInstrument,
                                  const QString& clipTitle) {
    if (layer < 0 || column < 0) return;
    bool nodeInstrument = false;
    uint32_t compWidth = 1920;
    uint32_t compHeight = 1080;
    float compBpm = 120.0f;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < static_cast<int>(comp_.layers.size())) {
            auto& inst = comp_.layers[static_cast<size_t>(layer)].instrument;
            if ((inst.kind.empty() || inst.kind == "none") && !suggestedInstrument.empty()) {
                inst.kind = suggestedInstrument;
                inst.bypass = false;
            }
            nodeInstrument = inst.kind == "node";
        }
        compWidth = comp_.width;
        compHeight = comp_.height;
        compBpm = comp_.bpm;
    }

    core::Clip clip;
    clip.name = clipTitle.isEmpty()
                    ? ("MIDI Clip " + std::to_string(column + 1))
                    : clipTitle.toStdString();
    if (nodeInstrument) {
        core::NodeGraph graph = core::createNodeInstrumentGraph();
        clip.source = core::json{
            {"id", "rona_nodes"},
            {"type", "obs"},
            {"label", "Node Instrument"},
            {"settings", core::json{{"graph", graph.toJson()},
                                    {"width", compWidth},
                                    {"height", compHeight},
                                    {"bpm", compBpm},
                                    {"speed_percent", 100}}}};
    } else {
        clip.source = core::makePureMidiClipSource();
    }
    clip.midi_clip = initialData;
    clip.opacity = 1.0f;

    if (placeClipAt(layer, column, clip, true)) {
        uint64_t createdId = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (layer < static_cast<int>(comp_.layers.size()) &&
                column < static_cast<int>(comp_.layers[static_cast<size_t>(layer)].clips.size()) &&
                comp_.layers[static_cast<size_t>(layer)].clips[static_cast<size_t>(column)]) {
                createdId =
                    comp_.layers[static_cast<size_t>(layer)].clips[static_cast<size_t>(column)]->id;
            }
        }
        if (createdId != 0) {
            setClipThumbnailImage(createdId, MidiClipPanel::renderPoster(initialData).toImage());
        }
        selectCell(layer, column);
        commitUndo(true);
        rebuildInspector();
    }
}

void MainWindow::browseLayerVstInstrument(int layer) {
    if (layer < 0) return;
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Load Layer VST Instrument"),
        QStringLiteral("C:/Program Files/Common Files/VST3"),
        QStringLiteral("VST Plugins (*.vst3 *.dll);;All files (*)"));
    if (file.isEmpty()) return;

    const std::string stdPath = file.toStdString();
    const std::string dispName = QFileInfo(file).completeBaseName().toStdString();
    auto loaded = render::AudioEngine::instance().acquireUiVstPlugin(
        "layer_inst_" + std::to_string(layer), stdPath, std::string());
    if (!loaded || !loaded->valid()) {
        setStatusNotice(
            QStringLiteral("Failed to load VST plugin: %1").arg(QFileInfo(file).fileName()), 5.0);
        return;
    }

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer >= static_cast<int>(comp_.layers.size())) return;
        auto& inst = comp_.layers[static_cast<size_t>(layer)].instrument;
        inst.kind = "vst";
        inst.plugin_path = stdPath;
        inst.plugin_name = loaded->name().empty() ? dispName : loaded->name();
        inst.state_b64.clear();
        inst.bypass = false;
    }
    commitUndo(true);
    refreshLayerPanel();
    refreshMidiClipPanel();
    if (loaded->hasEditor()) {
        openLayerVstGui(layer);
    }
    setStatusNotice(QStringLiteral("Loaded VST on Layer %1: %2")
                        .arg(layer + 1)
                        .arg(QString::fromStdString(loaded->name())),
                    3.5);
}

void MainWindow::openLayerVstGui(int layer) {
    std::string pluginPath;
    std::string stateB64;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& inst = comp_.layers[static_cast<size_t>(layer)].instrument;
        if (inst.kind != "vst" || inst.plugin_path.empty()) return;
        pluginPath = inst.plugin_path;
        stateB64 = inst.state_b64;
    }
    auto plugin = render::AudioEngine::instance().acquireUiVstPlugin(
        "layer_inst_" + std::to_string(layer), pluginPath, stateB64);
    if (!plugin || !plugin->valid()) {
        setStatusNotice(QStringLiteral("Could not load VST Instrument"), 4.0);
        return;
    }
    if (!VstHostManager::instance().openEditorWindow(
            plugin, "Layer " + std::to_string(layer + 1), this,
            [this, layer, plugin] {
                if (!plugin || !plugin->valid()) return;
                const std::string saved = plugin->saveStateBase64();
                if (saved.empty()) return;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    if (layer >= 0 && layer < static_cast<int>(comp_.layers.size())) {
                        auto& inst = comp_.layers[static_cast<size_t>(layer)].instrument;
                        if (inst.kind == "vst" && inst.plugin_path == plugin->path()) {
                            inst.state_b64 = saved;
                        }
                    }
                }
                commitUndo(true);
            })) {
        setStatusNotice(QStringLiteral("This VST plugin does not expose a native GUI window"), 4.0);
    }
}

void MainWindow::ensureNodeInstrumentGraph(int layer, int column) {
    if (layer < 0 || column < 0) return;
    core::json updatedSettings;
    core::NodeGraph updatedGraph;
    uint64_t clipId = 0;
    bool modified = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[static_cast<size_t>(layer)].clips;
        if (column >= static_cast<int>(clips.size()) || !clips[static_cast<size_t>(column)])
            return;
        core::Clip& clip = *clips[static_cast<size_t>(column)];
        clipId = clip.id;
        const std::string sourceId = clip.source.value("id", std::string());
        if (sourceId == "rona_nodes") {
            core::json settings =
                (clip.source.contains("settings") && clip.source["settings"].is_object())
                    ? clip.source["settings"]
                    : core::json::object();
            core::NodeGraph graph = core::NodeGraph::createDefault();
            if (settings.contains("graph")) {
                if (settings["graph"].is_object()) {
                    graph = core::NodeGraph::fromJson(settings["graph"]);
                } else if (settings["graph"].is_string()) {
                    const core::json parsed = core::json::parse(
                        settings["graph"].get<std::string>(), nullptr, false);
                    if (!parsed.is_discarded()) graph = core::NodeGraph::fromJson(parsed);
                }
            }
            if (core::ensureMidiLayerNode(graph)) {
                settings["graph"] = graph.toJson();
                settings["bpm"] = comp_.bpm;
                settings["speed_percent"] = core::clipSpeedPercent(clip, comp_.bpm);
                if (!settings.contains("width")) settings["width"] = comp_.width;
                if (!settings.contains("height")) settings["height"] = comp_.height;
                clip.source["settings"] = settings;
                if (mix_.preview.clip && mix_.preview.clip->id == clipId)
                    mix_.preview.clip = clip;
                updatedSettings = settings;
                updatedGraph = graph;
                modified = true;
            }
        } else if (core::isPureMidiClipSource(clip.source)) {
            // Convert hidden MIDI clip into an audio-only Node Instrument clip. The node graph
            // has no visual output wired, so its rendered frame stays transparent.
            core::NodeGraph graph = core::createNodeInstrumentGraph();
            core::json settings{{"graph", graph.toJson()},
                                {"width", comp_.width},
                                {"height", comp_.height},
                                {"bpm", comp_.bpm},
                                {"speed_percent", core::clipSpeedPercent(clip, comp_.bpm)}};
            clip.source = core::json{{"id", "rona_nodes"},
                                     {"type", "obs"},
                                     {"label", "Node Instrument"},
                                     {"settings", settings}};
            if (mix_.preview.clip && mix_.preview.clip->id == clipId)
                mix_.preview.clip = clip;
            updatedSettings = settings;
            updatedGraph = graph;
            modified = true;
        }
    }
    if (!modified) return;
    render::SourceUpdate update;
    update.clip_id = clipId;
    update.id = "rona_nodes";
    update.settings = std::move(updatedSettings);
    render::sendSourceUpdate(mix_, std::move(update));
    if (nodeEditor_ && nodeEditorClipId_ == clipId) nodeEditor_->setGraph(updatedGraph);
}

void MainWindow::connectNodeMidiIn(uint64_t clipId) {
    if (clipId == 0) return;
    core::json updatedSettings;
    core::NodeGraph updatedGraph;
    bool modified = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (auto& layer : comp_.layers) {
            for (auto& slot : layer.clips) {
                if (!slot || slot->id != clipId) continue;
                if (slot->source.value("id", std::string()) != "rona_nodes") return;
                core::json settings =
                    (slot->source.contains("settings") && slot->source["settings"].is_object())
                        ? slot->source["settings"]
                        : core::json::object();
                core::NodeGraph g = core::NodeGraph::createDefault();
                if (settings.contains("graph")) {
                    if (settings["graph"].is_object())
                        g = core::NodeGraph::fromJson(settings["graph"]);
                    else if (settings["graph"].is_string()) {
                        const auto p =
                            core::json::parse(settings["graph"].get<std::string>(), nullptr, false);
                        if (!p.is_discarded()) g = core::NodeGraph::fromJson(p);
                    }
                }
                for (const auto& n : g.nodes) {
                    if (n.type == "midi_in") return;
                }
                uint32_t maxId = 0;
                for (const auto& n : g.nodes) maxId = std::max(maxId, n.id);
                core::NodeGraphNode midiInNode;
                midiInNode.id = maxId + 1;
                midiInNode.type = "midi_in";
                midiInNode.x = 40.0f;
                midiInNode.y = 40.0f;
                if (const auto* spec = core::findNodeType("midi_in"))
                    midiInNode.params = core::defaultParams(*spec);
                g.nodes.push_back(midiInNode);

                // Auto-connect to the first synth/drum/MIDI-FX consumer in the graph (or add Poly Synth + Audio Out if none!)
                uint32_t targetId = 0;
                for (const auto& n : g.nodes) {
                    if (n.type == "chorder" || n.type == "arpeggiator" || n.type == "note_echo" ||
                        n.type == "drum_player" || n.type == "drum_synth" || n.type == "model_d" ||
                        n.type == "wavetable" || n.type == "synth" ||
                        n.type == "karplus_strong" || n.type == "metallic") {
                        targetId = n.id;
                        break;
                    }
                }
                if (targetId != 0) {
                    g.cables.erase(std::remove_if(g.cables.begin(), g.cables.end(),
                                                  [targetId](const core::NodeGraphCable& c) {
                                                      return c.to == targetId && c.to_port == "in";
                                                  }),
                                   g.cables.end());
                    g.cables.push_back(core::NodeGraphCable{midiInNode.id, "midi", targetId, "in"});
                } else {
                    core::NodeGraphNode syn;
                    syn.id = midiInNode.id + 1;
                    syn.type = "synth";
                    syn.x = 310.0f;
                    syn.y = 40.0f;
                    if (const auto* sSpec = core::findNodeType("synth"))
                        syn.params = core::defaultParams(*sSpec);

                    core::NodeGraphNode aOut;
                    aOut.id = midiInNode.id + 2;
                    aOut.type = "audio_output";
                    aOut.x = 580.0f;
                    aOut.y = 40.0f;
                    if (const auto* oSpec = core::findNodeType("audio_output"))
                        aOut.params = core::defaultParams(*oSpec);

                    g.nodes.push_back(syn);
                    g.nodes.push_back(aOut);
                    g.cables.push_back(core::NodeGraphCable{midiInNode.id, "midi", syn.id, "in"});
                    g.cables.push_back(core::NodeGraphCable{syn.id, "out", aOut.id, "in"});
                }

                settings["graph"] = g.toJson();
                slot->source["settings"] = settings;
                updatedSettings = settings;
                updatedGraph = g;
                modified = true;
                break;
            }
            if (modified) break;
        }
    }
    if (!modified) return;
    render::SourceUpdate upd;
    upd.clip_id = clipId;
    upd.id = "rona_nodes";
    upd.settings = updatedSettings;
    render::sendSourceUpdate(mix_, std::move(upd));
    if (nodeEditor_ && nodeEditorClipId_ == clipId) {
        nodeEditor_->setGraph(updatedGraph);
    }
    commitUndo(true);
    refreshMidiClipPanel();
    setStatusNotice(QStringLiteral("Connected MIDI In module inside Node Graph"), 3.0);
}

void MainWindow::attachVisualFamilyToClip(int layer, int column, const QString& familyId,
                                          const QString& presetId) {
    const core::SourceFamily* family = core::findSourceFamily(familyId.toStdString());
    if (!family || layer < 0 || column < 0) return;

    core::MidiClipData preservedMidi;
    std::string baseName;
    bool wasActive = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[static_cast<size_t>(layer)].clips;
        if (column >= static_cast<int>(clips.size()) || !clips[static_cast<size_t>(column)]) return;
        preservedMidi = clips[static_cast<size_t>(column)]->midi_clip;
        baseName = clips[static_cast<size_t>(column)]->name;
        if (static_cast<size_t>(layer) < mix_.layers.size())
            wasActive = render::runtimeActiveInDeck(mix_.layers[static_cast<size_t>(layer)],
                                                    comp_.current_deck,
                                                    static_cast<size_t>(column));
    }

    core::json settings = core::familySettings(*family, presetId.toStdString(), comp_.bpm,
                                               static_cast<int>(comp_.width),
                                               static_cast<int>(comp_.height));
    core::Clip nextClip;
    nextClip.name = baseName.empty()
                        ? core::familyClipName(*family, presetId.toStdString())
                        : baseName;
    nextClip.source = core::json{{"id", "rona_nodes"},
                                 {"type", "obs"},
                                 {"label", family->name},
                                 {"settings", std::move(settings)}};
    // Leave nextClip.midi_clip empty before placeClipAt so placeClipAt's auto-preserve &
    // auto-wire `MIDI In (env) -> visual pulse` runs cleanly, then ensure preservedMidi is set!
    placeClipAt(layer, column, std::move(nextClip), wasActive);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < static_cast<int>(comp_.layers.size()) &&
            column < static_cast<int>(comp_.layers[static_cast<size_t>(layer)].clips.size()) &&
            comp_.layers[static_cast<size_t>(layer)].clips[static_cast<size_t>(column)]) {
            comp_.layers[static_cast<size_t>(layer)].clips[static_cast<size_t>(column)]->midi_clip =
                preservedMidi;
        }
    }
    commitUndo(true);
    rebuildInspector();
    setStatusNotice(
        QStringLiteral("Attached MIDI-reactive visual: %1").arg(QString::fromStdString(family->name)),
        3.0);
}

void MainWindow::showAttachVisualMenu(int layer, int column, const QPoint& globalPos) {
    bool hasClip = false;
    bool isPureMidi = true;
    bool isNodes = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        const auto& clips = comp_.layers[static_cast<size_t>(layer)].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) ||
            !clips[static_cast<size_t>(column)])
            return;
        hasClip = true;
        const auto& src = clips[static_cast<size_t>(column)]->source;
        isPureMidi = core::isPureMidiClipSource(src);
        isNodes = (src.value("id", std::string()) == "rona_nodes");
    }
    if (!hasClip) return;

    QMenu menu(this);
    QMenu* genMenu = menu.addMenu(QStringLiteral("MIDI-Reactive Visual Generators"));
    for (const core::SourceFamily& family : core::sourceFamilies()) {
        if (family.section != "video") continue;
        const QString fid = QString::fromStdString(family.id);
        if (family.presets.empty()) {
            QAction* act = genMenu->addAction(QString::fromStdString(family.name));
            connect(act, &QAction::triggered, this, [this, layer, column, fid] {
                attachVisualFamilyToClip(layer, column, fid, QString());
            });
        } else {
            QMenu* sub = genMenu->addMenu(QString::fromStdString(family.name));
            QAction* defAct = sub->addAction(QStringLiteral("Default"));
            connect(defAct, &QAction::triggered, this, [this, layer, column, fid] {
                attachVisualFamilyToClip(layer, column, fid, QString());
            });
            for (const auto& pr : family.presets) {
                const QString pid = QString::fromStdString(pr.id);
                QAction* pAct = sub->addAction(QString::fromStdString(pr.name));
                connect(pAct, &QAction::triggered, this, [this, layer, column, fid, pid] {
                    attachVisualFamilyToClip(layer, column, fid, pid);
                });
            }
        }
    }

    QAction* fileAct = menu.addAction(QStringLiteral("Attach Video / Image / HTML Fileâ€¦"));
    connect(fileAct, &QAction::triggered, this, [this, layer, column] {
        const QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("Attach Visual Media to MIDI Clip"), QString(),
            QStringLiteral("Visual Media (*.mp4 *.mov *.mkv *.webm *.avi *.png *.jpg *.jpeg "
                           "*.webp *.gif *.html *.htm);;All files (*)"));
        if (file.isEmpty()) return;
        addFilesAt({file}, layer, column);
        commitUndo(true);
        rebuildInspector();
    });

    if (isNodes) {
        menu.addSeparator();
        QAction* editNodesAct = menu.addAction(QStringLiteral("Customize Visual in Node Editorâ€¦"));
        connect(editNodesAct, &QAction::triggered, this, [this, layer, column] {
            openNodeEditor(layer, column);
        });
    }

    if (!isPureMidi) {
        menu.addSeparator();
        QAction* removeVisAct =
            menu.addAction(QStringLiteral("Remove Visual (Keep MIDI Notes Only)"));
        connect(removeVisAct, &QAction::triggered, this, [this, layer, column] {
            core::MidiClipData keptMidi;
            std::string keptName;
            bool wasActive = false;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
                const auto& clips = comp_.layers[static_cast<size_t>(layer)].clips;
                if (column < 0 || column >= static_cast<int>(clips.size()) ||
                    !clips[static_cast<size_t>(column)])
                    return;
                keptMidi = clips[static_cast<size_t>(column)]->midi_clip;
                keptName = clips[static_cast<size_t>(column)]->name;
                if (static_cast<size_t>(layer) < mix_.layers.size())
                    wasActive = render::runtimeActiveInDeck(
                        mix_.layers[static_cast<size_t>(layer)], comp_.current_deck,
                        static_cast<size_t>(column));
            }
            core::Clip pure;
            pure.name = keptName.empty() ? "MIDI Clip" : keptName;
            pure.source = core::makePureMidiClipSource();
            pure.midi_clip = keptMidi;
            if (placeClipAt(layer, column, pure, wasActive)) {
                uint64_t newId = 0;
                {
                    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                    if (comp_.layers[static_cast<size_t>(layer)].clips[static_cast<size_t>(column)])
                        newId = comp_.layers[static_cast<size_t>(layer)]
                                    .clips[static_cast<size_t>(column)]
                                    ->id;
                }
                if (newId != 0)
                    setClipThumbnailImage(newId, MidiClipPanel::renderPoster(keptMidi).toImage());
                commitUndo(true);
                rebuildInspector();
            }
        });
    }

    menu.exec(globalPos);
}

// ============================================================================
// Multi-Deck System, Dashboard Macro Links 1â€“8, Layer Sync & Layer Autopilot
// ============================================================================

void MainWindow::syncCurrentDeckSnapshotLocked() {
    if (comp_.decks.empty()) {
        comp_.decks.push_back(core::Deck{"Deck 1", {}, {}});
    }
    if (comp_.current_deck >= comp_.decks.size()) {
        comp_.current_deck = 0;
    }
    core::Deck& cur = comp_.decks[comp_.current_deck];
    cur.columns = comp_.columns;
    cur.clips.resize(comp_.layers.size());
    for (size_t l = 0; l < comp_.layers.size(); ++l) {
        cur.clips[l] = comp_.layers[l].clips;
    }
}

void MainWindow::rebuildDeckBar() {
    if (!deckTabsLayout_ || !deckTabsHost_) return;
    while (QLayoutItem* item = deckTabsLayout_->takeAt(0)) {
        if (QWidget* w = item->widget()) delete w;
        delete item;
    }

    std::vector<std::string> deckNames;
    size_t activeDeck = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (comp_.decks.empty()) {
            comp_.decks.push_back(core::Deck{"Deck 1", {}, {}});
        }
        if (comp_.current_deck >= comp_.decks.size()) comp_.current_deck = 0;
        activeDeck = comp_.current_deck;
        deckNames.reserve(comp_.decks.size());
        for (size_t i = 0; i < comp_.decks.size(); ++i) {
            deckNames.push_back(comp_.decks[i].name.empty()
                                    ? ("Deck " + std::to_string(i + 1))
                                    : comp_.decks[i].name);
        }
    }

    const QString accentHex = ui::token("accent").name();
    const QString activeCss =
        QStringLiteral("QPushButton{background:#1A1A1C;border:1px solid %1;color:%1;"
                       "border-radius:4px;padding:3px 12px;font-weight:700;}")
            .arg(accentHex);
    const QString idleCss =
        QStringLiteral("QPushButton{background:#151518;border:1px solid #2C2C32;color:#9EA4AE;"
                       "border-radius:4px;padding:3px 12px;}"
                       "QPushButton:hover{border-color:%1;color:#E6EAF0;}")
            .arg(accentHex);

    for (size_t i = 0; i < deckNames.size(); ++i) {
        auto* btn = new QPushButton(QString::fromStdString(deckNames[i]), deckTabsHost_);
        if (i == 0) btn->setObjectName(QStringLiteral("ronaDeck1Button"));
        btn->setCheckable(true);
        btn->setChecked(i == activeDeck);
        ui::applyStoredStyle(btn, i == activeDeck ? activeCss : idleCss);
        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QPushButton::clicked, this, [this, i] { switchToDeck(i); });
        connect(btn, &QWidget::customContextMenuRequested, this, [this, btn, i](const QPoint& pos) {
            QMenu m(this);
            QAction* ren = m.addAction(QStringLiteral("Rename Deckâ€¦"));
            connect(ren, &QAction::triggered, this, [this, i] { renameDeck(i); });
            QAction* dup = m.addAction(QStringLiteral("Duplicate Deck"));
            connect(dup, &QAction::triggered, this, [this, i] {
                switchToDeck(i);
                addNewDeck(true);
            });
            if (comp_.decks.size() > 1) {
                m.addSeparator();
                QAction* del = m.addAction(QStringLiteral("Delete Deck"));
                connect(del, &QAction::triggered, this, [this, i] { removeDeck(i); });
            }
            m.exec(btn->mapToGlobal(pos));
        });
        deckTabsLayout_->addWidget(btn);
    }
}

void MainWindow::switchToDeck(size_t deckIndex) {
    QString switchedName;
    bool didSwitch = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        syncCurrentDeckSnapshotLocked();
        if (deckIndex >= comp_.decks.size()) return;
        if (deckIndex == comp_.current_deck) {
            rebuildDeckBar();
            return;
        }
        const size_t previousDeck = comp_.current_deck;
        comp_.current_deck = deckIndex;
        const core::Deck& target = comp_.decks[deckIndex];
        switchedName = QString::fromStdString(
            target.name.empty() ? ("Deck " + std::to_string(deckIndex + 1)) : target.name);

        if (!target.columns.empty()) {
            comp_.columns = target.columns;
        }
        const size_t numCols = std::max<size_t>(1, comp_.columns.size());
        if (comp_.columns.empty()) {
            for (size_t c = 0; c < numCols; ++c)
                comp_.columns.push_back(core::Column{"Column " + std::to_string(c + 1)});
        }

        for (size_t l = 0; l < comp_.layers.size(); ++l) {
            if (l < target.clips.size()) {
                comp_.layers[l].clips = target.clips[l];
            } else {
                comp_.layers[l].clips.clear();
            }
            comp_.layers[l].clips.resize(comp_.columns.size());
        }

        // Switching decks only swaps the visible/editable grid. Running clips keep playing:
        // active/clip_id/generation/active_deck stay untouched so the renderer and audio
        // engine continue the old deck's clip until the user triggers a clip in this deck.
        // Only pending quantised launches are dropped so a queued cell from the previous
        // deck cannot fire later against the newly selected grid.
        for (auto& rt : mix_.layers) {
            if (rt.active && rt.active_deck == render::kNoActiveDeck)
                rt.active_deck = previousDeck;
            rt.queued.reset();
            rt.queuedClear = false;
        }
        mix_.activeColumn = -1;
        mix_.queuedColumn = -1;
        lastCell_.reset();
        previewCell_.reset();
        mix_.preview.clip.reset();
        mix_.preview.generation++;
        selectedColumn_ = 0;
        didSwitch = true;
    }
    if (!didSwitch) return;
    rebuildDeckBar();
    rebuildGrid();
    refreshGrid();
    rebuildInspector();
    refreshMidiClipPanel();
    applyPreviewSource();
    commitUndo(true);
    syncResolumeLink();
    setStatusNotice(QStringLiteral("Switched to %1").arg(switchedName), 2.5);
}

void MainWindow::addNewDeck(bool duplicateCurrent) {
    size_t newIndex = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        syncCurrentDeckSnapshotLocked();
        core::Deck next;
        next.name = "Deck " + std::to_string(comp_.decks.size() + 1);
        if (duplicateCurrent && comp_.current_deck < comp_.decks.size()) {
            const core::Deck& src = comp_.decks[comp_.current_deck];
            next.name = src.name + " Copy";
            next.columns = src.columns;
            next.clips = src.clips;
            for (auto& layerClips : next.clips) {
                for (auto& slot : layerClips) {
                    if (slot) slot->id = comp_.next_id++;
                }
            }
        } else {
            next.columns.resize(comp_.columns.size());
            for (size_t c = 0; c < next.columns.size(); ++c) {
                next.columns[c].name = "Column " + std::to_string(c + 1);
            }
            next.clips.resize(comp_.layers.size());
            for (auto& layerClips : next.clips) {
                layerClips.resize(next.columns.size());
            }
        }
        comp_.decks.push_back(std::move(next));
        newIndex = comp_.decks.size() - 1;
    }
    switchToDeck(newIndex);
}

void MainWindow::renameDeck(size_t deckIndex) {
    QString current;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (deckIndex >= comp_.decks.size()) return;
        current = QString::fromStdString(comp_.decks[deckIndex].name);
        if (current.isEmpty()) current = QStringLiteral("Deck %1").arg(deckIndex + 1);
    }
    bool ok = false;
    const QString next = QInputDialog::getText(
        this, QStringLiteral("Rename Deck"), QStringLiteral("Deck name:"), QLineEdit::Normal,
        current, &ok);
    if (!ok || next.trimmed().isEmpty()) return;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (deckIndex >= comp_.decks.size()) return;
        comp_.decks[deckIndex].name = next.trimmed().toStdString();
    }
    rebuildDeckBar();
    commitUndo(true);
}

void MainWindow::removeDeck(size_t deckIndex) {
    size_t loadIndex = 0;
    bool needReload = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        syncCurrentDeckSnapshotLocked();
        if (comp_.decks.size() <= 1 || deckIndex >= comp_.decks.size()) return;
        const size_t previousDeck = comp_.current_deck;
        for (auto& rt : mix_.layers) {
            if (rt.active && rt.active_deck == render::kNoActiveDeck)
                rt.active_deck = previousDeck;
        }
        comp_.decks.erase(comp_.decks.begin() + static_cast<std::ptrdiff_t>(deckIndex));
        if (comp_.current_deck == deckIndex) {
            comp_.current_deck = std::min(deckIndex, comp_.decks.size() - 1);
            loadIndex = comp_.current_deck;
            needReload = true;
        } else if (comp_.current_deck > deckIndex) {
            --comp_.current_deck;
        }
        // Re-index playing clips: clips from decks after the erased one follow their deck,
        // clips that lived in the erased deck are ejected, and clips from other decks keep
        // playing across the reload of the selected deck.
        for (auto& rt : mix_.layers) {
            if (rt.active && rt.active_deck != render::kNoActiveDeck) {
                if (rt.active_deck == deckIndex) {
                    rt.active.reset();
                    rt.active_deck = render::kNoActiveDeck;
                    rt.clip_id = 0;
                    rt.generation++;
                } else if (rt.active_deck > deckIndex) {
                    --rt.active_deck;
                }
            }
            rt.queued.reset();
            rt.queuedClear = false;
        }
    }
    if (needReload) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            const core::Deck& target = comp_.decks[loadIndex];
            if (!target.columns.empty()) comp_.columns = target.columns;
            for (size_t l = 0; l < comp_.layers.size(); ++l) {
                comp_.layers[l].clips = (l < target.clips.size()) ? target.clips[l]
                                                                  : std::vector<std::optional<core::Clip>>{};
                comp_.layers[l].clips.resize(comp_.columns.size());
            }
            mix_.activeColumn = -1;
            mix_.queuedColumn = -1;
            lastCell_.reset();
            previewCell_.reset();
            mix_.preview.clip.reset();
            mix_.preview.generation++;
        }
        rebuildGrid();
        refreshGrid();
        rebuildInspector();
        refreshMidiClipPanel();
        applyPreviewSource();
    }
    rebuildDeckBar();
    syncResolumeLink();
    commitUndo(true);
}

void MainWindow::refreshDashboardPanel() {
    std::array<float, 8> vals{};
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        vals = comp_.dashboard;
    }
    for (size_t d = 0; d < 8; ++d) {
        if (dashboardSliders_[d]) {
            const QSignalBlocker b(dashboardSliders_[d]);
            dashboardSliders_[d]->setValue(
                std::clamp(static_cast<int>(std::lround(vals[d] * 1000.0f)), 0, 1000));
        }
        if (dashboardLabels_[d]) {
            dashboardLabels_[d]->setText(
                QStringLiteral("%1%").arg(static_cast<int>(std::lround(vals[d] * 100.0f))));
        }
    }
    syncDashboardPanel();
}

void MainWindow::syncDashboardPanel() {
    if (!dashboardPanel_) return;
    core::DashboardConfig config;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        normalizeDashboardConfig(comp_.dashboard_panel);
        config = comp_.dashboard_panel;
    }
    std::unordered_map<uint64_t, float> values;
    if (const core::DashboardLayout* layout = config.activeLayout()) {
        for (const core::DashboardControl& control : layout->controls) {
            const int cellCount = std::clamp(control.rows * control.cols, 1, 64);
            for (int cellIndex = 0; cellIndex < cellCount; ++cellIndex) {
                const uint64_t key = core::dashboardCellKey(control.id, cellIndex);
                const float fallback =
                    cellIndex < static_cast<int>(control.cells.size())
                        ? std::clamp(control.cells[static_cast<size_t>(cellIndex)].value, 0.0f,
                                     1.0f)
                        : std::clamp(control.value, 0.0f, 1.0f);
                auto it = dashboardValues_.find(key);
                if (it == dashboardValues_.end()) {
                    dashboardValues_[key] = fallback;
                    values[key] = fallback;
                } else {
                    values[key] = std::clamp(it->second, 0.0f, 1.0f);
                }
            }
        }
    }
    dashboardPanel_->setDashboardConfig(config);
    dashboardPanel_->setValues(values);
    dashboardPanel_->setActiveNotes(dashboardActiveNotes_);
    dashboardPanel_->setPerformanceMode(dashboardPerformanceMode_);
}

namespace {

std::vector<std::string> splitTargetPath(const std::string& path) {
    std::vector<std::string> parts;
    std::string current;
    for (char c : path) {
        if (c == '.') {
            parts.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(current);
    return parts;
}

bool parseIndexToken(const std::string& token, int& out, int maxValue = 1000000) {
    if (token.empty()) return false;
    try {
        size_t used = 0;
        const int value = std::stoi(token, &used);
        if (used != token.size() || value < 0 || value > maxValue) return false;
        out = value;
        return true;
    } catch (...) {
        return false;
    }
}

bool setEffectParamValue(core::Effect& effect, const std::string& key, float value) {
    if (key == "__mix__") {
        effect.mix.value = value;
        effect.mix.mod_config.base = value;
        return true;
    }
    const auto it = effect.params.find(key);
    if (it == effect.params.end()) return false;
    it->second.value = value;
    it->second.mod_config.base = value;
    return true;
}

} // namespace

bool MainWindow::applyDashboardTargetLocked(const std::string& target, float value) {
    const std::vector<std::string> parts = splitTargetPath(target);
    if (parts.size() < 2) return false;
    if (parts[0] == "comp") {
        if (parts[1] == "master") {
            const float v = std::clamp(value, 0.0f, 1.0f);
            comp_.master = v;
            if (masterSlider_) {
                const QSignalBlocker block(masterSlider_);
                masterSlider_->setValue(std::clamp(static_cast<int>(std::lround(v * 100.0f)), 0, 100));
            }
            return true;
        }
        if (parts[1] == "crossfader") {
            const float v = std::clamp(value, 0.0f, 1.0f);
            comp_.crossfader.position = v;
            if (crossfader_) {
                const QSignalBlocker block(crossfader_);
                crossfader_->setValue(std::clamp(static_cast<int>(std::lround(v * 1000.0f)), 0, 1000));
            }
            return true;
        }
        if (parts[1] == "dashboard" && parts.size() >= 3) {
            int index = -1;
            if (!parseIndexToken(parts[2], index, 7)) return false;
            const float v = std::clamp(value, 0.0f, 1.0f);
            comp_.dashboard[static_cast<size_t>(index)] = v;
            if (dashboardSliders_[static_cast<size_t>(index)]) {
                const QSignalBlocker block(dashboardSliders_[static_cast<size_t>(index)]);
                dashboardSliders_[static_cast<size_t>(index)]->setValue(
                    std::clamp(static_cast<int>(std::lround(v * 1000.0f)), 0, 1000));
            }
            if (dashboardLabels_[static_cast<size_t>(index)]) {
                dashboardLabels_[static_cast<size_t>(index)]->setText(
                    QStringLiteral("%1%").arg(static_cast<int>(std::lround(v * 100.0f))));
            }
            return true;
        }
        if ((parts[1] == "fx" || parts[1] == "effect") && parts.size() >= 4) {
            int index = -1;
            if (!parseIndexToken(parts[2], index) || index >= static_cast<int>(comp_.effects.size()))
                return false;
            return setEffectParamValue(comp_.effects[static_cast<size_t>(index)], parts[3], value);
        }
        if (parts[1] == "audiofx") {
            int fxIndex = -1;
            uint32_t paramId = 0;
            if (!core::parseDashboardVstAudioFxParamTarget(target, fxIndex, paramId) ||
                fxIndex < 0 || fxIndex >= static_cast<int>(comp_.audio_effects.size()))
                return false;
            const core::LayerAudioFxSpec& fx = comp_.audio_effects[static_cast<size_t>(fxIndex)];
            if (fx.plugin_path.empty()) return false;
            auto plugin = render::AudioEngine::instance().acquireUiVstPlugin(
                "comp_fx_" + std::to_string(fxIndex), fx.plugin_path, fx.state_b64);
            if (!plugin || !plugin->valid()) return false;
            plugin->setParameter(paramId, std::clamp(value, 0.0f, 1.0f));
            return true;
        }
        return false;
    }
    if (parts[0] == "layer" && parts.size() >= 3) {
        int layerIndex = -1;
        if (!parseIndexToken(parts[1], layerIndex) ||
            layerIndex >= static_cast<int>(comp_.layers.size()))
            return false;
        core::Layer& layer = comp_.layers[static_cast<size_t>(layerIndex)];
        if (parts[2] == "opacity") { layer.opacity = std::clamp(value, 0.0f, 1.0f); return true; }
        if (parts[2] == "master") { layer.master = std::clamp(value, 0.0f, 1.0f); return true; }
        if (parts[2] == "volume") { layer.volume = std::clamp(value, 0.0f, 1.0f); return true; }
        if (parts[2] == "pan") { layer.pan = std::clamp(value, -1.0f, 1.0f); return true; }
        if (parts[2] == "transform" && parts.size() >= 4)
            return setEffectParamValue(layer.transform, parts[3], value);
        if ((parts[2] == "fx" || parts[2] == "effect") && parts.size() >= 5) {
            int fxIndex = -1;
            if (!parseIndexToken(parts[3], fxIndex) ||
                fxIndex >= static_cast<int>(layer.effects.size()))
                return false;
            return setEffectParamValue(layer.effects[static_cast<size_t>(fxIndex)], parts[4], value);
        }
        if (parts[2] == "look" && parts.size() >= 4)
            return setEffectParamValue(layer.look, parts[3], value);
        return false;
    }
    if (parts[0] == "clip" && parts.size() >= 4) {
        int layerIndex = -1;
        int columnIndex = -1;
        if (!parseIndexToken(parts[1], layerIndex) ||
            layerIndex >= static_cast<int>(comp_.layers.size()))
            return false;
        auto& clips = comp_.layers[static_cast<size_t>(layerIndex)].clips;
        if (!parseIndexToken(parts[2], columnIndex) ||
            columnIndex >= static_cast<int>(clips.size()))
            return false;
        std::optional<core::Clip>& slot = clips[static_cast<size_t>(columnIndex)];
        if (!slot) return false;
        core::Clip& clip = *slot;
        if (parts[3] == "opacity") { clip.opacity = std::clamp(value, 0.0f, 1.0f); return true; }
        if (parts[3] == "pos_x") { clip.pos_x = value; return true; }
        if (parts[3] == "pos_y") { clip.pos_y = value; return true; }
        if (parts[3] == "scale_x") { clip.scale_x = value; return true; }
        if (parts[3] == "scale_y") { clip.scale_y = value; return true; }
        if (parts[3] == "rotation_x") { clip.rotation_x = value; return true; }
        if (parts[3] == "rotation_y") { clip.rotation_y = value; return true; }
        if (parts[3] == "rotation_z") { clip.rotation_z = value; return true; }
        if (parts[3] == "volume_db") { clip.volume_db = value; return true; }
        if (parts[3] == "pan") { clip.pan = std::clamp(value, -1.0f, 1.0f); return true; }
        if (parts[3] == "speed") { clip.speed = std::clamp(value, 0.01f, 2.0f); return true; }
        if (parts[3] == "pitch") { clip.pitch = std::clamp(value, 0.25f, 4.0f); return true; }
        if (parts[3] == "bpm_multiplier") {
            clip.bpm_multiplier = std::clamp(value, 0.0625f, 2.0f);
            return true;
        }
        if (parts[3] == "transform" && parts.size() >= 5)
            return setEffectParamValue(clip.transform, parts[4], value);
        if ((parts[3] == "fx" || parts[3] == "effect") && parts.size() >= 6) {
            int fxIndex = -1;
            if (!parseIndexToken(parts[4], fxIndex) ||
                fxIndex >= static_cast<int>(clip.effects.size()))
                return false;
            return setEffectParamValue(clip.effects[static_cast<size_t>(fxIndex)], parts[5], value);
        }
    }
    return false;
}

void MainWindow::applyDashboardBindings(const std::vector<core::DashboardGroupBinding>& bindings,
                                        float normalizedValue) {
    if (bindings.empty()) return;
    bool changed = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        for (const core::DashboardGroupBinding& binding : bindings) {
            if (binding.target.empty()) continue;
            const float targetValue = core::dashboardMapBinding(binding, normalizedValue);
            if (applyDashboardTargetLocked(binding.target, targetValue)) changed = true;
        }
    }
    if (changed) dashboardUiDirty_ = true;
}

void MainWindow::handleDashboardControlValue(uint64_t controlId, int cellIndex,
                                             float normalizedValue) {
    normalizedValue = std::clamp(normalizedValue, 0.0f, 1.0f);
    const uint64_t key = core::dashboardCellKey(controlId, cellIndex);
    dashboardValues_[key] = normalizedValue;
    std::vector<core::DashboardGroupBinding> bindings;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (const core::DashboardControl* live =
                comp_.dashboard_panel.findControl(controlId)) {
            if (cellIndex >= 0 && cellIndex < static_cast<int>(live->cells.size()))
                bindings = live->cells[static_cast<size_t>(cellIndex)].bindings;
            else
                bindings = live->bindings;
        }
    }
    applyDashboardBindings(bindings, normalizedValue);
    if (dashboardPanel_) dashboardPanel_->setValues(dashboardValues_);
}

void MainWindow::triggerCells(const std::vector<core::DashboardMatrixTarget>& targets) {
    if (targets.empty()) return;
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (mix_.layers.size() < comp_.layers.size())
        mix_.layers.resize(comp_.layers.size());
    if (lastLayerColumn_.size() < comp_.layers.size())
        lastLayerColumn_.resize(comp_.layers.size(), -1);
    cancelQueuesLocked();
    mix_.activeColumn = -1;
    bool anyImmediate = false;
    bool anyChanged = false;
    int lastLayer = -1;
    int lastColumn = -1;
    for (const core::DashboardMatrixTarget& target : targets) {
        const int layerIndex = target.layer;
        const int columnIndex = target.column;
        if (layerIndex < 0 || layerIndex >= static_cast<int>(comp_.layers.size())) continue;
        auto& clips = comp_.layers[static_cast<size_t>(layerIndex)].clips;
        if (columnIndex < 0 || columnIndex >= static_cast<int>(clips.size())) continue;
        auto& rt = mix_.layers[static_cast<size_t>(layerIndex)];
        lastLayerColumn_[static_cast<size_t>(layerIndex)] = columnIndex;
        const bool isEmptyTarget =
            target.clip_id == 0 || !clips[static_cast<size_t>(columnIndex)];
        if (isEmptyTarget) {
            // Captured empty/cleared layer: eject the layer so the matrix scene matches.
            rt.active.reset();
            rt.active_deck = render::kNoActiveDeck;
            rt.clip_id = 0;
            rt.generation++;
            rt.queued.reset();
            rt.queuedClear = false;
            if (layerIndex < static_cast<int>(errorColumn_.size()))
                errorColumn_[static_cast<size_t>(layerIndex)].reset();
            anyImmediate = true;
            anyChanged = true;
            continue;
        }
        const core::Clip& clip = *clips[static_cast<size_t>(columnIndex)];
        if (clip.beat_snap < 0 ||
            (comp_.launch_quantise == core::LaunchQuantise::Off && clip.beat_snap == 0)) {
            applyTriggerLocked(layerIndex, columnIndex);
            anyImmediate = true;
        } else {
            rt.queued = static_cast<size_t>(columnIndex);
            rt.queued_beat = clip.beat_snap > 0
                                 ? clipSnapBoundary(clock_.beat(), clip.beat_snap)
                                 : core::next_launch_beat(clock_.beat(), comp_.launch_quantise);
        }
        anyChanged = true;
        lastLayer = layerIndex;
        lastColumn = columnIndex;
    }
    if (lastLayer >= 0) setPreview(lastLayer, lastColumn);
    if (!liveMode_ && anyImmediate) render::takeProgram(mix_);
    if (anyChanged) refreshGrid();
    dashboardUiDirty_ = true;
    syncResolumeLink();
}

void MainWindow::startDashboardMidiLearn(uint64_t controlId, int cellIndex) {
    bool valid = false;
    int safeCell = std::max(0, cellIndex);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        normalizeDashboardConfig(comp_.dashboard_panel);
        if (const core::DashboardControl* live = comp_.dashboard_panel.findControl(controlId)) {
            valid = true;
            const int count = std::max(1, static_cast<int>(live->cells.size()));
            safeCell = std::clamp(safeCell, 0, count - 1);
        }
    }
    if (!valid) return;
    dashboardLearnActive_ = true;
    dashboardLearnControl_ = controlId;
    dashboardLearnCell_ = safeCell;
    if (dashboardPanel_) {
        dashboardPanel_->setMidiStatus(
            QStringLiteral("MIDI Learn: move a knob or press a pad..."));
    }
    setStatusNotice(QStringLiteral("Dashboard MIDI Learn: move a knob or press a pad"), 4.0);
}

void MainWindow::showDashboardControlMenu(uint64_t controlId, int cellIndex,
                                          const QPoint& globalPos) {
    core::DashboardControl control;
    bool found = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        normalizeDashboardConfig(comp_.dashboard_panel);
        if (const core::DashboardControl* live = comp_.dashboard_panel.findControl(controlId)) {
            control = *live;
            found = true;
        }
    }
    if (!found) return;
    const bool isMatrix = control.type == core::DashboardControlType::MatrixButton;
    const int safeCell =
        isMatrix ? std::clamp(cellIndex, 0, std::max(0, static_cast<int>(control.cells.size()) - 1))
                 : std::max(0, cellIndex);
    QMenu menu(this);
    if (isMatrix) {
        QAction* capture = menu.addAction(QStringLiteral("Capture Active Clips"));
        capture->setToolTip(
            QStringLiteral("Replace this button's targets with the clips currently active on "
                           "Layer Control"));
        connect(capture, &QAction::triggered, this, [this, controlId, safeCell] {
            captureActiveClipsToMatrixCell(controlId, safeCell);
        });
        menu.addSeparator();
    }
    QAction* learn = menu.addAction(QStringLiteral("MIDI Learn (Move Hardware Control)"));
    connect(learn, &QAction::triggered, this, [this, controlId, isMatrix, safeCell] {
        startDashboardMidiLearn(controlId, isMatrix ? 0 : safeCell);
    });
    const bool hasMidi =
        isMatrix ? control.midi.enabled
                 : (safeCell < static_cast<int>(control.cells.size()) &&
                    control.cells[static_cast<size_t>(safeCell)].midi.enabled);
    if (hasMidi) {
        QAction* clear = menu.addAction(QStringLiteral("Clear MIDI Mapping"));
        connect(clear, &QAction::triggered, this, [this, controlId, isMatrix, safeCell] {
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                if (core::DashboardControl* live = comp_.dashboard_panel.findControl(controlId)) {
                    if (isMatrix) {
                        live->midi = core::DashboardMidiMapping{};
                    } else if (safeCell < static_cast<int>(live->cells.size())) {
                        live->cells[static_cast<size_t>(safeCell)].midi =
                            core::DashboardMidiMapping{};
                    }
                }
                normalizeDashboardConfig(comp_.dashboard_panel);
            }
            syncDashboardPanel();
            if (dashboardPanel_)
                dashboardPanel_->setMidiStatus(QStringLiteral("MIDI mapping cleared"));
        });
    }
    menu.addSeparator();
    QAction* edit = menu.addAction(QStringLiteral("Open Dashboard Editor"));
    connect(edit, &QAction::triggered, this, [this] { openDashboardEditor(); });
    menu.exec(globalPos);
}

void MainWindow::captureActiveClipsToMatrixCell(uint64_t controlId, int cellIndex) {
    std::vector<core::DashboardMatrixTarget> targets;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (lastLayerColumn_.size() < comp_.layers.size())
            lastLayerColumn_.resize(comp_.layers.size(), -1);
        for (size_t layerIndex = 0; layerIndex < comp_.layers.size(); ++layerIndex) {
            const auto& clips = comp_.layers[layerIndex].clips;
            int columnIndex = -1;
            uint64_t clipId = 0;
            if (layerIndex < mix_.layers.size()) {
                const render::LayerRuntime& rt = mix_.layers[layerIndex];
                if (render::runtimeActiveInCurrentDeck(rt, comp_.current_deck) &&
                    rt.active && *rt.active < clips.size()) {
                    columnIndex = static_cast<int>(*rt.active);
                    if (clips[*rt.active]) clipId = clips[*rt.active]->id;
                }
            }
            if (columnIndex < 0) {
                const int last = lastLayerColumn_[layerIndex];
                if (last >= 0 && last < static_cast<int>(clips.size()))
                    columnIndex = last;
                else if (selectedColumn_ >= 0 &&
                         selectedColumn_ < static_cast<int>(clips.size()))
                    columnIndex = selectedColumn_;
                else if (!clips.empty())
                    columnIndex = 0;
                // Inactive/cleared layer: capture an empty target so triggering the
                // matrix button reproduces the cleared layer.
                clipId = 0;
            }
            if (columnIndex < 0) continue;
            targets.push_back(core::DashboardMatrixTarget{static_cast<int>(layerIndex),
                                                          columnIndex, clipId});
        }
    }
    if (targets.empty()) {
        setStatusNotice(QStringLiteral("Capture: no layers available"), 3.0);
        return;
    }
    bool applied = false;
    int appliedCell = std::max(0, cellIndex);
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        normalizeDashboardConfig(comp_.dashboard_panel);
        if (core::DashboardControl* live = comp_.dashboard_panel.findControl(controlId)) {
            if (live->type == core::DashboardControlType::MatrixButton && !live->cells.empty()) {
                appliedCell =
                    std::clamp(cellIndex, 0, static_cast<int>(live->cells.size()) - 1);
                live->cells[static_cast<size_t>(appliedCell)].actions = targets;
                applied = true;
            }
        }
    }
    if (!applied) return;
    syncDashboardPanel();
    if (dashboardPanel_) dashboardPanel_->flashMatrixCell(controlId, appliedCell);
    int activeCount = 0;
    for (const core::DashboardMatrixTarget& target : targets)
        if (target.clip_id != 0) ++activeCount;
    setStatusNotice(
        QStringLiteral("Captured %1 layer(s) (%2 active) to Matrix Button")
            .arg(static_cast<int>(targets.size()))
            .arg(activeCount),
        3.0);
}

void MainWindow::pollDashboardMidi() {
    if (!dashboardPanel_) return;
    MidiInput& midi = MidiInput::instance();
    if (!dashboardMidiCursorReady_) {
        dashboardMidiCursor_ = midi.currentCursor();
        dashboardMidiCursorReady_ = true;
    }
    if (dashboardMidiDevices_.empty()) dashboardMidiDevices_ = midi.devices();

    HardwareMidiMessage messages[64];
    const size_t count = midi.readMessages(dashboardMidiCursor_, messages, 64);
    if (count == 0) return;

    std::vector<core::DashboardControl> controls;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (const core::DashboardLayout* layout = comp_.dashboard_panel.activeLayout())
            controls = layout->controls;
    }

    bool notesChanged = false;
    bool learnCaptured = false;
    uint64_t learnControlId = 0;
    int learnCellIndex = 0;
    core::DashboardMidiMapping learnedMapping;
    std::string learnMessage;
    std::unordered_map<uint64_t, float> valueUpdates;
    std::unordered_map<uint64_t, std::pair<uint64_t, int>> valueUpdateKeys;
    struct PendingMatrixTrigger {
        uint64_t controlId = 0;
        int cellIndex = 0;
        std::vector<core::DashboardMatrixTarget> actions;
    };
    std::vector<PendingMatrixTrigger> matrixTriggers;
    std::unordered_set<uint64_t> triggeredMatrixCells;

    for (size_t i = 0; i < count; ++i) {
        const HardwareMidiMessage& msg = messages[i];
        const int high = msg.status & 0xF0;
        const int channel = msg.status & 0x0F;
        const std::string kind = high == 0xB0 ? "cc" : (high == 0x90 || high == 0x80) ? "note" : "";
        if (kind.empty()) continue;
        const std::string deviceName =
            msg.deviceIndex < dashboardMidiDevices_.size()
                ? dashboardMidiDevices_[static_cast<size_t>(msg.deviceIndex)]
                : std::string();
        const bool isNoteOn = high == 0x90 && msg.data2 > 0;
        const bool isNoteOff = high == 0x80 || (high == 0x90 && msg.data2 == 0);
        const bool isCc = high == 0xB0;

        // Piano monitor: keep active notes across channels; NoteOn velocity 0 = NoteOff.
        if (kind == "note") {
            if (isNoteOn) {
                const int note = std::clamp(static_cast<int>(msg.data1), 0, 127);
                const float velocity = std::clamp(msg.data2 / 127.0f, 0.05f, 1.0f);
                if (dashboardActiveNotes_.find(note) == dashboardActiveNotes_.end() ||
                    std::fabs(dashboardActiveNotes_[note] - velocity) > 1e-4f) {
                    dashboardActiveNotes_[note] = velocity;
                    notesChanged = true;
                }
            } else if (isNoteOff) {
                if (dashboardActiveNotes_.erase(static_cast<int>(msg.data1)) > 0) notesChanged = true;
            }
        }

        if (dashboardLearnActive_ && !learnCaptured) {
            if (isCc || isNoteOn) {
                learnedMapping.enabled = true;
                learnedMapping.device = deviceName;
                learnedMapping.channel = channel;
                learnedMapping.message = isCc ? "cc" : "note";
                learnedMapping.number = std::clamp(static_cast<int>(msg.data1), 0, 127);
                learnedMapping.invert = false;
                learnControlId = dashboardLearnControl_;
                learnCellIndex = dashboardLearnCell_;
                learnCaptured = true;
                learnMessage = QStringLiteral("Ch %1 %2 %3")
                                   .arg(channel + 1)
                                   .arg(isCc ? QStringLiteral("CC") : QStringLiteral("Note"))
                                   .arg(learnedMapping.number)
                                   .toStdString();
                continue;
            }
        }

        for (const core::DashboardControl& control : controls) {
            if (control.type == core::DashboardControlType::MatrixButton) {
                const core::DashboardMidiMapping& mapping = control.midi;
                if (!mapping.enabled) continue;
                if (!mapping.device.empty() && mapping.device != deviceName) continue;
                if (mapping.channel >= 0 && mapping.channel != channel) continue;
                const bool ccMapping = mapping.message == "cc";
                if (ccMapping && !isCc) continue;
                if (!ccMapping && !(isNoteOn || isNoteOff)) continue;
                // A matrix grid maps consecutive message numbers to its cells starting at
                // the configured number (e.g. note 60..67 for 2x4).
                const int cellCount = std::max(1, static_cast<int>(control.cells.size()));
                const int offset = static_cast<int>(msg.data1) - mapping.number;
                if (offset < 0 || offset >= cellCount) continue;
                const bool pressed = isCc ? (msg.data2 >= 64) : isNoteOn;
                const uint64_t stateKey = control.id * 128ULL + static_cast<uint64_t>(offset);
                bool& previous = dashboardMidiButtonState_[stateKey];
                if (pressed && !previous && !triggeredMatrixCells.count(stateKey)) {
                    triggeredMatrixCells.insert(stateKey);
                    const std::vector<core::DashboardMatrixTarget> actions =
                        offset < static_cast<int>(control.cells.size())
                            ? control.cells[static_cast<size_t>(offset)].actions
                            : std::vector<core::DashboardMatrixTarget>{};
                    matrixTriggers.push_back(PendingMatrixTrigger{control.id, offset, actions});
                }
                previous = pressed;
            } else if (control.type == core::DashboardControlType::Rotary ||
                       control.type == core::DashboardControlType::FaderX ||
                       control.type == core::DashboardControlType::FaderY) {
                if (isNoteOff) continue;
                const int cellCount = static_cast<int>(control.cells.size());
                for (int cellIndex = 0; cellIndex < cellCount; ++cellIndex) {
                    const core::DashboardMidiMapping& cellMapping =
                        control.cells[static_cast<size_t>(cellIndex)].midi;
                    if (!cellMapping.enabled) continue;
                    if (!cellMapping.device.empty() && cellMapping.device != deviceName)
                        continue;
                    if (cellMapping.channel >= 0 && cellMapping.channel != channel) continue;
                    const bool ccMapping = cellMapping.message == "cc";
                    if (ccMapping && !isCc) continue;
                    if (!ccMapping && !isNoteOn) continue;
                    if (cellMapping.number != static_cast<int>(msg.data1)) continue;
                    float value =
                        std::clamp(static_cast<float>(msg.data2) / 127.0f, 0.0f, 1.0f);
                    if (cellMapping.invert) value = 1.0f - value;
                    const uint64_t key = core::dashboardCellKey(control.id, cellIndex);
                    valueUpdates[key] = value;
                    valueUpdateKeys[key] = {control.id, cellIndex};
                }
            }
        }
    }

    if (learnCaptured) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            if (core::DashboardControl* target = comp_.dashboard_panel.findControl(learnControlId)) {
                if (target->type == core::DashboardControlType::MatrixButton)
                    target->midi = learnedMapping;
                else if (learnCellIndex >= 0 &&
                         learnCellIndex < static_cast<int>(target->cells.size()))
                    target->cells[static_cast<size_t>(learnCellIndex)].midi = learnedMapping;
            }
        }
        dashboardLearnActive_ = false;
        dashboardLearnControl_ = 0;
        dashboardLearnCell_ = 0;
        syncDashboardPanel();
        if (dashboardPanel_) {
            dashboardPanel_->setMidiStatus(QStringLiteral("MIDI learned: %1")
                                               .arg(QString::fromStdString(learnMessage)));
        }
        setStatusNotice(QStringLiteral("Dashboard MIDI mapping learned"), 3.0);
    }

    for (const auto& [key, value] : valueUpdates) {
        const auto refIt = valueUpdateKeys.find(key);
        if (refIt == valueUpdateKeys.end()) continue;
        handleDashboardControlValue(refIt->second.first, refIt->second.second, value);
    }
    for (const PendingMatrixTrigger& trigger : matrixTriggers) {
        if (!trigger.actions.empty()) triggerCells(trigger.actions);
        if (dashboardPanel_)
            dashboardPanel_->flashMatrixCell(trigger.controlId, trigger.cellIndex);
    }
    if (notesChanged && dashboardPanel_) dashboardPanel_->setActiveNotes(dashboardActiveNotes_);
}

void MainWindow::setDashboardPerformanceMode(bool on) {
    if (on == dashboardPerformanceMode_) {
        if (dashboardPanel_) dashboardPanel_->setPerformanceMode(on);
        if (dashboardPerformanceAction_) {
            const QSignalBlocker block(dashboardPerformanceAction_);
            dashboardPerformanceAction_->setChecked(on);
        }
        return;
    }
    if (on) {
        static constexpr int kPerfStateVersion = 5;
        dashboardSavedState_ = saveState(kPerfStateVersion);
        dashboardSavedMenuVisible_ = menuBar()->isVisible();
        dashboardSavedStatusVisible_ = !statusBar()->isHidden();
        dashboardSavedToolbarVisible_.clear();
        for (QToolBar* toolBar : findChildren<QToolBar*>())
            dashboardSavedToolbarVisible_.push_back(toolBar->isVisible());
        menuBar()->hide();
        for (QToolBar* toolBar : findChildren<QToolBar*>()) toolBar->hide();
        statusBar()->hide();
        for (QDockWidget* dock : findChildren<QDockWidget*>()) {
            if (!dock) continue;
            if (dock == previewDock_ || dock == programDock_ || dock == dashboardDock_) continue;
            dock->hide();
        }
        if (dashboardDock_) {
            dashboardDock_->setFloating(false);
            removeDockWidget(dashboardDock_);
            addDockWidget(Qt::LeftDockWidgetArea, dashboardDock_);
            dashboardDock_->show();
            dashboardDock_->raise();
        }
        if (previewDock_) previewDock_->show();
        if (programDock_) programDock_->show();
        dashboardPerformanceMode_ = true;
    } else {
        static constexpr int kPerfStateVersion = 5;
        dashboardPerformanceMode_ = false;
        if (!dashboardSavedState_.isEmpty()) {
            restoreState(dashboardSavedState_, kPerfStateVersion);
            dashboardSavedState_.clear();
        }
        menuBar()->setVisible(dashboardSavedMenuVisible_);
        statusBar()->setVisible(dashboardSavedStatusVisible_);
        const QList<QToolBar*> toolBars = findChildren<QToolBar*>();
        for (int i = 0; i < toolBars.size(); ++i) {
            const bool visible = i < static_cast<int>(dashboardSavedToolbarVisible_.size())
                                     ? dashboardSavedToolbarVisible_[static_cast<size_t>(i)]
                                     : true;
            toolBars[i]->setVisible(visible);
        }
        refreshDockHeaders();
    }
    if (dashboardPanel_) dashboardPanel_->setPerformanceMode(dashboardPerformanceMode_);
    if (dashboardPerformanceAction_) {
        const QSignalBlocker block(dashboardPerformanceAction_);
        dashboardPerformanceAction_->setChecked(dashboardPerformanceMode_);
    }
}

void MainWindow::openDashboardEditor() {
    if (!dashboardServer_) {
        setStatusNotice(QStringLiteral("Dashboard editor server unavailable"), 3.0);
        return;
    }
    QString error;
    if (!dashboardServer_->start(&error)) {
        setStatusNotice(QStringLiteral("Dashboard editor failed to start: %1").arg(error), 5.0);
        return;
    }
    const QString url = dashboardServer_->url();
    if (!QDesktopServices::openUrl(QUrl(url))) {
        setStatusNotice(QStringLiteral("Could not open browser for %1").arg(url), 5.0);
        return;
    }
    setStatusNotice(QStringLiteral("Dashboard editor opened: %1").arg(url), 5.0);
    if (dashboardPanel_) dashboardPanel_->setMidiStatus(QStringLiteral("Editor: %1").arg(url));
}

core::json MainWindow::dashboardEditorState() {
    const std::vector<std::string> devices = MidiInput::instance().devices();
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    normalizeDashboardConfig(comp_.dashboard_panel);

    core::json targets = core::json::array();
    auto addTarget = [&](const std::string& id, const std::string& label, float minimum,
                         float maximum, float value) {
        targets.push_back(core::json{{"id", id},
                                     {"label", label},
                                     {"min", minimum},
                                     {"max", maximum},
                                     {"value", value}});
    };
    auto effectParamInfo = [](const core::Effect& effect, const std::string& key,
                              std::string& label, float& minimum, float& maximum) {
        label = key;
        minimum = 0.0f;
        maximum = 1.0f;
        if (key == "__mix__") {
            label = QStringLiteral("Mix").toStdString();
            return;
        }
        if (const core::EffectSpec* spec = core::findEffectSpec(effect.kind)) {
            for (const core::EffectParamSpec& param : spec->params) {
                if (param.key == key) {
                    label = param.label;
                    minimum = param.minimum;
                    maximum = param.maximum;
                    return;
                }
            }
        }
    };
    auto addEffectTargets = [&](const std::string& base, const std::string& ownerLabel,
                                const core::Effect& effect) {
        for (const auto& [key, param] : effect.params) {
            std::string paramLabel;
            float minimum = 0.0f;
            float maximum = 1.0f;
            effectParamInfo(effect, key, paramLabel, minimum, maximum);
            addTarget(base + "." + key, ownerLabel + QStringLiteral(" Â· ").toStdString() + paramLabel,
                      minimum, maximum, param.value);
        }
        addTarget(base + ".__mix__", ownerLabel + QStringLiteral(" Â· Mix").toStdString(), 0.0f,
                  1.0f, effect.mix.value);
    };

    addTarget("comp.master", "Composition Master", 0.0f, 1.0f, comp_.master);
    addTarget("comp.crossfader", "Crossfader", 0.0f, 1.0f, comp_.crossfader.position);
    for (int d = 0; d < 8; ++d)
        addTarget("comp.dashboard." + std::to_string(d),
                  "Dashboard Macro " + std::to_string(d + 1), 0.0f, 1.0f,
                  comp_.dashboard[static_cast<size_t>(d)]);
    for (size_t i = 0; i < comp_.effects.size(); ++i)
        addEffectTargets("comp.fx." + std::to_string(i),
                         "Composition FX " + std::to_string(i + 1), comp_.effects[i]);

    // Composition Audio FX: expose every normalized parameter of hosted VST Audio FX.
    for (size_t i = 0; i < comp_.audio_effects.size(); ++i) {
        const core::LayerAudioFxSpec& fx = comp_.audio_effects[i];
        if (fx.plugin_path.empty()) continue;
        auto plugin = render::AudioEngine::instance().acquireUiVstPlugin(
            "comp_fx_" + std::to_string(i), fx.plugin_path, fx.state_b64);
        if (!plugin || !plugin->valid()) continue;
        std::string fxLabel = "Composition Audio FX " + std::to_string(i + 1);
        if (!fx.plugin_name.empty()) fxLabel += " (" + fx.plugin_name + ")";
        for (const VstParamInfo& param : plugin->parameters()) {
            const std::string paramName =
                param.name.empty() ? "Param " + std::to_string(param.id) : param.name;
            addTarget(core::dashboardVstAudioFxParamTarget(static_cast<int>(i), param.id),
                      fxLabel + " Â· " + paramName, 0.0f, 1.0f,
                      std::clamp(param.value, 0.0f, 1.0f));
        }
    }

    core::json layersJson = core::json::array();
    core::json columnsJson = core::json::array();
    for (size_t c = 0; c < comp_.columns.size(); ++c)
        columnsJson.push_back(core::json{{"index", c},
                                         {"name", comp_.columns[c].name.empty()
                                                      ? "Column " + std::to_string(c + 1)
                                                      : comp_.columns[c].name}});
    for (size_t l = 0; l < comp_.layers.size(); ++l) {
        const core::Layer& layer = comp_.layers[l];
        const std::string layerPrefix = "L" + std::to_string(l + 1);
        const std::string layerLabel =
            (layer.name.empty() ? "Layer " + std::to_string(l + 1) : layer.name);
        addTarget("layer." + std::to_string(l) + ".opacity", layerLabel + " Â· Opacity", 0.0f,
                  1.0f, layer.opacity);
        addTarget("layer." + std::to_string(l) + ".master", layerLabel + " Â· Master", 0.0f, 1.0f,
                  layer.master);
        addTarget("layer." + std::to_string(l) + ".volume", layerLabel + " Â· Volume", 0.0f, 1.0f,
                  layer.volume);
        addTarget("layer." + std::to_string(l) + ".pan", layerLabel + " Â· Pan", -1.0f, 1.0f,
                  layer.pan);
        addEffectTargets("layer." + std::to_string(l) + ".transform",
                         layerLabel + " Transform", layer.transform);
        addEffectTargets("layer." + std::to_string(l) + ".look", layerLabel + " Look",
                         layer.look);
        for (size_t e = 0; e < layer.effects.size(); ++e)
            addEffectTargets("layer." + std::to_string(l) + ".fx." + std::to_string(e),
                             layerLabel + " FX " + std::to_string(e + 1), layer.effects[e]);

        core::json columns = core::json::array();
        const size_t columnCount = std::max(comp_.columns.size(), layer.clips.size());
        for (size_t c = 0; c < columnCount; ++c) {
            const bool present = c < layer.clips.size() && layer.clips[c].has_value();
            std::string columnName = "Column " + std::to_string(c + 1);
            if (c < comp_.columns.size() && !comp_.columns[c].name.empty())
                columnName = comp_.columns[c].name;
            core::json column{{"index", c},
                              {"name", columnName},
                              {"present", present},
                              {"clip_id", present ? layer.clips[c]->id : 0},
                              {"clip_name", present ? layer.clips[c]->name : std::string()},
                              {"color", present ? layer.clips[c]->color : 0}};
            if (present) {
                const core::Clip& clip = *layer.clips[c];
                const std::string clipLabel = "L" + std::to_string(l + 1) + " C" +
                                              std::to_string(c + 1) + " Â· " +
                                              (clip.name.empty() ? "Clip" : clip.name);
                const std::string base = "clip." + std::to_string(l) + "." +
                                         std::to_string(c);
                addTarget(base + ".opacity", clipLabel + " Â· Opacity", 0.0f, 1.0f, clip.opacity);
                addTarget(base + ".pos_x", clipLabel + " Â· Position X", -100.0f, 100.0f,
                          clip.pos_x);
                addTarget(base + ".pos_y", clipLabel + " Â· Position Y", -100.0f, 100.0f,
                          clip.pos_y);
                addTarget(base + ".scale_x", clipLabel + " Â· Scale X", 0.0f, 400.0f,
                          clip.scale_x);
                addTarget(base + ".scale_y", clipLabel + " Â· Scale Y", 0.0f, 400.0f,
                          clip.scale_y);
                addTarget(base + ".rotation_z", clipLabel + " Â· Rotation Z", -180.0f, 180.0f,
                          clip.rotation_z);
                addTarget(base + ".volume_db", clipLabel + " Â· Volume dB", -60.0f, 6.0f,
                          clip.volume_db);
                addTarget(base + ".pan", clipLabel + " Â· Pan", -1.0f, 1.0f, clip.pan);
                addTarget(base + ".speed", clipLabel + " Â· Speed", 0.01f, 2.0f, clip.speed);
                addTarget(base + ".pitch", clipLabel + " Â· Pitch", 0.25f, 4.0f, clip.pitch);
                addEffectTargets(base + ".transform", clipLabel + " Transform",
                                 clip.transform);
                for (size_t e = 0; e < clip.effects.size(); ++e)
                    addEffectTargets(base + ".fx." + std::to_string(e),
                                     clipLabel + " FX " + std::to_string(e + 1),
                                     clip.effects[e]);
            }
            columns.push_back(std::move(column));
        }
        layersJson.push_back(core::json{{"index", l},
                                        {"name", layer.name.empty()
                                                     ? "Layer " + std::to_string(l + 1)
                                                     : layer.name},
                                        {"columns", std::move(columns)}});
    }

    core::json values = core::json::object();
    if (const core::DashboardLayout* layout = comp_.dashboard_panel.activeLayout()) {
        for (const core::DashboardControl& control : layout->controls) {
            const int cellCount = std::clamp(control.rows * control.cols, 1, 64);
            for (int cellIndex = 0; cellIndex < cellCount; ++cellIndex) {
                const uint64_t key = core::dashboardCellKey(control.id, cellIndex);
                auto it = dashboardValues_.find(key);
                const float fallback =
                    cellIndex < static_cast<int>(control.cells.size())
                        ? control.cells[static_cast<size_t>(cellIndex)].value
                        : control.value;
                values[std::to_string(key)] =
                    it != dashboardValues_.end() ? it->second : fallback;
            }
        }
    }
    return core::json{{"protocol", 3},
                      {"dashboard", dashboardConfigToJson(comp_.dashboard_panel)},
                      {"catalog",
                       core::json{{"width", comp_.width},
                                  {"height", comp_.height},
                                  {"columns", std::move(columnsJson)},
                                  {"layers", std::move(layersJson)},
                                  {"targets", std::move(targets)}}},
                      {"midi", core::json{{"devices", devices},
                                          {"learning", dashboardLearnActive_},
                                          {"learn_control", dashboardLearnControl_},
                                          {"learn_cell", dashboardLearnCell_}}},
                      {"live", core::json{{"values", std::move(values)}}}};
}

bool MainWindow::applyDashboardEditorConfig(const core::json& configValue, std::string* error) {
    if (error) error->clear();
    if (!configValue.is_object()) {
        if (error) *error = "dashboard config must be a JSON object";
        return false;
    }
    core::json source = configValue;
    if (!source.contains("layouts") && source.contains("dashboard") &&
        source["dashboard"].is_object())
        source = source["dashboard"];
    core::DashboardConfig next = core::dashboardConfigFromJson(source);
    normalizeDashboardConfig(next);
    if (next.layouts.empty() || next.layouts.size() > 64) {
        if (error) *error = "dashboard must contain 1..64 layouts";
        return false;
    }
    size_t controlCount = 0;
    for (const core::DashboardLayout& layout : next.layouts) {
        controlCount += layout.controls.size();
        if (layout.controls.size() > 512) {
            if (error) *error = "too many controls in one layout (max 512)";
            return false;
        }
    }
    if (controlCount > 4096) {
        if (error) *error = "too many dashboard controls (max 4096)";
        return false;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.dashboard_panel = std::move(next);
    }
    dashboardLearnActive_ = false;
    dashboardLearnControl_ = 0;
    dashboardMidiButtonState_.clear();
    syncDashboardPanel();
    if (dashboardPanel_)
        dashboardPanel_->setMidiStatus(QStringLiteral("Layout updated from editor"));
    return true;
}

void MainWindow::syncLayerToTransport(int layer) {
    uint64_t clipId = 0;
    double inSec = 0.0;
    double midiLoopLen = 4.0;
    bool hasMidi = false;
    bool isNodes = false;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size()) ||
            layer >= static_cast<int>(mix_.layers.size())) {
            return;
        }
        auto& rt = mix_.layers[static_cast<size_t>(layer)];
        const core::Clip* slot = render::activeClipFor(comp_, rt, static_cast<size_t>(layer));
        if (!slot) {
            setStatusNotice(QStringLiteral("Layer %1 has no active clip to sync").arg(layer + 1), 2.0);
            return;
        }
        clipId = slot->id;
        inSec = core::clipPlayStartSeconds(*slot, slot->media_secs.value_or(0.0));
        midiLoopLen = std::max(0.25, static_cast<double>(slot->midi_clip.length_beats));
        hasMidi = !slot->midi_clip.notes.empty() || core::isPureMidiClipSource(slot->source);
        isNodes = (slot->source.value("id", std::string()) == "rona_nodes");
        rt.active_since = time_;
    }

    const double alignedBeat = std::fmod(std::max(0.0, clock_.beat()), midiLoopLen);
    render::AudioEngine::instance().seekLayerClipBeat(static_cast<size_t>(layer), alignedBeat);
    if (clipId != 0 && !hasMidi) {
        seekClipMedia(clipId, inSec);
    }
#if defined(RONA_HAVE_OBS)
    if (clipId != 0 && isNodes) {
        if (void* raw = render::acquireSource(clipId, false)) {
            obs_source_media_restart(static_cast<obs_source_t*>(raw));
            obs_source_release(static_cast<obs_source_t*>(raw));
        }
    }
#else
    (void)isNodes;
#endif
    setStatusNotice(QStringLiteral("Synced Layer %1 to master transport").arg(layer + 1), 2.0);
}

void MainWindow::showLayerAutopilotMenu(int layer, const QPoint& globalPos) {
    core::Autopilot dominant = core::Autopilot::Off;
    int clipCount = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        for (const auto& slot : comp_.layers[static_cast<size_t>(layer)].clips) {
            if (!slot) continue;
            if (clipCount == 0) dominant = slot->autopilot;
            ++clipCount;
        }
    }

    QMenu menu(this);
    struct Choice {
        const char* label;
        core::Autopilot mode;
    };
    static constexpr Choice kChoices[] = {
        {"Layer Autopilot: Off", core::Autopilot::Off},
        {"Play Next Clip", core::Autopilot::Next},
        {"Play Previous Clip", core::Autopilot::Previous},
        {"Play Random Clip", core::Autopilot::Random},
    };
    for (const Choice& ch : kChoices) {
        QAction* act = menu.addAction(QLatin1String(ch.label));
        act->setCheckable(true);
        act->setChecked(clipCount > 0 && dominant == ch.mode);
        connect(act, &QAction::triggered, this, [this, layer, mode = ch.mode, label = ch.label] {
            int updated = 0;
            {
                std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
                if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
                for (auto& slot : comp_.layers[static_cast<size_t>(layer)].clips) {
                    if (!slot) continue;
                    slot->autopilot = mode;
                    ++updated;
                }
            }
            commitUndo(true);
            rebuildInspector();
            setStatusNotice(QStringLiteral("Layer %1: %2 (%3 clips)")
                                .arg(layer + 1)
                                .arg(QLatin1String(label))
                                .arg(updated),
                            2.5);
        });
    }
    menu.exec(globalPos);
}

} // namespace rona::ui
