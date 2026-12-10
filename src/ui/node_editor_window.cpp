#include "core/midi_file.h"
#include "platform/midi_output.h"
#include "ui/node_editor_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

#include <QColorDialog>
#include <QBrush>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <optional>

namespace rona::ui {
namespace {

constexpr int kCanvasWidth = 1500;
constexpr int kCanvasHeight = 950;
constexpr int kNodeWidth = 184;
constexpr int kNodeHeader = 30;
constexpr int kNodeFooter = 16;
constexpr int kPortRow = 19;
constexpr int kNodeMinWidth = 160;
constexpr int kNodeMinHeight = 70;

int defaultNodeWidth(const std::string& type) {
    return (type == "midi_clip" || type == "audio_loop") ? 460 : kNodeWidth;
}

int defaultNodeHeight(const std::string& type) {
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
        case core::NodePortType::Float:
        default: return QStringLiteral("float");
    }
}

QColor portColor(core::NodePortType type) {
    switch (type) {
        case core::NodePortType::Texture: return QColor("#80FFD2");
        case core::NodePortType::Audio: return QColor("#FF9F0A");
        case core::NodePortType::Midi: return QColor("#B18CFF");
        case core::NodePortType::Float:
        default: return QColor("#B8B8C0");
    }
}

QString nodeTitle(const core::NodeTypeSpec& spec) { return QString::fromStdString(spec.label); }

/// Node family accent, TouchDesigner-style: the border/header colour tells the operator
/// family apart before reading the label.
QColor nodeAccent(const std::string& type) {
    if (type == "midi_clip" || type == "midi_out" || type == "midi_clock_out")
        return QColor("#B18CFF");
    if (type == "audio_output") return QColor("#80FFD2");
    if (type == "envelope" || type == "lfo") return QColor("#6EC6FF");
    if (type == "audio_loop") return QColor("#FF7A90");
    return QColor("#FFB454");
}

QString nodeFamily(const std::string& type) {
    if (type == "midi_clip" || type == "midi_out" || type == "midi_clock_out")
        return QStringLiteral("MIDI");
    if (type == "audio_output") return QStringLiteral("OUT");
    if (type == "envelope" || type == "lfo") return QStringLiteral("CTRL");
    if (type == "audio_loop") return QStringLiteral("LOOP");
    return QStringLiteral("AUDIO");
}

QString readableOn(const QString& color) {
    const QColor parsed(color);
    if (!parsed.isValid()) return QStringLiteral("#D8D8D8");
    const double luminance = (0.299 * parsed.red() + 0.587 * parsed.green() +
                              0.114 * parsed.blue()) /
                             255.0;
    return luminance > 0.55 ? QStringLiteral("#101012") : QStringLiteral("#F5F5F5");
}

} // namespace

class NodeCanvas : public QWidget {
public:
    NodeCanvas(const core::NodeGraph& graph, QWidget* parent = nullptr)
        : QWidget(parent), graph_(graph) {
        setMinimumSize(kCanvasWidth, kCanvasHeight);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

    core::NodeGraph& graph() { return graph_; }
    const core::NodeGraph& graph() const { return graph_; }
    uint32_t selectedId() const { return selected_; }
    void setOnChanged(std::function<void()> callback) { onChanged_ = std::move(callback); }
    void setOnSelection(std::function<void()> callback) {
        onSelection_ = std::move(callback);
    }
    void selectNode(uint32_t id) {
        selected_ = id;
        if (onSelection_) onSelection_();
        update();
    }
    void setGraph(const core::NodeGraph& graph) {
        graph_ = graph;
        selected_ = 0;
        if (onSelection_) onSelection_();
        update();
    }
    void deleteSelected() {
        if (selected_ == 0) return;
        const uint32_t id = selected_;
        graph_.nodes.erase(std::remove_if(graph_.nodes.begin(), graph_.nodes.end(),
                                          [id](const core::NodeGraphNode& n) { return n.id == id; }),
                           graph_.nodes.end());
        graph_.cables.erase(
            std::remove_if(graph_.cables.begin(), graph_.cables.end(),
                           [id](const core::NodeGraphCable& c) {
                               return c.from == id || c.to == id;
                           }),
            graph_.cables.end());
        selected_ = 0;
        selectedCable_ = -1;
        if (onSelection_) onSelection_();
        changed();
    }
    void notify() { changed(); }
    void refresh() { update(); }

protected:
    void paintEvent(QPaintEvent*) override { paint(); }

    void mousePressEvent(QMouseEvent* event) override {
        const QPoint pos = event->pos();
        if (event->button() == Qt::RightButton) {
            const int nodeIndex = hitNode(pos);
            if (nodeIndex >= 0 &&
                graph_.nodes[static_cast<size_t>(nodeIndex)].type == "midi_clip") {
                const QRect grid =
                    midiGridRect(nodeRect(static_cast<size_t>(nodeIndex)));
                if (grid.contains(pos)) {
                    const int note =
                        hitMidiNote(graph_.nodes[static_cast<size_t>(nodeIndex)], grid, pos);
                    if (note >= 0) {
                        std::vector<MidiNote> notes =
                            midiNotes(graph_.nodes[static_cast<size_t>(nodeIndex)]);
                        notes.erase(notes.begin() + note);
                        writeMidiNotes(graph_.nodes[static_cast<size_t>(nodeIndex)], notes);
                        selectedNoteNode_ = 0;
                        selectedNote_ = -1;
                        changed();
                        return;
                    }
                }
            }
            showContextMenu(pos, event->globalPosition().toPoint());
            return;
        }
        if (event->button() != Qt::LeftButton) return;

        // Header flags: B = bypass, V = view, L = lock.
        const int flagsNode = hitNode(pos);
        if (flagsNode >= 0) {
            const QRect rect = nodeRect(static_cast<size_t>(flagsNode));
            const char* keys[] = {"bypass", "view", "lock"};
            for (int f = 0; f < 3; ++f) {
                if (!flagRect(rect, f).contains(pos)) continue;
                core::NodeGraphNode& node = graph_.nodes[static_cast<size_t>(flagsNode)];
                if (!node.data.is_object()) node.data = core::json::object();
                node.data[keys[f]] = !node.data.value(keys[f], false);
                changed();
                return;
            }
        }

        const PortHit port = hitPort(pos);
        if (port.valid && port.output) {
            cableDrag_ = true;
            cableFromNode_ = graph_.nodes[port.nodeIndex].id;
            cableFromPort_ = port.port;
            cableTo_ = pos;
            update();
            return;
        }

        if (hoverCable_ < 0) hoverCable_ = cableAt(pos);
        if (hoverCable_ >= 0) {
            selectedCable_ = hoverCable_;
            selected_ = 0;
            selectedNoteNode_ = 0;
            selectedNote_ = -1;
            if (onSelection_) onSelection_();
            update();
            return;
        }

        // Bottom-right grip: resize the node card.
        for (size_t i = graph_.nodes.size(); i-- > 0;) {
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
            if (selected_ != id) {
                selected_ = id;
                selectedNoteNode_ = 0;
                selectedNote_ = -1;
                if (onSelection_) onSelection_();
            }
            core::NodeGraphNode& node = graph_.nodes[nodeIndex];
            if (node.type == "midi_clip") {
                const QRect grid = midiGridRect(nodeRect(nodeIndex));
                if (grid.contains(pos)) {
                    const int steps = midiSteps(node);
                    const auto [low, high] = midiPitchRange(node);
                    const int pitches = high - low + 1;
                    const double stepWidth =
                        static_cast<double>(grid.width()) / steps;
                    const double rowHeight =
                        static_cast<double>(grid.height()) / pitches;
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
            draggingNode_ = nodeIndex;
            dragOffset_ = pos - QPoint(static_cast<int>(node.x),
                                       static_cast<int>(node.y));
            update();
            return;
        }

        selected_ = 0;
        selectedCable_ = -1;
        selectedNoteNode_ = 0;
        selectedNote_ = -1;
        if (onSelection_) onSelection_();
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (cableDrag_) {
            cableTo_ = event->pos();
            update();
            return;
        }
        if (resizingNode_ >= 0 && resizingNode_ < static_cast<int>(graph_.nodes.size())) {
            core::NodeGraphNode& node = graph_.nodes[resizingNode_];
            const QPoint delta = event->pos() - resizeStart_;
            node.width = std::clamp(static_cast<float>(resizeStartW_ + delta.x()),
                                    static_cast<float>(kNodeMinWidth),
                                    static_cast<float>(kCanvasWidth - node.x));
            node.height = std::clamp(static_cast<float>(resizeStartH_ + delta.y()),
                                     static_cast<float>(kNodeMinHeight),
                                     static_cast<float>(kCanvasHeight - node.y));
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
            int step = static_cast<int>((event->pos().x() - grid.left()) / stepWidth) -
                       midiDragStepOffset_;
            int row = static_cast<int>((event->pos().y() - grid.top()) / rowHeight) +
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
        if (draggingNode_ >= 0 && draggingNode_ < static_cast<int>(graph_.nodes.size())) {
            core::NodeGraphNode& node = graph_.nodes[draggingNode_];
            if (node.data.is_object() && node.data.value("lock", false)) return;
            const int w = nodeRect(draggingNode_).width();
            node.x = std::clamp(event->pos().x() - dragOffset_.x(), 0,
                                kCanvasWidth - w);
            node.y = std::clamp(event->pos().y() - dragOffset_.y(), 0,
                                kCanvasHeight - 60);
            update();
            return;
        }

        const int hover = hitNode(event->pos());
        if (hover != hoverNode_) {
            hoverNode_ = hover;
            update();
        }
        const int cable = hover < 0 ? cableAt(event->pos()) : -1;
        if (cable != hoverCable_) {
            hoverCable_ = cable;
            update();
        }
        if (hitPort(event->pos()).valid) {
            setCursor(Qt::CrossCursor);
        } else if (cable >= 0) {
            setCursor(Qt::PointingHandCursor);
        } else {
            setCursor(Qt::ArrowCursor);
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        if (cableDrag_) {
            const PortHit target = hitPort(event->pos());
            if (target.valid && !target.output) connectPorts(target);
            cableDrag_ = false;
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
            draggingNode_ = -1;
            changed();
        }
    }

    void keyPressEvent(QKeyEvent* event) override {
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
                                       {"velocity", note.velocity}});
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

    QRect nodeRect(size_t index) const {
        const core::NodeGraphNode& node = graph_.nodes[index];
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        const size_t rows = spec ? std::max(spec->inputs.size(), spec->outputs.size()) : 1;
        const int defaultHeight = defaultNodeHeight(node.type);
        const int computedHeight =
            kNodeHeader + 7 + static_cast<int>(rows) * kPortRow + kNodeFooter;
        const int width = node.width > 0.0f ? static_cast<int>(node.width)
                                            : defaultNodeWidth(node.type);
        const int height = node.height > 0.0f
                               ? static_cast<int>(node.height)
                               : std::max(computedHeight, defaultHeight);
        return QRect(static_cast<int>(node.x), static_cast<int>(node.y), width, height);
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

    bool portConnected(uint32_t nodeId, const std::string& port, bool output) const {
        for (const core::NodeGraphCable& cable : graph_.cables) {
            if (output) {
                if (cable.from == nodeId && cable.from_port == port) return true;
            } else if (cable.to == nodeId && cable.to_port == port) {
                return true;
            }
        }
        return false;
    }

    bool cableGeometry(const core::NodeGraphCable& cable, QPoint* from, QPoint* to,
                       QPainterPath* path, core::NodePortType* type) const {
        const auto fromIndex = nodeIndexFor(cable.from);
        const auto toIndex = nodeIndexFor(cable.to);
        if (!fromIndex || !toIndex) return false;
        const core::NodeTypeSpec* fromSpec =
            core::findNodeType(graph_.nodes[*fromIndex].type);
        const core::NodeTypeSpec* toSpec =
            core::findNodeType(graph_.nodes[*toIndex].type);
        if (!fromSpec || !toSpec) return false;
        int fromRow = 0;
        int toRow = 0;
        core::NodePortType foundType = core::NodePortType::Float;
        for (size_t i = 0; i < fromSpec->outputs.size(); ++i) {
            if (fromSpec->outputs[i].name == cable.from_port) {
                fromRow = static_cast<int>(i);
                foundType = fromSpec->outputs[i].type;
            }
        }
        for (size_t i = 0; i < toSpec->inputs.size(); ++i) {
            if (toSpec->inputs[i].name == cable.to_port) toRow = static_cast<int>(i);
        }
        const QRect fromRect = nodeRect(*fromIndex);
        const QRect toRect = nodeRect(*toIndex);
        *from = QPoint(fromRect.right(), fromRect.top() + kNodeHeader + 12 +
                                            fromRow * kPortRow);
        *to = QPoint(toRect.left(), toRect.top() + kNodeHeader + 12 + toRow * kPortRow);
        path->moveTo(*from);
        const int bend = std::max(40, std::abs(to->x() - from->x()) / 2);
        path->cubicTo(*from + QPoint(bend, 0), *to - QPoint(bend, 0), *to);
        *type = foundType;
        return true;
    }

    int cableAt(const QPoint& pos) const {
        for (size_t i = 0; i < graph_.cables.size(); ++i) {
            QPoint from;
            QPoint to;
            QPainterPath path;
            core::NodePortType type = core::NodePortType::Float;
            if (!cableGeometry(graph_.cables[i], &from, &to, &path, &type)) continue;
            QPainterPathStroker stroker;
            stroker.setWidth(9.0);
            if (stroker.createStroke(path).contains(pos)) return static_cast<int>(i);
        }
        return -1;
    }

    int hitNode(const QPoint& pos) const {
        for (size_t i = graph_.nodes.size(); i-- > 0;) {
            if (nodeRect(i).contains(pos)) return static_cast<int>(i);
        }
        return -1;
    }

    PortHit hitPort(const QPoint& pos) const {
        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            const core::NodeGraphNode& node = graph_.nodes[i];
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec) continue;
            const QRect rect = nodeRect(i);
            for (size_t p = 0; p < spec->inputs.size(); ++p) {
                const QPoint center(rect.left(), rect.top() + kNodeHeader + 12 +
                                                    static_cast<int>(p) * kPortRow);
                if ((pos - center).manhattanLength() <= 10)
                    return PortHit{true, false, i, spec->inputs[p].name,
                                   spec->inputs[p].type};
            }
            for (size_t p = 0; p < spec->outputs.size(); ++p) {
                const QPoint center(rect.right(), rect.top() + kNodeHeader + 12 +
                                                     static_cast<int>(p) * kPortRow);
                if ((pos - center).manhattanLength() <= 10)
                    return PortHit{true, true, i, spec->outputs[p].name,
                                   spec->outputs[p].type};
            }
        }
        return PortHit{};
    }

    void connectPorts(const PortHit& target) {
        if (target.nodeIndex == cableFromNode_) return;
        const PortHit from = [&] {
            for (size_t i = 0; i < graph_.nodes.size(); ++i) {
                if (graph_.nodes[i].id != cableFromNode_) continue;
                const core::NodeTypeSpec* spec = core::findNodeType(graph_.nodes[i].type);
                if (!spec) return PortHit{};
                for (const core::NodePortSpec& port : spec->outputs)
                    if (port.name == cableFromPort_)
                        return PortHit{true, true, i, port.name, port.type};
            }
            return PortHit{};
        }();
        if (!from.valid || from.type != target.type) return;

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
            return;
        }
        changed();
    }

    void showContextMenu(const QPoint& pos, const QPoint& global) {
        const int nodeIndex = hitNode(pos);
        if (nodeIndex >= 0) {
            const uint32_t id = graph_.nodes[nodeIndex].id;
            if (selected_ != id) {
                selected_ = id;
                if (onSelection_) onSelection_();
            }
        }
        QMenu menu(this);
        QMenu* add = menu.addMenu(QStringLiteral("Add node"));
        for (const core::NodeTypeSpec& spec : core::nodeTypeSpecs()) {
            QAction* action = add->addAction(QString::fromStdString(spec.label));
            const QString type = QString::fromStdString(spec.type);
            connect(action, &QAction::triggered, this, [this, type, pos] {
                const core::NodeTypeSpec* spec = core::findNodeType(type.toStdString());
                if (!spec) return;
                core::NodeGraphNode node;
                node.id = graph_.nextNodeId();
                node.type = type.toStdString();
                node.width = static_cast<float>(defaultNodeWidth(node.type));
                node.height = static_cast<float>(defaultNodeHeight(node.type));
                node.x = std::clamp(pos.x(), 0,
                                    kCanvasWidth - static_cast<int>(node.width));
                node.y = std::clamp(pos.y(), 0, kCanvasHeight - 60);
                node.params = core::defaultParams(*spec);
                if (node.type == "midi_clip")
                    node.data = core::json{{"notes", core::json::array()}};
                else if (node.type == "audio_loop")
                    node.data = core::json{{"path", ""},
                                           {"loop_start", 0.0},
                                           {"loop_end", 1.0}};
                else if (node.type == "midi_out" || node.type == "midi_clock_out")
                    node.data = core::json{{"device", ""}};
                graph_.nodes.push_back(std::move(node));
                selected_ = graph_.nodes.back().id;
                if (onSelection_) onSelection_();
                changed();
            });
        }
        if (selected_ != 0) {
            menu.addSeparator();
            QAction* remove = menu.addAction(QStringLiteral("Delete node"));
            connect(remove, &QAction::triggered, this, [this] { deleteSelected(); });
        }
        menu.exec(global);
    }

    void changed() {
        update();
        if (onChanged_) onChanged_();
    }

    void paintMidiEditor(QPainter& painter, const core::NodeGraphNode& node,
                         const QRect& rect) {
        const QRect grid = midiGridRect(rect);
        if (grid.width() <= 8 || grid.height() <= 8) return;

        painter.fillRect(grid, QColor("#101214"));
        painter.setPen(QPen(QColor("#24282B"), 1.0));
        const int steps = midiSteps(node);
        const auto [low, high] = midiPitchRange(node);
        const int pitches = high - low + 1;
        const double stepWidth = static_cast<double>(grid.width()) / steps;
        const double rowHeight = static_cast<double>(grid.height()) / pitches;
        for (int s = 0; s <= steps; ++s) {
            const int x = static_cast<int>(grid.left() + s * stepWidth);
            painter.setPen(QPen(s % 4 == 0 ? QColor("#343A3E") : QColor("#202427"), 1.0));
            painter.drawLine(x, grid.top(), x, grid.bottom());
        }
        for (int p = 0; p <= pitches; ++p) {
            const int y = static_cast<int>(grid.top() + p * rowHeight);
            const int pitch = high - p;
            painter.setPen(QPen(pitch % 12 == 0 ? QColor("#343A3E") : QColor("#202427"),
                                1.0));
            painter.drawLine(grid.left(), y, grid.right(), y);
        }

        const std::vector<MidiNote> notes = midiNotes(node);
        for (size_t i = 0; i < notes.size(); ++i) {
            const QRect noteRect = midiNoteRect(node, grid, notes[i]);
            if (!noteRect.intersects(grid)) continue;
            const bool selected = node.id == selectedNoteNode_ &&
                                  static_cast<int>(i) == selectedNote_;
            painter.setPen(QPen(selected ? QColor("#E8FFF8") : QColor("#6D5AA8"), 1.0));
            painter.setBrush(selected ? QColor("#80FFD2") : QColor("#B18CFF"));
            painter.drawRoundedRect(noteRect.adjusted(1, 1, -1, -1), 2, 2);
        }
        if (notes.empty()) {
            painter.setPen(QColor("#5A5F63"));
            painter.drawText(grid, Qt::AlignCenter, QStringLiteral("Click to add notes"));
        }
    }

    void paint() {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), QColor("#0F1113"));

        for (int x = 0; x < width(); x += 24) {
            const bool major = x % 120 == 0;
            painter.setPen(QPen(major ? QColor("#262A2E") : QColor("#191C1F"), 1.0));
            painter.drawLine(x, 0, x, height());
        }
        for (int y = 0; y < height(); y += 24) {
            const bool major = y % 120 == 0;
            painter.setPen(QPen(major ? QColor("#262A2E") : QColor("#191C1F"), 1.0));
            painter.drawLine(0, y, width(), y);
        }

        // Cables first, so nodes sit on top of the wires.
        for (size_t i = 0; i < graph_.cables.size(); ++i) {
            const core::NodeGraphCable& cable = graph_.cables[i];
            QPoint from;
            QPoint to;
            QPainterPath path;
            core::NodePortType type = core::NodePortType::Float;
            if (!cableGeometry(cable, &from, &to, &path, &type)) continue;
            const bool hovered = static_cast<int>(i) == hoverCable_;
            const bool selected = static_cast<int>(i) == selectedCable_;
            const QColor base = portColor(type);

            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor("#090A0B"), selected ? 6.0 : hovered ? 5.0 : 4.0));
            painter.drawPath(path);

            if (hovered || selected) {
                QColor glow = selected ? QColor("#FFFFFF") : base;
                glow.setAlpha(selected ? 90 : 65);
                painter.setPen(QPen(glow, selected ? 10.0 : 8.0));
                painter.drawPath(path);
            }

            QColor line = selected ? QColor("#FFFFFF") : base;
            if (hovered && !selected) line = line.lighter(135);
            QPen pen(line, selected ? 3.0 : type == core::NodePortType::Float ? 1.6 : 2.4);
            if (type == core::NodePortType::Float) pen.setStyle(Qt::DashLine);
            painter.setPen(pen);
            painter.drawPath(path);

            painter.setPen(Qt::NoPen);
            painter.setBrush(line);
            painter.drawEllipse(from, 3, 3);
            painter.drawEllipse(to, 3, 3);
        }

        if (cableDrag_) {
            const auto fromIndex = nodeIndexFor(cableFromNode_);
            if (fromIndex) {
                const core::NodeTypeSpec* spec =
                    core::findNodeType(graph_.nodes[*fromIndex].type);
                int row = 0;
                core::NodePortType type = core::NodePortType::Float;
                if (spec)
                    for (size_t i = 0; i < spec->outputs.size(); ++i)
                        if (spec->outputs[i].name == cableFromPort_) {
                            row = static_cast<int>(i);
                            type = spec->outputs[i].type;
                        }
                const QRect rect = nodeRect(*fromIndex);
                const QPoint a(rect.right(), rect.top() + kNodeHeader + 12 +
                                                    row * kPortRow);
                QPainterPath path(a);
                const int bend = std::max(40, std::abs(cableTo_.x() - a.x()) / 2);
                path.cubicTo(a + QPoint(bend, 0), cableTo_ - QPoint(bend, 0), cableTo_);
                painter.setPen(QPen(portColor(type), 2.0, Qt::DashLine));
                painter.drawPath(path);
                painter.setPen(Qt::NoPen);
                painter.setBrush(portColor(type));
                painter.drawEllipse(a, 4, 4);
            }
        }

        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            const core::NodeGraphNode& node = graph_.nodes[i];
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec) continue;
            const QRect rect = nodeRect(i);
            const bool selected = node.id == selected_;
            const bool hovered = static_cast<int>(i) == hoverNode_;
            const bool bypass = node.data.is_object() && node.data.value("bypass", false);
            const bool view = node.data.is_object() && node.data.value("view", false);
            const bool locked = node.data.is_object() && node.data.value("lock", false);
            const QColor accent = nodeAccent(node.type);

            painter.save();
            if (bypass) painter.setOpacity(0.5);

            if (selected) {
                QColor glow = accent;
                glow.setAlpha(55);
                painter.setPen(Qt::NoPen);
                painter.setBrush(glow);
                painter.drawRoundedRect(rect.adjusted(-3, -3, 3, 3), 8, 8);
            }

            painter.setPen(QPen(selected ? accent
                                        : hovered ? accent.darker(115)
                                                  : QColor("#2B2F34"),
                                selected ? 2.0 : 1.2));
            painter.setBrush(QColor("#17191C"));
            painter.drawRoundedRect(rect, 6, 6);

            // Header tint, clipped to the rounded frame.
            QPainterPath clip;
            clip.addRoundedRect(rect, 6, 6);
            painter.save();
            painter.setClipPath(clip);
            QColor headerTint = accent;
            headerTint.setAlpha(bypass ? 18 : 40);
            painter.fillRect(QRect(rect.left(), rect.top(), rect.width(), kNodeHeader),
                             headerTint);
            painter.fillRect(QRect(rect.left(), rect.top(), 3, rect.height()),
                             QColor(accent.red(), accent.green(), accent.blue(),
                                    bypass ? 90 : 200));
            QColor footerFill("#111315");
            painter.fillRect(QRect(rect.left(), rect.bottom() - kNodeFooter + 1,
                                   rect.width(), kNodeFooter - 1),
                             footerFill);
            painter.restore();

            painter.setPen(QPen(QColor("#24272B"), 1.0));
            painter.drawLine(rect.left() + 3, rect.bottom() - kNodeFooter,
                             rect.right(), rect.bottom() - kNodeFooter);

            QFont font = painter.font();
            font.setPixelSize(11);
            font.setBold(true);
            painter.setFont(font);
            painter.setPen(bypass ? QColor("#8A8F96") : QColor("#E4E7EA"));
            const QString title = painter.fontMetrics().elidedText(
                nodeTitle(*spec), Qt::ElideRight, rect.width() - 66);
            painter.drawText(QRect(rect.left() + 11, rect.top(), rect.width() - 58,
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
                painter.setPen(QPen(active ? accent : QColor("#343A40"), 1.0));
                painter.setBrush(active ? QColor(accent.red(), accent.green(),
                                                 accent.blue(), 210)
                                        : QColor("#202429"));
                painter.drawRoundedRect(flag, 2, 2);
                painter.setPen(active ? QColor("#0C0E10") : QColor("#8A9097"));
                painter.drawText(flag, Qt::AlignCenter, QString::fromLatin1(flagLabels[f]));
            }

            if (node.type == "midi_clip") paintMidiEditor(painter, node, rect);

            const bool showLabels = selected || hovered;
            font.setBold(false);
            font.setPixelSize(9);
            painter.setFont(font);
            for (size_t p = 0; p < spec->inputs.size(); ++p) {
                const QPoint center(rect.left(), rect.top() + kNodeHeader + 12 +
                                                    static_cast<int>(p) * kPortRow);
                const bool connected = portConnected(node.id, spec->inputs[p].name, false);
                const QRect socket(center.x() - 4, center.y() - 4, 8, 8);
                painter.setPen(QPen(portColor(spec->inputs[p].type), 1.4));
                painter.setBrush(connected
                                     ? portColor(spec->inputs[p].type)
                                     : QColor("#101214"));
                painter.drawRoundedRect(socket, 2, 2);
                if (showLabels) {
                    painter.setPen(QColor("#A7ADB4"));
                    painter.drawText(QRect(rect.left() + 12, center.y() - 8,
                                           rect.width() - 32, 16),
                                     Qt::AlignVCenter | Qt::AlignLeft,
                                     QString::fromStdString(spec->inputs[p].name));
                }
            }
            for (size_t p = 0; p < spec->outputs.size(); ++p) {
                const QPoint center(rect.right(), rect.top() + kNodeHeader + 12 +
                                                     static_cast<int>(p) * kPortRow);
                const bool connected = portConnected(node.id, spec->outputs[p].name, true);
                const QRect socket(center.x() - 4, center.y() - 4, 8, 8);
                painter.setPen(QPen(portColor(spec->outputs[p].type), 1.4));
                painter.setBrush(connected
                                     ? portColor(spec->outputs[p].type)
                                     : QColor("#101214"));
                painter.drawRoundedRect(socket, 2, 2);
                if (showLabels) {
                    painter.setPen(QColor("#A7ADB4"));
                    painter.drawText(QRect(rect.left() + 30, center.y() - 8,
                                           rect.width() - 42, 16),
                                     Qt::AlignVCenter | Qt::AlignRight,
                                     QString::fromStdString(spec->outputs[p].name));
                }
            }

            font.setPixelSize(7);
            painter.setFont(font);
            painter.setPen(QColor("#6F757C"));
            painter.drawText(QRect(rect.left() + 8, rect.bottom() - kNodeFooter + 1,
                                   rect.width() / 2, kNodeFooter - 1),
                             Qt::AlignVCenter | Qt::AlignLeft,
                             QString::fromStdString(node.type));
            painter.drawText(QRect(rect.left() + rect.width() / 2,
                                   rect.bottom() - kNodeFooter + 1,
                                   rect.width() / 2 - 22, kNodeFooter - 1),
                             Qt::AlignVCenter | Qt::AlignRight,
                             QStringLiteral("%1 in ? %2 out")
                                 .arg(static_cast<int>(spec->inputs.size()))
                                 .arg(static_cast<int>(spec->outputs.size())));

            if (selected || hovered) {
                painter.setPen(QPen(QColor(selected ? "#80FFD2" : "#4A4F53"), 1.0));
                for (int k = 1; k <= 3; ++k) {
                    painter.drawLine(rect.right() - k * 3, rect.bottom() - 2,
                                     rect.right() - 2, rect.bottom() - k * 3);
                }
            }
            painter.restore();
        }
    }

    std::optional<size_t> nodeIndexFor(uint32_t id) const {
        for (size_t i = 0; i < graph_.nodes.size(); ++i)
            if (graph_.nodes[i].id == id) return i;
        return std::nullopt;
    }

    core::NodeGraph graph_;
    uint32_t selected_ = 0;
    int hoverNode_ = -1;
    int hoverCable_ = -1;
    int selectedCable_ = -1;
    bool cableDrag_ = false;
    uint32_t cableFromNode_ = 0;
    std::string cableFromPort_;
    QPoint cableTo_;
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
    std::function<void()> onSelection_;
};

NodeEditorWindow::NodeEditorWindow(const core::NodeGraph& graph, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Rona Nodes"));
    resize(1320, 820);
    setStyleSheet(QStringLiteral(
        "QDialog{background:#141516;}"
        "QWidget#nodeSide{background:#161718;}"
        "QScrollArea{background:#121314;border:none;}"
        "QComboBox,QDoubleSpinBox,QLineEdit{background:#1B1C1D;color:#D8D8D8;"
        "border:1px solid #343638;border-radius:3px;padding:2px;}"
        "QComboBox QAbstractItemView{background:#1B1C1D;color:#D8D8D8;"
        "selection-background-color:#2A4A47;}"
        "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
        "border-radius:3px;padding:3px 8px;}"
        "QPushButton:hover{background:#262829;}"
        "QScrollBar:vertical{background:#141516;width:9px;}"
        "QScrollBar::handle:vertical{background:#343638;border-radius:4px;}"
        "QScrollBar:horizontal{background:#141516;height:9px;}"
        "QScrollBar::handle:horizontal{background:#343638;border-radius:4px;}"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* bar = new QHBoxLayout();
    bar->setSpacing(6);
    typeCombo_ = new QComboBox(this);
    typeCombo_->setStyleSheet(QStringLiteral(
        "QComboBox{background:#1B1C1D;color:#D8D8D8;border:1px solid #343638;"
        "border-radius:3px;padding:2px 6px;}"
        "QComboBox QAbstractItemView{background:#1B1C1D;color:#D8D8D8;"
        "selection-background-color:#2A4A47;}"));
    for (const core::NodeTypeSpec& spec : core::nodeTypeSpecs())
        typeCombo_->addItem(QString::fromStdString(spec.label),
                            QString::fromStdString(spec.type));
    bar->addWidget(typeCombo_, 1);
    auto* addButton = new QPushButton(QStringLiteral("Add"), this);
    addButton->setStyleSheet(QStringLiteral(
        "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
        "border-radius:3px;padding:3px 8px;}"
        "QPushButton:hover{background:#262829;}"));
    connect(addButton, &QPushButton::clicked, this,
            [this] { addNode(typeCombo_->currentData().toString()); });
    bar->addWidget(addButton);
    auto* deleteButton = new QPushButton(QStringLiteral("Delete"), this);
    deleteButton->setStyleSheet(QStringLiteral(
        "QPushButton{background:#1F2122;color:#D8D8D8;border:1px solid #343638;"
        "border-radius:3px;padding:3px 8px;}"
        "QPushButton:hover{background:#262829;}"));
    connect(deleteButton, &QPushButton::clicked, this, [this] { deleteSelected(); });
    bar->addWidget(deleteButton);
    auto* hint = new QLabel(QStringLiteral("Drag from an output port to an input port"),
                            this);
    hint->setStyleSheet(QStringLiteral("color:#6E6E73;font-size:10px;"));
    bar->addWidget(hint, 2);
    root->addLayout(bar);

    auto* body = new QHBoxLayout();
    body->setSpacing(8);
    canvas_ = new NodeCanvas(graph, this);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(canvas_);
    body->addWidget(scroll, 1);

    auto* side = new QWidget(this);
    side->setObjectName(QStringLiteral("nodeSide"));
    side->setFixedWidth(270);
    auto* sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(4, 4, 4, 4);
    nodeTitle_ = new QLabel(QStringLiteral("Select a node"), side);
    nodeTitle_->setStyleSheet(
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
        if (onChanged_) onChanged_(canvas_->graph());
    });
    canvas_->setOnSelection([this] { refreshNodePanel(); });
    if (!canvas_->graph().nodes.empty())
        canvas_->selectNode(canvas_->graph().nodes.front().id);
    else
        refreshNodePanel();

    // Test hook: drive one parameter control, so live editing can be checked without
    // clicking. RONA_NODES_EDIT="nodeId:key=value".
    if (const QByteArray script = qgetenv("RONA_NODES_EDIT"); !script.isEmpty()) {
        QTimer::singleShot(2500, this, [this, script] {
            const QString spec = QString::fromUtf8(script);
            if (std::getenv("RONA_NODES_DEBUG"))
                std::fprintf(stderr, "rona-nodes editor probe spec=%s\n", script.constData());
            const int colon = spec.indexOf(QLatin1Char(':'));
            const int equals = spec.indexOf(QLatin1Char('='), colon + 1);
            if (colon <= 0 || equals <= colon) return;
            const uint32_t id = spec.left(colon).toUInt();
            const QString key = spec.mid(colon + 1, equals - colon - 1);
            const QString value = spec.mid(equals + 1);
            canvas_->selectNode(id);
            const QString name = QStringLiteral("param_%1").arg(key);
            if (auto* spin = findChild<QDoubleSpinBox*>(name)) {
                bool ok = false;
                const double number = value.toDouble(&ok);
                if (ok) spin->setValue(number);
            } else if (auto* combo = findChild<QComboBox*>(name)) {
                combo->setCurrentText(value);
            } else if (core::NodeGraphNode* node = canvas_->graph().findNode(id)) {
                if (std::getenv("RONA_NODES_DEBUG"))
                    std::fprintf(stderr, "rona-nodes editor probe set %s=%s\n",
                                 key.toUtf8().constData(), value.toUtf8().constData());
                node->params[key.toStdString()] = value.toStdString();
                refreshNodePanel();
                canvas_->notify();
            }
        });
    }

    // Test hook: import a MIDI file into the first MIDI Clip node without the file dialog.
    if (const QByteArray midi = qgetenv("RONA_NODES_IMPORT_MIDI"); !midi.isEmpty()) {
        QTimer::singleShot(1500, this, [this, midi] {
            for (const core::NodeGraphNode& node : canvas_->graph().nodes) {
                if (node.type != "midi_clip") continue;
                canvas_->selectNode(node.id);
                applyMidiFile(node.id, QString::fromUtf8(midi));
                break;
            }
        });
    }
}

void NodeEditorWindow::setOnChanged(ChangeCallback callback) {
    onChanged_ = std::move(callback);
}

core::NodeGraph NodeEditorWindow::graph() const { return canvas_->graph(); }

void NodeEditorWindow::setGraph(const core::NodeGraph& graph) {
    canvas_->setGraph(graph);
    refreshNodePanel();
}

void NodeEditorWindow::addNode(const QString& type) {
    const core::NodeTypeSpec* spec = core::findNodeType(type.toStdString());
    if (!spec) return;
    core::NodeGraphNode node;
    node.id = canvas_->graph().nextNodeId();
    node.type = type.toStdString();
    node.width = static_cast<float>(defaultNodeWidth(node.type));
    node.height = static_cast<float>(defaultNodeHeight(node.type));
    node.x = 40.0f + static_cast<float>((canvas_->graph().nodes.size() % 5) * 28);
    node.y = 40.0f + static_cast<float>((canvas_->graph().nodes.size() % 4) * 92);
    node.params = core::defaultParams(*spec);
    if (node.type == "midi_clip")
        node.data = core::json{{"notes", core::json::array()}};
    else if (node.type == "audio_loop")
        node.data = core::json{{"path", ""},
                               {"loop_start", 0.0},
                               {"loop_end", 1.0}};
    else if (node.type == "midi_out" || node.type == "midi_clock_out")
        node.data = core::json{{"device", ""}};
    canvas_->graph().nodes.push_back(std::move(node));
    canvas_->selectNode(canvas_->graph().nodes.back().id);
    refreshNodePanel();
    canvas_->notify();
}

void NodeEditorWindow::deleteSelected() {
    canvas_->deleteSelected();
    refreshNodePanel();
}

void NodeEditorWindow::refreshNodePanel() {
    while (QLayoutItem* item = paramForm_->takeAt(0)) {
        if (QWidget* widget = item->widget()) widget->deleteLater();
        delete item;
    }
    const core::NodeGraphNode* node =
        canvas_->graph().findNode(canvas_->selectedId());
    if (!node) {
        nodeTitle_->setText(QStringLiteral("Select a node"));
        return;
    }
    const core::NodeTypeSpec* spec = core::findNodeType(node->type);
    nodeTitle_->setText(spec ? QString::fromStdString(spec->label)
                             : QString::fromStdString(node->type));
    if (!spec) return;

    for (const core::NodeParamSpec& param : spec->params) {
        const core::json& params = node->params;
        auto* label = new QLabel(QString::fromStdString(param.label), this);
        label->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
        if (param.type == core::NodeParamSpec::Type::Float) {
            auto* spin = new QDoubleSpinBox(this);
            spin->setObjectName(QStringLiteral("param_%1").arg(QString::fromStdString(param.key)));
            spin->setRange(param.minimum, param.maximum);
            spin->setDecimals(3);
            spin->setSingleStep(
                std::max(0.001, (param.maximum - param.minimum) / 200.0));
            spin->setValue(params.value(param.key, param.default_value));
            connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                    [this, id = node->id, key = param.key](double value) {
                        if (core::NodeGraphNode* target = canvas_->graph().findNode(id))
                            target->params[key] = value;
                        canvas_->notify();
                    });
            paramForm_->addRow(label, spin);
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
                        if (core::NodeGraphNode* target = canvas_->graph().findNode(id))
                            target->params[key] = value.toStdString();
                        canvas_->notify();
                    });
            paramForm_->addRow(label, combo);
        } else {
            const QString value = QString::fromStdString(
                params.value(param.key, param.default_text));
            auto* button = new QPushButton(value, this);
            button->setObjectName(
                QStringLiteral("param_%1").arg(QString::fromStdString(param.key)));
            button->setStyleSheet(QStringLiteral(
                "QPushButton{background:%1;color:%2;border:1px solid #444;"
                "border-radius:3px;padding:3px;}")
                                      .arg(value, readableOn(value)));
            connect(button, &QPushButton::clicked, this,
                    [this, button, id = node->id, key = param.key, value] {
                        const QColor chosen = QColorDialog::getColor(QColor(value), this);
                        if (!chosen.isValid()) return;
                        const QString text = chosen.name();
                        button->setText(text);
                        button->setStyleSheet(QStringLiteral(
                                                  "QPushButton{background:%1;color:%2;"
                                                  "border:1px solid #444;border-radius:3px;"
                                                  "padding:3px;}")
                                                  .arg(text, readableOn(text)));
                        if (core::NodeGraphNode* target = canvas_->graph().findNode(id))
                            target->params[key] = text.toStdString();
                        canvas_->notify();
                    });
            paramForm_->addRow(label, button);
        }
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
                    if (core::NodeGraphNode* target = canvas_->graph().findNode(id))
                        target->data["device"] =
                            device->currentData().toString().toStdString();
                    canvas_->notify();
                });
        paramForm_->addRow(QStringLiteral("MIDI device"), device);
    }

    if (node->type == "midi_clip") {
        auto* import = new QPushButton(QStringLiteral("Import MIDI..."), this);
        connect(import, &QPushButton::clicked, this,
                [this, id = node->id] { importMidi(id); });
        paramForm_->addRow(QStringLiteral("Composition"), import);

        auto* clear = new QPushButton(QStringLiteral("Clear notes"), this);
        connect(clear, &QPushButton::clicked, this, [this, id = node->id] {
            if (core::NodeGraphNode* target = canvas_->graph().findNode(id))
                target->data["notes"] = core::json::array();
            canvas_->notify();
            refreshNodePanel();
        });
        paramForm_->addRow(QString(), clear);
    }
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

    core::NodeGraphNode* node = canvas_->graph().findNode(nodeId);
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
    if (onChanged_) onChanged_(canvas_->graph());
}

} // namespace rona::ui
