#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class QWidget;
class QDialog;

namespace rona {

struct VstMidiNoteEvent {
    uint32_t sampleOffset = 0;
    uint8_t status = 0x90; ///< 0x90 NoteOn, 0x80 NoteOff, 0xB0 CC
    uint8_t data1 = 60;
    uint8_t data2 = 100;
};

struct VstScannedPlugin {
    std::string name;
    std::string path;      ///< path to .vst3 (file or bundle) or .dll
    bool isVst3 = true;
};

struct VstParamInfo {
    uint32_t id = 0;
    std::string name;
    float value = 0.0f;
};

/// Live instance of a hosted VST3 (.vst3) or VST 2.4 (.dll/.vst) Instrument or Audio FX
/// (Windows x64 and macOS).
/// Pre-allocates all audio & MIDI buffers at load time so `processAudio()` is 100% lock-free and
/// allocation-free on the 48 kHz real-time audio thread.
class VstPluginInstance {
public:
    VstPluginInstance();
    ~VstPluginInstance();

    VstPluginInstance(const VstPluginInstance&) = delete;
    VstPluginInstance& operator=(const VstPluginInstance&) = delete;

    /// `initialStateBase64` is applied before the plug-in is activated/processing, so
    /// restored projects start with their stored state even on strict VST3 plug-ins.
    static std::shared_ptr<VstPluginInstance> load(const std::string& path, double sampleRate,
                                                   int maxBlockSize,
                                                   std::string* outError = nullptr,
                                                   const std::string* initialStateBase64 = nullptr);

    bool valid() const;
    const std::string& name() const;
    const std::string& path() const;
    bool isInstrument() const;
    bool hasEditor() const;

    /// Real-time audio & MIDI block processing (planar float32 stereo in/out, `frames <= maxBlock`).
    void processAudio(const float* inL, const float* inR, float* outL, float* outR, int frames,
                      const VstMidiNoteEvent* midiEvents, size_t midiCount, double bpm,
                      double beatPos, bool playing);

    /// Sends NoteOff / AllNotesOff across active channels on clip transition.
    void allNotesOff();

    // Parameters & State persistence
    std::vector<VstParamInfo> parameters() const;
    float getParameter(uint32_t id) const;
    void setParameter(uint32_t id, float normalizedValue);

    std::string saveStateBase64() const;
    bool loadStateBase64(const std::string& base64State);

    // Native HWND (Windows) / NSView (macOS) GUI attachment (called on Qt UI thread)
    bool attachEditorToHwnd(void* hwnd, int& outWidth, int& outHeight);
    void detachEditor();
    void editorIdle();

private:
    friend class VstHostManager;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Fast directory scanner for installed VST3 and VST2 plugins on Windows/macOS, plus
/// non-modal native plugin GUI editor window management.
class VstHostManager {
public:
    static VstHostManager& instance();

    /// Scans standard VST3/VST2 folders for the platform (cached after first scan unless `rescan = true`).
    std::vector<VstScannedPlugin> availablePlugins(bool rescan = false);

    /// Opens (or brings to front) a floating Qt dialog hosting the native GUI of `plugin`.
    QDialog* openEditorWindow(const std::shared_ptr<VstPluginInstance>& plugin,
                              const std::string& titlePrefix, QWidget* parent = nullptr,
                              std::function<void()> onClosed = {});
};

} // namespace rona
