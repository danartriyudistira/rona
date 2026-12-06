#include "ui/main_window.h"

#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayoutItem>
#include <QMenu>
#include <QMenuBar>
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
#include <cstdlib>
#include <mutex>

#include "core/playback.h"
#include "core/project.h"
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

QString cellStyle(const QColor& bg, bool active, bool queued, bool preview, bool error) {
    QString border = QStringLiteral("1px solid #262a31");
    if (error)
        border = QStringLiteral("2px solid #ff5a5a");
    else if (queued)
        border = QStringLiteral("2px solid #ffc857");
    else if (preview)
        border = QStringLiteral("2px dashed #ff9ad5");
    else if (active)
        border = QStringLiteral("2px solid #7df9ff");

    return QStringLiteral(
               "QPushButton{background:%1;color:#eef3ff;border:%2;border-radius:6px;"
               "padding:4px;text-align:center;font-weight:600;}"
               "QPushButton:hover{border:1px solid #7ea6ff;}")
        .arg(bg.name(), border);
}

QString emptyStyle(bool active, bool queued, bool preview) {
    QString border = QStringLiteral("1px solid #23272e");
    if (queued)
        border = QStringLiteral("2px solid #ffc857");
    else if (preview)
        border = QStringLiteral("2px dashed #ff9ad5");
    else if (active)
        border = QStringLiteral("2px solid #7df9ff");

    return QStringLiteral(
               "QPushButton{background:#14171b;border:%1;border-radius:6px;}"
               "QPushButton:hover{border:1px solid #4a5568;}")
        .arg(border);
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    comp_ = core::Composition::create_default();
    comp_.name = "Rona Set";
    mix_.comp = &comp_;
    mix_.layers.assign(comp_.layers.size(), render::LayerRuntime{});
    errorColumn_.assign(comp_.layers.size(), std::nullopt);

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
    delete clipPreview_;
    clipPreview_ = nullptr;
    delete preview_;
    preview_ = nullptr;
#if defined(RONA_HAVE_OBS)
    if (previewSource2_) {
        obs_source_release(static_cast<obs_source_t*>(previewSource2_));
        previewSource2_ = nullptr;
    }
    if (previewSource_) {
        obs_source_release(static_cast<obs_source_t*>(previewSource_));
        previewSource_ = nullptr;
    }
#endif
}

void MainWindow::buildUi() {
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("File"));
    auto* open = fileMenu->addAction(QStringLiteral("Open…"));
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this, &MainWindow::openProject);
    auto* save = fileMenu->addAction(QStringLiteral("Save"));
    save->setShortcut(QKeySequence::Save);
    connect(save, &QAction::triggered, this, [this] { saveProject(false); });
    auto* saveAs = fileMenu->addAction(QStringLiteral("Save As…"));
    saveAs->setShortcut(QKeySequence::SaveAs);
    connect(saveAs, &QAction::triggered, this, [this] { saveProject(true); });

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
    bar->addWidget(new QLabel(QStringLiteral(" Quantise ")));
    quantiseBox_ = new QComboBox(this);
    quantiseBox_->addItems({QStringLiteral("Off"), QStringLiteral("Beat"), QStringLiteral("Bar")});
    quantiseBox_->setCurrentIndex(static_cast<int>(comp_.launch_quantise));
    quantiseBox_->setToolTip(QStringLiteral("Launch clips on the next beat or bar"));
    connect(quantiseBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_.launch_quantise = static_cast<core::LaunchQuantise>(index);
    });
    bar->addWidget(quantiseBox_);

    bar->addSeparator();
    bar->addSeparator();
    bar->addWidget(new QLabel(QStringLiteral(" Layer ")));
    addLayerBox_ = new QComboBox(this);
    for (size_t i = 0; i < comp_.layers.size(); ++i)
        addLayerBox_->addItem(QStringLiteral("Layer %1").arg(i + 1));
    addLayerBox_->setToolTip(QStringLiteral("Layer that Add Videos puts clips on"));
    bar->addWidget(addLayerBox_);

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
    auto* previewLabel = new QLabel(QStringLiteral("Preview"), right);
    previewLabel->setStyleSheet(QStringLiteral("color:#9aa6b2;font-weight:600;"));
    rightLayout->addWidget(previewLabel);
    clipPreview_ = new PreviewDisplay(right);
    clipPreview_->setMinimumHeight(200);
    clipPreview_->setMaximumHeight(280);
    rightLayout->addWidget(clipPreview_);

    auto* outputLabel = new QLabel(QStringLiteral("Output"), right);
    outputLabel->setStyleSheet(QStringLiteral("color:#9aa6b2;font-weight:600;"));
    rightLayout->addWidget(outputLabel);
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

    obs_data_t* previewSettings = obs_data_create();
    obs_data_set_int(previewSettings, "width", comp_.width);
    obs_data_set_int(previewSettings, "height", comp_.height);
    obs_data_set_bool(previewSettings, "preview", true);
    previewSource2_ =
        obs_source_create_private("rona_composition", "Clip Preview", previewSettings);
    obs_data_release(previewSettings);
    clipPreview_->setSource(previewSource2_);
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
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.layers[layer].opacity = static_cast<float>(value) / 100.0f;
        });
        auto* blend = new QComboBox(strip);
        for (const char* name2 : kBlendNames) blend->addItem(QString::fromLatin1(name2));
        blend->setCurrentIndex(static_cast<int>(comp_.layers[layer].blend));
        connect(blend, &QComboBox::currentIndexChanged, this, [this, layer](int index) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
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
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.layers[layer].bypass = on;
            refreshGrid();
        });
        auto* solo = new QPushButton(QStringLiteral("S"), strip);
        solo->setCheckable(true);
        solo->setToolTip(QStringLiteral("Solo layer"));
        connect(solo, &QPushButton::toggled, this, [this, layer](bool on) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.layers[layer].solo = on;
            refreshGrid();
        });
        auto* clear = new QPushButton(QStringLiteral("X"), strip);
        clear->setToolTip(QStringLiteral("Clear layer"));
        connect(clear, &QPushButton::clicked, this, [this, layer] { clearLayer(layer); });
        auto* transition = new QDoubleSpinBox(strip);
        transition->setRange(0.0, 8.0);
        transition->setDecimals(2);
        transition->setSingleStep(0.25);
        transition->setValue(comp_.layers[layer].transition_secs);
        transition->setSuffix(QStringLiteral("s"));
        transition->setFixedWidth(64);
        transition->setToolTip(QStringLiteral("Crossfade time when this layer changes clip"));
        connect(transition, &QDoubleSpinBox::valueChanged, this, [this, layer](double value) {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            comp_.layers[layer].transition_secs = static_cast<float>(value);
        });
        row2->addWidget(bypass);
        row2->addWidget(solo);
        row2->addWidget(clear);
        row2->addWidget(transition);
        row2->addStretch();
        v->addLayout(row2);

        opacitySliders_[layer] = opacity;
        blendBoxes_[layer] = blend;
        grid_->addWidget(strip, r + 1, 0);

        for (int c = 0; c < cols; ++c) {
            auto* cell = new QPushButton(gridHost_);
            cell->setMinimumSize(112, 66);
            cell->setFixedHeight(66);
            cell->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(cell, &QWidget::customContextMenuRequested, this,
                    [this, layer, c, cell](const QPoint& pos) {
                        showClipMenu(layer, c, cell->mapToGlobal(pos));
                    });
            connect(cell, &QPushButton::clicked, this, [this, layer, c] {
                lastCell_ = std::make_pair(layer, c);
                if (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)
                    setPreview(layer, c);
                else
                    trigger(layer, c);
            });
            cells_[static_cast<size_t>(layer) * cols + c] = cell;
            grid_->addWidget(cell, r + 1, c + 1);
        }
    }

    grid_->setRowStretch(layers, 1);
    grid_->setColumnStretch(cols + 1, 1);
}

void MainWindow::refreshGrid() {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);

    const int cols = static_cast<int>(comp_.columns.size());
    bool anySolo = false;
    for (const auto& layer : comp_.layers) anySolo = anySolo || layer.solo;

    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
    if (errorColumn_.size() < comp_.layers.size()) errorColumn_.resize(comp_.layers.size());

    for (size_t layer = 0; layer < comp_.layers.size(); ++layer) {
        const render::LayerRuntime& rt = mix_.layers[layer];
        for (int c = 0; c < cols; ++c) {
            auto* cell = cells_[layer * cols + c];
            if (!cell) continue;

            const bool active = rt.active == static_cast<size_t>(c);
            const bool queued = rt.queued == static_cast<size_t>(c);
            const bool preview = previewCell_ && previewCell_->first == layer &&
                                 previewCell_->second == static_cast<size_t>(c);
            const bool error =
                errorColumn_[layer] && *errorColumn_[layer] == static_cast<size_t>(c);

            const auto& slot = comp_.layers[layer].clips[c];
            if (slot) {
                cell->setText(QString::fromStdString(slot->name));
                cell->setStyleSheet(
                    cellStyle(clipColor(slot->id), active, queued, preview, error));
            } else {
                cell->setText(QString());
                cell->setStyleSheet(emptyStyle(active, queued, preview));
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

    bool changed = false;
    int activeCount = 0;
    int queuedCount = 0;

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        mix_.comp = &comp_;
        mix_.time = time_;
        mix_.beat = static_cast<float>(clock_.beat());
        mix_.master = static_cast<float>(masterSlider_->value()) / 100.0f;

        const auto events = render::takeEvents(mix_);
        for (const auto& event : events) {
            if (event.kind == render::MixEventKind::Ended) {
                handleEndedLocked(event.layer, event.clip_id);
                changed = true;
            } else if (event.kind == render::MixEventKind::Error) {
                if (event.layer < mix_.layers.size() && event.layer < errorColumn_.size())
                    errorColumn_[event.layer] = mix_.layers[event.layer].active;
                changed = true;
            }
        }

        for (size_t l = 0; l < mix_.layers.size(); ++l) {
            auto& rt = mix_.layers[l];
            if (rt.queued && clock_.beat() >= rt.queued_beat) {
                applyTriggerLocked(static_cast<int>(l), static_cast<int>(*rt.queued));
                changed = true;
            }
            activeCount += rt.active ? 1 : 0;
            queuedCount += rt.queued ? 1 : 0;
        }

        status_->setText(QStringLiteral("BPM %1  ·  beat %2  ·  %3 aktif  ·  %4 antre")
                             .arg(clock_.bpm(), 0, 'f', 1)
                             .arg(clock_.beat(), 0, 'f', 1)
                             .arg(activeCount)
                             .arg(queuedCount));
    }

    if (changed) refreshGrid();
}

void MainWindow::showClipMenu(int layer, int column, const QPoint& globalPos) {
    core::PlayMode playMode = core::PlayMode::Loop;
    core::TriggerStyle triggerStyle = core::TriggerStyle::Normal;
    core::Autopilot autopilot = core::Autopilot::Off;

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
        auto& clips = comp_.layers[layer].clips;
        if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;
        playMode = clips[column]->play_mode;
        triggerStyle = clips[column]->trigger;
        autopilot = clips[column]->autopilot;
    }

    QMenu menu(this);
    menu.addAction(QStringLiteral("Preview clip"))
        ->setObjectName(QStringLiteral("preview"));
    menu.addAction(QStringLiteral("Trigger now"))->setObjectName(QStringLiteral("trigger"));

    QMenu* play = menu.addMenu(QStringLiteral("Play mode"));
    const std::pair<const char*, core::PlayMode> modes[] = {
        {"Loop", core::PlayMode::Loop},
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

    menu.addSeparator();
    auto* clear = menu.addAction(QStringLiteral("Clear layer"));
    connect(clear, &QAction::triggered, this, [this, layer] { clearLayer(layer); });

    const QAction* chosen = menu.exec(globalPos);
    if (chosen && chosen->objectName() == QStringLiteral("trigger"))
        trigger(layer, column);
    else if (chosen && chosen->objectName() == QStringLiteral("preview"))
        setPreview(layer, column);
}

void MainWindow::setPreview(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    const auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size())) return;

    if (!clips[column]) {
        mix_.preview.clip.reset();
        previewCell_.reset();
    } else {
        mix_.preview.clip = *clips[column];
        mix_.preview.generation++;
        previewCell_ = std::make_pair(static_cast<size_t>(layer), static_cast<size_t>(column));
    }
    refreshGrid();
}

void MainWindow::openProject() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open project"), QString(),
        QStringLiteral("Syntetika project (*.syntetika);;All files (*)"));
    if (path.isEmpty()) return;

    core::Composition loaded;
    const auto result = core::loadProject(path.toStdString(), loaded);
    if (!result.ok) {
        status_->setText(QStringLiteral("Open failed: %1")
                             .arg(QString::fromStdString(result.error)));
        return;
    }

    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        comp_ = std::move(loaded);
        mix_.layers.assign(comp_.layers.size(), render::LayerRuntime{});
        mix_.preview.clip.reset();
        mix_.preview.generation++;
        errorColumn_.assign(comp_.layers.size(), std::nullopt);
        previewCell_.reset();
        lastCell_.reset();
    }

    projectPath_ = path.toStdString();
    rebuildGrid();
    refreshGrid();
    setWindowTitle(QStringLiteral("Rona — %1").arg(QFileInfo(path).fileName()));
    status_->setText(QStringLiteral("Opened %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::saveProject(bool saveAs) {
    QString path = QString::fromStdString(projectPath_);
    if (saveAs || path.isEmpty()) {
        path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Save project"), QStringLiteral("Untitled.syntetika"),
            QStringLiteral("Syntetika project (*.syntetika)"));
        if (path.isEmpty()) return;
        if (!path.endsWith(QStringLiteral(".syntetika"), Qt::CaseInsensitive))
            path += QStringLiteral(".syntetika");
    }

    core::Composition snapshot;
    {
        std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
        snapshot = comp_;
    }

    const auto result = core::saveProject(path.toStdString(), snapshot);
    if (!result.ok) {
        status_->setText(QStringLiteral("Save failed: %1")
                             .arg(QString::fromStdString(result.error)));
        return;
    }

    projectPath_ = path.toStdString();
    setWindowTitle(QStringLiteral("Rona — %1").arg(QFileInfo(path).fileName()));
    status_->setText(QStringLiteral("Saved %1").arg(QFileInfo(path).fileName()));
}

void MainWindow::keyPressEvent(QKeyEvent* event) {    if (event->key() == Qt::Key_P && lastCell_) {
        setPreview(lastCell_->first, lastCell_->second);
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
            mix_.preview.clip.reset();
            previewCell_.reset();
        }
        refreshGrid();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::handleEndedLocked(size_t layer, uint64_t clipId) {
    if (layer >= mix_.layers.size() || layer >= comp_.layers.size()) return;
    auto& rt = mix_.layers[layer];
    if (rt.clip_id != clipId || !rt.active) return;

    const auto& clips = comp_.layers[layer].clips;
    if (*rt.active >= clips.size() || !clips[*rt.active]) return;
    const core::Clip& clip = *clips[*rt.active];

    if (clip.play_mode == core::PlayMode::OnceClear) {
        rt.active.reset();
        rt.clip_id = 0;
        rt.generation++;
        return;
    }

    std::vector<bool> has;
    has.reserve(clips.size());
    for (const auto& c : clips) has.push_back(static_cast<bool>(c));

    const double r = static_cast<double>(std::rand() % 1000) / 1000.0;
    if (auto target = core::autopilot_column(has, *rt.active, clip.autopilot, r)) {
        rt.active = *target;
        rt.clip_id = clips[*target] ? clips[*target]->id : 0;
        rt.generation++;
    }
}
void MainWindow::addVideo(const QString& path) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);

    int layer = addLayerBox_ ? addLayerBox_->currentIndex() : 0;
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) layer = 0;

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
    if (col < 0) return;

    core::Clip clip;
    clip.id = comp_.next_id++;
    clip.name = QFileInfo(path).completeBaseName().toStdString();
    clip.source = core::json{{"type", "video"}, {"path", path.toStdString()}};
    comp_.layers[layer].clips[col] = clip;

    refreshGrid();
    trigger(layer, col);
    setPreview(layer, col);
}

void MainWindow::addVideosDialog() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add videos"),
        QStringLiteral("%USERPROFILE%/Videos"),
        QStringLiteral("Videos (*.mov *.mp4 *.m4v *.mkv *.webm *.avi *.mxf);;All files (*)"));
    for (const QString& file : files) addVideo(file);
}

void MainWindow::trigger(int layer, int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());

    const auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size())) return;

    if (!clips[column]) {
        auto& rt = mix_.layers[layer];
        rt.active.reset();
        rt.clip_id = 0;
        rt.generation++;
        rt.queued.reset();
        errorColumn_[layer].reset();
    } else if (comp_.launch_quantise == core::LaunchQuantise::Off) {
        applyTriggerLocked(layer, column);
    } else {
        auto& rt = mix_.layers[layer];
        rt.queued = static_cast<size_t>(column);
        rt.queued_beat = core::next_launch_beat(clock_.beat(), comp_.launch_quantise);
    }
    refreshGrid();
}

void MainWindow::applyTriggerLocked(int layer, int column) {
    if (layer < 0 || layer >= static_cast<int>(comp_.layers.size())) return;
    auto& clips = comp_.layers[layer].clips;
    if (column < 0 || column >= static_cast<int>(clips.size()) || !clips[column]) return;

    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());
    auto& rt = mix_.layers[layer];
    const core::Clip& clip = *clips[column];

    if (rt.active == static_cast<size_t>(column) &&
        clip.trigger == core::TriggerStyle::Toggle) {
        rt.active.reset();
        rt.clip_id = 0;
        rt.generation++;
        rt.queued.reset();
        errorColumn_[layer].reset();
        return;
    }

    rt.active = static_cast<size_t>(column);
    rt.clip_id = clip.id;
    rt.generation++;
    rt.queued.reset();
    errorColumn_[layer].reset();
}
void MainWindow::launchColumn(int column) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (column < 0) return;
    if (mix_.layers.size() < comp_.layers.size()) mix_.layers.resize(comp_.layers.size());

    const bool quantised = comp_.launch_quantise != core::LaunchQuantise::Off;
    const double boundary = core::next_launch_beat(clock_.beat(), comp_.launch_quantise);

    for (size_t l = 0; l < comp_.layers.size(); ++l) {
        auto& rt = mix_.layers[l];
        const auto& clips = comp_.layers[l].clips;
        if (column < static_cast<int>(clips.size()) && clips[column]) {
            if (quantised) {
                rt.queued = static_cast<size_t>(column);
                rt.queued_beat = boundary;
            } else {
                applyTriggerLocked(static_cast<int>(l), column);
            }
        } else {
            rt.active.reset();
            rt.clip_id = 0;
            rt.generation++;
            rt.queued.reset();
        }
    }
    refreshGrid();
}
void MainWindow::clearLayer(int layer) {
    std::lock_guard<std::recursive_mutex> lock(mix_.mutex);
    if (layer >= 0 && layer < static_cast<int>(mix_.layers.size())) {
        auto& rt = mix_.layers[layer];
        rt.active.reset();
        rt.clip_id = 0;
        rt.generation++;
        rt.queued.reset();
        if (layer < static_cast<int>(errorColumn_.size())) errorColumn_[layer].reset();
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

} // namespace rona::ui
