#include "rona/domain/dashboard.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace rona::core {

const char* toString(DashboardControlType type) {
    switch (type) {
        case DashboardControlType::Rotary: return "rotary";
        case DashboardControlType::FaderX: return "fader_x";
        case DashboardControlType::FaderY: return "fader_y";
        case DashboardControlType::MatrixButton: return "matrix_button";
        case DashboardControlType::Piano: return "piano";
        case DashboardControlType::Text: return "text";
    }
    return "rotary";
}

DashboardControlType dashboardControlTypeFromString(const std::string& value) {
    if (value == "fader_x") return DashboardControlType::FaderX;
    if (value == "fader_y") return DashboardControlType::FaderY;
    if (value == "matrix_button") return DashboardControlType::MatrixButton;
    if (value == "piano") return DashboardControlType::Piano;
    if (value == "text") return DashboardControlType::Text;
    return DashboardControlType::Rotary;
}

DashboardLayout* DashboardConfig::activeLayout() {
    if (DashboardLayout* layout = findLayout(active_layout)) return layout;
    return layouts.empty() ? nullptr : &layouts.front();
}

const DashboardLayout* DashboardConfig::activeLayout() const {
    if (const DashboardLayout* layout = findLayout(active_layout)) return layout;
    return layouts.empty() ? nullptr : &layouts.front();
}

DashboardLayout* DashboardConfig::findLayout(uint64_t id) {
    for (DashboardLayout& layout : layouts)
        if (layout.id == id) return &layout;
    return nullptr;
}

const DashboardLayout* DashboardConfig::findLayout(uint64_t id) const {
    for (const DashboardLayout& layout : layouts)
        if (layout.id == id) return &layout;
    return nullptr;
}

DashboardControl* DashboardConfig::findControl(uint64_t id) {
    for (DashboardLayout& layout : layouts)
        for (DashboardControl& control : layout.controls)
            if (control.id == id) return &control;
    return nullptr;
}

const DashboardControl* DashboardConfig::findControl(uint64_t id) const {
    for (const DashboardLayout& layout : layouts)
        for (const DashboardControl& control : layout.controls)
            if (control.id == id) return &control;
    return nullptr;
}

namespace {

template <typename T>
T valueOr(const json& object, const char* key, T fallback) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(key);
    if (it == object.end()) return fallback;
    try {
        return it->get<T>();
    } catch (...) {
        return fallback;
    }
}

DashboardMidiMapping midiFromJson(const json& value) {
    DashboardMidiMapping mapping;
    if (!value.is_object()) return mapping;
    mapping.enabled = valueOr<bool>(value, "enabled", false);
    mapping.device = valueOr<std::string>(value, "device", std::string());
    mapping.channel = std::clamp(valueOr<int>(value, "channel", -1), -1, 15);
    mapping.message = valueOr<std::string>(value, "message", "cc");
    if (mapping.message != "note") mapping.message = "cc";
    mapping.number = std::clamp(valueOr<int>(value, "number", 0), 0, 127);
    mapping.invert = valueOr<bool>(value, "invert", false);
    return mapping;
}

json midiToJson(const DashboardMidiMapping& mapping) {
    return json{{"enabled", mapping.enabled},     {"device", mapping.device},
                {"channel", mapping.channel},     {"message", mapping.message},
                {"number", mapping.number},       {"invert", mapping.invert}};
}

DashboardGroupBinding bindingFromJson(const json& value) {
    DashboardGroupBinding binding;
    if (!value.is_object()) return binding;
    binding.target = valueOr<std::string>(value, "target", std::string());
    binding.minimum = valueOr<float>(value, "min", 0.0f);
    binding.maximum = valueOr<float>(value, "max", 1.0f);
    binding.curve = valueOr<std::string>(value, "curve", "linear");
    if (binding.curve != "ease_in" && binding.curve != "ease_out" &&
        binding.curve != "ease_in_out")
        binding.curve = "linear";
    return binding;
}

json bindingToJson(const DashboardGroupBinding& binding) {
    return json{{"target", binding.target},
                {"min", binding.minimum},
                {"max", binding.maximum},
                {"curve", binding.curve}};
}

DashboardMatrixTarget matrixTargetFromJson(const json& value) {
    DashboardMatrixTarget target;
    if (!value.is_object()) return target;
    target.layer = std::max(0, valueOr<int>(value, "layer", 0));
    target.column = std::max(0, valueOr<int>(value, "column", 0));
    target.clip_id = valueOr<uint64_t>(value, "clip_id", 0);
    return target;
}

json matrixTargetToJson(const DashboardMatrixTarget& target) {
    return json{{"layer", target.layer}, {"column", target.column}, {"clip_id", target.clip_id}};
}

DashboardPianoSettings pianoFromJson(const json& value) {
    DashboardPianoSettings piano;
    if (!value.is_object()) return piano;
    piano.start_note = std::clamp(valueOr<int>(value, "start_note", 48), 0, 127);
    piano.octaves = std::clamp(valueOr<int>(value, "octaves", 4), 1, 8);
    piano.channel = std::clamp(valueOr<int>(value, "channel", -1), -1, 15);
    piano.device = valueOr<std::string>(value, "device", std::string());
    return piano;
}

json pianoToJson(const DashboardPianoSettings& piano) {
    return json{{"start_note", piano.start_note},
                {"octaves", piano.octaves},
                {"channel", piano.channel},
                {"device", piano.device}};
}

DashboardControl controlFromJson(const json& value) {
    DashboardControl control;
    if (!value.is_object()) return control;
    control.id = valueOr<uint64_t>(value, "id", 0);
    control.type = dashboardControlTypeFromString(
        valueOr<std::string>(value, "type", "rotary"));
    control.label = valueOr<std::string>(value, "label", std::string("Control"));
    control.color = valueOr<std::string>(value, "color", std::string("#80FFD2"));
    control.x = valueOr<float>(value, "x", 40.0f);
    control.y = valueOr<float>(value, "y", 40.0f);
    control.width = valueOr<float>(value, "width", 140.0f);
    control.height = valueOr<float>(value, "height", 140.0f);
    control.value = std::clamp(valueOr<float>(value, "value", 0.0f), 0.0f, 1.0f);
    control.bipolar = valueOr<bool>(value, "bipolar", false);
    control.hide_label = valueOr<bool>(value, "hide_label", false);
    if (const auto it = value.find("midi"); it != value.end())
        control.midi = midiFromJson(*it);
    if (const auto it = value.find("bindings"); it != value.end() && it->is_array())
        for (const json& item : *it) control.bindings.push_back(bindingFromJson(item));
    control.rows = std::clamp(valueOr<int>(value, "rows", 1), 1, 8);
    control.cols = std::clamp(valueOr<int>(value, "cols", 1), 1, 8);
    if (const auto it = value.find("cells"); it != value.end() && it->is_array()) {
        for (const json& item : *it) {
            DashboardMatrixCell cell;
            if (item.is_object()) {
                cell.label = valueOr<std::string>(item, "label", std::string());
                cell.value = std::clamp(valueOr<float>(item, "value", 0.0f), 0.0f, 1.0f);
                if (const auto midi = item.find("midi"); midi != item.end())
                    cell.midi = midiFromJson(*midi);
                if (const auto bindings = item.find("bindings");
                    bindings != item.end() && bindings->is_array())
                    for (const json& binding : *bindings)
                        cell.bindings.push_back(bindingFromJson(binding));
                if (const auto actions = item.find("actions");
                    actions != item.end() && actions->is_array())
                    for (const json& action : *actions)
                        cell.actions.push_back(matrixTargetFromJson(action));
            }
            control.cells.push_back(std::move(cell));
        }
    } else if (const auto it = value.find("actions");
               it != value.end() && it->is_array()) {
        // Legacy single-button Matrix Button: actions move into the first cell.
        DashboardMatrixCell first;
        for (const json& action : *it)
            first.actions.push_back(matrixTargetFromJson(action));
        control.cells.push_back(std::move(first));
    }
    if (control.type != DashboardControlType::MatrixButton && control.cells.empty()) {
        // Legacy single Rotary/Fader: control-level fields become the first cell.
        DashboardMatrixCell first;
        first.value = control.value;
        first.midi = control.midi;
        first.bindings = control.bindings;
        control.cells.push_back(std::move(first));
    }
    if (const auto it = value.find("piano"); it != value.end())
        control.piano = pianoFromJson(*it);
    control.text = valueOr<std::string>(value, "text", std::string("Text"));
    control.font_size = std::clamp(valueOr<float>(value, "font_size", 24.0f), 6.0f, 256.0f);
    control.text_align = valueOr<std::string>(value, "text_align", std::string("left"));
    if (control.text_align != "center" && control.text_align != "right")
        control.text_align = "left";
    control.bold = valueOr<bool>(value, "bold", false);
    return control;
}

json controlToJson(const DashboardControl& control) {
    json bindings = json::array();
    for (const DashboardGroupBinding& binding : control.bindings)
        bindings.push_back(bindingToJson(binding));
    json cells = json::array();
    for (const DashboardMatrixCell& cell : control.cells) {
        json actions = json::array();
        for (const DashboardMatrixTarget& action : cell.actions)
            actions.push_back(matrixTargetToJson(action));
        json cellBindings = json::array();
        for (const DashboardGroupBinding& binding : cell.bindings)
            cellBindings.push_back(bindingToJson(binding));
        cells.push_back(json{{"label", cell.label},
                             {"actions", std::move(actions)},
                             {"value", std::clamp(cell.value, 0.0f, 1.0f)},
                             {"midi", midiToJson(cell.midi)},
                             {"bindings", std::move(cellBindings)}});
    }
    return json{{"id", control.id},
                {"type", toString(control.type)},
                {"label", control.label},
                {"color", control.color},
                {"x", control.x},
                {"y", control.y},
                {"width", control.width},
                {"height", control.height},
                {"value", control.value},
                {"bipolar", control.bipolar},
                {"hide_label", control.hide_label},
                {"midi", midiToJson(control.midi)},
                {"bindings", std::move(bindings)},
                {"rows", std::clamp(control.rows, 1, 8)},
                {"cols", std::clamp(control.cols, 1, 8)},
                {"cells", std::move(cells)},
                {"piano", pianoToJson(control.piano)},
                {"text", control.text},
                {"font_size", std::clamp(control.font_size, 6.0f, 256.0f)},
                {"text_align", control.text_align},
                {"bold", control.bold}};
}

DashboardLayout layoutFromJson(const json& value) {
    DashboardLayout layout;
    if (!value.is_object()) return layout;
    layout.id = valueOr<uint64_t>(value, "id", 0);
    layout.name = valueOr<std::string>(value, "name", std::string("Performance"));
    layout.width = std::clamp(valueOr<int>(value, "width", 1600), 320, 7680);
    layout.height = std::clamp(valueOr<int>(value, "height", 900), 180, 4320);
    layout.background = valueOr<std::string>(value, "background", std::string("#101214"));
    layout.grid = std::clamp(valueOr<int>(value, "grid", 16), 1, 256);
    layout.snap = valueOr<bool>(value, "snap", true);
    if (const auto it = value.find("controls"); it != value.end() && it->is_array())
        for (const json& item : *it) layout.controls.push_back(controlFromJson(item));
    return layout;
}

json layoutToJson(const DashboardLayout& layout) {
    json controls = json::array();
    for (const DashboardControl& control : layout.controls)
        controls.push_back(controlToJson(control));
    return json{{"id", layout.id},
                {"name", layout.name},
                {"width", layout.width},
                {"height", layout.height},
                {"background", layout.background},
                {"grid", layout.grid},
                {"snap", layout.snap},
                {"controls", std::move(controls)}};
}

} // namespace

void normalizeDashboardConfig(DashboardConfig& config) {
    if (config.layouts.empty()) config.layouts.push_back(DashboardLayout{});
    if (config.next_layout_id == 0) config.next_layout_id = 1;
    std::set<uint64_t> layoutIds;
    for (DashboardLayout& layout : config.layouts) {
        if (layout.id == 0 || !layoutIds.insert(layout.id).second) {
            layout.id = config.next_layout_id++;
            layoutIds.insert(layout.id);
        }
        if (layout.id >= config.next_layout_id) config.next_layout_id = layout.id + 1;
        layout.width = std::clamp(layout.width, 320, 7680);
        layout.height = std::clamp(layout.height, 180, 4320);
        layout.grid = std::clamp(layout.grid, 1, 256);
        if (layout.name.empty()) layout.name = "Layout";
        if (layout.background.empty()) layout.background = "#101214";
        if (config.next_control_id == 0) config.next_control_id = 1;
        std::set<uint64_t> controlIds;
        for (const DashboardLayout& other : config.layouts) {
            if (&other == &layout) break;
            for (const DashboardControl& control : other.controls)
                controlIds.insert(control.id);
        }
        for (DashboardControl& control : layout.controls) {
            if (control.id == 0 || controlIds.count(control.id)) {
                control.id = config.next_control_id++;
                while (controlIds.count(control.id)) control.id = config.next_control_id++;
            }
            controlIds.insert(control.id);
            if (control.id >= config.next_control_id) config.next_control_id = control.id + 1;
            control.width = std::clamp(control.width, 24.0f, 4000.0f);
            control.height = std::clamp(control.height, 24.0f, 4000.0f);
            control.value = std::clamp(control.value, 0.0f, 1.0f);
            if (control.label.empty()) control.label = "Control";
            if (control.color.empty()) control.color = "#80FFD2";
            control.font_size = std::clamp(control.font_size, 6.0f, 256.0f);
            if (control.text_align != "center" && control.text_align != "right")
                control.text_align = "left";
            control.midi.channel = std::clamp(control.midi.channel, -1, 15);
            control.midi.number = std::clamp(control.midi.number, 0, 127);
            if (control.midi.message != "note") control.midi.message = "cc";
            control.piano.start_note = std::clamp(control.piano.start_note, 0, 127);
            control.piano.octaves = std::clamp(control.piano.octaves, 1, 8);
            control.piano.channel = std::clamp(control.piano.channel, -1, 15);
            control.rows = std::clamp(control.rows, 1, 8);
            control.cols = std::clamp(control.cols, 1, 8);
            const size_t wantedCells = static_cast<size_t>(control.rows * control.cols);
            if (control.cells.empty()) {
                DashboardMatrixCell first;
                first.value = control.value;
                first.midi = control.midi;
                first.bindings = control.bindings;
                control.cells.push_back(std::move(first));
            }
            if (control.cells.size() > wantedCells) control.cells.resize(wantedCells);
            while (control.cells.size() < wantedCells)
                control.cells.push_back(DashboardMatrixCell{});
            for (DashboardMatrixCell& cell : control.cells) {
                cell.value = std::clamp(cell.value, 0.0f, 1.0f);
                cell.midi.channel = std::clamp(cell.midi.channel, -1, 15);
                cell.midi.number = std::clamp(cell.midi.number, 0, 127);
                if (cell.midi.message != "note") cell.midi.message = "cc";
                for (DashboardMatrixTarget& action : cell.actions) {
                    action.layer = std::max(0, action.layer);
                    action.column = std::max(0, action.column);
                }
            }
            if (control.type != DashboardControlType::MatrixButton) {
                // Keep the legacy control-level mirror aligned with cell 0.
                const DashboardMatrixCell& first = control.cells.front();
                control.value = first.value;
                control.midi = first.midi;
                control.bindings = first.bindings;
            }
        }
    }
    if (!config.findLayout(config.active_layout)) {
        config.active_layout = config.layouts.front().id;
    }
}

DashboardConfig dashboardConfigFromJson(const json& value) {
    DashboardConfig config;
    if (!value.is_object()) {
        normalizeDashboardConfig(config);
        return config;
    }
    config.version = valueOr<int>(value, "version", 1);
    config.active_layout = valueOr<uint64_t>(value, "active_layout", 1);
    config.next_layout_id = valueOr<uint64_t>(value, "next_layout_id", 0);
    config.next_control_id = valueOr<uint64_t>(value, "next_control_id", 0);
    if (const auto it = value.find("layouts"); it != value.end() && it->is_array()) {
        config.layouts.clear();
        for (const json& item : *it) config.layouts.push_back(layoutFromJson(item));
    }
    normalizeDashboardConfig(config);
    return config;
}

json dashboardConfigToJson(const DashboardConfig& config) {
    DashboardConfig normalized = config;
    normalizeDashboardConfig(normalized);
    json layouts = json::array();
    for (const DashboardLayout& layout : normalized.layouts)
        layouts.push_back(layoutToJson(layout));
    return json{{"version", normalized.version},
                {"active_layout", normalized.active_layout},
                {"next_layout_id", normalized.next_layout_id},
                {"next_control_id", normalized.next_control_id},
                {"layouts", std::move(layouts)}};
}

bool dashboardMidiMatches(const DashboardMidiMapping& mapping, int channel0Based,
                          const std::string& messageKind, int number,
                          const std::string& deviceName) {
    if (!mapping.enabled) return false;
    if (mapping.channel >= 0 && mapping.channel != channel0Based) return false;
    if (mapping.message != messageKind) return false;
    if (mapping.number != number) return false;
    if (!mapping.device.empty() && mapping.device != deviceName) return false;
    return true;
}

float dashboardApplyCurve(float normalized, const std::string& curve) {
    const float t = std::clamp(normalized, 0.0f, 1.0f);
    if (curve == "ease_in") return t * t;
    if (curve == "ease_out") return 1.0f - (1.0f - t) * (1.0f - t);
    if (curve == "ease_in_out") return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) * 0.5f;
    return t;
}

float dashboardMapBinding(const DashboardGroupBinding& binding, float normalized) {
    const float curved = dashboardApplyCurve(normalized, binding.curve);
    return binding.minimum + (binding.maximum - binding.minimum) * curved;
}

namespace {

bool parseDigitsToken(const std::string& token, uint64_t limit, uint64_t& out) {
    if (token.empty()) return false;
    uint64_t value = 0;
    for (char c : token) {
        if (c < '0' || c > '9') return false;
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (value > (limit - digit) / 10ULL) return false;
        value = value * 10ULL + digit;
    }
    out = value;
    return true;
}

} // namespace

std::string dashboardVstAudioFxParamTarget(int fxIndex, uint32_t paramId) {
    return "comp.audiofx." + std::to_string(std::max(0, fxIndex)) + ".param." +
           std::to_string(paramId);
}

bool parseDashboardVstAudioFxParamTarget(const std::string& target, int& fxIndex,
                                         uint32_t& paramId) {
    constexpr const char* kPrefix = "comp.audiofx.";
    const std::string prefix(kPrefix);
    if (target.rfind(prefix, 0) != 0) return false;
    const std::string rest = target.substr(prefix.size());
    const size_t separator = rest.find(".param.");
    if (separator == std::string::npos) return false;
    const std::string fxToken = rest.substr(0, separator);
    const std::string paramToken = rest.substr(separator + 7);
    uint64_t parsedFx = 0;
    uint64_t parsedParam = 0;
    if (!parseDigitsToken(fxToken, 100000ULL, parsedFx)) return false;
    if (!parseDigitsToken(paramToken, 0xFFFFFFFFULL, parsedParam)) return false;
    fxIndex = static_cast<int>(parsedFx);
    paramId = static_cast<uint32_t>(parsedParam);
    return true;
}

} // namespace rona::core
