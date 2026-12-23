#pragma once

#include "rona/domain/platform_sources.h"
#include <QColor>
#include <QImage>
#include <QString>

namespace rona::render {

/// Controls for the Typography node. Phase 1 covers layout, fill and per-glyph motion;
/// styling layers (gradient, glow, extrusion, texture) are added on top of the same
/// glyph layout later.
struct TypographySettings {
    QString text = QStringLiteral("RONA");
    QString font = QString::fromLatin1(rona::platform_sources::kDefaultUiFont);
    float size = 140.0f;      ///< pixels at 720p, scaled with the frame
    float weight = 700.0f;    ///< 100..900
    float tracking = 0.0f;    ///< per mille of the em size
    float leading = 1.05f;    ///< line height multiplier
    int align = 1;            ///< 0 left, 1 center, 2 right
    QColor fill{255, 255, 255};
    int motion = 0;           ///< 0 none, 1 stagger, 2 typewriter, 3 wave, 4 jitter,
                              ///< 5 marquee, 6 flip, 7 orbit
    float speed = 0.6f;
    float stagger = 0.35f;
    float amount = 40.0f;
    bool bpmSync = false;
};

/// Draws one frame of animated text. `beat` is used when `bpmSync` is on so reveals can
/// land on the project tempo.
QImage renderTypography(const TypographySettings& settings, double time, double beat,
                        int width, int height, QImage* reuseTarget = nullptr);

} // namespace rona::render
