#pragma once

#include <QPixmap>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/midi_clip_data.h"
#include "core/midi_clip_tools.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QStackedWidget;

namespace rona::ui {

class MidiRollCanvas;

/// Dockable DAW `MIDI Clip` Editor Panel (Piano Roll + Drum Step Grid + Velocity Lane +
/// Syntetika Nota Generative & Transform Tools Rail with Live Audible Preview & 1-step Undo).
/// Works standalone with Layer Track Instruments / VSTs (no Node Editor required) AND bridges
/// into `MIDI In` ("midi_in") nodes when editing a `rona_nodes` clip.
class MidiClipPanel : public QWidget {
    Q_OBJECT

public:
    struct Context {
        int layerIndex = -1;
        int columnIndex = -1;
        std::string layerName;
        core::LayerInstrumentSpec layerInstrument;

        bool hasClip = false;
        uint64_t clipId = 0;
        std::string clipName;
        std::string visualLabel; ///< empty when pure MIDI clip, else attached visual name
        bool isPureMidiClip = false;
        bool isNodeGraphClip = false;
        bool nodeGraphHasMidiIn = false;
        core::MidiClipData midi;
        std::vector<core::DrumPadVoice> drumVoices;
    };

    explicit MidiClipPanel(QWidget* parent = nullptr);

    /// Syncs the panel with the currently selected grid cell & layer track.
    void setContext(const Context& ctx);

    /// Updates the moving live playhead beat position [0..length_beats).
    void setPlayheadBeat(double beat, bool playing);

    /// True while an uncommitted Generator/Transform preview is active, and returns its notes.
    bool activePreview(uint64_t& outClipId, core::MidiClipData& outPreviewData) const;

    /// Drops any pending live preview without touching Undo.
    void cancelPreview(bool notify = true);

    /// Renders a crisp 160x90 mini piano-roll / drum-grid poster for 88x88 `ClipCell` thumbnails.
    static QPixmap renderPoster(const core::MidiClipData& data, int width = 160, int height = 90);

    // Callbacks wired by MainWindow
    std::function<void(int layer, int col, const core::MidiClipData& initialData,
                       const std::string& suggestedInstrument)>
        onCreateMidiClip;
    std::function<void(uint64_t clipId, const core::MidiClipData& committed, bool pushUndo)>
        onCommitMidiClip;
    std::function<void(uint64_t clipId, const core::MidiClipData* livePreviewOrNull)>
        onLivePreviewChanged;
    std::function<void(int layer, const core::LayerInstrumentSpec& spec)>
        onLayerInstrumentChanged;
    std::function<void(int layer)> onBrowseLayerVst;
    std::function<void(int layer)> onOpenLayerVstGui;
    std::function<void(uint64_t clipId)> onConnectNodeMidiIn;
    std::function<void(int layer, int col, const QPoint& globalPos)> onOpenVisualMenu;
    std::function<void(int layer, int pitch, float velocity, bool noteOn)> onAuditionNote;

private:
    void rebuildInstrumentCombo();
    void syncControlsFromData();
    void commitDirectEdit(const core::MidiClipData& edited, bool pushUndo);
    void rebuildToolParamsUi();
    void runToolPreview();
    void applyToolPreview();
    void surpriseTool();

    Context ctx_;
    bool syncingUi_ = false;

    // Live preview state (Nota ShowPreview / ApplyPreview / CancelPreview pattern)
    bool previewActive_ = false;
    core::MidiClipData previewData_;
    uint32_t toolSeed_ = 1;
    bool toolKindTransform_ = false;
    int selectedGenTool_ = 0; // 0=Part, 1=Drum, 2=Seed, 3=Euclidean, 4=Stacks
    int selectedTxTool_ = 0;  // 0=Recombine, 1=Ornament, 2=Arp, 3=Connect, 4=Strum, 5=Quantize, 6=VelShaper
    core::MidiClipBlend toolBlend_ = core::MidiClipBlend::Replace;

    // Header widgets
    QLabel* trackBadge_ = nullptr;
    QComboBox* instCombo_ = nullptr;
    QPushButton* vstBrowseBtn_ = nullptr;
    QPushButton* vstGuiBtn_ = nullptr;
    QPushButton* createClipBtn_ = nullptr;
    QPushButton* visualMenuBtn_ = nullptr;
    QPushButton* routeNodeBtn_ = nullptr;
    QPushButton* pianoModeBtn_ = nullptr;
    QPushButton* drumModeBtn_ = nullptr;
    QComboBox* lengthCombo_ = nullptr;
    QComboBox* gridCombo_ = nullptr;
    QComboBox* keyCombo_ = nullptr;
    QComboBox* scaleCombo_ = nullptr;
    QCheckBox* foldCheck_ = nullptr;
    QCheckBox* muteMediaCheck_ = nullptr;
    QPushButton* clearBtn_ = nullptr;
    QPushButton* toolsToggleBtn_ = nullptr;

    // Roll canvas
    MidiRollCanvas* canvas_ = nullptr;

    // Right Tools Rail widgets
    QWidget* toolsRail_ = nullptr;
    QPushButton* genTabBtn_ = nullptr;
    QPushButton* txTabBtn_ = nullptr;
    QComboBox* toolPickerCombo_ = nullptr;
    QComboBox* partOrModeCombo_ = nullptr;
    QLabel* partOrModeLabel_ = nullptr;
    QComboBox* genreACombo_ = nullptr;
    QWidget* genreARow_ = nullptr;
    QComboBox* genreBCombo_ = nullptr;
    QWidget* genreBRow_ = nullptr;
    QSlider* mixSlider_ = nullptr;
    QLabel* mixValLabel_ = nullptr;
    QWidget* mixRow_ = nullptr;
    QCheckBox* altBarsCheck_ = nullptr;
    QSlider* densitySlider_ = nullptr;
    QLabel* densityTitleLabel_ = nullptr;
    QLabel* densityValLabel_ = nullptr;
    QSlider* variationSlider_ = nullptr;
    QLabel* variationTitleLabel_ = nullptr;
    QLabel* variationValLabel_ = nullptr;
    QComboBox* rateOrOctCombo_ = nullptr;
    QLabel* rateOrOctLabel_ = nullptr;
    QSlider* stepsSlider_ = nullptr;
    QLabel* stepsTitleLabel_ = nullptr;
    QLabel* stepsValLabel_ = nullptr;
    QWidget* stepsRow_ = nullptr;

    QLabel* seedLabel_ = nullptr;
    QPushButton* rerollBtn_ = nullptr;
    QPushButton* surpriseBtn_ = nullptr;
    QPushButton* replaceBtn_ = nullptr;
    QPushButton* addBtn_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* applyBtn_ = nullptr;
    QPushButton* revertBtn_ = nullptr;
};

} // namespace rona::ui
