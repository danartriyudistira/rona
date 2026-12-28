#pragma once

#include <QColor>
#include <QFont>
#include <QString>
#include <map>
#include <string>
#include <vector>

class QApplication;
class QWidget;

namespace rona::ui {

struct ThemeInfo {
    const char* id;
    const char* name;
    const char* accentHex;
};

/// Returns all application themes: built-ins first ("rona_monochrome" is first/default),
/// followed by user-created custom themes loaded from `<settingsDir>/themes.json`.
const std::vector<ThemeInfo>& availableThemes();

/// Editable semantic colour role used by the Custom Theme editor. Each role maps to one or
/// more internal palette fields so a custom theme stays consistent across panels/widgets.
struct ThemeColorRole {
    const char* key;
    const char* label;
};
const std::vector<ThemeColorRole>& themeColorRoles();

/// Resolved colour of one role in `themeId` (empty = active theme).
QColor themeRoleColor(const QString& themeId, const char* roleKey);

/// True when `id` is a user-created custom theme (built-ins cannot be edited/deleted).
bool isCustomTheme(const QString& id);

/// Fills the stored definition of a custom theme (used by the editor when re-opening it).
bool customThemeDefinition(const QString& id, QString& name, QString& baseThemeId,
                           std::map<std::string, QString>& colors);

/// Creates (existingId empty) or updates a user theme with the given role colours and
/// persists it to themes.json. Returns the stored theme id, or an empty string on error.
QString saveCustomTheme(const QString& existingId, const QString& name,
                        const QString& baseThemeId,
                        const std::map<std::string, QString>& colors,
                        QString* error = nullptr);

/// Deletes a user-created custom theme. Built-in themes are rejected. If the deleted theme
/// was active, the active palette falls back to "rona_monochrome"; callers should setTheme.
bool deleteCustomTheme(const QString& id, QString* error = nullptr);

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
