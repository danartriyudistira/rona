#include "ui/theme.h"

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFontDatabase>
#include <QPalette>
#include <QStandardPaths>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <filesystem>
#include <string_view>

namespace rona::ui {
namespace {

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

QString fontDir() { return executableDir() + QStringLiteral("/assets/fonts"); }

void applyTheme(QApplication& app) {
    QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-Regular.ttf"));
    QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-Medium.ttf"));
    QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-SemiBold.ttf"));
    QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/Inter-Bold.ttf"));
    QFontDatabase::addApplicationFont(fontDir() + QStringLiteral("/ZenDots-Regular.ttf"));

    const QStringList families = QFontDatabase::families();
    if (families.contains(QStringLiteral("Inter"))) loadedFontFamily = QStringLiteral("Inter");
    if (families.contains(QStringLiteral("Zen Dots"))) loadedBrandFamily = QStringLiteral("Zen Dots");

    QFont ui(loadedFontFamily.isEmpty() ? app.font().family() : loadedFontFamily);
    ui.setPixelSize(12);
    enableTabular(ui);
    app.setFont(ui);

    app.setStyleSheet(QStringLiteral(R"(
QWidget { color: #D8D8D8; }
QMainWindow, QDialog { background: #141414; }
QToolBar { background: #1A1A1C; border: none; border-bottom: 1px solid #28282B; spacing: 6px; padding: 4px 8px; }
QToolBar QLabel { color: #8E8E93; }
QDockWidget { color: #8E8E93; }
QDockWidget::title { background: #1A1A1C; padding: 4px 8px; border-bottom: 1px solid #28282B; }
QDockWidget::close-button, QDockWidget::float-button { background: transparent; border: none; }
QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: #2A2A2A; }
QMainWindow::separator { background: #101012; width: 4px; height: 4px; }
QMainWindow::separator:hover { background: #80FFD2; }
QStatusBar { background: #1A1A1C; color: #8E8E93; border-top: 1px solid #28282B; }
QStatusBar QLabel { color: #8E8E93; }
QPushButton { background: #1E1E1E; border: 1px solid #2E2E2E; border-radius: 3px; padding: 3px 8px; }
QPushButton:hover { background: #2A2A2A; border-color: #3A3A3A; }
QPushButton:pressed { background: #333333; }
QPushButton:checked { border-color: #80FFD2; color: #80FFD2; background: #80FFD222; }
QPushButton:disabled { color: #6E6E73; border-color: #28282B; }
QComboBox, QDoubleSpinBox, QSpinBox, QLineEdit {
    background: #1E1E1E; border: 1px solid #2E2E2E; border-radius: 3px; padding: 2px 6px;
    selection-background-color: #80FFD2; selection-color: #141414;
}
QComboBox:hover, QDoubleSpinBox:hover { border-color: #4A4A4A; }
QComboBox QAbstractItemView { background: #1E1E1E; border: 1px solid #2E2E2E; selection-background-color: #2C2C2C; }
QSlider { background: transparent; min-height: 20px; }
QSlider::groove:horizontal { height: 20px; background: #141414; border: none; border-radius: 4px; }
QSlider::sub-page:horizontal { background: #2C2C2C; border-radius: 4px; }
QSlider::add-page:horizontal { background: #141414; border-radius: 4px; }
QSlider::handle:horizontal { width: 3px; margin: 1px 0; border: none; border-radius: 1px; background: #80FFD2; }
QSlider::handle:horizontal:hover { background: #B6FFEC; }
QSlider::handle:horizontal:disabled { background: #4A4A4D; }
QSlider::groove:vertical { width: 20px; background: #141414; border: none; border-radius: 4px; }
QSlider::sub-page:vertical { background: #141414; border-radius: 4px; }
QSlider::add-page:vertical { background: #2C2C2C; border-radius: 4px; }
QSlider::handle:vertical { height: 3px; margin: 0 1px; border: none; border-radius: 1px; background: #80FFD2; }
QSlider::handle:vertical:hover { background: #B6FFEC; }
QSlider::handle:vertical:disabled { background: #4A4A4D; }
QTabWidget::pane { background: #171717; border: 1px solid #28282B; top: -1px; }
QTabBar::tab { background: #141414; color: #8E8E93; padding: 5px 12px; border: 1px solid #28282B; border-bottom: none; }
QTabBar::tab:selected { background: #1E2B25; color: #E8FFF8; border-top: 2px solid #80FFD2; }
QTabBar::tab:hover { background: #232326; }
QMenu { background: #1A1A1C; border: 1px solid #353538; }
QMenu::item { padding: 5px 22px; }
QMenu::item:selected { background: #2C2C2F; }
QMenu::separator { height: 1px; background: #28282B; margin: 4px 8px; }
QToolTip { background: #232326; color: #F2F2F7; border: 1px solid #353538; padding: 3px; }
QScrollBar:vertical { background: #0E0E10; width: 10px; }
QScrollBar::handle:vertical { background: #353538; border-radius: 5px; min-height: 24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
)"));
}

QFont brandFont(int pixelSize) {
    QFont font(loadedBrandFamily.isEmpty() ? QStringLiteral("Segoe UI") : loadedBrandFamily);
    font.setPixelSize(pixelSize);
    font.setBold(loadedBrandFamily.isEmpty());
    return font;
}

QColor token(const char* name) {
    const std::string_view key(name ? name : "");
    if (key == "bg.menu") return QColor("#343434");
    if (key == "bg.panel") return QColor("#2C2C2C");
    if (key == "bg.grid") return QColor("#3A3A39");
    if (key == "bg.cell") return QColor("#191817");
    if (key == "bg.monitor") return QColor("#151514");
    if (key == "bg.monitorFooter") return QColor("#2A2A2A");
    if (key == "bg.headerTrigger") return QColor("#292929");
    if (key == "line.black") return QColor("#000000");
    if (key == "line.edge") return QColor("#181716");
    if (key == "line.subtle") return QColor("#3A3B3F");
    if (key == "divider") return QColor("#925372");
    if (key == "accent") return QColor("#80FFD2");
    if (key == "accent.disabled") return QColor("#4D997E");
    if (key == "preview") return QColor("#C22596");
    if (key == "queue") return QColor("#FF9F0A");
    if (key == "error") return QColor("#C35839");
    if (key == "text.primary") return QColor("#FFFFFF");
    if (key == "text.dim") return QColor("#C8C8C8");
    if (key == "text.muted") return QColor("#6E6E73");
    if (key == "text.onAccent") return QColor("#0F1D18");
    if (key == "fader.track") return QColor("#252525");
    if (key == "fader.master") return QColor("#3A3A39");
    if (key == "fader.masterLow") return QColor("#C35839");
    if (key == "fader.audio") return QColor("#925372");
    if (key == "fader.video") return QColor("#4D8C75");
    if (key == "checker.a") return QColor("#383838");
    if (key == "checker.b") return QColor("#000000");
    return QColor("#FF00FF");
}

} // namespace rona::ui
