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
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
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
constexpr int kNodeHeader = 28;
constexpr int kPortRow = 19;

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
        case core::NodePortType::Float:
        default: return QStringLiteral("float");
    }
}

QColor portColor(core::NodePortType type) {
    switch (type) {
        case core::NodePortType::Texture: return QColor("#80FFD2");
        case core::NodePortType::Audio: return QColor("#FF9F0A");
        case core::NodePortType::Float:
        default: return QColor("#B8B8C0");
    }
}

QString nodeTitle(const core::NodeTypeSpec& spec) { return QString::fromStdString(spec.label); }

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
            showContextMenu(pos, event->globalPosition().toPoint());
            return;
        }
        if (event->button() != Qt::LeftButton) return;

        const PortHit port = hitPort(pos);
        if (port.valid && port.output) {
            cableDrag_ = true;
            cableFromNode_ = graph_.nodes[port.nodeIndex].id;
            cableFromPort_ = port.port;
            cableTo_ = pos;
            update();
            return;
        }

        const int nodeIndex = hitNode(pos);
        if (nodeIndex >= 0) {
            const uint32_t id = graph_.nodes[nodeIndex].id;
            if (selected_ != id) {
                selected_ = id;
                if (onSelection_) onSelection_();
            }
            draggingNode_ = nodeIndex;
            dragOffset_ = pos - QPoint(static_cast<int>(graph_.nodes[nodeIndex].x),
                                       static_cast<int>(graph_.nodes[nodeIndex].y));
            update();
            return;
        }

        selected_ = 0;
        if (onSelection_) onSelection_();
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (cableDrag_) {
            cableTo_ = event->pos();
            update();
            return;
        }
        if (draggingNode_ >= 0 && draggingNode_ < static_cast<int>(graph_.nodes.size())) {
            core::NodeGraphNode& node = graph_.nodes[draggingNode_];
            node.x = std::clamp(event->pos().x() - dragOffset_.x(), 0,
                                kCanvasWidth - kNodeWidth);
            node.y = std::clamp(event->pos().y() - dragOffset_.y(), 0,
                                kCanvasHeight - 60);
            update();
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
        if (draggingNode_ >= 0) {
            draggingNode_ = -1;
            changed();
        }
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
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

    QRect nodeRect(size_t index) const {
        const core::NodeGraphNode& node = graph_.nodes[index];
        const core::NodeTypeSpec* spec = core::findNodeType(node.type);
        const size_t rows = spec ? std::max(spec->inputs.size(), spec->outputs.size()) : 1;
        const int height = kNodeHeader + 7 + static_cast<int>(rows) * kPortRow;
        return QRect(static_cast<int>(node.x), static_cast<int>(node.y), kNodeWidth, height);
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
                node.x = std::clamp(pos.x(), 0, kCanvasWidth - kNodeWidth);
                node.y = std::clamp(pos.y(), 0, kCanvasHeight - 60);
                node.params = core::defaultParams(*spec);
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

    void paint() {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), QColor("#121314"));

        painter.setPen(QPen(QColor("#1E2020"), 1.0));
        for (int x = 0; x < width(); x += 24) painter.drawLine(x, 0, x, height());
        for (int y = 0; y < height(); y += 24) painter.drawLine(0, y, width(), y);

        // Cables first, so nodes sit on top of the wires.
        for (const core::NodeGraphCable& cable : graph_.cables) {
            const auto fromIndex = nodeIndexFor(cable.from);
            const auto toIndex = nodeIndexFor(cable.to);
            if (!fromIndex || !toIndex) continue;
            const core::NodeTypeSpec* fromSpec =
                core::findNodeType(graph_.nodes[*fromIndex].type);
            const core::NodeTypeSpec* toSpec = core::findNodeType(graph_.nodes[*toIndex].type);
            if (!fromSpec || !toSpec) continue;
            int fromRow = 0;
            int toRow = 0;
            core::NodePortType type = core::NodePortType::Float;
            for (size_t i = 0; i < fromSpec->outputs.size(); ++i)
                if (fromSpec->outputs[i].name == cable.from_port) {
                    fromRow = static_cast<int>(i);
                    type = fromSpec->outputs[i].type;
                }
            for (size_t i = 0; i < toSpec->inputs.size(); ++i)
                if (toSpec->inputs[i].name == cable.to_port) toRow = static_cast<int>(i);
            const QRect fromRect = nodeRect(*fromIndex);
            const QRect toRect = nodeRect(*toIndex);
            const QPoint a(fromRect.right(), fromRect.top() + kNodeHeader + 12 +
                                                fromRow * kPortRow);
            const QPoint b(toRect.left(), toRect.top() + kNodeHeader + 12 + toRow * kPortRow);
            QPainterPath path(a);
            const int bend = std::max(40, std::abs(b.x() - a.x()) / 2);
            path.cubicTo(a + QPoint(bend, 0), b - QPoint(bend, 0), b);
            painter.setPen(QPen(portColor(type), 2.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }

        if (cableDrag_) {
            const auto fromIndex = nodeIndexFor(cableFromNode_);
            if (fromIndex) {
                const core::NodeTypeSpec* spec =
                    core::findNodeType(graph_.nodes[*fromIndex].type);
                int row = 0;
                if (spec)
                    for (size_t i = 0; i < spec->outputs.size(); ++i)
                        if (spec->outputs[i].name == cableFromPort_) row = static_cast<int>(i);
                const QRect rect = nodeRect(*fromIndex);
                const QPoint a(rect.right(), rect.top() + kNodeHeader + 12 + row * kPortRow);
                QPainterPath path(a);
                const int bend = std::max(40, std::abs(cableTo_.x() - a.x()) / 2);
                path.cubicTo(a + QPoint(bend, 0), cableTo_ - QPoint(bend, 0), cableTo_);
                painter.setPen(QPen(QColor("#80FFD2"), 1.5, Qt::DashLine));
                painter.drawPath(path);
            }
        }

        for (size_t i = 0; i < graph_.nodes.size(); ++i) {
            const core::NodeGraphNode& node = graph_.nodes[i];
            const core::NodeTypeSpec* spec = core::findNodeType(node.type);
            if (!spec) continue;
            const QRect rect = nodeRect(i);
            const bool selected = node.id == selected_;
            painter.setPen(QPen(selected ? QColor("#80FFD2") : QColor("#343638"),
                                selected ? 2.0 : 1.0));
            painter.setBrush(QColor("#1B1C1D"));
            painter.drawRoundedRect(rect, 5, 5);

            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#1E2B25"));
            painter.drawRoundedRect(QRect(rect.left(), rect.top(), rect.width(), kNodeHeader),
                                    5, 5);
            painter.fillRect(QRect(rect.left(), rect.top() + kNodeHeader - 4, rect.width(), 4),
                             QColor("#1E2B25"));
            painter.setPen(QColor("#D8D8D8"));
            QFont font = painter.font();
            font.setPixelSize(11);
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(rect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                             nodeTitle(*spec));
            font.setBold(false);
            font.setPixelSize(9);
            painter.setFont(font);

            for (size_t p = 0; p < spec->inputs.size(); ++p) {
                const QPoint center(rect.left(), rect.top() + kNodeHeader + 12 +
                                                    static_cast<int>(p) * kPortRow);
                painter.setPen(Qt::NoPen);
                painter.setBrush(portColor(spec->inputs[p].type));
                painter.drawEllipse(center, 4, 4);
                painter.setPen(QColor("#8E8E93"));
                painter.drawText(QRect(rect.left() + 9, center.y() - 8, rect.width() - 30, 16),
                                 Qt::AlignVCenter | Qt::AlignLeft,
                                 QString::fromStdString(spec->inputs[p].name));
            }
            for (size_t p = 0; p < spec->outputs.size(); ++p) {
                const QPoint center(rect.right(), rect.top() + kNodeHeader + 12 +
                                                     static_cast<int>(p) * kPortRow);
                painter.setPen(Qt::NoPen);
                painter.setBrush(portColor(spec->outputs[p].type));
                painter.drawEllipse(center, 4, 4);
                painter.setPen(QColor("#8E8E93"));
                painter.drawText(QRect(rect.left() + 30, center.y() - 8, rect.width() - 39, 16),
                                 Qt::AlignVCenter | Qt::AlignRight,
                                 QString::fromStdString(spec->outputs[p].name));
            }
        }
    }

    std::optional<size_t> nodeIndexFor(uint32_t id) const {
        for (size_t i = 0; i < graph_.nodes.size(); ++i)
            if (graph_.nodes[i].id == id) return i;
        return std::nullopt;
    }

    core::NodeGraph graph_;
    uint32_t selected_ = 0;
    bool cableDrag_ = false;
    uint32_t cableFromNode_ = 0;
    std::string cableFromPort_;
    QPoint cableTo_;
    int draggingNode_ = -1;
    QPoint dragOffset_;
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
    node.x = 40.0f + static_cast<float>((canvas_->graph().nodes.size() % 5) * 28);
    node.y = 40.0f + static_cast<float>((canvas_->graph().nodes.size() % 4) * 92);
    node.params = core::defaultParams(*spec);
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
}

void NodeEditorWindow::notifyChanged() {
    if (onChanged_) onChanged_(canvas_->graph());
}

} // namespace rona::ui
