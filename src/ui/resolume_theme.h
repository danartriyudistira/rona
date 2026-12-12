#pragma once

/// Visual metrics sampled from Resolume Arena 7.28. Keeping them in one place makes the
/// inspector sections, effect stacks and panel headers agree on sizes and colours instead of
/// drifting per widget.
namespace rona::ui::resolume {

// Panel chrome.
constexpr const char* kWindow = "#0D0D0D";
constexpr const char* kPanel = "#141414";
constexpr const char* kPanelHeader = "#171717";
constexpr const char* kPanelHeaderSelected = "#1D1D1D";
constexpr const char* kPanelHeaderText = "#C9C9C9";
constexpr const char* kBorder = "#262626";

// Section headers (dark green, light text).
constexpr const char* kSection = "#1E3A2E";
constexpr const char* kSectionHover = "#254838";
constexpr const char* kSectionText = "#A9D6BE";
constexpr const char* kSectionBorder = "#2C4C3C";

// Effect headers (brighter green, near-black text) and their B/P/X buttons.
constexpr const char* kEffect = "#3C7457";
constexpr const char* kEffectHover = "#478A67";
constexpr const char* kEffectOff = "#2A3A31";
constexpr const char* kEffectText = "#07120C";
constexpr const char* kEffectButton = "#24452F";
constexpr const char* kEffectButtonText = "#CFEADB";

// Rows and controls.
constexpr const char* kRow = "#141414";
constexpr const char* kRowAlt = "#171717";
constexpr const char* kLabel = "#8E8E93";
constexpr const char* kValue = "#B8C0C4";
constexpr const char* kHint = "#5E5E5E";

constexpr int kPanelHeaderHeight = 26;
constexpr int kSectionHeight = 22;
constexpr int kEffectHeaderHeight = 22;
constexpr int kRowHeight = 20;
constexpr int kLabelWidth = 78;
constexpr int kValueWidth = 42;
constexpr int kEffectButtonSize = 18;
constexpr int kFontSmall = 10;
constexpr int kFontHeader = 11;

} // namespace rona::ui::resolume
