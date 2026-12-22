#pragma once

/// Visual metrics sampled from Resolume Arena 7.28 (default theme), updated dynamically
/// when the user switches the application theme via `rona::ui::setTheme()`.
namespace rona::ui::resolume {

// Panel chrome (updated by theme.cpp on theme switch).
extern const char* kWindow;
extern const char* kPanel;
extern const char* kPanelHeader;
extern const char* kPanelHeaderSelected;
extern const char* kPanelHeaderText;
extern const char* kBorder;

// Section headers.
extern const char* kSection;
extern const char* kSectionHover;
extern const char* kSectionText;
extern const char* kSectionBorder;

// Effect headers and their B/P/X buttons.
extern const char* kEffect;
extern const char* kEffectHover;
extern const char* kEffectOff;
extern const char* kEffectText;
extern const char* kEffectButton;
extern const char* kEffectButtonText;

// Rows and controls.
extern const char* kRow;
extern const char* kRowAlt;
extern const char* kLabel;
extern const char* kValue;
extern const char* kHint;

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
