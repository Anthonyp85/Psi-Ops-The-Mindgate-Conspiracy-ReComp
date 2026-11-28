# Launcher kit specification

Status: draft 1, written against launcher kit contract version 0.1 (`UI_KIT_VERSION_STRING` in
`src/ui_kit/kit.h`). The tokens, motion, gamepad bridge, capture and font modules are implemented; the
widgets, search, backdrop, shell and host loops are contract stubs at the time of writing. Where this
document specifies behaviour those modules do not have yet, it states the design intent as the
requirement and lists the gap under "Open items".

Normative words: MUST and MUST NOT are conformance requirements. SHOULD marks the default that needs a
written reason to deviate from. MAY marks an allowed option. Everything else is description.

Units: `dp` (density-independent pixels) at the 1280 x 800 reference size. Pixels = `round(dp * scale)`
(`Theme::dp`). Colours are sRGB hex; `@NN%` is alpha. Times are milliseconds unless marked.

---

## 1. Purpose, scope and principles

### 1.1 What the kit is

A pre-game launcher design and a game-agnostic implementation of it for static-recompilation ports of
console games. The launcher is the window that appears before the game: it selects the game media,
edits graphics, display, audio and control settings, offers tools (updates, caches, diagnostics), and
hands off to the game window when the player presses Play.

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
- Not the in-game overlay, although the same tokens and widgets serve it in `Density::Compact`.

### 1.3 Readers

- **Kit adopter**: a project on the same recompiler SDK and renderers that copies `src/ui_kit/` and
  writes a brand, a page table and the glue. Function names in this document are the exact kit API.
- **Contract implementer**: a project with a different host (for example a Vulkan-only renderer) that
  either ports the core tier and writes its own `host::Run`, or re-implements the design from the
  tables in sections 2 to 7. Every value needed to reproduce the look is stated here.

### 1.4 Design principles

| Principle | Consequence |
|---|---|
| Fast | Page switches are instant. No splash, no intro. Almost nothing animates; what does is 60 to 180 ms. Idle launchers do not render. |
| Calm | One accent, dark neutral surfaces, one blurred backdrop, no decorative motion. Status is quiet until it matters. |
| Gamepad-first | Every content control is reachable with the D-pad; pages switch with the shoulder buttons; Start plays from any page; text entry is never required. 1280 x 800 is the reference size. |
| One accent | A single brand accent derives the entire theme (section 5). Contrast is enforced numerically, not by eye. |
| Nothing depends on the host | Fonts and icons are embedded; the backdrop is generated in code; no system theme, font or image is read. |
| Explicit saving | Nothing is written unless the user changed something. Play saves pending changes. Exit never writes. |
| Deterministic under test | Captures run with a settled animation clock, a deterministic backdrop and no time-dependent drawing, so screenshots are reproducible. |
| Copyright-clean | No game art, no third-party launcher assets, permissively licensed fonts only (section 13). |

---

## 2. Shell anatomy

### 2.1 Frame at the reference size (top tabs, the default layout)

```
x=0                                                                                       x=1280
+-----------------------------------------------------------------------------------------+ y=0
| (o) (Q Search settings      Ctrl+F)      Title - Page      [Check updates] [> Play] _ X |  title bar 36
+-----------------------------------------------------------------------------------------+ y=36
|                                                                                         |  12
|          ( [ Play ] Graphics   Display   Audio   Controls   Tools )                      |  tab strip 40
|                                                                                         |  6
+-----------------------------------------------------------------------------------------+ y=94
|                  x=180 +--------------------- 920 ----------------------+ x=1100         |  10 top pad
|                        | banner (optional, InfoBar)                     |                |
|                        | +--------------------------------------------+ |                |
|                        | | summary card: 5 stat columns               | |  (page 0 only) |
|                        | | [> Play <game>]   hint text                | |                |
|                        | +--------------------------------------------+ |                |
|                        | Section label                                  |                |
|                        | +--------------------------------------------+ |                |
|                        | | row: label / description        [control] | |               ||  scrollbar
|                        | |--------------------------------------------| |               ||  at window
|                        | | row ...                                    | |               ||  edge
|                        | | > Advanced (n)                             | |                |
|                        | +--------------------------------------------+ |                |
|                        +------------------------------------------------+                |  24 bottom pad
+-----------------------------------------------------------------------------------------+ y=770
| * Ready. Disc verified.  [Save settings]        [LB RB] Page  [A] Select  ...   v1.2.3   |  status bar 30
+-----------------------------------------------------------------------------------------+ y=800
```

### 2.2 Frame, sidebar layout

```
+--------------------------------------------------------------------------+ y=0
| title bar (as 2.1)                                                       |  36
+------------------+-------------------------------------------------------+ y=36
| GAME             |      +---------------- 880 ----------------+          |
| |> Play          |      | summary card / sections / cards      |          |
| PICTURE          |      |                                      |          |
|    Graphics ...  |      +--------------------------------------+          |
+------------------+-------------------------------------------------------+ y=770
| status bar (as 2.1)                                                      |  30
+--------------------------------------------------------------------------+ y=800
   rail 224
```

### 2.3 Regions

| Region | Size (dp) | Contents | Behaviour |
|---|---|---|---|
| Title bar | full width x 36 (`Theme::titlebar_height`); 1 dp divider below | left: app glyph 16 (accent), 12 left padding, search pill 240 x 24; centre (absolute, ignores side content): brand title semibold, em dash in `text_tertiary`, page title in `text_secondary`; right: title chips (update), compact Play chip, minimize and close buttons 34 x 28, 6 right padding; 12 gap between groups | Drag region on desktop with a custom frame (2.6). Centre text never takes pointer input. |
| Tab strip | full width x 58: 12 top padding, 40 track (`Theme::tabstrip_height`), 6 bottom padding | centred pill track holding one segment per page | Present only in `NavLayout::TopTabs`. Not part of D-pad order. |
| Nav rail | 224 wide (`Theme::rail_width`), full height between title bar and status bar; 1 dp divider on its right | group captions and page items | Present only in `NavLayout::Sidebar`. Collapses to 64 (`Theme::rail_collapsed_width`) icon-only when narrow. Not part of D-pad order. |
| Content | remaining area; scrolls vertically | one column, centred, max 920 (`Theme::content_max_width`) in tabs layout, 880 in sidebar layout; 10 top and 24 bottom padding; 6 gap between stacked blocks | Only this region scrolls. Scrollbar sits at the right edge of the region, not the column. Banners render at the top of the column. |
| Status bar | full width x 30 (`Theme::footer_height`); 1 dp divider above; 12 side padding; 14 gap | status dot 7 + status text; Save chip when dirty; flexible space; input hints; version label | Always visible. Save chip is pointer-only (gamepad saves through Play). |

Vertical budget at 800 dp, tabs layout: 36 + 58 + 676 content + 30. Sidebar layout: 36 + 734 + 30.

Rationale: the reference design uses a 32 px title bar, a 40 px pill track, an 878 px content column and
a 22 px status bar in a 1040 x 780 window. The kit keeps the track and grows the bars slightly for a
1280 x 800 handheld screen read at arm's length.

### 2.4 Scaling

| Rule | Value |
|---|---|
| Layout unit | dp; `Theme::dp(v) = round(v * scale)`; spacing scale `Theme::space(n) = dp(4n)` |
| Reference client size | 1280 x 800 dp (`host::Config::width_dp`, `height_dp`) |
| Windows scale | monitor DPI / 96. The current launcher clamps it to 1.0..2.0. Client size = 1280 x 800 dp x scale, then clamped to the monitor work area. |
| Windows DPI change | Per-monitor-v2: adopt the suggested window rect immediately, rebuild fonts, style and backdrop on the next loop iteration, never mid-frame (9.4). |
| Linux scale | 1.0 (SDL_Renderer path). High-DPI Linux desktops render at 1:1; see 10. |
| Forced scale | `--launcher-scale 0.75..3.0` sets `host::Config::forced_scale`; out-of-range values mean automatic. |
| Minimum supported client size | 1024 x 640 dp (design intent, see Open items). Below it the launcher MUST stay usable by scrolling, not by clipping controls. |

When the work area is smaller than the scaled reference size, the window is clamped and the content
region gets shorter; the scale is kept so text size does not drop below the design sizes. A host MAY
lower the scale toward 1.0 when the clamped width falls below the minimum width in dp; it MUST NOT go
below 1.0 unless `--launcher-scale` asks for it.

Narrow-width collapse order (each step applies only when the previous one is not enough):

1. Centred title shows `GameBrand::short_title` instead of `GameBrand::title`.
2. Title chips show icon only (label in a tooltip).
3. Search pill collapses to a 24 x 24 icon button that opens the same search popup.
4. Tab strip segments show the page icon only (title in a tooltip); sidebar rail collapses to
   `rail_collapsed_width`.
5. Status bar drops hints from the left; the Play hint and the version label are dropped last.

The content column is `min(column max, region width - 2 x 16)` wide at all sizes.

### 2.5 Layout as a pure function

`ComputeShellLayout(ImVec2 display_size_px, const Theme&, const ShellConfig&)` returns `ShellLayout`
(`titlebar`, `nav`, `content`, `footer` rects in pixels, `rail_collapsed`). A zero-area rect means the
region is absent (for example `nav` height in a layout without a tab strip). `DrawShell` and the
backdrop bake both use it, so baked panes and live widgets line up to the pixel. A non-kit host MUST
keep this property: one layout function, two consumers.

### 2.6 Window frame

| Context | Frame | Title bar content | Window buttons |
|---|---|---|---|
| Windows desktop (default) | borderless window, title bar drawn in the client area (`host::Config::custom_frame = true`, `ShellConfig::custom_titlebar = true`) | full | minimize and close (`ShellConfig::show_window_buttons = true`) |
| Windows, `XBE_LAUNCHER_NATIVE_FRAME` set | native caption | title bar still drawn (search, chips, Play chip) but no drag region | none in the client area |
| Linux desktop | SDL window with system decorations | full | none (the system frame provides them) |
| Steam Deck, Gamescope, or a desktop exactly 1280 x 800 | borderless (`host::Config::borderless`) | full | none: closing is done through the system (Steam menu); minimize is meaningless |

Custom-frame rules (Windows):

- The drag region is `ShellResult::drag_rect` (the title bar) minus `ShellResult::no_drag_rects` (search
  pill, chips, Play chip, window buttons). The host converts these to `WM_NCHITTEST` answers
  (`HTCAPTION` inside the drag region, `HTCLIENT` elsewhere).
- The window is not resizable by default (`host::Config::resizable = false`); double-clicking the drag
  region does nothing.
- Alt+F4 and the taskbar close behave as Exit (`closed_by_os`): no write.
- Minimize comes back through `WindowRequest::minimize`; the host calls the platform minimize.
- The window keeps the OS drop shadow and rounded corners where the platform provides them.
- The taskbar icon comes from the executable's icon resource (`host::Config::icon_resource_id`).

---

## 3. Navigation model and page taxonomy

### 3.1 Page registry

A launcher is an ordered array of `PageDesc` (in `src/ui_kit/kit_shell.h`) passed to `DrawShell`. Both
navigation layouts are generated from the same array.

| Field | Meaning | Rules |
|---|---|---|
| `id` | stable key (`"play"`, `"graphics"`, ...) | lowercase ASCII; never changes once shipped |
| `title` | tab and rail label, title bar page name | one or two words, sentence case |
| `group` | navigation group caption | consecutive pages with an equal string share one caption (rail only) |
| `icon` | `Icon` value | used in the rail, in collapsed tabs and in quick-find |
| `description` | one line under the page title | used by `PageHeader` and quick-find; MAY be empty |
| `draw` | `std::function<void(PageContext&)>` | draws the page body; `PageContext::appearing` is true on the first frame after a switch |
| `settings`, `settings_count` | the page's `SettingMeta` table | registered into the search index; MAY be null |
| `attention` | optional `std::function<bool()>` | true shows an accent dot on the nav item (disc missing, update ready) |

`SettingMeta` (in `src/ui_kit/kit_widgets.h`): `id` (unique across the app, dotted, for example
`display.present_mode`), `label`, `description` (one line, may be null), `keywords` (space separated,
may be null), `advanced` (true: the row lives in the page's Advanced section). The same table drives
the rows, the search box and the quick-find list, so a setting cannot be visible but unsearchable.

### 3.2 Canonical pages

| Index | id | Title | Group | Icon | Belongs here |
|---|---|---|---|---|---|
| 0 | `play` | Play | Game | `Icon::Play` | summary card with the large Play button; game media (disc image row with status, Browse and system dialog buttons); quick hardware preset; launcher behaviour (skip launcher next time); plugin availability chips |
| 1 | `graphics` | Graphics | Picture | `Icon::Sparkle` | upscaler, quality, sharpness, render-resolution and aspect options; texture options; shader and pipeline cache status |
| 2 | `display` | Display | Picture | `Icon::Monitor` | display mode, target display, resolution; frame-rate cap and present mode; interface aspect options |
| 3 | `audio` | Audio | Sound and input | `Icon::Speaker` | output layout, master volume, mute, mute on focus loss; game mix sliders |
| 4 | `controls` | Controls | Sound and input | `Icon::Gamepad` | input mode, mouse sensitivity and aim options; controller rumble; key and button bindings (editor opens as a game modal) |
| 5 | `tools` | Tools | System | `Icon::Wrench` | updates (version, check now, check on startup); maintenance (shortcuts, cache clear); cheats and trainers; diagnostics; launcher appearance (layout, accent, backdrop, reduced motion) |

Group captions are drawn uppercase in the rail: `GAME`, `PICTURE`, `SOUND & INPUT`, `SYSTEM`. They come
from `PageDesc::group`; `GameBrand::group_labels[4]` MAY rename the four groups (see Open items for the
precedence question).

Placement rules:

- Settings that change what the game does at boot go on the page whose title names the subsystem, not
  on Play. Play only repeats the few facts a player checks before starting (summary stats).
- The appearance settings of the launcher itself live on Tools, in a "Launcher" section, so the four
  content pages stay about the game.
- A setting appears on exactly one page. Cross-page shortcuts use search, not duplicate rows.

### 3.3 Required and optional pages

| Page | Status | Notes |
|---|---|---|
| Play, Graphics, Display, Audio, Controls, Tools | required, in this order, at indices 0..5 | a game with nothing for one of them still shows the page with an explanatory row; indices are relied on by tests and documentation |
| Media (multi-disc or multi-file management) | optional | for up to 4 discs, a "Game media" section on Play listing each disc with its status is preferred; a separate page is for larger sets, per-disc options or swap order |
| Saves (memory cards, save import and export, slots) | optional | group Game |
| Mods / patches | optional | group System |
| Cheats | optional as its own page | default home is a section on Tools |

Optional pages MUST be appended after Tools (index 6 and up) so the canonical indices stay stable.
They SHOULD use group System, or a new trailing group; a Game-group page appended after Tools starts a
second Game caption in the rail, which is acceptable but SHOULD be avoided by moving the content into a
Play section instead.

### 3.4 Tab strip versus sidebar

| Aspect | Tab strip (`NavLayout::TopTabs`, default) | Sidebar (`NavLayout::Sidebar`) |
|---|---|---|
| When | default for every launcher | user preference; recommended when more than 7 pages exist |
| Groups | not shown | captions above each run |
| Icons | only when collapsed | always |
| Content column | 920 | 880 |
| Preference | `[launcher] layout = "tabs"` (omitted while default) | `[launcher] layout = "sidebar"` |
| One-run override | `--launcher-layout tabs` | `--launcher-layout sidebar` |

The layout is a presentation of the same registry: switching layouts keeps the active page, the scroll
position MAY reset.

### 3.5 Page switching

- Pointer: click a tab segment or rail item.
- Gamepad: L1 (`kPadL1`) previous page, R1 (`kPadR1`) next page; wraps at both ends (index arithmetic
  modulo page count).
- Keyboard: Ctrl+Page Up / Ctrl+Page Down (design intent; see 7.3).
- Programmatic: set `ShellState::requested`; `DrawShell` consumes it on the next frame. The command
  line, search and quick-find use this.
- Suspended while a game modal is open (`ShellInput::modal_blocking`: file browser, key-rebind capture).
- On every switch `ShellCallbacks::on_page_changed(from, to)` fires; the game cancels page-scoped state
  there (for example a pending key-rebind capture).
- Switches are instant: the new page draws completely on the next frame. The optional content fade
  (6) is off by default.

### 3.6 Stable index and `--launcher-tab`

`--launcher-tab N` (and `--launcher-tab=N`) opens page N, where N is the 0-based position in the page
array. `src/common/launcher_cli.h` (`Options::initial_page`) clamps N to 0..5, matching the six
canonical pages. A launcher with optional pages needs that clamp raised to `page_count - 1` (see Open
items). The index is never persisted.

---

## 4. Component library

Conventions for every component:

- Sizes are dp and come from the active `Theme` (`ui_kit::T()`); widget functions take pixel arguments
  only where the parameter name ends in `_px`.
- Every interactive component is an `ImGui::InvisibleButton` (or an ImGui item) plus draw-list
  rendering, is reachable by D-pad or arrow keys unless stated, and draws the kit focus ring
  (`draw::FocusRing`) when focused with navigation visible.
- Hover, focus and selection transitions use `motion::Tween*` with ids derived from the widget id.
- In `Density::Compact`, rows drop descriptions and use the compact metrics (5.7).
- Labels are plain UTF-8. Icons are `Icon` values; callers never embed icon code points in labels.
- Disabled state: `ImGuiStyle::DisabledAlpha` 0.5 applied to the whole widget, text in
  `text_disabled`, no hover, no focus.

State vocabulary used below: rest, hover (pointer over), focused (navigation focus, ring visible),
pressed (pointer or A held), selected (on / current value), disabled.

Values marked (mock) come from the approved interactive mock; values marked (assumed) are this
document's choice where neither the mock nor the kit defaults pin one down.

### 4.1 Tab strip

Kit: `int TabStrip(const char* id, const NavItem* items, int count, int selected)`; returns the
clicked index or -1. `NavItem` carries `label`, `icon`, `group`, `attention`.

| Part | Value |
|---|---|
| Track | height 40 (`tabstrip_height`), radius 20 (pill), padding 4, fill black @30% over the backdrop, 1 dp `border` |
| Segment | equal widths; width = max(96, widest label + 32) (assumed; the mock's six tabs are 105 each in a 640 track); height 30; radius 15 |
| Selected pill | 30 tall, radius 15, vertical gradient `neutral[6]` to `neutral[5]` (mock: #6B7377 to #4D5559), 1 dp inner top highlight white @10%; on the Software tier a flat `Mix(neutral[6], neutral[5], 0.5)` |
| Label | body face; selected: semibold, `text_primary`; unselected: regular, `text_secondary` |
| Attention dot | 6 diameter, accent, 4 right of the label's top-right corner |

States: rest, label `text_secondary`; hover, label tweens to `text_primary` over `dur_fast` (60 ms),
no fill; pressed, the pill does not move until release; selected, the pill slides from the old to the
new segment over `dur_normal` (120 ms), `Ease::OutCubic`; focused and disabled do not apply (segments
are not in D-pad order). Behaviour: pointer click selects; L1 / R1 page (3.5). Do: keep labels to one or two words. Do not: put
more than 8 segments in the strip (switch to the sidebar), add per-tab close buttons, or animate the
content with the pill. Note: the comment on `TabStrip` in `src/ui_kit/kit_widgets.h` still says
"sliding underline"; the approved design is the sliding pill.

### 4.2 Nav rail

Kit: `int NavRail(const char* id, const NavItem* items, int count, int selected, float width_px)`;
`width_px < Theme::rail_width` collapses to icon-only.

| Part | Value |
|---|---|
| Pane | 224 wide, padding 14 vertical / 10 horizontal, `glass` fill, 1 dp `divider` on the right edge |
| Group caption | 11 (mock; rendered with the caption face, 12), semibold intent, uppercase, `text_tertiary`; padding 12 top, 10 sides, 6 bottom; letter spacing 0.08 em MAY be omitted |
| Item | height 36, radius 8, padding 0 10, gap 10 between icon and label, icon 16, label body face; 2 dp gap between items |
| Selected item | `accent_subtle` fill, 3 dp accent bar inset on the left edge, label semibold `text_primary` |
| Collapsed | 64 wide, icon centred, captions replaced by 8 dp gaps, label in a tooltip |

States: rest (`text_secondary`, no fill), hover (`glass_subtle` wash over 60 ms), selected (as above;
the fill and bar slide vertically over 120 ms), not in D-pad order, attention dot as in 4.1.

Do: keep group captions to the four canonical groups plus at most one extra. Do not: nest items or
put actions (buttons) in the rail.

### 4.3 Section label

Kit: `void SectionHeader(const char* title, const char* subtitle = nullptr)`; page title line:
`void PageHeader(const char* title, const char* description, Icon icon = Icon::None)`.

| Part | Value |
|---|---|
| Section label | 13 semibold intent (mock), `text_secondary`, inset 4 from the card edge, 8 above its card, 8 extra above the label when it follows a card |
| Subtitle | caption face, `text_tertiary`, same line after a 8 gap, or below when it does not fit |
| Page header | optional; the title bar already names the page, so pages SHOULD NOT draw a second large title. `PageHeader` is for pages without a summary card that need a description line. |

Not interactive. Do: one label per card. Do not: use the label as a button or put status in it.

### 4.4 Card

Kit: `bool BeginCard(const char* id, const char* title = nullptr, Icon icon = Icon::None, float height_px = 0.0f)`
and `void EndCard()`. Call `EndCard` only when `BeginCard` returned true.

| Part | Value |
|---|---|
| Shape | radius 14 (`radius_lg`; Software tier 8), full column width |
| Fill | `glass` (`draw::GlassPane`, `Glass::Normal`), 1 dp `border`, 1 dp top highlight `neutral[9]` @10% (GPU tier only) |
| Content | rows only (4.6); clips its children; no inner padding of its own (rows carry padding) |
| Height | from content; `height_px > 0` fixes it and scrolls inside (avoid) |

Not interactive. Do: group 1 to 6 related rows per card. Do not: nest cards, put a card inside a row,
or give a card a hover state. When `title` is given, it renders as the section label above the card
(same as `SectionHeader`), not as a header inside it.

### 4.5 Summary card (Play page)

Composed by the game's Play page from kit parts; the kit has no dedicated function (see Open items).

| Part | Value |
|---|---|
| Shape | as a card, one step lighter: `glass` plus a `glass_subtle` wash (mock: white @10% versus @6.5% for cards); radius 14; padding 18 vertical, 20 horizontal; 8 below it |
| Stats row | 5 equal columns, gap 16; each: caption (12, `text_tertiary`) over value (15 semibold, `text_primary`, single line, ellipsis via `draw::TextEllipsis`); 4 between caption and value |
| Action row | 16 below the stats: the large Play button (`ButtonKind::Cta`, 4.9), then a hint line (13 intent, `text_secondary`) 16 to its right |
| Hint text | "Press Start on a controller to play from any page." when clean; "Unsaved changes are saved when you press Play." when dirty; the `play_blocked_reason()` text when Play is blocked |

Canonical stats (adapt labels per game): Media status, Upscaler, Output resolution, Frame rate, Present
mode. Do: show only values the player can change elsewhere. Do not: put controls in the stats row or
show more than 5 columns.

### 4.6 Setting row

Kit: `void BeginSettingRow(const SettingMeta& meta)` / `void EndSettingRow()` (one control between
them; `ImGui::SetNextItemWidth` is already applied), and the one-call rows `ToggleRow`, `ComboRow`,
`SegmentedRow`, `SliderIntRow`, `SliderFloatRow` (each returns true when the value changed this frame).

| Part | Value |
|---|---|
| Padding | 8 vertical, 16 horizontal |
| Main line | min height 32, so the minimum row is 48 (`row_min_height`); 16 gap between text and control |
| Label | body face (mock 14.5), `text_primary`, single line |
| Description | caption face (12), `text_tertiary`, 2 below the label, single line in Comfortable density, hidden in Compact |
| Leading status icon | optional 20 icon before the label (for example verified media in `good.fg`) |
| Control column | right-aligned; widths: toggle 40, select 260, slider 340, value text natural, button group natural |
| Wide controls | a segmented control goes on a second line spanning the full row width, 8 below the main line |
| Divider | 1 dp `divider` between rows, none above the first row of a card |

States: hover shows on the control, not as a row wash; focus draws the ring on the control, never on
the whole row; disabled dims the whole row and the description says why ("Needs the plugin"). Search
hit: `ConsumeSettingFocus` returns true once; the row scrolls into view, its control takes focus and the
row background pulses `accent_subtle` (`motion::Pulse`, about 500 ms, assumed).

Do: one control per row; describe consequences, not the control ("Removes the stretch of the original
pixel aspect"). Do not: put two independent controls in one row, wrap descriptions over two lines, or
use the description for status that changes at runtime (use a value text or a chip).

### 4.7 Toggle

Kit: `bool Toggle(const char* id, bool* value)`; row form `ToggleRow`.

| Part | Value (mock) |
|---|---|
| Track | 40 x 22, radius 11; off: `neutral[5]` (mock #454B4F); on: `accent` |
| Knob | 14 diameter, near-white (`text_primary`), inset 4; travel 18 |

States: hover lightens the track one step (off `neutral[6]`, on `accent_hover`) over 60 ms; pressed (on)
uses `accent_pressed`; selected puts the knob at the right on the accent track, knob x and track colour
tweening over 120 ms; focused draws the ring around the track; disabled uses disabled alpha.

Input: click or A toggles; Space / Enter toggles with the keyboard. The knob position carries the state
without colour. Do not: use a toggle for a choice between two named modes (use a segmented control) or
for an action (use a button).

### 4.8 Segmented control

Kit: `bool Segmented(const char* id, int* current, const char* const* labels, int count)`; row form
`SegmentedRow`.

| Part | Value |
|---|---|
| Track | full row width (second line of the row), height 34, padding 3, radius 8 (`radius_md`; mock 9), fill black @30% |
| Segment | equal widths, gap 2, radius 6 (`radius_sm`; mock 7), label 13.5 intent (body face) |
| Selected | same gradient pill as the tab strip, label semibold `text_primary`; pill slides over 120 ms |
| Unselected | transparent, `text_secondary` regular; hover: `glass_subtle` wash over 60 ms |

Input: each segment is one navigation item: Left / Right move focus between segments, A selects; click
selects. Use for 2 to 5 short options that are worth seeing at once (presets, display mode, frame rate,
output layout). Do not: use more than 5 segments or labels over about 14 characters (use a select).

### 4.9 Buttons

Kit: `bool Button(const char* label, ButtonKind kind = ButtonKind::Secondary, ImVec2 size_px = ImVec2(0, 0), Icon icon = Icon::None)`
and `bool IconButton(const char* id, Icon icon, const char* tooltip = nullptr)`.

| Kind | Fill | Border | Text | Hover / pressed | Use |
|---|---|---|---|---|---|
| `Secondary` (default) | `raised` | 1 dp `border` | `text_primary` | `raised_hover` / `raised_active` | row actions (Browse, Rebuild, Check now) |
| `Primary` | `accent` | none | `text_on_accent` | `accent_hover` / `accent_pressed` | the one confirming action of a modal |
| `Subtle` | transparent | none | `text_secondary` | `glass_subtle` / `raised` | tertiary actions, window buttons |
| `Danger` | `bad.bg` | `bad.border` | `bad.fg` | stronger `bad.bg` | destructive actions (clear cache, reset bindings) |
| `Cta` | `accent` | none | `text_on_accent`, semibold | `accent_hover` / `accent_pressed`; GPU tier adds a soft accent glow (`draw::Glow`, accent @45%) | the Play button on the summary card only |

| Metric | Standard | Cta |
|---|---|---|
| Height | 32 (`control_height`) | 44 |
| Radius | 6 (`radius_sm`) | 8 |
| Horizontal padding | 14 | 22 |
| Icon | 16, 6 gap | 16, 10 gap |
| Label | body face (mock 14) | body face semibold (mock 15 bold; the kit has no bold face) |

`IconButton`: square or 34 x 28 (window buttons), radius 6, `Subtle` colours, icon 14; the close button
hover uses `bad.bg` (assumed). Tooltip appears after the ImGui hover delay.

States: focused draws the ring at radius + offset; disabled when the action is impossible, with the
reason in the row description or status bar. Press feedback MAY use a `motion::Pulse` over 60 ms.

Do: verb labels ("Browse", "Check now"). Do not: show more than one `Primary` or `Cta` per view, or use
`Danger` without a confirmation step for irreversible actions.

### 4.10 Slider with value box

Kit: `bool SliderInt(...)`, `bool SliderFloat(...)`; row forms `SliderIntRow`, `SliderFloatRow`.

| Part | Value (mock) |
|---|---|
| Column | 340 wide: track (flex) + 14 gap + value box 64 |
| Track | 2 high, radius 1, `neutral[5]`; filled part `accent` |
| Knob | 16 diameter, `accent` |
| Value box | 64 x 26, radius 6, `raised`, 1 dp `border`, text 13 semibold intent, right-aligned, tabular figures |

States: hover enlarges nothing, the knob lightens to `accent_hover` over 60 ms; pressed and dragging:
`accent_pressed`; focused: ring around the whole column. Input: drag or click on the track; when
focused, Left / Right step the value by one unit and L1 / R1 are not used for paging while the slider is
active (see 7.2); keyboard arrows step; Ctrl+click or A then text entry is not required anywhere.

Do: show units in the value box ("100%", "1.00"). Do not: use a slider for fewer than 5 discrete values
(use a segmented control).

### 4.11 Select (combo)

Kit: `bool Combo(const char* id, int* current, const char* const* items, int count)`,
`bool BeginCombo(const char* id, const char* preview)` / `void EndCombo()` (pair `EndCombo` with a true
return); row form `ComboRow`.

| Part | Value |
|---|---|
| Field | 260 x 32 (mock; the reference design uses 240), radius 6, `raised`, 1 dp `border`, value text body face with ellipsis, chevron-down 14 in `text_secondary` at the right, padding 12 left 10 right |
| Popup | `glass_strong`, radius 8 (`radius_md`), 1 dp `border_strong`, soft shadow, same width as the field or wider for long items |
| Item | 32 tall (assumed; reference 25), padding 12, current item `accent_subtle` fill + check icon |

States: hover `raised_hover`; open: border `border_strong`, chevron flips to up; popup fades in over
120 ms, closes instantly. Input: A or click opens; Up / Down move; A selects and closes; B closes
without change.

Do: use for 5 or more options, or options with long names. Do not: put actions in the list.

### 4.12 Choice card

Kit: `bool ChoiceCard(const char* id, const char* title, const char* subtitle, Icon icon, bool selected, ImVec2 size_px)`.

Large selectable tile for few, important, visual choices (layout choice, first-run hardware preset).

| Part | Value (assumed) |
|---|---|
| Shape | caller size, min 160 x 88; radius 14 (`radius_lg`) |
| Content | icon 22 top-left, title body semibold, subtitle caption `text_tertiary` |
| Rest | `glass_subtle` fill, 1 dp `border` |
| Hover | `raised_hover` wash over 60 ms |
| Selected | `accent_subtle` fill, 1 dp accent border, check icon top-right |

Input: one navigation item per card; A or click selects. Do not: use for settings that fit a segmented
control.

### 4.13 Chip and badge

Kit: `void Chip(const char* text, Icon icon = Icon::None)` (quiet outlined pill for facts) and
`void Badge(const char* text, Severity severity = Severity::Neutral)` (filled status pill).

| Part | Chip | Badge |
|---|---|---|
| Height | 24 | 24 |
| Radius | pill | pill |
| Padding | 10 | 10 |
| Lead | optional icon 13 | 6 dp status dot in the tone's foreground |
| Fill | none | the severity `Tone::bg` (`good` for Success, `warn` for Warning, `bad` for Error, `info` for Info, `neutral_tone` for Neutral) |
| Border | 1 dp `border` | `Tone::border` |
| Text | caption face, `text_secondary` | caption face, `Tone::fg` |

Not interactive. The plugin availability row on Play uses one pill per plugin: a `Success` badge
reading "<name> ready" when available, a quiet chip reading "<name> not installed" when missing (mock:
ready pills use the good tone at 14% fill and 45% border). Do: say the state in the text, not only in
colour.

### 4.14 Status text

Kit: `void StatusText(Severity severity, const char* text)`.

Single line: severity icon (`Icon::Info`, `Icon::Warning`, `Icon::Error`, `Icon::Success`; none for
Neutral) at the text size, 6 gap, text in the tone's `fg`. Used inside rows and modals. Do not: use
colour alone, or more than one status line per row.

### 4.15 Progress

Kit: `void Progress(float fraction, const char* overlay = nullptr, float width_px = 0.0f)`;
`fraction < 0` draws an indeterminate bar.

| Part | Value (assumed) |
|---|---|
| Track | height 6, radius 3, `neutral[3]` |
| Fill | `accent`, radius 3 |
| Indeterminate | a 30% segment moving left to right, 1.2 s per pass, via `motion::Time()`; requests frames while visible (`motion::RequestFrames`) |
| Overlay text | caption face, right of the bar or centred above it |

Determinate progress jumps to the new fraction (no tween). In `Clock::Settled` the indeterminate bar
MUST draw a fixed frame (see 6.5).

### 4.16 Info bar (banner)

Kit: `int InfoBar(const char* id, Severity severity, const char* title, const char* message, const InfoBarAction* actions, int action_count, bool* dismissed = nullptr)`;
the shell builds banners from `BannerSpec` (`ShellCallbacks::collect_banners`).

| Part | Value |
|---|---|
| Shape | full column width, radius 8 (`radius_md`), padding 12 vertical 16 horizontal |
| Fill and border | severity `Tone::bg` over `glass`, 1 dp `Tone::border` |
| Content | severity icon 16, title body semibold, message caption `text_secondary`, up to 3 actions right-aligned (`Secondary`, the first marked primary as `Primary`), optional close `IconButton` |
| Progress | `BannerSpec::progress >= 0` determinate, `-1` indeterminate, `-2` none; 6 high bar along the bottom inside the padding |
| Placement | top of the content column, above the summary card, 6 apart; at most 2 banners visible |

Motion: enters and leaves over `dur_slow` (180 ms): height and opacity, `Ease::OutCubic`. Actions are
in D-pad order. Typical banners: update available, update ready to install, media missing or invalid.
Do not: use banners for confirmations of user actions (use the status bar).

### 4.17 Advanced section

Kit: `bool BeginAdvanced(const char* id, const char* label = "Advanced")` / `void EndAdvanced()`.

| Part | Value |
|---|---|
| Header row | last row of a card, height 38, padding 0 16, chevron-right 13 (rotates to down when open), label "Advanced (n)" (n = number of hidden rows), 13.5 intent, `text_secondary`, 1 dp `divider` above |
| Body | the hidden rows, same row anatomy |

Closed by default; state is never persisted; opens automatically when a search hit targets a row inside
(`IsSettingFocusPending`). Expand and collapse are instant (one frame). The header is one navigation
item; A toggles. Rows with `SettingMeta::advanced = true` go here.

### 4.18 Search box and results

Kit: `bool SearchBox(const char* id, char* buffer, size_t capacity, const char* hint)`; index
`SettingIndex` (`Clear`, `AddPage`, `Query`); focus hand-off `RequestSettingFocus`,
`IsSettingFocusPending`, `ConsumeSettingFocus`, `SearchNewFrame` (all in `src/ui_kit/kit_search.h`).

| Part | Value (mock) |
|---|---|
| Pill | 240 x 24 in the title bar, radius 12, fill black @30%, 1 dp `border`, magnifier 13, placeholder "Search settings" caption `text_tertiary`, right-aligned shortcut hint "Ctrl+F" (11 intent, caption face) |
| Results popup | anchored under the pill, 420 wide (assumed), `glass_strong`, radius 8, up to 8 results; each result 44 tall: label body, page title and description caption `text_tertiary` |

Matching (`SettingIndex::Query`): case-insensitive; every whitespace-separated term must match label,
description or keywords; order: label prefix matches, then label substring, then the rest; ties keep
registration order; an empty query returns all entries in registration order.

Jump: choosing a result sets `ShellState::requested` to the entry's page, then calls
`RequestSettingFocus(meta->id)`; the row consumes it (4.6). The request expires after a few frames if
no row claims it.

Input: click or Ctrl+F focuses the pill; typing filters; Up / Down move in the results; Enter jumps;
Esc clears and leaves the field. The search text is never persisted.

### 4.19 Quick-find list (gamepad)

Opened by Back (`kPadBack`, `ShellInput::back`); state in `ShellState::palette_open` and
`ShellState::palette_cursor`.

| Part | Value (assumed) |
|---|---|
| Panel | centred modal, 560 wide, up to 70% of the client height, `glass_strong`, radius 14, `overlay_scrim` behind |
| List | every setting from the index, grouped under page titles (caption, `text_tertiary`), 40-tall items: label body, description caption |
| Footer | hint row: A Go, B Close, LB RB Previous / next page group |

Input: Up / Down move the cursor; L1 / R1 jump to the previous / next page group; A jumps (same as a
search result); B or Back closes. Opens with a 120 ms fade, closes instantly. This is the gamepad
replacement for typing: a device without a keyboard never needs the search field.

### 4.20 Hint bar and key caps

Kit: `void HintBar(const Hint* hints, int count, PadStyle style)` and `void KeyCap(const char* text)`;
`Hint` carries a semantic `button` name ("A", "B", "X", "Y", "LB", "RB", "Start", "Back", or a key name)
and a `label`.

| Part | Value (mock) |
|---|---|
| Key cap | height 18, min width 20, padding 0 5, radius 9, `raised` fill, 1 dp `border`, text 10.5 semibold intent (caption face), `text_primary` |
| Hint | key cap, 6 gap, label caption `text_secondary`; 14 between hints |
| Canonical hints | LB RB "Page", A "Select", Back "Find setting", Start "Play" |

Glyphs are drawn as vector pills and shapes; no image assets (7.5). The hint set follows the last used
input device: gamepad glyphs while a pad is the last input, key names otherwise ("Ctrl+F Find",
"Enter Select", "Ctrl+PgUp/PgDn Page").

### 4.21 Title-bar chips

Kit: `TitleChip` (label, icon, severity, busy, enabled, on_click) collected through
`ShellCallbacks::collect_title_chips`; the compact Play chip is controlled by
`ShellConfig::titlebar_play_chip`.

| Part | Update chip (mock) | Play chip (mock) |
|---|---|---|
| Size | height 24, padding 0 10, radius 6 | height 24, padding 0 12, radius 6 |
| Fill / border | `raised`, 1 dp `border`; severity tints the border and icon with the tone's `border` / `fg` | `accent_subtle`, 1 dp `accent` border |
| Content | icon 13 (`Icon::Refresh`; a `draw::Spinner` while `busy`), caption face label `text_secondary` | play icon 12, "Play" caption semibold `text_primary` |
| Disabled | when `enabled` is false | when `can_play()` is false, unless `ShellConfig::allow_play_when_blocked` |

Title-bar chips are pointer-only (not in D-pad order); every chip action MUST also be reachable from a
page (for example "Check now" on Tools) so gamepad users lose nothing.

### 4.22 Status bar items

| Item | Value (mock) |
|---|---|
| Status dot | 7 diameter: `good.fg` when ready, `warn.fg` when dirty or blocked, `bad.fg` on error |
| Status text | caption face, `text_secondary`; from `ShellCallbacks::status_line(text, severity)` |
| Save chip | height 22, padding 0 10, radius 6, `accent_subtle`, 1 dp `accent` border, caption semibold "Save settings" (`ShellConfig::save_label`); visible only while `is_dirty()`; click calls `on_save` |
| Version | caption face, `text_tertiary`, tabular figures, `GameBrand::version_label` |

Canonical status texts: "Ready." plus a one-phrase media state ("Ready. Disc verified."), "Unsaved
changes", "Settings saved", "Starting <game>...". The status bar never shows clock times (6.5).

---

## 5. Tokens

All values are produced by `Theme BuildTheme(const GameBrand& brand, float scale, RenderTier tier, Density density, bool reduced_motion)`
in `src/ui_kit/kit_tokens.cpp`, a pure function. `ApplyToImGuiStyle(const Theme&, ImGuiStyle&)` maps
the theme onto Dear ImGui (already scaled; `ScaleAllSizes` must not be applied on top). `SetTheme` /
`T()` select the active theme per ImGui context.

### 5.1 GameBrand inputs

| Field | Type | Default | Meaning |
|---|---|---|---|
| `title` | `const char*` | "" | full title, title bar and Play page |
| `short_title` | `const char*` | "" | compact title for narrow layouts |
| `version_label` | `const char*` | "" | status bar version ("v1.2.3") |
| `cta_label` | `const char*` | "PLAY" | label of the summary card's Play button |
| `accent` | `ImU32` | #40D8F5 | the one brand colour; used opaque |
| `tint_strength` | `float` 0..1 | 0.35 | how far the accent hue tints neutrals and glass |
| `motif` | `BackdropMotif` | `Waves` | procedural backdrop family: `Waves`, `Rings`, `Grid`, `Nebula` |
| `seed` | `uint32_t` | 1 | deterministic backdrop variation |
| `group_labels[4]` | `const char*` | null | optional captions for the four navigation groups |

All strings MUST outlive every `Theme` built from the brand.

### 5.2 Derivation

Colours are derived in OKLCH (L lightness 0..1, C chroma, h hue), mapped back to sRGB by reducing
chroma at constant L and h until in gamut. Blending (`Mix`, internal compositing) is component-wise in
gamma-encoded sRGB with straight alpha, which is what Dear ImGui renderers do, so contrast computed on
composited colours matches the screen.

Neutral chroma: `neutral_c = 0.032 * clamp01(tint_strength) * clamp01(C_accent / 0.10)`. A grey accent
therefore yields pure grey neutrals; with the default tint and any accent of chroma 0.10 or more,
`neutral_c = 0.0112`.

Neutral ramp (`Theme::neutral[10]`, index 0 darkest), hue = accent hue, chroma `neutral_c` (x 0.7 at
indices 0 and 9):

| Index | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|---|
| L | 0.145 | 0.185 | 0.225 | 0.270 | 0.335 | 0.425 | 0.540 | 0.660 | 0.790 | 0.915 |
| Cyan brand (computed) | #070B0C | #0D1416 | #161D1F | #20282A | #30383A | #485052 | #687073 | #8B9496 | #B3BDBF | #DDE4E6 |

Surfaces (C as a multiple of `neutral_c`):

| Token | L | C | Alpha | Use |
|---|---|---|---|---|
| `surface_base` | 0.135 | 0.8 | 1 | opaque fallback behind everything, solid backdrop |
| `glass` | 0.215 | 1.3 | 0.62 | translucent pane (cards, rail, bars) |
| `glass_strong` | 0.190 | 1.2 | 0.88 | popups, modals |
| `glass_subtle` | 0.940 | 0.6 | 0.055 | hover wash, faint row background |
| `raised` / `raised_hover` / `raised_active` | 0.265 / 0.305 / 0.345 | 1.1 | 1 | buttons, inputs, value boxes |
| `overlay_scrim` | 0.08 | 0.5 | 0.62 | behind modals |
| `border` / `border_strong` / `divider` | 0.93 | 0.6 | 0.11 / 0.22 / 0.075 | hairlines |

Text tiers (C = 0.5 x `neutral_c`): start lightness 0.965 / 0.790 / 0.640 / 0.480 for `text_primary`,
`text_secondary`, `text_tertiary`, `text_disabled`; the first three are then raised until they meet
their contrast target (5.3).

Accent family:

| Token | Rule |
|---|---|
| `accent` | `GameBrand::accent`, alpha forced to 1 |
| `accent_hover` | L + 0.06 (if accent L > 0.92: L - 0.05) |
| `accent_pressed` | L - 0.08 (if accent L > 0.92: L - 0.13) |
| `accent_subtle` | L = max(accent L, 0.62), same C and h, alpha 0.18 |
| `focus_ring` | L = max(accent L + 0.10, 0.80), C = min(accent C, 0.16), raised to 3:1 |
| `text_on_accent` | `ContrastText(accent)`: #0E1014 or #FAFBFC, whichever has the higher contrast ratio |

Semantic tones (`Theme::good`, `warn`, `bad`, `info`, `neutral_tone`; each a `Tone` of fg, bg,
border), fixed hues independent of the accent:

| Tone | `good` | `warn` | `bad` | `info` | `neutral_tone` |
|---|---|---|---|---|---|
| Hue (degrees) / chroma | 148 / 0.15 | 78 / 0.14 | 25 / 0.16 | 232 / 0.12 | 0 / 0 |

For each tone: `bg` = L 0.62, C x 0.85, alpha 0.18; `fg` = L 0.82, raised to 4.5:1 on `bg` composited
over the reference surface; `border` = L 0.72, alpha 0.42.

### 5.3 Contrast guarantees

The reference surface for every check is `glass` composited over `neutral[1]`. `EnsureContrast` raises
OKLCH lightness in 0.005 steps (then drops chroma toward white) until the target is met, so the targets
hold for any accent.

| Pair | Target (WCAG 2.x ratio) | Enforced by | Cyan brand (computed) |
|---|---|---|---|
| `text_primary` on reference | 7:1 | `BuildTheme` | 16.2:1 |
| `text_secondary` on reference | 4.5:1 | `BuildTheme` | 9.3:1 |
| `text_tertiary` on reference | 3:1 | `BuildTheme` | 5.4:1 |
| `text_disabled` on reference | none (intentionally low) | - | 2.7:1 |
| `focus_ring` on reference | 3:1 | `BuildTheme` | 14.3:1 |
| tone `fg` on tone `bg` over reference | 4.5:1 | `BuildTheme` | at least 4.5:1 |
| `text_on_accent` on `accent` | 4.5:1 | NOT enforced: the brand MUST pass it (5.9) | 11.2:1 |
| `accent` on reference (indicators: toggle on, slider fill) | 3:1 | NOT enforced: the brand MUST pass it | 10.6:1 |

Computed columns come from a straight port of `BuildTheme`; expect differences of one 8-bit step.

The guarantees are against the reference surface, not against the backdrop. The backdrop
(`GenerateBackdrop`, `PrepareUserBackdrop`) MUST stay dark enough that `text_secondary` keeps 4.5:1 on
`glass` composited over the brightest backdrop pixel inside the content column. A conformance check MAY
sample the baked texture to verify it.

### 5.4 Shape, spacing and type

| Token | Value | Software tier |
|---|---|---|
| `radius_sm` | 6 (buttons, inputs, chips with corners) | 6 |
| `radius_md` | 8 (segmented tracks, popups, banners) | min(8, 6) = 6 |
| `radius_lg` | 14 (cards, choice cards) | min(14, 8) = 8 |
| `radius_pill` | 999 | 999 |
| `border_width` | 1 (at least 1 px after scaling) | 1 |
| Spacing | `space(n)` = 4n: 4, 8, 12, 16, 20, 24 | same |

Type scale (fonts are loaded at exactly these sizes by `LoadFonts`):

| Token | dp | Face in `FontSet` | Use |
|---|---|---|---|
| `type_caption` | 12 | `caption` (Inter Regular) | descriptions, captions, status bar, chips |
| `type_body` | 15 | `body` (Inter Regular, icons merged), `body_strong` (Inter SemiBold) | labels, values, buttons |
| `type_title` | 22 | `title` (Inter SemiBold, icons merged) | modal titles, large values |
| `type_display` | 32 | `display` (Inter SemiBold, optional) | first-run and empty-state headlines |

The mock uses intermediate sizes (10.5, 11, 13, 13.5, 14, 14.5). They map onto the kit faces as
follows until a small semibold face exists (see Open items): 10.5 to 12 regular use `caption`;
13 semibold (section labels, title bar title, chip labels) use `body_strong`; 13.5 to 15 use `body`.

### 5.5 Component metrics

| Token | Comfortable | Compact |
|---|---|---|
| `control_height` | 32 | 28 |
| `row_min_height` | 48 | 40 |
| `row_compact_height` | 34 | 28 |
| `titlebar_height` | 36 | 32 |
| `tabstrip_height` | 40 | 34 |
| `footer_height` | 30 | 26 |
| `rail_width` / `rail_collapsed_width` | 224 / 64 | 200 / 56 |
| `content_max_width` | 920 | 920 |

ImGui style written by `ApplyToImGuiStyle` (Comfortable / Compact): `WindowPadding` 16 / 10,
`ItemSpacing` 10 x 8 / 8 x 5, `ItemInnerSpacing` 8 x 6 / 6 x 4, `FramePadding` 12 / 8 horizontal and
`floor((control_height - type_body) / 2)` vertical (8 / 6, giving 31 / 27 frame heights), `CellPadding`
8 x 6 / 6 x 3, `IndentSpacing` 20 / 16, `ScrollbarSize` 12 / 10, `GrabMinSize` 12 / 10,
`WindowRounding` = `radius_lg`, `ChildRounding` = `PopupRounding` = `FrameRounding` = `radius_md`,
`GrabRounding` = `TabRounding` = `radius_sm`, `DisabledAlpha` 0.5, `FrameBorderSize` 0.

### 5.6 Elevation

| Element | Value |
|---|---|
| Soft shadow (`draw::SoftShadow`) | `shadow_layers` 4 (GPU) / 2 (Software), `shadow_alpha` 0.35, offset down by spread / 4 |
| Glass top highlight | 1 dp line in `neutral[9]` @10%, GPU tier only |
| Glow (`draw::Glow`) | GPU tier only; no-op on Software |
| Gradients (`draw::GradientV`) | flat `Mix(top, bottom, 0.5)` on Software |
| Focus ring (`draw::FocusRing`) | 2 dp stroke, 2 dp gap outside the element, `focus_ring` colour, corner radius follows the element |

Stacking: backdrop and baked panes, then live panes (cards), then content, then banners, then popups,
then game modals (drawn by the game after `DrawShell`), then tooltips.

### 5.7 Software tier and Compact density

`RenderTier::Software` (chosen when `TextureBackend::IsSoftware()` is true):

- `glass` and `glass_strong` become opaque (pre-mixed over `surface_base`); `glass_subtle` is pre-mixed
  over the opaque `glass`, so washes stay a lighter step instead of a dark hole.
- `radius_md` at most 6, `radius_lg` at most 8; 2 shadow layers; no glow; flat gradients.
- Rationale: on the CPU rasteriser, axis-aligned single-colour quads are blits; rounded and blended
  fills are not.

`Density::Compact` is for the in-game overlay: compact metrics (5.5), tighter ImGui spacing, rows without
descriptions, and `FontOptions::display_size = false` (no 32 dp face).

### 5.8 Accent swatches

`AccentSwatches(int* count)` and `AccentFromId(const char* id, ImU32 fallback)`; ids are persisted in
`[launcher] accent`.

| id | Name | Colour | `text_on_accent` contrast (computed) |
|---|---|---|---|
| `glacier` | Glacier Cyan | #40D8F5 | 11.2:1 |
| `ember` | Ember Red | #DE4046 | 4.47:1 (below 4.5, see Open items) |
| `brass` | Brass Gold | #D6A848 | 8.7:1 |
| `orchid` | Orchid Violet | #A070F0 | 5.5:1 |
| `moss` | Moss Green | #68C476 | 8.8:1 |
| `cobalt` | Cobalt Blue | #4880F0 | 5.1:1 |

An unknown or empty id falls back to the brand accent. `--launcher-accent <id>` overrides for one run.

### 5.9 Choosing a brand accent

The accent is used both as a fill carrying text (Play button, Primary buttons) and as an indicator on
dark glass (toggle on, slider fill, selection bar). It MUST satisfy both:

- `ContrastRatio(text_on_accent, accent) >= 4.5`
- `ContrastRatio(accent, reference surface) >= 3.0`

Computed over the default dark theme, these hold for OKLab lightness from about 0.62 to 0.88 (dark
`text_on_accent`) at typical chroma 0.12 to 0.19; there is a dead zone around L 0.58 to 0.60 where
neither near-black nor near-white text reaches 4.5:1; and below about L 0.54 white text works but the
accent fails 3:1 as an indicator. Practical guidance:

| Do | Do not |
|---|---|
| pick a mid-to-light, saturated accent (L 0.62 to 0.85) | pick a deep brand red, navy or forest green: it cannot be an indicator on dark glass |
| check both ratios with `ContrastRatio` in a unit test or the conformance run | rely on `ContrastText` alone: it picks the better text, not a good one |
| keep `tint_strength` 0.25 to 0.45 | push `tint_strength` to 1 with a hot accent: surfaces turn muddy |
| choose a motif that echoes the game's identity abstractly (rings, scanlines, grids, fog) | trace logos, characters, maps or box art into a motif |
| vary `seed` until the bright areas of the motif fall outside the content column | let a bright motif area sit behind body text |

---

## 6. Motion

### 6.1 Timing and easing

| Interaction | Token | Duration | Ease | Tweened values |
|---|---|---|---|---|
| hover and focus feedback | `dur_fast` | 60 | `OutCubic` | colours (`TweenColor`) |
| tab and segmented selection pill | `dur_normal` | 120 | `OutCubic` | position (`TweenVec2` or `Tween`) |
| rail selection indicator | `dur_normal` | 120 | `OutCubic` | vertical position |
| toggle knob and track | `dur_normal` | 120 | `OutCubic` | knob x, track colour |
| popups open (select, search results, quick-find) | `dur_normal` | 120 | `OutCubic` | opacity |
| popups close | - | 0 | - | instant |
| banners enter and leave | `dur_slow` | 180 | `OutCubic` | height, opacity |
| search-hit row highlight | `Pulse` | about 500 (assumed) | `OutCubic` decay | row wash alpha |
| press feedback (optional) | `Pulse` | 60 | `OutCubic` decay | fill lightness |
| content fade on page switch (optional, off by default) | `dur_normal` | 120 (mock 110) | `OutCubic` | content opacity from 0, optional 6 dp rise |
| spinner (`draw::Spinner`) | continuous | head 0.85 turn/s, arc length breathes at 0.6 Hz | - | angle |

The mock's selection and knob curve is `cubic-bezier(0.2, 0.8, 0.2, 1)`; `Ease::OutCubic` is the kit's
equivalent. `Ease::InOutSine` is for continuous loops; `Ease::OutBack` (overshoot) is not used by any
canonical component.

Rationale: the reference design changes pages within one captured frame, shows hover within about
50 ms and opens dropdowns over about 50 ms, and has no splash or intro. It feels fast because almost
nothing moves; the kit keeps the same budget.

### 6.2 What never animates

Page content on a switch (unless the optional fade is on), Advanced expand and collapse, scrolling
(wheel and D-pad scroll are immediate), window open and close, layout changes (tabs to sidebar, rail
collapse), value text, status text, the backdrop, the focus ring's appearance, determinate progress.

### 6.3 Clock modes

`motion::Configure(const Config&)` with `Clock::RealTime`, `Clock::FixedStep` or `Clock::Settled`;
`motion::NewFrame(double real_dt)` once per frame right after `ImGui::NewFrame`.

| Mode | Delta per frame | Tweens | `AnyActive()` | Used for |
|---|---|---|---|---|
| `RealTime` | wall-clock delta, clamped to 1/15 s | animate | true while a tween is in flight or frames are requested | interactive use |
| `FixedStep` | `Config::fixed_dt` (1/60 s) regardless of wall time | animate | as RealTime | frame-sequence capture for motion review |
| `Settled` | wall-clock delta | return their target immediately | always false; `RequestFrames` is ignored | BMP capture, autoplay, autotests, input replay and record |

Selection (`launcher_cli::EffectiveMotion`): an explicit `--launcher-motion` or `XBE_LAUNCHER_MOTION`
wins; otherwise Settled when a BMP capture, autoplay or any autotest, replay or record flag or variable
is present; otherwise FixedStep when a sequence capture is requested; otherwise RealTime.

Tween semantics: the first `Tween` call for an id returns the target (nothing animates in from zero);
`TweenFrom` starts from an explicit initial value (enter animations); a new target restarts from the
current value with no jump; an unchanged target keeps the in-flight duration and ease; tracks untouched
for 120 frames are forgotten. `motion::Reset()` MUST be called when the ImGui context is destroyed or
fonts and theme are rebuilt.

### 6.4 Reduced motion

Sources: `--launcher-reduced-motion`, `[launcher] reduced_motion = true`. Effects: `BuildTheme(...,
reduced_motion = true)` sets all three durations to 0; `motion::Config::reduced = true` makes tweens and
pulses snap while `Time()` keeps advancing, so spinners and indeterminate progress still move (they
indicate activity, they are not decoration). The optional content fade is forced off.

### 6.5 Render on demand and determinism

The host renders a frame, then sleeps until input when all of these hold: `host::Config::always_render`
is false, `motion::AnyActive()` is false and `host::Callbacks::needs_frame()` returns false. Widgets that
animate without a tween (spinner, indeterminate progress) call `motion::RequestFrames`. Background work
the UI must show (update checks, media validation) is signalled through `needs_frame`.

Rules that keep screenshots deterministic:

1. Captures run in `Clock::Settled`; every tween sits at its target and pulses are 0.
2. Nothing visible may depend on wall-clock time in Settled mode. `motion::Time()` still advances in
   Settled mode, so a spinner or indeterminate bar visible in a capture draws a different angle each run;
   such widgets MUST draw a fixed frame when the clock is Settled (see Open items).
3. The backdrop is a pure function of brand, theme and size (`GenerateBackdrop`), and is dithered
   deterministically.
4. No clock times, dates, frame counters or random values in visible text.
5. Network-dependent content (update state) MUST NOT change between capture runs: hosts SHOULD not start
   network checks in capture mode, or use the update mock (`<PROJECT>_UPDATE_MOCK_JSON`).
6. The capture is taken after a fixed number of frames (4) so window auto-sizing, font upload and the
   initial focus have settled (9.6).

---

## 7. Input model

### 7.1 Devices

| Device | Behaviour |
|---|---|
| Mouse | hover feedback on every interactive item; wheel scrolls the content region; title bar drags the window (custom frame) |
| Touch | arrives as mouse input; taps activate; drag-to-scroll in the content region SHOULD be supported (Dear ImGui has no built-in touch scrolling; see Open items); hover-only affordances MUST have a tap equivalent |
| Keyboard | arrow keys and Tab navigate (ImGui keyboard navigation); Enter / Space activate; Esc cancels; shortcuts in 7.3 |
| Gamepad | D-pad navigates, A activates, B cancels, L1 / R1 page, Start plays, Back opens quick-find (7.2) |

The game reads controllers with its own input layer and passes the held mask to `PadFeed(ImGuiIO&,
uint16_t held, bool connected)` once per frame after `ImGui::NewFrame`; `PadSyncBackendFlag` runs
between the platform backend's `NewFrame` and `ImGui::NewFrame`. The launcher therefore sees exactly the
controllers the game sees, and the ImGui platform backend's own gamepad support is disabled (SDL3
backend in manual mode with no pads).

### 7.2 Gamepad button map

| Kit bit | ImGui key fed | Shell meaning | Notes |
|---|---|---|---|
| `kPadUp` / `kPadDown` / `kPadLeft` / `kPadRight` | D-pad keys | move focus | analog sticks are not used |
| `kPadA` | FaceDown | confirm / activate | `PadEvents::confirm` |
| `kPadB` | FaceRight | cancel: close popup, close quick-find, leave search | never exits the launcher; `PadEvents::cancel` |
| `kPadX` | FaceLeft | reserved | Dear ImGui 1.91 maps a held FaceLeft to its window-switching mode; the shell MUST suppress that (see Open items) |
| `kPadY` | FaceUp | reserved | Dear ImGui maps FaceUp to text input; not used by the kit |
| `kPadL1` / `kPadR1` | L1 / R1 | previous / next page | ImGui also uses them as slider tweak slower / faster; page switching is suppressed while an item is active |
| `kPadStart` | none | Play | shell event only; plays when `can_play()` (or always with `allow_play_when_blocked`) |
| `kPadBack` | none | open / close quick-find | shell event only |

Edge detection: `PadReset(held, prime_held)` re-primes, so a button held while the launcher opens does
not fire; `PadRelease` releases every key when the UI closes. On disconnect `PadFeed` releases all keys
and clears `ImGuiBackendFlags_HasGamepad` in the same call. Page switching, Start and quick-find are
suspended while `ShellInput::modal_blocking` is true.

### 7.3 Keyboard map

| Key | Action | Status |
|---|---|---|
| Arrows, Tab, Shift+Tab | move focus | ImGui |
| Enter, Space | activate | ImGui |
| Esc | close popup; else clear search; else nothing (never exits) | design intent |
| Ctrl+F | focus the search pill | design intent (mock shows the hint) |
| Ctrl+Page Up / Ctrl+Page Down | previous / next page | design intent; Ctrl+Tab is avoided because ImGui uses it for window switching |
| Ctrl+S | save when dirty | design intent |
| Ctrl+Enter | Play | design intent |

### 7.4 Focus ring and D-pad order

The focus ring (`draw::FocusRing`) is drawn only while `ImGuiIO::NavVisible` is true (keyboard or
gamepad was the last input); moving the mouse hides it. Exactly one item shows it. It is never a hover
indicator. After a page switch with navigation visible, focus moves to the first interactive item of
the new page (the Play button on page 0).

| In D-pad order | Not in D-pad order (reachable another way) |
|---|---|
| every content control: rows, buttons, segments, sliders, selects, choice cards, Advanced headers | tab segments and rail items (L1 / R1) |
| the summary card's Play button | title-bar Play chip (Start), search pill (Back opens quick-find), update chip (Tools page), window buttons (system) |
| banner actions and close buttons | status bar Save chip (Play saves; Ctrl+S) |
| modal content (quick-find list, game modals) | hints and key caps (not interactive) |

### 7.5 Glyph styles

`PadStyle` selects the glyph set for `HintBar`: `Xbox`, `PlayStation`, `Nintendo`, `SteamDeck`,
`Keyboard`. Mapping is positional: the bottom face button always confirms, whatever its printed label.

| Semantic | Xbox | PlayStation | Nintendo | SteamDeck | Keyboard |
|---|---|---|---|---|---|
| A (bottom) | A | cross shape | B | A | Enter |
| B (right) | B | circle shape | A | B | Esc |
| X (left) | X | square shape | Y | X | - |
| Y (top) | Y | triangle shape | X | Y | - |
| LB / RB | LB / RB | L1 / R1 | L / R | L1 / R1 | Ctrl+PgUp / PgDn |
| Start | MENU | OPTIONS | + | MENU | Ctrl+Enter |
| Back | VIEW | CREATE | - (minus) | VIEW | Ctrl+F |

Shapes (cross, circle, square, triangle) are vector-drawn inside the cap because the embedded text
subset has no such code points. Selection: the game sets `ShellConfig::pad_style` from the controller
family its input layer reports, `SteamDeck` on that device, `Keyboard` when no pad is connected or the
keyboard was the last input.

### 7.6 Text input without a keyboard

No task in the launcher requires typing. The search field is a convenience for keyboards; the
quick-find list (4.19) gives the same jump with the D-pad. A launcher MUST NOT open an on-screen keyboard
on its own. File and folder selection uses the game's in-app file browser (a game modal, D-pad driven),
with the system dialog as an optional second button.

---

## 8. Brand parameterisation

### 8.1 Worked example: cyan (Psi-Ops)

| Field | Value |
|---|---|
| `title` | "Psi-Ops: The Mindgate Conspiracy" |
| `short_title` | "Psi-Ops" |
| `version_label` | "v1.2.2" |
| `cta_label` | "Play Psi-Ops" |
| `accent` | #40D8F5 (`glacier`) |
| `tint_strength` | 0.35 |
| `motif` | `Rings` (concentric rings with one low wave, as in the mock) |
| `seed` | 1 |
| `group_labels` | null (canonical captions) |

Computed: accent L 0.82, C 0.13; `text_on_accent` #0E1014 at 11.2:1; accent on surface 10.6:1;
`focus_ring` #AFF0FF. Why it works: a light, saturated cyan reads on dark glass as an indicator and
carries dark text as a fill; the cool hue keeps the tinted neutrals near-neutral. The mock fills the
Play button with a darker teal (#0A7A9C) and white text; with a single accent the kit fills with the
bright cyan and dark text instead (see Open items).

### 8.2 Worked example: red and amber (a horror title)

| Field | Value |
|---|---|
| `title` / `short_title` | the game's title / short title |
| `cta_label` | "Play" |
| `accent` | #E5484D |
| `tint_strength` | 0.30 |
| `motif` | `Nebula` (slow fog bands) |
| `seed` | 7 |
| secondary colour | amber #F0B04A, carried only by the backdrop motif (not yet expressible; see Open items) |

Computed: accent L 0.63, C 0.19; dark `text_on_accent` at 4.9:1; accent on surface 4.6:1. Why it works:
a red slightly lighter than a typical brand red clears both ratios; the warm tint gives surfaces a faint
blood-brown cast without looking muddy at 0.30. The mock's deep red fill (#B3262E) with white text fails
the 3:1 indicator check on dark glass (2.8:1), which is why the mock moves indicators to amber; the kit
keeps one accent and lightens the red instead.

### 8.3 Worked example: purple and gold (a noir title)

| Field | Value |
|---|---|
| `title` / `short_title` | the game's title / short title |
| `cta_label` | "Play" |
| `accent` | #C2943A |
| `tint_strength` | 0.40 |
| `motif` | `Grid` (fine blind-like lines) |
| `seed` | 23 |
| secondary colour | violet (around #6E46A0) for the backdrop glow, motif only (see Open items) |

Computed: accent L 0.69, C 0.12; dark `text_on_accent` at 6.9:1; accent on surface 6.5:1; `focus_ring`
#E5B55E. Why it works: muted gold has enough lightness for dark ink and enough chroma to read as the one
active colour; the gold tint warms the neutrals toward sepia, which suits the genre, while the violet
lives only in the backdrop.

### 8.4 New-brand checklist

1. Pick the accent (5.9) and record its hex.
2. Verify `ContrastRatio(ContrastText(accent), accent) >= 4.5` and accent against the reference surface
   >= 3.0 (reference surface: `glass` over `neutral[1]` of the built theme).
3. Set `tint_strength` (0.25 to 0.45); build the theme and look at the neutral ramp: indices 2 to 5 must
   still read as dark grey, not as a colour.
4. Choose a `BackdropMotif` and a `seed`; bake at 1280 x 800 and check that no bright area sits behind
   the content column (5.3).
5. Write `title`, `short_title`, `version_label` (from the build's version macro, never hand-typed),
   `cta_label` in sentence case.
6. Decide group captions; leave `group_labels` null unless the four canonical captions do not fit.
7. Run the conformance capture (14.2) for every page with the Software tier and the GPU tier.
8. Check the accent swatch list: if the brand accent equals a swatch, persisting that swatch id is
   redundant and the preference stays default.

---

## 9. Host contract

### 9.1 Lifecycle

`host::RunResult host::Run(const host::Config&, const host::Callbacks&, void* native_instance = nullptr, bool* closed_by_os = nullptr)`
creates the window, device, ImGui context and backends, runs the loop, captures, and tears down.
`RunResult::InitFailed` means nothing was shown; the game then decides (start directly, or report).

| Step | Host does | Callback |
|---|---|---|
| 1 | create window at `width_dp x height_dp x scale` (2.4), device, swapchain or renderer; ImGui context with `io.IniFilename = nullptr` and keyboard + gamepad navigation flags; platform and renderer backends | `log` on failure |
| 2 | build the `TextureBackend` | - |
| 3 | first setup | `setup(SetupContext{io, scale, size_px, textures, first = true})` |
| 4 | show the window | `on_opened(width_px, height_px, scale)` |
| 5 | loop: drain OS events; handle scale or size change (9.4); backend `NewFrame`; `ImGui::NewFrame`; | `frame(Frame)` returns `WindowRequest` |
| 6 | render, present | - |
| 7 | capture when due (9.6) | `on_captured(path, w, h, ok)` |
| 8 | idle when nothing to draw (6.5); while idle poll | `needs_frame()`, `pad_connected()` |
| 9 | the loop ends on `WindowRequest::quit`, OS close (`*closed_by_os = true`) or capture complete | - |
| 10 | GPU idle; release game-owned textures and pending input | `on_before_teardown(TextureBackend&)` |
| 11 | destroy backends and ImGui context, then device, then window; drain quit and window events; return | - |

`Frame` provides `index` (frames rendered), `elapsed_s`, `delta_s` (pass to `motion::NewFrame`),
`scale`, `size_px`, `textures`, `native_window` (HWND or `SDL_Window*`). `WindowRequest` returns `quit`,
`minimize`, `drag_rect`, `no_drag_rects` (copy them from `ShellResult`).

Inside `frame`, the game: feeds the pad (`PadFeed`), calls `motion::NewFrame(delta_s)`, builds
`ShellInput`, calls `DrawShell(config, pages, count, state, callbacks, input)`, draws its own modals,
and maps `ShellResult::play` / `exit` to `WindowRequest::quit` (remembering which one).

### 9.2 TextureBackend

Interface in `src/ui_kit/kit_backdrop.h`; every call on the UI thread.

| Member | Contract | D3D12 | SDL_Renderer | Vulkan |
|---|---|---|---|---|
| `bool Create(const ImageRGBA8& image, bool opaque, Texture& out)` | synchronous upload of RGBA8 top-down pixels; `opaque` allows the backend to disable blending; fills `id` (an `ImTextureID` usable with `ImDrawList::AddImage`), `w`, `h`, `slot` | committed texture + upload buffer, SRV in the ImGui descriptor heap at `slot`, `id` = GPU descriptor handle | `SDL_CreateTexture` (`SDL_PIXELFORMAT_RGBA32`), `SDL_UpdateTexture`, blend mode none when opaque | `VkImage` + memory + view + sampler, staging copy, descriptor set from the ImGui Vulkan backend's texture registration |
| `void Destroy(Texture&)` | the host guarantees the GPU is idle; safe on an invalid texture | release resource, free the slot | `SDL_DestroyTexture` | remove the descriptor set, destroy view, image, memory |
| `bool IsSoftware() const` | true for CPU rasterisers | false | true for the "software" renderer | true for CPU device types (for example lavapipe) |

The host MUST reserve descriptors for the font atlas plus at least two textures (backdrop, user
picture), and MUST destroy every game texture before the device in step 10.

### 9.3 Fonts

In `setup`: `atlas->Clear()`; `LoadFonts(atlas, scale, FontOptions{}, fonts)`; on false fall back to
`AddFontDefault()`; `SetFonts(&fonts)`; then the host's backend rebuilds its font texture (the host has
already released it when `first` is false). The `FontSet` and the atlas data stay alive for the whole
run (the atlas references the unmasked blobs; `FontDataOwnedByAtlas = false`).

Face details: Inter at opsz 14, Regular (wght 400) and SemiBold (wght 600); body and title faces have
the Phosphor icon subset merged with monospaced advance equal to the text size and a vertical offset
that centres icons on the cap height; horizontal oversampling 2 at 24 px and below. All five faces with
icons fit a 1024 x 1024 atlas at scale 2.5. `IconUtf8(Icon)` returns "" without icons, so labels degrade
to text. Icon strings MUST NOT pass through text sanitisers that strip code points above U+00FF.

### 9.4 Scale and size changes

On a DPI change (Windows `WM_DPICHANGED`) the host adopts the suggested rect immediately and records the
new scale; on the next loop iteration, before `NewFrame`:

1. wait for the GPU to be idle;
2. release the backend's device objects (font texture and its descriptor);
3. if the size changed: resize the swapchain or renderer output;
4. call `setup(first = false)` (the header calls it on every scale or framebuffer-size change): when the
   scale changed the game rebuilds the theme (`BuildTheme` at the new scale), `ApplyToImGuiStyle`, the
   fonts and calls `motion::Reset()`; in both cases it re-bakes the backdrop at the new size (9.5);
5. recreate the backend's device objects;
6. log `launcher: DPI change -> scale <s>, <w>x<h>`.

`setup` MUST be callable repeatedly and MUST destroy the previous backdrop texture before creating the
new one.

### 9.5 Baked backdrop and chrome

The backdrop and the fixed panes are composed once on the CPU into one opaque image, uploaded as one
texture and drawn 1:1. Each frame then costs one opaque blit plus the live widgets, which is cheap even
on SDL's software renderer, and the blur is computed once instead of per frame.

```
theme  = BuildTheme(brand, scale, textures.IsSoftware() ? Software : Gpu, Comfortable, reduced)
layout = ComputeShellLayout(size_px, theme, shell_config)
n      = ChromeRects(layout, theme, shell_config, rects, max)
GenerateBackdrop(brand, theme, w, h, blur, image)        // or PrepareUserBackdrop(picture, theme, w, h, blur, image)
ComposeChrome(image, theme, rects, n)
textures.Create(image, /*opaque=*/true, backdrop_tex)
shell_config.backdrop     = &backdrop_tex
shell_config.chrome_baked = true
```

| Topic | Rule |
|---|---|
| Baked panes | title bar band, status bar band, rail pane (sidebar) or tab track (tabs): the panes that never move. Cards scroll and are drawn live. |
| Re-bake triggers | size or scale change, layout change (tabs and sidebar, rail collapse), accent change, backdrop preference change. Never on a page switch. |
| Blur | `BackdropBlur::Strong` default, `Light`, `Off` (`[launcher] backdrop_blur`); generated at reduced resolution, box-blurred (`BoxBlur`, 3 passes approximate a Gaussian), bilinear upsampled (`Resize`), dithered so dark gradients do not band |
| User picture | `[launcher] backdrop = "picture"`, `backdrop_image` (UTF-8 path). The game decodes it to `ImageRGBA8`; `PrepareUserBackdrop` cover-fits, darkens toward `surface_base` and blurs. Decode failure falls back to procedural with a status message, never an error dialog. |
| None | `backdrop = "none"`: `ShellConfig::backdrop = nullptr`; the shell fills `surface_base` and draws panes live (`chrome_baked = false`). |
| Without baking | a host MAY leave `chrome_baked` false and let the shell draw panes live; the look MUST be the same. |

### 9.6 Capture

| Mode | Trigger | Behaviour |
|---|---|---|
| Single BMP | `--capture-launcher-bmp <path>` (`host::Config::capture_bmp`) | render with the Settled clock; after `capture_after_frames` frames (4) read back the presented frame, write it with `WriteBmp32`, call `on_captured`, end the loop as Exit (no write) |
| Frame sequence | `--capture-launcher-sequence <dir>` + `--capture-launcher-frames N` (1..600, default 60) | FixedStep clock, `always_render`; frames written to `SequenceFramePath(dir, i)` (`frame_000.bmp`, ...); end after N frames |
| Scripted input | `--launcher-nav-script "<script>"` | `ParsePadScript` / `PadScriptMask` produce the pad mask per frame: comma-separated `BUTTON@FRAME` or `BUTTON@FRAME+HOLD` (default hold 2), buttons UP DOWN LEFT RIGHT A B X Y L1 R1 START BACK |

`WriteBmp32(path, width, height, pixels, row_pitch, is_rgba, top_down)` writes a 32-bit bottom-up BMP
with alpha forced to 255 and opens wide paths correctly. Four frames: ImGui hides auto-sized windows on
their first frame, the font texture and backdrop upload complete, and initial navigation focus lands.

### 9.7 Command line and environment

From `src/common/launcher_cli.h` (`Options`, `Parse`, `ParseFromProcess`, `EffectiveMotion`). Both
`--flag value` and `--flag=value` are accepted. The parser is pure: no writes, no logging.

| Option | Environment | Values | Effect |
|---|---|---|---|
| `--launcher-tab N` | - | 0..5 (clamped) | initial page (3.6) |
| `--open-file-browser` | - | flag | open the in-app media browser at start |
| `--capture-launcher-bmp <path>` | - | UTF-8 path | single capture, then exit (9.6) |
| `--launcher-autoplay-ms N` | `XBE_LAUNCHER_AUTOPLAY_MS` | N > 0 | press Play automatically after N ms (environment read first, flag overrides with a value > 0) |
| `--launcher-motion` | `XBE_LAUNCHER_MOTION` | `realtime`, `settled`, `fixed` | clock mode (flag wins; invalid ignored) |
| `--launcher-reduced-motion` | - | flag | reduced motion for this run |
| `--launcher-layout` | - | `sidebar`, `tabs` | layout for this run (not persisted) |
| `--launcher-scale` | - | 0.75..3.0 | forced UI scale (else automatic) |
| `--launcher-accent` | - | swatch id | accent for this run (not persisted) |
| `--capture-launcher-sequence <dir>` | - | UTF-8 path | frame-sequence capture |
| `--capture-launcher-frames N` | - | 1..600 | frames in the sequence (default 60 when a directory is given) |
| `--launcher-nav-script` | - | script | scripted pad input |
| - | `XBE_LAUNCHER_PERF` | non-empty, not "0" | log average build, render and present times every 120 frames |
| - | `XBE_LAUNCHER_NATIVE_FRAME` | non-empty, not "0" | Windows: native window frame instead of the custom title bar |

Related switches owned by the game runtime (not the launcher parser): `--launcher` or
`XBE_SHOW_LAUNCHER` force the launcher open; `--no-launcher` or `XBE_NO_LAUNCHER` bypass it; holding
Shift at start or having no valid media forces it open; the saved "skip launcher" setting otherwise
bypasses it; autotest, replay, record and overlay-capture switches always bypass it. A different host
SHOULD keep these names so the shared test tooling works unchanged; a project prefix (`<PROJECT>_...`)
is used only for project-specific variables.

### 9.8 Log markers

Tests search the session log for these substrings; a conforming launcher MUST emit them exactly. They
are written by the game glue (through its logger), not by the core kit.

| Marker (prefix) | When | Emitted from |
|---|---|---|
| `launcher: opened ` | the window is visible; include platform, client size and autoplay value | `on_opened` |
| `launcher: autoplay triggered ` | autoplay pressed Play; include elapsed ms and frames | `frame` |
| `launcher: captured ` | a BMP capture finished; include path, size and ok / failed | `on_captured` |
| `launcher: DPI change -> scale ` | scale or size rebuilt | host |
| `launcher: closed ` with `launch_game=true` or `launch_game=false` and `frames=N` | after `Run` returns | game glue |

Autoplay fires only after at least 2 rendered frames and only when no BMP capture is requested; the
autoplay timer needs frames, so `needs_frame` returns true (or `always_render` is set) while it is
pending.

### 9.9 Teardown and hand-off checklist

1. **End the loop on one of four causes** (Play, Exit, OS close, capture complete) and remember which.
   Reason: the hand-off depends on it.
2. **On Play: if dirty, save; then play.** Saving happens before teardown, while the UI can still show
   a failure. Reason: Play saves pending changes (11.3).
3. **On Exit, OS close or capture: write nothing.** Stop background workers the game will not need (for
   example the update checker). Reason: zero writes on an unconfigured exit.
4. **Cancel page-scoped pending input** in `on_before_teardown` (key-rebind capture, file browser).
   Reason: a capture left armed would swallow the first key in the game window.
5. **Destroy game textures** (backdrop, user picture) in `on_before_teardown`. Reason: they belong to
   the launcher device.
6. **Wait for the GPU to be idle; shut down the renderer backend, then the platform backend, then
   destroy the ImGui context.** Reason: backends release device objects they still reference.
7. **Destroy the device, then the window.** On Windows mark the destroy as programmatic so the window
   procedure does not post a quit message, and unregister the window class. Reason: the game creates
   its own window next.
8. **Drain pending quit and window events.** Windows: remove every queued `WM_QUIT`. SDL: pump events,
   flush `SDL_EVENT_QUIT` and the window event range. Reason: a stray quit makes the game window exit on
   its first frame.
9. **When launching the game and Start is still held: wait for its release** (up to 250 ms, polling
   every 10 ms, after `Run` returns), then re-prime the game's gamepad edge state. Reason: a Start still
   held would fire again on the game's first frame (skipping an intro or opening a pause menu).
10. **Log `launcher: closed (launch_game=..., frames=N)`.**
11. **Return to the game.** `Run` returns `Completed`; the game reads the remembered cause and either
    boots or exits.

---

## 10. Platform matrix

| Aspect | Windows, D3D12 (`kit_host_win32_d3d12.cpp`) | Linux, SDL_Renderer (`kit_host_sdl_renderer.cpp`) | Vulkan-only host (own file) | Steam Deck / Gamescope |
|---|---|---|---|---|
| Window | Win32, borderless custom frame by default, native frame with `XBE_LAUNCHER_NATIVE_FRAME` | SDL3 window with system decorations; borderless when `SteamDeck=1` or the desktop is exactly 1280 x 800 | SDL3 window with `SDL_WINDOW_VULKAN` | borderless, fills the 1280 x 800 screen |
| Size | 1280 x 800 dp x scale, clamped to the work area, centred | 1280 x 800 (the current launcher uses 1180 x 740 on desktops larger than 1366 x 860 when not capturing) | as Linux | 1280 x 800 |
| Scale | monitor DPI / 96 (1.0..2.0 today), per-monitor-v2 rebuild | 1.0 | 1.0 or the SDL display content scale (implementer's choice; MUST be stable for a run) | 1.0 |
| Device | dedicated D3D12 device (feature level 11_0), flip-discard, 2 BGRA8 buffers, present with vsync, wait for GPU each frame | `SDL_CreateRenderer(window, "software")` unless `SDL_RENDER_DRIVER` names another; falls back to the default renderer; vsync on | own instance and device, separate from the game's, destroyed before the game starts | as Linux |
| Tier | Gpu | Software | Gpu (Software on a CPU device type) | Software |
| Idle | wait on messages with timeout | `SDL_WaitEventTimeout` | `SDL_WaitEventTimeout` | short timeout: the pad is polled by the game's input layer, not by OS events |
| Capture readback | copy the presented back buffer to a readback buffer | `SDL_RenderReadPixels` before present, converted to BGRA32 | copy the swapchain image (needs transfer-source usage) to a host-visible buffer | as Linux |
| Window buttons | minimize, close | none | none | none |
| Known limits | Alt+Enter disabled (`DXGI_MWA_NO_ALT_ENTER`) | no high-DPI scaling; software renderer cost grows with blended area, hence the baked chrome | font atlas recreation API differs per ImGui Vulkan backend version | the system browser may be hidden in the gaming session; external links show the URL in the status bar too |

Idle wait timeouts (design intent, see Open items): at most 16 ms while a pad is connected
(`pad_connected()`), at most 250 ms otherwise so `needs_frame` is polled for background work.

Why Linux defaults to the software renderer: creating an OpenGL renderer can make X11 recreate the
window for GLX and loads the system OpenGL stack into the process before the game opens its Vulkan
window; on headless and software drivers that path has fragile fallbacks. The launcher is a light 2D
surface, so the CPU renderer is sufficient, and the baked opaque backdrop keeps it fast.

---

## 11. Persistence rules

### 11.1 Zero writes on an unconfigured exit

A launcher started with no settings file and closed with Exit (or the window close, or a capture) MUST
NOT create or modify any file in the settings location. The test suite asserts that the settings path it
passes does not exist afterwards.

### 11.2 Optional tables

Optional settings tables are omitted until the user configures them and are erased again when every
field returns to its default. The launcher's own table is `[launcher]` (`src/common/launcher_prefs.h`,
`Prefs`, `Load`, `Save`, `IsDefault`, `Sanitize`):

| Key | Values | Default | Notes |
|---|---|---|---|
| `layout` | `sidebar`, `tabs` | MUST be `tabs` (the header currently defaults to `sidebar`; see Open items) | |
| `accent` | swatch id or empty | empty = brand accent | |
| `reduced_motion` | bool | false | |
| `backdrop` | `procedural`, `picture`, `none` | `procedural` | |
| `backdrop_image` | UTF-8 host path | empty | convert with the game's UTF-8 path helpers, never through narrow-codepage strings |
| `backdrop_blur` | `strong`, `light`, `off` | `strong` | |

Unknown enum values are replaced by defaults on load (`Sanitize`). Only keys that differ from the
default are written.

### 11.3 What may and may not be persisted

| Persisted (only after a user change) | Never persisted |
|---|---|
| game settings changed on any page | search text, quick-find cursor |
| launcher preferences (11.2) | open or closed Advanced sections |
| "skip launcher next time" | active page, scroll positions |
| dismissed update notice (an explicit user choice) | window position and size |
| | one-run overrides from the command line (`--launcher-layout`, `--launcher-accent`, `--launcher-scale`, `--launcher-reduced-motion`, `--launcher-tab`) |
| | anything changed by autoplay, capture, scripted input or tests |

### 11.4 Explicit save semantics

- Any change a user makes sets the dirty state (`ShellCallbacks::is_dirty`). A launcher SHOULD clear it
  when every value returns to the loaded state; it MAY keep it set.
- While dirty, the status bar shows "Unsaved changes", a warning dot and the Save chip.
- Save (chip, Ctrl+S) calls `on_save`, writes, clears dirty and shows "Settings saved".
- Play: if dirty, save first, then hand off; if not dirty, hand off without writing. The Play hint on
  the summary card says so while dirty.
- Exit with unsaved changes discards them and writes nothing. A launcher MAY require a second Exit
  within a few seconds after showing "Unsaved changes will be discarded" in the status bar; it MUST NOT
  show a modal dialog.
- Exceptions that write without Play: applying a staged update that restarts the program saves pending
  changes first (the restart would otherwise lose them).
- Auto-save is not part of this design.

---

## 12. Accessibility

| Topic | Requirement |
|---|---|
| Text contrast | primary 7:1, secondary 4.5:1, tertiary 3:1 on the reference surface (enforced, 5.3); `text_disabled` is exempt and MUST NOT carry information that is not also stated elsewhere |
| Non-text contrast | focus ring 3:1 (enforced); accent indicators 3:1 and text on accent 4.5:1 (brand responsibility, 5.9) |
| Visible focus | a 2 dp ring with a 2 dp gap on the focused item whenever keyboard or gamepad navigation is active; never removed for aesthetics |
| Text scale | text follows the UI scale; `--launcher-scale` up to 3.0; layouts MUST reflow (scroll), not clip, at 1.5 and above |
| Reduced motion | preference and flag (6.4); no information is conveyed by motion alone |
| Colour-independent status | every status pairs colour with an icon or a word: badges state "ready" / "not installed", `StatusText` carries a severity icon, the status bar text names the state, toggles show state by knob position |
| Target sizes | pointer and gamepad targets at least 32 dp tall in content (rows are 48); title-bar and status-bar chips (22 to 24) are below that and MUST each have an equivalent in content or a shortcut; touch hit areas SHOULD extend to 40 dp |
| No timing | nothing in the launcher times out except autoplay, which is a test switch |
| Language | sentence case, plain verbs, no jargon in labels; technical names (upscaler names) belong in values, not labels |

---

## 13. Copyright-clean asset rules

1. No game art in the repository or the binary: no logos, box art, screenshots, textures, fonts or
   sounds from the game or its publisher. The launcher reads nothing from the game media to decorate
   itself.
2. Backdrops are procedural (generated in code from the brand) or a picture the user supplies at run
   time. A user picture is never copied into the repository or the release.
3. Fonts are embedded under permissive licences: Inter (SIL Open Font License 1.1) and Phosphor Icons
   (MIT). Full licence texts and the subset description live in `THIRD_PARTY_NOTICES.md`; the generated
   source carries the copyright lines in its header. The Inter licence declares no Reserved Font Name,
   so the family name is kept; the generator renames the family automatically if a future licence text
   declares one.
4. The font data is produced by `tools/gen_ui_kit_fonts.py` from upstream files kept in the git-ignored
   `.local/fonts/` folder (never committed): static instances, subset to Latin-1 plus a few punctuation
   marks (en and em dash, curly quotes, bullet, ellipsis, right arrow) and the kit icons remapped to
   U+E000 in `Icon` order, with layout and hinting tables removed. `--check` fails when the committed
   output is stale; `--scan-binary <file>` runs the audit's binary token scan on a built binary.
5. The blobs are XOR-masked with a seeded 32-bit LCG keystream (state = state x 1664525 + 1013904223,
   key byte = state >> 24) and verified at load with an FNV-1a checksum. Reason: release audits scan
   every binary and tracked file for case-insensitive substrings (personal names, paths and other
   tokens); compressed glyph data can contain such byte sequences by chance. The generator runs the
   audit's own text and binary scans on every masked blob and on the generated text, and moves to the
   next seed on any hit, so a clean seed is found deterministically.
6. Icons are added by appending to `Icon` in `src/ui_kit/kit_icons.h` and the generator's table at the
   same position, then regenerating. Entries are never reordered or removed (persisted and compiled
   code points would shift).
7. Nothing is copied from other launchers: no strings, names, icons, layouts' artwork or colour themes.
   Measurements of other designs are used as rationale for sizes and timing only.
8. Tracked files and binaries contain no personal names, e-mail addresses or local filesystem paths.
   Build paths are remapped out of binaries by the build system.

---

## 14. Conformance

A launcher conforms when it passes every MUST item below. Items are numbered for reference in reviews.

### 14.1 Checklist

Frame

- F1. Title bar, navigation, scrolling content column and status bar as in 2.1 / 2.2, with the region
  sizes of 2.3 (within 1 dp at scale 1).
- F2. No action bar; the large Play button is on page 0's summary card; the compact Play chip is in the
  title bar on every page.
- F3. Content column centred, max 920 (tabs) / 880 (sidebar); only the content region scrolls.
- F4. Narrow-width collapse follows 2.4; nothing is clipped at the minimum supported size.
- F5. Custom-frame drag and no-drag regions behave as 2.6; Gamescope shows no window buttons.

Navigation

- N1. Six canonical pages in order at indices 0..5; optional pages appended (3.3).
- N2. Tab strip by default; sidebar from the same registry via preference or `--launcher-layout`.
- N3. L1 / R1 change page with wrap-around; suspended during game modals and while an item is active.
- N4. `--launcher-tab N` opens page N.
- N5. Every setting row has a `SettingMeta` entry; search and quick-find reach every row, including rows
  inside Advanced sections.

Components

- C1. Components match the anatomy and states of section 4; sizes come from the theme.
- C2. Exactly one `Cta` button (summary card); at most one `Primary` per view.
- C3. Status always pairs colour with an icon or text.
- C4. Segmented controls for 2 to 5 short options; selects for more.

Motion

- M1. Page switches are instant; durations match 6.1; nothing in 6.2 animates.
- M2. Reduced motion zeroes durations and keeps activity indicators moving.
- M3. The idle launcher renders no frames (`AnyActive()` false, `needs_frame()` false).

Input

- I1. Every content control is reachable and operable with the D-pad and A; B cancels and never exits.
- I2. Start plays from any page when play is possible; Back opens quick-find.
- I3. The focus ring is visible on the focused item whenever navigation input is active, and hidden
  after mouse use.
- I4. No task requires typing.
- I5. A held button at launcher open does not fire; Start used for Play does not reach the game.

Persistence

- P1. Zero writes on an unconfigured exit.
- P2. Optional tables omitted until configured, erased when back to default.
- P3. Play saves when dirty; Exit never writes; nothing from 11.3's "never" column is written.

Host

- H1. Fonts and icons embedded; no host font or image is read.
- H2. Teardown follows 9.9 in order.
- H3. Log markers of 9.8 are emitted exactly.
- H4. DPI and size changes rebuild without a frame of garbage (9.4).
- H5. Contrast pairs of 5.3 hold for the brand, including the two brand-owned pairs.

Tests

- T1. The screenshot protocol (14.2) passes on every supported platform.
- T2. Captures are reproducible: two runs with the same arguments give byte-identical images.

### 14.2 Screenshot test protocol

Per platform, with a fresh, non-existent settings path `S`:

| Step | Command line and environment | Check |
|---|---|---|
| Page captures | for each page index i: `--launcher --launcher-tab i --capture-launcher-bmp <dir>/page_i.bmp --settings S` with `XBE_SHOW_LAUNCHER=1` and `XBE_SETTINGS_PATH=S`; Linux adds `SteamDeck=1`, `SDL_AUDIODRIVER=dummy` and a 1280 x 800 x 24 virtual display | exit code 0; image at least 320 x 240; Linux image exactly 1280 x 800 (warning otherwise); not black: mean luma at least 2.0 and at least 1% of sampled pixels with luma above 12 |
| Uniqueness | SHA-256 of each page image | for the six canonical pages at least 5 distinct hashes (the current threshold); conforming launchers SHOULD produce all distinct |
| Zero write | after all page captures | `S` does not exist |
| Media browser | `--launcher --open-file-browser --capture-launcher-bmp <dir>/file_browser.bmp` | not black (as above) |
| Autoplay hand-off | `XBE_LAUNCHER_AUTOPLAY_MS=400` with valid media and a game autotest script that exits after a set time | log contains `launcher: opened `, `launcher: autoplay triggered `, `launch_game=true`, a game boot marker, and the game's clean-exit marker after the required number of frames |
| Motion review (optional) | `--capture-launcher-sequence <dir> --capture-launcher-frames 60 --launcher-nav-script "R1@10,DOWN@20,DOWN@26,A@40+6"` | FixedStep frames: the page changes completely between two consecutive frames after frame 10; the selection pill reaches its target about 7 to 8 frames after the press (120 ms at 1/60 s); hover and focus feedback settles within 4 frames |

The clock is Settled automatically for BMP captures and autoplay (6.3); the capture is taken after 4
frames. The suite lives in `tools/test_m5_ux.py` (launcher-only subset available without game media);
black-frame analysis is shared from `tools/test_m2_gameplay.py`.

---

## 15. Adoption guide

### 15.1 Same-SDK project (copy the kit)

1. Copy `src/ui_kit/` unchanged, including `kit_font_data.cpp`, and the notices for Inter and Phosphor
   into the project's third-party notices. Copy `src/common/launcher_cli.*` and
   `src/common/launcher_prefs.*` and adapt their includes to the project's path helpers.
2. Define one `GameBrand` (section 8 checklist) in the game's host code, with strings from the
   project's version header.
3. Write the page table: six `PageDesc` entries in canonical order, each with a `SettingMeta` table
   next to its panel code. Give every setting a stable dotted id.
4. Map existing panels onto rows: each existing checkbox becomes `ToggleRow`, short enums become
   `SegmentedRow`, long enums `ComboRow`, numeric ranges `SliderIntRow` / `SliderFloatRow`, action
   buttons `BeginSettingRow` + `Button`; group rows into `SectionHeader` + `BeginCard` / `EndCard`;
   move rarely used rows under `BeginAdvanced`. Replace hand-picked colours with theme tokens and
   ad-hoc status text with `Badge`, `Chip` and `StatusText`.
5. Build the Play page: summary card (4.5), media section, quick preset (segmented), launcher section.
6. Wire `ShellCallbacks`: `can_play` (media valid), `play_blocked_reason`, `is_dirty` and `on_save`
   (existing settings store), `collect_banners` (update and media problems), `collect_title_chips`
   (update chip), `status_line`, `on_page_changed` (cancel rebind capture).
7. Wire `host::Callbacks`: `setup` (theme, style, fonts, backdrop bake), `frame` (pad, motion, shell,
   modals, result mapping), `needs_frame` (background work, autoplay), `pad_connected`, `on_opened` and
   `on_captured` (log markers), `on_before_teardown` (textures, pending input).
8. Replace the old launcher entry point with `host::Run` and the hand-off steps of 9.9 that live in the
   game glue (save on Play, Start debounce, closed marker).
9. Run the conformance checklist (14.1) and the screenshot protocol (14.2) on both platforms, with the
   GPU and Software tiers.

### 15.2 Different host (implement the contract)

1. Port the core tier if the project uses Dear ImGui 1.91.x; otherwise implement the tables of sections
   2 to 7 in the project's UI toolkit, keeping the pure layout function (2.5) and the theme derivation
   (5.2) as code, not as hand-copied colours.
2. Implement `host::Run` for the renderer (for example SDL3 + Vulkan): window, device, ImGui backends,
   the loop of 9.1, render on demand, capture readback, the teardown of 9.9.
3. Implement `TextureBackend` (9.2) on that renderer; report `IsSoftware()` truthfully.
4. Map the project's launcher configuration onto `ShellConfig` (brand, layout, frame flags, pad style,
   labels, backdrop), its callbacks onto `ShellCallbacks`, and its result onto `ShellResult` (play,
   exit, minimize, drag rects).
5. Keep the project's own first-run flow and media flow as pages or game modals inside the shell: a
   first-run wizard is a modal drawn after `DrawShell` with `modal_blocking` set; media import is a
   section on Play or the optional Media page.
6. Keep the command-line names of 9.7 and the log markers of 9.8 so shared test tooling works; add
   project-specific switches with the project prefix.
7. Run the conformance checklist and the screenshot protocol.

### 15.3 Typical per-game differences

| Difference | Where it goes |
|---|---|
| Single disc image | one "Game disc" row on Play: status icon, description with verification facts, Browse and system dialog buttons |
| Multiple discs or files | "Game media" section on Play listing each item with a `Badge`; optional Media page (index 6+) for large sets, order and per-item options |
| No media needed (installed files) | Play shows an install-location row instead of a disc row; `can_play` checks the files |
| Upscalers available | Graphics, "Upscaling" section: select of available ones; plugin availability badges on Play; unavailable options disabled with the reason in the description |
| No upscalers | Graphics keeps render resolution, filtering and aspect options; no plugin row on Play |
| Frame-rate constraints | Display, "Frame pacing": a segmented control limited to the rates the game simulates correctly, with a description stating why |
| Controller-only game | Controls page keeps controller settings; mouse rows absent |
| Key rebinding | Controls, a row with an "Edit bindings" button opening a game modal; `modal_blocking` while capturing |
| Cheats or trainers | Tools, "Cheats" section, rows advanced by default; optional Cheats page |
| Saves or memory cards | optional Saves page |
| Mods or patches | optional page in group System |
| Updates | Tools, "Updates" section; update chip and banner through callbacks |
| Extra tools (shortcuts, cache, diagnostics) | Tools, "Maintenance" and "Diagnostics" sections |

---

## Open items

1. **Two-colour brands.** The approved mock uses a fill accent plus a brighter indicator accent and a
   second backdrop hue (red with amber, gold with violet). `GameBrand` has one `accent`; the secondary
   hue has no field and `GenerateBackdrop` derives everything from the accent. Decide whether to add an
   optional secondary colour for the backdrop (and possibly indicators), or to accept single-accent
   brands as specified in 8.2 / 8.3.
2. **Accent fill differs from the mock.** The mock fills Play with a dark teal and white text; the kit
   fills with the bright accent and `text_on_accent` (dark). This document follows the kit.
3. **`text_on_accent` is not enforced.** `ContrastText` picks the better of two fixed colours; the
   `ember` swatch (#DE4046) reaches only 4.47:1. Either enforce 4.5:1 in `BuildTheme` (adjust the accent
   fill lightness) or retune the swatch (for example #E5484D gives 4.9:1).
4. **Default layout preference.** `launcher_prefs::Prefs::layout` defaults to `"sidebar"`; the approved
   default and `ShellConfig::layout` are tabs. Changing the default also changes which value is omitted
   from `[launcher]`.
5. **Settled clock and `Time()`.** In `Clock::Settled`, `motion::Time()` still follows wall time, so
   `draw::Spinner` and indeterminate progress are not deterministic in captures. Freeze `Time()` in
   Settled mode or make those widgets draw a fixed frame.
6. **Group caption precedence.** Captions come from both `PageDesc::group` and `GameBrand::group_labels`;
   precedence and the kit's default captions are unspecified until the shell is implemented.
7. **`--launcher-tab` clamp.** `launcher_cli` clamps to 0..5; optional pages need the clamp to follow
   the page count (the parser runs before the page table exists, so the clamp likely moves to the shell).
8. **Missing type faces.** The mock uses semibold 13 (section labels, title bar title, chips), 11 (rail
   captions) and 10.5 (key caps); the kit loads 12 regular, 15 regular and semibold, 22, 32. Decide
   whether to add a caption-semibold face or keep the mapping in 5.4.
9. **Frame rounding.** `ApplyToImGuiStyle` sets `FrameRounding` to `radius_md` (8) while the tokens
   document buttons and inputs at `radius_sm` (6, as in the mock). Widgets drawn by the kit use 6; plain
   ImGui frames use 8.
10. **Gamepad X held.** `PadFeed` forwards X as `ImGuiKey_GamepadFaceLeft`, which Dear ImGui uses (when
    held) for its window-switching mode. The shell needs to suppress it or stop forwarding X.
11. **Paging while a slider is active.** L1 / R1 are both ImGui tweak keys and page keys; the shell must
    ignore paging while `ImGui::IsAnyItemActive()`.
12. **Widgets, search, backdrop, shell and host loops are stubs.** All anatomy marked (assumed) in
    section 4 (segment width rule, choice card, progress, search results width, quick-find panel,
    search-hit pulse length, close-button hover), the narrow collapse order and minimum size (2.4), the
    Windows scale-versus-work-area rule, the idle timeouts (10) and the keyboard shortcuts (7.3) need
    confirming against the implementations.
13. **No summary-card or stat widget.** Pages compose it from `BeginCard` and text helpers; a dedicated
    helper would keep the five-column anatomy consistent across games.
14. **`BeginCard` title placement.** The header allows a title; this document specifies it renders as
    the section label above the card. Confirm in the widgets implementation.
15. **Save without Play on a gamepad.** The Save chip is pointer-only; a gamepad user can only save by
    playing. Consider mapping Y (or a status-bar focus stop) to Save.
16. **Who saves on Play.** `ShellCallbacks` has `on_save`, but it is not specified whether `DrawShell`
    calls it when Play is chosen or the game glue does (this document assigns it to the glue, 9.9 step 2).
17. **User picture decoding.** The kit has no image decoder; the supported formats and the decode
    location (game glue) need choosing before the "picture" backdrop is offered.
18. **Touch scrolling.** Dear ImGui has no drag-to-scroll; the shell needs its own for the content
    region on touch screens.
19. **Stale header comments.** `TabStrip` says "sliding underline" and `ChromeRect` mentions an "action
    bar"; both predate the approved design.
20. **Sidebar column width.** The mock narrows the column to 880 in the sidebar layout although 920 fits
    beside a 224 rail at 1280; `ShellLayout` has no separate token for it.
21. **Host clear colour.** `host::Config::clear_rgb` is a fixed colour rather than the theme's
    `surface_base`; the first frame before the backdrop upload may differ slightly per brand.
