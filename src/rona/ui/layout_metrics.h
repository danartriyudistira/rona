#pragma once

namespace rona::ui::metrics {

// Pixel metrics measured from docs/ref/resolume-layout.png at 100% scale.
inline constexpr int kRowHeight = 91;      // one layer row including the 3 px gap
inline constexpr int kStripWidth = 422;    // X .. transition block
inline constexpr int kStripControlHeight = 67;
inline constexpr int kStripNameHeight = 20;
inline constexpr int kStripNameWidth = 143;
inline constexpr int kGridDividerWidth = 10; // edge + black + accent + black
inline constexpr int kCellWidth = 88;
inline constexpr int kCellHeight = 88;
inline constexpr int kThumbHeight = 68;
inline constexpr int kTitleHeight = 20;
inline constexpr int kGapX = 2;
inline constexpr int kGapY = 3;
inline constexpr int kHeaderHeight = 41;
inline constexpr int kHeaderTriggerHeight = 21;
inline constexpr int kHeaderNameHeight = 20;
inline constexpr int kMonitorTitleHeight = 23;
inline constexpr int kMonitorFooterHeight = 24;
inline constexpr int kMonitorPadding = 20;
inline constexpr int kFontXs = 9;
inline constexpr int kFontSm = 11;
inline constexpr int kFontMd = 12;

inline constexpr int kGridStartX = kStripWidth + kGridDividerWidth;
inline constexpr int kCellPitchX = kCellWidth + kGapX;
inline constexpr int kRowPitch = kCellHeight + kGapY;

} // namespace rona::ui::metrics
