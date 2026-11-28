# Launcher kit specification

Status: final for launcher kit contract version 0.1 (`UI_KIT_VERSION_STRING` in `src/ui_kit/kit.h`).
Every module is implemented. Values are the as-built kit defaults; where the code and this document
disagree, the code is the reference and this document is wrong. Known gaps are listed in "Known
limitations and open items" at the end.

Normative words: MUST and MUST NOT are conformance requirements. SHOULD marks the default that needs a
written reason to deviate from. MAY marks an allowed option. Everything else is description.

Units: `dp` (density-independent pixels) at the 1280 x 800 reference size. Pixels = `round(dp * scale)`
(`Theme::dp`). Colours are sRGB hex; `@NN%` is alpha. Times are milliseconds unless marked.

---

## 1. Purpose, scope and principles

### 1.1 What the kit is

A pre-game launcher design and a game-agnostic implementation of it for static-recompilation ports of
console games. The launcher is the window that appears before the game: it selects the game media, edits
graphics, display, audio and control settings, offers tools (updates, caches, diagnostics), and hands off
to the game window when the player presses Play.

The kit has two tiers (see `src/ui_kit/kit.h`):

| Tier | Files | Depends on |
|---|---|---|
| core | `kit_tokens`, `kit_motion`, `kit_draw`, `kit_icons`, `kit_fonts`, `kit_widgets`, `kit_search`, `kit_backdrop`, `kit_shell`, `kit_pad`, `kit_capture` | Dear ImGui public API (v1.91.0) and the C++ standard library only |
| host | `kit_host.h` plus one `kit_host_<platform>.cpp` | the platform, renderer and ImGui backend headers |

Nothing in the kit includes game or SDK headers. The game reaches the kit through callbacks
(`ShellCallbacks`, `host::Callbacks`) and plain data (`GameBrand`, `PageDesc`, `SettingMeta`).

### 1.2 What the kit is not

- Not a settings store. The game owns its settings, the dirty flag and the file format.
- Not an input layer. The game reads controllers and passes a button mask (`PadFeed`).
- Not a file dialog, image decoder or network client. Pages supply these.
- Not only a launcher: the same tokens, fonts and widgets serve an in-game overlay in `Density::Compact`
  inside the game's own Dear ImGui context (15.4).

### 1.3 Readers

- **Kit adopter**: a project on the same recompiler SDK and renderers that copies `src/ui_kit/` and
  writes a brand, a page table and the glue. Function names in this document are the exact kit API.
- **Contract implementer**: a project with a different host (for example a Vulkan-only renderer) that
  ports the core tier and writes its own `host::Run` and `TextureBackend` (15.2), or re-implements the
  design from the tables in sections 2 to 7. Every value needed to reproduce the look is stated here.

### 1.4 Design principles

| Principle | Consequence |
|---|---|
| Fast | Page switches are instant. No splash, no intro. Almost nothing animates; what does is 60 to 180 ms. An idle launcher stops rendering shortly after the last activity. |
| Calm | Dark neutral surfaces, one blurred backdrop, no decorative motion. Status is quiet until it matters. |
| Gamepad-first | Every content control, Save and Exit are reachable with the D-pad; pages switch with the shoulder buttons; Start plays from any page; text entry is never required. 1280 x 800 is the reference size. |
| Two accent roles | One fill colour that carries text and one indicator colour derive the whole theme (section 5). Contrast is enforced numerically, not by eye. |
| Nothing depends on the host | Fonts and icons are embedded; the backdrop is generated in code; no system theme, font or image is read. |
| Explicit saving | Nothing is written unless the user changed something. Save is a chip; Play saves pending changes. Exit never writes. |
| Deterministic under test | Captures run with a frozen animation clock, without the pointer, and with a deterministic backdrop, so two runs give byte-identical images. |
| Copyright-clean | No game art, no third-party launcher assets, permissively licensed fonts only (section 13). |

---

## 2. Shell anatomy

### 2.1 Frame at the reference size (top tabs, the default layout)

```
x=0                                                                                       x=1280
+-----------------------------------------------------------------------------------------+ y=0
| (o) (Q Search settings   Ctrl+F)      Title - Page     [Check for updates] [> Play]  _ X |  title bar 36
+-----------------------------------------------------------------------------------------+ y=36
|                                                                                         |  12
|                ( [ Play ] Graphics  Display  Audio  Controls  Tools )   track 638 x 40  |
|                                                                                         |  6
+-----------------------------------------------------------------------------------------+ y=94
|                  x=180 +--------------------- 920 ----------------------+ x=1100         |  10 top pad
|                        | banner (optional, InfoBar)                     |                |
|                        | +--------------------------------------------+ |                |
|                        | | summary card: 5 stat columns               | |  (page 0 only) |
|                        | | [> Play <game>]   hint text                | |                |
|                        | +--------------------------------------------+ |                |
|                        | SECTION LABEL                                  |                |
|                        | +--------------------------------------------+ |                |
|                        | | row: label / description        [control] | |               ||  scrollbar
|                        | |--------------------------------------------| |               ||  at the
|                        | | row ...                                    | |               ||  region edge
|                        | | > Advanced (n)                             | |                |
|                        | +--------------------------------------------+ |                |
|                        +------------------------------------------------+                |  24 bottom pad
+-----------------------------------------------------------------------------------------+ y=770
| * Unsaved changes  [Save settings]      [LB RB] Page  [A] Select  ...   [Exit]  v1.2.3   |  status bar 30
+-----------------------------------------------------------------------------------------+ y=800
```

### 2.2 Frame, sidebar layout

```
+--------------------------------------------------------------------------+ y=0
| title bar (as 2.1)                                                       |  36
+------------------+-------------------------------------------------------+ y=36
| GAME             |   x=292 +---------------- 920 ----------------+       |
| |> Play          |         | summary card / sections / cards     |       |
| PICTURE          |         |                                     |       |
|    Graphics ...  |         +-------------------------------------+       |
+------------------+-------------------------------------------------------+ y=770
| status bar (as 2.1)                                                      |  30
+--------------------------------------------------------------------------+ y=800
   rail 224
```

### 2.3 Regions

| Region | Size (dp) | Contents | Behaviour |
|---|---|---|---|
| Title bar | full width x 36 (`Theme::titlebar_height`) | left: brand mark 16 (an `accent_bright` ring with a centre dot) after 12 padding, search pill 240 x 24 after a 12 gap; centre (absolute): brand title in `body_strong` `text_primary`, an em dash in `text_tertiary` with 6 on each side, page title in `body` `text_secondary`; right, from the edge: 6 padding, window buttons 34 x 28 (when shown), 12 gap, Play chip, title chips 8 apart | Drag region with a custom frame (2.6). Centre text takes no pointer input. Not in D-pad order. |
| Tab strip | full width x 58: 12 top, 40 track (`Theme::tabstrip_height`), 6 bottom | centred pill track, `page_count x 105 + 8` wide, one segment per page | Only in `NavLayout::TopTabs`. Not in D-pad order. |
| Nav rail | 224 wide (`Theme::rail_width`), between title bar and status bar | 14 top padding, group captions and page items | Only in `NavLayout::Sidebar`. Collapses to 64 (`Theme::rail_collapsed_width`) when the window is narrower than 1100. Not in D-pad order. |
| Content | the remaining area; scrolls vertically | one column, centred, `min(920, region width - 32)` wide (`Theme::content_max_width`) in both layouts; 10 top and 24 bottom padding; 8 (`ItemSpacing.y`) between stacked blocks | Only this region scrolls; the scrollbar (12) sits at the region's right edge, not the column's. Banners render at the top of the column. Scroll resets to the top on a page switch. |
| Status bar | full width x 30 (`Theme::footer_height`) | 12 side padding, 14 gaps; left: status dot 7, 7 gap, status text, Save chip while dirty; right: hint row, Exit chip (2.6), version label | Always visible. The Save and Exit chips are in D-pad order (7.4). |

The title bar and status bar are `Glass::Strong` panes with a `border_strong` hairline; the rail is a
`Glass::Normal` pane with a `border` hairline. All three are baked into the backdrop texture (9.5).

Vertical budget at 800 dp, tabs layout: 36 + 58 + 676 content + 30. Sidebar layout: 36 + 734 + 30.

Rationale: the reference design uses a 32 px title bar, a 40 px pill track, an 878 px content column and
a 22 px status bar in a 1040 x 780 window. The kit keeps the track and grows the bars slightly for a 1280
x 800 handheld screen read at arm's length.

### 2.4 Scaling

| Rule | Value |
|---|---|
| Layout unit | dp; `Theme::dp(v) = round(v * scale)`; spacing scale `Theme::space(n) = dp(4n)` |
| Reference client size | 1280 x 800 dp (`host::Config::width_dp`, `height_dp`) |
| Fallback client size | the game glue picks 1180 x 740 dp when 1280 x 800 dp at the current scale does not fit the primary monitor's work area (Windows), or when a decorated Linux desktop is smaller than 1280 x 864; captures and borderless windows always use 1280 x 800 |
| Interface zoom | a game MAY draw at a multiple of the host's scale: it passes `scale x zoom` to `BuildTheme` and `LoadFonts`. The reference launcher uses 1.1 and, on Windows, opens the window at 1280 x 800 dp x 1.1 when that fits, so the layout keeps its room; captures and the Linux window stay 1280 x 800 with the zoomed content. |
| Minimum client size | `host::Config::min_width_dp` x `min_height_dp` (defaults 960 x 600; the reference launcher uses 1040 x 620), enforced by the host for a resizable window |
| Size override | `--launcher-size <W>x<H>` (dp, 640..7680 x 400..4320) for layout review at any size, also in captures; `--launcher-maximized` starts maximized |
| Windows scale | monitor DPI / 96, clamped to 1.0..2.5. Client size = size in dp x scale; if that still exceeds the work area the host clamps the client and keeps the scale (it logs the clamp). |
| Windows DPI change | Per-Monitor-V2: adopt the suggested window rect at once, rebuild fonts, style and backdrop on the next loop iteration, never mid-frame (9.4). |
| Linux scale | `forced_scale` when set, otherwise 1.0. On a high-density compositor SDL scales the 1:1 output. |
| Forced scale | `--launcher-scale 0.75..3.0` sets `host::Config::forced_scale`; out-of-range values mean automatic. A forced scale survives DPI changes. |

A launcher SHOULD stay usable by scrolling, not by clipping, down to its minimum client size. The scale is
never lowered to make the window fit. Above the reference size the content column keeps its maximum width
and stays centred; the bars and the backdrop span the window.

Narrow-width behaviour, as built:

1. Centred title: the full title, else `GameBrand::short_title`, else the page title alone, else nothing;
   the first that fits between the left and right clusters with 12 clearance.
2. Tab strip: segments shrink evenly from 105 to fit `window width - 32`; when the widest semibold label
   plus 20 no longer fits a segment, every segment shows its page icon only.
3. Sidebar: the rail collapses to icons below a window width of 1100.
4. Status bar: the hint row is dropped as a whole when it does not fit; the status text is cut with an
   ellipsis; the Save chip, Exit chip and version label stay.

Title-bar chips and the search pill do not collapse; keep chip labels to two words.

### 2.5 Layout as a pure function

`ComputeShellLayout(ImVec2 display_size_px, const Theme&, const ShellConfig&)` returns `ShellLayout`
(`titlebar`, `nav`, `content`, `footer` and the centred `column`, rects in pixels, plus
`rail_collapsed`). A zero-area rect means the region is absent. `DrawShell` and the backdrop bake
(`ChromeRects`) both use it, so baked panes and live widgets line up to the pixel. A non-kit host MUST
keep this property: one layout function, two consumers.

### 2.6 Window frame

| Context | Frame | Title bar | Window buttons | Exit chip |
|---|---|---|---|---|
| Windows (default) | borderless, title bar drawn in the client area (`host::Config::custom_frame`, `ShellConfig::custom_titlebar`); resizable | full, draggable | minimize, maximize / restore and close (`ShellConfig::show_window_buttons`, `show_maximize_button`) | only while a gamepad is connected |
| Windows, `XBE_LAUNCHER_NATIVE_FRAME` set | native caption | drawn (search, chips, Play chip), not draggable | none in the client area | always |
| Linux desktop | SDL window with system decorations, resizable | drawn, not draggable | none | always |
| Steam Deck, Gamescope, or a desktop exactly 1280 x 800 | borderless (`host::Config::borderless`, set when `SteamDeck=1` or the desktop is exactly 1280 x 800), not resizable | drawn, not draggable | none | always |

The status bar shows the Exit chip whenever `show_window_buttons` is false and also whenever a gamepad is
connected, because a controller cannot reach the title bar.

Custom-frame rules (Windows):

- The drag region is `ShellResult::drag_rect` (the title bar) minus `ShellResult::no_drag_rects` (search
  pill, chips, Play chip, window buttons), in Dear ImGui display coordinates. The host answers
  `WM_NCHITTEST` with `HTCAPTION` inside the drag region and `HTCLIENT` elsewhere, using the rects of the
  last rendered frame.
- The window is resizable (`host::Config::resizable`): the outer 6 dp of the client area answer
  `WM_NCHITTEST` with the resize codes (not while maximized), the style keeps the thick frame and the
  maximize box, so dragging to a screen edge, Win + arrow keys and a double-click on the drag region snap,
  dock and maximize as for any window. The maximize button returns `ShellResult::toggle_maximize` ->
  `WindowRequest::toggle_maximize`; the host reports the state in `Frame::maximized`, which the game passes
  as `ShellInput::window_maximized` so the button shows "restore". The two glyphs are drawn, not taken from
  the icon font.
- While the user drags a border or the title bar, Windows runs its own message loop; the host keeps the UI
  drawn and resized from a timer in that loop, with the same rebuild and frame steps as its own loop.
- Alt+F4, the taskbar and the system menu close the window as an OS close (`closed_by_os`): no write.
- Minimize comes back through `WindowRequest::minimize`; the host calls the platform minimize.
- The window keeps the DWM drop shadow, the Windows 11 rounded corners and a dark 1 px border.
- The taskbar icon comes from the executable's icon resource (`host::Config::icon_resource_id`).

---

## 3. Navigation model and page taxonomy

### 3.1 Page registry

A launcher is an ordered array of `PageDesc` (in `src/ui_kit/kit_shell.h`) passed to `DrawShell`. Both
navigation layouts are generated from the same array.

| Field | Meaning | Rules |
|---|---|---|
| `id` | stable key (`"play"`, `"graphics"`, ...) | lowercase ASCII; never changes once shipped; also the ImGui id scope of the page body |
| `title` | tab and rail label, title-bar page name | one or two words, sentence case |
| `group` | navigation group caption | consecutive pages with an equal string share one caption (rail only); drawn in ASCII uppercase |
| `icon` | `Icon` value | used in the rail and in collapsed tabs |
| `description` | one line about the page | MAY be empty; for `PageHeader` |
| `draw` | `std::function<void(PageContext&)>` | draws the page body; `PageContext` carries `page_index`, `content_width_px` (the column width) and `appearing` (first frame after a switch) |
| `settings`, `settings_count` | the page's `SettingMeta` table | registered into the search index; MAY be null. The table and its strings MUST outlive the shell state |
| `attention` | optional `std::function<bool()>` | true shows a 6 dp `accent_bright` dot on the nav item (media missing, update ready) |

`SettingMeta` (in `src/ui_kit/kit_widgets.h`): `id` (unique across the app, dotted, for example
`display.present_mode`), `label`, `description` (one line, may be null), `keywords` (space separated, may
be null), `advanced` (true: the row lives in the page's Advanced section). The same table drives the
rows, the search box and quick find, so a setting cannot be visible but unsearchable. A page that hosts
shared panels registers the concatenation of their tables. The index is rebuilt when the page count or a
table pointer, count or page title changes.

### 3.2 Canonical pages

| Index | id | Title | Group | Icon | Belongs here |
|---|---|---|---|---|---|
| 0 | `play` | Play | Game | `Icon::Play` | summary card with the large Play button; game media (disc image row with status, Browse and system dialog buttons); quick hardware preset; launcher behaviour (skip launcher next time); plugin availability badges |
| 1 | `graphics` | Graphics | Picture | `Icon::Sparkle` | upscaler, quality, sharpness, render-resolution and aspect options; texture options; shader and pipeline cache status |
| 2 | `display` | Display | Picture | `Icon::Monitor` | display mode, target display, resolution; frame-rate cap and present mode; interface aspect options |
| 3 | `audio` | Audio | Sound & input | `Icon::Speaker` | output layout, master volume, mute, mute on focus loss; game mix sliders |
| 4 | `controls` | Controls | Sound & input | `Icon::Gamepad` | input mode, mouse sensitivity and aim options; controller rumble; key and button bindings (rebind capture is a game modal) |
| 5 | `tools` | Tools | System | `Icon::Wrench` | updates (version, check now, check on startup); maintenance (shortcuts, cache clear); cheats and trainers; diagnostics; launcher appearance |

The rail draws the captions `GAME`, `PICTURE`, `SOUND & INPUT`, `SYSTEM`, straight from `PageDesc::group`
(ASCII letters are uppercased, with 1 dp letter spacing). There is no other caption source.

Placement rules:

- Settings that change what the game does at boot go on the page whose title names the subsystem, not on
  Play. Play only repeats the few facts a player checks before starting (summary stats).
- The launcher's own appearance settings live on Tools, in an "Appearance" or "Launcher" section, so the
  four content pages stay about the game. A game MAY expose layout, accent, reduced motion and a backdrop
  picture there (11.2).
- A setting appears on exactly one page. Cross-page shortcuts use search, not duplicate rows.

### 3.3 Required and optional pages

| Page | Status | Notes |
|---|---|---|
| Play, Graphics, Display, Audio, Controls, Tools | required, in this order, at indices 0..5 | a game with nothing for one of them still shows the page with an explanatory row; indices are relied on by tests and documentation |
| Media (multi-disc or multi-file management) | optional | for up to 4 discs, a "Game media" section on Play listing each disc with its status is preferred; a separate page is for larger sets, per-disc options or swap order |
| Saves (memory cards, save import and export, slots) | optional | group Game |
| Mods / patches | optional | group System |
| Cheats | optional as its own page | default home is a section on Tools |

Optional pages MUST be appended after Tools (index 6 and up) so the canonical indices stay stable. They
SHOULD use group System, or a new trailing group; a Game-group page appended after Tools starts a second
Game caption in the rail, which is acceptable but SHOULD be avoided by moving the content into a Play
section instead.

### 3.4 Tab strip versus sidebar

| Aspect | Tab strip (`NavLayout::TopTabs`, default) | Sidebar (`NavLayout::Sidebar`) |
|---|---|---|
| When | default for every launcher | user preference; recommended when more than 8 pages exist |
| Groups | not shown | captions above each run |
| Icons | only when labels do not fit | always |
| Content column | 920 | 920 |
| Preference | `[launcher] layout = "tabs"` (omitted while default) | `[launcher] layout = "sidebar"` |
| One-run override | `--launcher-layout tabs` | `--launcher-layout sidebar` |

The layout is a presentation of the same registry: switching layouts keeps the active page; it changes
the baked chrome, so the game re-bakes the backdrop (9.5).

### 3.5 Page switching

- Pointer: click a tab segment or rail item (ignored while a game modal is open).
- Gamepad: L1 (`kPadL1`) previous page, R1 (`kPadR1`) next page; wraps at both ends. L1 and R1 never
  reach Dear ImGui (7.2), so they page even while a slider has focus.
- Keyboard: Ctrl+Page Up / Ctrl+Page Down, with key repeat. Ctrl+Tab is deliberately unbound (7.3).
- Programmatic: set `ShellState::requested`; `DrawShell` consumes it on the next frame, also while a game
  modal is open. The command line, search and quick find use this.
- Gamepad and keyboard paging are suspended while `ShellInput::modal_blocking` is true (file browser,
  key-rebind capture) and while quick find is open (where L1 / R1 jump between page groups).
- On every switch `ShellCallbacks::on_page_changed(from, to)` fires; the game cancels page-scoped state
  there (for example a pending key-rebind capture).
- After a gamepad or keyboard switch, and after any switch while navigation is visible, focus moves to
  the first focusable item of the new page (the Play button on page 0), unless a search jump is about to
  focus a specific row.
- Switches are instant: the new page draws completely on the next frame and its scroll starts at the top.
  The optional content fade (`ShellConfig::content_fade`, 6.1) is off by default.

### 3.6 Stable index and `--launcher-tab`

`--launcher-tab N` (and `--launcher-tab=N`) opens page N, the 0-based position in the page array. The
parser (`src/common/launcher_cli.cpp`, `kMaxPage`) clamps N to 0..5; the game glue clamps it again to
`page_count - 1` and `DrawShell` clamps `ShellState::active`. A launcher with optional pages MUST raise
`kMaxPage`. The index is never persisted.

---

## 4. Component library

Conventions for every component:

- Sizes are dp from the active `Theme` (`ui_kit::T()`); widgets take pixels only in `_px` parameters.
- Every interactive component is an ImGui item (usually an `ImGui::InvisibleButton`) plus draw-list
  rendering, reachable by D-pad or arrow keys unless stated, with the kit focus ring (`draw::FocusRing`)
  while it has focus and navigation is visible. Transitions use `motion::Tween*` keyed by the widget id.
- Kit colours are multiplied by `ImGuiStyle::Alpha`, so `ImGui::BeginDisabled` (`DisabledAlpha` 0.5) and
  the Advanced fade dim kit visuals like native widgets.
- Labels are plain UTF-8 (a `##suffix` is not drawn); icons are `Icon` values, never embedded code
  points. Without an icon font, the status, chevron, check, close and play icons become vector shapes;
  others are omitted.
- "(reference: ...)" marks a measurement of the reference design that the kit deliberately differs from.

### 4.1 Tab strip

Kit: `int TabStrip(const char* id, const NavItem* items, int count, int selected, float tab_width_px =
0)`; returns the clicked index or -1. `NavItem` carries `label`, `icon`, `group`, `attention`.
`tab_width_px > 0` fixes every segment (the shell passes 105 dp, shrunk to fit, 2.4); 0 sizes segments to
`max(96, widest semibold label + 36)` and shrinks them to the available width.

| Part | Value |
|---|---|
| Track | height 40 (`tabstrip_height`), pill radius, padding 4, track fill (`neutral[0]` @42%; Software: `Mix(glass, neutral[0], 0.55)`), 1 dp `border` |
| Segment | equal widths; 32 tall (track minus padding); radius 16 |
| Selected pill | vertical gradient `neutral[6]` to `Mix(neutral[4], neutral[5], 0.7)`, 1 px top highlight `neutral[9]` @16% (GPU tier); flat mid colour on the Software tier |
| Label | selected: `body_strong`, `text_primary`; unselected: `body`, `text_secondary`; icon 16 with an 8 gap when shown |
| Hover | `glass_subtle` x 1.6 wash on the segment, label toward `text_primary`, over `dur_fast` (60 ms) |
| Attention dot | 6 diameter, `accent_bright`, 12 from the segment's right edge, 8 from its top |

The pill slides to the new segment over `dur_normal` (120 ms), `Ease::OutCubic`. Segments are not in
D-pad order. Do not: put more than 8 pages in the strip, add close buttons, or animate the content.

### 4.2 Nav rail

Kit: `int NavRail(const char* id, const NavItem* items, int count, int selected, float width_px)`;
`width_px < Theme::rail_width` collapses to icon-only.

| Part | Value |
|---|---|
| Pane | 224 wide, `Glass::Normal`, 1 dp `border`; items start 14 below the title bar |
| Group caption | `caption_strong` (12 semibold), uppercase, 1 dp letter spacing, `text_tertiary`; 4 above the first caption, 14 above later ones, 6 between caption and item; inset 20 |
| Item | height 36 (`control_height + 4`), 10 side padding, 2 between items, radius `radius_md` (Software: `radius_sm`); icon 16, 10 inner padding, 10 gap to the label; label `body` (selected `body_strong`) |
| Selected item | `accent_subtle` fill plus a 3 dp `accent_bright` mark on the left edge, inset 8 top and bottom; both slide vertically over `dur_normal` |
| Hover | `glass_subtle` x 1.6 wash over `dur_fast`, label toward `text_primary` |
| Collapsed | 64 wide, 8 side padding, icon centred, captions replaced by a 14 gap and a hairline divider, label in a tooltip (the first letter when the item has no icon) |
| Attention dot | 6 diameter, `accent_bright`, right end of the item (collapsed: top right of the icon) |

Not in D-pad order. Do not: nest items or put actions in the rail.

### 4.3 Section label and page header

Kit: `void SectionHeader(const char* title, const char* subtitle = nullptr)`; page title line: `void
PageHeader(const char* title, const char* description, Icon icon = Icon::None)`; `void Spacer(int
space_units = 2)` leaves exactly `space(n)` below the previous item.

| Part | Value |
|---|---|
| Section label | `caption_strong` (12 semibold; reference: 13), `text_secondary`, inset 4, 6 above (Compact 2), 2 below plus item spacing |
| Subtitle | `caption`, `text_tertiary`, same line after a 10 gap when at least 40 remain, otherwise dropped |
| Page header | title in the `title` face (22), optional icon 22 in `accent_bright` with a 10 gap, description in `body` `text_secondary` 4 below (wraps), 6 below the block |

The title bar already names the page, so pages SHOULD NOT draw a second large title; `PageHeader` is for
pages that need a description line. Do: one label per card; never use it as a button or for status.

### 4.4 Card

Kit: `bool BeginCard(const char* id, const char* title = nullptr, Icon icon = Icon::None, float height_px
= 0)` and `void EndCard()`. Call `EndCard` only when `BeginCard` returned true. `CardInnerWidth()`
returns the content width inside the open card.

| Part | Value |
|---|---|
| Shape | radius 14 (`radius_lg`; Software 8), full column width |
| Fill | `draw::GlassPane` (`Glass::Normal`): `glass`, 1 dp `border`, 1 px top highlight `neutral[9]` @10% (GPU tier) |
| Padding | 16 sides (Compact 12) and 14 top / bottom (Compact 10) for free content; setting rows span the card edge to edge and the first and last rows sit flush with the card edges |
| Height | from content (the pane is drawn into a draw-list channel behind the content once the height is known, so navigation flows through cards); `height_px > 0` makes a fixed-height scrolling child (avoid) |

A `title` renders as the section label above the card, not inside it. Do: 1 to 6 related rows per card.
Do not: nest cards or give a card a hover state. Tables inside a card: `PushTableStyle` /
`PopTableStyle`, with `TableRowSeparator` dividers on both tiers (the Software tier hides the native
inner lines).

### 4.5 Summary card (Play page)

Composed by the game's Play page from kit parts; the kit has no dedicated function.

| Part | Value |
|---|---|
| Shape | a normal card (4.4) |
| Stats row | 5 equal columns, 12 between them; each: key in `caption` `text_tertiary`, 4 gap, value in `body_strong` `text_primary`, 3 gap, sub-value in `caption` `text_secondary`; every line cut with `draw::TextEllipsis` |
| Action row | 16 (`Spacer(4)`) below the stats: the large Play button (`ButtonKind::Cta` with `Icon::Play`, 4.9), then a two-line hint block 16 to its right, vertically centred: `TextSecondary` over `TextCaption` |
| Hint text | "Press Start on a controller to play from any page." when clean; "Unsaved changes are saved when you press Play." when dirty; a media prompt when Play is blocked |

Canonical stats: media status, upscaler, output resolution, frame rate, present mode; only values the
player can change elsewhere, no controls. `GameBrand::cta_label` is the button's label by convention; the
kit does not read it.

### 4.6 Setting row

Kit: `void BeginSettingRow(const SettingMeta& meta)` / `void EndSettingRow()` (one control between them;
`ImGui::SetNextItemWidth` is already applied), and the one-call rows `ToggleRow`, `ComboRow`,
`SegmentedRow`, `SliderIntRow`, `SliderFloatRow` (each returns true when the value changed this frame).
Read-only rows: `ValueRow(meta, value, icon, tooltip)` and `StatusRow(meta, badge_text, severity)`.
Several controls in one row: `BeginRowControls()` / `EndRowControls()` between Begin and End (supports
`Badge`, `Chip`, `StatusText`, `KeyCap`, `Button`, `IconButton`, `Toggle`; 8 apart, each centred on the
row, the group right-aligned). `RowControlWidth()` returns the control column width. After a custom
(non-kit) item inside a row, call `NoteRowItem()` so the row's focus wash follows that item.

| Part | Value |
|---|---|
| Padding | 16 sides (Compact 12), 8 top and bottom (Compact 4) |
| Height | at least 48 (`row_min_height`; Compact `row_compact_height`, 28); grows with a long description |
| Label | `body` (reference: 14.5), `text_primary`, single line with ellipsis |
| Description | `caption`, `text_tertiary`, 2 below the label, wraps at the label width; hidden in Compact |
| Control column | right-aligned, `clamp(0.42 x inner width, 240, 380)` and at most 60% of the inner width (373 in a 920 column); 16 gap to the label. Selects, sliders and generic controls fill or are measured into it; toggles (40 x 22) and narrow controls leave the label the rest of the row |
| Segmented rows | Comfortable: the label line (at least 26 tall) on top, then the control on a second line spanning the inner width, 6 below; Compact: in the control column |
| Divider | 1 px `divider` between abutting rows, none above the first row of a card |
| Wash | `glass_subtle`, inset 4 / 2, radius `radius_md` (Software `radius_sm`), while the row is hovered or a control inside it has visible focus, over `dur_fast` |

Read-only rows draw `value` in `text_secondary` right-aligned in the control column (optional 16 icon,
ellipsis, tooltip with `tooltip` or the full value when cut) or a `Badge`. They are focusable: the row
itself takes D-pad focus, shows the ring around the whole row and opens its tooltip, so a gamepad can
reach the text.

Search hit: `ConsumeSettingFocus` returns true once for the row's id; the control takes keyboard focus,
the row scrolls to 30% of the view and pulses `accent_subtle` with an `accent_bright` @70% edge over 900
ms (`motion::Pulse`, `5 x dur_slow`). A disabled row is dimmed and its description says why. Do: one
setting per row; describe consequences, not the control. Do not: put runtime status in the description.

### 4.7 Toggle

Kit: `bool Toggle(const char* id, bool* value)`; row form `ToggleRow`.

| Part | Value |
|---|---|
| Track | 40 x 22, pill radius; off: `Mix(neutral[4], neutral[5], 0.35)`; on: `accent` (the fill colour) |
| Knob | 14 diameter, `text_primary`, inset 4, travel 18; soft 2 dp shadow on the GPU tier; stretches 4 wider while pressed |

States: hover moves the track toward `neutral[5]` (off) or `accent_hover` (on) over `dur_fast`; the knob
position and track colour tween over `dur_normal`; the ring surrounds the track. Click, A, Space or Enter
toggles; the knob position carries the state without colour. Not for two named modes or actions.

### 4.8 Segmented control

Kit: `bool Segmented(const char* id, int* current, const char* const* labels, int count)`; row form
`SegmentedRow`.

| Part | Value |
|---|---|
| Track | the available width (at least 40 per segment), height 34 (`control_height + 2`; Compact 28), padding 3, radius 9 (`radius_md + 1`; Software 6), track fill as 4.1 |
| Segment | equal widths, 2 apart, radius 7 (Software 4); label centred, ellipsis when it does not fit |
| Selected | the tab strip's selection pill; label `body_strong` (`body` when semibold does not fit), `text_primary`; the pill slides over `dur_normal` |
| Unselected | transparent, `body`, `text_secondary`; hover: `glass_subtle` x 1.6 wash and label toward `text_primary` over `dur_fast` |

Input: each segment is one navigation item: Left / Right move between segments, A selects; click selects.
Focus entering the control from above or below (D-pad, arrow keys, Tab) lands on the spatially nearest
segment and is redirected to the selected segment on the next frame; the ring is shown on the selected
segment meanwhile, and a Left / Right press cancels the redirect. A search jump focuses the selected
segment directly. Use for 2 to 5 short options (labels up to about 14 characters).

### 4.9 Buttons

Kit: `bool Button(const char* label, ButtonKind kind = ButtonKind::Secondary, ImVec2 size_px = {0, 0},
Icon icon = Icon::None)`, `ImVec2 ButtonSize(label, kind, icon)` and `bool IconButton(const char* id,
Icon icon, const char* tooltip = nullptr)`. `size_px` per axis: > 0 pixels, < 0 fill the available space
minus that amount, 0 fit the content.

| Kind | Fill | Border | Text | Hover / pressed | Use |
|---|---|---|---|---|---|
| `Secondary` (default) | `raised` | 1 dp `border`, toward `border_strong` on hover | `text_primary` | `raised_hover` / `raised_active` | row actions (Browse, Rebuild, Check now) |
| `Primary` | `accent` | none | `text_on_accent` | `accent_hover` / `accent_pressed` | the one confirming action of a modal or banner |
| `Subtle` | transparent | none | `text_secondary`, toward `text_primary` | `raised_hover` @85% (Software `raised`) / `raised_active` | tertiary actions |
| `Danger` | `bad.bg` | `bad.border` | `bad.fg` | `bad.bg` alpha x 1.7 / x 2.4 | destructive actions (clear cache, reset bindings) |
| `Cta` | `accent` | none | `text_on_accent` | `accent_hover` / `accent_pressed`; GPU tier adds an `accent` glow (`draw::Glow`, 14, @30%, @45% on hover) | the Play button on the summary card only |

| Metric | Standard | Cta |
|---|---|---|
| Height | 32 (`control_height`; Compact 28) | 44 |
| Radius | 6 (`radius_sm`) | 8 (`radius_md`; Software 6) |
| Horizontal padding | 12 (Compact 10) | 22 |
| Icon | 16, 8 gap | 16, 8 gap |
| Label | `body_strong` (reference: 14 regular) | `body_strong` (reference: 15 bold; the kit has no bold face) |

`IconButton`: square, side `control_height`, icon half the side, radius `radius_sm`, transparent at rest,
`raised_hover` on hover, `raised_active` pressed, icon `text_secondary` toward `text_primary`; tooltip
after the ImGui hover delay. The shell's window buttons are 34 x 28 with a 14 icon; close hovers `bad.bg`
x 2.6 with the icon in `bad.fg`.

Disable a button when its action is impossible and say why in the row or status bar. Do: verb labels. Do
not: show more than one `Primary` or `Cta` per view, or use `Danger` without a confirmation step.

### 4.10 Slider with value box

Kit: `bool SliderInt(id, int* value, int lo, int hi, const char* format = "%d")`, `bool SliderFloat(id,
float* value, float lo, float hi, const char* format = "%.2f")`; row forms `SliderIntRow`,
`SliderFloatRow`.

| Part | Value |
|---|---|
| Column | the control column: track (flex) + 14 gap + value box 64; the box is omitted when the column is narrower than 158 |
| Track | 4 high (at least 2 px), pill radius, `Mix(neutral[3], neutral[4], 0.6)`; filled part `accent_bright` |
| Knob | 16 diameter, `accent_bright`; hover grows it by 1 and lightens it (25% toward white), with an `accent_bright` @35% glow on the GPU tier; pressed: the lighter shade |
| Value box | 64 x 26 (at most the frame height), radius `radius_sm`, `raised`, 1 dp `border`, `body_strong` `text_primary`, right-aligned with 10 padding |

The knob follows value changes over `dur_fast` and snaps while dragging; the ring surrounds the track.
Drag or click; with focus, Left / Right step the value; text entry is disabled
(`ImGuiSliderFlags_NoInput`). Show units in the value; use a segmented control below 5 values.

### 4.11 Select (combo)

Kit: `bool Combo(const char* id, int* current, const char* const* items, int count)`, `bool
BeginCombo(const char* id, const char* preview)` / `void EndCombo()` (pair `EndCombo` with a true return;
use `ImGui::Selectable` inside); row form `ComboRow`.

| Part | Value |
|---|---|
| Field | the control column x frame height (31 at scale 1; reference: 240 x 32), radius `radius_sm`, `raised`, 1 dp `border`, preview in `body` `text_primary` with ellipsis, chevron-down 14 in `text_secondary` at the right |
| Popup | native Dear ImGui combo popup: `glass_strong` (`ImGuiCol_PopupBg`), radius `radius_md`, 1 dp `border`, 6 window padding |
| Items | `ImGui::Selectable` rows; the current item uses `ImGuiCol_Header` (`accent_subtle`) and receives the default focus |

Hover `raised_hover`, open `raised_active`; the popup opens and closes instantly. On the Software tier
the kit draws the rounded field under an invisible native frame. A or click opens; Up / Down move; A
selects; B or Esc closes. Use for 5 or more options or long names; no actions in the list.

### 4.12 Choice card

Kit: `bool ChoiceCard(const char* id, const char* title, const char* subtitle, Icon icon, bool selected,
ImVec2 size_px)`. Large selectable tile for few, important, visual choices (layout choice, first-run
hardware preset).

| Part | Value |
|---|---|
| Shape | caller size; default width `min(available, 220)`, height from content; radius 10 (`radius_md + 2`; Software 6); padding 14 |
| Content | icon 24 top-left (10 below it), title `body_strong` `text_primary`, 3 gap, subtitle `caption` `text_tertiary` (wraps) |
| Rest | `glass_subtle` fill, 1 dp `border` |
| Hover | fill alpha toward x 2.2, border toward `border_strong`, over `dur_fast` |
| Selected | `accent_subtle` wash, 1.5 dp `accent_bright` outline, an 18 check badge in `accent_bright` at the top right; tweens over `dur_normal` |

One navigation item per card; A or click selects.

### 4.13 Chip and badge

Kit: `void Chip(const char* text, Icon icon = Icon::None)` (quiet outlined pill for facts) and `void
Badge(const char* text, Severity severity = Severity::Neutral)` (filled status pill).

| Part | Chip | Badge |
|---|---|---|
| Height | 24 | 20 |
| Radius | pill | pill |
| Padding | 10 | 8 |
| Lead | optional icon 13, 6 gap | none |
| Fill | none | the severity `Tone::bg`, alpha x 1.4 (`good` for Success, `warn` for Warning, `bad` for Error, `info` for Info, `neutral_tone` for Neutral) |
| Border | 1 dp `border_strong` | `Tone::border` |
| Text | `caption`, `text_secondary` | `caption_strong`, `Tone::fg` |

Not interactive (`StatusRow` makes a badge reachable). The plugin row on Play shows one badge per plugin
(`Success` available, `Neutral` missing) and its description names the missing ones.

### 4.14 Status text

Kit: `void StatusText(Severity severity, const char* text)`.

Single line in `body`: severity icon 16 (`Icon::Success`, `Icon::Warning`, `Icon::Error`; `Icon::Info`
for Info and Neutral), 6 gap, text in the tone's `fg` (`text_secondary` for Neutral). Without icons a 7
dp dot replaces the icon. At most one status line per row.

### 4.15 Progress

Kit: `void Progress(float fraction, const char* overlay = nullptr, float width_px = 0)`; `fraction < 0`
draws an indeterminate bar.

| Part | Value |
|---|---|
| Track | height 6, pill radius, `neutral[3]` |
| Fill | `accent_bright`, at least as wide as it is tall |
| Indeterminate | a 32% segment sweeping left to right, 1.4 s per pass, `Ease::InOutSine`, driven by `motion::Time()`, phase offset half a pass; requests frames while visible (`motion::RequestFrames`) |
| Overlay text | `caption`, `text_secondary`, 10 right of the bar |

Determinate progress jumps to the new fraction (no tween). In `Clock::Settled` the clock is frozen, so
the indeterminate segment sits mid-track in every capture (6.3).

### 4.16 Info bar (banner)

Kit: `int InfoBar(const char* id, Severity severity, const char* title, const char* message, const
InfoBarAction* actions, int action_count, bool* dismissed = nullptr, float progress = -2, const char*
tooltip = nullptr)`; `InfoBarAction` has `label`, `primary`, `disabled`. The shell builds banners from
`BannerSpec` (`ShellCallbacks::collect_banners`, rebuilt every frame).

| Part | Value |
|---|---|
| Shape | full column width, radius 10 (`radius_md + 2`; Software 6), padding 14 |
| Fill and border | severity `Tone::bg`, 1 dp `Tone::border` |
| Content | severity icon 18, 12 gap, title `body_strong` `text_primary`, message `body` `text_secondary` (wraps); up to 3 actions (`Primary` when marked primary, else `Secondary`; 32 tall, label + 24 wide, 8 apart), right of the text when the text keeps at least 220, otherwise on a line below (10 gap); optional close `IconButton` 28 |
| Progress | `progress >= 0` determinate, `-1` indeterminate, `-2` none; a 6 high bar 10 below the content, aligned with the text column |
| Tooltip | optional long text (release notes); shown on hover, or while the text block (then focusable) or an action has focus |
| Placement | top of the content column, above the summary card, 8 apart; a launcher SHOULD show at most 2 |

A new banner fades in and slides down 8 over `dur_slow` (180 ms); removal is instant. Actions and close
are in D-pad order. For updates and media problems, not for confirmations (use the status bar).

### 4.17 Advanced section

Kit: `bool BeginAdvanced(const char* id, const char* label = "Advanced", int count = -1)` / `void
EndAdvanced()` (pair with a true return); `count >= 0` renders "label (count)".

| Part | Value |
|---|---|
| Header row | last row of a card, height 38 (Compact 28), chevron 13 (right when closed, down when open), 8 gap, label in `body`, `text_secondary` toward `text_primary` on hover, 1 px `divider` above, row wash and ring as 4.6 |
| Body | the hidden rows, same row anatomy; fades in from 40% opacity over `dur_normal` when opened |

Closed by default; the open state lives in ImGui state storage and is never persisted; any pending search
focus request opens every closed section it passes (and it stays open), because the rows inside are
unknown until drawn. The header is one navigation item; A toggles. Rows with `SettingMeta::advanced =
true` go here.

### 4.18 Search box and results

Kit: `bool SearchBox(const char* id, char* buffer, size_t capacity, const char* hint)`; index
`SettingIndex` (`Clear`, `AddPage`, `Count`, `At`, `Query`); focus hand-off `RequestSettingFocus`,
`IsSettingFocusPending`, `AnySettingFocusPending`, `ConsumeSettingFocus`, `ClearSettingFocus` (call it at
teardown so an unconsumed request cannot reach the next context that uses the kit), `SearchNewFrame` (all in
`src/ui_kit/kit_search.h`).

| Part | Value |
|---|---|
| Pill | 240 x 24 in the title bar, pill radius, track fill, 1 dp `border`, magnifier 14 at 12 from the left, text in `caption`, placeholder `ShellConfig::search_hint` ("Search settings") in `text_tertiary`, right-aligned "Ctrl+F" hint in `caption` `text_tertiary` while empty and inactive; while editing, a 1 dp `accent_bright` @85% outline |
| Results | a window 6 below the pill, `min(420, display width - pill x - 8)` wide, opaque (`glass_strong` over `surface_base`), radius `radius_md`, 1 dp `border_strong`, padding 6, up to 8 rows of 44: label `body` `text_primary` over page title `caption` `text_secondary`; cursor row `accent_subtle`, hovered row `glass_subtle`; "No matching settings" when empty |

Matching (`SettingIndex::Query`): case-insensitive; every whitespace-separated term must match label,
description or keywords; order: label prefix matches, then label substring, then the rest; ties keep
registration order; an empty query returns all entries in registration order.

Jump: choosing a result switches to the entry's page at once and calls `RequestSettingFocus(meta->id)`;
the row consumes it (4.6). The request expires after 8 frames if no row claims it.

Input: click or Ctrl+F focuses the pill (it is otherwise not in D-pad order); typing filters; Up / Down
move the cursor; Enter jumps to the cursor row; a click on a result jumps; Esc clears the text and leaves
the field. The pill is disabled while a game modal is open. The search text is never persisted.

### 4.19 Quick find (gamepad)

Opened and closed by Back (`kPadBack`, `ShellInput::back`); state in `ShellState::palette_open`,
`palette_cursor`, `palette_selecting`.

| Part | Value |
|---|---|
| Panel | centred modal, `min(560, display width - 32)` wide, `max(200, min(70% of the height, height - 32))` tall, opaque `glass_strong` over `surface_base`, radius `radius_lg`, 1 dp `border_strong`, a fixed `overlay_scrim` behind |
| Header | 48 tall, `ShellConfig::quick_find_title` ("Find a setting") in `body_strong`, divider below |
| List | every setting from the index, grouped under page titles (`caption_strong`, `text_tertiary`), rows of 40: label `body` `text_primary` over description `caption` `text_tertiary`; cursor row `accent_subtle`, hovered row `glass_subtle`, focus ring on the focused row |
| Footer | 40 tall, divider above, hints right-aligned: A Go, B Close, LB RB Page group (keyboard: Enter Go, Esc Close) |

The cursor is an explicit list selection: opened with Back, the first row is highlighted at once and A
(or Enter) picks it without a first D-pad press. Up / Down move the cursor; L1 / R1 jump to the first row
of the previous / next page group (wrapping); B, Esc or Back closes; a pick jumps like a search result
and closes. Pointer movement over a row moves the cursor there. It opens and closes instantly, also when
a game modal opens. A device without a keyboard never needs the search field.

Game modals (file browser, rebind capture) SHOULD use the same surfaces: `draw::ModalScrim` and
`draw::ModalPanel` (opaque `glass_strong` over `surface_base`, `border_strong`, `radius_lg`, soft
shadow).

### 4.20 Hint bar and key caps

Kit: `void HintBar(const Hint* hints, int count, PadStyle style)`, `ImVec2 HintBarSize(...)`, `void
KeyCap(const char* text)`, `ImVec2 KeyCapSize(const char* text)`; `Hint` carries a semantic `button` name
("A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Start", "Back", or a key name; several names separated by
spaces draw several caps) and a `label`.

| Part | Value |
|---|---|
| Key cap | height 18, min width 20, padding 6, pill radius, `raised` fill, 1 dp `border_strong`, text `caption_strong` (reference: 10.5), `text_primary`; shape caps 22 wide |
| Hint | caps 3 apart, 6 gap, label `caption` `text_secondary`; 14 between hints |
| Status bar hints | gamepad: LB RB "Page", A "Select", Back "Find setting", Start "Play"; keyboard: "Ctrl+PgUp PgDn" "Page", "Ctrl+F" "Search", "Enter" "Select" |

Glyphs are drawn as vector pills and shapes; no image assets (7.5). The status bar shows the gamepad set
while a gamepad is connected (`ShellInput::has_gamepad`) and the keyboard set otherwise.

### 4.21 Title-bar chips

Kit: `TitleChip` (`label`, `icon`, `severity`, `busy`, `enabled`, `on_click`) collected through
`ShellCallbacks::collect_title_chips`; the compact Play chip is controlled by
`ShellConfig::titlebar_play_chip` and labelled `ShellConfig::play_label`.

| Part | Title chip | Play chip |
|---|---|---|
| Size | height 24, padding 10, radius `radius_sm` | height 24, padding 12, radius `radius_sm` |
| Fill / border | `raised` (hover `raised_hover`), 1 dp `border`; a non-Neutral severity uses the tone's `border` and `fg` for border and icon | ready: `accent_subtle`, 1 dp `accent` border; blocked: `warn.bg`, `warn.border` |
| Content | icon 13 (a `draw::Spinner` while `busy`), 6 gap, `caption` label in `text_secondary` | play icon 12 in `accent_bright` (blocked: `warn.fg`), `caption_strong` label in `text_primary` (blocked: `text_secondary`) |
| Disabled | when `enabled` is false | not clickable while `can_play()` is false unless `ShellConfig::allow_play_when_blocked`; hovering shows `play_blocked_reason()` |

Title-bar chips are pointer-only (not in D-pad order); every chip action MUST also be reachable from a
page (for example "Check now" on Tools) so gamepad users lose nothing.

### 4.22 Status bar items

| Item | Value |
|---|---|
| Status dot | 7 diameter: the severity tone's `fg`; `text_tertiary` for Neutral |
| Status text | `caption`, `text_secondary`, ellipsis; from `ShellCallbacks::status_line(text, severity)` |
| Save chip | height 22, padding 10, radius `radius_sm`, `accent_subtle`, 1 dp `accent` border, `caption_strong` `text_primary` label `ShellConfig::save_label` ("Save settings"); only while `is_dirty()`; activating it calls `on_save` |
| Exit chip | height 22, padding 10, radius `radius_sm`, `raised`, 1 dp `border_strong`, `Icon::Exit` 13 and `caption` label `ShellConfig::exit_label` ("Exit") in `text_secondary`; shown as in 2.6; activating it sets `ShellResult::exit` |
| Version | `caption`, `text_tertiary`, `GameBrand::version_label`, at the right edge |

Canonical status texts: a ready line ("Ready to play."), "Unsaved changes" (Warning), "Settings saved"
(Success), action results ("Up to date (v1.2.3)"). The status bar never shows clock times (6.5).

---

## 5. Tokens

All values are produced by `Theme BuildTheme(const GameBrand& brand, float scale, RenderTier tier,
Density density, bool reduced_motion)` in `src/ui_kit/kit_tokens.cpp`, a pure function.
`ApplyToImGuiStyle(const Theme&, ImGuiStyle&)` maps the theme onto Dear ImGui (already scaled;
`ScaleAllSizes` MUST NOT be applied on top). `SetTheme` / `T()` select the active theme for the current
ImGui context.

### 5.1 GameBrand inputs

| Field | Type | Default | Meaning |
|---|---|---|---|
| `title` | `const char*` | "" | full title, title bar |
| `short_title` | `const char*` | "" | compact title for narrow layouts |
| `version_label` | `const char*` | "" | status bar version ("v1.2.3") |
| `cta_label` | `const char*` | "PLAY" | label for the game's Play button (not read by the kit) |
| `accent` | `ImU32` | #40D8F5 | FILL colour: surfaces that carry text (Primary and Cta buttons, Play and Save chip borders, toggle on-track) and the backdrop glow hue; used opaque |
| `accent_bright` | `ImU32` | 0 | INDICATOR colour: slider fill and knob, navigation mark, focus ring, brand mark, links, progress, chip icons; 0 derives it from `accent` |
| `tint_strength` | `float` 0..1 | 0.35 | how far the accent hue tints neutrals and glass |
| `motif` | `BackdropMotif` | `Waves` | procedural backdrop family: `Waves`, `Rings`, `Grid`, `Nebula` |
| `seed` | `uint32_t` | 1 | deterministic backdrop variation |

All strings MUST outlive every `Theme` built from the brand.

### 5.2 Derivation

Colours are derived in OKLCH (L lightness 0..1, C chroma, h hue), mapped back to sRGB by reducing chroma
at constant L and h until in gamut. Blending (`Mix`, internal compositing) is component-wise in
gamma-encoded sRGB with straight alpha, which is what Dear ImGui renderers do, so contrast computed on
composited colours matches the screen.

Neutral chroma: `neutral_c = 0.032 * clamp01(tint_strength) * clamp01(C_accent / 0.10)`. A grey accent
yields pure grey neutrals; with the default tint and an accent of chroma 0.10 or more, `neutral_c =
0.0112`.

Neutral ramp (`Theme::neutral[10]`, index 0 darkest), hue = accent hue, chroma `neutral_c` (x 0.7 at
indices 0 and 9):

| Index | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|---|
| L | 0.145 | 0.185 | 0.225 | 0.270 | 0.335 | 0.425 | 0.540 | 0.660 | 0.790 | 0.915 |
| Default brand (computed) | #070B0C | #0D1416 | #161D1F | #20282A | #30383A | #485052 | #687073 | #8B9496 | #B3BDBF | #DDE4E6 |

Surfaces (C as a multiple of `neutral_c`):

| Token | L | C | Alpha | Use |
|---|---|---|---|---|
| `surface_base` | 0.135 | 0.8 | 1 | opaque fallback behind everything, backdrop base |
| `glass` | 0.215 | 1.3 | 0.62 | translucent pane (cards, rail) |
| `glass_strong` | 0.190 | 1.2 | 0.88 | title and status bars, popups, modals |
| `glass_subtle` | 0.940 | 0.6 | 0.055 | hover and row washes |
| `raised` / `raised_hover` / `raised_active` | 0.265 / 0.305 / 0.345 | 1.1 | 1 | buttons, inputs, value boxes, key caps |
| `overlay_scrim` | 0.08 | 0.5 | 0.62 | behind modals |
| `border` / `border_strong` / `divider` | 0.93 | 0.6 | 0.11 / 0.22 / 0.075 | hairlines |

Text tiers (C = 0.5 x `neutral_c`): start lightness 0.965 / 0.790 / 0.640 / 0.480 for `text_primary`,
`text_secondary`, `text_tertiary`, `text_disabled`; the first three are then raised until they meet their
contrast target (5.3).

Accent family:

| Token | Rule |
|---|---|
| `accent` | `GameBrand::accent` (opaque) when near-black #0E1014 or near-white #FAFBFC text reaches 4.5:1 on it; otherwise its OKLCH lightness moves by the smallest step (0.0005) that lets one of them pass (darker when white reads better, lighter when black does), hue and chroma kept |
| `accent_hover` / `accent_pressed` | the fitted accent at L + 0.06 / L - 0.08 (accent L above 0.92: L - 0.05 / L - 0.13) |
| `text_on_accent` | `ContrastText(accent)`: #0E1014 or #FAFBFC, whichever has the higher ratio (at least 4.5:1 after the fit) |
| `accent_bright` | `GameBrand::accent_bright`, lifted in lightness until it reaches 3:1 on the reference surface; when 0: the accent at L = max(accent L, 0.82), same hue and chroma, raised to 3:1 |
| `focus_ring` | `accent_bright`, raised to 3:1 if needed |
| `accent_subtle` | `accent_bright` at alpha 0.14 (selected nav item, cursor rows, Play and Save chips) |

Semantic tones (`Theme::good`, `warn`, `bad`, `info`, `neutral_tone`; each a `Tone` of `fg`, `bg`,
`border`), fixed hues independent of the accent:

| Tone | `good` | `warn` | `bad` | `info` | `neutral_tone` |
|---|---|---|---|---|---|
| Hue (degrees) / chroma | 148 / 0.15 | 78 / 0.14 | 25 / 0.16 | 232 / 0.12 | 0 / 0 |

For each tone: `bg` = L 0.62, C x 0.85, alpha 0.18; `fg` = L 0.82, raised to 4.5:1 on `bg` composited
over the reference surface; `border` = L 0.72, alpha 0.42.

### 5.3 Contrast guarantees

The reference surface for every check is `glass` composited over `neutral[1]`. Raising steps OKLCH
lightness by 0.005 (then drops chroma toward white) until the target is met, so the targets hold for any
brand.

| Pair | Target (WCAG 2.x ratio) | Enforced by | Default brand (computed) |
|---|---|---|---|
| `text_primary` on reference | 7:1 | `BuildTheme` | 16.2:1 |
| `text_secondary` on reference | 4.5:1 | `BuildTheme` | 9.3:1 |
| `text_tertiary` on reference | 3:1 | `BuildTheme` | 5.3:1 |
| `text_disabled` on reference | none (intentionally low) | - | 2.7:1 |
| `text_on_accent` on `accent` | 4.5:1 | `BuildTheme` (accent fit) | 11.2:1 |
| `accent_bright` and `focus_ring` on reference | 3:1 | `BuildTheme` | 10.7:1 |
| tone `fg` on tone `bg` over reference | 4.5:1 | `BuildTheme` | 8.1 to 8.5:1 |
| `accent` on reference (toggle on-track) | 3:1 SHOULD | not enforced: the brand's responsibility (5.9) | 10.6:1 |

Computed columns come from a straight port of `BuildTheme`; expect differences of one 8-bit step. The
Software tier uses opaque glass, which moves the reference surface slightly; the targets still hold.

The guarantees are against the reference surface, not against the backdrop. `GenerateBackdrop` and
`PrepareUserBackdrop` end with a brightness limiter that scales the image toward `surface_base` until no
pixel exceeds relative luminance 0.068 and the mean stays at or below 0.0165, which keeps
`text_secondary` on glass far above 4.5:1 over any backdrop pixel.

### 5.4 Shape, spacing and type

| Token | Value | Software tier |
|---|---|---|
| `radius_sm` | 6 (buttons, inputs, chips, Dear ImGui frames) | 6 |
| `radius_md` | 8 (popups, rail items, row washes; segmented tracks, choice cards and banners use `radius_md` + 1 or + 2) | 6 |
| `radius_lg` | 14 (cards, modals) | 8 |
| `radius_pill` | 999 | 999 |
| `border_width` | 1 (at least 1 px after scaling) | 1 |
| Spacing | `space(n)` = 4n: 4, 8, 12, 16, 20, 24 | same |

Type sizes are Dear ImGui font sizes, that is line heights (ascent plus descent): for Inter the em is about
0.83 of the size, so `type_body` 15 is a 12.4 px em. Compare with em-based toolkits accordingly, and use an
interface zoom (2.4) when a desktop launcher should read larger.

Type scale (fonts are loaded at exactly these sizes by `LoadFonts`; `FontSet` in
`src/ui_kit/kit_fonts.h`):

| Token | dp | Faces in `FontSet` | Use |
|---|---|---|---|
| `type_caption` | 12 | `caption` (Inter Regular), `caption_strong` (Inter SemiBold) | descriptions, status bar, chips; section labels, rail captions, key caps, badges, Play and Save chips (strong) |
| `type_body` | 15 | `body` (Inter Regular, icons merged), `body_strong` (Inter SemiBold) | labels, values; buttons, selected tabs, card titles (strong) |
| `type_title` | 22 | `title` (Inter SemiBold, icons merged) | page headers, modal titles |
| `type_display` | 32 | `display` (Inter SemiBold, optional) | first-run and empty-state headlines |

Accessors that never return null: `FontBody`, `FontStrong`, `FontCaption`, `FontCaptionStrong` (falls
back to `FontCaption`), `FontTitle`, `FontDisplay`. The reference design's intermediate sizes (10.5, 11,
13, 13.5, 14, 14.5) map onto these faces: 10.5 to 13 onto the caption faces, 13.5 to 15 onto the body
faces.

### 5.5 Component metrics

`Theme` defaults (`src/ui_kit/kit_tokens.h`) and the `Density::Compact` overrides:

| Token | Comfortable | Compact |
|---|---|---|
| `control_height` | 32 | 28 |
| `row_min_height` | 48 (minimum setting row; also the end-of-page scroll step) | 40 |
| `row_compact_height` | 34 | 28 (minimum setting row and Advanced header in Compact) |
| `titlebar_height` | 36 | 32 |
| `tabstrip_height` | 40 | 34 |
| `footer_height` | 30 | 26 |
| `rail_width` / `rail_collapsed_width` | 224 / 64 | 200 / 56 |
| `content_max_width` | 920 | 920 |
| `shadow_layers` / `shadow_alpha` | 4 / 0.35 | same (Software: 2 layers) |
| `dur_fast` / `dur_normal` / `dur_slow` | 0.06 / 0.12 / 0.18 s | same (all 0 with reduced motion) |

Dear ImGui style written by `ApplyToImGuiStyle` (Comfortable / Compact): `WindowPadding` 16 / 10,
`ItemSpacing` 10 x 8 / 8 x 5, `ItemInnerSpacing` 8 x 6 / 6 x 4, `FramePadding` 12 / 8 horizontal and
`max(2, floor((control_height - type_body) / 2))` vertical (8 / 6, giving 31 / 27 frame heights),
`CellPadding` 8 x 6 / 6 x 3, `IndentSpacing` 20 / 16, `ScrollbarSize` 12 / 10, `ScrollbarRounding` 6 / 5,
`GrabMinSize` 12 / 10, `WindowRounding` = `radius_lg`, `ChildRounding` = `PopupRounding` = `radius_md`,
`FrameRounding` = `GrabRounding` = `TabRounding` = `radius_sm`, `DisabledAlpha` 0.5, `FrameBorderSize` 0,
window, child and popup border sizes one hairline. Colours: frames and buttons use the `raised` family,
popups `glass_strong`, check marks, slider grabs, tab overlines, plots, links and the navigation
highlight use `accent_bright` (or `focus_ring`), selection headers `accent_subtle`, modal dim
`overlay_scrim`. The Software tier also sets `AntiAliasedLinesUseTex = false`.

### 5.6 Elevation

| Element | Value |
|---|---|
| Soft shadow (`draw::SoftShadow`) | `shadow_layers` rounded layers, `shadow_alpha`, offset down by spread / 4 (GPU); one unrounded translucent strip under the bottom edge (Software) |
| Glass top highlight | 1 px line in `neutral[9]` @10%, GPU tier only |
| Glow (`draw::Glow`) | nested strokes falling off outward, GPU tier only; no-op on Software |
| Gradients (`draw::GradientV`) | flat `Mix(top, bottom, 0.5)` on Software |
| Focus ring (`draw::FocusRing`) | 2 dp stroke, 2 dp gap outside the element, `focus_ring` colour, corner radius = element radius + gap + half the stroke; drawn only while `ImGuiIO::NavVisible` |

Stacking: backdrop and baked panes, then live panes (cards), then content, then banners, then popups,
then game modals (drawn by the game after `DrawShell`), then tooltips.

### 5.7 Software tier and Compact density

`RenderTier::Software` (chosen by the game when `TextureBackend::IsSoftware()` is true):

- `glass` and `glass_strong` become opaque (pre-mixed over `surface_base`); `glass_subtle` is pre-mixed
  over the opaque `glass`, so washes stay a lighter step instead of a dark hole.
- `radius_md` at most 6, `radius_lg` at most 8; 2 shadow layers; no glow; flat gradients; no
  texture-based anti-aliased lines.
- Every rounded fill goes through `draw::Fill` / `draw::Stroke` (or `Panel` / `GlassPane` built on them):
  a fill is a 9-slice of three unrounded rects plus four small corner fans in an OPAQUE colour
  (translucent colours are pre-mixed over the surface below); a stroke is four thin unrounded strips plus
  a short staircase of blocks per corner. Nothing on this tier draws an anti-aliased `AddRect` outline.
- The fixed panes are baked into the backdrop (9.5), and the SDL_Renderer host rewrites axis-aligned
  single-colour and 1:1 textured quads into rect fills and texture blits (10).
- Rationale: on the CPU rasteriser, unrounded opaque quads are blits; rounded and blended fills cost 10
  to 40 times more. Measured on the software renderer (desktop CPU, always rendering): the previous
  launcher 27 to 36 ms per frame, the kit launcher 1.4 to 3.4 ms.

`Density::Compact` is for the in-game overlay: the compact metrics (5.5), tighter ImGui spacing, rows
without descriptions, segmented controls in the control column, and `FontOptions::display_size = false`
(no 32 dp face).

### 5.8 Accent swatches

`AccentSwatches(int* count)` and `AccentFromId(const char* id, ImU32 fallback)`; ids are persisted in
`[launcher] accent`. A chosen swatch replaces `GameBrand::accent` and the game sets `accent_bright` to 0,
so the indicator colour is derived from the swatch. Every swatch passes the fill check unadjusted.

| id | Name | Colour | `text_on_accent` (computed) | derived `accent_bright` on reference |
|---|---|---|---|---|
| `glacier` | Glacier Cyan | #40D8F5 | dark, 11.2:1 | #42D9F6, 10.7:1 |
| `ember` | Ember Red | #E24448 | dark, 4.7:1 | #FFAAA5, 9.9:1 |
| `brass` | Brass Gold | #D6A848 | dark, 8.7:1 | #EBBC5E, 10.2:1 |
| `orchid` | Orchid Violet | #A070F0 | dark, 5.5:1 | #CCB6FF, 10.0:1 |
| `moss` | Moss Green | #68C476 | dark, 8.8:1 | #81DD8D, 10.8:1 |
| `cobalt` | Cobalt Blue | #4880F0 | dark, 5.1:1 | #A5C5FF, 10.3:1 |

An unknown or empty id falls back to the brand accent. `--launcher-accent <id>` overrides for one run.

### 5.9 Choosing a brand accent

`accent` and `accent_bright` have separate jobs:

- `accent` is a fill that carries text. `BuildTheme` guarantees 4.5:1 for `text_on_accent`, nudging the
  lightness out of the mid-lightness dead zone (about OKLab L 0.58 to 0.60, where neither near-black nor
  near-white text reaches 4.5:1). Example: #D04048 becomes #CF3F48 (L - 0.0015) with white text at
  4.55:1. A brand SHOULD pick a fill that needs no nudge, so the colour on screen is the brand colour.
- The fill also paints the toggle on-track, so it SHOULD reach 3:1 against the reference surface.
- `accent_bright` is an indicator on dark glass. `BuildTheme` guarantees 3:1; a light, saturated colour
  (OKLab L 0.75 to 0.88) gives 8:1 or more and reads as "active" at a glance.

| Do | Do not |
|---|---|
| use a deep brand colour as the fill with white text and a light companion as the indicator | leave `accent_bright` at 0 with a deep fill when a brand indicator colour exists: the derived one is a light tint of the fill |
| check the ratios with `ContrastRatio` in a unit test or the conformance run | rely on the nudge: it changes the brand colour |
| keep `tint_strength` 0.25 to 0.45 | push `tint_strength` to 1 with a hot accent: surfaces turn muddy |
| choose a motif that echoes the game's identity abstractly (rings, scanlines, grids, fog) | trace logos, characters, maps or box art into a motif |
| vary `seed` until the bright areas of the motif fall outside the content column | let a bright motif area sit behind body text |

The backdrop takes its glow hues from `accent` (plus a neighbouring hue chosen by the seed), never from
`accent_bright`.

---

## 6. Motion

### 6.1 Timing and easing

| Interaction | Token | Duration | Ease | Tweened values |
|---|---|---|---|---|
| hover and focus feedback (washes, label colours, borders) | `dur_fast` | 60 | `OutCubic` | colour mix |
| slider knob following a value change | `dur_fast` | 60 | `OutCubic` | knob position (snaps while dragging) |
| tab and segmented selection pill | `dur_normal` | 120 | `OutCubic` | position |
| rail selection wash and mark | `dur_normal` | 120 | `OutCubic` | vertical position |
| toggle knob and track | `dur_normal` | 120 | `OutCubic` | knob x, track colour |
| choice card selection | `dur_normal` | 120 | `OutCubic` | wash, outline, check |
| Advanced body opening | `dur_normal` | 120 | `OutCubic` | opacity from 40% |
| banner entering | `dur_slow` | 180 | `OutCubic` | opacity, 8 dp slide down |
| search-hit row pulse | `Pulse` | 900 (5 x `dur_slow`) | `OutCubic` decay | row wash alpha |
| content fade on page switch (optional, off by default) | `dur_normal` | 120 | `OutCubic` | content opacity from 0 |
| spinner (`draw::Spinner`) | continuous | head 0.85 turn/s, arc length between 0.15 and 0.7 turn breathing at 0.6 Hz | - | angle, arc |
| indeterminate progress | continuous | 1.4 s per pass | `InOutSine` | segment position |

The reference design's selection and knob curve is `cubic-bezier(0.2, 0.8, 0.2, 1)`; `Ease::OutCubic` is
the kit's equivalent. `Ease::InOutSine` is for continuous loops; `Ease::OutBack` (overshoot) is not used
by any canonical component.

Rationale: the reference design changes pages within one captured frame, shows hover within about 50 ms
and has no splash or intro. It feels fast because almost nothing moves; the kit keeps the same budget.

### 6.2 What never animates

Page content on a switch (unless the optional fade is on), the Advanced header, popups opening and
closing (selects, search results, quick find), scrolling (wheel and D-pad scroll are immediate), window
open and close, layout changes (tabs to sidebar, rail collapse), banner removal, value text, status text,
the backdrop, the focus ring's appearance, determinate progress.

### 6.3 Clock modes

`motion::Configure(const Config&)` with `Clock::RealTime`, `Clock::FixedStep` or `Clock::Settled`, and
`Config::reduced`. `motion::NewFrame(double real_dt)` runs once per frame right after `ImGui::NewFrame`;
the game's frame callback calls it with `Frame::delta_s` (hosts never advance the clock).

| Mode | Clock per frame | Tweens and pulses | `AnyActive()` | Used for |
|---|---|---|---|---|
| `RealTime` | wall-clock delta, clamped to 1/15 s | animate | true while a tween is in flight or frames are requested | interactive use |
| `FixedStep` | `Config::fixed_dt` (1/60 s) regardless of wall time | animate | as RealTime | frame-sequence capture for motion review |
| `Settled` | frozen: `Time()` keeps its value (0 after `Reset()`), `DeltaTime()` is 0 | return their target; pulses are 0 | always false; `RequestFrames` is ignored | BMP capture, autoplay, autotests, input replay and record |

Because `Time()` is frozen, spinners and indeterminate bars draw the same frame in every Settled capture.

Selection (`launcher_cli::EffectiveMotion`): an explicit `--launcher-motion` or `XBE_LAUNCHER_MOTION`
wins; otherwise Settled when a BMP capture, autoplay or any autotest, replay or record flag or variable
is present (9.7); otherwise FixedStep when a sequence capture is requested; otherwise RealTime. The
in-game overlay uses the same rule and also runs Settled while any capture, autotest, replay or recording
is active.

Tween semantics: the first `Tween` call for an id returns the target (nothing animates in from zero);
`TweenFrom` starts from an explicit initial value (enter animations); a new target restarts from the
current value with no jump; an unchanged target keeps the in-flight duration and ease; tracks untouched
for 120 frames are forgotten (`Forget` drops one at once). `motion::Reset()` MUST be called when the
ImGui context is destroyed or fonts and theme are rebuilt.

### 6.4 Reduced motion

Sources: `--launcher-reduced-motion`, `[launcher] reduced_motion = true`. Effects: `BuildTheme(...,
reduced_motion = true)` sets all three durations to 0; `motion::Config::reduced = true` makes tweens and
pulses snap while `Time()` keeps advancing, so spinners and indeterminate progress still move (they
indicate activity, they are not decoration). The content fade is forced off.

### 6.5 Render on demand and determinism

Hosts render a frame after any OS input or window event, while a mouse button is held, while text input
is active, while `motion::AnyActive()` is true and while `host::Callbacks::needs_frame()` returns true;
they keep rendering for 3 frames after the last such activity, and for up to 0.6 s while an item is hovered
or holds visible focus (Dear ImGui shows a tooltip only after its delay has passed in rendered frames), then
sleep until the next event. Unless `host::Config::always_render` (or a capture) is set. A host that relies on
its present call for pacing MUST also cap the frame rate itself: on Windows the present does not wait for
the display for about a second after the window is shown, nor while the window is covered or the display is
asleep, and a loop that still has a reason to draw would spin (the Windows host allows 1.5 times the
monitor's refresh rate, then sleeps). Widgets that animate without a tween (spinner,
indeterminate progress) call `motion::RequestFrames`. Gamepad input and background work (update checks,
media validation) do not wake the loop by themselves: the game reports them through `needs_frame`.

Rules that keep screenshots deterministic:

1. Captures run in `Clock::Settled`: every tween sits at its target, pulses are 0 and `Time()` is frozen.
2. A capture MUST NOT depend on the desktop. While capturing, hosts set `ImGuiConfigFlags_NoMouse`, give
   Dear ImGui a fixed frame time (`io.DeltaTime` = 1/60 s, so key repeat and tooltip delays count frames)
   and drop every input event from the window system (pointer, keyboard, focus): they call
   `io.SetAppAcceptingEvents(false)` and re-enable it only around the game's callbacks, so only input the
   game queues itself, such as a scripted pad, reaches the UI.
3. The backdrop is a pure function of brand, theme and size (`GenerateBackdrop`), dithered with a fixed 8
   x 8 ordered pattern.
4. No clock times, dates, frame counters or random values in visible text.
5. Network-dependent content (update state) MUST NOT change between capture runs: hosts SHOULD NOT start
   network checks in capture mode, or use the update mock (`<PROJECT>_UPDATE_MOCK_JSON`).
6. The capture is taken after a fixed number of frames (4) so auto-sized windows, the font and backdrop
   uploads and the initial focus have settled (9.6).

---

## 7. Input model

### 7.1 Devices

| Device | Behaviour |
|---|---|
| Mouse | hover feedback on every interactive item; wheel scrolls the content region; the title bar drags the window (custom frame) |
| Touch | arrives as mouse input; taps activate; hover-only affordances MUST have a tap equivalent; there is no drag-to-scroll (limitations) |
| Keyboard | arrow keys and Tab navigate (Dear ImGui keyboard navigation); Enter / Space activate; Esc cancels; shortcuts in 7.3 |
| Gamepad | D-pad navigates, A activates, B cancels, L1 / R1 page, Start plays, Back opens quick find (7.2) |

The game reads controllers with its own input layer and passes the held mask to `PadFeed(ImGuiIO&,
uint16_t held, bool connected)` once per frame after `ImGui::NewFrame`; `PadSyncBackendFlag` runs between
the platform backend's `NewFrame` and `ImGui::NewFrame` (`host::Callbacks::before_new_frame`). The
launcher therefore sees exactly the controllers the game sees, and the platform backend's own gamepad
support is off (the SDL3 backend runs in manual mode with no pads).

### 7.2 Gamepad button map

| Kit bit | Fed to Dear ImGui | Shell meaning | Notes |
|---|---|---|---|
| `kPadUp` / `kPadDown` / `kPadLeft` / `kPadRight` | D-pad keys | move focus | analog sticks are not used |
| `kPadA` | FaceDown | confirm / activate | `PadEvents::confirm` |
| `kPadB` | FaceRight | cancel: close a popup, close quick find | never exits the launcher; `PadEvents::cancel` |
| `kPadX`, `kPadY` | never | reserved | Dear ImGui 1.91 starts window switching on a held FaceLeft and text input on FaceUp |
| `kPadL1` / `kPadR1` | never | previous / next page (`PadEvents::page_prev` / `page_next`) | Dear ImGui would read them as slider tweak modifiers |
| `kPadStart` | never | Play, when `can_play()` is true | `allow_play_when_blocked` does not apply to Start |
| `kPadBack` | never | open / close quick find | |

`PadFeed` returns the buttons pressed since the last call as `PadEvents`; the game copies them into
`ShellInput` (`page_prev`, `page_next`, `start`, `back`) together with `has_gamepad` (a pad is connected)
and `modal_blocking`. Edge detection: `PadReset(held, prime_held)` re-primes, so a button held while the
launcher opens does not fire; `PadRelease` releases the fed keys and un-primes when the UI closes. On
disconnect `PadFeed` releases all keys and clears `ImGuiBackendFlags_HasGamepad` in the same call.
Paging, Start, search and quick find are suspended while `modal_blocking` is true.

### 7.3 Keyboard map

| Key | Action |
|---|---|
| Arrows, Tab, Shift+Tab | move focus (Dear ImGui) |
| Enter, Space | activate (Dear ImGui) |
| Esc | close a popup; in the search pill clear the text and leave the field; close quick find; never exits |
| Ctrl+F | focus the search pill |
| Up / Down, Enter (search pill active) | move through the results; jump to the cursor result |
| Ctrl+Page Up / Ctrl+Page Down | previous / next page (key repeat) |

Ctrl+Tab is deliberately unbound: holding Ctrl after Tab opens Dear ImGui's own window list, which the
public API cannot disable. There is no save or play shortcut; the Save chip and the Play button are in
D-pad and Tab order.

### 7.4 Focus ring and D-pad order

The focus ring (`draw::FocusRing`) is drawn only while `ImGuiIO::NavVisible` is true (keyboard or gamepad
was the last input); moving the mouse hides it. Exactly one item shows it. It is never a hover indicator,
and programmatic focus (start-up, search jumps) does not show it until navigation is used.

| In D-pad order | Not in D-pad order (reachable another way) |
|---|---|
| every content control: rows (including read-only `ValueRow` / `StatusRow`), buttons, segments, sliders, selects, choice cards, Advanced headers | tab segments and rail items (L1 / R1) |
| the summary card's Play button | title-bar Play chip (Start), search pill (Ctrl+F; Back opens quick find), title chips (page equivalents, 4.21), window buttons (system, Exit chip) |
| banner actions, close buttons and tooltip text blocks | hints, key caps, badges, chips (not interactive) |
| the status bar's Save chip (while dirty) and Exit chip (when shown) | |
| modal content (quick-find list, game modals) | |

The content column and the status bar chips share one navigation scope: D-pad Down from the last content
item reaches the chips, Up from a chip returns to the visible content. While there are unsaved changes,
Down from the content MUST land on the Save chip, wherever the two chips sit relative to the control it
came from: the shell keeps the Exit chip out of the D-pad order until a status chip has focus, and from
there Left / Right move between Save and Exit. With nothing to save, Down lands on the Exit chip.

End-of-page scrolling: when D-pad Down / Up on the last / first focusable item does not move focus
(trailing rows without a focusable control), the content scrolls one row (`row_min_height`) instead,
keeping the focused item fully visible; when the next step would push it out of view, focus moves to an
invisible end-of-page anchor, which scrolls to the end. While focus is in the content and it can still
scroll down, the status chips leave the D-pad order, so Down keeps scrolling; at the end Down moves on to
them. The shell finds the focused item by drawing the page with a uniquely coloured focus ring and
probing the content draw list (Dear ImGui 1.91.0 has no public accessor for the navigation item); an
explicit accessor is a possible future change.

### 7.5 Glyph styles

`PadStyle` selects the glyph set for `HintBar`: `Xbox`, `PlayStation`, `Nintendo`, `SteamDeck`,
`Keyboard`. Mapping is positional (SDL3 south / east / west / north): the bottom face button always
confirms, whatever its printed label.

| Semantic | Xbox | PlayStation | Nintendo | SteamDeck | Keyboard |
|---|---|---|---|---|---|
| A (bottom) | A | cross shape | B | A | Enter |
| B (right) | B | circle shape | A | B | Esc |
| X (left) | X | square shape | Y | X | Space |
| Y (top) | Y | triangle shape | X | Y | Tab |
| LB / RB | LB / RB | L1 / R1 | L / R | L1 / R1 | PgUp / PgDn |
| LT / RT | LT / RT | L2 / R2 | ZL / ZR | L2 / R2 | LT / RT |
| Start | MENU | OPTIONS | + | MENU | Enter |
| Back | VIEW | CREATE | - | VIEW | Ctrl+F |

Unknown names pass through as text ("F1", "Ctrl+F"). Shapes are vector-drawn inside the cap because the
embedded text subset has no such code points. Selection: the game sets `ShellConfig::pad_style` from the
controller family its input layer reports (`SteamDeck` on that device, `PlayStation`, `Nintendo`, else
`Xbox`); the shell itself switches to its keyboard hint set whenever no gamepad is connected.

### 7.6 Text input without a keyboard

No task in the launcher requires typing. The search field is a convenience for keyboards; quick find
(4.19) gives the same jump with the D-pad. A launcher MUST NOT open an on-screen keyboard on its own.
File and folder selection uses the game's in-app file browser (a game modal, D-pad driven), with the
system dialog as an optional second button.

---

## 8. Brand parameterisation

### 8.1 Worked example: cyan (Psi-Ops)

| Field | Value |
|---|---|
| `title` | "Psi-Ops: The Mindgate Conspiracy" |
| `short_title` | "Psi-Ops" |
| `version_label` | "v" + the build's version macro |
| `cta_label` | "Play Psi-Ops" |
| `accent` | #0A7A9C (deep teal fill) |
| `accent_bright` | #46D9F5 (bright cyan indicator) |
| `tint_strength` | 0.35 |
| `motif` | `Rings` |
| `seed` | 0x50534930 |

Computed: fill L 0.54, C 0.10, no nudge; white `text_on_accent` at 4.7:1; fill on surface 3.7:1;
`accent_bright` = `focus_ring` #46D9F5 at 10.7:1. Why it works: the deep teal carries white text on the
Play button and Primary buttons, the bright cyan marks every active state on dark glass, and the cool hue
keeps the tinted neutrals near-neutral. Choosing a swatch replaces the teal and derives the indicator
from it (5.8).

### 8.2 Worked example: red and amber (a horror title)

| Field | Value |
|---|---|
| `title` / `short_title` | the game's title / short title |
| `cta_label` | "Play" |
| `accent` | #C8323A (blood red fill) |
| `accent_bright` | #F0B04A (amber indicator) |
| `tint_strength` | 0.30 |
| `motif` | `Nebula` (slow fog bands) |
| `seed` | 7 |

Computed: fill L 0.55, C 0.19, no nudge; white `text_on_accent` at 5.1:1; fill on surface 3.4:1;
`accent_bright` at 9.4:1. Why it works: the red stays a true red with white text, the amber carries the
indicators a red cannot carry on dark glass, and the warm tint gives surfaces a faint brown cast without
looking muddy at 0.30. The backdrop glows in the red's hue family.

### 8.3 Worked example: violet and gold (a noir title)

| Field | Value |
|---|---|
| `title` / `short_title` | the game's title / short title |
| `cta_label` | "Play" |
| `accent` | #7A5BB0 (violet fill) |
| `accent_bright` | #E0B050 (gold indicator) |
| `tint_strength` | 0.40 |
| `motif` | `Grid` (fine blind-like lines) |
| `seed` | 23 |

Computed: fill L 0.54, C 0.13, no nudge; white `text_on_accent` at 5.1:1; fill on surface 3.4:1;
`accent_bright` at 9.0:1. Why it works: the violet fill and backdrop set the mood, the gold marks active
states, and the violet tint keeps the neutrals cool. A brand that wants gold as the fill gets an amber
backdrop instead (limitations).

### 8.4 New-brand checklist

1. Pick the fill and the indicator colour (5.9) and record both hex values.
2. Build the theme and check `ContrastRatio(text_on_accent, accent) >= 4.5` without a nudge (compare
   `Theme::accent` with `GameBrand::accent`), `accent` on the reference surface >= 3.0, and
   `accent_bright` on the reference surface well above 3.0 (reference surface: `glass` over
   `neutral[1]`).
3. Set `tint_strength` (0.25 to 0.45) and look at the neutral ramp: indices 2 to 5 must still read as
   dark grey, not as a colour.
4. Choose a `BackdropMotif` and a `seed`; bake at 1280 x 800 and check that no bright area sits behind
   the content column.
5. Write `title`, `short_title`, `version_label` (from the build's version macro, never hand-typed) and
   `cta_label` in sentence case.
6. Set `PageDesc::group` for each page; keep the canonical captions unless they do not fit the game.
7. Run the screenshot protocol (14.2) for every page on the Software tier and the GPU tier.
8. If the brand accent equals a swatch, persisting that swatch id is redundant and the preference stays
   default.

---

## 9. Host contract

### 9.1 Lifecycle

`host::RunResult host::Run(const host::Config&, const host::Callbacks&, void* native_instance = nullptr,
bool* closed_by_os = nullptr)` creates the window, device, ImGui context and backends, runs the loop,
captures, and tears down. `RunResult::InitFailed` means nothing was shown; `RunResult::DeviceLost` means
the renderer stopped working after the window was shown and the loop ended early (the Windows host checks
`Present` for a removed or reset device). In both cases the game decides (start directly, or report).

| Step | Host does | Callback |
|---|---|---|
| 1 | create the window at `width_dp x height_dp x scale` (2.4), the device and swapchain or renderer; an ImGui context with `io.IniFilename = nullptr`, keyboard and gamepad navigation flags and, while capturing, `ImGuiConfigFlags_NoMouse`; platform and renderer backends | `log` on failure |
| 2 | build the `TextureBackend` | - |
| 3 | first setup and window shown, before the first frame | `setup(SetupContext{io, scale, size_px, textures, first = true, display_size})`, `on_opened(width_px, height_px, scale)` (the relative order differs per host; a game MUST NOT depend on it) |
| 4 | loop: drain OS events; handle scale or size changes (9.4); renderer and platform backend `NewFrame` | `before_new_frame(io)` |
| 5 | `ImGui::NewFrame`; | `frame(Frame)` returns `WindowRequest` |
| 6 | `ImGui::Render`, render, present | - |
| 7 | capture when due (9.6) | `on_captured(path, w, h, ok)` |
| 8 | idle when nothing to draw (6.5): wait for events at most 16 ms while a pad is connected, 100 ms otherwise; never render while minimized | `needs_frame()`, `pad_connected()` |
| 9 | the loop ends on `WindowRequest::quit`, an OS close (`*closed_by_os = true`) or a finished capture | - |
| 10 | GPU idle; the game releases its textures and pending input; leftover textures are destroyed | `on_before_teardown(TextureBackend&)` |
| 11 | destroy the backends and the ImGui context, call `motion::Reset()`, destroy the device, then the window; drain quit and window events; return `Completed` (or `DeviceLost`) | - |

`Frame` provides `index` (frames rendered so far), `elapsed_s`, `delta_s` (0 on the first frame; pass to
`motion::NewFrame`), `scale`, `size_px`, `display_size`, `textures`, `native_window` (HWND or
`SDL_Window*`). `size_px` is the framebuffer size in pixels; `display_size` is the window size in Dear ImGui
display coordinates, the space the shell lays out in. They are equal except where the framebuffer is denser
than the window (a high-density compositor on Linux): textures are baked at `size_px`, and rects computed in
display coordinates are scaled by `size_px / display_size` first.
`Frame::maximized` reports a maximized window and `Frame::placement` where it is (11.2).
`WindowRequest` returns `quit`, `minimize`, `toggle_maximize`,
`drag_rect` and `no_drag_rects` (copied from `ShellResult`,
in Dear ImGui display coordinates; the host converts them to native units).

Inside `frame`, the game calls `motion::NewFrame(delta_s)`, feeds the pad (`PadFeed`), builds
`ShellInput`, calls `DrawShell(config, pages, count, state, callbacks, input)`, draws its own modals, and
maps `ShellResult::play` / `exit` to `WindowRequest::quit` (remembering which one).

### 9.2 TextureBackend

Interface in `src/ui_kit/kit_backdrop.h`; every call on the UI thread.

| Member | Contract | D3D12 (as built) | SDL_Renderer (as built) | Vulkan (implementer) |
|---|---|---|---|---|
| `bool Create(const ImageRGBA8& image, bool opaque, Texture& out)` | synchronous upload of RGBA8 top-down pixels (`R | G << 8 | B << 16 | A << 24`); `opaque` allows the backend to disable blending; fills `id` (an `ImTextureID` for `ImDrawList::AddImage`), `w`, `h`, `slot` | committed texture and upload buffer, SRV in slot 1..15 of the 16-slot ImGui descriptor heap (slot 0 is the font atlas), `id` = GPU descriptor handle; `opaque` is ignored (the DX12 backend always blends) | `SDL_CreateTexture` (`SDL_PIXELFORMAT_ABGR8888`, static), `SDL_UpdateTexture`, blend mode none when opaque, linear scaling | `VkImage`, memory, view and sampler, staging copy, descriptor set from the ImGui Vulkan backend's texture registration |
| `void Destroy(Texture&)` | the host guarantees the GPU is idle; safe on an invalid texture | release the resource, free the slot | `SDL_DestroyTexture` (only textures it still owns) | remove the descriptor set, destroy view, image and memory |
| `bool IsSoftware() const` | true for CPU rasterisers | false | true when the renderer is "software" | true for CPU device types (for example lavapipe) |

`Create` and `Destroy` MUST be callable from the `frame` callback as well as from `setup`: live
appearance changes re-bake mid-run (9.5). The host MUST reserve descriptors for the font atlas plus at
least two textures (the backdrop and its replacement during a re-bake), and MUST destroy every texture
the game left alive before the device (step 10).

### 9.3 Fonts

In `setup`: `atlas->Clear()`; `LoadFonts(atlas, scale, FontOptions{}, fonts)`; on false fall back to
`AddFontDefault()` with an empty `FontSet`; `SetFonts(&fonts)`. The host releases the backend's font
texture before a rebuild `setup` and recreates it afterwards. The `FontSet` stays alive for the whole
run; the unmasked font blobs live for the process (`FontDataOwnedByAtlas = false`), so the atlas can
rebuild on every scale change.

Face details: Inter at opsz 14, Regular (wght 400) and SemiBold (wght 600); `body` and `title` have the
Phosphor icon subset merged at the text size with monospaced advance and a whole-pixel vertical offset
that centres icons on the cap height; horizontal oversampling 2 at 24 px and below. All faces with icons
fit a 1024 x 1024 atlas at scale 2.5. `IconUtf8(Icon)` returns "" without icons, so labels degrade to
text. Icon strings MUST NOT pass through text sanitisers that strip code points above U+00FF.

### 9.4 Scale and size changes

Windows: on `WM_DPICHANGED` (unless the scale is forced) the host adopts the suggested rect at once and
records the new DPI; on `WM_SIZE` it records a resize. On the next loop iteration, before `NewFrame`:

1. wait for the GPU to be idle;
2. if the scale changed: release the backend's device objects (font texture and its descriptor);
3. if the size changed: resize the swapchain;
4. call `setup` with `first = false` and `rebuild_fonts` = "the scale changed";
5. if the scale changed: recreate the backend's device objects;
6. log `kit host: rebuild -> scale <s>, <w>x<h>` (diagnostics, not a marker; not logged for each step of a
   border drag).

`SetupContext::rebuild_fonts` is true at startup and after a scale change. When it is false only the size
changed: the font atlas is still valid and MUST NOT be touched, and `setup` SHOULD be cheap, because it runs
many times a second while a border is dragged (re-bake the backdrop; keep fonts, and keep a decoded
background picture instead of reading the file again).

Linux: on a pixel-size or display-scale change the host releases the font texture, calls `setup(first =
false)` with the new `size_px` (the scale stays fixed), recreates the font texture and logs `kit_host:
rebuild for <w>x<h> px`.

In `setup`, the game rebuilds fonts, the theme (`BuildTheme` at the new scale), `ApplyToImGuiStyle`,
calls `motion::Reset()` and re-applies its motion config when `first` is false, and re-bakes the backdrop
at the new size (9.5). `setup` MUST be callable repeatedly and MUST destroy the previous backdrop texture
before creating the new one.

### 9.5 Baked backdrop and chrome

The backdrop and the fixed panes are composed once on the CPU into one opaque image, uploaded as one
texture and drawn 1:1. Each frame then costs one opaque blit plus the live widgets, which is cheap even
on SDL's software renderer, and the blur is computed once instead of per frame.

```
theme  = BuildTheme(brand, scale, textures.IsSoftware() ? Software : Gpu, Comfortable, reduced)
layout = ComputeShellLayout(display_size, theme, shell_config)
n      = ChromeRects(layout, theme, shell_config, rects, 4)
scale each rect by size_px / display_size               // a no-op unless the framebuffer is denser
GenerateBackdrop(brand, theme, w, h, blur, image)  // or PrepareUserBackdrop(picture, ...), or fill surface_base
ComposeChrome(image, theme, rects, n)
if textures.Create(image, /*opaque=*/true, new_tex):
    textures.Destroy(old_tex)
    shell_config.backdrop = &new_tex; shell_config.chrome_baked = true
else:
    shell_config.backdrop = nullptr; shell_config.chrome_baked = false   // log, panes drawn live
```

| Topic | Rule |
|---|---|
| Baked panes | `ChromeRects` returns the title bar and status bar (full width, unrounded, `Glass::Strong`) and, in the sidebar layout, the rail (`Glass::Normal`): the panes that never move. The tab strip track, cards and banners are drawn live. |
| Re-bake triggers | size or scale change (every `setup`), layout change, accent change, backdrop preference change. Never on a page switch. |
| Generation | rendered at reduced resolution from `surface_base`, two soft glows in the accent hue and a neighbouring hue (28 to 44 degrees away, chosen by the seed, steered out of the brown band), and the motif drawn faintly; box-blurred (`BoxBlur`, 3 passes approximate a Gaussian); brightness-limited (5.3); bilinear upsampled with a gentle vignette and an 8 x 8 ordered dither so dark gradients do not band |
| Blur | `BackdropBlur::Strong` (default: 1/4 working resolution, radius 2.2% of the short side), `Light` (1/2, 0.8%), `Off` (full resolution, no blur); the working short side never drops below 160 px. Preference `[launcher] backdrop_blur` |
| User picture | `[launcher] backdrop = "picture"` with `backdrop_image` (UTF-8 path). Decoding is game glue (the kit has no decoder). The reference glue uses SDL3's built-in loader (PNG and BMP), checks the file header against limits before decoding (64 MB file, 8192 px a side), composites transparent areas over `surface_base` and pre-scales to at most twice the cover size; `PrepareUserBackdrop` then cover-fits it (centre crop), resamples and applies the same blur, limiter and dither. The reference glue keeps the decoded picture while the launcher runs (decoded for at least the desktop size) so a resize or an accent change re-bakes without reading the file again, and frees it at teardown. A picture that cannot be used falls back to the generated backdrop with a status message, never an error dialog. |
| None | `backdrop = "none"`: the image is filled with `surface_base` and the panes are composed onto it, so it is baked like the other two choices. |
| Upload failure | the only live-pane case: `ShellConfig::backdrop = nullptr`, `chrome_baked = false`; the shell fills `surface_base` and draws the panes live, with the same look. A host MAY also choose not to bake. |
| Live changes | appearance changes made while the launcher runs apply at the start of the next frame, before `DrawShell`: accent or reduced motion rebuild the theme (`BuildTheme`, `ApplyToImGuiStyle`, `SetTheme`, `motion::Configure`) and re-bake; a layout change sets `ShellConfig::layout` and re-bakes; background, picture and blur changes only re-bake. The new texture is created before the old one is destroyed. |

### 9.6 Capture

| Mode | Trigger | Behaviour |
|---|---|---|
| Single BMP | `--capture-launcher-bmp <path>` (`host::Config::capture_bmp`) | Settled clock (selected by the game, 6.3), no mouse, always rendering; after `capture_after_frames` (4) frames the host reads the frame back (Windows: the finished back buffer, after a GPU wait and before it is presented; Linux: `SDL_RenderReadPixels` before present), writes it with `WriteBmp32`, calls `on_captured` and ends the loop |
| Frame sequence | `--capture-launcher-sequence <dir>` + `--capture-launcher-frames N` (1..600, default 60) | FixedStep clock, always rendering, no mouse; frames written to `SequenceFramePath(dir, i)` (`frame_000.bmp`, ...); ends after N frames. A sequence and a single BMP MAY be requested together: both are written and the loop ends when both are done |
| Scripted input | `--launcher-nav-script "<script>"` | `ParsePadScript` / `PadScriptMask` produce the pad mask per frame: comma-separated `BUTTON@FRAME` or `BUTTON@FRAME+HOLD` (default hold 2), buttons UP DOWN LEFT RIGHT A B X Y L1 R1 START BACK, case-insensitive. The game treats a script as a connected pad and asks for frames until it has run out |

A capture always ends as an Exit: the game ignores Play during a capture (logging it) and writes nothing.
`WriteBmp32(path, width, height, pixels, row_pitch, is_rgba, top_down)` writes a 32-bit bottom-up BMP
with alpha forced to 255, creates parent directories and opens wide paths correctly.

### 9.7 Command line and environment

From `src/common/launcher_cli.h` (`Options`, `Parse`, `ParseFromProcess`, `EffectiveMotion`). Both
`--flag value` and `--flag=value` are accepted; `--flag value` always consumes the next argument. The
parser is pure: no writes, no logging.

| Option | Environment | Values | Effect |
|---|---|---|---|
| `--launcher-tab N` | - | integer (`atoi`), clamped to 0..5 | initial page (3.6) |
| `--open-file-browser` | - | flag | open the in-app media browser at start |
| `--capture-launcher-bmp <path>` | - | UTF-8 path | single capture, then exit (9.6) |
| `--launcher-autoplay-ms N` | `XBE_LAUNCHER_AUTOPLAY_MS` | N > 0 (`atoi`) | press Play automatically after N ms; the variable is read first, the flag overrides it only with a value > 0; ignored during a capture |
| `--launcher-motion` | `XBE_LAUNCHER_MOTION` | `realtime`, `settled`, `fixed` (case-insensitive) | clock mode; the flag wins; invalid values are ignored |
| `--launcher-reduced-motion` | - | flag | reduced motion for this run |
| `--launcher-layout` | - | `sidebar`, `tabs` (case-insensitive) | layout for this run; invalid values leave the saved preference |
| `--launcher-scale` | - | 0.75..3.0 (strict float) | forced UI scale; anything else means automatic |
| `--launcher-size` | - | `<W>x<H>` in dp, 640..7680 x 400..4320 | client size for this run, also in captures; anything else means the default |
| `--launcher-maximized` | - | flag | start maximized (where the window is resizable) |
| `--launcher-accent` | - | swatch id | accent for this run; an unknown id gives the brand accent |
| `--capture-launcher-sequence <dir>` | - | UTF-8 path | frame-sequence capture |
| `--capture-launcher-frames N` | - | 1..600 (strict integer) | frames in the sequence; 60 when a directory is given and N is missing or invalid; ignored without a directory |
| `--launcher-nav-script` | - | script (9.6) | scripted pad input |
| - | `XBE_LAUNCHER_PERF` | non-empty and not "0" | the host logs average build, render and present times every 120 frames |
| - | `XBE_LAUNCHER_NATIVE_FRAME` | non-empty and not "0" | Windows: native window frame instead of the custom title bar (2.6) |

`EffectiveMotion` treats these as automation and selects Settled: a BMP capture, autoplay, the flags
`--replay-input`, `--record-input`, `--replay-mode`, `--replay-exit`, `--state-log` (exact, or
`--flag=<non-empty>`), and the variables `XBE_INPUT_REPLAY`, `XBE_INPUT_RECORD`, `XBE_AUTOTEST`,
`<PROJECT>_AUTOTEST`, `XBE_MKB_AUTOTEST`, `XBE_REPLAY_MODE`, `XBE_STATE_LOG`, `XBE_REPLAY_EXIT`,
`XBE_AUTOTEST_SCRIPT`, `XBE_AUTOTEST_OUT_DIR`, `XBE_MKB_AUTOTEST_SCRIPT` (non-empty and not "0").

Switches owned by the game runtime (not the launcher parser), which a different host SHOULD keep so the
shared test tooling works unchanged:

| Switch | Effect |
|---|---|
| `--launcher`, `XBE_SHOW_LAUNCHER`, `--capture-launcher-bmp`, `--launcher-autoplay-ms`, `XBE_LAUNCHER_AUTOPLAY_MS` | force the launcher open |
| `--no-launcher`, `XBE_NO_LAUNCHER`; autotest, replay, record, auto-start, overlay and frame-capture switches | bypass the launcher |
| Shift held at start, or no valid configured media | force the launcher open |
| the saved "skip launcher" setting | otherwise bypasses the launcher |
| `XBE_SETTINGS_PATH`, else `--settings <path>` / `--settings=<path>` | settings file location (default: next to the executable) |

A project prefix (`<PROJECT>_...`) is used only for project-specific variables.

### 9.8 Log markers

Tests search the session log for these substrings; they are written by the game glue (through its
logger), not by the core kit. A conforming launcher MUST emit the three marked "test" exactly.

| Marker (prefix) | When | Emitted from | Test |
|---|---|---|---|
| `launcher: opened ` + `<platform> <renderer> window (<w>x<h>, autoplay_ms=<n>)` | the window is visible | `on_opened` | yes |
| `launcher: kit shell (scale <s>, <layout> layout, motion <clock>[, reduced])` | with the opened line | `on_opened` | no |
| `launcher: autoplay triggered ` + `after <ms> ms (<frames> frames) -> PLAY <TITLE>` | autoplay pressed Play | `frame` | yes |
| `launcher: Play ignored while capturing (frame <n>)` | scripted input pressed Play during a capture | `frame` | no |
| `launcher: captured ` + `<platform> BMP|sequence <path> (<w>x<h>, ok|failed)` | a capture finished | `on_captured` | no |
| `launcher: closed ` + `<platform> launcher (launch_game=true|false, frames=<n>)` | after `Run` returns | game glue | `launch_game=true` |
| `launcher: window or renderer could not be created` | `Run` returned `InitFailed` | game glue | no |

Host lines (`kit host: ...` on Windows, `kit_host: ...` on Linux) are diagnostics, not markers.

Autoplay fires only after at least 2 rendered frames and never during a capture; the game sets
`host::Config::always_render` while autoplay is pending, and `needs_frame` returns true until it fires.

### 9.9 Teardown and hand-off checklist

The host owns steps 1, 4 and 5; the game glue owns the rest.

1. **End the loop on one of four causes** (Play, Exit, OS close, capture complete) and remember which.
2. **In `on_before_teardown`: destroy game textures** (backdrop, user picture), **release the pad**
   (`PadRelease`), **cancel page-scoped pending input** (key-rebind capture) and close the file browser.
   Reason: textures belong to the launcher device; a capture left armed would swallow the first key in
   the game window.
3. **Host: wait for the GPU, shut down the renderer backend, then the platform backend, then destroy the
   ImGui context; reset the motion state.** Reason: backends release device objects they still reference.
4. **Host: destroy the device, then the window.** On Windows mark the destroy as programmatic so the
   window procedure posts no quit message, and unregister the window class. Reason: the game creates its
   own window next.
5. **Host: drain pending quit and window events.** Windows: remove every queued `WM_QUIT`. SDL: pump
   events, flush `SDL_EVENT_QUIT` and the window event range. Reason: a stray quit makes the game window
   exit on its first frame.
6. **On Play (and not closed by the OS): if dirty, save; then launch.** Saving MUST happen before the
   game starts; the reference glue saves right after `Run` returns. Reason: Play saves pending changes
   (11.4).
7. **On Exit, OS close, capture or init failure: write nothing** and stop background workers the game
   will not need (for example the update checker). Reason: zero writes on an unconfigured exit.
8. **When launching and Start is still held: wait for its release** (up to 250 ms, polling every 10 ms),
   then re-prime the kit's and the game's gamepad edge state. Reason: a Start still held would fire again
   on the game's first frame (skipping an intro or opening a pause menu).
9. **Log `launcher: closed ...` (9.8) and flush the log**, so the markers survive a failed boot; then
   return to the game, which boots or exits according to the remembered cause.

---

## 10. Platform matrix

| Aspect | Windows, D3D12 (`kit_host_win32_d3d12.cpp`) | Linux, SDL_Renderer (`kit_host_sdl_renderer.cpp`) | Vulkan-only host (own file) | Steam Deck / Gamescope |
|---|---|---|---|---|
| Window | Win32, borderless custom frame by default, native frame with `XBE_LAUNCHER_NATIVE_FRAME`; resizable, maximizable, snaps | SDL3 window with system decorations, resizable, centred; borderless when `SteamDeck=1` or the desktop is exactly 1280 x 800 | SDL3 window with `SDL_WINDOW_VULKAN` | borderless, not resizable, fills the 1280 x 800 screen |
| Size | 1280 x 800 dp x scale, or 1180 x 740 dp when that does not fit the work area; clamped to the work area, centred | 1280 x 800, or 1180 x 740 on a decorated desktop smaller than 1280 x 864 | as Linux | 1280 x 800 |
| Scale | monitor DPI / 96 (1.0..2.5), per-monitor-v2 rebuild | forced or 1.0; `SDL_WINDOW_HIGH_PIXEL_DENSITY` lets SDL scale the output on high-density compositors | 1.0 or the SDL display content scale (implementer's choice; MUST be stable for a run) | 1.0 |
| Device | dedicated D3D12 device (feature level 11_0), flip-discard, 2 BGRA8 buffers, present with vsync, wait for the GPU each frame | `SDL_CreateRenderer(window, "software")` unless `SDL_RENDER_DRIVER` names another; falls back to the default renderer; vsync on | own instance and device, separate from the game's, destroyed before the game starts | as Linux |
| Tier | Gpu | Software (Gpu with a hardware `SDL_RENDER_DRIVER`) | Gpu (Software on a CPU device type) | Software |
| Software fast path | - | after `ImGui::Render`, axis-aligned single-colour quads become `SDL_RenderFillRect` and 1:1 textured quads `SDL_RenderTexture`, emitted in draw order; glyphs, fringes and rounded shapes stay on the triangle path | - | as Linux |
| Idle | `MsgWaitForMultipleObjectsEx`, 16 ms with a pad, 100 ms without | `SDL_WaitEventTimeout`, 16 / 100 ms | `SDL_WaitEventTimeout` | as Linux; the pad is polled through `needs_frame`, not OS events |
| Capture readback | copy the finished back buffer to a readback buffer before present | `SDL_RenderReadPixels` before present | copy the swapchain image (needs transfer-source usage) to a host-visible buffer | as Linux |
| Window drag | `WM_NCHITTEST` from the drag rects | `SDL_SetWindowHitTest` only for a borderless window outside Gamescope with a drag rect (the reference glue sets none) | implementer's choice | none |
| Window buttons | minimize, maximize / restore, close | none | none | none |
| Known limits | Alt+Enter disabled (`DXGI_MWA_NO_ALT_ENTER`) | no automatic high-DPI scaling; software renderer cost grows with blended area, hence the baked chrome and the fast path | font atlas recreation API differs per ImGui Vulkan backend version | the system browser may be hidden in the gaming session; external links also show the URL in the status bar |

Why Linux defaults to the software renderer: creating an OpenGL renderer can make X11 recreate the window
for GLX and loads the system OpenGL stack into the process before the game opens its Vulkan window; on
headless and software drivers that path has fragile fallbacks. The launcher is a light 2D surface, so the
CPU renderer is sufficient, and the baked opaque backdrop plus the fast path keep it at 1.4 to 3.4 ms per
frame (5.7).

---

## 11. Persistence rules

### 11.1 Zero writes on an unconfigured exit

A launcher started with no settings file and closed with Exit (or the window close, or a capture) MUST
NOT create or modify any file in the settings location. The test suite asserts that the settings path it
passes does not exist afterwards. During a capture the reference glue disables all writes, so scripted
input cannot change files either.

### 11.2 Optional tables

Optional settings tables are omitted until the user configures them and are erased again when every field
returns to its default. The launcher's own table is `[launcher]` (`src/common/launcher_prefs.h`: `Prefs`,
`Get`, `Load`, `Save`, `IsDefault`, `Sanitize`):

| Key | Values | Default | Notes |
|---|---|---|---|
| `layout` | `tabs`, `sidebar` | `tabs` | |
| `accent` | swatch id or empty | empty = brand accent | |
| `reduced_motion` | bool | false | |
| `backdrop` | `procedural`, `picture`, `none` | `procedural` | |
| `backdrop_image` | UTF-8 host path | empty | convert with the game's UTF-8 path helpers, never through narrow-codepage strings |
| `backdrop_blur` | `strong`, `light`, `off` | `strong` | |
| `window_width`, `window_height` | client size in dp at host scale 1 (640..7680 x 400..4320) | not set | where the window was at the last save; written together |
| `window_x`, `window_y` | screen coordinates | not set | only with a size, and only where the window system reports positions |
| `window_maximized` | bool | false | only with a size |

Enum values are compared case-insensitively and unknown values are replaced by defaults on load and save
(`Sanitize`). `Save` writes only the keys that differ from the default and erases the table when
`IsDefault` holds. A game MAY expose layout, accent, reduced motion, the backdrop (generated, picture or
none) and its blur in an Appearance section (3.2); changes there are ordinary user changes: they set the
dirty state, take effect on the next frame (9.5) and are written by Save or Play.

Window placement. The host reports the window's normal (not maximized) position and client size and its
maximized state in `host::Frame::placement` (`host::WindowPlacement`); a game that wants the window to
reopen where the user left it copies that into its preferences and passes it back in
`host::Config::placement`. The host uses the size, opens maximized when asked, and uses the position only
when the top strip of the window would lie on a connected screen (otherwise it opens centred). Rules for
the reference launcher:

- Only a placement the user changed in this run is recorded (the placement the window opened with is the
  baseline). Not during captures, automated runs, with `--launcher-size`, or for a fixed borderless window.
- A changed placement is not a dirty state: it shows no Save chip. It is written by the next save: the Save
  chip, or Play, which saves when either a setting or the placement changed.
- Exit and closing the window never write it (11.1 holds).
- A window snapped to a screen edge is recorded as its snapped rectangle, so it reopens in the same place.

One-run look overrides (`--launcher-layout`, `--launcher-accent`, `--launcher-reduced-motion`) apply for
the run and are never written. When the user changes the overridden row, the override is dropped and the
new value is stored. An unknown accent id falls back to the game's default accent.

### 11.3 What may and may not be persisted

| Persisted (only after a user change) | Never persisted |
|---|---|
| game settings changed on any page | search text, quick-find cursor |
| launcher preferences (11.2) | open or closed Advanced sections |
| "skip launcher next time" | active page, scroll positions |
| dismissed update notice (an explicit user choice) | |
| window position, size and maximized state the user changed (11.2), with the next save | |
| | one-run overrides from the command line (`--launcher-layout`, `--launcher-accent`, `--launcher-scale`, `--launcher-reduced-motion`, `--launcher-tab`) |
| | anything changed by autoplay, capture, scripted input or tests |

### 11.4 Explicit save semantics

- Any change a user makes sets the dirty state (`ShellCallbacks::is_dirty`). A launcher SHOULD clear it
  when every value returns to the loaded state; it MAY keep it set.
- While dirty, the status bar shows "Unsaved changes", a warning dot and the Save chip.
- Save (the chip, by pointer, D-pad or Tab) calls `on_save`, which writes, clears dirty and shows a saved
  status.
- Play: if dirty, save first, then hand off; if not dirty, hand off without writing (game glue, 9.9). The
  Play hint on the summary card says so while dirty.
- Exit with unsaved changes discards them and writes nothing. A launcher MAY require a second Exit within
  a few seconds after showing "Unsaved changes will be discarded" in the status bar; it MUST NOT show a
  modal dialog.
- Exception: applying a staged update that restarts the program saves first (the restart would otherwise
  lose pending changes).
- Auto-save is not part of this design.

---

## 12. Accessibility

| Topic | Requirement |
|---|---|
| Text contrast | primary 7:1, secondary 4.5:1, tertiary 3:1 on the reference surface (enforced, 5.3); `text_disabled` is exempt and MUST NOT carry information that is not also stated elsewhere |
| Non-text contrast | focus ring and `accent_bright` indicators 3:1, text on the fill 4.5:1 (enforced); the fill as a toggle track 3:1 (brand responsibility, 5.9) |
| Visible focus | a 2 dp ring with a 2 dp gap on the focused item whenever keyboard or gamepad navigation is active; never removed for aesthetics |
| Text scale | text follows the UI scale; `--launcher-scale` up to 3.0; layouts reflow by scrolling, not clipping |
| Reduced motion | preference and flag (6.4); no information is conveyed by motion alone |
| Colour-independent status | every status pairs colour with an icon or a word: badges state the result in text, `StatusText` carries a severity icon, the status bar text names the state, toggles show state by knob position |
| Target sizes | content targets at least 32 dp tall (rows 48); the status chips (22) and title-bar controls (24 to 28) are below that: the status chips are also in D-pad order, and every title-bar control has a page or system equivalent; touch hit areas SHOULD extend to 40 dp |
| No timing | nothing in the launcher times out except autoplay, which is a test switch |
| Language | sentence case, plain verbs, no jargon in labels; technical names (upscaler names) belong in values, not labels |

---

## 13. Copyright-clean asset rules

1. No game art in the repository or the binary: no logos, box art, screenshots, textures, fonts or sounds
   from the game or its publisher. The launcher reads nothing from the game media to decorate itself.
2. Backdrops are procedural (generated in code from the brand) or a picture the user supplies at run
   time. A user picture is never copied into the repository or the release.
3. Fonts are embedded under permissive licences: Inter (SIL Open Font License 1.1) and Phosphor Icons
   (MIT). Full licence texts and the subset description live in `THIRD_PARTY_NOTICES.md`; the generated
   source carries the copyright lines in its header. The Inter licence declares no Reserved Font Name, so
   the family name is kept; the generator renames the family automatically if a future licence text
   declares one.
4. The font data is produced by `tools/gen_ui_kit_fonts.py` from upstream files kept in the git-ignored
   `.local/fonts/` folder (never committed): static instances, subset to Latin-1 plus a few punctuation
   marks (en and em dash, curly quotes, bullet, ellipsis, right arrow) and the kit icons remapped to
   U+E000 in `Icon` order, with layout and hinting tables removed. `--check` fails when the committed
   output is stale; `--scan-binary <file>` runs the audit's binary token scan on a built binary.
5. The blobs are XOR-masked with a seeded 32-bit LCG keystream (state = state x 1664525 + 1013904223, key
   byte = state >> 24) and verified at load with an FNV-1a checksum. Reason: release audits scan every
   binary and tracked file for case-insensitive substrings (personal names, paths and other tokens);
   compressed glyph data can contain such byte sequences by chance. The generator runs the audit's own
   text and binary scans on every masked blob and on the generated text, and moves to the next seed on
   any hit, so a clean seed is found deterministically.
6. Icons are added by appending to `Icon` in `src/ui_kit/kit_icons.h` and the generator's table at the
   same position, then regenerating. Entries are never reordered or removed (persisted and compiled code
   points would shift).
7. Nothing is copied from other launchers: no strings, names, icons, artwork or colour themes.
   Measurements of other designs are used as rationale for sizes and timing only.
8. Tracked files and binaries contain no personal names, e-mail addresses or local filesystem paths.
   Build paths are remapped out of binaries by the build system.

---

## 14. Conformance

A launcher conforms when it passes every item below. Items are numbered for reference in reviews. "Page
captures" means the captures of 14.2; the reference suite is `tools/test_m5_ux.py --only-launcher-tabs`
(no game media needed, works with a headers-only build).

### 14.1 Checklist

| Item | Requirement | How to check |
|---|---|---|
| F1 | region sizes of 2.3 at scale 1, within 1 dp | measure the bars, tab strip and column in the page captures |
| F2 | the large Play button on page 0's summary card; the Play chip in the title bar on every page | page captures |
| F3 | column centred and at most 920 wide in both layouts; only the content scrolls | a tabs capture against a `--launcher-layout sidebar` capture of the same page |
| F4 | narrow widths behave as 2.4; nothing clipped | `--launcher-scale 2.0` on a work area below 1280 x 800 dp |
| F5 | drag and no-drag regions as 2.6; no window buttons and an Exit chip under Gamescope | drag the title bar, click every chip; a `SteamDeck=1` run |
| N1 | six canonical pages at indices 0..5 | page captures `tab0` to `tab5` show Play to Tools in order |
| N2 | tab strip by default; sidebar from the same registry | `--launcher-layout sidebar`, `[launcher] layout = "sidebar"` |
| N3 | L1 / R1 page with wrap-around; suspended during game modals | sequence capture with `--launcher-nav-script "L1@10,R1@20,R1@30"` shows Tools, Play, Graphics; with `--open-file-browser` no page change |
| N4 | `--launcher-tab N` opens page N | page captures: at least 5 distinct hashes (14.2) |
| N5 | every row has a `SettingMeta` entry; search reaches rows inside Advanced sections | search an advanced row's label, press Enter: the section opens and the row pulses |
| C1 | anatomy and states of section 4; sizes from the theme | review page code for hard-coded pixels and colours |
| C2 | exactly one `Cta` (summary card), at most one `Primary` per view | page captures |
| C3 | status pairs colour with an icon or text | review badges, status lines and banners |
| C4 | segmented controls for 2 to 5 short options, selects for more | review |
| M1 | page switches instant; durations as 6.1 | the motion-review capture of 14.2: the page changes completely between two frames after frame 10; the pill lands 7 to 8 frames after the press |
| M2 | reduced motion zeroes durations, activity indicators keep moving | the same capture with `--launcher-reduced-motion`: the pill lands on the next frame |
| M3 | the idle launcher stops rendering | `XBE_LAUNCHER_PERF=1`, no input: the perf lines count idle iterations, no new frames |
| I1 | every content control, Save and Exit reachable and operable with D-pad and A; B never exits | walk every page with a controller |
| I2 | Start plays when play is possible; Back opens quick find with the first row selected, A picks it | controller |
| I3 | focus ring on the focused item while navigation is active, hidden after mouse use | controller and mouse |
| I4 | no task requires typing | repeat I1 without a keyboard |
| I5 | a button held at open does not fire; Start used for Play does not reach the game | hold A while launching; play with Start: no pause menu or skipped intro in the game |
| I6 | trailing rows without controls scroll into view before focus reaches the status chips | D-pad Down on the Tools page |
| P1 | zero writes on an unconfigured exit | the page captures leave the `--settings` path absent |
| P2 | optional tables omitted until configured, erased when back to default | change one launcher preference and Save: `[launcher]` holds that key only; revert and Save: the table is gone |
| P3 | Play saves when dirty; Exit never writes; nothing of 11.3's "never" column is written | compare the settings file around an Exit with pending changes |
| H1 | fonts and icons embedded; no host font or image read | a page capture in a container without system fonts matches |
| H2 | teardown as 9.9 | the autoplay hand-off of 14.2: no stray quit or resize on the game's frame 0 |
| H3 | the test markers of 9.8 exactly | the autoplay hand-off of 14.2 passes |
| H4 | DPI and size changes rebuild without a frame of garbage | move the Windows window between monitors with different scales |
| H5 | the contrast pairs of 5.3 hold, including the toggle track | `ContrastRatio` on the built theme (8.4 step 2) |
| T1 | the screenshot protocol passes on every supported platform | 14.2 |
| T2 | captures are reproducible | run the page captures twice: `tab_hashes` in `m5_ux_report.json` are identical |

### 14.2 Screenshot test protocol

Per platform, with a fresh, non-existent settings path `S`:

| Step | Command line and environment | Check |
|---|---|---|
| Page captures | for each page index i: `--launcher --launcher-tab i --capture-launcher-bmp <dir>/tab<i>_<name>.bmp --settings S` with `XBE_SHOW_LAUNCHER=1` and `XBE_SETTINGS_PATH=S`; Linux adds `SteamDeck=1`, `SDL_AUDIODRIVER=dummy` and a 1280 x 800 x 24 virtual display | exit code 0; image at least 320 x 240; Linux image exactly 1280 x 800 (warning otherwise); not black: mean luma at least 2.0 and at least 1% of sampled pixels with luma above 12 |
| Uniqueness | SHA-256 of each page image | at least 5 distinct hashes for the six canonical pages (the current threshold); conforming launchers SHOULD produce all distinct |
| Zero write | after all page captures | `S` does not exist |
| Media browser | `--launcher --open-file-browser --capture-launcher-bmp <dir>/file_browser.bmp` | not black (as above) |
| Autoplay hand-off | `XBE_LAUNCHER_AUTOPLAY_MS=400` with valid media and a game autotest script that exits after a set time | log contains `launcher: opened `, `launcher: autoplay triggered `, `launch_game=true`, a game boot marker, and the game's clean-exit marker after the required number of frames |
| Motion review (optional) | `--capture-launcher-sequence <dir> --capture-launcher-frames 60 --launcher-nav-script "R1@10,DOWN@20,DOWN@26,A@40+6"` | as M1; hover and focus feedback settles within 4 frames |

The clock is Settled automatically for BMP captures and autoplay (6.3), the pointer is ignored, and the
capture is taken after 4 frames. The suite lives in `tools/test_m5_ux.py` (`--only-launcher-tabs` runs
the page captures, the zero-write check and the media browser capture; `--only-launcher-autoplay` the
hand-off); black-frame analysis is shared from `tools/test_m2_gameplay.py`. Results are written to
`.local/m5_ux/m5_ux_report.json`.

---

## 15. Adoption guide

### 15.1 Same-SDK project (copy the kit)

1. Copy `src/ui_kit/` unchanged, including `kit_font_data.cpp`, and the Inter and Phosphor notices into
   the project's third-party notices. Copy `src/common/launcher_cli.*` and `src/common/launcher_prefs.*`
   and adapt their includes to the project's path helpers. Both host files compile on every platform
   (each is guarded by `_WIN32`).
2. Define one `GameBrand` (8.4) in the game's host code, with strings from the project's version header.
3. Write the page adapters: six `PageDesc` entries in canonical order (3.2), each with a `SettingMeta`
   table next to its panel code and a stable dotted id per setting. A page that hosts several panels
   registers the concatenation of their tables, kept alive for the whole run.
4. Map existing panels onto rows: checkboxes become `ToggleRow`, short enums `SegmentedRow`, long enums
   `ComboRow` (or `BeginCombo` for built lists), numeric ranges `SliderIntRow` / `SliderFloatRow`,
   read-only facts `ValueRow` / `StatusRow`, actions `BeginSettingRow` + `Button` (several with
   `BeginRowControls`); group rows with `SectionHeader` + `BeginCard` / `EndCard`; move rarely used rows
   under `BeginAdvanced(id, "Advanced", count)`. Replace hand-picked colours with theme tokens and ad-hoc
   status text with `Badge`, `Chip` and `StatusText`. A panel not yet converted MAY be hosted inside a
   glass card as plain Dear ImGui content.
5. Build the Play page: summary card (4.5), media card, quick preset (segmented), launcher card.
6. Wire `ShellCallbacks`: `can_play` (media valid), `play_blocked_reason`, `is_dirty` and `on_save`
   (existing settings store), `collect_banners` (update and media problems), `collect_title_chips`
   (update chip), `status_line`, `on_page_changed` (cancel a rebind capture).
7. Write the glue around `host::Run` (`src/common/launcher_ui.cpp` is the reference):
   - `setup`: fonts (9.3), theme for the texture tier, `ApplyToImGuiStyle`, `SetTheme`, motion reset on
     rebuilds, backdrop bake (9.5);
   - `before_new_frame`: `PadSyncBackendFlag`;
   - `frame`: `motion::NewFrame`, pending appearance changes (9.5), `PadFeed`, `ShellInput`
     (`has_gamepad`, `modal_blocking` from the game's modals), `ShellConfig::pad_style` from the
     controller family, `DrawShell`, game modals, autoplay, the capture rule (Play ignored), the
     `WindowRequest`;
   - `needs_frame` (pad changes, scripts, background work, pending autoplay), `pad_connected`,
     `on_opened` and `on_captured` (markers), `on_before_teardown` (9.9 step 2);
   - after `Run`: save on Play, zero writes otherwise, the Start-release wait and pad re-prime, the
     closed marker (9.9); set `always_render` for autoplay and `show_window_buttons` / `custom_titlebar`
     per 2.6.
8. Replace the old launcher entry point with this glue and run section 14 on both platforms and tiers.

### 15.2 Different host (implement the contract)

1. Port the core tier unchanged if the project uses Dear ImGui 1.91.x; otherwise implement the tables of
   sections 2 to 7 in the project's UI toolkit, keeping the pure layout function (2.5) and the theme
   derivation (5.2) as code, not as hand-copied colours.
2. Implement `host::Run` for the renderer (for example SDL3 + Vulkan): window, device, ImGui context and
   backends, the loop of 9.1 with render on demand (6.5), the capture rules of 6.5, capture readback,
   the scale and size rebuild of 9.4, and the teardown of 9.9.
3. Implement `TextureBackend` (9.2) on that renderer and report `IsSoftware()` truthfully; the game picks
   the render tier from it.
4. Feed input through the kit: the game's input layer produces the `PadFeed` mask and `ShellInput`
   (`page_prev`, `page_next`, `start`, `back`, `has_gamepad`, `modal_blocking`); the platform backend's
   own gamepad support stays off.
5. Honour `WindowRequest::drag_rect` and `no_drag_rects` in Dear ImGui display coordinates (the space of
   `ImGuiIO::DisplaySize`), converting to native units for the hit test; honour `minimize` and `quit`.
6. Leave the animation clock to the game: the frame callback calls `motion::NewFrame(delta_s)`; the host
   only reads `motion::AnyActive()` and calls `motion::Reset()` after destroying the context.
7. Keep the project's own first-run and media flows as pages or game modals inside the shell: a first-run
   wizard is a modal drawn after `DrawShell` with `modal_blocking` set; media import is a section on Play
   or the optional Media page.
8. Keep the command-line names of 9.7 and the log markers of 9.8 so shared test tooling works; add
   project-specific switches with the project prefix; run section 14.

### 15.3 Typical per-game differences

| Difference | Where it goes |
|---|---|
| Single disc image | one "Game disc" row on Play: status badge, description with verification facts, Browse and system dialog buttons |
| Multiple discs or files | "Game media" section on Play listing each item with a `Badge`; optional Media page (index 6+) for large sets, order and per-item options |
| No media needed (installed files) | Play shows an install-location row instead of a disc row; `can_play` checks the files |
| Upscalers available | Graphics, "Upscaling" section: select of available ones; plugin availability badges on Play; unavailable options disabled with the reason in the description |
| No upscalers | Graphics keeps render resolution, filtering and aspect options; no plugin row on Play |
| Frame-rate constraints | Display, "Frame pacing": a segmented control limited to the rates the game simulates correctly, with a description stating why |
| Controller-only game | Controls page keeps controller settings; mouse rows absent |
| Key rebinding | Controls, a row with an "Edit bindings" button or per-binding rows; the capture is a game modal with `modal_blocking` set, cancelled in `on_page_changed` and `on_before_teardown` |
| Cheats or trainers | Tools, "Cheats" section, rows advanced by default; optional Cheats page |
| Saves or memory cards | optional Saves page |
| Mods or patches | optional page in group System |
| Updates | Tools, "Updates" section; update chip and banner through callbacks |
| Extra tools (shortcuts, cache, diagnostics) | Tools, "Maintenance" and "Diagnostics" sections |
| Launcher appearance | Tools, "Appearance" section: layout, accent swatches, reduced motion, backdrop (procedural, picture, none) and blur (11.2) |

### 15.4 In-game overlay (Compact density)

The same kit draws an in-game settings overlay inside the game's own Dear ImGui context, as
`src/common/settings_ui.cpp` does. The launcher MUST have shut down first (it clears its theme and font
pointers), because the kit's theme, font, motion and pad state belong to one ImGui context at a time.

1. Fonts: load the kit fonts into the game context's atlas before the GPU backend first builds it (the
   reference does it from the game-window hook, right after the context is created), with
   `FontOptions::display_size = false` at scale 1. If the atlas is already built or in use, keep Dear
   ImGui's default font; the kit accessors then fall back to it.
2. Theme: build it with `Density::Compact` and `RenderTier::Gpu` (the game renderer is a GPU), at the
   overlay's scale, from the same brand and the saved accent and reduced-motion preferences; rebuild only
   when those change. At the start of every overlay frame call `SetTheme`, `ApplyToImGuiStyle` and
   `SetFonts`, since the game may draw other Dear ImGui content with its own style.
3. Motion: configure the clock once from `EffectiveMotion`, call `motion::Reset()` on the first
   configure, run Settled while any capture, autotest, replay or recording is active, and call
   `motion::NewFrame(io.DeltaTime)` every overlay frame.
4. Input: the overlay uses the game's own Dear ImGui input; `PadFeed` and `DrawShell` are not used. Kit
   widgets (`TabStrip`, cards, rows, `Button`, `Toggle`, `HintBar`) work unchanged in Compact density.
5. HUD elements and toasts that sit over gameplay are drawn on `ImGui::GetBackgroundDrawList()` with kit
   panes (`draw::Panel`, `GlassPane`) and fonts, so they never take focus or input. Overlay captures
   (`--capture-ui-bmp`, `XBE_CAPTURE_UI_BMP`) follow the determinism rules of 6.5.

---

## Known limitations and open items

1. Text outside Latin-1 (plus the few embedded punctuation marks) renders as "?"; widening the embedded
   range is a generator change.
2. No touch drag-to-scroll in the content column; Dear ImGui has none built in.
3. The window placement is remembered only when settings are saved (11.2), so moving the window and then
   choosing Exit does not keep it. The Windows 11 snap-layout flyout does not appear over the client-drawn
   maximize button (edge snapping and Win + arrow keys work).
4. On the Software tier, stroke corners on pills (chips, key caps, focus rings) look stepped at scale 1.
5. Gold-family fills give amber procedural backdrops, because the backdrop takes its glow hues from
   `GameBrand::accent`; a second glow colour per brand would fix it.
6. A shell banner cannot disable a single action or carry a tooltip: `InfoBar` supports both, but
   `BannerAction` / `BannerSpec` do not pass them through.
7. Title-bar chips and the search pill do not collapse at narrow widths (2.4).
8. `launcher_cli` clamps `--launcher-tab` to 0..5; a launcher with optional pages raises `kMaxPage`
   (3.6).
9. End-of-page scrolling finds the focused item with a focus-ring colour probe (7.4); an explicit
   accessor in `kit_draw` is a possible future change.
10. A Vulkan-only host file is not shipped; such a project implements `TextureBackend` and `host::Run` to
    the contract of section 9 (15.2).
11. The reference picture backdrop reads PNG and BMP only; JPEG is not supported.
12. The picture browser does not pre-highlight the currently chosen picture.
13. On the Software tier, small circles (the accent swatches) look faceted at scale 1.
