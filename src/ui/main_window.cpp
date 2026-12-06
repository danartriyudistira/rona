#include "ui/main_window.h"

#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>

#include "ui/preview_display.h"

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#endif

namespace rona::ui {
namespace {

const char* kBlendNames[] = {"Normal", "Add", "Screen", "Multiply", "Overlay",
                             "Difference", "Lighten", "Darken", "Subtract"};

QColor clipColor(uint64_t id) {
    const double hue = std::fmod(static_cast<double>(id) * 0.61803398875, 1.0);
    return QColor::fromHsvF(hue, 0.55, 0.50);
}

QString cellStyle(const QColor& bg, bool active) {
    return QStringLiteral(
               "QPushButton{background:%1;color:#eef3ff;border:%2;border-radius:6px;"
               "padding:4px;text-align:center;font-weight:600;}"
               "QPushButton:hover{border:1px solid #7ea6ff;}")
        .arg(bg.name(), active ? QStringLiteral("2px solid #7df9ff")
                               : QStringLiteral("1px solid #262a31"));
}

QString emptyStyle(bool active) {
    return QStringLiteral(
               "QPushButton{background:#14171b;border:%1;border-radius:6px;}"
               "QPushButton:hover{border:1px solid #4a5568;}")
        .arg(active ? QStringLiteral("2px solid #7df9ff")
                    : QStringLiteral("1px solid #23272e"));
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    comp_ = core::Composition::create_default();
    comp_.name = "Rona Set";
    mix_.comp = &comp_;
    mix_.active.assign(comp_.layers.size(), std::nullopt);

    buildUi();
    elapsed_.start();

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &MainWindow::tick);
    timer_->start(33);

    refreshGrid();
    setWindowTitle(QStringLiteral("Rona"));
    resize(1460, 840);
}

MainWindow::~MainWindow() {
    if (timer_) timer_->stop();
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
    auto* bar = addToolBar(QStringLiteral("Transport"));
    bar->setMovable(false);

    bar->addWidget(new QLabel(QStringLiteral(" BPM ")));
    bpmBox_ = new QDoubleSpinBox(this);
    bpmBox_->setRange(20.0, 300.0);
    bpmBox_->setDecimals(1);
    bpmBox_->setValue(clock_.bpm());
    bpmBox_->setFixedWidth(80);
    connect(bpmBox_, &QDoubleSpinBox::valueChanged, this,
            [this](double v) { clock_.set_bpm(static_cast<float>(v)); });
    bar->addWidget(bpmBox_);

    auto* tap = new QPushButton(QStringLiteral("TAP"), this);
    connect(tap, &QPushButton::clicked, this, [this] {
        const float bpm = clock_.tap(time_);
        bpmBox_->setValue(bpm);
    });
    bar->addWidget(tap);

    bar->addSeparator();
    bar->addWidget(new QLabel(QStringLiteral(" Master ")));
    masterSlider_ = new QSlider(Qt::Horizontal, this);
    masterSlider_->setRange(0, 100);
    masterSlider_->setValue(100);
    masterSlider_->setFixedWidth(160);
    connect(masterSlider_, &QSlider::valueChanged, this, [this](int v) {
        mix_.master = static_cast<float>(v) / 100.0f;
    });
    bar->addWidget(masterSlider_);

    bar->addSeparator();
    auto* add = new QPushButton(QStringLiteral("Add Videos…"), this);
    connect(add, &QPushButton::clicked, this, &MainWindow::addVideosDialog);
    bar->addWidget(add);

    auto* central = new QWidget(this);
    rootLayout_ = new QHBoxLayout(central);
    rootLayout_->setContentsMargins(8, 8, 8, 8);
    rootLayout_->setSpacing(10);

    gridHost_ = new QWidget(central);
    rootLayout_->addWidget(gridHost_, 3);

    auto* right = new QWidget(central);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    auto* previewLabel = new QLabel(QStringLiteral("Output"), right);
    previewLabel->setStyleSheet(QStringLiteral("color:#9aa6b2;font-weight:600;"));
    rightLayout->addWidget(previewLabel);
    preview_ = new PreviewDisplay(right);
    preview_->setMinimumSize(480, 270);
    rightLayout->addWidget(preview_, 1);
    rootLayout_->addWidget(right, 2);

    setCentralWidget(central);

    status_ = new QLabel(QStringLiteral("Add videos to start"), this);
    statusBar()->addWidget(status_, 1);

#if defined(RONA_HAVE_OBS)
    obs_data_t* settings = obs_data_create();
    obs_data_set_int(settings, "width", comp_.width);
    obs_data_set_int(settings, "height", comp_.height);
    previewSource_ = obs_source_create_private("rona_composition", "Composition", settings);
    obs_data_release(settings);
    preview_->setSource(previewSource_);
#endif

    rebuildGrid();
}

void MainWindow::rebuildGrid() {
    if (gridHost_->layout()) {
        QLayoutItem* item = nullptr;
        while ((item = gridHost_->layout()->takeAt(0)) != nullptr) {
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        delete gridHost_->layout();
    }

    grid_ = new QGridLayout(gridHost_);
    grid_->setContentsMargins(0, 0, 0, 0);
    grid_->setSpacing(5);

    const int layers = static_cast<int>(comp_.layers.size());
    const int cols = static_cast<int>(comp_.columns.size());
    cells_.assign(static_cast<size_t>(layers) * cols, nullptr);
    headers_.assign(cols, nullptr);
    opacitySliders_.assign(layers, nullptr);
    blendBoxes_.assign(layers, nullptr);
    layerLabels_.assign(layers, nullptr);

    for (int c = 0; c < cols; ++c) {
        auto* header = new QPushButton(QStringLiteral("▶ %1").arg(c + 1), gridHost_);
        header->setToolTip(QStringLiteral("Launch column %1").arg(c + 1));
        header->setStyleSheet(QStringLiteral(
            "QPushButton{background:#1d2128;color:#c9d4e3;border:1px solid #2b313a;"
            "border-radius:6px;padding:4px;font-weight:600;} "
            "QPushButton:hover{border:1px solid #7ea6ff;}"));
        connect(header, &QPushButton::clicked, this, [this, c] { launchColumn(c); });
        headers_[c] = header;
        grid_->addWidget(header, 0, c + 1);
    }
    grid_->addWidget(new QLabel(QString(), gridHost_), 0, 0);

    for (int r = 0; r < layers; ++r) {
        const int layer = layers - 1 - r; // top layer at the top of the grid

        auto* strip = new QWidget(gridHost_);
        strip->setFixedWidth(210);
        strip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Maximum);
        auto* v = new QVBoxLayout(strip);
        v->setContentsMargins(6, 4, 6, 4);
        v->setSpacing(3);

        auto* name = new QLabel(QString::fromStdString(comp_.layers[layer].name), strip);
        name->setStyleSheet(QStringLiteral("color:#d7e2f0;font-weight:600;"));
        layerLabels_[layer] = name;
        v->addWidget(name);

        auto* row1 = new QHBoxLayout();
        auto* opacity = new QSlider(Qt::Horizontal, strip);
        opacity->setRange(0, 100);
        opacity->setValue(static_cast<int>(comp_.layers[layer].opacity * 100.0f));
        connect(opacity, &QSlider::valueChanged, this, [this, layer](int value) {
            comp_.layers[layer].opacity = static_cast<float>(value) / 100.0f;
        });
        auto* blend = new QComboBox(strip);
        for (const char* name2 : kBlendNames) blend->addItem(QString::fromLatin1(name2));
        blend->setCurrentIndex(static_cast<int>(comp_.layers[layer].blend));
        connect(blend, &QComboBox::currentIndexChanged, this, [this, layer](int index) {
            comp_.layers[layer].blend = static_cast<core::BlendMode>(index);
        });
        row1->addWidget(opacity, 1);
        row1->addWidget(blend);
        v->addLayout(row1);

        auto* row2 = new QHBoxLayout();
        auto* bypass = new QPushButton(QStringLiteral("B"), strip);
        bypass->setCheckable(true);
        bypass->setToolTip(QStringLiteral("Bypass layer"));
        connect(bypass, &QPushButton::toggled, this, [this, layer](bool on) {
            comp_.layers[layer].bypass = on;
            refreshGrid();
        });
        auto* solo = new QPushButton(QStringLiteral("S"), strip);
        solo->setCheckable(true);
        solo->setToolTip(QStringLiteral("Solo layer"));
        connect(solo, &QPushButton::toggled, this, [this, layer](bool on) {
            comp_.layers[layer].solo = on;
            refreshGrid();
        });
        auto* clear = new QPushButton(QStringLiteral("X"), strip);
        clear->setToolTip(QStringLiteral("Clear layer"));
        connect(clear, &QPushButton::clicked, this, [this, layer] { clearLayer(layer); });
        row2->addWidget(bypass);
        row2->addWidget(solo);
        row2->addWidget(clear);
        row2->addStretch();
        v->addLayout(row2);

        opacitySliders_[layer] = opacity;
        blendBoxes_[layer] = blend;
        grid_->addWidget(strip, r + 1, 0);

        for (int c = 0; c < cols; ++c) {
            auto* cell = new QPushButton(gridHost_);
            cell->setMinimumSize(112, 66);
            cell->setFixedHeight(66);
            connect(cell, &QPushButton::clicked, this, [this, layer, c] { trigger(layer, c); });
            cells_[static_cast<size_t>(layer) * cols + c] = cell;
            grid_->addWidget(cell, r + 1, c + 1);
        }
    }

    grid_->setRowStretch(layers, 1);
    grid_->setColumnStretch(cols + 1, 1);
}

void MainWindow::refreshGrid() {
    const int cols = static_cast<int>(comp_.columns.size());
    bool anySolo = false;
    for (const auto& layer : comp_.layers) anySolo = anySolo || layer.solo;

    for (size_t layer = 0; layer < comp_.layers.size(); ++layer) {
        for (int c = 0; c < cols; ++c) {
            auto* cell = cells_[layer * cols + c];
            if (!cell) continue;
            const bool active = layer < mix_.active.size() && mix_.active[layer] ==
                                                                 static_cast<size_t>(c);
            const auto& slot = comp_.layers[layer].clips[c];
            if (slot) {
                cell->setText(QString::fromStdString(slot->name));
                cell->setStyleSheet(cellStyle(clipColor(slot->id), active));
            } else {
                cell->setText(QString());
                cell->setStyleSheet(emptyStyle(active));
            }

            const bool dim = (anySolo && !comp_.layers[layer].solo) || comp_.layers[layer].bypass;
            cell->setEnabled(!dim);
        }

        if (opacitySliders_[layer]) {
            QSignalBlocker block(opacitySliders_[layer]);
            opacitySliders_[layer]->setValue(static_cast<int>(comp_.layers[layer].opacity * 100));
        }
        if (blendBoxes_[layer]) {
            QSignalBlocker block(blendBoxes_[layer]);
            blendBoxes_[layer]->setCurrentIndex(static_cast<int>(comp_.layers[layer].blend));
        }
    }
}

void MainWindow::tick() {
    const double now = static_cast<double>(elapsed_.nsecsElapsed()) / 1e9;
    double dt = lastTick_ > 0.0 ? now - lastTick_ : 0.0;
    lastTick_ = now;
    dt = std::clamp(dt, 0.0, 0.25);

    time_ += dt;
    clock_.advance(dt);

    mix_.comp = &comp_;
    mix_.time = time_;
    mix_.beat = static_cast<float>(clock_.beat());
    mix_.master = static_cast<float>(masterSlider_->value()) / 100.0f;

    int active = 0;
    for (const auto& slot : mix_.active) active += slot ? 1 : 0;
    status_->setText(QStringLiteral("BPM %1  ·  beat %2  ·  %3 layer aktif")
                         .arg(clock_.bpm(), 0, 'f', 1)
                         .arg(clock_.beat(), 0, 'f', 1)
                         .arg(active));
}

void MainWindow::addVideo(const QString& path) {
    int layer = firstLayerWithEmptySlot();
    if (layer < 0) {
        // Everything is full: add a column.
        comp_.columns.push_back(core::Column{"Column " + std::to_string(comp_.columns.size() + 1)});
        for (auto& l : comp_.layers) l.clips.push_back(std::nullopt);
        layer = 0;
        rebuildGrid();
    }

    const int col = firstEmptyColumn(layer);
    if (col < 0) return;

    core::Clip clip;
    clip.id = comp_.next_id++;
    clip.name = QFileInfo(path).completeBaseName().toStdString();
    clip.source = core::json{{"type", "video"}, {"path", path.toStdString()}};
    comp_.layers[layer].clips[col] = clip;

    refreshGrid();
    trigger(layer, col);
}

void MainWindow::addVideosDialog() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add videos"),
        QStringLiteral("%USERPROFILE%/Videos"),
        QStringLiteral("Videos (*.mov *.mp4 *.m4v *.mkv *.webm *.avi *.mxf);;All files (*)"));
    for (const QString& file : files) addVideo(file);
}

void MainWindow::trigger(int layer, int column) {
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    const auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size())) return;

    mix_.active[layer] = clips[column] ? std::optional<size_t>(column) : std::nullopt;
    refreshGrid();
}

void MainWindow::launchColumn(int column) {
    for (size_t layer = 0; layer < comp_.layers.size(); ++layer) {
        if (column >= 0 && column < static_cast<int>(comp_.layers[layer].clips.size()) &&
            comp_.layers[layer].clips[column])
            mix_.active[layer] = static_cast<size_t>(column);
        else
            mix_.active[layer].reset();
    }
    refreshGrid();
}

void MainWindow::clearLayer(int layer) {
    if (layer >= 0 && layer < static_cast<int>(mix_.active.size())) mix_.active[layer].reset();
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

} // namespace rona::ui
