#pragma once

#include <QColor>
#include <QFont>
#include <QString>
#include <vector>

class QApplication;
class QWidget;

namespace rona::ui {

struct ThemeInfo {
    const char* id;
    const char* name;
    const char* accentHex;
};

/// Returns all built-in application themes. "rona_monochrome" is first and default.
const std::vector<ThemeInfo>& availableThemes();

/// Currently active theme id (defaults to "rona_monochrome").
QString currentThemeId();

/// Display name of the currently active theme (e.g. "Rona Monochrome").
QString currentThemeName();

/// Loads the bundled fonts and applies the chosen theme (or "rona_monochrome" if empty/unknown).
void applyTheme(QApplication& app, const QString& themeId = {});

/// Switches the active theme live on `qApp` and updates all colour tokens.
void setTheme(const QString& themeId);

/// The brand font (Zen Dots) at `pixelSize`, or a bold fallback.
QFont brandFont(int pixelSize);

/// Path to the bundled font folder, for diagnostics.
QString fontDir();

/// A named colour from the active theme palette (default: measured Resolume Arena palette).
QColor token(const char* name);

/// Maps a legacy hard-coded UI colour onto the equivalent semantic colour of the active theme,
/// so custom-painted widgets follow the selected theme without per-widget colour tables.
QColor themedColor(const QColor& legacyColor);
QColor themedColor(const char* legacyHex);

/// Remaps hard-coded colour literals inside a Qt stylesheet according to the active theme.
QString themedCss(const QString& rawCss);

/// Installs a stylesheet while remembering its raw text so rethemeWidgets() can rebuild it
/// whenever the user switches themes.
void applyStoredStyle(QWidget* widget, const QString& rawCss);

/// Rebuilds the application stylesheet and every widget style installed through
/// applyStoredStyle(), then repaints all widgets. Call after changing the active theme palette.
void rethemeWidgets();

} // namespace rona::ui
