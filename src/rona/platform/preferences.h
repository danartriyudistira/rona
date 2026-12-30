#pragma once

#include <map>
#include <string>
#include <vector>

namespace rona {

/// Global, machine-local settings. Project data stays in the project file; this file only
/// holds things that belong to the installation (audio device, video output, link settings).
struct AudioPreferences {
    /// "obs" keeps the existing OBS/WASAPI monitoring path; "asio" selects the optional
    /// native Steinberg backend when a matching driver is available.
    std::string backend = "obs";
    std::string monitorDeviceId;
    std::string monitorDeviceName;
    std::string asioDeviceName;
    int asioSampleRate = 48000;
    int asioBufferFrames = 512;
    std::vector<int> asioInputChannels;
    std::vector<int> asioOutputChannels;
    int asioMasterOutputPair = 0;
    std::string inputDeviceId;
    std::string inputDeviceName;
    /// Audio-input sources are not monitored by default (feedback protection).
    bool monitorInputs = false;
};

/// Video output sharing. Spout2 is optional at build time; the preference persists either way.
struct VideoPreferences {
    /// RONA Stage Mapping (Advanced Display / standalone) shared-memory output.
    bool stageOutputEnabled = false;
    bool spoutEnabled = false;
    std::string spoutSenderName = "Rona Output";
    /// Enables the standalone 3D engine and the Node Editor 3D modules. Disabling hides
    /// the 3D palette group and makes render3d a transparent no-op without breaking graphs.
    bool enable3D = true;
};

/// MIDI DAW foundation toggle: when off, MIDI clips, layer instruments (internal synth/VST)
/// and DAW MIDI/instrument node modules are deactivated. Video, audio FX and 3D keep working.
/// Disabled by default; enable from Preferences > Features.
struct DawPreferences {
    bool enabled = false;
};

/// Timeline Editor toggle: when off, the Timeline dock/menu and Timeline/MCP transport
/// commands are disabled (Session grid, layers and clips keep working). Runtime toggle from
/// Preferences > Features; stored in preferences.json (machine-local). Disabled by default.
struct TimelinePreferences {
    bool editorEnabled = false;
};

/// Node Editor toggle: when off, the Node Editor window and its authoring entry points
/// (Open/Edit Nodes, Convert to Node, Node Editor buttons) are disabled. Runtime ClipGraph
/// rendering for media/MIDI clips keeps working from saved projects. Stored machine-local.
struct NodeEditorPreferences {
    bool enabled = true;
};

/// RONA-as-master Resolume Link settings (machine-local, not stored in the project).
struct ResolumePreferences {
    std::string host = "127.0.0.1";
    int oscPort = 7000;
    int webPort = 8080;
    int fallbackLayers = 16;
    int fallbackColumns = 16;
    bool linkTriggers = true;
    bool linkBpm = true;
    bool clearUnused = true;
    bool takeOverOnConnect = true;
    bool enabled = false;
};

class Preferences {
public:
    static Preferences& instance();

    /// Reads `preferences.json`; missing or invalid files keep the defaults.
    void load();
    /// Writes atomically; returns false when the file cannot be replaced.
    bool save() const;

    int version = 2;
    std::string theme = "rona_monochrome";
    /// Set after the bundled Rona Demo V020 project was opened automatically on first run,
    /// so later launches start from a clean project instead of re-opening the demo.
    bool defaultProjectOpened = false;
    AudioPreferences audio;
    VideoPreferences video;
    DawPreferences daw;
    TimelinePreferences timeline;
    NodeEditorPreferences nodeEditor;
    ResolumePreferences resolume;

    static std::string filePath();
};

} // namespace rona
