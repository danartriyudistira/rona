#pragma once

#include <QFont>
#include <QString>

class QApplication;

namespace rona::ui {

/// Loads the bundled fonts and applies the Rona colour tokens.
/// Fonts live in <exe>/assets/fonts; when missing, the system UI font is used.
void applyTheme(QApplication& app);

/// The brand font (Zen Dots) at `pixelSize`, or a bold fallback.
QFont brandFont(int pixelSize);

/// Path to the bundled font folder, for diagnostics.
QString fontDir();

} // namespace rona::ui
