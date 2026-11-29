// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: shell. Draws the whole launcher frame around game-supplied pages: title bar (with a compact
// Play chip), navigation (centred pill tab strip or grouped rail, one page registry), banners, page content,
// search, and a slim status bar with status text, a Save chip, input hints and (without window buttons, or
// while a gamepad is connected) an Exit chip. The large Play button lives in the game's first page, not in
// the shell. Core tier (Dear ImGui public API + standard library only).
//
// The shell owns no game state. Everything it needs arrives through ShellConfig, PageDesc and
// ShellCallbacks; everything it decides leaves through ShellResult.
//
// Input handled by the shell:
//   gamepad   L1 / R1 previous / next page (wraps), Start plays when can_play(), Back toggles quick find
//             (D-pad moves, A picks, B or Back closes, L1 / R1 jump between page groups).
//   keyboard  Ctrl+PgDn / Ctrl+PgUp cycle pages, Ctrl+F focuses the search pill; in the pill Up / Down move
//             through the results, Enter picks, Escape clears. Ctrl+Tab is deliberately unbound: holding Ctrl
//             after Tab opens Dear ImGui's own window list, which the public API cannot disable.
// D-pad order: the page content, then the status bar: Down from the page lands on the Save chip while there
// are unsaved changes (Exit is then one step to the right), otherwise on the Exit chip. Title-bar controls,
// tab segments and rail items are pointer-only (they all have a gamepad equivalent above).
// While ShellInput::modal_blocking is set, page switching, Start, search and quick find are suspended;
// ShellState::requested still applies.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <imgui.h>

#include "kit_backdrop.h"
#include "kit_icons.h"
#include "kit_search.h"
#include "kit_tokens.h"
#include "kit_widgets.h"

namespace ui_kit {

enum class NavLayout : uint8_t { Sidebar, TopTabs };

struct PageContext {
    int page_index = 0;
    float content_width_px = 0.0f;
    bool appearing = false;  // first frame this page is shown after a switch
};

struct PageDesc {
    const char* id = "";           // stable key ("play", "graphics", ...)
    const char* title = "";
    const char* group = "";        // navigation group caption; consecutive pages with equal groups share it
    Icon icon = Icon::None;
    const char* description = "";  // one line under the page title
    std::function<void(PageContext&)> draw;
    const SettingMeta* settings = nullptr;  // searchable rows on this page (may be null)
    int settings_count = 0;
    std::function<bool()> attention;        // optional: show a dot on the nav item
};

struct BannerAction {
    std::string label;
    bool primary = false;
};
// A banner shown above the page content (update available, disc missing...). Rebuilt every frame.
struct BannerSpec {
    std::string id;
    Severity severity = Severity::Info;
    std::string title;
    std::string message;
    std::vector<BannerAction> actions;
    std::function<void(int action_index)> on_action;
    bool dismissible = false;
    std::function<void()> on_dismiss;
    float progress = -2.0f;  // >= 0: determinate bar; -1: indeterminate; -2: no bar
};

// Small status button in the title bar (e.g. the update checker).
struct TitleChip {
    std::string label;
    Icon icon = Icon::None;
    Severity severity = Severity::Neutral;
    bool busy = false;
    bool enabled = true;
    std::function<void()> on_click;
};

struct ShellCallbacks {
    // True when the game can start. Controls the Play button's ready state and whether Start plays.
    std::function<bool()> can_play;
    // Short reason shown beside the Play button while can_play() is false. May return null.
    std::function<const char*()> play_blocked_reason;
    std::function<bool()> is_dirty;  // unsaved changes: shows the Save chip in the status bar
    std::function<void()> on_save;
    std::function<void(std::vector<BannerSpec>&)> collect_banners;
    std::function<void(std::vector<TitleChip>&)> collect_title_chips;
    // Left side of the status bar. Leave `text` empty for no status.
    std::function<void(std::string& text, Severity& severity)> status_line;
    // Fired after the active page changes (e.g. to cancel a pending key-rebind capture).
    std::function<void(int from_page, int to_page)> on_page_changed;
};

struct ShellConfig {
    const GameBrand* brand = nullptr;
    NavLayout layout = NavLayout::TopTabs;
    // The title bar is always drawn. True: it is also the window caption (borderless window with a client-drawn
    // frame), so DrawShell returns it as ShellResult::drag_rect with every interactive element in
    // no_drag_rects. False: the drag rect stays empty (system frame, or no window move at all).
    bool custom_titlebar = false;
    bool show_window_buttons = false;  // minimize / close at the right end of the title bar. The status bar
                                       // shows an Exit chip when this is false, and also whenever a gamepad
                                       // is connected (a controller cannot reach the title bar)
    bool show_maximize_button = false; // with show_window_buttons: a maximize / restore button between
                                       // minimize and close (for a resizable window)
    bool titlebar_play_chip = true;    // compact Play button in the title bar on every page
    bool show_search = true;
    bool show_hints = true;
    PadStyle pad_style = PadStyle::Xbox;
    // When true the Play button stays clickable while can_play() is false (the game handles the failure).
    bool allow_play_when_blocked = false;
    const char* save_label = "Save settings";
    const char* exit_label = "Exit";
    // Backdrop texture drawn 1:1 behind everything. Null or invalid: solid Theme::surface_base.
    const Texture* backdrop = nullptr;
    // True when the fixed panes are already baked into `backdrop` (see ChromeRects); the shell then skips
    // drawing them live.
    bool chrome_baked = false;
    // Fade the content column in over Theme::dur_normal after a page switch. Off: instant swap. Never animates
    // when the motion clock is Settled or motion is reduced.
    bool content_fade = false;
    const char* play_label = "Play";              // title-bar Play chip
    const char* search_hint = "Search settings";  // placeholder of the title-bar search pill
    const char* quick_find_title = "Find a setting";
};

// Per-frame input the host or game has already edge-detected (see kit_pad.h).
struct ShellInput {
    bool page_prev = false;
    bool page_next = false;
    bool start = false;
    bool back = false;            // opens the gamepad quick-find list
    bool has_gamepad = false;
    bool window_maximized = false;  // the maximize button shows "restore" instead
    // A game modal (file browser, key capture) is open: page switching, Start and search are suspended.
    bool modal_blocking = false;
};

struct ShellState {
    int active = 0;
    int requested = -1;  // set to switch pages programmatically (CLI, search); consumed by DrawShell
    char search[96] = {};
    bool search_focused = false;
    bool palette_open = false;
    int palette_cursor = 0;
    // Internal bookkeeping; treat as opaque.
    int prev_active = -1;
    bool index_built = false;
    SettingIndex index;
    int search_cursor = 0;          // highlighted row of the search results list
    uint64_t index_signature = 0;   // page count + settings tables the index was built from
    int index_builds = 0;           // how many times the index was (re)built (diagnostics, tests)
    // Quick find opened or used without the pointer (Back, D-pad, keys): the cursor row is highlighted and
    // A / Enter pick it. False while it is operated with the mouse only (hover highlight).
    bool palette_selecting = false;
    bool status_up_unmoved = false;  // internal: Up on a status chip found no visible content item
};

// Rects are (x0, y0, x1, y1) in pixels. A zero-area rect means the region is absent.
struct ShellLayout {
    ImVec4 titlebar{};
    ImVec4 nav{};
    ImVec4 content{};
    ImVec4 footer{};
    bool rail_collapsed = false;
    // The centred content column inside `content`: min(content_max_width, content width - 2 x 16 dp) wide,
    // spanning the content region's height.
    ImVec4 column{};
};
// Pure function of size, theme and config; used by both DrawShell and the backdrop bake.
ShellLayout ComputeShellLayout(ImVec2 display_size_px, const Theme& theme, const ShellConfig& config);
// Fills `out` with the fixed panes to bake into the backdrop: the title bar and the status bar (full width,
// rounding 0, Glass::Strong) and, in the Sidebar layout, the rail (Glass::Normal). The tab strip's track is
// drawn by TabStrip and is not baked. Returns the number written (<= max; 0 when out is null).
int ChromeRects(const ShellLayout& layout, const Theme& theme, const ShellConfig& config, ChromeRect* out,
                int max);

struct ShellResult {
    bool play = false;
    bool exit = false;
    bool minimize = false;
    bool toggle_maximize = false;  // the maximize / restore button was clicked
    // Window drag region (the title bar) and the interactive rects inside it, in Dear ImGui display
    // coordinates. Only with ShellConfig::custom_titlebar; otherwise empty.
    ImVec4 drag_rect{};
    std::vector<ImVec4> no_drag_rects;
};

// Draws one frame of the shell. Call between ImGui::NewFrame and ImGui::Render, after motion::NewFrame.
// Game modals are drawn by the caller afterwards so they sit on top.
ShellResult DrawShell(const ShellConfig& config, const PageDesc* pages, int page_count, ShellState& state,
                      const ShellCallbacks& callbacks, const ShellInput& input);

}  // namespace ui_kit
