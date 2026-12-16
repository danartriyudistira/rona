#include "ui/theme.h"
#include "ui/resolume_theme.h"

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFontDatabase>
#include <QPalette>
#include <QStandardPaths>
#include <QWidget>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <filesystem>
#include <string_view>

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
    // 8. Bright Yellow & Black (High-visibility electric yellow surfaces + bold jet-black lines & highlights)
    {
        "bright_yellow_black",
        "Bright Yellow & Black",
        "#0A0A0A", "#F2D700", "#FFE600", "#0A0A0A", "#241F00",
        "#FFF24D", "#0A0A0A", "#FFD000", "#FFEA1A", "#0A0A0A", "#FFE600",
        "#0A0A0A", "#000000", "#0A0A0A22", "#6B5E00", "#FFE600",
        "#E8CE00", "#FFEA1A", "#FFE600", "#0A0A0A", "#0A0A0A", "#0A0A0A",
        "#0A0A0A", "#1F1F1F", "#FFE600", "#000000",
        "#0A0A0A", "#222222", "#D9C000", "#FFE600", "#FFE600", "#0A0A0A",
        "#FFEA1A", "#FFE000", "#1F1A00", "#0A0A0A", "#4D4200",
        "#FFF033", "#FFE600", "#FFE600", "#FFF466", "#0D0D0D", "#FFE600", "#FFF24D",
        "#0A0A0A", "#0A0A0A", "#0A0A0A",
        "#0A0A0A", "#1F1F1F", "#C91C1C",
        "#0A0A0A", "#241F00", "#594D00",
        "#DEC400", "#0A0A0A", "#2B2B2B", "#141414", "#1F1F1F",
    },
};

const ThemePalette* g_activeTheme = &kThemes[0];
bool g_fontsLoaded = false;

const ThemePalette& findPalette(const QString& id) {
    const QByteArray utf8 = id.trimmed().toUtf8();
    for (const ThemePalette& p : kThemes) {
        if (utf8.compare(p.id, Qt::CaseInsensitive) == 0 ||
            utf8.compare(p.name, Qt::CaseInsensitive) == 0) {
            return p;
        }
    }
    return kThemes[0];
}

void syncResolumeTokens(const ThemePalette& p) {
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

QPalette buildPalette(const ThemePalette& p) {
    QPalette pal;
    const QColor win(QLatin1String(p.windowBg));
    const QColor pane(QLatin1String(p.tabPaneBg));
    const QColor rowAlt(QLatin1String(p.resRowAlt));
    const QColor text(QLatin1String(p.textMain));
    const QColor muted(QLatin1String(p.labelMuted));
    const QColor ctrl(QLatin1String(p.controlBg));
    const QColor accent(QLatin1String(p.accent));
    const QColor onAccent(QLatin1String(p.textOnAccent));

    pal.setColor(QPalette::Window, win);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, pane);
    pal.setColor(QPalette::AlternateBase, rowAlt);
    pal.setColor(QPalette::ToolTipBase, QColor(QLatin1String(p.toolbarBg)));
    pal.setColor(QPalette::ToolTipText, text);
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::PlaceholderText, muted);
    pal.setColor(QPalette::Button, ctrl);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::BrightText, onAccent);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, onAccent);
    return pal;
}

QString buildStyleSheet(const ThemePalette& p) {
    QString css = QStringLiteral(R"(
QWidget { color: %1; }
QMainWindow, QDialog { background: %2; }
QMenuBar { background: %3; color: %1; border-bottom: 1px solid %4; }
QMenuBar::item { background: transparent; padding: 4px 10px; }
QMenuBar::item:selected { background: %8; color: %12; }
QToolBar { background: %3; border: none; border-bottom: 1px solid %4; spacing: 6px; padding: 4px 8px; }
QToolBar QLabel { color: %5; }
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
QPushButton:checked { border-color: %12; color: %15; background: %12; }
QPushButton:disabled { color: %5; border-color: %4; }
QComboBox, QDoubleSpinBox, QSpinBox, QLineEdit {
    background: %6; border: 1px solid %7; border-radius: 3px; padding: 2px 6px;
    selection-background-color: %12; selection-color: %15;
}
QComboBox:hover, QDoubleSpinBox:hover, QSpinBox:hover, QLineEdit:hover { border-color: %12; }
QComboBox QAbstractItemView { background: %6; border: 1px solid %7; selection-background-color: %8; }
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
QScrollBar:horizontal { background: %2; height: 10px; }
QScrollBar::handle:horizontal { background: %7; border-radius: 5px; min-width: 24px; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QTreeWidget, QListView { background-color: %9; color: %1; border: 1px solid %7; outline: none; }
QTreeWidget::item:hover, QListView::item:hover { background: %8; color: %1; }
QTreeWidget::item:selected, QListView::item:selected { background: %12; color: %15; }
QScrollArea { background: %9; border: none; }
QScrollArea > QWidget > QWidget { background: %9; }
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

const std::vector<ThemeInfo>& availableThemes() {
    static const std::vector<ThemeInfo> list = [] {
        std::vector<ThemeInfo> out;
        for (const ThemePalette& p : kThemes) {
            out.push_back(ThemeInfo{p.id, p.name, p.accent});
        }
        return out;
    }();
    return list;
}

QString currentThemeId() {
    return QString::fromLatin1(g_activeTheme ? g_activeTheme->id : "rona_monochrome");
}

QString currentThemeName() {
    return QString::fromLatin1(g_activeTheme ? g_activeTheme->name : "Rona Monochrome");
}

QString fontDir() { return executableDir() + QStringLiteral("/assets/fonts"); }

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
    app.setPalette(buildPalette(p));
    app.setStyleSheet(buildStyleSheet(p));
}

void setTheme(const QString& themeId) {
    const ThemePalette& p = findPalette(themeId);
    g_activeTheme = &p;
    syncResolumeTokens(p);
    if (qApp) {
        qApp->setPalette(buildPalette(p));
        qApp->setStyleSheet(buildStyleSheet(p));
    }
}

QFont brandFont(int pixelSize) {
    QFont font(loadedBrandFamily.isEmpty() ? QStringLiteral("Segoe UI") : loadedBrandFamily);
    font.setPixelSize(pixelSize);
    font.setBold(loadedBrandFamily.isEmpty());
    return font;
}

QColor token(const char* name) {
    const ThemePalette& p = g_activeTheme ? *g_activeTheme : kThemes[0];
    const std::string_view key(name ? name : "");
    if (key == "bg.menu") return QColor(p.bgMenu);
    if (key == "bg.panel") return QColor(p.bgPanel);
    if (key == "bg.grid") return QColor(p.bgGrid);
    if (key == "bg.cell") return QColor(p.bgCell);
    if (key == "bg.monitor") return QColor(p.bgMonitor);
    if (key == "bg.monitorFooter") return QColor(p.bgMonitorFooter);
    if (key == "bg.headerTrigger") return QColor(p.bgHeaderTrigger);
    if (key == "line.black") return QColor("#000000");
    if (key == "line.edge") return QColor(p.lineEdge);
    if (key == "line.subtle") return QColor(p.lineSubtle);
    if (key == "divider") return QColor(p.divider);
    if (key == "accent") return QColor(p.accent);
    if (key == "accent.disabled") return QColor(p.accentDisabled);
    if (key == "preview") return QColor(p.preview);
    if (key == "queue") return QColor(p.queue);
    if (key == "error") return QColor(p.error);
    if (key == "text.primary") return QColor(p.textPrimary);
    if (key == "text.dim") return QColor(p.textDim);
    if (key == "text.muted") return QColor(p.textMuted);
    if (key == "text.onAccent") return QColor(p.textOnAccent);
    if (key == "fader.track") return QColor(p.faderTrack);
    if (key == "fader.master") return QColor(p.faderMaster);
    if (key == "fader.masterLow") return QColor(p.faderMasterLow);
    if (key == "fader.audio") return QColor(p.faderAudio);
    if (key == "fader.video") return QColor(p.faderVideo);
    if (key == "checker.a") return QColor("#383838");
    if (key == "checker.b") return QColor("#000000");
    return QColor("#FF00FF");
}

} // namespace rona::ui
