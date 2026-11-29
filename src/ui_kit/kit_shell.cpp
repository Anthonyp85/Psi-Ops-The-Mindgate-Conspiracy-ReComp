// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: shell. Public Dear ImGui API only (no imgui_internal.h); colours and metrics come from
// ui_kit::T(), fonts from the kit font accessors.
//
// Window structure (one frame):
//   "##ui_kit_shell"   full-display root window, no background. Holds the title bar, the navigation (the
//                      tab strip sits in a small fixed child so TabStrip can centre itself in a region of
//                      the right width; the rail is drawn directly), and the status bar.
//     content child    NavFlattened + AlwaysUseWindowPadding scrolling child covering the content region.
//                      Its window padding centres the column and SetNextWindowContentSize pins the content
//                      region to the column width, so widgets lay out in the column while the scrollbar
//                      sits at the region's right edge. NavFlattened puts the content items and the status
//                      bar chips (root items) in one navigation scope: D-pad Down from the last content row
//                      lands on the Save / Exit chips, Up from them returns to the visible content.
//   search results     separate top-level window under the search pill (drawn while the pill is active).
//   quick find         modal popup (dim = ImGuiCol_ModalWindowDimBg = Theme::overlay_scrim).
// Title-bar controls (search pill, chips, Play chip, window buttons) and the tab / rail items are not in
// D-pad order (ImGuiItemFlags_NoNav); Ctrl+F lifts that for the pill on the frame it takes focus.
//
// Every rounded shape goes through draw::Fill / draw::Stroke (or Panel / GlassPane built on them), so the
// Software tier stays on its fast path. Focus-driven washes show only while navigation is visible.

#include "kit_shell.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "kit_draw.h"
#include "kit_fonts.h"
#include "kit_motion.h"

namespace ui_kit {

namespace {

// ---- Metrics (dp) that are not Theme tokens; values from the approved mock --------------------------------
constexpr float kSideMarginDp = 16.0f;        // content column margin to the region edge, each side
constexpr float kNavTopDp = 12.0f;            // tab strip block: gap above the track
constexpr float kNavBottomDp = 6.0f;          // ... and below it
constexpr float kTabDp = 105.0f;              // tab strip region per page
constexpr float kTrackPadDp = 4.0f;           // tab strip track padding at each end
constexpr float kRailCollapseBelowDp = 1100.0f;
constexpr float kRailPadTopDp = 14.0f;
constexpr float kContentTopDp = 10.0f;
constexpr float kContentBottomDp = 24.0f;
constexpr float kBarPadLeftDp = 12.0f;        // title bar and status bar left padding
constexpr float kTitlePadRightDp = 6.0f;
constexpr float kStatusPadRightDp = 12.0f;
constexpr float kGroupGapDp = 12.0f;          // between title-bar groups
constexpr float kChipGapDp = 8.0f;            // between chips of one group
constexpr float kStatusGapDp = 14.0f;         // between status-bar items
constexpr float kTitleGapDp = 6.0f;           // around the separator of the centred title
constexpr float kMarkDp = 16.0f;
constexpr float kSearchWDp = 240.0f;
constexpr float kSearchHDp = 24.0f;
constexpr float kTitleChipHDp = 24.0f;
constexpr float kStatusChipHDp = 22.0f;
constexpr float kWinBtnWDp = 34.0f;
constexpr float kWinBtnHDp = 28.0f;
constexpr float kResultsWDp = 420.0f;
constexpr float kResultRowDp = 44.0f;
constexpr int kMaxResults = 8;
constexpr float kQuickFindWDp = 560.0f;
constexpr float kQuickRowDp = 40.0f;

const char* const kSearchPopupId = "##ui_kit_search_results";
const char* const kQuickFindId = "##ui_kit_quick_find";

// Status-bar hints: gamepad glyphs follow ShellConfig::pad_style; keyboard names pass through HintBar as-is.
const Hint kPadHints[] = {{"LB RB", "Page"}, {"A", "Select"}, {"Back", "Find setting"}, {"Start", "Play"}};
// Ctrl+Tab is not used: holding Ctrl after Tab opens Dear ImGui's own window list (not disableable through
// the public API).
const Hint kKeyHints[] = {{"Ctrl+PgUp PgDn", "Page"}, {"Ctrl+F", "Search"}, {"Enter", "Select"}};
const Hint kQuickPadHints[] = {{"A", "Go"}, {"B", "Close"}, {"LB RB", "Page group"}};
const Hint kQuickKeyHints[] = {{"Enter", "Go"}, {"Esc", "Close"}};

// ---- Small helpers -----------------------------------------------------------------------------------------

inline float Dp(float v) { return T().dp(v); }
inline float Snap(float v) { return std::round(v); }
inline bool HasIcons() { return F().has_icons; }
// Applies the current style alpha (BeginDisabled, content fade) to a raw colour.
inline ImU32 A(ImU32 c) { return MulAlpha(c, ImGui::GetStyle().Alpha); }
inline bool HasArea(const ImVec4& r) { return r.z > r.x && r.w > r.y; }
inline ImVec2 RMin(const ImVec4& r) { return ImVec2(r.x, r.y); }
inline ImVec2 RMax(const ImVec4& r) { return ImVec2(r.z, r.w); }
inline ImVec4 R(float x0, float y0, float x1, float y1) { return ImVec4(x0, y0, x1, y1); }

ImGuiID Salt(ImGuiID id, uint32_t salt) {
    uint32_t h = id ^ (salt * 0x9E3779B9u);
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h ? h : 1u;
}

float TextW(ImFont* f, const char* s) {
    if (!s || !*s) return 0.0f;
    return std::ceil(f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, s).x);
}

// Top of a single text line vertically centred in [y0, y0 + h].
float LineY(float y0, float h, const ImFont* f) { return Snap(y0 + (h - f->FontSize) * 0.5f); }

void Label(ImDrawList* dl, ImFont* f, float x, float y, ImU32 col, const char* s, float max_w) {
    if (!s || !*s || max_w <= 0.0f) return;
    draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(x), Snap(y)), col, s, max_w);
}

const Tone& ToneOf(Severity s) {
    const Theme& t = T();
    switch (s) {
        case Severity::Info: return t.info;
        case Severity::Success: return t.good;
        case Severity::Warning: return t.warn;
        case Severity::Error: return t.bad;
        case Severity::Neutral: break;
    }
    return t.neutral_tone;
}

ImU32 DotColour(Severity s) { return s == Severity::Neutral ? T().text_tertiary : ToneOf(s).fg; }

// `c` composited over the opaque surface_base: popups over content must not let the page show through.
ImU32 OpaqueOverBase(ImU32 c) {
    const float a = float((c >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f;
    return Mix(T().surface_base | IM_COL32_A_MASK, c | IM_COL32_A_MASK, a);
}

// A colour one step away from the focus ring that nothing else in the theme uses. While the page draws, the
// shell's theme copy carries it as focus_ring so the focused item can be found in the content draw list (see
// the end-of-page scrolling in DrawShell): Dear ImGui v1.91.0 has no public accessor for the nav item.
ImU32 FocusProbeColour(const Theme& t) {
    const ImU32 used[] = {t.focus_ring, t.accent, t.accent_bright, t.accent_hover, t.accent_pressed, t.text_primary,
                          t.text_secondary, t.text_on_accent};
    for (ImU32 flip = 1; flip < 64; flip <<= 1) {
        const ImU32 c = (t.focus_ring ^ flip) | IM_COL32_A_MASK;
        bool clash = false;
        for (ImU32 u : used) clash = clash || ((u | IM_COL32_A_MASK) == c);
        if (!clash) return c;
    }
    return t.focus_ring;
}

// Width of a HintBar row (same layout code as HintBar, nothing drawn).
float MeasureHints(const Hint* hints, int count, PadStyle style) {
    return std::ceil(HintBarSize(hints, count, style).x);
}

// Clears the navigation focus so a SetKeyboardFocusHere request made next cannot be cancelled. In v1.91.0 a
// pending request is dropped when the current nav id belongs to another window (content child vs root window)
// and that item is submitted later in the same frame: NavProcessItem refreshes g.NavWindow, and SetNavWindow
// cancels pending requests. Skipped while any popup is open (focusing "no window" would close it).
void ClearNavFocusForRequest() {
    if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) ImGui::SetWindowFocus(nullptr);
}

// Keyboard focus to the next item submitted in the current window.
void FocusNextItemHere() {
    ClearNavFocusForRequest();
    ImGui::SetKeyboardFocusHere();
}

// ---- Chips -------------------------------------------------------------------------------------------------

struct ChipLook {
    ImU32 fill = 0;
    ImU32 fill_hover = 0;
    ImU32 border = 0;
    ImU32 text = 0;
    ImU32 icon = 0;
    ImFont* font = nullptr;
    float pad_x = 10.0f;  // dp
    float icon_dp = 13.0f;
    ImU32 under = 0;  // surface the chip sits on (software tier pre-mix); 0 = the bars' Glass::Strong
};

float ChipWidth(const ChipLook& look, const char* label, bool has_icon) {
    const float tw = TextW(look.font, label);
    const float iw = has_icon ? Dp(look.icon_dp) + (tw > 0.0f ? Dp(6) : 0.0f) : 0.0f;
    return std::ceil(2.0f * Dp(look.pad_x) + iw + tw);
}

// Draws the icon slot of a chip: font glyph, a spinner, or a vector triangle for Play when no icon font.
void ChipIcon(ImDrawList* dl, ImVec2 p, float s, Icon icon, bool spinner, ImU32 col) {
    if (spinner) {
        draw::Spinner(dl, ImVec2(p.x + s * 0.5f, p.y + s * 0.5f), s * 0.38f, std::max(1.5f, Dp(1.5f)), col);
        return;
    }
    if (HasIcons()) {
        draw::IconGlyph(dl, p, s, icon, col);
    } else if (icon == Icon::Play) {
        dl->AddTriangleFilled(ImVec2(p.x + s * 0.25f, p.y + s * 0.15f), ImVec2(p.x + s * 0.25f, p.y + s * 0.85f),
                              ImVec2(p.x + s * 0.85f, p.y + s * 0.5f), col);
    }
}

bool ChipHasIcon(Icon icon, bool spinner) { return spinner || (icon != Icon::None && (HasIcons() || icon == Icon::Play)); }

// Interactive chip at an absolute position. Returns true when pressed. `out_rect` receives its rect.
bool Chip(const char* id, ImVec2 p, float w, float h, const char* label, Icon icon, bool spinner, const ChipLook& look,
          bool enabled, ImVec4* out_rect, bool* out_hovered = nullptr) {
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    p = ImVec2(Snap(p.x), Snap(p.y));
    ImGui::SetCursorScreenPos(p);
    if (!enabled) ImGui::BeginDisabled();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, w), std::max(1.0f, h)));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && enabled;
    const bool act = ImGui::IsItemActive();
    const bool foc = ImGui::IsItemFocused();
    const float hv = motion::Tween(Salt(iid, 1), (hov || act) ? 1.0f : 0.0f, t.dur_fast);
    const ImVec2 b(p.x + w, p.y + h);
    const float r = Dp(t.radius_sm);
    const ImU32 under = look.under ? look.under : t.glass_strong;
    draw::Panel(dl, p, b, r, A(Mix(look.fill, look.fill_hover, hv)), A(look.border), under);
    const bool has_icon = ChipHasIcon(icon, spinner);
    const float isz = Dp(look.icon_dp);
    const float tw = TextW(look.font, label);
    const float content = (has_icon ? isz + (tw > 0.0f ? Dp(6) : 0.0f) : 0.0f) + tw;
    float x = p.x + std::max(Dp(4), (w - content) * 0.5f);
    if (has_icon) {
        ChipIcon(dl, ImVec2(Snap(x), Snap(p.y + (h - isz) * 0.5f)), isz, icon, spinner, A(look.icon));
        x += isz + Dp(6);
    }
    if (tw > 0.0f) Label(dl, look.font, x, LineY(p.y, h, look.font), A(look.text), label, b.x - Dp(4) - x);
    if (foc) draw::FocusRing(dl, p, b, r);
    if (!enabled) ImGui::EndDisabled();
    if (out_rect) *out_rect = R(p.x, p.y, b.x, b.y);
    if (out_hovered) *out_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    return pressed && enabled;
}

enum class WinGlyph { Minimize, Maximize, Restore, Close };

// Minimize / maximize / close: 34 x 28 transparent buttons with a hover wash.
bool WindowButton(const char* id, ImVec2 p, WinGlyph glyph, ImVec4* out_rect) {
    const bool danger = glyph == WinGlyph::Close;
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    p = ImVec2(Snap(p.x), Snap(p.y));
    const ImVec2 sz(Dp(kWinBtnWDp), Dp(kWinBtnHDp));
    ImGui::SetCursorScreenPos(p);
    const bool pressed = ImGui::InvisibleButton(id, sz);
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    const float hv = motion::Tween(Salt(iid, 1), (hov || act) ? 1.0f : 0.0f, t.dur_fast);
    const ImVec2 b(p.x + sz.x, p.y + sz.y);
    if (hv > 0.001f) {
        const ImU32 fill = danger ? MulAlpha(t.bad.bg, 2.6f) : t.raised_hover;
        draw::Fill(dl, p, b, Dp(t.radius_sm), A(MulAlpha(fill, hv)), t.glass_strong);
    }
    const ImU32 col = A(Mix(t.text_secondary, danger ? t.bad.fg : t.text_primary, hv));
    const float s = Dp(14);
    const ImVec2 ip(Snap(p.x + (sz.x - s) * 0.5f), Snap(p.y + (sz.y - s) * 0.5f));
    const float th = std::max(1.0f, std::round(Dp(1.25f)));
    if (glyph == WinGlyph::Maximize || glyph == WinGlyph::Restore) {
        // Drawn, not from the icon font: a square, or two overlapping squares for "restore".
        const float r = Dp(1.5f);
        const float half = th * 0.5f;
        auto box = [&](float x0, float y0, float x1, float y1) {
            dl->AddRect(ImVec2(Snap(ip.x + s * x0) + half, Snap(ip.y + s * y0) + half),
                        ImVec2(Snap(ip.x + s * x1) - half, Snap(ip.y + s * y1) - half), col, r, 0, th);
        };
        if (glyph == WinGlyph::Maximize) {
            box(0.14f, 0.14f, 0.86f, 0.86f);
        } else {
            // Back square: only its top and right edges show behind the front one.
            const ImVec2 a(Snap(ip.x + s * 0.34f) + half, Snap(ip.y + s * 0.10f) + half);
            const ImVec2 b(Snap(ip.x + s * 0.90f) - half, Snap(ip.y + s * 0.66f) - half);
            dl->AddLine(a, ImVec2(b.x, a.y), col, th);
            dl->AddLine(ImVec2(b.x, a.y), b, col, th);
            box(0.10f, 0.30f, 0.70f, 0.90f);
        }
    } else if (HasIcons()) {
        draw::IconGlyph(dl, ip, s, glyph == WinGlyph::Close ? Icon::Close : Icon::Minimize, col);
    } else if (glyph == WinGlyph::Close) {
        dl->AddLine(ImVec2(ip.x + s * 0.2f, ip.y + s * 0.2f), ImVec2(ip.x + s * 0.8f, ip.y + s * 0.8f), col, th);
        dl->AddLine(ImVec2(ip.x + s * 0.8f, ip.y + s * 0.2f), ImVec2(ip.x + s * 0.2f, ip.y + s * 0.8f), col, th);
    } else {
        dl->AddLine(ImVec2(ip.x + s * 0.18f, ip.y + s * 0.5f), ImVec2(ip.x + s * 0.82f, ip.y + s * 0.5f), col, th);
    }
    if (out_rect) *out_rect = R(p.x, p.y, b.x, b.y);
    return pressed;
}

// ---- Index and page switching ------------------------------------------------------------------------------

uint64_t IndexSignature(const PageDesc* pages, int count) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8)) & 0xFFu;
            h *= 1099511628211ull;
        }
    };
    mix(uint64_t(count));
    for (int i = 0; i < count; ++i) {
        mix(uint64_t(reinterpret_cast<uintptr_t>(pages[i].settings)));
        mix(uint64_t(uint32_t(pages[i].settings_count)));
        mix(uint64_t(reinterpret_cast<uintptr_t>(pages[i].title)));
    }
    return h;
}

void EnsureIndex(ShellState& s, const PageDesc* pages, int count) {
    const uint64_t sig = IndexSignature(pages, count);
    if (s.index_built && s.index_signature == sig) return;
    s.index.Clear();
    for (int i = 0; i < count; ++i) s.index.AddPage(i, pages[i].title, pages[i].settings, pages[i].settings_count);
    s.index_built = true;
    s.index_signature = sig;
    ++s.index_builds;
}

void SwitchPage(ShellState& s, const ShellCallbacks& cb, int count, int to) {
    if (count <= 0) return;
    to = std::clamp(to, 0, count - 1);
    if (to == s.active) return;
    const int from = s.active;
    s.active = to;
    if (cb.on_page_changed) cb.on_page_changed(from, to);
}

// Search result or quick-find pick: switch to the entry's page now and hand the row its focus request.
void PickEntry(ShellState& s, const ShellCallbacks& cb, int count, const SearchEntry& e) {
    SwitchPage(s, cb, count, e.page_index);
    if (e.meta && e.meta->id) RequestSettingFocus(e.meta->id);
}

// ---- Search results window ---------------------------------------------------------------------------------

// Draws the results list under the pill. Returns the index picked with the mouse, or -1.
int DrawSearchResults(const ImVec4& pill, const std::vector<const SearchEntry*>& results, int cursor) {
    const Theme& t = T();
    ImFont* fb = FontBody();
    ImFont* fc = FontCaption();
    const float pad = Dp(6);
    const float row_h = Dp(kResultRowDp);
    const int rows = std::max(1, int(results.size()));
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float w = std::min(Dp(kResultsWDp), std::max(Dp(120), disp.x - pill.x - Dp(8)));
    const float h = 2.0f * pad + float(rows) * row_h;
    const ImVec2 pos(Snap(pill.x), Snap(pill.w + Dp(6)));

    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoScrollWithMouse;
    const bool open = ImGui::Begin(kSearchPopupId, nullptr, flags);
    ImGui::PopStyleVar(3);
    int picked = -1;
    if (open) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 a = pos, b(pos.x + w, pos.y + h);
        const ImU32 panel = OpaqueOverBase(t.glass_strong);
        draw::Panel(dl, a, b, Dp(t.radius_md), panel, t.border_strong, panel);
        const bool win_hovered = ImGui::IsWindowHovered();
        if (results.empty()) {
            Label(dl, fb, a.x + Dp(14), LineY(a.y + pad, row_h, fb), t.text_tertiary, "No matching settings",
                  w - Dp(28));
        }
        for (int i = 0; i < int(results.size()); ++i) {
            const SearchEntry& e = *results[size_t(i)];
            const ImVec2 ra(a.x + pad, a.y + pad + float(i) * row_h), rb(b.x - pad, ra.y + row_h);
            const bool hov = win_hovered && ImGui::IsMouseHoveringRect(ra, rb);
            // The cursor follows Up / Down typed into the pill (a selection, not navigation focus).
            if (i == cursor || hov) {
                draw::Fill(dl, ra, rb, Dp(t.radius_sm), i == cursor ? t.accent_subtle : t.glass_subtle, panel);
            }
            if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) picked = i;
            const float block = fb->FontSize + Dp(2) + fc->FontSize;
            const float y = Snap(ra.y + (row_h - block) * 0.5f);
            const float tx = ra.x + Dp(10);
            Label(dl, fb, tx, y, t.text_primary, e.meta && e.meta->label ? e.meta->label : "", rb.x - Dp(10) - tx);
            Label(dl, fc, tx, y + fb->FontSize + Dp(2), t.text_secondary, e.page_title, rb.x - Dp(10) - tx);
        }
    }
    ImGui::End();
    return picked;
}

// ---- Quick find (gamepad) ----------------------------------------------------------------------------------

void DrawQuickFind(const ShellConfig& config, ShellState& state, const ShellCallbacks& cb, int page_count,
                   const ShellInput& input) {
    const Theme& t = T();
    ImGuiIO& io = ImGui::GetIO();
    if (state.palette_open && !ImGui::IsPopupOpen(kQuickFindId)) ImGui::OpenPopup(kQuickFindId);
    if (!ImGui::IsPopupOpen(kQuickFindId)) return;

    const int count = state.index.Count();
    state.palette_cursor = count > 0 ? std::clamp(state.palette_cursor, 0, count - 1) : 0;

    const ImVec2 disp = io.DisplaySize;
    const float w = Snap(std::min(Dp(kQuickFindWDp), disp.x - 2.0f * Dp(kSideMarginDp)));
    const float h = Snap(std::max(Dp(200), std::min(disp.y * 0.7f, disp.y - 2.0f * Dp(kSideMarginDp))));
    ImGui::SetNextWindowPos(ImVec2(Snap((disp.x - w) * 0.5f), Snap((disp.y - h) * 0.5f)));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    // Dear ImGui's own modal dim fades in over its io.DeltaTime clock; the shell draws a fixed scrim instead.
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 0));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    const bool open = ImGui::BeginPopupModal(kQuickFindId, nullptr, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    if (!open) {
        state.palette_open = false;
        return;
    }
    const bool appearing = ImGui::IsWindowAppearing();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetWindowPos();
    const ImVec2 p1(p0.x + w, p0.y + h);
    dl->PushClipRect(ImVec2(0.0f, 0.0f), disp, false);
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), disp, t.overlay_scrim);
    dl->PopClipRect();
    const ImU32 panel = OpaqueOverBase(t.glass_strong);
    draw::Panel(dl, p0, p1, Dp(t.radius_lg), panel, t.border_strong, panel);

    ImFont* fs = FontStrong();
    ImFont* fcs = FontCaptionStrong();
    ImFont* fb = FontBody();
    ImFont* fc = FontCaption();
    const float pad = Dp(16);
    const float head_h = Dp(48);
    const float foot_h = Dp(40);
    Label(dl, fs, p0.x + pad, LineY(p0.y, head_h, fs), t.text_primary,
          config.quick_find_title ? config.quick_find_title : "", w - 2.0f * pad);
    dl->AddRectFilled(ImVec2(p0.x + Dp(1), p0.y + head_h - 1.0f), ImVec2(p1.x - Dp(1), p0.y + head_h), t.divider);
    dl->AddRectFilled(ImVec2(p0.x + Dp(1), p1.y - foot_h), ImVec2(p1.x - Dp(1), p1.y - foot_h + 1.0f), t.divider);

    // The cursor is an explicit list selection: highlighted and picked by A / Enter as soon as the list is
    // opened or used without the pointer (palette_selecting); with the pointer alone hover is enough.
    if (io.NavVisible) state.palette_selecting = true;
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID refocus_key = ImGui::GetID("##ui_kit_qf_refocus");
    int focus_to = appearing ? state.palette_cursor : st->GetInt(refocus_key, -1);
    st->SetInt(refocus_key, -1);

    // L1 / R1 jump to the first row of the previous / next page group (wrapping).
    if (count > 0 && (input.page_next || input.page_prev)) {
        const int cur_page = state.index.At(state.palette_cursor).page_index;
        int target = -1;
        if (input.page_next) {
            for (int i = state.palette_cursor + 1; i < count; ++i) {
                if (state.index.At(i).page_index != cur_page) {
                    target = i;
                    break;
                }
            }
            if (target < 0) target = 0;
        } else {
            int group_start = state.palette_cursor;
            while (group_start > 0 && state.index.At(group_start - 1).page_index == cur_page) --group_start;
            if (group_start > 0) {
                const int prev_page = state.index.At(group_start - 1).page_index;
                target = group_start - 1;
                while (target > 0 && state.index.At(target - 1).page_index == prev_page) --target;
            } else {
                const int last_page = state.index.At(count - 1).page_index;
                target = count - 1;
                while (target > 0 && state.index.At(target - 1).page_index == last_page) --target;
            }
        }
        state.palette_cursor = target;
        focus_to = target;
    }

    int picked = -1;
    const float list_x = p0.x + Dp(8);
    const float list_w = w - Dp(16);
    ImGui::SetCursorScreenPos(ImVec2(list_x, p0.y + head_h + Dp(4)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, Dp(2)));
    if (ImGui::BeginChild("##ui_kit_qf_list", ImVec2(list_w, h - head_h - foot_h - Dp(8)), ImGuiChildFlags_NavFlattened,
                          ImGuiWindowFlags_NoBackground)) {
        ImDrawList* ldl = ImGui::GetWindowDrawList();
        const float row_w = ImGui::GetContentRegionAvail().x;
        if (count == 0) {
            const ImVec2 c = ImGui::GetCursorScreenPos();
            Label(ldl, fb, c.x + Dp(8), c.y + Dp(8), t.text_tertiary, "No searchable settings", row_w - Dp(16));
            ImGui::Dummy(ImVec2(row_w, Dp(32)));
        }
        int last_page = -1;
        for (int i = 0; i < count; ++i) {
            const SearchEntry& e = state.index.At(i);
            if (e.page_index != last_page) {
                last_page = e.page_index;
                const ImVec2 c = ImGui::GetCursorScreenPos();
                const float cap_h = Dp(i == 0 ? 22 : 30);
                Label(ldl, fcs, c.x + Dp(8), c.y + cap_h - fcs->FontSize - Dp(4), t.text_tertiary, e.page_title,
                      row_w - Dp(16));
                ImGui::Dummy(ImVec2(row_w, cap_h));
            }
            ImGui::PushID(i);
            if (i == focus_to) ImGui::SetKeyboardFocusHere();
            const ImVec2 a = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##qf", ImVec2(row_w, Dp(kQuickRowDp)))) picked = i;
            const bool foc = ImGui::IsItemFocused();
            const bool hov = ImGui::IsItemHovered();
            // Navigation focus drives the cursor, except on a frame that moves it by request (the old row is
            // still focused until the request resolves next frame).
            if (foc && focus_to < 0) state.palette_cursor = i;
            // Pointer movement over a row moves the cursor there; the D-pad continues from it.
            if (hov && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) && state.palette_cursor != i) {
                state.palette_cursor = i;
                st->SetInt(refocus_key, i);
            }
            const ImVec2 b(a.x + row_w, a.y + Dp(kQuickRowDp));
            const bool cur = i == state.palette_cursor && state.palette_selecting;
            if (cur || hov) draw::Fill(ldl, a, b, Dp(t.radius_sm), cur ? t.accent_subtle : t.glass_subtle, panel);
            const char* desc = e.meta && e.meta->description ? e.meta->description : "";
            const float block = fb->FontSize + (*desc ? Dp(1) + fc->FontSize : 0.0f);
            const float y = Snap(a.y + (Dp(kQuickRowDp) - block) * 0.5f);
            Label(ldl, fb, a.x + Dp(10), y, t.text_primary, e.meta && e.meta->label ? e.meta->label : "", row_w - Dp(20));
            if (*desc) Label(ldl, fc, a.x + Dp(10), y + fb->FontSize + Dp(1), t.text_tertiary, desc, row_w - Dp(20));
            if (foc) draw::FocusRing(ldl, ImVec2(a.x + Dp(3), a.y + Dp(1)), ImVec2(b.x - Dp(3), b.y - Dp(1)), Dp(t.radius_sm));
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    const bool pad_hints = input.has_gamepad;
    const Hint* hints = pad_hints ? kQuickPadHints : kQuickKeyHints;
    const int hint_n = pad_hints ? int(sizeof(kQuickPadHints) / sizeof(kQuickPadHints[0]))
                                 : int(sizeof(kQuickKeyHints) / sizeof(kQuickKeyHints[0]));
    const PadStyle style = pad_hints ? config.pad_style : PadStyle::Keyboard;
    const float hint_w = MeasureHints(hints, hint_n, style);
    ImGui::SetCursorScreenPos(ImVec2(Snap(p1.x - pad - hint_w), LineY(p1.y - foot_h, foot_h, fc) - Dp(3)));
    HintBar(hints, hint_n, style);

    // A / Enter fall back to the highlighted cursor row when no row reported a press this frame.
    const bool confirm = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                         ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    if (picked < 0 && confirm && count > 0 && !appearing && state.palette_selecting) picked = state.palette_cursor;
    bool close = !state.palette_open || input.modal_blocking;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) close = true;
    if (picked >= 0 && picked < count) {
        state.palette_cursor = picked;
        PickEntry(state, cb, page_count, state.index.At(picked));
        close = true;
    }
    if (close) {
        state.palette_open = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---- Centred title -----------------------------------------------------------------------------------------

// "<brand> - <page>" centred on the bar; falls back to the short title, then the page title, then nothing,
// whichever first fits between the left and right clusters.
void DrawCentreTitle(ImDrawList* dl, const ImVec4& bar, float left_limit, float right_limit, const GameBrand* brand,
                     const char* page_title) {
    const Theme& t = T();
    ImFont* fs = FontStrong();
    ImFont* fb = FontBody();
    const char* sep = (fb && fb->FindGlyphNoFallback(ImWchar(0x2014))) ? "\xE2\x80\x94" : "-";
    const char* page = page_title ? page_title : "";
    const char* candidates[3] = {brand ? brand->title : nullptr, brand ? brand->short_title : nullptr, nullptr};
    const float gap = Dp(kTitleGapDp);
    const float h = bar.w - bar.y;
    for (int k = 0; k < 3; ++k) {
        const char* b = candidates[k];
        if (k < 2 && (!b || !*b)) continue;
        const bool has_b = b && *b;
        const bool has_p = *page != '\0';
        if (!has_b && !has_p) return;
        const float bw = has_b ? TextW(fs, b) : 0.0f;
        const float sw = (has_b && has_p) ? gap + TextW(fb, sep) + gap : 0.0f;
        const float pw = has_p ? TextW(fb, page) : 0.0f;
        const float tw = bw + sw + pw;
        const float x = Snap((bar.x + bar.z - tw) * 0.5f);
        if (x < left_limit || x + tw > right_limit) continue;
        float cx = x;
        if (has_b) {
            dl->AddText(fs, fs->FontSize, ImVec2(cx, LineY(bar.y, h, fs)), t.text_primary, b);
            cx += bw;
        }
        if (has_b && has_p) {
            dl->AddText(fb, fb->FontSize, ImVec2(cx + gap, LineY(bar.y, h, fb)), t.text_tertiary, sep);
            cx += sw;
        }
        if (has_p) dl->AddText(fb, fb->FontSize, ImVec2(cx, LineY(bar.y, h, fb)), t.text_secondary, page);
        return;
    }
}

}  // namespace

// =============================================================================================================
// Layout

ShellLayout ComputeShellLayout(ImVec2 display_size_px, const Theme& t, const ShellConfig& config) {
    ShellLayout L{};
    const float W = std::floor(std::max(0.0f, display_size_px.x));
    const float H = std::floor(std::max(0.0f, display_size_px.y));
    if (W <= 0.0f || H <= 0.0f) return L;
    const float th = std::min(H, t.dp(t.titlebar_height));
    const float fh = std::min(H - th, t.dp(t.footer_height));
    const float y0 = th, y1 = H - fh;
    L.titlebar = R(0.0f, 0.0f, W, th);
    L.footer = R(0.0f, y1, W, H);
    if (config.layout == NavLayout::Sidebar) {
        L.rail_collapsed = W < t.dp(kRailCollapseBelowDp);
        const float rw = std::min(W, t.dp(L.rail_collapsed ? t.rail_collapsed_width : t.rail_width));
        L.nav = R(0.0f, y0, rw, y1);
        L.content = R(rw, y0, W, y1);
    } else {
        const float nh = std::min(y1 - y0, t.dp(kNavTopDp) + t.dp(t.tabstrip_height) + t.dp(kNavBottomDp));
        L.nav = R(0.0f, y0, W, y0 + nh);
        L.content = R(0.0f, y0 + nh, W, y1);
    }
    const float cw = L.content.z - L.content.x;
    const float col = std::max(0.0f, std::min(t.dp(t.content_max_width), cw - 2.0f * t.dp(kSideMarginDp)));
    const float cx = L.content.x + std::floor((cw - col) * 0.5f);
    L.column = R(cx, L.content.y, cx + col, L.content.w);
    return L;
}

int ChromeRects(const ShellLayout& layout, const Theme& theme, const ShellConfig& config, ChromeRect* out, int max) {
    (void)theme;
    int n = 0;
    auto add = [&](const ImVec4& r, draw::Glass glass) {
        if (!out || n >= max || !HasArea(r)) return;
        ChromeRect c;
        c.a = RMin(r);
        c.b = RMax(r);
        c.rounding = 0.0f;
        c.glass = glass;
        c.shadow = false;
        c.border = true;
        out[n++] = c;
    };
    add(layout.titlebar, draw::Glass::Strong);
    if (config.layout == NavLayout::Sidebar) add(layout.nav, draw::Glass::Normal);
    add(layout.footer, draw::Glass::Strong);
    return n;
}

// =============================================================================================================
// Shell

ShellResult DrawShell(const ShellConfig& config, const PageDesc* pages, int page_count, ShellState& state,
                      const ShellCallbacks& cb, const ShellInput& input) {
    ShellResult res;
    const Theme& t = T();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 disp = io.DisplaySize;
    if (!pages) page_count = 0;
    page_count = std::max(0, page_count);
    SearchNewFrame();
    if (disp.x <= 0.0f || disp.y <= 0.0f) return res;

    const ShellLayout L = ComputeShellLayout(disp, t, config);
    const GameBrand* brand = config.brand;
    const bool blocked = input.modal_blocking;
    const bool can_play = !cb.can_play || cb.can_play();
    const bool dirty = cb.is_dirty && cb.is_dirty();

    EnsureIndex(state, pages, page_count);

    // ---- Page state: requests, cycling, Start, quick-find toggle -------------------------------------------
    state.active = page_count > 0 ? std::clamp(state.active, 0, page_count - 1) : 0;
    if (state.requested >= 0) {
        SwitchPage(state, cb, page_count, state.requested);
        state.requested = -1;
    }
    if (blocked) state.palette_open = false;
    // Page switched by gamepad or keyboard this frame: focus follows to the new page's first item. Pointer
    // switches move focus only while navigation is visible (otherwise the first row would show a focus wash).
    bool nav_switch = false;
    if (!blocked && !state.palette_open && page_count > 1) {
        int dir = 0;
        if (input.page_prev) --dir;
        if (input.page_next) ++dir;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) --dir;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) ++dir;
        if (dir != 0) {
            SwitchPage(state, cb, page_count, ((state.active + dir) % page_count + page_count) % page_count);
            nav_switch = true;
        }
    }
    if (!blocked && !state.palette_open && input.start && can_play) res.play = true;
    if (!blocked && input.back) {
        state.palette_open = !state.palette_open;
        if (state.palette_open) {
            // Opened with the controller: the first row is selected and A picks it right away.
            state.palette_cursor = 0;
            state.palette_selecting = true;
        }
    }
    if (!state.palette_open) state.palette_selecting = false;

    // ---- Root window ---------------------------------------------------------------------------------------
    // Navigation must never be left without a window (a focus request that found no item, a click that
    // focused nothing): gamepad input does nothing then. Refocus the shell in that case.
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        ImGui::SetNextWindowFocus();
    }
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(disp);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    const ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::Begin("##ui_kit_shell", nullptr, root_flags);
    ImGui::PopStyleVar(3);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Backdrop and fixed panes.
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    if (config.backdrop && config.backdrop->Valid()) {
        bg->AddImage(config.backdrop->id, ImVec2(0.0f, 0.0f), disp);
    } else {
        bg->AddRectFilled(ImVec2(0.0f, 0.0f), disp, t.surface_base);
    }
    if (!config.chrome_baked) {
        ChromeRect panes[4];
        const int n = ChromeRects(L, t, config, panes, 4);
        for (int i = 0; i < n; ++i) draw::GlassPane(dl, panes[i].a, panes[i].b, panes[i].rounding, panes[i].glass);
    }

    // ---- Title bar -----------------------------------------------------------------------------------------
    const ImVec4& tb = L.titlebar;
    const float tb_h = tb.w - tb.y;
    const float tb_cy = tb.y + tb_h * 0.5f;
    std::vector<ImVec4> no_drag;
    float left_end = tb.x + Dp(kBarPadLeftDp);
    {
        // Brand mark: a ring with a centre dot.
        const float m = Dp(kMarkDp);
        const ImVec2 c(left_end + m * 0.5f, Snap(tb_cy));
        const float th = std::max(1.0f, Dp(1.5f));
        const float ro = Snap(m * 0.34f), ri = std::max(2.0f, Snap(m * 0.13f));
        if (t.tier == RenderTier::Software) {
            // The software Stroke is a staircase that reads as a square at this size; a disc with an opaque
            // bar-coloured hole (glass_strong is opaque on this tier) keeps the ring round on the fast path.
            const float rh = std::max(1.0f, ro - th);
            draw::Fill(dl, ImVec2(c.x - ro, c.y - ro), ImVec2(c.x + ro, c.y + ro), ro, t.accent_bright, t.glass_strong);
            draw::Fill(dl, ImVec2(c.x - rh, c.y - rh), ImVec2(c.x + rh, c.y + rh), rh, t.glass_strong, t.glass_strong);
        } else {
            draw::Stroke(dl, ImVec2(c.x - ro, c.y - ro), ImVec2(c.x + ro, c.y + ro), ro, t.accent_bright, th, t.glass_strong);
        }
        draw::Fill(dl, ImVec2(c.x - ri, c.y - ri), ImVec2(c.x + ri, c.y + ri), ri, t.accent_bright, t.glass_strong);
        left_end += m;
    }

    // Search pill.
    std::vector<const SearchEntry*> results;
    ImVec4 pill{};
    bool show_results = false;
    if (config.show_search) {
        ImFont* fc = FontCaption();
        const float pw = Dp(kSearchWDp), ph = Dp(kSearchHDp);
        const float px = left_end + Dp(kGroupGapDp);
        const float py = Snap(tb_cy - ph * 0.5f);
        pill = R(px, py, px + pw, py + ph);
        const bool want_focus = !blocked && !state.palette_open && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F);
        // The pill is NoNav (not in D-pad order) except while a Ctrl+F focus request is in flight: the request
        // resolves next frame and the activation the frame after, and both need the item to be navigable.
        ImGuiStorage* st = ImGui::GetStateStorage();
        const ImGuiID pending_key = ImGui::GetID("##ui_kit_search_focus_pending");
        int pending = st->GetInt(pending_key, 0);
        if (want_focus) pending = 4;
        const bool navigable = pending > 0;
        ImGui::SetCursorScreenPos(ImVec2(px, py));
        ImGui::PushFont(fc);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(ImGui::GetStyle().FramePadding.x, std::max(0.0f, std::floor((ph - fc->FontSize) * 0.5f))));
        if (!navigable) ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        if (blocked) ImGui::BeginDisabled();
        if (want_focus) FocusNextItemHere();
        ImGui::SetNextItemWidth(pw);
        const bool changed = SearchBox("##ui_kit_search", state.search, sizeof(state.search),
                                       config.search_hint ? config.search_hint : "");
        const bool active = ImGui::IsItemActive();
        const bool deactivated = ImGui::IsItemDeactivated();
        if (active) {
            // Up / Down drive the results list, not navigation.
            ImGui::SetItemKeyOwner(ImGuiKey_UpArrow);
            ImGui::SetItemKeyOwner(ImGuiKey_DownArrow);
        }
        if (blocked) ImGui::EndDisabled();
        if (!navigable) ImGui::PopItemFlag();
        st->SetInt(pending_key, active ? 0 : std::max(0, pending - 1));
        ImGui::PopStyleVar();
        ImGui::PopFont();
        if (state.search[0] == '\0' && !active) {
            const char* key = "Ctrl+F";
            const float kw = TextW(fc, key);
            dl->AddText(fc, fc->FontSize, ImVec2(Snap(pill.z - Dp(10) - kw), LineY(py, ph, fc)), t.text_tertiary, key);
        }
        no_drag.push_back(pill);
        left_end = pill.z;
        state.search_focused = active;

        if (changed) state.search_cursor = 0;
        if (!blocked && state.search[0] != '\0') {
            state.index.Query(state.search, results, kMaxResults);
            const int n = int(results.size());
            state.search_cursor = n > 0 ? std::clamp(state.search_cursor, 0, n - 1) : 0;
            if (active && n > 0) {
                if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) state.search_cursor = (state.search_cursor + 1) % n;
                if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) state.search_cursor = (state.search_cursor + n - 1) % n;
            }
            const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
            if ((active || deactivated) && enter && n > 0) {
                PickEntry(state, cb, page_count, *results[size_t(state.search_cursor)]);
                state.search[0] = '\0';
                state.search_cursor = 0;
                results.clear();
            } else if (deactivated && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                state.search[0] = '\0';
                state.search_cursor = 0;
                results.clear();
            } else {
                // Shown while the pill is active, on the frame it lost focus to a click (so the click can land
                // on a result), and while the pointer is over the list.
                const float list_h = 2.0f * Dp(6) + float(std::max(1, n)) * Dp(kResultRowDp);
                const ImVec2 la(pill.x, pill.w + Dp(6)), lb(pill.x + Dp(kResultsWDp), pill.w + Dp(6) + list_h);
                show_results = active || deactivated || ImGui::IsMouseHoveringRect(la, lb, false);
            }
        }
        if (show_results) {
            const int picked = DrawSearchResults(pill, results, state.search_cursor);
            if (picked >= 0) {
                PickEntry(state, cb, page_count, *results[size_t(picked)]);
                state.search[0] = '\0';
                state.search_cursor = 0;
            }
        }
    }

    // Right cluster, laid out from the right edge.
    float right_start = tb.z - Dp(kTitlePadRightDp);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (config.show_window_buttons) {
        const float bw = Dp(kWinBtnWDp);
        const float by = Snap(tb_cy - Dp(kWinBtnHDp) * 0.5f);
        ImVec4 r_close{}, r_max{}, r_min{};
        float bx = right_start - bw;
        if (WindowButton("##ui_kit_close", ImVec2(bx, by), WinGlyph::Close, &r_close)) res.exit = true;
        no_drag.push_back(r_close);
        if (config.show_maximize_button) {
            bx -= bw;
            const WinGlyph g = input.window_maximized ? WinGlyph::Restore : WinGlyph::Maximize;
            if (WindowButton("##ui_kit_maximize", ImVec2(bx, by), g, &r_max)) res.toggle_maximize = true;
            no_drag.push_back(r_max);
        }
        bx -= bw;
        if (WindowButton("##ui_kit_minimize", ImVec2(bx, by), WinGlyph::Minimize, &r_min)) res.minimize = true;
        no_drag.push_back(r_min);
        right_start = bx - Dp(kGroupGapDp);
    }
    {
        const float ch = Dp(kTitleChipHDp);
        const float cy = Snap(tb_cy - ch * 0.5f);
        float x = right_start;
        bool any = false;
        if (config.titlebar_play_chip) {
            ChipLook look;
            look.font = FontCaptionStrong();
            look.pad_x = 12.0f;
            look.icon_dp = 12.0f;
            const bool ready = can_play;
            if (ready) {
                look.fill = t.accent_subtle;
                look.fill_hover = MulAlpha(t.accent_subtle, 1.8f);
                look.border = t.accent;
                look.text = t.text_primary;
                look.icon = t.accent_bright;
            } else {
                look.fill = t.warn.bg;
                look.fill_hover = MulAlpha(t.warn.bg, 1.6f);
                look.border = t.warn.border;
                look.text = t.text_secondary;
                look.icon = t.warn.fg;
            }
            const char* label = config.play_label ? config.play_label : "";
            const float w = ChipWidth(look, label, ChipHasIcon(Icon::Play, false));
            x -= w;
            ImVec4 r{};
            bool hovered = false;
            const bool clickable = (ready || config.allow_play_when_blocked) && !blocked;
            if (Chip("##ui_kit_play", ImVec2(x, cy), w, ch, label, Icon::Play, false, look, !blocked, &r, &hovered) &&
                clickable) {
                res.play = true;
            }
            if (!blocked && !ready && hovered && cb.play_blocked_reason) {
                if (const char* why = cb.play_blocked_reason(); why && *why) ImGui::SetTooltip("%s", why);
            }
            no_drag.push_back(r);
            any = true;
        }
        std::vector<TitleChip> chips;
        if (cb.collect_title_chips) cb.collect_title_chips(chips);
        for (int i = int(chips.size()) - 1; i >= 0; --i) {
            const TitleChip& c = chips[size_t(i)];
            ChipLook look;
            look.font = FontCaption();
            look.fill = t.raised;
            look.fill_hover = t.raised_hover;
            if (c.severity == Severity::Neutral) {
                look.border = t.border;
                look.icon = t.text_secondary;
            } else {
                look.border = ToneOf(c.severity).border;
                look.icon = ToneOf(c.severity).fg;
            }
            look.text = t.text_secondary;
            const float w = ChipWidth(look, c.label.c_str(), ChipHasIcon(c.icon, c.busy));
            if (any) x -= Dp(kChipGapDp);
            x -= w;
            ImGui::PushID(i);
            ImVec4 r{};
            const bool chip_enabled = c.enabled && !blocked;
            if (Chip("##ui_kit_chip", ImVec2(x, cy), w, ch, c.label.c_str(), c.icon, c.busy, look, chip_enabled, &r) &&
                c.on_click) {
                c.on_click();
            }
            ImGui::PopID();
            no_drag.push_back(r);
            any = true;
        }
        if (any) right_start = x;
    }
    ImGui::PopItemFlag();

    // ---- Navigation ----------------------------------------------------------------------------------------
    if (page_count > 0 && HasArea(L.nav)) {
        const bool sidebar = config.layout == NavLayout::Sidebar;
        std::vector<NavItem> items(size_t(page_count), NavItem{"", Icon::None, nullptr, false});
        for (int i = 0; i < page_count; ++i) {
            NavItem& it = items[size_t(i)];
            it.label = pages[i].title ? pages[i].title : "";
            it.icon = sidebar ? pages[i].icon : Icon::None;  // tabs show icons only when collapsed (below)
            it.group = pages[i].group;
            it.attention = pages[i].attention && pages[i].attention();
        }
        int clicked = -1;
        if (sidebar) {
            ImGui::SetCursorScreenPos(ImVec2(L.nav.x, L.nav.y + Dp(kRailPadTopDp)));
            clicked = NavRail("##ui_kit_rail", items.data(), page_count, state.active, L.nav.z - L.nav.x);
        } else {
            const float W = L.nav.z - L.nav.x;
            // 105 dp per tab plus the track padding, shrunk evenly when the window is narrower; the child region
            // and the track then have exactly the same width.
            const float track_pad = 2.0f * Dp(kTrackPadDp);
            const float avail = std::max(1.0f, W - 2.0f * Dp(kSideMarginDp));
            const float tab_w = std::max(1.0f, std::min(Dp(kTabDp), std::floor((avail - track_pad) / float(page_count))));
            const float region = float(page_count) * tab_w + track_pad;
            // Collapse to icons when the labels cannot fit (TabStrip would otherwise ellipsize them).
            ImFont* fs = FontStrong();
            float widest = 0.0f;
            for (const NavItem& it : items) widest = std::max(widest, TextW(fs, it.label));
            const bool icons_only = HasIcons() && widest + Dp(20) > tab_w;
            if (icons_only) {
                for (int i = 0; i < page_count; ++i) {
                    items[size_t(i)].icon = pages[i].icon;
                    if (pages[i].icon != Icon::None) items[size_t(i)].label = "";
                }
            }
            const float th = Dp(t.tabstrip_height);
            ImGui::SetCursorScreenPos(ImVec2(Snap(L.nav.x + (W - region) * 0.5f), L.nav.y + Dp(kNavTopDp)));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            const bool vis = ImGui::BeginChild("##ui_kit_tabs", ImVec2(region, th), ImGuiChildFlags_None,
                                               ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                                                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
            ImGui::PopStyleVar();
            if (vis) clicked = TabStrip("##ui_kit_tabstrip", items.data(), page_count, state.active, tab_w);
            ImGui::EndChild();
        }
        if (clicked >= 0 && !blocked) SwitchPage(state, cb, page_count, clicked);
    }

    // ---- Content -------------------------------------------------------------------------------------------
    const bool appearing = state.active != state.prev_active;
    bool hold_status_chips = false;  // see the end-of-page scrolling below
    if (HasArea(L.content)) {
        const float cw = L.content.z - L.content.x;
        const float col_w = std::max(1.0f, L.column.z - L.column.x);
        const float pad_x = L.column.x - L.content.x;
        ImGui::SetCursorScreenPos(RMin(L.content));
        ImGui::SetNextWindowContentSize(ImVec2(col_w, 0.0f));
        // Horizontal scroll is pinned at 0: the pinned content width plus the centring padding exceeds the
        // inner width by the scrollbar, which would otherwise leave a few pixels of sideways scroll.
        ImGui::SetNextWindowScroll(appearing ? ImVec2(0.0f, 0.0f) : ImVec2(0.0f, -1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, Dp(kContentTopDp)));
        const bool vis = ImGui::BeginChild("##ui_kit_content", ImVec2(cw, L.content.w - L.content.y),
                                           ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding,
                                           ImGuiWindowFlags_NoBackground);
        ImGui::PopStyleVar();
        if (vis) {
            const ImGuiID fade_id = ImGui::GetID("##ui_kit_fade");
            float alpha = 1.0f;
            if (config.content_fade && !t.reduced_motion) {
                if (appearing && state.prev_active >= 0) motion::Forget(fade_id);
                alpha = motion::TweenFrom(fade_id, state.prev_active >= 0 && appearing ? 0.0f : 1.0f, 1.0f, t.dur_normal);
            }
            const bool faded = alpha < 1.0f;
            if (faded) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * alpha);

            // Focus probe: the page draws with a theme copy whose focus ring has a unique colour (visually the
            // same), so the focused item's rect can be read back from this child's draw list afterwards.
            static Theme probe_theme;
            probe_theme = t;
            probe_theme.focus_ring = FocusProbeColour(t);
            SetTheme(&probe_theme);
            ImGui::PushStyleColor(ImGuiCol_NavHighlight, probe_theme.focus_ring);
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            const int probe_vtx0 = cdl->VtxBuffer.Size;

            // Banners.
            std::vector<BannerSpec> banners;
            if (cb.collect_banners) cb.collect_banners(banners);
            for (size_t i = 0; i < banners.size(); ++i) {
                const BannerSpec& b = banners[i];
                if (b.id.empty()) ImGui::PushID(int(i));
                else ImGui::PushID(b.id.c_str());
                InfoBarAction acts[3];
                const int na = int(std::min<size_t>(3, b.actions.size()));
                for (int k = 0; k < na; ++k) {
                    acts[k] = InfoBarAction{b.actions[size_t(k)].label.c_str(), b.actions[size_t(k)].primary, blocked};
                }
                bool dismissed = false;
                const int action = InfoBar("##ui_kit_banner", b.severity, b.title.c_str(), b.message.c_str(), acts, na,
                                           (b.dismissible && !blocked) ? &dismissed : nullptr,
                                           b.progress >= 0.0f ? std::min(b.progress, 1.0f) : b.progress);
                if (!blocked && action >= 0 && b.on_action) b.on_action(action);
                if (!blocked && dismissed && b.on_dismiss) b.on_dismiss();
                ImGui::PopID();
            }

            // Page.
            if (page_count > 0) {
                // After a switch, keyboard / gamepad focus moves to the page's first item (unless a search jump
                // is about to focus a specific row). No highlight is forced: the ring shows once nav is in use.
                const bool row_focus = AnySettingFocusPending();
                ImGuiStorage* cst = ImGui::GetStateStorage();
                const ImGuiID cleared_key = ImGui::GetID("##ui_kit_row_focus_cleared");
                if (appearing && state.prev_active >= 0 && !row_focus && (nav_switch || io.NavVisible)) {
                    FocusNextItemHere();
                } else if (row_focus && !cst->GetBool(cleared_key, false)) {
                    // The row calls SetKeyboardFocusHere itself; clear the nav focus first (once per request) so a
                    // nav id left in the root window (search pill, status chip) cannot cancel that request. If no
                    // row claims it, the next frame's start refocuses the shell (see DrawShell).
                    ClearNavFocusForRequest();
                    cst->SetBool(cleared_key, true);
                }
                if (!row_focus) cst->SetBool(cleared_key, false);
                PageContext ctx;
                ctx.page_index = state.active;
                ctx.content_width_px = col_w;
                ctx.appearing = appearing;
                const PageDesc& page = pages[state.active];
                ImGui::PushID(page.id && *page.id ? page.id : "page");
                if (page.draw) page.draw(ctx);
                ImGui::PopID();
            }
            ImGui::PopStyleColor();
            SetTheme(&t);


            // ---- End-of-page scrolling ----
            // Rows without a focusable control at the end (or start) of a page are unreachable by D-pad focus.
            // When Down / Up is pressed on the last / first focusable item and focus does not move, the content
            // scrolls one row instead. Detection: the focused item's rect (from the probe colour) is recorded on
            // the frame of the press and compared on the next frame, after navigation has applied the move.
            // The focused item is kept fully visible while stepping (Dear ImGui drops the nav id of a gamepad
            // move that starts outside the view); when the next step would clip it, focus moves to an invisible
            // end-of-page anchor instead, which brings the rest of the page into view. While focus is in the
            // content and it can still scroll down, the status-bar chips leave the D-pad order so Down keeps
            // scrolling; at the end Down moves on to them as usual.
            bool ring = false;
            float ry0 = FLT_MAX, ry1 = -FLT_MAX;
            for (int v = probe_vtx0; v < cdl->VtxBuffer.Size; ++v) {
                const ImDrawVert& vx = cdl->VtxBuffer[v];
                if (vx.col != probe_theme.focus_ring) continue;
                ring = true;
                ry0 = std::min(ry0, vx.pos.y);
                ry1 = std::max(ry1, vx.pos.y);
            }
            const float to_local = ImGui::GetScrollY() - ImGui::GetWindowPos().y;
            ry0 += to_local;
            ry1 += to_local;
            const bool focus_here = ImGui::IsWindowFocused();
            const float scroll = ImGui::GetScrollY(), scroll_max = ImGui::GetScrollMaxY();
            const float view_h = ImGui::GetWindowHeight();
            const float step = Dp(t.row_min_height);
            const float keep = ImGui::GetStyle().ItemSpacing.y;
            ImGuiStorage* est = ImGui::GetStateStorage();
            const ImGuiID k_dir = ImGui::GetID("##ui_kit_edge_dir"), k_y0 = ImGui::GetID("##ui_kit_edge_y0"),
                          k_y1 = ImGui::GetID("##ui_kit_edge_y1"), k_anchor = ImGui::GetID("##ui_kit_edge_anchor");
            if (appearing) {
                est->SetInt(k_dir, 0);
                est->SetBool(k_anchor, false);
            }
            bool to_anchor = state.status_up_unmoved;  // Up from a status chip found nothing visible to land on
            state.status_up_unmoved = false;
            const int pend = est->GetInt(k_dir, 0);
            if (pend != 0) {
                const bool same = ring && std::fabs(ry0 - est->GetFloat(k_y0, 0.0f)) < 0.5f &&
                                  std::fabs(ry1 - est->GetFloat(k_y1, 0.0f)) < 0.5f;
                if (focus_here && same) {
                    float target = std::clamp(scroll + float(pend) * step, 0.0f, scroll_max);
                    if (pend > 0 && target > ry0 - keep) {
                        // The next step would push the focused item out of the top of the view.
                        if (scroll < scroll_max - 0.5f) to_anchor = true;
                        target = scroll;
                    }
                    if (pend < 0) target = std::max(target, std::min(scroll, ry1 + keep - view_h));
                    if (target != scroll) ImGui::SetScrollY(target);
                }
                est->SetInt(k_dir, 0);
            }
            const bool nav_kbd = (io.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard) != 0;
            int dir = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown, true) || (nav_kbd && ImGui::IsKeyPressed(ImGuiKey_DownArrow, true))) dir = 1;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, true) || (nav_kbd && ImGui::IsKeyPressed(ImGuiKey_UpArrow, true))) dir = -1;
            if (dir != 0 && focus_here && ring && !blocked) {
                est->SetInt(k_dir, dir);
                est->SetFloat(k_y0, ry0);
                est->SetFloat(k_y1, ry1);
            }

            // End-of-page anchor: navigable only while it is being focused or holds focus.
            const bool anchor_nav = est->GetBool(k_anchor, false) || to_anchor;
            const ImVec2 keep_cursor = ImGui::GetCursorScreenPos();
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, !anchor_nav);
            if (to_anchor) FocusNextItemHere();  // clears a nav id left on a status chip first
            ImGui::InvisibleButton("##ui_kit_page_end", ImVec2(col_w, 1.0f));
            const bool anchor_focused = ImGui::IsItemFocused();
            ImGui::PopItemFlag();
            ImGui::SetCursorScreenPos(keep_cursor);
            est->SetBool(k_anchor, to_anchor || anchor_focused);
            if (anchor_focused && scroll < scroll_max - 0.5f) ImGui::SetScrollY(scroll_max);

            hold_status_chips = focus_here && (ring || anchor_focused) && scroll < scroll_max - 0.5f;

            // Bottom padding: last item + ItemSpacing + this + WindowPadding.y = kContentBottomDp.
            const float extra = Dp(kContentBottomDp) - Dp(kContentTopDp) - ImGui::GetStyle().ItemSpacing.y;
            ImGui::Dummy(ImVec2(1.0f, std::max(0.0f, extra)));
            if (faded) ImGui::PopStyleVar();
        }
        ImGui::EndChild();
    }
    state.prev_active = state.active;

    // ---- Status bar ----------------------------------------------------------------------------------------
    bool chip_focused = false;
    if (HasArea(L.footer)) {
        const ImVec4& fb = L.footer;
        const float fh = fb.w - fb.y;
        ImFont* fc = FontCaption();
        float lx = fb.x + Dp(kBarPadLeftDp);
        float rx = fb.z - Dp(kStatusPadRightDp);

        // Right: version label, Exit chip, hints (dropped first when space runs out).
        const char* version = brand && brand->version_label ? brand->version_label : "";
        if (*version) {
            const float vw = TextW(fc, version);
            dl->AddText(fc, fc->FontSize, ImVec2(Snap(rx - vw), LineY(fb.y, fh, fc)), t.text_tertiary, version);
            rx -= vw + Dp(kStatusGapDp);
        }
        const float sch = Dp(kStatusChipHDp);
        const float scy = Snap(fb.y + (fh - sch) * 0.5f);
        // While there are unsaved changes, D-pad Down from the page must land on the Save chip, not on the Exit
        // chip that happens to be nearer to most controls. So Exit stays out of the D-pad order until a status
        // chip has focus; from there Left / Right move between the two.
        const bool exit_after_save =
            dirty && !ImGui::GetStateStorage()->GetBool(ImGui::GetID("##ui_kit_status_chip_focus"), false);
        // Shown when there are no window buttons, and always while a gamepad is connected: a controller cannot
        // reach the title bar's close button, so it needs an exit it can focus.
        if (!config.show_window_buttons || input.has_gamepad) {
            ChipLook look;
            look.font = FontCaption();
            look.fill = t.raised;
            look.fill_hover = t.raised_hover;
            look.border = t.border_strong;
            look.text = t.text_secondary;
            look.icon = t.text_secondary;
            const char* label = config.exit_label ? config.exit_label : "";
            const float w = ChipWidth(look, label, ChipHasIcon(Icon::Exit, false));
            rx -= w;
            ImVec4 r{};
            const bool exit_no_nav = hold_status_chips || exit_after_save || blocked;
            if (exit_no_nav) ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            if (Chip("##ui_kit_exit", ImVec2(rx, scy), w, sch, label, Icon::Exit, false, look, !blocked, &r)) res.exit = true;
            chip_focused = chip_focused || (!blocked && ImGui::IsItemFocused());
            if (exit_no_nav) ImGui::PopItemFlag();
            rx -= Dp(kStatusGapDp);
        }

        // Left: status dot + text, Save chip.
        std::string status;
        Severity sev = Severity::Neutral;
        if (cb.status_line) cb.status_line(status, sev);
        const float status_w = status.empty() ? 0.0f : Dp(7) + Dp(7) + TextW(fc, status.c_str());
        ChipLook save_look;
        save_look.font = FontCaptionStrong();
        save_look.fill = t.accent_subtle;
        save_look.fill_hover = MulAlpha(t.accent_subtle, 1.8f);
        save_look.border = t.accent;
        save_look.text = t.text_primary;
        save_look.icon = t.accent_bright;
        const char* save_label = config.save_label ? config.save_label : "";
        const float save_w = dirty ? ChipWidth(save_look, save_label, false) : 0.0f;
        const float left_need = status_w + (dirty ? (status_w > 0.0f ? Dp(kStatusGapDp) : 0.0f) + save_w : 0.0f);

        if (config.show_hints) {
            const bool pad = input.has_gamepad;
            const Hint* hints = pad ? kPadHints : kKeyHints;
            const int n = pad ? int(sizeof(kPadHints) / sizeof(kPadHints[0])) : int(sizeof(kKeyHints) / sizeof(kKeyHints[0]));
            const PadStyle style = pad ? config.pad_style : PadStyle::Keyboard;
            const float hw = MeasureHints(hints, n, style);
            if (rx - hw >= lx + left_need + Dp(kStatusGapDp)) {
                const float line_h = std::max(Dp(18), fc->FontSize);
                ImGui::SetCursorScreenPos(ImVec2(Snap(rx - hw), Snap(fb.y + (fh - line_h) * 0.5f)));
                HintBar(hints, n, style);
                rx -= hw + Dp(kStatusGapDp);
            }
        }

        const float limit = rx + Dp(kStatusGapDp) - Dp(4);
        if (!status.empty()) {
            const float d = Dp(7);
            const ImVec2 da(lx, Snap(fb.y + (fh - d) * 0.5f));
            draw::Fill(dl, da, ImVec2(da.x + d, da.y + d), d * 0.5f, DotColour(sev), t.glass_strong);
            const float tx = lx + d + Dp(7);
            const float room = limit - tx - (dirty ? save_w + Dp(kStatusGapDp) : 0.0f);
            Label(dl, fc, tx, LineY(fb.y, fh, fc), t.text_secondary, status.c_str(), room);
            lx = tx + std::min(TextW(fc, status.c_str()), std::max(0.0f, room)) + Dp(kStatusGapDp);
        }
        if (dirty) {
            ImVec4 r{};
            const bool save_no_nav = hold_status_chips || blocked;
            if (save_no_nav) ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            const bool save_pressed =
                Chip("##ui_kit_save", ImVec2(lx, scy), save_w, sch, save_label, Icon::None, false, save_look, !blocked, &r);
            const bool save_focused = !blocked && ImGui::IsItemFocused();
            chip_focused = chip_focused || save_focused;
            if (save_no_nav) ImGui::PopItemFlag();
            if (save_pressed && cb.on_save) {
                cb.on_save();
                if (save_focused && !(cb.is_dirty && cb.is_dirty())) {
                    state.status_up_unmoved = true;
                }
            }
        }
    }

    // Up pressed on a status chip last frame and it is still focused: nothing focusable was in view above (the
    // page is scrolled to non-focusable rows). The content hands focus to its end-of-page anchor next frame.
    {
        ImGuiStorage* rst = ImGui::GetStateStorage();
        const ImGuiID k_up = ImGui::GetID("##ui_kit_status_up");
        if (rst->GetBool(k_up, false) && chip_focused) state.status_up_unmoved = true;
        const bool up = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, true) ||
                        ((io.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard) && ImGui::IsKeyPressed(ImGuiKey_UpArrow, true));
        rst->SetBool(k_up, chip_focused && up && !blocked);
        rst->SetBool(ImGui::GetID("##ui_kit_status_chip_focus"), chip_focused);
    }

    // ---- Centred title (after every switch of this frame, so it names the page being shown) ----------------
    {
        const char* page_title = page_count > 0 ? pages[state.active].title : "";
        DrawCentreTitle(dl, tb, left_end + Dp(kGroupGapDp), right_start - Dp(kGroupGapDp), brand, page_title);
    }

    if (config.custom_titlebar) {
        res.drag_rect = tb;
        res.no_drag_rects = std::move(no_drag);
    }
    ImGui::End();

    // ---- Quick find ----------------------------------------------------------------------------------------
    DrawQuickFind(config, state, cb, page_count, input);
    return res;
}

}  // namespace ui_kit
