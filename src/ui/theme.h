#pragma once

#include <QColor>
#include <QFont>
#include <QString>
#include <vector>

class QApplication;

namespace rona::ui {

struct ThemeInfo {
    const char* id;
    const char* name;
    const char* accentHex;
};

/// Returns all built-in application themes. "resolume_arena" is first and default.
const std::vector<ThemeInfo>& availableThemes();

/// Currently active theme id (defaults to "resolume_arena").
QString currentThemeId();

/// Display name of the currently active theme (e.g. "Resolume Arena").
QString currentThemeName();

/// Loads the bundled fonts and applies the chosen theme (or "resolume_arena" if empty/unknown).
void applyTheme(QApplication& app, const QString& themeId = {});

/// Switches the active theme live on `qApp` and updates all colour tokens.
void setTheme(const QString& themeId);

/// The brand font (Zen Dots) at `pixelSize`, or a bold fallback.
QFont brandFont(int pixelSize);

/// Path to the bundled font folder, for diagnostics.
QString fontDir();

/// A named colour from the active theme palette (default: measured Resolume Arena palette).
QColor token(const char* name);

} // namespace rona::ui
