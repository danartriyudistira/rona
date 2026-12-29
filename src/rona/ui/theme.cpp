#include "rona/domain/platform_sources.h"
#include "rona/ui/theme.h"
#include "rona/ui/resolume_theme.h"
#include "rona/platform/atomic_file.h"
#include "rona/platform/paths.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHash>
#include <QPalette>
#include <QScreen>
#include <QStandardPaths>
#include <QVariant>
#include <QWidget>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string_view>

#include <nlohmann/json.hpp>

namespace rona::ui {

namespace resolume {
const char* kWindow = "#0C0C0D";
const char* kPanel = "#121213";
const char* kPanelHeader = "#171719";
const char* kPanelHeaderSelected = "#202023";
const char* kPanelHeaderText = "#D8D8DC";
const char* kBorder = "#28282C";

const char* kSection = "#222226";
const char* kSectionHover = "#2B2B30";
const char* kSectionText = "#DFDFE4";
const char* kSectionBorder = "#323237";

const char* kEffect = "#52525A";
const char* kEffectHover = "#64646E";
const char* kEffectOff = "#2C2C30";
const char* kEffectText = "#0C0C0E";
const char* kEffectButton = "#323238";
const char* kEffectButtonText = "#E6E6EC";

const char* kRow = "#121213";
const char* kRowAlt = "#161618";
const char* kLabel = "#8E8E94";
const char* kValue = "#C4C4CA";
const char* kHint = "#5E5E64";
} // namespace resolume

namespace {

struct ThemePalette {
    const char* id;
    const char* name;

    // Main application stylesheet surfaces
    const char* textMain;
    const char* windowBg;
    const char* toolbarBg;
    const char* toolbarBorder;
    const char* labelMuted;
    const char* controlBg;
    const char* controlBorder;
    const char* controlHover;
    const char* tabPaneBg;
    const char* tabSelectedBg;
    const char* tabSelectedText;
    const char* accent;
    const char* accentHover;
    const char* accentAlpha;
    const char* accentDisabled;
    const char* textOnAccent;

    // Resolume inspector tokens
    const char* resWindow;
    const char* resPanel;
    const char* resPanelHeader;
    const char* resPanelHeaderSelected;
    const char* resPanelHeaderText;
    const char* resBorder;
    const char* resSection;
    const char* resSectionHover;
    const char* resSectionText;
    const char* resSectionBorder;
    const char* resEffect;
    const char* resEffectHover;
    const char* resEffectOff;
    const char* resEffectText;
    const char* resEffectButton;
    const char* resEffectButtonText;
    const char* resRow;
    const char* resRowAlt;
    const char* resLabel;
    const char* resValue;
    const char* resHint;

    // Grid & fader custom-paint tokens
    const char* bgMenu;
    const char* bgPanel;
    const char* bgGrid;
    const char* bgCell;
    const char* bgMonitor;
    const char* bgMonitorFooter;
    const char* bgHeaderTrigger;
    const char* lineEdge;
    const char* lineSubtle;
    const char* divider;
    const char* preview;
    const char* queue;
    const char* error;
    const char* textPrimary;
    const char* textDim;
    const char* textMuted;
    const char* faderTrack;
    const char* faderMaster;
    const char* faderMasterLow;
    const char* faderAudio;
    const char* faderVideo;
};

constexpr ThemePalette kThemes[] = {
    // 1. Rona Monochrome (Default — pure monochrome grayscale hierarchy)
    {
        "rona_monochrome",
        "Rona Monochrome",
        "#E4E4E8", "#121213", "#18181A", "#28282C", "#8E8E94",
        "#1E1E21", "#303035", "#2A2A2E", "#151517", "#28282C", "#FFFFFF",
        "#E8E8EC", "#FFFFFF", "#E8E8EC22", "#6E6E74", "#101012",
        "#0C0C0D", "#121213", "#171719", "#202023", "#D8D8DC", "#28282C",
        "#222226", "#2B2B30", "#DFDFE4", "#323237",
        "#52525A", "#64646E", "#2C2C30", "#0C0C0E", "#323238", "#E6E6EC",
        "#121213", "#161618", "#8E8E94", "#C4C4CA", "#5E5E64",
        "#323236", "#28282C", "#36363A", "#171719", "#121213", "#262629", "#27272A",
        "#161618", "#3A3A3F", "#6E6E76",
        "#A8A8B2", "#D8D8E0", "#9E4A42",
        "#FFFFFF", "#C8C8CE", "#6E6E74",
        "#222225", "#3E3E44", "#686870", "#72727A", "#9A9AA4",
    },
    // 2. Resolume Arena (Exact measured Resolume Arena 7.28 reference palette)
    {
        "resolume_arena",
        "Resolume Arena",
        "#D8D8D8", "#141414", "#1A1A1C", "#28282B", "#8E8E93",
        "#1E1E1E", "#2E2E2E", "#2A2A2A", "#171717", "#1E2B25", "#E8FFF8",
        "#80FFD2", "#B6FFEC", "#80FFD222", "#4D997E", "#0F1D18",
        "#0D0D0D", "#141414", "#171717", "#1D1D1D", "#C9C9C9", "#262626",
        "#1E3A2E", "#254838", "#A9D6BE", "#2C4C3C",
        "#3C7457", "#478A67", "#2A3A31", "#07120C", "#24452F", "#CFEADB",
        "#141414", "#171717", "#8E8E93", "#B8C0C4", "#5E5E5E",
        "#343434", "#2C2C2C", "#3A3A39", "#191817", "#151514", "#2A2A2A", "#292929",
        "#181716", "#3A3B3F", "#925372",
        "#C22596", "#FF9F0A", "#C35839",
        "#FFFFFF", "#C8C8C8", "#6E6E73",
        "#252525", "#3A3A39", "#C35839", "#925372", "#4D8C75",
    },
    // 2. TouchDesigner Dark (Cool slate + cyan-blue accent)
    {
        "touchdesigner",
        "TouchDesigner Dark",
        "#DCE2EA", "#111418", "#161A20", "#252B33", "#8A94A2",
        "#1B2027", "#2C3440", "#262E38", "#14181D", "#182836", "#E8F6FF",
        "#4DB8FF", "#8AD2FF", "#4DB8FF22", "#3578A6", "#091824",
        "#0A0C0F", "#111418", "#15191F", "#1C222A", "#C8D2DC", "#242B34",
        "#1A2D3E", "#213A50", "#A6CBE8", "#28445C",
        "#2E6288", "#3875A1", "#243542", "#07121A", "#1D3E57", "#CDE6F8",
        "#111418", "#15191F", "#8A94A2", "#B8C6D4", "#5A6472",
        "#2C333D", "#242A32", "#303742", "#16191E", "#101317", "#222830", "#222730",
        "#14171C", "#363E4A", "#8C5478",
        "#D438A8", "#FFA726", "#D9534F",
        "#FFFFFF", "#C4CED8", "#6B7582",
        "#1E232A", "#303742", "#D9534F", "#9A547C", "#3D809E",
    },
    // 3. Ableton Live Slate (Neutral studio graphite + warm amber accent)
    {
        "ableton_slate",
        "Ableton Live Slate",
        "#E0E0E2", "#18181A", "#1F1F22", "#2E2E33", "#9898A0",
        "#242428", "#36363C", "#2F2F35", "#1B1B1E", "#2E2416", "#FFF5E6",
        "#FF9F1C", "#FFBE5C", "#FF9F1C22", "#A86812", "#1F1202",
        "#101012", "#18181A", "#1C1C20", "#242429", "#D2D2D6", "#2C2C32",
        "#362818", "#45331E", "#E6C69E", "#4F3B22",
        "#8C6228", "#A37330", "#3D3326", "#170E03", "#593D17", "#F5DEC0",
        "#18181A", "#1C1C20", "#9898A0", "#C8C8CE", "#66666E",
        "#38383E", "#2E2E34", "#3E3E44", "#1C1C20", "#141416", "#2A2A30", "#2A2A30",
        "#18181B", "#42424A", "#4EA8DE",
        "#E05297", "#FFCA3A", "#D9534F",
        "#FFFFFF", "#CFCFD4", "#76767E",
        "#242428", "#3E3E44", "#D9534F", "#4E88B8", "#C87A28",
    },
    // 4. Cyberpunk Neon (Midnight club purple + hot magenta & electric cyan)
    {
        "cyberpunk_neon",
        "Cyberpunk Neon",
        "#E6DCF2", "#0D0B14", "#14111F", "#28213D", "#9588B0",
        "#1A1628", "#322A4D", "#251F38", "#110E1A", "#2E142C", "#FFE8F5",
        "#FF2E93", "#FF70B5", "#FF2E9324", "#A31D5E", "#1F0310",
        "#08070C", "#0D0B14", "#120F1C", "#1B162A", "#D6CAE8", "#261F3B",
        "#331530", "#421B3E", "#F0B4D8", "#4D2048",
        "#7D2468", "#942B7B", "#332036", "#140410", "#4F1541", "#FAD2EE",
        "#0D0B14", "#120F1C", "#9588B0", "#CDBFE0", "#615678",
        "#2E2742", "#241E36", "#332B4A", "#141020", "#0B0912", "#211B30", "#221C33",
        "#120E1C", "#3D3458", "#00D2FF",
        "#00F0FF", "#FFB800", "#FF3B5C",
        "#FFFFFF", "#D2C6E6", "#73668C",
        "#1A1528", "#332B4A", "#FF3B5C", "#0099CC", "#CC2475",
    },
    // 5. Carbon Mono OLED (Pitch-black stage booth + ice cyan accent)
    {
        "carbon_oled",
        "Carbon Mono (OLED)",
        "#D4D8DC", "#070708", "#0D0E10", "#1E2024", "#7E848C",
        "#121316", "#23262B", "#1B1D22", "#0A0B0D", "#122428", "#E8FCFF",
        "#5CE1E6", "#96F0F3", "#5CE1E622", "#398E91", "#061A1C",
        "#040405", "#070708", "#0C0D0F", "#131518", "#C2C7CC", "#1C1E22",
        "#14262A", "#1A3238", "#A3D9DE", "#213E45",
        "#2A5E66", "#33727C", "#1C292B", "#051214", "#193A40", "#CBEFF2",
        "#070708", "#0C0D0F", "#7E848C", "#B0B8C0", "#50555C",
        "#24272C", "#1B1D21", "#282B30", "#0E0F12", "#060607", "#181A1E", "#181A1E",
        "#0C0D0F", "#2E3238", "#6C5CE7",
        "#A29BFE", "#FDCB6E", "#E17055",
        "#FFFFFF", "#BFC5CC", "#636870",
        "#141619", "#282B30", "#E17055", "#5F50C4", "#388E94",
    },
    // 6. Daylight Studio (Brighter studio console graphite + emerald cyan)
    {
        "daylight_studio",
        "Daylight Studio",
        "#F0F2F5", "#22252A", "#2A2E35", "#3C424C", "#A8B0BC",
        "#30353D", "#454C58", "#3A404A", "#262A30", "#1F3B34", "#EFFFFA",
        "#38E5B5", "#75F0CD", "#38E5B524", "#259677", "#081C16",
        "#1A1D21", "#22252A", "#282C33", "#31363F", "#DCE2EA", "#3A404A",
        "#234238", "#2B5245", "#BCE8D8", "#335E50",
        "#3B7D66", "#469479", "#32423D", "#081712", "#265243", "#D8F5EB",
        "#22252A", "#272B31", "#A8B0BC", "#D0D7E0", "#78808C",
        "#424752", "#373C45", "#484E5A", "#262930", "#1D2025", "#353A42", "#353A42",
        "#22252B", "#525866", "#A25C82",
        "#D938A6", "#FFAA1D", "#D95B3D",
        "#FFFFFF", "#D8DEE6", "#8A929E",
        "#30343C", "#484E5A", "#D95B3D", "#A25C82", "#478F78",
    },
};

using ThemeFieldPtr = const char* ThemePalette::*;

struct ThemeRoleDef {
    const char* key;
    const char* label;
    std::vector<ThemeFieldPtr> fields;
};

const std::vector<ThemeRoleDef>& themeRoleDefs() {
    static const std::vector<ThemeRoleDef> roles = {
        {"window", "Window background",
         {&ThemePalette::windowBg, &ThemePalette::resWindow}},
        {"panel", "Panel background",
         {&ThemePalette::tabPaneBg, &ThemePalette::resPanel, &ThemePalette::bgPanel,
          &ThemePalette::bgGrid}},
        {"header", "Header / toolbar",
         {&ThemePalette::toolbarBg, &ThemePalette::resPanelHeader, &ThemePalette::bgMenu,
          &ThemePalette::bgMonitorFooter}},
        {"headerSelected", "Active tab / header",
         {&ThemePalette::tabSelectedBg, &ThemePalette::resPanelHeaderSelected}},
        {"section", "Section background", {&ThemePalette::resSection}},
        {"control", "Control background", {&ThemePalette::controlBg}},
        {"controlBorder", "Control border", {&ThemePalette::controlBorder}},
        {"controlHover", "Control hover", {&ThemePalette::controlHover}},
        {"border", "Borders / dividers",
         {&ThemePalette::toolbarBorder, &ThemePalette::resBorder,
          &ThemePalette::resSectionBorder, &ThemePalette::lineEdge,
          &ThemePalette::lineSubtle, &ThemePalette::divider}},
        {"cell", "Clip cell background",
         {&ThemePalette::resRowAlt, &ThemePalette::bgCell, &ThemePalette::bgHeaderTrigger}},
        {"row", "Row background", {&ThemePalette::resRow}},
        {"text", "Primary text", {&ThemePalette::textMain, &ThemePalette::textPrimary}},
        {"textDim", "Secondary text",
         {&ThemePalette::labelMuted, &ThemePalette::resLabel, &ThemePalette::textDim}},
        {"textMuted", "Muted hint text",
         {&ThemePalette::resHint, &ThemePalette::textMuted}},
        {"textValue", "Value text", {&ThemePalette::resValue}},
        {"headerText", "Header text", {&ThemePalette::resPanelHeaderText}},
        {"sectionText", "Section text", {&ThemePalette::resSectionText}},
        {"textOnAccent", "Text on accent",
         {&ThemePalette::textOnAccent, &ThemePalette::tabSelectedText}},
        {"accent", "Accent", {&ThemePalette::accent}},
        {"accentHover", "Accent hover", {&ThemePalette::accentHover}},
        {"preview", "Preview marker", {&ThemePalette::preview}},
        {"queue", "Queue marker", {&ThemePalette::queue}},
        {"error", "Error marker", {&ThemePalette::error}},
        {"faderTrack", "Fader track", {&ThemePalette::faderTrack}},
        {"faderMaster", "Fader master", {&ThemePalette::faderMaster}},
        {"faderAudio", "Fader audio", {&ThemePalette::faderAudio}},
        {"faderVideo", "Fader video", {&ThemePalette::faderVideo}},
    };
    return roles;
}

struct CustomThemeRecord {
    std::string id;
    std::string name;
    std::string baseId;
    std::map<std::string, std::string> colors;
};

struct CustomThemeRuntime {
    CustomThemeRecord record;
    ThemePalette palette{};
    std::deque<std::string> storage;
};

const ThemePalette* g_activeTheme = &kThemes[0];
uint64_t g_themeRevision = 0;
QHash<QString, QString> g_themedCssCache;
bool g_fontsLoaded = false;
bool g_customThemesLoaded = false;
std::vector<CustomThemeRecord> g_customRecords;
std::vector<std::unique_ptr<CustomThemeRuntime>> g_customRuntime;
std::vector<ThemeInfo> g_themeInfos;

std::filesystem::path customThemesPath() {
    return std::filesystem::path(Paths::settingsDir().toStdString()) / "themes.json";
}

const ThemePalette& findBuiltinPalette(const std::string& id) {
    const QByteArray utf8 = QString::fromStdString(id).trimmed().toUtf8();
    for (const ThemePalette& p : kThemes) {
        if (utf8.compare(p.id, Qt::CaseInsensitive) == 0 ||
            utf8.compare(p.name, Qt::CaseInsensitive) == 0) {
            return p;
        }
    }
    return kThemes[0];
}

const ThemePalette& findPaletteNoLoad(const std::string& id) {
    const QByteArray utf8 = QString::fromStdString(id).trimmed().toUtf8();
    for (const ThemePalette& p : kThemes) {
        if (utf8.compare(p.id, Qt::CaseInsensitive) == 0 ||
            utf8.compare(p.name, Qt::CaseInsensitive) == 0) {
            return p;
        }
    }
    for (const auto& rt : g_customRuntime) {
        if (!rt) continue;
        if (utf8.compare(rt->record.id.c_str(), Qt::CaseInsensitive) == 0 ||
            utf8.compare(rt->record.name.c_str(), Qt::CaseInsensitive) == 0) {
            return rt->palette;
        }
    }
    return kThemes[0];
}

std::string normalizeHexColor(const std::string& raw) {
    const QColor c(QString::fromStdString(raw).trimmed());
    if (!c.isValid()) return {};
    return c.name(QColor::HexRgb).toUpper().toStdString();
}

std::unique_ptr<CustomThemeRuntime> buildCustomRuntime(const CustomThemeRecord& record) {
    auto rt = std::make_unique<CustomThemeRuntime>();
    rt->record = record;
    rt->palette = findBuiltinPalette(record.baseId);
    rt->palette.id = rt->record.id.c_str();
    rt->palette.name = rt->record.name.c_str();
    auto intern = [&](std::string text) -> const char* {
        rt->storage.push_back(std::move(text));
        return rt->storage.back().c_str();
    };
    for (const ThemeRoleDef& role : themeRoleDefs()) {
        const auto it = record.colors.find(role.key);
        if (it == record.colors.end()) continue;
        const std::string hex = normalizeHexColor(it->second);
        if (hex.empty()) continue;
        for (ThemeFieldPtr field : role.fields) rt->palette.*field = intern(hex);
        if (std::string_view(role.key) == "accent")
            rt->palette.accentAlpha = intern(hex + "22");
    }
    return rt;
}

void rebuildThemeRuntime(const std::string& preferActiveId) {
    g_customRuntime.clear();
    g_customRuntime.reserve(g_customRecords.size());
    for (const CustomThemeRecord& record : g_customRecords)
        g_customRuntime.push_back(buildCustomRuntime(record));
    g_themeInfos.clear();
    for (const ThemePalette& p : kThemes)
        g_themeInfos.push_back(ThemeInfo{p.id, p.name, p.accent});
    for (const auto& rt : g_customRuntime) {
        g_themeInfos.push_back(ThemeInfo{rt->record.id.c_str(), rt->record.name.c_str(),
                                         rt->palette.accent});
    }
    g_activeTheme = &findPaletteNoLoad(preferActiveId);
}

bool saveCustomThemesFile(std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path path = customThemesPath();
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        error = "Cannot create settings directory: " + ec.message();
        return false;
    }
    nlohmann::json root = nlohmann::json::object();
    root["version"] = 1;
    nlohmann::json themes = nlohmann::json::array();
    for (const CustomThemeRecord& rec : g_customRecords) {
        nlohmann::json colors = nlohmann::json::object();
        for (const auto& [key, value] : rec.colors) colors[key] = value;
        themes.push_back(nlohmann::json{{"id", rec.id},
                                        {"name", rec.name},
                                        {"base", rec.baseId},
                                        {"colors", std::move(colors)}});
    }
    root["themes"] = std::move(themes);
    const fs::path temp = fs::path(path.string() + ".tmp");
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "Cannot write " + temp.string();
            return false;
        }
        out << root.dump(2) << '\n';
        out.flush();
        if (!out) {
            error = "Write error for " + temp.string();
            return false;
        }
    }
    if (!replaceFilePreservingOld(temp, path, ec)) {
        error = "Cannot replace themes.json: " + ec.message();
        std::error_code cleanupEc;
        fs::remove(temp, cleanupEc);
        return false;
    }
    return true;
}

bool isBuiltinThemeId(const std::string& id) {
    for (const ThemePalette& p : kThemes) {
        if (id == p.id) return true;
    }
    return false;
}

std::string makeUniqueCustomId(const std::string& name) {
    std::string slug;
    for (unsigned char c : name) {
        if (std::isalnum(c)) {
            slug.push_back(static_cast<char>(std::tolower(c)));
        } else if (!slug.empty() && slug.back() != '_') {
            slug.push_back('_');
        }
    }
    while (!slug.empty() && slug.back() == '_') slug.pop_back();
    if (slug.empty()) slug = "theme";
    if (slug.size() > 28) slug.resize(28);
    std::string base = "custom_" + slug;
    std::string candidate = base;
    int suffix = 2;
    auto exists = [&](const std::string& id) {
        if (isBuiltinThemeId(id)) return true;
        for (const CustomThemeRecord& rec : g_customRecords) {
            if (rec.id == id) return true;
        }
        return false;
    };
    while (exists(candidate)) {
        candidate = base + "_" + std::to_string(suffix++);
    }
    return candidate;
}

void ensureCustomThemesLoaded() {
    if (g_customThemesLoaded) return;
    g_customThemesLoaded = true;
    const std::string activeId =
        g_activeTheme ? std::string(g_activeTheme->id) : std::string("rona_monochrome");
    g_customRecords.clear();
    const std::filesystem::path path = customThemesPath();
    std::ifstream input(path, std::ios::binary);
    if (input) {
        try {
            nlohmann::json root;
            input >> root;
            if (root.is_object()) {
                const auto themesIt = root.find("themes");
                if (themesIt != root.end() && themesIt->is_array()) {
                    for (const nlohmann::json& item : *themesIt) {
                        if (!item.is_object()) continue;
                        CustomThemeRecord rec;
                        const auto idIt = item.find("id");
                        const auto nameIt = item.find("name");
                        const auto baseIt = item.find("base");
                        if (idIt == item.end() || !idIt->is_string()) continue;
                        if (nameIt == item.end() || !nameIt->is_string()) continue;
                        rec.id = idIt->get<std::string>();
                        rec.name = nameIt->get<std::string>();
                        rec.baseId = baseIt != item.end() && baseIt->is_string()
                                         ? baseIt->get<std::string>()
                                         : std::string("rona_monochrome");
                        if (rec.id.empty() || rec.name.empty() ||
                            isBuiltinThemeId(rec.id))
                            continue;
                        bool duplicate = false;
                        for (const CustomThemeRecord& existing : g_customRecords)
                            duplicate = duplicate || existing.id == rec.id;
                        if (duplicate) continue;
                        if (const auto colorsIt = item.find("colors");
                            colorsIt != item.end() && colorsIt->is_object()) {
                            for (const ThemeRoleDef& role : themeRoleDefs()) {
                                const auto cit = colorsIt->find(role.key);
                                if (cit == colorsIt->end() || !cit->is_string()) continue;
                                const std::string hex =
                                    normalizeHexColor(cit->get<std::string>());
                                if (!hex.empty()) rec.colors[role.key] = hex;
                            }
                        }
                        if (rec.colors.empty()) continue;
                        g_customRecords.push_back(std::move(rec));
                    }
                }
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "rona: themes.json load failed: %s\n", error.what());
        }
    }
    rebuildThemeRuntime(activeId);
}

const ThemePalette& findPalette(const QString& id) {
    ensureCustomThemesLoaded();
    const QByteArray utf8 = id.trimmed().toUtf8();
    for (const ThemePalette& p : kThemes) {
        if (utf8.compare(p.id, Qt::CaseInsensitive) == 0 ||
            utf8.compare(p.name, Qt::CaseInsensitive) == 0) {
            return p;
        }
    }
    for (const auto& rt : g_customRuntime) {
        if (!rt) continue;
        if (utf8.compare(rt->record.id.c_str(), Qt::CaseInsensitive) == 0 ||
            utf8.compare(rt->record.name.c_str(), Qt::CaseInsensitive) == 0) {
            return rt->palette;
        }
    }
    return kThemes[0];
}

void syncResolumeTokens(const ThemePalette& p) {
    ++g_themeRevision;
    g_themedCssCache.clear();
    resolume::kWindow = p.resWindow;
    resolume::kPanel = p.resPanel;
    resolume::kPanelHeader = p.resPanelHeader;
    resolume::kPanelHeaderSelected = p.resPanelHeaderSelected;
    resolume::kPanelHeaderText = p.resPanelHeaderText;
    resolume::kBorder = p.resBorder;
    resolume::kSection = p.resSection;
    resolume::kSectionHover = p.resSectionHover;
    resolume::kSectionText = p.resSectionText;
    resolume::kSectionBorder = p.resSectionBorder;
    resolume::kEffect = p.resEffect;
    resolume::kEffectHover = p.resEffectHover;
    resolume::kEffectOff = p.resEffectOff;
    resolume::kEffectText = p.resEffectText;
    resolume::kEffectButton = p.resEffectButton;
    resolume::kEffectButtonText = p.resEffectButtonText;
    resolume::kRow = p.resRow;
    resolume::kRowAlt = p.resRowAlt;
    resolume::kLabel = p.resLabel;
    resolume::kValue = p.resValue;
    resolume::kHint = p.resHint;
}

QString buildStyleSheet(const ThemePalette& p) {
    QString css = QStringLiteral(R"(
QWidget { color: %1; }
QMainWindow, QDialog { background: %2; }
QMenuBar { background: %3; color: %1; border-bottom: 1px solid %4; }
QMenuBar::item { background: transparent; padding: 4px 10px; }
QMenuBar::item:hover { background: %8; color: %1; }
QMenuBar::item:selected { background: %8; color: %12; }
QMenuBar::item:pressed { background: %14; color: %12; }
QToolBar { background: %3; border: none; border-bottom: 1px solid %4; spacing: 6px; padding: 4px 8px; }
QToolBar QLabel { color: %5; }
QToolBar#ronaHeaderToolBar QToolButton {
    background: %6; border: 1px solid %7; border-radius: 3px; padding: 0;
    color: %1; min-height: 22px;
}
QToolBar#ronaHeaderToolBar QToolButton:hover { background: %8; border-color: %12; color: %1; }
QToolBar#ronaHeaderToolBar QToolButton:focus { border-color: %12; }
QToolBar#ronaHeaderToolBar QToolButton:checked {
    background: %12; border-color: %12; color: %15; font-weight: 700;
}
QToolBar#ronaHeaderToolBar QToolButton:checked:hover { background: %13; border-color: %13; }
QToolBar#ronaHeaderToolBar QToolButton:pressed,
QToolBar#ronaHeaderToolBar QToolButton:checked:pressed {
    background: %14; border-color: %12; color: %12;
}
QToolBar#ronaHeaderToolBar QToolButton:disabled {
    background: transparent; color: %5; border-color: %4;
}
QToolBar#ronaHeaderToolBar QPushButton { padding: 3px 8px; }
QToolBar#ronaHeaderToolBar QPushButton:hover { background: %8; border-color: %12; }
QToolBar#ronaHeaderToolBar QPushButton:pressed { background: %14; border-color: %12; color: %12; }
QToolBar#ronaHeaderToolBar QPushButton:checked {
    background: %12; border-color: %12; color: %15; font-weight: 700;
}
QToolBar#ronaHeaderToolBar QPushButton:checked:hover { background: %13; border-color: %13; }
QToolBar#ronaHeaderToolBar QPushButton:disabled { color: %5; border-color: %4; }
QDockWidget { color: %5; }
QDockWidget::title { background: %3; padding: 4px 8px; border-bottom: 1px solid %4; }
QDockWidget::close-button, QDockWidget::float-button { background: transparent; border: none; }
QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: %8; }
QMainWindow::separator { background: %2; width: 4px; height: 4px; }
QMainWindow::separator:hover { background: %12; }
QStatusBar { background: %3; color: %5; border-top: 1px solid %4; }
QStatusBar QLabel { color: %5; }
QPushButton { background: %6; border: 1px solid %7; border-radius: 3px; padding: 3px 8px; }
QPushButton:hover { background: %8; border-color: %12; }
QPushButton:pressed { background: %4; }
QPushButton:checked { border-color: %12; color: %12; background: %14; }
QPushButton:disabled { color: %5; border-color: %4; }
QComboBox, QDoubleSpinBox, QSpinBox, QLineEdit {
    background: %6; border: 1px solid %7; border-radius: 3px; padding: 2px 6px;
    selection-background-color: %12; selection-color: %15;
}
QComboBox:hover, QDoubleSpinBox:hover, QSpinBox:hover, QLineEdit:hover { border-color: %12; }
QComboBox:focus, QDoubleSpinBox:focus, QSpinBox:focus, QLineEdit:focus { border-color: %12; }
QComboBox:on { background: %8; border-color: %12; }
QComboBox QAbstractItemView { background: %6; border: 1px solid %7; selection-background-color: %8; padding: 2px; }
QComboBox QAbstractItemView::item { padding: 4px 8px; min-height: 18px; }
QSlider { background: transparent; min-height: 20px; }
QSlider::groove:horizontal { height: 20px; background: %2; border: none; border-radius: 4px; }
QSlider::sub-page:horizontal { background: %8; border-radius: 4px; }
QSlider::add-page:horizontal { background: %2; border-radius: 4px; }
QSlider::handle:horizontal { width: 3px; margin: 1px 0; border: none; border-radius: 1px; background: %12; }
QSlider::handle:horizontal:hover { background: %13; }
QSlider::handle:horizontal:disabled { background: %7; }
QSlider::groove:vertical { width: 20px; background: %2; border: none; border-radius: 4px; }
QSlider::sub-page:vertical { background: %2; border-radius: 4px; }
QSlider::add-page:vertical { background: %8; border-radius: 4px; }
QSlider::handle:vertical { height: 3px; margin: 0 1px; border: none; border-radius: 1px; background: %12; }
QSlider::handle:vertical:hover { background: %13; }
QSlider::handle:vertical:disabled { background: %7; }
QTabWidget::pane { background: %9; border: 1px solid %4; top: -1px; }
QTabBar::tab { background: %2; color: %5; padding: 5px 12px; border: 1px solid %4; border-bottom: none; }
QTabBar::tab:selected { background: %10; color: %11; border-top: 2px solid %12; }
QTabBar::tab:hover { background: %8; }
QMenu { background: %3; border: 1px solid %7; color: %1; }
QMenu::item { padding: 5px 22px; }
QMenu::item:selected { background: %8; color: %12; }
QMenu::separator { height: 1px; background: %4; margin: 4px 8px; }
QToolTip { background: %3; color: %1; border: 1px solid %7; padding: 3px; }
QScrollBar:vertical { background: %2; width: 10px; }
QScrollBar::handle:vertical { background: %7; border-radius: 5px; min-height: 24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
)");
    css = css.arg(QLatin1String(p.textMain),
                  QLatin1String(p.windowBg),
                  QLatin1String(p.toolbarBg),
                  QLatin1String(p.toolbarBorder),
                  QLatin1String(p.labelMuted),
                  QLatin1String(p.controlBg),
                  QLatin1String(p.controlBorder),
                  QLatin1String(p.controlHover),
                  QLatin1String(p.tabPaneBg));
    css = css.arg(QLatin1String(p.tabSelectedBg),
                  QLatin1String(p.tabSelectedText),
                  QLatin1String(p.accent),
                  QLatin1String(p.accentHover),
                  QLatin1String(p.accentAlpha),
                  QLatin1String(p.textOnAccent));
    return css;
}

QString executableDir() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n == MAX_PATH) return QStringLiteral(".");
    return QString::fromStdWString(std::filesystem::path(buf).parent_path().wstring());
#else
    return QStringLiteral(".");
#endif
}

QString loadedFontFamily; // Inter, when it loaded
QString loadedBrandFamily;

void enableTabular(QFont& font) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    font.setFeature(QFont::Tag("tnum"), 1);
#endif
}

} // namespace

// Qt gives combo popups the same width as the closed combo, which clips long labels in
// narrow panels (instrument / effect / node dropdowns). Watch every popup view as it is
// shown and grow it to fit the longest item, capped to the screen width.
class ComboPopupFitter final : public QObject {
public:
    explicit ComboPopupFitter(QObject* parent) : QObject(parent) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Polish) {
            if (auto* combo = qobject_cast<QComboBox*>(watched)) hookTooltip(combo);
            return false;
        }
        if (event->type() != QEvent::Show) return QObject::eventFilter(watched, event);
        auto* view = qobject_cast<QAbstractItemView*>(watched);
        if (!view) return false;
        QComboBox* combo = nullptr;
        QWidget* popup = view->window();
        if (popup) {
            combo = qobject_cast<QComboBox*>(popup->parentWidget());
            if (!combo && popup->parent())
                combo = qobject_cast<QComboBox*>(popup->parent()->parent());
        }
        if (!combo) combo = qobject_cast<QComboBox*>(view->parentWidget());
        if (!combo) {
            // Fallback: locate the owner by matching the view pointer (cheap; only runs
            // for popup views that are not parented directly to their combo).
            const QWidgetList widgets = QApplication::allWidgets();
            for (QWidget* widget : widgets) {
                auto* candidate = qobject_cast<QComboBox*>(widget);
                if (candidate && candidate->view() == view) {
                    combo = candidate;
                    break;
                }
            }
        }
        if (combo) fitPopup(view, combo, popup);
        return false;
    }

private:
    // Closed combos in narrow panels can clip the current label; append the full value to
    // the tooltip so hovering always reveals it without widening fixed layouts.
    static void hookTooltip(QComboBox* combo) {
        if (combo->property("_ronaComboTipHooked").toBool()) return;
        combo->setProperty("_ronaComboTipHooked", true);
        combo->setProperty("_ronaComboCustomTip", combo->toolTip());
        auto refresh = [combo] {
            const QString custom = combo->property("_ronaComboCustomTip").toString();
            const QString text = combo->currentText();
            if (text.isEmpty()) combo->setToolTip(custom);
            else if (custom.isEmpty() || custom == text) combo->setToolTip(text);
            else combo->setToolTip(custom + QLatin1Char('\n') + text);
        };
        QObject::connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), combo,
                         [refresh](int) { refresh(); });
        refresh();
    }

    static void fitPopup(QAbstractItemView* view, QComboBox* combo, QWidget* popup) {
        QAbstractItemModel* model = view->model();
        if (!model) return;
        const int rows = std::min(model->rowCount(view->rootIndex()), 4000);
        int widest = 0;
        bool hasIcon = false;
        for (int row = 0; row < rows; ++row) {
            const QModelIndex index = model->index(row, combo->modelColumn(), view->rootIndex());
            if (!index.isValid()) continue;
            const QString text = model->data(index, Qt::DisplayRole).toString();
            QFont font = view->font();
            const QVariant fontValue = model->data(index, Qt::FontRole);
            if (fontValue.isValid() && fontValue.canConvert<QFont>()) {
                const QFont itemFont = fontValue.value<QFont>();
                if (!itemFont.family().isEmpty()) font = itemFont;
            }
            const QFontMetrics metrics(font);
            int lineWidth = 0;
            if (text.contains(QLatin1Char('\n'))) {
                for (const QString& line : text.split(QLatin1Char('\n')))
                    lineWidth = std::max(lineWidth, metrics.horizontalAdvance(line));
            } else {
                lineWidth = metrics.horizontalAdvance(text);
            }
            widest = std::max(widest, lineWidth);
            const QVariant decoration = model->data(index, Qt::DecorationRole);
            if (decoration.isValid() && !decoration.isNull()) hasIcon = true;
        }
        int desired = std::max(combo->width(), widest + 44 + (hasIcon ? 22 : 0));
        if (rows > std::max(1, combo->maxVisibleItems())) desired += 14; // scrollbar
        if (QScreen* screen = view->screen())
            desired = std::min(desired, std::max(180, screen->availableGeometry().width() - 24));
        if (desired <= 0) return;
        view->setMinimumWidth(desired);
        if (popup && popup != combo->window()) {
            popup->setMinimumWidth(desired);
            if (popup->width() < desired)
                popup->resize(desired, std::max(popup->height(), view->sizeHint().height()));
        }
    }
};

class ComboPopupFitterInstaller {
public:
    static void install(QApplication& app) {
        if (app.property("_ronaComboPopupFitterInstalled").toBool()) return;
        app.installEventFilter(new ComboPopupFitter(&app));
        app.setProperty("_ronaComboPopupFitterInstalled", true);
    }
};

const std::vector<ThemeInfo>& availableThemes() {
    ensureCustomThemesLoaded();
    return g_themeInfos;
}

const std::vector<ThemeColorRole>& themeColorRoles() {
    static const std::vector<ThemeColorRole> roles = [] {
        std::vector<ThemeColorRole> out;
        for (const ThemeRoleDef& role : themeRoleDefs())
            out.push_back(ThemeColorRole{role.key, role.label});
        return out;
    }();
    return roles;
}

QColor themeRoleColor(const QString& themeId, const char* roleKey) {
    ensureCustomThemesLoaded();
    if (!roleKey) return {};
    const ThemePalette& p =
        themeId.trimmed().isEmpty()
            ? (g_activeTheme ? *g_activeTheme : kThemes[0])
            : findPalette(themeId);
    for (const ThemeRoleDef& role : themeRoleDefs()) {
        if (std::string_view(role.key) != std::string_view(roleKey)) continue;
        if (role.fields.empty()) return {};
        const char* hex = p.*(role.fields.front());
        return hex ? QColor(QString::fromLatin1(hex)) : QColor();
    }
    return {};
}

bool isCustomTheme(const QString& id) {
    ensureCustomThemesLoaded();
    const std::string key = id.trimmed().toStdString();
    if (key.empty()) return false;
    for (const CustomThemeRecord& rec : g_customRecords) {
        if (rec.id == key) return true;
    }
    return false;
}

bool customThemeDefinition(const QString& id, QString& name, QString& baseThemeId,
                           std::map<std::string, QString>& colors) {
    ensureCustomThemesLoaded();
    const std::string key = id.trimmed().toStdString();
    for (const CustomThemeRecord& rec : g_customRecords) {
        if (rec.id != key) continue;
        name = QString::fromStdString(rec.name);
        baseThemeId = QString::fromStdString(rec.baseId);
        colors.clear();
        for (const auto& [roleKey, hex] : rec.colors)
            colors[roleKey] = QString::fromStdString(hex);
        return true;
    }
    return false;
}

QString saveCustomTheme(const QString& existingId, const QString& name,
                        const QString& baseThemeId,
                        const std::map<std::string, QString>& colors,
                        QString* error) {
    ensureCustomThemesLoaded();
    const QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        if (error) *error = QStringLiteral("Theme name cannot be empty.");
        return {};
    }
    std::string baseId = baseThemeId.trimmed().toStdString();
    bool baseIsBuiltin = false;
    for (const ThemePalette& p : kThemes) {
        if (baseId.compare(p.id) == 0 || baseId == p.name) {
            baseId = p.id;
            baseIsBuiltin = true;
            break;
        }
    }
    if (!baseIsBuiltin) {
        if (error) *error = QStringLiteral("Base theme must be a built-in theme.");
        return {};
    }
    std::map<std::string, std::string> normalized;
    for (const ThemeRoleDef& role : themeRoleDefs()) {
        const auto it = colors.find(role.key);
        if (it == colors.end()) continue;
        const std::string hex = normalizeHexColor(it->second.toStdString());
        if (!hex.empty()) normalized[role.key] = hex;
    }
    const std::string wantedId = existingId.trimmed().toStdString();
    int existingIndex = -1;
    for (size_t i = 0; i < g_customRecords.size(); ++i) {
        if (g_customRecords[i].id == wantedId) {
            existingIndex = static_cast<int>(i);
            break;
        }
    }
    CustomThemeRecord record;
    record.name = cleanName.toStdString();
    record.baseId = baseId;
    record.colors = std::move(normalized);
    if (existingIndex >= 0) {
        record.id = g_customRecords[static_cast<size_t>(existingIndex)].id;
    } else {
        record.id = makeUniqueCustomId(record.name);
    }
    const std::string activeId =
        g_activeTheme ? std::string(g_activeTheme->id) : std::string("rona_monochrome");
    CustomThemeRecord previousRecord;
    if (existingIndex >= 0) {
        previousRecord = g_customRecords[static_cast<size_t>(existingIndex)];
        g_customRecords[static_cast<size_t>(existingIndex)] = record;
    } else {
        g_customRecords.push_back(record);
    }
    std::string fileError;
    if (!saveCustomThemesFile(fileError)) {
        if (existingIndex >= 0)
            g_customRecords[static_cast<size_t>(existingIndex)] = previousRecord;
        else
            g_customRecords.pop_back();
        if (error) *error = QString::fromStdString(fileError);
        return {};
    }
    rebuildThemeRuntime(activeId);
    // rebuildThemeRuntime() recreates custom palette storage; always rebind the
    // resolume::k* pointers to the active palette even when another theme changed.
    syncResolumeTokens(*g_activeTheme);
    const std::string savedId = record.id;
    return QString::fromStdString(savedId);
}

bool deleteCustomTheme(const QString& id, QString* error) {
    ensureCustomThemesLoaded();
    const std::string key = id.trimmed().toStdString();
    int index = -1;
    for (size_t i = 0; i < g_customRecords.size(); ++i) {
        if (g_customRecords[i].id == key) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) {
        if (error) *error = QStringLiteral("Only custom themes can be deleted.");
        return false;
    }
    const std::string activeId =
        g_activeTheme ? std::string(g_activeTheme->id) : std::string("rona_monochrome");
    const CustomThemeRecord removed = g_customRecords[static_cast<size_t>(index)];
    g_customRecords.erase(g_customRecords.begin() + index);
    std::string fileError;
    if (!saveCustomThemesFile(fileError)) {
        g_customRecords.insert(g_customRecords.begin() + index, removed);
        if (error) *error = QString::fromStdString(fileError);
        return false;
    }
    const bool wasActive = activeId == key;
    rebuildThemeRuntime(wasActive ? std::string("rona_monochrome") : activeId);
    syncResolumeTokens(*g_activeTheme);
    return true;
}

QString currentThemeId() {
    return QString::fromLatin1(g_activeTheme ? g_activeTheme->id : "rona_monochrome");
}

QString currentThemeName() {
    return QString::fromLatin1(g_activeTheme ? g_activeTheme->name : "Rona Monochrome");
}

QString fontDir() { return Paths::resourceDir() + QStringLiteral("/fonts"); }

void applyTheme(QApplication& app, const QString& themeId) {
    if (!g_fontsLoaded) {
        g_fontsLoaded = true;
        QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-Regular.ttf"));
        QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-Medium.ttf"));
        QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-SemiBold.ttf"));
        QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-Bold.ttf"));
        QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/ZenDots-Regular.ttf"));

        const QStringList families = QFontDatabase::families();
        if (families.contains(QStringLiteral("Inter"))) loadedFontFamily = QStringLiteral("Inter");
        if (families.contains(QStringLiteral("Zen Dots")))
            loadedBrandFamily = QStringLiteral("Zen Dots");

        QFont ui(loadedFontFamily.isEmpty() ? app.font().family() : loadedFontFamily);
        ui.setPixelSize(12);
        enableTabular(ui);
        app.setFont(ui);
    }

    const ThemePalette& p = findPalette(themeId);
    g_activeTheme = &p;
    syncResolumeTokens(p);
    ComboPopupFitterInstaller::install(app);
    app.setStyleSheet(buildStyleSheet(p));
}

void setTheme(const QString& themeId) {
    const ThemePalette& p = findPalette(themeId);
    g_activeTheme = &p;
    syncResolumeTokens(p);
    rethemeWidgets();
}

QFont brandFont(int pixelSize) {
    QFont font(loadedBrandFamily.isEmpty()
                   ? QString::fromLatin1(rona::platform_sources::kDefaultUiFont)
                   : loadedBrandFamily);
    font.setPixelSize(pixelSize);
    font.setBold(loadedBrandFamily.isEmpty());
    return font;
}

namespace {

QColor mixColor(const QColor& base, const QColor& top, double amount) {
    const double t = std::clamp(amount, 0.0, 1.0);
    return QColor::fromRgbF(static_cast<float>(base.redF() * (1.0 - t) + top.redF() * t),
                            static_cast<float>(base.greenF() * (1.0 - t) + top.greenF() * t),
                            static_cast<float>(base.blueF() * (1.0 - t) + top.blueF() * t));
}

enum class LegacyRole { Neutral, Accent, Queue, Preview, Error };

LegacyRole classifyLegacy(const QColor& c) {
    if (c.red() == c.green() && c.green() == c.blue()) return LegacyRole::Neutral;
    const float saturation = c.hslSaturationF();
    const float lightness = c.lightnessF();
    if (saturation < 0.18f || lightness < 0.015f || lightness > 0.985f)
        return LegacyRole::Neutral;
    const float hue = c.hslHueF() * 360.0f;
    if (hue >= 68.0f && hue <= 202.0f) return LegacyRole::Accent;
    if (hue >= 15.0f && hue < 68.0f) return LegacyRole::Queue;
    if (hue >= 202.0f && hue < 340.0f) return LegacyRole::Preview;
    return LegacyRole::Error;
}

const char* roleToken(LegacyRole role) {
    switch (role) {
    case LegacyRole::Accent: return "accent";
    case LegacyRole::Queue: return "queue";
    case LegacyRole::Preview: return "preview";
    case LegacyRole::Error: return "error";
    default: return "text.primary";
    }
}

const char* roleBackgroundToken(LegacyRole role) {
    switch (role) {
    case LegacyRole::Accent: return "bg.accent";
    case LegacyRole::Queue: return "bg.queue";
    case LegacyRole::Preview: return "bg.preview";
    case LegacyRole::Error: return "bg.error";
    default: return "bg.panel";
    }
}

QColor themedColorInternal(const QColor& legacy, bool allowReverse);

QHash<QRgb, QString> buildReversePalette() {
    QHash<QRgb, QString> map;
    const auto add = [&map](const char* hex, const char* key) {
        if (!hex || !*hex) return;
        const QColor c(QString::fromLatin1(hex));
        if (!c.isValid() || c.alpha() < 255) return;
        const float lightness = c.lightnessF();
        const float saturation = c.hslSaturationF();
        // Pure white/black are handled by the neutral text/overlay rules; keeping them out of
        // the reverse table avoids confusing text white with an accent color.
        if ((lightness > 0.955f && saturation < 0.08f) || lightness < 0.02f) return;
        const QRgb rgb = c.rgb() & 0x00FFFFFFu;
        if (!map.contains(rgb)) map.insert(rgb, QString::fromLatin1(key));
    };
    for (const ThemePalette& p : kThemes) {
        add(p.accent, "accent");
        add(p.accentHover, "accent.hover");
        add(p.accentDisabled, "accent.disabled");
        add(p.textOnAccent, "text.onAccent");
        add(p.preview, "preview");
        add(p.queue, "queue");
        add(p.error, "error");
        add(p.faderTrack, "fader.track");
        add(p.faderMaster, "fader.master");
        add(p.faderMasterLow, "fader.masterLow");
        add(p.faderAudio, "fader.audio");
        add(p.faderVideo, "fader.video");
        add(p.resEffect, "effect.bg");
        add(p.resEffectHover, "effect.hover");
        add(p.resEffectOff, "effect.off");
        add(p.resEffectText, "effect.text");
        add(p.resEffectButton, "effect.button");
        add(p.resEffectButtonText, "effect.buttonText");
        add(p.resPanelHeader, "bg.panelHeader");
        add(p.resPanelHeaderSelected, "bg.panelHeaderSelected");
        add(p.resSection, "bg.section");
        add(p.resSectionHover, "bg.sectionHover");
        add(p.resSectionBorder, "border.section");
        add(p.resBorder, "border");
        add(p.resRow, "bg.row");
        add(p.resRowAlt, "bg.rowAlt");
        add(p.resPanel, "bg.panel");
        add(p.resWindow, "bg.window");
        add(p.resSectionText, "section.text");
        add(p.resPanelHeaderText, "header.text");
        add(p.resLabel, "text.dim");
        add(p.resValue, "text.value");
        add(p.resHint, "text.muted");
        add(p.controlBg, "control.bg");
        add(p.controlBorder, "control.border");
        add(p.controlHover, "control.hover");
        add(p.textMain, "text.primary");
        add(p.labelMuted, "text.dim");
        add(p.tabSelectedBg, "bg.panelHeaderSelected");
    }
    return map;
}

const QHash<QRgb, QString>& reversePalette() {
    static const QHash<QRgb, QString> map = buildReversePalette();
    return map;
}

QColor themedColorInternal(const QColor& legacy, bool allowReverse) {
    if (!legacy.isValid()) return legacy;
    const int alpha = legacy.alpha();
    auto withAlpha = [alpha](QColor c) {
        c.setAlpha(alpha);
        return c;
    };
    if (legacy.red() == 0 && legacy.green() == 0 && legacy.blue() == 0)
        return withAlpha(QColor(0, 0, 0));
    if (allowReverse) {
        const QRgb rgb = legacy.rgb() & 0x00FFFFFFu;
        const auto rev = reversePalette().constFind(rgb);
        if (rev != reversePalette().constEnd()) {
            return withAlpha(token(rev.value().toUtf8().constData()));
        }
    }
    const LegacyRole role = classifyLegacy(legacy);
    const float lightness = legacy.lightnessF();
    if (role != LegacyRole::Neutral) {
        if (lightness < 0.30f) return withAlpha(token(roleBackgroundToken(role)));
        return withAlpha(token(roleToken(role)));
    }
    if (lightness <= 0.105f) return withAlpha(token("bg.panel"));
    if (lightness <= 0.165f) return withAlpha(token("control.bg"));
    if (lightness <= 0.26f) return withAlpha(token("bg.section"));
    if (lightness <= 0.40f) return withAlpha(token("border"));
    if (lightness <= 0.52f) return withAlpha(token("text.muted"));
    if (lightness <= 0.70f) return withAlpha(token("text.dim"));
    if (lightness <= 0.84f) return withAlpha(token("text.value"));
    return withAlpha(token("text.primary"));
}

QColor mapCssColor(const QColor& legacy, const QString& prop, const QString& selector,
                   bool overlay) {
    const int alpha = legacy.alpha();
    auto withAlpha = [alpha](QColor c) {
        c.setAlpha(alpha);
        return c;
    };
    if (overlay) return withAlpha(themedColorInternal(legacy, true));
    if (legacy.red() == 0 && legacy.green() == 0 && legacy.blue() == 0)
        return withAlpha(QColor(0, 0, 0));

    const QRgb rgb = legacy.rgb() & 0x00FFFFFFu;
    const auto rev = reversePalette().constFind(rgb);
    if (rev != reversePalette().constEnd()) {
        return withAlpha(token(rev.value().toUtf8().constData()));
    }

    const QString sel = selector.toLower();
    const bool hover = sel.contains(QStringLiteral(":hover"));
    const bool checked = sel.contains(QStringLiteral(":checked")) ||
                         sel.contains(QStringLiteral(":selected"));
    const bool pressed = sel.contains(QStringLiteral(":pressed"));
    const bool disabled = sel.contains(QStringLiteral(":disabled"));
    const float lightness = legacy.lightnessF();
    const LegacyRole role = classifyLegacy(legacy);

    const bool isBackground = prop.startsWith(QStringLiteral("background")) ||
                              prop == QStringLiteral("selection-background-color") ||
                              prop == QStringLiteral("alternate-background-color");
    const bool isForeground = prop == QStringLiteral("color") ||
                              prop == QStringLiteral("selection-color");
    const bool isBorder = prop.startsWith(QStringLiteral("border")) ||
                          prop.contains(QStringLiteral("outline")) ||
                          prop == QStringLiteral("gridline-color");
    const bool isControl =
        sel.contains(QStringLiteral("qpushbutton")) ||
        sel.contains(QStringLiteral("qtoolbutton")) ||
        sel.contains(QStringLiteral("qcheckbox")) ||
        sel.contains(QStringLiteral("qcombobox")) ||
        sel.contains(QStringLiteral("qspinbox")) ||
        sel.contains(QStringLiteral("qdoublespinbox")) ||
        sel.contains(QStringLiteral("qlineedit"));
    const bool isPanelView =
        sel.contains(QStringLiteral("qtreewidget")) ||
        sel.contains(QStringLiteral("qlistwidget")) ||
        sel.contains(QStringLiteral("qlistview")) ||
        sel.contains(QStringLiteral("qtable")) ||
        sel.contains(QStringLiteral("qabstractitemview")) ||
        sel.contains(QStringLiteral("qscrollarea")) ||
        sel.contains(QStringLiteral("qplaintextedit")) ||
        sel.contains(QStringLiteral("qtextedit"));

    if (isBackground) {
        if (role != LegacyRole::Neutral) {
            if (role == LegacyRole::Accent && lightness >= 0.55f) {
                if (pressed || checked) return withAlpha(token("accent"));
                if (hover) return withAlpha(token("accent.hover"));
                return withAlpha(token("accent"));
            }
            if (hover) return withAlpha(token("bg.accentHover"));
            return withAlpha(token(roleBackgroundToken(role)));
        }
        if (disabled) return withAlpha(token("control.bg"));
        if (checked) {
            if (sel.contains(QStringLiteral("qtabbar::tab")))
                return withAlpha(token("bg.panelHeaderSelected"));
            return withAlpha(token("bg.accent"));
        }
        if (hover) return withAlpha(token("control.hover"));
        if (sel.contains(QStringLiteral("qtabbar::tab")))
            return withAlpha(token("bg.panelHeader"));
        if (sel.contains(QStringLiteral("qmenubar")) || sel.contains(QStringLiteral("qtoolbar")) ||
            sel.contains(QStringLiteral("qstatusbar")) || sel.contains(QStringLiteral("qtooltip")) ||
            sel.contains(QStringLiteral("qmenu")))
            return withAlpha(token("bg.panelHeader"));
        if (sel.contains(QStringLiteral("qtabwidget::pane"))) return withAlpha(token("bg.panel"));
        if (isPanelView) return withAlpha(token("bg.panel"));
        if (isControl) return withAlpha(token("control.bg"));
        return withAlpha(token("bg.panel"));
    }
    if (isForeground) {
        if (disabled) return withAlpha(token("text.muted"));
        if (role != LegacyRole::Neutral) return withAlpha(token(roleToken(role)));
        if (lightness < 0.32f) {
            if (checked || pressed) return withAlpha(token("text.onAccent"));
            return withAlpha(token("text.muted"));
        }
        if (lightness >= 0.82f) return withAlpha(token("text.primary"));
        if (lightness >= 0.68f) return withAlpha(token("text.value"));
        if (lightness >= 0.48f) return withAlpha(token("text.dim"));
        return withAlpha(token("text.muted"));
    }
    if (isBorder) {
        if (role != LegacyRole::Neutral) return withAlpha(token(roleToken(role)));
        if (hover || sel.contains(QStringLiteral(":focus")) || checked)
            return withAlpha(token("border.strong"));
        if (isControl) return withAlpha(token("control.border"));
        return withAlpha(token("border"));
    }
    return withAlpha(themedColorInternal(legacy, true));
}

QString cssColorString(const QColor& c) {
    if (c.alpha() < 255) {
        return QStringLiteral("rgba(%1,%2,%3,%4)")
            .arg(c.red())
            .arg(c.green())
            .arg(c.blue())
            .arg(c.alphaF(), 0, 'f', 3);
    }
    return c.name(QColor::HexRgb);
}

QString mapCssValue(const QString& value, const QString& prop, const QString& selector) {
    QString out;
    out.reserve(value.size() + 16);
    int i = 0;
    const int n = value.size();
    while (i < n) {
        const QChar ch = value.at(i);
        if (ch == QLatin1Char('#') && i + 6 < n) {
            bool ok = true;
            const QString hex = value.mid(i + 1, 6);
            for (int k = 0; k < 6; ++k) {
                if (!isxdigit(hex.at(k).toLatin1())) { ok = false; break; }
            }
            if (ok) {
                const QColor legacy(QStringLiteral("#") + hex);
                if (legacy.isValid()) {
                    out += cssColorString(mapCssColor(legacy, prop, selector, false));
                    i += 7;
                    continue;
                }
            }
        }
        if (i + 3 < n && (ch == QLatin1Char('r') || ch == QLatin1Char('R')) &&
            value.mid(i, 3).compare(QStringLiteral("rgb"), Qt::CaseInsensitive) == 0) {
            int cursor = i + 3;
            const bool hasAlpha =
                cursor < n && value.at(cursor) == QLatin1Char('a');
            if (hasAlpha) ++cursor;
            if (cursor < n && value.at(cursor) == QLatin1Char('(')) {
                const int close = value.indexOf(QLatin1Char(')'), cursor + 1);
                if (close > cursor) {
                    const QStringList parts =
                        value.mid(cursor + 1, close - cursor - 1).split(QLatin1Char(','));
                    if (parts.size() >= (hasAlpha ? 4 : 3)) {
                        bool okR = false, okG = false, okB = false;
                        const int r = parts[0].trimmed().toInt(&okR);
                        const int g = parts[1].trimmed().toInt(&okG);
                        const int b = parts[2].trimmed().toInt(&okB);
                        if (okR && okG && okB) {
                            QColor legacy(std::clamp(r, 0, 255), std::clamp(g, 0, 255),
                                          std::clamp(b, 0, 255));
                            int alphaOut = 255;
                            const QString alphaText =
                                hasAlpha ? parts[3].trimmed() : QString();
                            if (hasAlpha) {
                                bool okA = false;
                                const double a = alphaText.toDouble(&okA);
                                if (okA) alphaOut = std::clamp(
                                    static_cast<int>(std::lround(a <= 1.0 ? a * 255.0 : a)), 0, 255);
                            }
                            const QColor mapped = themedColorInternal(legacy, true);
                            out += hasAlpha
                                       ? QStringLiteral("rgba(%1,%2,%3,%4)")
                                             .arg(mapped.red())
                                             .arg(mapped.green())
                                             .arg(mapped.blue())
                                             .arg(alphaText)
                                       : QStringLiteral("rgb(%1,%2,%3)")
                                             .arg(mapped.red())
                                             .arg(mapped.green())
                                             .arg(mapped.blue());
                            i = close + 1;
                            continue;
                        }
                    }
                }
            }
        }
        out += ch;
        ++i;
    }
    return out;
}

QString processDeclarations(const QString& body, const QString& selector) {
    QString out;
    out.reserve(body.size() + 16);
    int start = 0;
    for (int i = 0; i <= body.size(); ++i) {
        if (i != body.size() && body.at(i) != QLatin1Char(';')) continue;
        const QString declaration = body.mid(start, i - start);
        start = i + 1;
        const int colon = declaration.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            const QString prop = declaration.left(colon);
            const QString value = declaration.mid(colon + 1);
            out += prop;
            out += QLatin1Char(':');
            out += mapCssValue(value, prop.trimmed().toLower(), selector);
        } else {
            out += declaration;
        }
        if (i < body.size()) out += QLatin1Char(';');
    }
    return out;
}

} // namespace

struct ResolvedTokens {
    QColor bgMenu;
    QColor bgWindow;
    QColor bgPanel;
    QColor bgPanelHeader;
    QColor bgPanelHeaderSelected;
    QColor bgSection;
    QColor bgSectionHover;
    QColor bgRow;
    QColor bgRowAlt;
    QColor bgGrid;
    QColor bgCell;
    QColor bgMonitor;
    QColor bgMonitorFooter;
    QColor bgHeaderTrigger;
    QColor bgAccent;
    QColor bgAccentHover;
    QColor bgQueue;
    QColor bgPreview;
    QColor bgError;
    QColor bgControl;
    QColor bgControlHover;
    QColor bgInput;
    QColor controlBg;
    QColor controlBorder;
    QColor controlHover;
    QColor border;
    QColor borderControl;
    QColor borderSection;
    QColor borderStrong;
    QColor effectBg;
    QColor effectHover;
    QColor effectOff;
    QColor effectText;
    QColor effectButton;
    QColor effectButtonText;
    QColor sectionText;
    QColor headerText;
    QColor lineBlack;
    QColor lineEdge;
    QColor lineSubtle;
    QColor divider;
    QColor accent;
    QColor accentHover;
    QColor accentDisabled;
    QColor preview;
    QColor queue;
    QColor error;
    QColor textPrimary;
    QColor textDim;
    QColor textMuted;
    QColor textValue;
    QColor textOnAccent;
    QColor faderTrack;
    QColor faderMaster;
    QColor faderMasterLow;
    QColor faderAudio;
    QColor faderVideo;
    QColor checkerA;
    QColor checkerB;
};

/// Cached resolved palette for the active theme. token() is called inside widget paintEvent
/// loops; parsing hex strings and mixing colours on every call showed up in UI paint profiles.
const ResolvedTokens& resolvedTokens() {
    static uint64_t cachedRevision = ~uint64_t{0};
    static ResolvedTokens t;
    if (cachedRevision == g_themeRevision) return t;
    cachedRevision = g_themeRevision;
    const ThemePalette& p = g_activeTheme ? *g_activeTheme : kThemes[0];
    auto mix = [](const char* base, const char* top, double amount) {
        return mixColor(QColor(base), QColor(top), amount);
    };
    t.bgMenu = QColor(p.resPanelHeader);
    t.bgWindow = QColor(p.resWindow);
    t.bgPanel = QColor(p.resPanel);
    t.bgPanelHeader = QColor(p.resPanelHeader);
    t.bgPanelHeaderSelected = QColor(p.resPanelHeaderSelected);
    t.bgSection = QColor(p.resSection);
    t.bgSectionHover = QColor(p.resSectionHover);
    t.bgRow = QColor(p.resRow);
    t.bgRowAlt = QColor(p.resRowAlt);
    t.bgGrid = QColor(p.resPanel);
    t.bgCell = QColor(p.resRowAlt);
    t.bgMonitor = QColor(p.resWindow);
    t.bgMonitorFooter = QColor(p.resPanelHeader);
    t.bgHeaderTrigger = QColor(p.resRowAlt);
    t.bgAccent = mix(p.resPanel, p.accent, 0.18);
    t.bgAccentHover = mix(p.resPanel, p.accent, 0.28);
    t.bgQueue = mix(p.resPanel, p.queue, 0.20);
    t.bgPreview = mix(p.resPanel, p.preview, 0.20);
    t.bgError = mix(p.resPanel, p.error, 0.22);
    t.bgControl = QColor(p.controlBg);
    t.bgControlHover = QColor(p.controlHover);
    t.bgInput = QColor(p.controlBg);
    t.controlBg = QColor(p.controlBg);
    t.controlBorder = QColor(p.controlBorder);
    t.controlHover = QColor(p.controlHover);
    t.border = QColor(p.resBorder);
    t.borderControl = QColor(p.controlBorder);
    t.borderSection = QColor(p.resSectionBorder);
    t.borderStrong = mix(p.resBorder, p.textMain, 0.14);
    t.effectBg = QColor(p.resEffect);
    t.effectHover = QColor(p.resEffectHover);
    t.effectOff = QColor(p.resEffectOff);
    t.effectText = QColor(p.resEffectText);
    t.effectButton = QColor(p.resEffectButton);
    t.effectButtonText = QColor(p.resEffectButtonText);
    t.sectionText = QColor(p.resSectionText);
    t.headerText = QColor(p.resPanelHeaderText);
    t.lineBlack = QColor("#000000");
    t.lineEdge = QColor(p.resBorder);
    t.lineSubtle = QColor(p.resBorder);
    t.divider = QColor(p.resBorder);
    t.accent = QColor(p.accent);
    t.accentHover = QColor(p.accentHover);
    t.accentDisabled = QColor(p.accentDisabled);
    t.preview = QColor(p.preview);
    t.queue = QColor(p.queue);
    t.error = QColor(p.error);
    t.textPrimary = QColor(p.textMain);
    t.textDim = QColor(p.resLabel);
    t.textMuted = QColor(p.resHint);
    t.textValue = QColor(p.resValue);
    t.textOnAccent = QColor(p.textOnAccent);
    t.faderTrack = QColor(p.faderTrack);
    t.faderMaster = QColor(p.faderMaster);
    t.faderMasterLow = QColor(p.faderMasterLow);
    t.faderAudio = QColor(p.faderAudio);
    t.faderVideo = QColor(p.faderVideo);
    t.checkerA = QColor("#383838");
    t.checkerB = QColor("#000000");
    return t;
}

QColor token(const char* name) {
    const ResolvedTokens& t = resolvedTokens();
    const std::string_view key(name ? name : "");
    if (key == "bg.menu") return t.bgMenu;
    if (key == "bg.window") return t.bgWindow;
    if (key == "bg.panel") return t.bgPanel;
    if (key == "bg.panelHeader") return t.bgPanelHeader;
    if (key == "bg.panelHeaderSelected") return t.bgPanelHeaderSelected;
    if (key == "bg.section") return t.bgSection;
    if (key == "bg.sectionHover") return t.bgSectionHover;
    if (key == "bg.row") return t.bgRow;
    if (key == "bg.rowAlt") return t.bgRowAlt;
    if (key == "bg.grid") return t.bgGrid;
    if (key == "bg.cell") return t.bgCell;
    if (key == "bg.monitor") return t.bgMonitor;
    if (key == "bg.monitorFooter") return t.bgMonitorFooter;
    if (key == "bg.headerTrigger") return t.bgHeaderTrigger;
    if (key == "bg.accent") return t.bgAccent;
    if (key == "bg.accentHover") return t.bgAccentHover;
    if (key == "bg.queue") return t.bgQueue;
    if (key == "bg.preview") return t.bgPreview;
    if (key == "bg.error") return t.bgError;
    if (key == "bg.control") return t.bgControl;
    if (key == "bg.controlHover") return t.bgControlHover;
    if (key == "bg.input") return t.bgInput;
    if (key == "control.bg") return t.controlBg;
    if (key == "control.border") return t.controlBorder;
    if (key == "control.hover") return t.controlHover;
    if (key == "border") return t.border;
    if (key == "border.control") return t.borderControl;
    if (key == "border.section") return t.borderSection;
    if (key == "border.strong") return t.borderStrong;
    if (key == "effect.bg") return t.effectBg;
    if (key == "effect.hover") return t.effectHover;
    if (key == "effect.off") return t.effectOff;
    if (key == "effect.text") return t.effectText;
    if (key == "effect.button") return t.effectButton;
    if (key == "effect.buttonText") return t.effectButtonText;
    if (key == "section.text") return t.sectionText;
    if (key == "header.text") return t.headerText;
    if (key == "line.black") return t.lineBlack;
    if (key == "line.edge") return t.lineEdge;
    if (key == "line.subtle") return t.lineSubtle;
    if (key == "divider") return t.divider;
    if (key == "accent") return t.accent;
    if (key == "accent.hover") return t.accentHover;
    if (key == "accent.disabled") return t.accentDisabled;
    if (key == "preview") return t.preview;
    if (key == "queue") return t.queue;
    if (key == "error") return t.error;
    if (key == "text.primary") return t.textPrimary;
    if (key == "text.dim") return t.textDim;
    if (key == "text.muted") return t.textMuted;
    if (key == "text.value") return t.textValue;
    if (key == "text.onAccent") return t.textOnAccent;
    if (key == "fader.track") return t.faderTrack;
    if (key == "fader.master") return t.faderMaster;
    if (key == "fader.masterLow") return t.faderMasterLow;
    if (key == "fader.audio") return t.faderAudio;
    if (key == "fader.video") return t.faderVideo;
    if (key == "checker.a") return t.checkerA;
    if (key == "checker.b") return t.checkerB;
    return QColor("#FF00FF");
}

QColor themedColor(const QColor& legacyColor) {
    return themedColorInternal(legacyColor, true);
}

QColor themedColor(const char* legacyHex) {
    return themedColorInternal(QColor(QString::fromLatin1(legacyHex ? legacyHex : "")), true);
}

QString themedCss(const QString& rawCss) {
    const auto cached = g_themedCssCache.constFind(rawCss);
    if (cached != g_themedCssCache.constEnd()) return cached.value();
    QString out;
    out.reserve(rawCss.size() + 64);
    int i = 0;
    const int n = rawCss.size();
    while (i < n) {
        const int brace = rawCss.indexOf(QLatin1Char('{'), i);
        if (brace < 0) {
            const QString tail = rawCss.mid(i);
            if (tail.contains(QLatin1Char(':')) && tail.contains(QLatin1Char(';')))
                out += processDeclarations(tail, QString());
            else
                out += tail;
            break;
        }
        const QString selectorPart = rawCss.mid(i, brace - i);
        out += selectorPart;
        out += QLatin1Char('{');
        const int close = rawCss.indexOf(QLatin1Char('}'), brace + 1);
        if (close < 0) {
            out += processDeclarations(rawCss.mid(brace + 1), selectorPart.trimmed());
            break;
        }
        const QString body = rawCss.mid(brace + 1, close - brace - 1);
        out += processDeclarations(body, selectorPart.trimmed());
        out += QLatin1Char('}');
        i = close + 1;
    }
    g_themedCssCache.insert(rawCss, out);
    return out;
}

void applyStoredStyle(QWidget* widget, const QString& rawCss) {
    if (!widget) return;
    widget->setProperty("ronaRawStyle", rawCss);
    widget->setStyleSheet(themedCss(rawCss));
}

void rethemeWidgets() {
    if (qApp) qApp->setStyleSheet(buildStyleSheet(*g_activeTheme));
    if (!qApp) return;
    const QWidgetList widgets = QApplication::allWidgets();
    for (QWidget* widget : widgets) {
        if (!widget) continue;
        const QVariant raw = widget->property("ronaRawStyle");
        if (raw.isValid() && raw.typeId() == QMetaType::QString)
            widget->setStyleSheet(themedCss(raw.toString()));
        widget->update();
    }
}
} // namespace rona::ui
