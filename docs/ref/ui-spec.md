# RONA UI spec - Resolume Arena 7.28 reference

Status: **approved and implemented.** Measurements remain the source of truth; the
implementation and known deviations are noted at the end of `docs/phase-1.md`.
Measured from the user's screenshots on 2026-12-09. Temporary measuring tool:
`scripts/measure_ref.py` (Pillow only, not committed).

## 1. Reference files

| File | Size | Role |
|---|---|---|
| `docs/ref/resolume-layout.png` | 1911 x 1002 | **Authoritative** full Arena window: layer strips, 4x9 grid, preview, composition monitor, inspector. |
| `docs/ref/resolume-grid.png` | 1726 x 364 | Earlier crop of strip + grid at the same pixel scale. Used as a cross-check only. |
| `docs/ref/resolume-preview.png` | 473 x 686 | Narrow preview/output pane (crossfader + transport + both monitors). Bars are `#444444` here; the full layout uses `#2A2A2A`. |

**Scale = 1.0 (Windows display scale 100%).** Evidence: menu bar is 21 px, UI font
cap height is 9 px (12 px font), cell pitch is 91 px. No scale correction applied.
All coordinates below are physical pixels from the full layout; origin top-left.

The full layout wins whenever the three screenshots disagree. The preview pane in
`resolume-preview.png` was captured with a different pane width and a lighter bar
colour; only its component geometry is used.

## 2. Palette (sampled)

| Token | Hex | Used by |
|---|---|---|
| `bg.menu` | `#343434` | top menu bar |
| `bg.panel` | `#2C2C2C` | right pane, inspector pane, panel tabs, monitor title bars |
| `bg.monitorFooter` | `#2A2A2A` | monitor footer bars |
| `bg.grid` | `#3A3A39` | grid board, layer strip, empty title bars, buttons, unselected name bars |
| `bg.cell` / `bg.cell.empty` | `#191817` | clip thumbnail area, layer mini monitor, monitor body fallback |
| `bg.monitor` | `#151514` | space around fitted monitor image |
| `bg.header.trigger` | `#292929` | column header trigger strip |
| `line.black` | `#000000` | 3 px separators and 2/3 px cell gaps |
| `line.edge` | `#181716` | 1 px panel edge |
| `divider.accent` | `#925372` | 2 px strip/grid divider |
| `accent.live` | `#80FFD2` | playing border, selected name bar, selected/preview clip title, selected column |
| `text.primary` | `#FFFFFF` | layer name, cell title, column name, fader letters |
| `text.cell` | `#FFFFFF` | clip title |
| `text.header` | `#FFFFFF` | column names |
| `text.monitorTitle` | `#E8E8E8` | monitor titles |
| `text.monitorFooter` | `#C8C8C8` | monitor footers |
| `text.onAccent` | `#0F1D18` | text on green |
| `fader.track` | `#252525` | M/A/V tracks |
| `fader.master` | `#3A3A39` | M handle at 100% (turns `#C35839` below 100%, from brief) |
| `fader.audio` | `#925372` | A handle |
| `fader.video` | `#4D8C75` | V handle |
| `checker.a` / `checker.b` | `#383838` / `#000000` | preview transparency checker, 8 px squares |

The brief's provisional tokens (`#0E0E10`, `#4FE6DA`, `#C22596`, ...) are **not** the
colours in these screenshots. Decision required in section 12.

## 3. Typography

Resolume's exact font cannot be used. RONA keeps **Inter** from `assets/fonts`.

| Role | Size | Weight | Colour |
|---|---|---|---|
| Layer name, column name, cell title, button letters, blend | 12 px | Regular | `#FFFFFF` |
| Monitor title | 12 px | Regular | `#E8E8E8` |
| Monitor footer | 12 px | Regular | `#C8C8C8` |
| Fader letters M/A/V, bus A/B | 11 px | Regular | `#FFFFFF` |
| Kind badge, PREVIEW/Q badge (not in reference) | 9 px | Bold | white |
| Layer selected name | 12 px | Regular | `#0F1D18` |

Measured glyph boxes: "Layer 3" 37 x 11, "Column 2" 50 x 9, "Mandala Gen" 70 x 9,
"Composition Monitor" 121 x 12, "B" 6 x 9, "M" 7 x 8. Cap height 9 px maps to a
12 px font; no letter-spacing. Use `QFont::Normal`; do not synthesise bold except
for badges.

## 4. Global chrome

- Menu bar 21 px, `#343434`, followed by a 3 px `#000000` separator.
- Panel background `#2C2C2C`, grid board `#3A3A39`.
- Every major pane is separated by **3 px black**.
- Panel tabs (Sources / Effects / Files) are 23 px tall; the active tab is `#121212`.
- Reference window 1911 x 1002; layout is fixed-pixel, not percentage based.

## 5. Grid

```
x=0                       422 432                         1240 1244
+---------------------------+ +-----------------------------+ +---------+
| layer strip (422 px)      | | 9 x 88 cell + 2 gap = 808   | | preview |
+---------------------------+ +-----------------------------+ +---------+
                              ^ 10 px divider (2 px #925372 at x426..427)
```

| Metric | Value |
|---|---|
| Layer strip width | **422 px** (x 0..421) |
| Strip/grid divider | 10 px: 1 edge + 3 black + **2 accent** + 4 black |
| First cell x | **432** |
| Cell width | **88 px** |
| Horizontal gap | **2 px** |
| Column count in reference | 9, total 808 px, x 432..1239 |
| Column header height | **41 px** = 21 px trigger strip + 20 px name row |
| Header trigger strip | `#292929`; white 5x5 square; selected column shows a green play triangle |
| Header name row | 20 px; unselected `#3A3A39` / `#C8C8C8`; selected `#80FFD2` / `#0F1D18` |
| Body top | y = 70 |
| Thumbnail height | **68 px** |
| Title bar height | **20 px**, at the **bottom** of the cell |
| Cell height | **88 px** |
| Vertical gap | **3 px** |
| Row pitch | **91 px** |
| Cell radius | **0 px** (square) |
| Cell border (empty/loaded) | none |
| Empty cell content | **no "+" symbol** in the reference |

The layer rows in the screenshot: y 70..157 (Layer 4), 161..248, 252..339, then
the strip continues to y 360 with the empty board. Rows are top-aligned; remaining
board is `#3A3A39`.

Above the strip, y 26..69 is a 44 px band: 21 px panel-tab row (the "Composition"
tab lives at its left), 20 px empty header row and the 3 px gap. The reference has
no CLEAR ALL button there; RONA's CLEAR ALL can occupy that band at strip width.

## 6. Layer strip anatomy

One row = 91 px: control area 67 px + 1 px separator + name row 20 px + 3 px gap.
Relative coordinates (x from strip left, y from control top):

| Component | x | y | w | h | Notes |
|---|---|---|---|---|---|
| X (clear) | 0 | 0 | 45 | 67 | full-height, momentary |
| B (bypass) | 47 | 0 | 47 | 44 | checkable |
| S (solo) | 96 | 0 | 47 | 44 | checkable |
| Blend dropdown | 47 | 45 | 96 | 22 | label "Add", right arrow |
| M fader | 145 | 0 | 20 | 67 | handle 20x22, letter inside |
| A fader | 167 | 0 | 19 | 67 | handle 20x22, `#925372` |
| V fader | 188 | 0 | 19 | 67 | handle 20x22, `#4D8C75` |
| Layer mini monitor | 209 | 0 | 90 | 67 | `#191817`; empty in reference |
| Top "S" / sync | 300 | 0 | 89 | 21 | 28x21 "S" button, centred; rest of row empty |
| Dropdown 1 (gear) | 300 | 22 | 44 | 22 | icon + caret |
| Dropdown 2 (autopilot) | 346 | 22 | 43 | 22 | icon + caret |
| Transport (prev/pause/next) | 300 | 45 | 89 | 22 | three icons |
| T | 391 | 0 | 31 | 44 | transition toggle |
| Blend name ("Alph") | 391 | 45 | 31 | 22 | transition blend |
| Name bar | 0 | 68 | 143 | 20 | unselected `#3A3A39`; selected `#80FFD2` |
| Bus A | 145 | 68 | 20 | 20 | sits in the name row |
| Bus B | 167 | 68 | 19 | 20 | sits in the name row |

- All control gaps are 2 px black.
- Fader letters are **inside** the moving handle, not below the track. Handle height
  is 22 px; the rest of the 67 px column is `#252525`. M handle is `#3A3A39` at
  100% (brief: `#C35839` below 100%).
- Bus A/B are in the name-bar row, not the control row. Both off = None.
- Name bar is at the **bottom** of the strip, not the top.
- The reference shows no numeric transition duration; only T + "Alph".
- Reference strip has a **layer mini monitor** 90x67, not a 200 px thumbnail.

## 7. Clip cell anatomy and states

| Element | Measurement |
|---|---|
| Thumbnail | 88 x 68, fit 16:9 letterbox, background `#191817` |
| Title bar | 88 x 20 at the bottom, `#3A3A39`, text 12 px `#FFFFFF`, left padding 6 |
| Radius | 0 |
| Empty cell | thumbnail `#191817`, title bar `#3A3A39`, no icon |
| Loaded cell | thumbnail content + title |
| Playing | **2 px `#80FFD2` border around the thumbnail only**; title bar unchanged |
| Selected / previewed clip | title bar `#80FFD2`, text `#0F1D18` |
| Selected column | header name row `#80FFD2`, text `#0F1D18`, trigger strip shows green triangle |
| Selected layer | name bar `#80FFD2`, text `#0F1D18` |

Not present in the reference (values from the brief, to be approved): queued
(`#FF9F0A` border + "Q"), error (`#C35839` + "!"), bypass/solo dim 0.45, hover
border, pressed 1 px offset, drag hover `#10201E` + accent, transition progress bar
under the name bar.

The reference only demonstrates playing and clip-preview/selection. It does not
show a magenta preview colour; selection and playing both use `#80FFD2`.

## 8. Preview and output panel

Right pane x 1244..1910 = **667 px** wide, separated from the grid by 4 px black.

| Block | y | Height | Notes |
|---|---|---|---|
| Preview title bar | 26..48 | 23 | `#2C2C2C`, 12 px `#C8C8C8`, centred "Preview Monitor" |
| Preview body | 50..323 | 274 | `#151514`; 16:9 content 416 x 234, inset 20 px vertical, centred; checker 8 px |
| Preview footer | 325..348 | 24 | `#2A2A2A`, left "Preview - Clip - ... - 1920x1080", right Fit / hand / gear |
| gap | 349..351 | 3 | black |
| Composition title | 352..374 | 23 | `#2C2C2C`, "Composition Monitor" |
| Composition body | 376..649 | 274 | content 487 x 274 (16:9, height-fit, no inner padding) |
| Composition footer | 651..674 | 24 | `#2A2A2A`, "Composition - 1920x1080", gear |
| gap | 675..677 | 3 | black |
| Sources/Effects/Files tabs | 678..700 | 23 | active `#121212` |

Checkerboard: 8 x 8 px, alternating `#383838` / `#000000`.
The reference monitor title bars are not red and contain no source selector; the
footer holds Fit and the monitor menu. The brief's header source selector is an
extension (section 12).

## 9. Selection model (UI only)
- `selectedClip(layer,column)`, `selectedLayer`, `selectedColumn`, `selectedGroup`.
- Selecting a clip also marks its layer.
- Inspector follows the most specific selection: clip > layer > group > composition.
- Preview follows the selection, unless the preview source selector is set to a
  fixed source.
- Selection never changes the output.
- Esc clears the preview; Esc twice clears all layers.
- Clicking empty grid space does not change selection.

Reference ambiguity: the screenshot shows a selected/previewed clip (Text Animator,
green title bar) on a layer whose name bar is not green, while Layer 1 (playing
Mandala) has the green name bar. This is possible because the preview footer is in
"Clip" mode. Decision: RONA keeps the brief's coupling (clip selection selects its
layer) and treats the preview source selector as an independent override.

## 10. Interaction matrix

Copied from the brief; reference confirms the bottom title bar and thumbnail/title
split. Items marked * are not verifiable from a still screenshot.

| Input | Output | Preview | Selection |
|---|---|---|---|
| Click thumbnail | trigger clip | follows trigger (preview + program) | clip + layer |
| Click title (bottom bar) | none | clip only | clip + layer |
| Shift+click thumbnail | none | clip | clip + layer |
| Click layer name | none | layer | layer |
| Click group name | none | group | group |
| Click column header | trigger column | unchanged | column |
| Right-click cell | context menu | - | cell |
| Double-click title | rename inline | - | - |
| Click M/A/V/B/S/X | change layer | follows | layer |
| Esc | - | clear preview | - |
| Esc twice | clear all | - | - |
| 1..9 | trigger column | - | column |

Trigger pipeline: trigger -> beat snap (if quantise on) -> fade out/in using layer
or clip transition -> autopilot. Feedback under 50 ms, no layout shift. A second
trigger cancels the previous queue (last click wins). Empty slot ejects through the
transition. Retrigger restarts (generation++). Piano starts on press and ejects on
release. `ignore_column` is skipped by column triggers.

## 11. Things the screenshots cannot answer

- Hover/pressed/checked borders and 1 px press offset.
- Queued, error, drag-hover, bypass/solo opacity.
- Transition progress indicator.
- Exact font family/weight (Inter substituted), animation timing.
- Inline rename editor styling.
- Preview source selector and monitor menu contents.
- Master fader: not visible in the full-layout screenshot.

These stay as brief-defined behaviour with the proposed palette until approved.

## 12. Conflicts: brief vs measured reference

| # | Brief hypothesis | Reference | Recommendation |
|---|---|---|---|
| 1 | Palette `#0E0E10`/`#4FE6DA`/`#C22596` | `#3A3A39`, `#2C2C2C`, `#80FFD2`, no magenta | Use measured palette for parity; keep `#C35839` for M low and queued/error accents. |
| 2 | Preview = magenta dashed; selected = white | Preview/selected = green title bar; playing = green 2 px border | Use green title bar + border; if a distinct preview colour is required, use `#C22596` only as an extra. |
| 3 | Cell 103 px wide; title top 13 px | Cell 88x88; title bottom 20 px | Use 88x88, title bottom. |
| 4 | Empty cell shows "+" | Empty cells are blank | Use blank; adding "+" breaks parity. |
| 5 | M/A/V thin 14x40 with label below | Thick 20x67 handle, letter inside; A mauve, V green | Use reference fader widget. |
| 6 | X/B/S 20x14 | X 45x67; B/S 47x44 | Use reference sizes. |
| 7 | Name bar top 155x21 | Name bar bottom 143x20 | Use bottom name bar. |
| 8 | Header ~28 px | 41 px (21 trigger + 20 name) | Use 41 px. |
| 9 | Layer transport + mini monitor optional | Monitor 90x67 and 3-row transport are present | Include monitor + transport (ask). |
| 10 | Transition time visible | Only T + blend name visible | Put duration in the T tooltip/popup, or widen the block (ask). |
| 11 | Preview source selector in header | Footer Fit/hand/gear only | Add a compact selector without moving the footer controls (ask). |
| 12 | Master + crossfader in preview pane | Crossfader at bottom of main window; master not visible | Keep RONA's right-pane master/crossfader and restyle, or move to bottom (ask). |
| 13 | Preview monitor 16:9 letterbox black | Preview content 416x234 with 20 px inset and checkerboard; composition 487x274 | Use 16:9 fit, 20 px inset and checkerboard for preview; black letterbox for output. |
| 14 | Accent `#4FE6DA` | `#80FFD2` | Use `#80FFD2` for parity. |

## 13. Proposed implementation after approval

1. `src/ui/layout_metrics.h`: `kRowHeight 91`, `kStripWidth 422`, `kCellWidth 88`,
   `kCellHeight 88`, `kThumbHeight 68`, `kTitleHeight 20`, `kGapX 2`, `kGapY 3`,
   `kHeaderHeight 41`, `kHeaderTriggerHeight 21`, `kHeaderNameHeight 20`,
   `kNameBarWidth 143`, `kNameBarHeight 20`, `kDividerWidth 10`,
   `kMonitorTitleHeight 23`, `kMonitorFooterHeight 24`, `kFontXs/Sm/Md`.
2. New `layer_strip.{h,cpp}`, `mini_fader.{h,cpp}`, `icon_button.{h,cpp}`.
3. `clip_cell` becomes one custom-painted widget with thumbnail/title hit regions.
4. `main_window` selection state + preview source binding; replace Monitors section
   chrome without touching playback/render.
5. `theme.cpp`: tokens table + QSS; vertical fader QSS.
6. Docs update at the end of `docs/phase-1.md`.

## 14. Verification plan

- Build + unit tests after each step.
- Screenshot at 100% with 4 layers x 9 columns and at least 6 clips.
- Overlay 50% + absolute diff; report edge deltas per component and Delta-E per
  region; accept +/-1 px and Delta-E <= 2.
- States: empty, loaded, playing, queued, preview, selected, bypass, solo, hover,
  pressed, transition to `docs/ref/states/`.
- Preview panel in clip, layer, composition modes vs `resolume-preview.png`.

## 15. Approval and implementation

Approved by the user ("semua rekomendasi") on 2026-12-09. Implemented in
`src/ui/layout_metrics.h`, `layer_strip.*`, `mini_fader.*`, `icon_button.*`,
`column_header.*`, `clip_cell.*`, `main_window.*` and `theme.*`. `docs/ref/rona-grid.png`
and `docs/ref/states/` hold the final screenshots. The preview source selector was later
removed on request and replaced by an **Apply Transform** button in the preview title bar;
Preview always follows the selection (Studio: selection only; Live: selection or
composition). Trigger clicks now move the preview and program (Studio takes them
immediately); the small title hit target previews only. The Layer tab now carries pan,
blend, M/A/V, column-trigger mode and audio-bus routing; the Composition tab carries the
bus mixer; the live renderer applies the layer/clip transition blend during the fade.
Undo/redo covers structural and property edits via snapshots (Edit menu, Ctrl+Z/Ctrl+Y).
All parameter bars use the Resolume flat slider style (QSlider QSS + `FlatSlider` +
`ModSlider`), replacing the OBS-like groove/handle look.
Known deviations are listed at the end of `docs/phase-1.md` (flat preview
background instead of checkerboard, shorter monitor bodies because the pane carries extra
transport/master controls, layer/group preview approximated with the active clip,
gear/autopilot placeholders, transition time edited through the T dialog).
