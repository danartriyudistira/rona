#include "ui/theme.h"

#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QPalette>
#include <QStandardPaths>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <filesystem>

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
QWidget { color: #F2F2F7; }
QMainWindow, QDialog { background: #0E0E10; }
QToolBar { background: #1A1A1C; border: none; border-bottom: 1px solid #28282B; spacing: 6px; padding: 4px 8px; }
QToolBar QLabel { color: #8E8E93; }
QDockWidget { color: #8E8E93; titlebar-close-icon: none; titlebar-normal-icon: none; }
QDockWidget::title { background: #1A1A1C; padding: 4px 8px; border-bottom: 1px solid #28282B; }
QStatusBar { background: #1A1A1C; color: #8E8E93; border-top: 1px solid #28282B; }
QStatusBar QLabel { color: #8E8E93; }
QPushButton { background: #161618; border: 1px solid #353538; border-radius: 4px; padding: 3px 8px; }
QPushButton:hover { background: #232326; }
QPushButton:pressed { background: #2C2C2F; }
QPushButton:checked { border-color: #4FE6DA; color: #4FE6DA; background: #4FE6DA22; }
QPushButton:disabled { color: #6E6E73; border-color: #28282B; }
QComboBox, QDoubleSpinBox, QSpinBox, QLineEdit {
    background: #161618; border: 1px solid #353538; border-radius: 4px; padding: 2px 6px;
    selection-background-color: #4FE6DA; selection-color: #0E0E10;
}
QComboBox:hover, QDoubleSpinBox:hover { border-color: #4a4a4f; }
QComboBox QAbstractItemView { background: #1A1A1C; border: 1px solid #353538; selection-background-color: #2C2C2F; }
QSlider::groove:horizontal { height: 6px; background: #0D0D0E; border: 1px solid #28282B; border-radius: 3px; }
QSlider::handle:horizontal { width: 12px; margin: -4px 0; border-radius: 3px; background: #8E8E93; }
QSlider::sub-page:horizontal { background: #4FE6DA; border-radius: 3px; }
QSlider::handle:horizontal:hover { background: #F2F2F7; }
QSlider::groove:vertical { width: 6px; background: #0D0D0E; border: 1px solid #28282B; border-radius: 3px; }
QSlider::handle:vertical { height: 12px; margin: 0 -4px; border-radius: 3px; background: #8E8E93; }
QSlider::sub-page:vertical { background: #0D0D0E; border-radius: 3px; }
QSlider::add-page:vertical { background: #4FE6DA; border-radius: 3px; }
QSlider::handle:vertical:hover { background: #F2F2F7; }
QTabWidget::pane { border: 1px solid #28282B; top: -1px; }
QTabBar::tab { background: #161618; color: #8E8E93; padding: 5px 12px; border: 1px solid #28282B; border-bottom: none; }
QTabBar::tab:selected { background: #1A1A1C; color: #F2F2F7; border-top: 2px solid #4FE6DA; }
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

} // namespace rona::ui
