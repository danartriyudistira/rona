#pragma once

#include <QString>

class QWidget;

namespace rona::ui {

/// Directory holding the live SVG files edited in the external SVG-Edit browser build.
QString svgLiveEditorDir();

/// A fresh live SVG file path (inside svgLiveEditorDir()) for a new custom document.
QString newLiveSvgFilePath(const QString& prefix);

/// Writes `document` to `liveFile` when it differs from the file on disk. Shows a warning on
/// `parent` when the file cannot be created or written.
bool writeLiveSvgFile(const QString& liveFile, const QString& document, QWidget* parent);

/// Starts the local live SVG bridge (scripts/launch-svg-live.ps1) for `liveFile` and opens
/// the external SVG-Edit browser editor on it. `background` optionally overrides the editor
/// canvas backdrop (for example "chessboard" so white mask shapes on a transparent document
/// stay visible); it never changes the saved SVG document. Shows a warning on `parent` when
/// the editor cannot be started.
bool launchSvgLiveEditor(const QString& liveFile, QWidget* parent,
                         const QString& background = QString());

} // namespace rona::ui
