#pragma once

#include <QPixmap>
#include <QWidget>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "nodes/modules/midi/midi_clip_data.h"
#include "nodes/modules/midi/midi_clip_tools.h"
#include "nodes/modules/midi/midi_macro.h"

class QCheckBox;
class QComboBox;
class QEvent;
class QLabel;
class QPushButton;
class QScrollArea;
class QSlider;
class QSpinBox;

namespace rona::ui {

class MidiRollCanvas;

/// Dockable DAW `MIDI Clip` Editor Panel:
///  - Piano Roll & Drum Step Grid with Horizontal + Vertical Zoom/Scroll, Beat Ruler Scrubbing,
///    Draw (Pencil) vs Select (Pointer) Modes, Last-Note-Length Memory, `×2` Duplicate Loop,
///    `Ctrl+D` Duplicate, `Ctrl+C/X/V` Clipboard, `Alt+Drag` Copy, Arrow Nudge & Semitone/Octave Transpose
///  - Dual-mode Bottom Stalk Lane (`VEL` Velocity & `CHC` Note Probability) with Ramp Line drawing
///  - Direct Clip `▶ / ■` Play/Stop, `● Rec` Real-Time Overdub (Hardware MIDI + `⌨ Keys` Computer MIDI Keyboard)
///  - Built-in Synth & Drum Quick Macro Strip (Cutoff, Reso, Env/Morph, Release/Decay, Drive) + External MIDI Out
///  - Envelope Synth Macros menu: per-clip timeline keyframe envelopes drawn over the piano roll
///    that automate the Synth Macro sliders so each clip can sound different on the same instrument
///  - Syntetika Nota Generative & Transform Tools Rail with Live Audible Preview & 1-step Undo.
class MidiClipPanel : public QWidget {
    Q_OBJECT

public:
    struct Context {
        int layerIndex = -1;
        int columnIndex = -1;
        std::string layerName;
        core::LayerInstrumentSpec layerInstrument;

        bool hasClip = false;
        bool isPlaying = false;
        uint64_t clipId = 0;
        std::string clipName;
        std::string visualLabel; ///< empty when pure MIDI clip, else attached visual name
        bool isPureMidiClip = false;
        bool isNodeGraphClip = false;
        bool hasClipGraph = false;
        bool nodeGraphHasMidiIn = false;
        bool hasClipInstrument = false;
        std::string clipInstrumentLabel;
        bool clipMidiRoutesToLayer = true;
        core::MidiClipData midi;
        std::vector<core::DrumPadVoice> drumVoices;
    };

    explicit MidiClipPanel(QWidget* parent = nullptr);

    /// Syncs the panel with the currently selected grid cell & layer track.
    void setContext(const Context& ctx);
    /// Preferences > Features > Enable Node Editor: hides Node Editor / graph-authoring
    /// buttons without changing saved clips or their runtime ClipGraph playback.
    void setNodeEditorEnabled(bool enabled);

    /// Updates the moving live playhead beat position [0..length_beats).
    void setPlayheadBeat(double beat, bool playing);

    /// True while real-time MIDI Overdub (`● Rec`) is armed.
    bool isRecordArmed() const { return recordArmed_; }

    /// Feeds a 48 kHz timestamped live Hardware or Computer-Keyboard MIDI event into Overdub recording.
    void ingestRecordedMidi(int layerIndex, int pitch, float velocity, bool noteOn,
                            double continuousBeatPos);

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
    std::function<void(int layer, int column, const core::LayerInstrumentSpec& spec)>
        onLayerInstrumentChanged;
    std::function<void(int layer)> onBrowseLayerVst;
    std::function<void(int layer)> onOpenLayerVstGui;
    std::function<void(uint64_t clipId)> onConnectNodeMidiIn;
    std::function<void(int layer, int column)> onOpenNodeEditor;
    std::function<void(int layer, int col, const QPoint& globalPos)> onOpenVisualMenu;
    std::function<void(int layer, int pitch, float velocity, bool noteOn)> onAuditionNote;
    std::function<void(int layer, int pitch, float velocity, bool noteOn)> onComputerMidiNote;
    std::function<void(int layer, int col)> onToggleClipPlay;
    std::function<void(int layer, int col, double beat)> onSeekClipBeat;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    using MacroBinding = core::MidiMacroBinding;

    void rebuildInstrumentCombo();
    void rebuildMidiOutCombo();
    void syncControlsFromData();
    void syncMacroStrip();
    void showMacroEnvelopeMenu();
    void setEnvelopeTarget(const std::string& key);
    void refreshEnvelopeCanvasState();
    float macroBaseNormForSlot(size_t slot) const;
    void updateAutomatedMacroSliders(double beat, bool forceResetManual);
    void commitDirectEdit(const core::MidiClipData& edited, bool pushUndo);
    void rebuildToolParamsUi();
    void runToolPreview();
    void applyToolPreview();
    void surpriseTool();
    void releaseAllComputerKeys();

    Context ctx_;
    bool nodeEditorEnabled_ = true;
    bool syncingUi_ = false;
    bool recordArmed_ = false;
    bool computerKeysEnabled_ = false;
    int computerOctave_ = 4; ///< C4 = 60
    float computerVelocity_ = 0.85f;
    std::unordered_map<int, int> heldComputerKeyPitch_; ///< Qt::Key -> MIDI pitch

    struct ActiveRecNote {
        double startContinuousBeat = 0.0;
        float velocity = 0.85f;
        bool active = false;
    };
    std::array<ActiveRecNote, 128> recHeldNotes_{};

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
    QPushButton* playStopBtn_ = nullptr;
    QPushButton* recordBtn_ = nullptr;
    QPushButton* compKeysBtn_ = nullptr;
    QComboBox* instCombo_ = nullptr;
    QComboBox* midiChanCombo_ = nullptr;
    QComboBox* midiOutCombo_ = nullptr;
    QComboBox* midiOutChanCombo_ = nullptr;
    QSpinBox* midiOutOffsetSpin_ = nullptr;
    QPushButton* vstBrowseBtn_ = nullptr;
    QPushButton* vstGuiBtn_ = nullptr;
    QPushButton* createClipBtn_ = nullptr;
    QPushButton* visualMenuBtn_ = nullptr;
    QPushButton* routeNodeBtn_ = nullptr;
    QPushButton* nodeEditorBtn_ = nullptr;
    QPushButton* drawModeBtn_ = nullptr;
    QPushButton* pianoModeBtn_ = nullptr;
    QPushButton* drumModeBtn_ = nullptr;
    QComboBox* lengthCombo_ = nullptr;
    QPushButton* dupLoopBtn_ = nullptr;
    QComboBox* gridCombo_ = nullptr;
    QComboBox* keyCombo_ = nullptr;
    QComboBox* scaleCombo_ = nullptr;
    QCheckBox* foldCheck_ = nullptr;
    QCheckBox* muteMediaCheck_ = nullptr;
    QPushButton* zoomOutBtn_ = nullptr;
    QPushButton* zoomInBtn_ = nullptr;
    QPushButton* zoomFitBtn_ = nullptr;
    QPushButton* clearBtn_ = nullptr;
    QPushButton* toolsToggleBtn_ = nullptr;

    // Built-in Synth / Drum Quick Macro Strip (DAW Track Sound Controls without Node Editor)
    QWidget* macroBar_ = nullptr;
    QScrollArea* macroScroll_ = nullptr;
    QPushButton* envMenuBtn_ = nullptr;
    QLabel* envStatusLbl_ = nullptr;
    std::string activeEnvelopeKey_; ///< Synth Macro whose clip envelope is edited in piano roll
    double macroDisplayBeat_ = 0.0; ///< last clip beat used to animate automated macro sliders
    struct MacroSlotUi {
        QWidget* wrap = nullptr;
        QLabel* nameLbl = nullptr;
        QSlider* slider = nullptr;
        QLabel* valLbl = nullptr;
        MacroBinding binding{};
        bool automated = false;
    };
    std::array<MacroSlotUi, 5> macroSlots_{};

    // Roll canvas
    MidiRollCanvas* canvas_ = nullptr;

    // Right Tools Rail widgets
    QWidget* toolsRail_ = nullptr;
    QScrollArea* toolsScroll_ = nullptr;
    QPushButton* genTabBtn_ = nullptr;
    QPushButton* txTabBtn_ = nullptr;
    QComboBox* toolPickerCombo_ = nullptr;
    QComboBox* partOrModeCombo_ = nullptr;
    QLabel* partOrModeLabel_ = nullptr;
    QComboBox* genreACombo_ = nullptr;
    QWidget* genreARow_ = nullptr;
    QComboBox* genreBCombo_ = nullptr;
    QWidget* genreBRow_ = nullptr;
    QComboBox* bassStyleCombo_ = nullptr;
    QWidget* bassStyleRow_ = nullptr;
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
    QLabel* instrumentRouteLabel_ = nullptr;
    QPushButton* applyBtn_ = nullptr;
    QPushButton* revertBtn_ = nullptr;
};

} // namespace rona::ui
