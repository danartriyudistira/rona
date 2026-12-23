#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rona::core {

using json = nlohmann::json;

enum class DashboardControlType {
    Rotary,
    FaderX,
    FaderY,
    MatrixButton,
    Piano,
    Text,
};

const char* toString(DashboardControlType type);
DashboardControlType dashboardControlTypeFromString(const std::string& value);

/// Hardware MIDI binding for a dashboard control. Device is empty for "any device";
/// channel is -1 for omni or 0..15. `message` is "cc" or "note".
struct DashboardMidiMapping {
    bool enabled = false;
    std::string device;
    int channel = -1;
    std::string message = "cc";
    int number = 0;
    bool invert = false;

    bool operator==(const DashboardMidiMapping&) const = default;
};

/// One target of a group slider. The control's normalized 0..1 value is scaled to
/// [minimum, maximum] independently per binding, so several parameters can move together
/// with different ranges.
struct DashboardGroupBinding {
    std::string target; ///< stable target path, e.g. "layer.0.opacity" / "comp.master"
    float minimum = 0.0f;
    float maximum = 1.0f;
    std::string curve = "linear"; ///< linear | ease_in | ease_out | ease_in_out

    bool operator==(const DashboardGroupBinding&) const = default;
};

/// One clip cell triggered by a matrix button.
struct DashboardMatrixTarget {
    int layer = 0;
    int column = 0;
    uint64_t clip_id = 0; ///< optional identity for stale-target detection

    bool operator==(const DashboardMatrixTarget&) const = default;
};

/// One button/cell inside a grouped control grid. Matrix Button cells trigger clips;
/// Rotary/Fader cells each carry their own value, bindings and MIDI mapping.
struct DashboardMatrixCell {
    std::string label; ///< optional text shown on the cell (empty = button number)
    std::vector<DashboardMatrixTarget> actions;
    float value = 0.0f; ///< normalized default/value for rotary/fader cells
    DashboardMidiMapping midi;
    std::vector<DashboardGroupBinding> bindings;

    bool operator==(const DashboardMatrixCell&) const = default;
};

/// Settings for the read-only piano keyboard monitor.
struct DashboardPianoSettings {
    int start_note = 48; ///< MIDI note at the left edge (C3)
    int octaves = 4;
    int channel = -1;    ///< -1 = all channels, else 0..15
    std::string device;  ///< empty = any device

    bool operator==(const DashboardPianoSettings&) const = default;
};

struct DashboardControl {
    uint64_t id = 0;
    DashboardControlType type = DashboardControlType::Rotary;
    std::string label = "Control";
    std::string color = "#80FFD2";
    /// Layout rectangle in logical layout units (scaled to fit the panel).
    float x = 40.0f;
    float y = 40.0f;
    float width = 140.0f;
    float height = 140.0f;
    /// Default / displayed value for rotary/fader, normalized 0..1.
    float value = 0.0f;
    bool bipolar = false;
    bool hide_label = false; ///< hide control title and cell labels
    DashboardMidiMapping midi;
    std::vector<DashboardGroupBinding> bindings;
    /// Matrix Button grid dimensions (1x1 = one button; 2x4 = 2 rows x 4 columns).
    int rows = 1;
    int cols = 1;
    /// Row-major cells; always normalized to rows * cols entries.
    std::vector<DashboardMatrixCell> cells;
    DashboardPianoSettings piano;
    /// Free-placed text element (used for labels, titles, notes, etc.).
    std::string text = "Text";
    float font_size = 24.0f;
    std::string text_align = "left"; ///< left | center | right
    bool bold = false;

    bool operator==(const DashboardControl&) const = default;
};

struct DashboardLayout {
    uint64_t id = 1;
    std::string name = "Performance";
    int width = 1600;
    int height = 900;
    std::string background = "#101214";
    int grid = 16;
    bool snap = true;
    std::vector<DashboardControl> controls;

    bool operator==(const DashboardLayout&) const = default;
};

struct DashboardConfig {
    int version = 1;
    std::vector<DashboardLayout> layouts{DashboardLayout{}};
    uint64_t active_layout = 1;
    uint64_t next_layout_id = 2;
    uint64_t next_control_id = 1;

    bool operator==(const DashboardConfig&) const = default;

    DashboardLayout* activeLayout();
    const DashboardLayout* activeLayout() const;
    DashboardLayout* findLayout(uint64_t id);
    const DashboardLayout* findLayout(uint64_t id) const;
    DashboardControl* findControl(uint64_t id);
    const DashboardControl* findControl(uint64_t id) const;
};

/// Repairs ids, ranges and out-of-range fields. Safe to call after loading user JSON.
void normalizeDashboardConfig(DashboardConfig& config);

DashboardConfig dashboardConfigFromJson(const json& value);
json dashboardConfigToJson(const DashboardConfig& config);

/// Stable runtime key for a control cell (control id * 256 + cell index).
inline uint64_t dashboardCellKey(uint64_t controlId, int cellIndex) {
    return controlId * 256ULL +
           static_cast<uint64_t>(cellIndex < 0 ? 0 : (cellIndex > 255 ? 255 : cellIndex));
}

/// Normalized MIDI message matching for the dashboard runtime.
bool dashboardMidiMatches(const DashboardMidiMapping& mapping, int channel0Based,
                          const std::string& messageKind, int number,
                          const std::string& deviceName);

/// Curve + per-binding range mapping for group sliders.
float dashboardApplyCurve(float normalized, const std::string& curve);
float dashboardMapBinding(const DashboardGroupBinding& binding, float normalized);

/// Stable target id for one normalized (0..1) parameter of a composition VST Audio FX.
/// Format: `comp.audiofx.<fxIndex>.param.<paramId>`.
std::string dashboardVstAudioFxParamTarget(int fxIndex, uint32_t paramId);
bool parseDashboardVstAudioFxParamTarget(const std::string& target, int& fxIndex,
                                         uint32_t& paramId);

} // namespace rona::core
