// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: components. Core tier (Dear ImGui public API + standard library only).
//
// Rules every widget follows:
//  - Sizes come from the active Theme (ui_kit::T()) and are already scaled; callers never pass raw pixels
//    except where a parameter says "px".
//  - Every interactive widget is reachable with D-pad / arrow-key navigation and draws the kit focus ring.
//    Custom widgets are an ImGui::InvisibleButton plus draw-list rendering.
//  - Hover, focus and selection changes animate through ui_kit::motion with ids derived from the widget id.
//  - In Density::Compact (in-game overlay) rows drop their descriptions and use tighter metrics.
//  - Labels are plain UTF-8. Icons are passed as ui_kit::Icon values, never embedded by callers.

#pragma once

#include <cstddef>
#include <cstdint>

#include <imgui.h>

#include "kit_icons.h"
#include "kit_tokens.h"

namespace ui_kit {

enum class Severity : uint8_t { Neutral, Info, Success, Warning, Error };
enum class ButtonKind : uint8_t { Primary, Secondary, Subtle, Danger, Cta };

// Static description of one setting. Tables of these sit next to each panel and double as the search index.
struct SettingMeta {
    const char* id;           // stable key, unique across the app ("display.present_mode")
    const char* label;
    const char* description;  // one line; shown under the label in Comfortable density. May be null.
    const char* keywords;     // extra search terms, space separated. May be null.
    bool advanced = false;    // true: belongs in a collapsible Advanced section
};

// ---- Navigation -------------------------------------------------------------------------------------

struct NavItem {
    const char* label;
    Icon icon = Icon::None;
    const char* group = nullptr;  // caption drawn above the first item of each run of equal groups
    bool attention = false;       // small accent dot (e.g. disc missing, update available)
};

// Vertical navigation rail with a sliding selection indicator. Returns the clicked index or -1.
// width_px < Theme::rail_width collapses to icon-only. Items are skipped by D-pad navigation
// (pages are switched with the shoulder buttons); they remain clickable.
int NavRail(const char* id, const NavItem* items, int count, int selected, float width_px);

// Horizontal tab strip: a centred pill track with a sliding selection pill. Returns the clicked index or -1.
// tab_width_px > 0 makes every tab exactly that wide (the track is sized from it); 0 sizes tabs from the
// widest label and shrinks them to fit the available width.
int TabStrip(const char* id, const NavItem* items, int count, int selected, float tab_width_px = 0.0f);

// ---- Page structure ---------------------------------------------------------------------------------

void PageHeader(const char* title, const char* description, Icon icon = Icon::None);
void SectionHeader(const char* title, const char* subtitle = nullptr);
void Spacer(int space_units = 2);  // leaves exactly Theme::space(space_units) below the previous item

// Card container. BeginCard returns true when the card is visible; call EndCard only when it does
// (same contract as ImGui::BeginChild is NOT used here: EndCard pairs with a true return).
bool BeginCard(const char* id, const char* title = nullptr, Icon icon = Icon::None, float height_px = 0.0f);
void EndCard();

// Collapsible block for rarely used settings. Closed by default; the open state lives in ImGui state storage
// (not persisted to disk). A pending search focus request opens it and it stays open (see kit_search.h).
// Call EndAdvanced only when BeginAdvanced returned true.
// count >= 0 renders the header as "label (count)".
bool BeginAdvanced(const char* id, const char* label = "Advanced", int count = -1);
void EndAdvanced();

// ---- Setting rows -----------------------------------------------------------------------------------

// Lays out label (+ description) on the left and reserves the control column on the right. Between Begin
// and End the caller submits exactly one control; ImGui::SetNextItemWidth is already applied for it.
// Handles the search jump: scrolls into view, takes focus and pulses when the row's id was requested.
void BeginSettingRow(const SettingMeta& meta);
void EndSettingRow();

// One-call rows for the common controls. Each returns true when the value changed this frame.
bool ToggleRow(const SettingMeta& meta, bool* value);
bool ComboRow(const SettingMeta& meta, int* current, const char* const* items, int count);
bool SegmentedRow(const SettingMeta& meta, int* current, const char* const* labels, int count);
bool SliderIntRow(const SettingMeta& meta, int* value, int lo, int hi, const char* format = "%d");
bool SliderFloatRow(const SettingMeta& meta, float* value, float lo, float hi, const char* format = "%.2f");

// Read-only rows. Both are focusable (the row itself takes keyboard / gamepad focus, shows the focus ring,
// scrolls into view and consumes search requests like the other rows) and honour Compact density.
// ValueRow: `value` in secondary text right-aligned in the control column (optional leading icon), cut with an
// ellipsis to the column width; the tooltip shows `tooltip`, or the full value when it was cut.
void ValueRow(const SettingMeta& meta, const char* value, Icon icon = Icon::None, const char* tooltip = nullptr);
// StatusRow: a Badge in the control column.
void StatusRow(const SettingMeta& meta, const char* badge_text, Severity severity);

// Several kit controls in one row's control column (between BeginSettingRow and EndSettingRow): each control
// is placed to the right of the previous one with an 8 dp gap and centred vertically on the row; the group is
// right-aligned like a single control. Supported: Badge, Chip, StatusText, KeyCap, Button, IconButton, Toggle.
void BeginRowControls();
void EndRowControls();
// Call right after a custom item (one the kit did not draw) inside a setting row, so the row's focus wash
// follows it. A row tracks kit controls and its last item by itself; earlier custom items need this call.
void NoteRowItem();

// Row geometry. RowControlWidth: width of the control column the current (inside a row) or next setting row
// uses. CardInnerWidth: content width inside the current card after its padding, or the available width when
// no card is open.
float RowControlWidth();
float CardInnerWidth();

// ---- Controls ---------------------------------------------------------------------------------------

bool Toggle(const char* id, bool* value);  // switch with an animated knob
bool Segmented(const char* id, int* current, const char* const* labels, int count);
bool SliderInt(const char* id, int* value, int lo, int hi, const char* format = "%d");
bool SliderFloat(const char* id, float* value, float lo, float hi, const char* format = "%.2f");
bool Combo(const char* id, int* current, const char* const* items, int count);
// For combos whose items are built on the fly. Use ImGui::Selectable inside; pair EndCombo with a true return.
bool BeginCombo(const char* id, const char* preview);
void EndCombo();

// size_px {0,0} = fit content with the theme's control height. Per component: > 0 is a size in pixels,
// < 0 fills the available width (height) minus that amount, 0 fits the content.
bool Button(const char* label, ButtonKind kind = ButtonKind::Secondary, ImVec2 size_px = ImVec2(0, 0),
            Icon icon = Icon::None);
bool IconButton(const char* id, Icon icon, const char* tooltip = nullptr);
// Size Button would use with size_px {0,0} (same measuring code).
ImVec2 ButtonSize(const char* label, ButtonKind kind = ButtonKind::Secondary, Icon icon = Icon::None);

// Large selectable tile (hardware presets, layout choice). Returns true when clicked.
bool ChoiceCard(const char* id, const char* title, const char* subtitle, Icon icon, bool selected,
                ImVec2 size_px);

bool SearchBox(const char* id, char* buffer, size_t capacity, const char* hint);

// ---- Status -----------------------------------------------------------------------------------------

void Badge(const char* text, Severity severity = Severity::Neutral);  // filled status pill
void Chip(const char* text, Icon icon = Icon::None);                   // quiet outlined pill (facts)
void StatusText(Severity severity, const char* text);                  // icon + coloured single line
// fraction < 0 draws an indeterminate bar. overlay may be null.
void Progress(float fraction, const char* overlay = nullptr, float width_px = 0.0f);

struct InfoBarAction {
    const char* label;
    bool primary = false;
    bool disabled = false;  // drawn muted; cannot be clicked or focused
};
// Banner with title, message and up to three actions. Returns the index of the action clicked this frame,
// or -1. When `dismissed` is non-null a close button is shown and sets it to true. `progress` draws a bar
// along the bottom inside the banner (following its enter animation): >= 0 determinate (0..1), -1
// indeterminate, -2 (default) none. `tooltip` (for long text such as release notes) shows when the title /
// message is hovered, or when the bar or one of its buttons has focus with navigation visible; the text block
// then becomes focusable.
int InfoBar(const char* id, Severity severity, const char* title, const char* message,
            const InfoBarAction* actions, int action_count, bool* dismissed = nullptr, float progress = -2.0f,
            const char* tooltip = nullptr);

// ---- Input hints ------------------------------------------------------------------------------------

enum class PadStyle : uint8_t { Xbox, PlayStation, Nintendo, SteamDeck, Keyboard };
struct Hint {
    const char* button;  // semantic name: "A", "B", "X", "Y", "LB", "RB", "Start", "Back", or a key name
    const char* label;
};
// Row of button glyphs with captions, drawn as vector pills (no image assets). Glyph text follows `style`.
void HintBar(const Hint* hints, int count, PadStyle style);
// Size HintBar would occupy with the current theme and fonts (same layout code), without drawing anything
// or submitting an item; use it to right-align a hint bar.
ImVec2 HintBarSize(const Hint* hints, int count, PadStyle style);
void KeyCap(const char* text);
ImVec2 KeyCapSize(const char* text);  // size KeyCap occupies (same measuring code)

// ---- Text -------------------------------------------------------------------------------------------

void TextBody(const char* text);
void TextSecondary(const char* text);
void TextCaption(const char* text);
void TextTitle(const char* text);
void IconText(Icon icon, const char* text);
void TextWrappedSecondary(const char* text);
void TextWrappedCaption(const char* text);  // caption font, secondary colour, wraps at the available width

// Applies the kit look to ImGui::BeginTable-based content (header, row stripes, padding). Pair the calls.
// On the Software tier the inner border lines are hidden (SDL's software renderer does not draw Dear ImGui's
// thin lines reliably): draw row dividers with TableRowSeparator instead, on both tiers for a uniform look.
void PushTableStyle();
void PopTableStyle();
// 1 px divider through draw::Fill. Inside a table, call it in the first column right after TableNextRow +
// TableNextColumn (before the cell content): it draws along the top of the row across the table width and
// submits nothing. Outside a table it draws across the current card (or available) width at the cursor and
// takes 1 px of layout.
void TableRowSeparator();

// Clears module-static widget layout / splitter state (including ImGui-allocated channel buffers and cached
// ImDrawList pointers). Call right before ImGui::DestroyContext when tearing down a host context.
void ResetWidgets();

}  // namespace ui_kit
