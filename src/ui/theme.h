#pragma once

#include <QColor>
#include <QString>
#include <QFont>

class QApplication;

namespace rona::ui {

/// Loads the bundled fonts and applies the Rona colour tokens.
void applyTheme(QApplication& app);

/// The brand font (Zen Dots) at `pixelSize`, or a bold fallback.
QFont brandFont(int pixelSize);

/// Path to the bundled font folder, for diagnostics.
QString fontDir();

/// A named colour from the measured Resolume reference palette (docs/ref/ui-spec.md).
QColor token(const char* name);

} // namespace rona::ui
