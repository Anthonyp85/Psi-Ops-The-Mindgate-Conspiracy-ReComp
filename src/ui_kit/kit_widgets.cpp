// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: components. Public Dear ImGui API only (no imgui_internal.h); colours and metrics come from
// ui_kit::T(), fonts from the kit font accessors.
//
// Layout notes
//  - Cards draw their glass pane behind their content without a child window: BeginCard splits the window
//    draw list into two channels (0 = background, 1 = content) with a kit-owned ImDrawListSplitter, the
//    content is laid out normally, and EndCard draws the pane into channel 0 once the height is known, then
//    merges. Navigation therefore flows through cards as if they were not there.
//  - Setting rows are positioned absolutely inside the card's horizontal extent. Each row ends with the
//    cursor one "row gap" below it; the next row snaps back onto the previous row's bottom edge, so rows
//    abut (separated by a hairline) while arbitrary content placed after a row still gets breathing room.
//  - Everything drawn through the draw list is multiplied by ImGui::GetStyle().Alpha, so BeginDisabled and
//    the Advanced fade apply to kit visuals the same way they apply to native widgets.

#include "kit_widgets.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "kit_draw.h"
#include "kit_fonts.h"
#include "kit_motion.h"
#include "kit_search.h"

namespace ui_kit {

namespace {

// ---------------------------------------------------------------------------------------------------------
// Small helpers

inline float Dp(float v) { return T().dp(v); }
inline bool Software() { return T().tier == RenderTier::Software; }
inline bool Compact() { return T().density == Density::Compact; }
inline float Hairline() { return std::max(1.0f, T().dp(T().border_width)); }
inline bool HasIcons() { return F().has_icons; }
inline float Snap(float v) { return std::round(v); }

// Applies the current style alpha (BeginDisabled, Advanced fade) to a raw colour.
inline ImU32 A(ImU32 c) { return MulAlpha(c, ImGui::GetStyle().Alpha); }

// Derives a per-widget motion / storage id from an item id.
ImGuiID Salt(ImGuiID id, uint32_t salt) {
    uint32_t h = id ^ (salt * 0x9E3779B9u);
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h ? h : 1u;
}

enum : uint32_t {
    kSaltHover = 1,
    kSaltActive,
    kSaltOn,
    kSaltPill,
    kSaltWash,
    kSaltPulse,
    kSaltFocusWithin,
    kSaltCtrlW,
    kSaltCtrlH,
    kSaltFade,
    kSaltAppear,
    kSaltKnob,
    kSaltSelected,
    kSaltMark,
    kSaltSegLast,
    kSaltSegRedirect,
    kSaltRowGroup,
};

float HoverTween(ImGuiID id, bool hovered) { return motion::Tween(Salt(id, kSaltHover), hovered ? 1.0f : 0.0f, T().dur_fast); }
float ActiveTween(ImGuiID id, bool active) { return motion::Tween(Salt(id, kSaltActive), active ? 1.0f : 0.0f, T().dur_fast); }

const char* LabelEnd(const char* s) {
    if (!s) return s;
    const char* p = std::strstr(s, "##");
    return p ? p : s + std::strlen(s);
}

ImVec2 TextSize(ImFont* f, const char* b, const char* e = nullptr, float wrap = 0.0f) {
    if (!b || b == e || !*b) return ImVec2(0.0f, f->FontSize);
    ImVec2 s = f->CalcTextSizeA(f->FontSize, FLT_MAX, wrap > 0.0f ? wrap : 0.0f, b, e);
    return ImVec2(std::ceil(s.x), std::ceil(s.y));
}

void DrawText(ImDrawList* dl, ImFont* f, ImVec2 p, ImU32 c, const char* b, const char* e = nullptr, float wrap = 0.0f) {
    if (!b || b == e || !*b) return;
    dl->AddText(f, f->FontSize, ImVec2(Snap(p.x), Snap(p.y)), c, b, e, wrap > 0.0f ? wrap : 0.0f);
}

// Single line, centred in [x0, x1] when it fits, otherwise left-aligned with an ellipsis.
void DrawTextCentered(ImDrawList* dl, ImFont* f, float x0, float x1, float y, ImU32 c, const char* b,
                      const char* e = nullptr) {
    if (!b || b == e || !*b) return;
    const float avail = x1 - x0;
    const float w = TextSize(f, b, e).x;
    if (w <= avail) {
        DrawText(dl, f, ImVec2(x0 + (avail - w) * 0.5f, y), c, b, e);
    } else if (!e || *e == '\0') {
        draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(x0), Snap(y)), c, b, avail);
    } else {
        // TextEllipsis needs a terminated string; labels with "##" suffixes are short, so copy.
        char buf[256];
        const size_t n = std::min(size_t(e - b), sizeof(buf) - 1);
        std::memcpy(buf, b, n);
        buf[n] = '\0';
        draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(x0), Snap(y)), c, buf, avail);
    }
}

// Pointer to the next UTF-8 code point.
const char* NextCodepoint(const char* s) {
    if (!*s) return s;
    ++s;
    while ((static_cast<unsigned char>(*s) & 0xC0u) == 0x80u) ++s;
    return s;
}

// Uppercase (ASCII) caption with a little letter spacing, code point by code point.
float DrawCaps(ImDrawList* dl, ImFont* f, ImVec2 p, ImU32 c, const char* text, float spacing, float max_w) {
    float x = p.x;
    for (const char* s = text; s && *s;) {
        const char* n = NextCodepoint(s);
        char buf[8];
        size_t len = std::min(size_t(n - s), sizeof(buf) - 1);
        std::memcpy(buf, s, len);
        buf[len] = '\0';
        if (len == 1 && buf[0] >= 'a' && buf[0] <= 'z') buf[0] = char(buf[0] - 'a' + 'A');
        const float w = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, buf).x;
        if (x + w > p.x + max_w) break;
        if (dl) dl->AddText(f, f->FontSize, ImVec2(Snap(x), Snap(p.y)), c, buf);
        x += w + spacing;
        s = n;
    }
    return x - p.x;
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

Icon StatusIcon(Severity s) {
    switch (s) {
        case Severity::Success: return Icon::Success;
        case Severity::Warning: return Icon::Warning;
        case Severity::Error: return Icon::Error;
        case Severity::Info:
        case Severity::Neutral: break;
    }
    return Icon::Info;
}

// Dark recessed track behind segmented controls, the tab strip and the search pill. Opaque on Software.
ImU32 TrackFill() {
    const Theme& t = T();
    if (Software()) return Mix(t.glass, t.neutral[0], 0.55f);
    return WithAlpha(t.neutral[0], 0.42f);
}

// The lighter selection pill shared by the tab strip and segmented controls.
void SelectionPill(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding) {
    const Theme& t = T();
    draw::GradientV(dl, a, b, A(t.neutral[6]), A(Mix(t.neutral[4], t.neutral[5], 0.7f)), rounding);
    if (!Software() && b.x - a.x > 2.0f * rounding) {
        const float y = a.y + 1.0f;
        dl->AddLine(ImVec2(a.x + rounding, y), ImVec2(b.x - rounding, y), A(MulAlpha(t.neutral[9], 0.16f)), 1.0f);
    }
}

// ---------------------------------------------------------------------------------------------------------
// Vector stand-ins for a few action and status icons, used only where an icon carries meaning that text does
// not (icon buttons, status glyphs, the Advanced chevron) and the font set has no icons.

bool HasVectorIcon(Icon icon) {
    switch (icon) {
        case Icon::Close:
        case Icon::Minimize:
        case Icon::Plus:
        case Icon::Minus:
        case Icon::Check:
        case Icon::ChevronUp:
        case Icon::ChevronDown:
        case Icon::ChevronLeft:
        case Icon::ChevronRight:
        case Icon::Search:
        case Icon::Info:
        case Icon::Warning:
        case Icon::Error:
        case Icon::Success:
        case Icon::Play: return true;
        default: return false;
    }
}

void VectorIcon(ImDrawList* dl, ImVec2 pos, float s, Icon icon, ImU32 col) {
    const float th = std::max(1.0f, s * 0.12f);
    auto P = [&](float x, float y) { return ImVec2(pos.x + x * s, pos.y + y * s); };
    auto poly = [&](std::initializer_list<ImVec2> pts) {
        dl->PathClear();
        for (const ImVec2& p : pts) dl->PathLineTo(p);
        dl->PathStroke(col, 0, th);
    };
    switch (icon) {
        case Icon::Close:
            dl->AddLine(P(0.25f, 0.25f), P(0.75f, 0.75f), col, th);
            dl->AddLine(P(0.75f, 0.25f), P(0.25f, 0.75f), col, th);
            break;
        case Icon::Minimize:
        case Icon::Minus: dl->AddLine(P(0.22f, 0.5f), P(0.78f, 0.5f), col, th); break;
        case Icon::Plus:
            dl->AddLine(P(0.22f, 0.5f), P(0.78f, 0.5f), col, th);
            dl->AddLine(P(0.5f, 0.22f), P(0.5f, 0.78f), col, th);
            break;
        case Icon::Check: poly({P(0.2f, 0.52f), P(0.42f, 0.73f), P(0.8f, 0.3f)}); break;
        case Icon::ChevronUp: poly({P(0.25f, 0.62f), P(0.5f, 0.37f), P(0.75f, 0.62f)}); break;
        case Icon::ChevronDown: poly({P(0.25f, 0.38f), P(0.5f, 0.63f), P(0.75f, 0.38f)}); break;
        case Icon::ChevronLeft: poly({P(0.62f, 0.25f), P(0.37f, 0.5f), P(0.62f, 0.75f)}); break;
        case Icon::ChevronRight: poly({P(0.38f, 0.25f), P(0.63f, 0.5f), P(0.38f, 0.75f)}); break;
        case Icon::Search:
            dl->AddCircle(P(0.44f, 0.44f), s * 0.25f, col, 20, th);
            dl->AddLine(P(0.63f, 0.63f), P(0.82f, 0.82f), col, th);
            break;
        case Icon::Play: dl->AddTriangleFilled(P(0.3f, 0.2f), P(0.3f, 0.8f), P(0.8f, 0.5f), col); break;
        case Icon::Info:
        case Icon::Warning:
        case Icon::Error:
        case Icon::Success: {
            dl->AddCircle(P(0.5f, 0.5f), s * 0.42f, col, 28, th);
            if (icon == Icon::Info) {
                dl->AddCircleFilled(P(0.5f, 0.31f), th * 0.75f, col, 10);
                dl->AddLine(P(0.5f, 0.44f), P(0.5f, 0.72f), col, th);
            } else if (icon == Icon::Warning) {
                dl->AddLine(P(0.5f, 0.27f), P(0.5f, 0.57f), col, th);
                dl->AddCircleFilled(P(0.5f, 0.71f), th * 0.75f, col, 10);
            } else if (icon == Icon::Error) {
                dl->AddLine(P(0.36f, 0.36f), P(0.64f, 0.64f), col, th);
                dl->AddLine(P(0.64f, 0.36f), P(0.36f, 0.64f), col, th);
            } else {
                poly({P(0.32f, 0.52f), P(0.45f, 0.65f), P(0.69f, 0.38f)});
            }
            break;
        }
        default: break;
    }
}

// Font icon when the font set has icons, else a vector stand-in where one exists.
bool CanDrawIcon(Icon icon) { return icon != Icon::None && (HasIcons() || HasVectorIcon(icon)); }
void DrawIcon(ImDrawList* dl, ImVec2 pos, float size, Icon icon, ImU32 col) {
    if (icon == Icon::None) return;
    if (HasIcons()) draw::IconGlyph(dl, pos, size, icon, col);
    else if (HasVectorIcon(icon)) VectorIcon(dl, ImVec2(Snap(pos.x), Snap(pos.y)), size, icon, col);
}

// ---------------------------------------------------------------------------------------------------------
// Card, row and Advanced contexts

struct CardCtx {
    ImDrawList* dl = nullptr;
    ImDrawListSplitter* splitter = nullptr;  // null for fixed-height (child window) cards
    float x0 = 0, x1 = 0, y0 = 0;
    float content_y0 = 0;  // cursor y where free content starts (after the top padding)
    float pad_x = 0, pad_y = 0;
    int rows = 0;
    float last_row_end = -FLT_MAX;
    bool child = false;
};

std::vector<CardCtx> g_cards;
std::vector<std::unique_ptr<ImDrawListSplitter>> g_splitters;
ImDrawListSplitter g_combo_splitter;   // Software tier: kit frame drawn under a native combo / input

CardCtx* CurrentCard() {
    if (g_cards.empty()) return nullptr;
    CardCtx& c = g_cards.back();
    return c.dl == ImGui::GetWindowDrawList() ? &c : nullptr;
}

float RowPadX() { return Compact() ? Dp(12) : Dp(16); }
float CardPadY() { return Compact() ? Dp(10) : Dp(14); }

// Available width from the cursor, clipped to the inner (padded) edge of the current card.
float AvailW() {
    float a = ImGui::GetContentRegionAvail().x;
    if (const CardCtx* c = CurrentCard()) a = std::min(a, c->x1 - c->pad_x - ImGui::GetCursorScreenPos().x);
    return std::max(a, 1.0f);
}

struct RowCtx {
    bool active = false;
    ImGuiID id = 0;
    ImDrawList* dl = nullptr;
    float x0 = 0, x1 = 0, y0 = 0, h = 0;
    bool focus_within = false;
    bool want_focus = false;    // search hand-off: the control should take keyboard focus
    bool defer_focus = false;   // the control places the focus itself (segmented: the selected segment)
    bool scroll = false;
    bool measure = false;       // generic row: remember the control's size for next frame's alignment
    float gap_after = 0;
    float cw = 0;               // control column width
};
RowCtx g_row;
float g_last_row_end = -FLT_MAX;
float g_last_row_gap = 0;
ImDrawList* g_last_row_dl = nullptr;

struct AdvCtx {
    ImGuiID id = 0;
};
std::vector<AdvCtx> g_adv;

// Keyboard / gamepad focus only counts as visible focus while Dear ImGui shows the navigation highlight.
// Start-up nav init and programmatic focus (SetKeyboardFocusHere, search jumps) leave it hidden, and then no
// widget may look focused: no row wash, no focus styling, no ring (draw::FocusRing checks the same flag).
inline bool VisibleFocus(bool focused) { return focused && ImGui::GetIO().NavVisible; }

void MarkRowFocus(bool focused) {
    if (g_row.active && focused) g_row.focus_within = true;
}

// Control column width of a row spanning [x0, x1] (the one formula every row uses).
float ColumnWidthFor(float x0, float x1) {
    const float inner = std::max(1.0f, x1 - x0 - 2.0f * RowPadX());
    const float cw = std::clamp(0.42f * inner, Dp(240), Dp(380));
    return std::min(cw, std::floor(inner * 0.6f));
}

// BeginRowControls / EndRowControls: kit controls call RowCtlPlace(size) before reading the cursor and
// RowCtlAdvance(size) after their item, so they line up left to right, each centred on the row.
struct RowCtlCtx {
    bool active = false;
    ImDrawList* dl = nullptr;
    float x = 0, cy = 0;
};
RowCtlCtx g_rowctl;

void RowCtlPlace(ImVec2 size) {
    if (!g_rowctl.active || g_rowctl.dl != ImGui::GetWindowDrawList()) return;
    ImGui::SetCursorScreenPos(ImVec2(Snap(g_rowctl.x), Snap(g_rowctl.cy - size.y * 0.5f)));
}
void RowCtlAdvance(ImVec2 size) {
    if (!g_rowctl.active || g_rowctl.dl != ImGui::GetWindowDrawList()) return;
    g_rowctl.x += size.x + Dp(8);
}

// Focus ring around a whole row (read-only rows, whose focusable item is the row itself).
void RowFocusRing() {
    const Theme& t = T();
    draw::FocusRing(g_row.dl, ImVec2(g_row.x0 + Dp(4), g_row.y0 + Dp(2)), ImVec2(g_row.x1 - Dp(4), g_row.y0 + g_row.h - Dp(2)),
                    Software() ? Dp(t.radius_sm) : Dp(t.radius_md));
}

// Where the next row-like block starts, whether it gets a divider, and its horizontal extent.
struct RowPlace {
    float x0, x1, y0;
    bool divider;
    float gap_after;  // cursor gap left below the row for free content
    CardCtx* card;
};

RowPlace PlaceRow() {
    RowPlace r{};
    const ImVec2 cur = ImGui::GetCursorScreenPos();
    const float sy = ImGui::GetStyle().ItemSpacing.y;
    r.card = CurrentCard();
    r.y0 = cur.y;
    if (CardCtx* c = r.card) {
        r.x0 = c->x0;
        r.x1 = c->x1;
        r.gap_after = c->pad_y;
        if (c->rows == 0 && std::fabs(cur.y - c->content_y0) < 0.5f) {
            r.y0 = c->y0;  // first block in the card: flush with the card's top edge
            r.divider = false;
        } else if (c->rows > 0 && std::fabs(cur.y - (c->last_row_end + c->pad_y)) < 0.5f) {
            r.y0 = c->last_row_end;  // directly after another row: abut
            r.divider = true;
        } else {
            r.y0 = cur.y - sy + c->pad_y;  // after free content
            r.divider = true;
        }
    } else {
        r.x0 = cur.x;
        r.x1 = cur.x + ImGui::GetContentRegionAvail().x;
        r.gap_after = sy;
        r.divider = false;
        if (g_last_row_dl == ImGui::GetWindowDrawList() && std::fabs(cur.y - (g_last_row_end + g_last_row_gap)) < 0.5f) {
            r.y0 = g_last_row_end;
            r.divider = true;
        }
    }
    r.y0 = Snap(r.y0);
    return r;
}

// Leaves the cursor `gap` below a row that occupied [y0, y0 + h], and records it for the next row.
void FinishRow(const RowPlace& p, float h) {
    ImGui::SetCursorScreenPos(ImVec2(p.x0, p.y0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, p.gap_after));
    ImGui::Dummy(ImVec2(p.x1 - p.x0, h));
    ImGui::PopStyleVar();
    if (p.card) {
        p.card->rows++;
        p.card->last_row_end = p.y0 + h;
    }
    g_last_row_end = p.y0 + h;
    g_last_row_gap = p.gap_after;
    g_last_row_dl = ImGui::GetWindowDrawList();
}

void DrawRowDivider(ImDrawList* dl, float x0, float x1, float y) {
    dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + Hairline()), A(T().divider));
}

// Faint wash behind a hovered / focused row, inset so it never fights the card's rounded corners.
void DrawRowWash(ImDrawList* dl, ImVec2 a, ImVec2 b, float amount, float pulse) {
    const Theme& t = T();
    const float ix = Dp(4), iy = Dp(2);
    const ImVec2 wa(a.x + ix, a.y + iy), wb(b.x - ix, b.y - iy);
    const float r = Software() ? Dp(t.radius_sm) : Dp(t.radius_md);
    if (amount > 0.001f) draw::Panel(dl, wa, wb, r, A(MulAlpha(t.glass_subtle, amount)), 0);
    if (pulse > 0.001f) {
        draw::Panel(dl, wa, wb, r, A(MulAlpha(t.accent_subtle, pulse)), A(MulAlpha(t.accent_bright, 0.7f * pulse)));
    }
}

// Control slot of a setting row, computed in BeginRowImpl.
struct RowLayout {
    float ctrl_x, ctrl_y, ctrl_w;
};

// want.x <= 0: fill the control column. want.y <= 0: frame height. use_cache: generic caller control.
void BeginRowImpl(const SettingMeta& meta, ImVec2 want, bool use_cache, bool segmented, bool defer_focus) {
    const Theme& t = T();
    const char* key = meta.id && *meta.id ? meta.id : (meta.label ? meta.label : "row");
    ImGui::PushID(key);
    RowCtx& r = g_row;
    r = RowCtx{};
    r.active = true;
    r.id = ImGui::GetID("##row");
    r.dl = ImGui::GetWindowDrawList();
    r.measure = use_cache;
    r.defer_focus = defer_focus;
    ImGuiStorage* st = ImGui::GetStateStorage();

    const RowPlace place = PlaceRow();
    r.x0 = place.x0;
    r.x1 = place.x1;
    r.y0 = place.y0;
    r.gap_after = place.gap_after;

    const bool compact = Compact();
    const float pad = RowPadX();
    const float inner_w = std::max(1.0f, r.x1 - r.x0 - 2.0f * pad);
    const float cw = ColumnWidthFor(r.x0, r.x1);
    r.cw = cw;
    const float col_gap = Dp(16);
    const bool below = segmented && !compact;

    float ctrl_w = want.x > 0.0f ? std::min(want.x, cw) : cw;
    float ctrl_h = want.y > 0.0f ? want.y : ImGui::GetFrameHeight();
    if (use_cache) {
        const float cw_prev = st->GetFloat(Salt(r.id, kSaltCtrlW), 0.0f);
        const float ch_prev = st->GetFloat(Salt(r.id, kSaltCtrlH), 0.0f);
        // A BeginRowControls group (seen last frame) may be wider than the column: keep it inside the row.
        const bool group = st->GetBool(Salt(r.id, kSaltRowGroup), false);
        const float limit = group ? std::max(cw, inner_w - Dp(160)) : cw;
        if (cw_prev > 0.0f) ctrl_w = std::min(cw_prev, limit);
        if (ch_prev > 0.0f) ctrl_h = ch_prev;
    }
    if (below) ctrl_w = inner_w;

    ImFont* fl = FontBody();
    ImFont* fd = FontCaption();
    const char* desc = (!compact && meta.description && *meta.description) ? meta.description : nullptr;
    // Narrow controls (toggles, buttons) leave the label the rest of the row; wide ones use the column.
    const float label_w = below ? inner_w : std::max(1.0f, inner_w - ctrl_w - col_gap);
    const float label_h = fl->FontSize;
    const float desc_gap = Dp(2);
    const float desc_h = desc ? TextSize(fd, desc, nullptr, label_w).y : 0.0f;
    const float block = label_h + (desc ? desc_gap + desc_h : 0.0f);
    const float vpad = compact ? Dp(4) : Dp(8);
    const float min_h = compact ? Dp(t.row_compact_height) : Dp(t.row_min_height);

    float h, label_y, ctrl_x, ctrl_y;
    if (below) {
        const float top_h = std::max(block, Dp(26));
        const float seg_gap = Dp(6);
        h = Snap(vpad + top_h + seg_gap + ctrl_h + vpad);
        label_y = r.y0 + vpad + (top_h - block) * 0.5f;
        ctrl_x = r.x0 + pad;
        ctrl_y = r.y0 + vpad + top_h + seg_gap;
    } else {
        h = Snap(std::max(min_h, std::max(block, ctrl_h) + 2.0f * vpad));
        label_y = r.y0 + (h - block) * 0.5f;
        ctrl_x = r.x1 - pad - ctrl_w;
        ctrl_y = r.y0 + (h - ctrl_h) * 0.5f;
    }
    r.h = h;

    // Search hand-off.
    const bool hit = meta.id && *meta.id && ConsumeSettingFocus(meta.id);
    if (hit) {
        r.want_focus = true;
        r.scroll = true;
    }

    ImDrawList* dl = r.dl;
    const ImVec2 a(r.x0, r.y0), b(r.x1, r.y0 + h);
    if (place.divider) DrawRowDivider(dl, r.x0, r.x1, r.y0);
    const bool hovered = ImGui::IsMouseHoveringRect(a, b) &&
                         ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    // Last frame's focus-within, re-checked against this frame's highlight state.
    const bool fw_prev = st->GetBool(Salt(r.id, kSaltFocusWithin), false) && ImGui::GetIO().NavVisible;
    const float wash = motion::Tween(Salt(r.id, kSaltWash), (hovered || fw_prev) ? 1.0f : 0.0f, t.dur_fast);
    const float pulse = motion::Pulse(Salt(r.id, kSaltPulse), hit, t.dur_slow * 5.0f);
    DrawRowWash(dl, ImVec2(a.x, a.y + (place.divider ? Hairline() : 0.0f)), b, wash, pulse);

    const float lx = r.x0 + pad;
    draw::TextEllipsis(dl, fl, fl->FontSize, ImVec2(Snap(lx), Snap(label_y)), A(t.text_primary),
                       meta.label ? meta.label : "", label_w);
    if (desc) DrawText(dl, fd, ImVec2(lx, label_y + label_h + desc_gap), A(t.text_tertiary), desc, nullptr, label_w);

    ImGui::SetCursorScreenPos(ImVec2(Snap(ctrl_x), Snap(ctrl_y)));
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(ctrl_w);
    if (r.want_focus && !r.defer_focus) {
        ImGui::SetKeyboardFocusHere();
        r.want_focus = false;
    }
}

void EndRowImpl() {
    RowCtx& r = g_row;
    if (!r.active) return;
    g_rowctl.active = false;  // an unclosed BeginRowControls ends with the row
    // The caller's single control is the last item of the group.
    if (VisibleFocus(ImGui::IsItemFocused()) || ImGui::IsItemActive()) r.focus_within = true;
    ImGui::EndGroup();
    ImGuiStorage* st = ImGui::GetStateStorage();
    if (r.measure) {
        const ImVec2 sz = ImGui::GetItemRectSize();
        st->SetFloat(Salt(r.id, kSaltCtrlW), sz.x);
        st->SetFloat(Salt(r.id, kSaltCtrlH), sz.y);
    }
    st->SetBool(Salt(r.id, kSaltFocusWithin), r.focus_within);
    RowPlace p{};
    p.x0 = r.x0;
    p.x1 = r.x1;
    p.y0 = r.y0;
    p.gap_after = r.gap_after;
    p.card = CurrentCard();
    FinishRow(p, r.h);
    if (r.scroll) ImGui::SetScrollHereY(0.3f);
    r.active = false;
    ImGui::PopID();
}

// ---------------------------------------------------------------------------------------------------------
// Control internals

float SegmentHeight() { return Compact() ? Dp(T().control_height) : Dp(T().control_height + 2.0f); }

bool SegmentedImpl(const char* id, int* current, const char* const* labels, int count, float width) {
    if (!labels || count <= 0) return false;
    const Theme& t = T();
    ImGui::PushID(id);
    const ImGuiID gid = ImGui::GetID("##seg");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const float w = std::max(Dp(40) * float(count), width > 0.0f ? width : ImGui::CalcItemWidth());
    const float h = SegmentHeight();
    const float pad = Dp(3), gap = Dp(2);
    const float rt = Software() ? Dp(t.radius_md) : Dp(t.radius_md + 1.0f);
    const float rs = std::max(0.0f, rt - pad + Dp(1));
    const float seg_w = (w - 2.0f * pad - gap * float(count - 1)) / float(count);
    const float seg_h = h - 2.0f * pad;
    const int sel = current ? *current : -1;

    draw::Panel(dl, p, ImVec2(p.x + w, p.y + h), rt, A(TrackFill()), 0);
    if (sel >= 0 && sel < count) {
        const float target = pad + float(sel) * (seg_w + gap);
        const float x = motion::Tween(Salt(gid, kSaltPill), target, t.dur_normal);
        SelectionPill(dl, ImVec2(Snap(p.x + x), p.y + pad), ImVec2(Snap(p.x + x + seg_w), p.y + pad + seg_h), rs);
    }

    // Focus entering from outside (D-pad / keys from the row above or below, Tab) lands on whichever segment
    // is spatially nearest; it is redirected to the selected segment with SetKeyboardFocusHere. "From outside"
    // = no segment of this control was focused last frame. While a redirect is pending, the ring and hover
    // styling are shown on the selected segment, so the hand-over does not flash. A Left / Right press cancels
    // a pending redirect (the user is moving on their own), and nothing happens without visible navigation
    // (mouse clicks, programmatic focus) or while a mouse button is down.
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID last_key = Salt(gid, kSaltSegLast), redirect_key = Salt(gid, kSaltSegRedirect);
    const int last_focused = st->GetInt(last_key, -1);
    const bool valid_sel = sel >= 0 && sel < count;
    const bool user_lr = ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_RightArrow) ||
                         ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight);
    bool redirect = valid_sel && !user_lr && st->GetInt(redirect_key, 0) != 0;
    bool redirect_now = redirect;  // issue the request when the loop reaches the selected segment
    bool redirect_issued = false;
    int focused_now = -1;
    ImVec2 ring_a[2], ring_b[2];   // [0] focused segment, [1] selected segment
    bool have_ring[2] = {false, false};

    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const float sx = Snap(p.x + pad + float(i) * (seg_w + gap));
        const float ex = Snap(p.x + pad + float(i) * (seg_w + gap) + seg_w);
        ImGui::SetCursorScreenPos(ImVec2(sx, p.y + pad));
        if (g_row.active && g_row.want_focus && g_row.defer_focus && (i == sel || (sel < 0 && i == 0))) {
            ImGui::SetKeyboardFocusHere();
            g_row.want_focus = false;
            redirect = redirect_now = false;  // the search hand-off already targets the selected segment
        }
        if (redirect_now && i == sel) {
            ImGui::SetKeyboardFocusHere();
            redirect_now = false;
            redirect_issued = true;
        }
        ImGui::PushID(i);
        const bool pressed = ImGui::InvisibleButton("##s", ImVec2(std::max(1.0f, ex - sx), seg_h));
        const ImGuiID iid = ImGui::GetItemID();
        const bool hov_raw = ImGui::IsItemHovered();
        const bool foc = ImGui::IsItemFocused();
        if (foc) focused_now = i;
        if (foc && valid_sel && i != sel && last_focused < 0 && !redirect && ImGui::GetIO().NavVisible &&
            !ImGui::IsAnyMouseDown() && !user_lr) {
            redirect = true;
            if (sel > i) redirect_now = true;  // still ahead in this loop: redirect this frame
        }
        const bool masked = redirect && foc && i != sel;
        const bool hov = hov_raw && !masked;
        MarkRowFocus(VisibleFocus(foc) || ImGui::IsItemActive());
        if (pressed && current && *current != i) {
            *current = i;
            changed = true;
        }
        const bool is_sel = i == sel;
        if (foc) {
            ring_a[0] = ImVec2(sx, p.y + pad);
            ring_b[0] = ImVec2(ex, p.y + pad + seg_h);
            have_ring[0] = true;
        }
        if (is_sel) {
            ring_a[1] = ImVec2(sx, p.y + pad);
            ring_b[1] = ImVec2(ex, p.y + pad + seg_h);
            have_ring[1] = true;
        }
        const float hv = HoverTween(iid, hov && !is_sel);
        if (hv > 0.001f) {
            draw::Panel(dl, ImVec2(sx, p.y + pad), ImVec2(ex, p.y + pad + seg_h), rs,
                        A(MulAlpha(t.glass_subtle, 1.6f * hv)), 0);
        }
        const char* label = labels[i] ? labels[i] : "";
        const float inner = Dp(4);
        // The selected label is semibold; when that does not fit a narrow segment, the regular face is
        // tried before an ellipsis.
        ImFont* f = is_sel ? FontStrong() : FontBody();
        if (is_sel && TextSize(f, label).x > (ex - sx) - 2.0f * inner) f = FontBody();
        const ImU32 col = is_sel ? t.text_primary : Mix(t.text_secondary, t.text_primary, hv);
        const float ty = p.y + pad + (seg_h - f->FontSize) * 0.5f;
        DrawTextCentered(dl, f, sx + inner, ex - inner, ty, A(col), label);
        ImGui::PopID();
    }
    if (focused_now >= 0) {
        const int k = (redirect && have_ring[1]) ? 1 : 0;
        if (have_ring[k]) draw::FocusRing(dl, ring_a[k], ring_b[k], rs);
    }
    st->SetInt(last_key, focused_now);
    st->SetInt(redirect_key, (redirect && !redirect_issued && focused_now >= 0) ? 1 : 0);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
    return changed;
}

template <typename V>
bool SliderImpl(const char* id, V* v, V lo, V hi, const char* format, bool is_int) {
    const Theme& t = T();
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = ImGui::CalcItemWidth();
    const float box_w = Dp(64), box_gap = Dp(14);
    const bool with_box = w >= box_w + box_gap + Dp(80);
    const float track_w = std::max(Dp(40), with_box ? w - box_w - box_gap : w);
    const float knob_r = Dp(8);
    if (!format) format = is_int ? "%d" : "%.2f";

    // Native slider for all input; its own rendering is made invisible for this one item.
    const ImU32 clear = IM_COL32(0, 0, 0, 0);
    const ImGuiCol hidden[] = {ImGuiCol_FrameBg,          ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive,
                               ImGuiCol_SliderGrab,       ImGuiCol_SliderGrabActive, ImGuiCol_Text,
                               ImGuiCol_NavHighlight};
    for (ImGuiCol c : hidden) ImGui::PushStyleColor(c, clear);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 2.0f * knob_r);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    // The hidden frame and grab are transparent (never drawn); zero rounding keeps them off the slow path anyway.
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, Software() ? 0.0f : ImGui::GetStyle().FrameRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, Software() ? 0.0f : ImGui::GetStyle().GrabRounding);
    ImGui::SetNextItemWidth(track_w);
    const ImGuiSliderFlags flags = ImGuiSliderFlags_NoInput | ImGuiSliderFlags_AlwaysClamp;
    bool changed;
    V fallback = lo;
    if (!v) v = &fallback;
    if constexpr (std::is_same_v<V, int>) {
        changed = ImGui::SliderInt("##s", v, lo, hi, format, flags);
    } else {
        changed = ImGui::SliderFloat("##s", v, lo, hi, format, flags);
    }
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(int(sizeof(hidden) / sizeof(hidden[0])));

    const ImGuiID iid = ImGui::GetItemID();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const bool hov = ImGui::IsItemHovered();
    const bool act = ImGui::IsItemActive();
    const bool foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc) || act);

    // Mirror Dear ImGui's mapping (SliderBehaviorT) so the knob sits exactly under the mouse.
    const float value = float(*v);
    float frac = (hi == lo) ? 0.0f : (value - float(lo)) / (float(hi) - float(lo));
    frac = std::clamp(frac, 0.0f, 1.0f);
    const float grab_padding = 2.0f;
    const float slider_sz = (b.x - a.x) - 2.0f * grab_padding;
    float grab_sz = 2.0f * knob_r;
    if (is_int) {
        const float range = std::fabs(float(hi) - float(lo));
        grab_sz = std::max(slider_sz / (range + 1.0f), grab_sz);
    }
    grab_sz = std::min(grab_sz, slider_sz);
    const float umin = a.x + grab_padding + grab_sz * 0.5f;
    const float umax = b.x - grab_padding - grab_sz * 0.5f;
    const float shown = motion::Tween(Salt(iid, kSaltKnob), frac, act ? 0.0f : t.dur_fast);
    const float kx = umin + (umax - umin) * shown;
    const float cy = Snap((a.y + b.y) * 0.5f);

    const float th = std::max(2.0f, Dp(4));
    const float tx0 = umin - knob_r, tx1 = umax + knob_r;
    const ImU32 off = Mix(t.neutral[3], t.neutral[4], 0.6f);
    draw::Panel(dl, ImVec2(tx0, cy - th * 0.5f), ImVec2(tx1, cy + th * 0.5f), th * 0.5f, A(off), 0);
    if (kx > tx0 + 0.5f) {
        draw::Panel(dl, ImVec2(tx0, cy - th * 0.5f), ImVec2(kx, cy + th * 0.5f), th * 0.5f, A(t.accent_bright), 0);
    }
    const float hv = HoverTween(iid, hov || act);
    const float r = knob_r + Dp(1) * hv;
    if (!Software() && hv > 0.001f) {
        draw::Glow(dl, ImVec2(kx - r, cy - r), ImVec2(kx + r, cy + r), r, Dp(5), A(WithAlpha(t.accent_bright, 0.35f * hv)));
    }
    const ImU32 bright_hi = Mix(t.accent_bright, IM_COL32(255, 255, 255, 255), 0.25f);
    const ImU32 knob = act ? bright_hi : Mix(t.accent_bright, bright_hi, 0.6f * hv);
    dl->AddCircleFilled(ImVec2(kx, cy), r, A(knob), 24);
    if (foc) draw::FocusRing(dl, ImVec2(tx0, a.y), ImVec2(tx1, b.y), Dp(t.radius_sm));

    if (with_box) {
        char buf[64];
        if constexpr (std::is_same_v<V, int>) std::snprintf(buf, sizeof(buf), format, *v);
        else std::snprintf(buf, sizeof(buf), format, double(*v));
        ImGui::SameLine(0.0f, box_gap);
        const ImVec2 bp = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(box_w, b.y - a.y));
        const float bh = std::min(b.y - a.y, Dp(26));
        const ImVec2 ba(bp.x, Snap(cy - bh * 0.5f)), bb(bp.x + box_w, Snap(cy - bh * 0.5f) + bh);
        draw::Panel(dl, ba, bb, Dp(t.radius_sm), A(t.raised), A(t.border));
        ImFont* f = FontStrong();
        const float tw = TextSize(f, buf).x;
        const float pad = Dp(10);
        if (tw <= box_w - 2.0f * pad) {
            DrawText(dl, f, ImVec2(bb.x - pad - tw, ba.y + (bh - f->FontSize) * 0.5f), A(t.text_primary), buf);
        } else {
            draw::TextEllipsis(dl, f, f->FontSize, ImVec2(ba.x + Dp(4), Snap(ba.y + (bh - f->FontSize) * 0.5f)),
                               A(t.text_primary), buf, box_w - Dp(8));
        }
    }
    ImGui::PopID();
    return changed;
}

// Square icon button shared by IconButton and the InfoBar close button.
bool IconButtonImpl(const char* id, Icon icon, const char* tooltip, float side) {
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(side, side));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive(), foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc) || act);
    const float hv = HoverTween(iid, hov), av = ActiveTween(iid, act);
    const float r = Dp(t.radius_sm);
    const ImVec2 b(p.x + side, p.y + side);
    if (hv > 0.001f || av > 0.001f) {
        const ImU32 fill = Mix(MulAlpha(t.raised_hover, hv), t.raised_active, av);
        draw::Panel(dl, p, b, r, A(fill), 0);
    }
    const float isz = std::round(side * 0.5f);
    const ImU32 col = Mix(t.text_secondary, t.text_primary, std::max(hv, av));
    if (CanDrawIcon(icon)) {
        DrawIcon(dl, ImVec2(p.x + (side - isz) * 0.5f, p.y + (side - isz) * 0.5f), isz, icon, A(col));
    } else if (tooltip && *tooltip) {
        // No glyph at all: the first letter of the tooltip keeps the button identifiable.
        ImFont* f = FontStrong();
        const char* e = NextCodepoint(tooltip);
        DrawTextCentered(dl, f, p.x, b.x, p.y + (side - f->FontSize) * 0.5f, A(col), tooltip, e);
    }
    if (foc) draw::FocusRing(dl, p, b, r);
    if (tooltip && *tooltip) ImGui::SetItemTooltip("%s", tooltip);
    return pressed;
}

// ---------------------------------------------------------------------------------------------------------
// Input glyphs

enum class CapShape : uint8_t { Text, Cross, Circle, Square, Triangle };
struct CapGlyph {
    const char* text;
    CapShape shape;
};

bool EqualsFold(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = char(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = char(y - 'A' + 'a');
        if (x != y) return false;
    }
    return *a == *b;
}

// Semantic button -> glyph per pad family. Columns: Xbox, PlayStation, Nintendo, SteamDeck, Keyboard.
// Face buttons are positional (SDL3 south / east / west / north): semantic "A" is the south button, which
// Nintendo pads label B. PlayStation face buttons are drawn as vector shapes. Unknown names pass through.
struct GlyphRow {
    const char* names[3];
    CapGlyph glyph[5];
};
const GlyphRow kGlyphs[] = {
    {{"A", "South", nullptr},
     {{"A", CapShape::Text}, {"", CapShape::Cross}, {"B", CapShape::Text}, {"A", CapShape::Text}, {"Enter", CapShape::Text}}},
    {{"B", "East", nullptr},
     {{"B", CapShape::Text}, {"", CapShape::Circle}, {"A", CapShape::Text}, {"B", CapShape::Text}, {"Esc", CapShape::Text}}},
    {{"X", "West", nullptr},
     {{"X", CapShape::Text}, {"", CapShape::Square}, {"Y", CapShape::Text}, {"X", CapShape::Text}, {"Space", CapShape::Text}}},
    {{"Y", "North", nullptr},
     {{"Y", CapShape::Text}, {"", CapShape::Triangle}, {"X", CapShape::Text}, {"Y", CapShape::Text}, {"Tab", CapShape::Text}}},
    {{"LB", "L1", nullptr},
     {{"LB", CapShape::Text}, {"L1", CapShape::Text}, {"L", CapShape::Text}, {"L1", CapShape::Text}, {"PgUp", CapShape::Text}}},
    {{"RB", "R1", nullptr},
     {{"RB", CapShape::Text}, {"R1", CapShape::Text}, {"R", CapShape::Text}, {"R1", CapShape::Text}, {"PgDn", CapShape::Text}}},
    {{"LT", "L2", nullptr},
     {{"LT", CapShape::Text}, {"L2", CapShape::Text}, {"ZL", CapShape::Text}, {"L2", CapShape::Text}, {"LT", CapShape::Text}}},
    {{"RT", "R2", nullptr},
     {{"RT", CapShape::Text}, {"R2", CapShape::Text}, {"ZR", CapShape::Text}, {"R2", CapShape::Text}, {"RT", CapShape::Text}}},
    {{"Start", "Menu", "Options"},
     {{"MENU", CapShape::Text}, {"OPTIONS", CapShape::Text}, {"+", CapShape::Text}, {"MENU", CapShape::Text}, {"Enter", CapShape::Text}}},
    {{"Back", "View", "Select"},
     {{"VIEW", CapShape::Text}, {"CREATE", CapShape::Text}, {"-", CapShape::Text}, {"VIEW", CapShape::Text}, {"Ctrl+F", CapShape::Text}}},
};

CapGlyph MapButton(const char* name, PadStyle style) {
    for (const GlyphRow& row : kGlyphs) {
        for (const char* n : row.names) {
            if (n && EqualsFold(n, name)) return row.glyph[int(style)];
        }
    }
    return CapGlyph{name, CapShape::Text};
}

float CapHeight() { return Dp(18); }

float CapWidth(const CapGlyph& g) {
    if (g.shape != CapShape::Text) return Dp(22);
    return std::max(Dp(20), TextSize(FontCaptionStrong(), g.text).x + 2.0f * Dp(6));
}

void DrawCap(ImDrawList* dl, ImVec2 p, const CapGlyph& g) {
    const Theme& t = T();
    const float w = CapWidth(g), h = CapHeight();
    const ImVec2 b(p.x + w, p.y + h);
    draw::Panel(dl, p, b, h * 0.5f, A(t.raised), A(t.border_strong));
    const ImU32 col = A(t.text_primary);
    const ImVec2 c(Snap(p.x + w * 0.5f), Snap(p.y + h * 0.5f));
    const float s = Dp(4.5f), th = std::max(1.0f, Dp(1.4f));
    switch (g.shape) {
        case CapShape::Text: {
            ImFont* f = FontCaptionStrong();
            DrawTextCentered(dl, f, p.x, b.x, p.y + (h - f->FontSize) * 0.5f, col, g.text);
            break;
        }
        case CapShape::Cross:
            dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), col, th);
            dl->AddLine(ImVec2(c.x + s, c.y - s), ImVec2(c.x - s, c.y + s), col, th);
            break;
        case CapShape::Circle: dl->AddCircle(c, s, col, 20, th); break;
        case CapShape::Square: dl->AddRect(ImVec2(c.x - s + 0.5f, c.y - s + 0.5f), ImVec2(c.x + s - 0.5f, c.y + s - 0.5f), col, 0.0f, 0, th); break;
        case CapShape::Triangle:
            dl->AddTriangle(ImVec2(c.x, c.y - s), ImVec2(c.x + s * 1.1f, c.y + s * 0.8f), ImVec2(c.x - s * 1.1f, c.y + s * 0.8f),
                            col, th);
            break;
    }
}

// Splits "LB RB" into its space-separated tokens and maps each one.
int MapHint(const char* button, PadStyle style, CapGlyph* out, char storage[][16], int max) {
    int n = 0;
    for (const char* s = button ? button : ""; *s && n < max;) {
        while (*s == ' ') ++s;
        const char* e = s;
        while (*e && *e != ' ') ++e;
        if (e > s) {
            const size_t len = std::min(size_t(e - s), size_t(15));
            std::memcpy(storage[n], s, len);
            storage[n][len] = '\0';
            out[n] = MapButton(storage[n], style);
            ++n;
        }
        s = e;
    }
    return n;
}

// Badge geometry and drawing, shared by Badge and StatusRow.
ImVec2 BadgeSize(const char* text) {
    return ImVec2(TextSize(FontCaptionStrong(), text ? text : "").x + 2.0f * Dp(8), Dp(20));
}
void DrawBadge(ImDrawList* dl, ImVec2 p, const char* text, Severity severity) {
    const Tone& tone = ToneOf(severity);
    ImFont* f = FontCaptionStrong();
    const ImVec2 sz = BadgeSize(text);
    draw::Panel(dl, p, ImVec2(p.x + sz.x, p.y + sz.y), sz.y * 0.5f, A(MulAlpha(tone.bg, 1.4f)), A(tone.border));
    DrawText(dl, f, ImVec2(p.x + Dp(8), p.y + (sz.y - f->FontSize) * 0.5f), A(tone.fg), text ? text : "");
}

// Button geometry, shared by Button and ButtonSize.
struct ButtonGeom {
    ImFont* font;
    const char* end;  // end of the visible label (before "##")
    float tw, isz, igap, padx;
    bool has_icon;
    ImVec2 size;
};
ButtonGeom MeasureButton(const char* label, ButtonKind kind, ImVec2 size_px, Icon icon) {
    const Theme& t = T();
    ButtonGeom g{};
    const bool cta = kind == ButtonKind::Cta;
    g.font = FontStrong();
    g.end = LabelEnd(label);
    g.tw = TextSize(g.font, label, g.end).x;
    g.has_icon = icon != Icon::None && HasIcons();
    g.isz = Dp(16);
    g.igap = (g.has_icon && g.tw > 0.0f) ? Dp(8) : 0.0f;
    g.padx = cta ? Dp(22) : (Compact() ? Dp(10) : Dp(12));
    float w = std::ceil(2.0f * g.padx + g.tw + (g.has_icon ? g.isz + g.igap : 0.0f));
    float h = cta ? Dp(44) : Dp(t.control_height);
    if (size_px.x > 0.0f) w = size_px.x;
    else if (size_px.x < 0.0f) w = std::max(1.0f, AvailW() + size_px.x);
    if (size_px.y > 0.0f) h = size_px.y;
    else if (size_px.y < 0.0f) h = std::max(1.0f, ImGui::GetContentRegionAvail().y + size_px.y);
    g.size = ImVec2(w, h);
    return g;
}

}  // namespace

// =========================================================================================================
// Navigation

int NavRail(const char* id, const NavItem* items, int count, int selected, float width_px) {
    if (!items || count <= 0) return -1;
    const Theme& t = T();
    ImGui::PushID(id);
    const ImGuiID rid = ImGui::GetID("##rail");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const bool collapsed = width_px < t.dp(t.rail_width);
    const float padx = collapsed ? Dp(8) : Dp(10);
    const float item_h = Dp(t.control_height + 4.0f);
    const float item_gap = Dp(2);
    const float iw = std::max(1.0f, width_px - 2.0f * padx);
    const float inner = Dp(10);
    const float isz = Dp(16);
    const bool icons = HasIcons();
    ImFont* fc = FontCaptionStrong();
    ImFont* fb = FontBody();
    ImFont* fs = FontStrong();

    // Pre-pass: vertical position of every item (group captions in between).
    std::vector<float> ys(static_cast<size_t>(count), 0.0f);
    std::vector<uint8_t> caption(size_t(count), 0);
    float y = 0.0f;
    for (int i = 0; i < count; ++i) {
        const char* g = items[i].group;
        const char* pg = i > 0 ? items[i - 1].group : nullptr;
        const bool new_group = g && *g && (i == 0 || !pg || std::strcmp(g, pg) != 0);
        if (new_group) {
            caption[size_t(i)] = 1;
            if (!collapsed) y += (i == 0 ? Dp(4) : Dp(14)) + fc->FontSize + Dp(6);
            else if (i > 0) y += Dp(14);
        }
        ys[size_t(i)] = y;
        y += item_h + item_gap;
    }
    const float total = std::max(1.0f, y - item_gap);

    // Selection indicator: accent wash + 3 dp mark, sliding between items.
    const float r = Software() ? Dp(t.radius_sm) : Dp(t.radius_md);
    if (selected >= 0 && selected < count) {
        const float sy = motion::Tween(Salt(rid, kSaltMark), ys[size_t(selected)], t.dur_normal);
        const ImVec2 a(o.x + padx, Snap(o.y + sy)), b(o.x + padx + iw, Snap(o.y + sy) + item_h);
        draw::Panel(dl, a, b, r, A(t.accent_subtle), 0);
        const float mw = std::max(2.0f, Dp(3));
        draw::Fill(dl, ImVec2(a.x, a.y + Dp(8)), ImVec2(a.x + mw, b.y - Dp(8)), mw * 0.5f, A(t.accent_bright));
    }

    int clicked = -1;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    for (int i = 0; i < count; ++i) {
        const NavItem& it = items[i];
        const float iy = Snap(o.y + ys[size_t(i)]);
        if (caption[size_t(i)]) {
            if (!collapsed) {
                DrawCaps(dl, fc, ImVec2(o.x + padx + inner, iy - Dp(6) - fc->FontSize), A(t.text_tertiary), it.group,
                         Dp(1), iw - inner);
            } else if (i > 0) {
                const float ly = iy - Dp(7);
                dl->AddRectFilled(ImVec2(o.x + padx + Dp(8), ly), ImVec2(o.x + padx + iw - Dp(8), ly + Hairline()),
                                  A(t.divider));
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x + padx, iy));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##nav", ImVec2(iw, item_h))) clicked = i;
        const ImGuiID iid = ImGui::GetItemID();
        const bool hov = ImGui::IsItemHovered();
        const bool sel = i == selected;
        const float hv = HoverTween(iid, hov && !sel);
        const ImVec2 a(o.x + padx, iy), b(o.x + padx + iw, iy + item_h);
        if (hv > 0.001f) draw::Panel(dl, a, b, r, A(MulAlpha(t.glass_subtle, 1.6f * hv)), 0);
        const ImU32 col = A(sel ? t.text_primary : Mix(t.text_secondary, t.text_primary, hv));
        const bool has_icon = icons && it.icon != Icon::None;
        if (!collapsed) {
            float x = a.x + inner;
            if (has_icon) {
                draw::IconGlyph(dl, ImVec2(x, iy + (item_h - isz) * 0.5f), isz, it.icon, col);
                x += isz + Dp(10);
            }
            ImFont* f = sel ? fs : fb;
            const float right = b.x - inner - (it.attention ? Dp(12) : 0.0f);
            draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(x), Snap(iy + (item_h - f->FontSize) * 0.5f)), col,
                               it.label ? it.label : "", std::max(1.0f, right - x));
            if (it.attention) dl->AddCircleFilled(ImVec2(b.x - inner - Dp(3), iy + item_h * 0.5f), Dp(3), A(t.accent_bright), 12);
        } else {
            if (has_icon) {
                draw::IconGlyph(dl, ImVec2(a.x + (iw - isz) * 0.5f, iy + (item_h - isz) * 0.5f), isz, it.icon, col);
            } else if (it.label && *it.label) {
                DrawTextCentered(dl, fs, a.x, b.x, iy + (item_h - fs->FontSize) * 0.5f, col, it.label,
                                 NextCodepoint(it.label));
            }
            if (it.attention) dl->AddCircleFilled(ImVec2(a.x + iw * 0.5f + Dp(10), iy + Dp(9)), Dp(3), A(t.accent_bright), 12);
            if (it.label && *it.label) ImGui::SetItemTooltip("%s", it.label);
        }
        ImGui::PopID();
    }
    ImGui::PopItemFlag();
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(width_px, total));
    ImGui::PopID();
    return clicked;
}

int TabStrip(const char* id, const NavItem* items, int count, int selected, float tab_width_px) {
    if (!items || count <= 0) return -1;
    const Theme& t = T();
    ImGui::PushID(id);
    const ImGuiID tid = ImGui::GetID("##tabs");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const float avail = AvailW();
    const float h = Dp(t.tabstrip_height);
    const float pad = Dp(4);
    const float isz = Dp(16), igap = Dp(8);
    const bool icons = HasIcons();
    ImFont* fb = FontBody();
    ImFont* fs = FontStrong();

    float widest = 0.0f;
    for (int i = 0; i < count; ++i) {
        float w = TextSize(fs, items[i].label ? items[i].label : "").x;
        if (icons && items[i].icon != Icon::None) w += isz + igap;
        widest = std::max(widest, w);
    }
    const bool fixed = tab_width_px > 0.0f;
    float tab_w = fixed ? tab_width_px : std::max(Dp(96), std::ceil(widest + Dp(36)));
    float track_w = float(count) * tab_w + 2.0f * pad;
    if (!fixed && track_w > avail) {
        tab_w = std::floor((avail - 2.0f * pad) / float(count));
        track_w = float(count) * tab_w + 2.0f * pad;
    }
    const float x0 = Snap(o.x + (avail - track_w) * 0.5f);
    const float ph = h - 2.0f * pad;
    const float pr = ph * 0.5f;
    draw::Panel(dl, ImVec2(x0, o.y), ImVec2(x0 + track_w, o.y + h), h * 0.5f, A(TrackFill()), A(t.border));
    if (selected >= 0 && selected < count) {
        const float px = motion::Tween(Salt(tid, kSaltPill), float(selected) * tab_w, t.dur_normal);
        const float sx = Snap(x0 + pad + px);
        SelectionPill(dl, ImVec2(sx, o.y + pad), ImVec2(sx + tab_w, o.y + pad + ph), pr);
    }

    int clicked = -1;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    for (int i = 0; i < count; ++i) {
        const NavItem& it = items[i];
        const float tx = x0 + pad + float(i) * tab_w;
        ImGui::SetCursorScreenPos(ImVec2(tx, o.y + pad));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tab", ImVec2(tab_w, ph))) clicked = i;
        const ImGuiID iid = ImGui::GetItemID();
        const bool sel = i == selected;
        const float hv = HoverTween(iid, ImGui::IsItemHovered() && !sel);
        const ImVec2 a(tx, o.y + pad), b(tx + tab_w, o.y + pad + ph);
        if (hv > 0.001f) draw::Panel(dl, a, b, pr, A(MulAlpha(t.glass_subtle, 1.6f * hv)), 0);
        ImFont* f = sel ? fs : fb;
        const ImU32 col = A(sel ? t.text_primary : Mix(t.text_secondary, t.text_primary, hv));
        const char* label = it.label ? it.label : "";
        const bool has_icon = icons && it.icon != Icon::None;
        const float lw = TextSize(f, label).x + (has_icon ? isz + igap : 0.0f);
        const float inner = Dp(10);
        float x = a.x + std::max(inner, (tab_w - lw) * 0.5f);
        if (has_icon) {
            draw::IconGlyph(dl, ImVec2(x, a.y + (ph - isz) * 0.5f), isz, it.icon, col);
            x += isz + igap;
        }
        draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(x), Snap(a.y + (ph - f->FontSize) * 0.5f)), col, label,
                           std::max(1.0f, b.x - inner - x));
        if (it.attention) dl->AddCircleFilled(ImVec2(b.x - Dp(12), a.y + Dp(8)), Dp(3), A(t.accent_bright), 12);
        ImGui::PopID();
    }
    ImGui::PopItemFlag();
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(avail, h));
    ImGui::PopID();
    return clicked;
}

// =========================================================================================================
// Page structure

void PageHeader(const char* title, const char* description, Icon icon) {
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = AvailW();
    ImFont* ft = FontTitle();
    ImFont* fb = FontBody();
    float x = p.x;
    if (HasIcons() && icon != Icon::None) {
        const float isz = Dp(22);
        draw::IconGlyph(dl, ImVec2(x, p.y + (ft->FontSize - isz) * 0.5f), isz, icon, A(t.accent_bright));
        x += isz + Dp(10);
    }
    DrawText(dl, ft, ImVec2(x, p.y), A(t.text_primary), title ? title : "");
    float h = ft->FontSize;
    if (description && *description) {
        const float gap = Dp(4);
        const float dw = std::max(1.0f, w - (x - p.x));
        DrawText(dl, fb, ImVec2(x, p.y + h + gap), A(t.text_secondary), description, nullptr, dw);
        h += gap + TextSize(fb, description, nullptr, dw).y;
    }
    ImGui::Dummy(ImVec2(w, h + Dp(6)));
}

namespace {
void SectionHeaderImpl(const char* title, const char* subtitle, Icon icon) {
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = AvailW();
    ImFont* fs = FontCaptionStrong();
    ImFont* fc = FontCaption();
    const float top = Compact() ? Dp(2) : Dp(6);
    const float y = p.y + top;
    float x = p.x + Dp(4);
    if (HasIcons() && icon != Icon::None) {
        const float isz = Dp(14);
        draw::IconGlyph(dl, ImVec2(x, y + (fs->FontSize - isz) * 0.5f), isz, icon, A(t.text_secondary));
        x += isz + Dp(6);
    }
    const float tw = std::min(TextSize(fs, title ? title : "").x, w - (x - p.x));
    draw::TextEllipsis(dl, fs, fs->FontSize, ImVec2(Snap(x), Snap(y)), A(t.text_secondary), title ? title : "", tw + 1.0f);
    if (subtitle && *subtitle) {
        const float sx = x + tw + Dp(10);
        const float sw = p.x + w - sx;
        if (sw > Dp(40)) {
            draw::TextEllipsis(dl, fc, fc->FontSize, ImVec2(Snap(sx), Snap(y + fs->FontSize - fc->FontSize - Dp(1))),
                               A(t.text_tertiary), subtitle, sw);
        }
    }
    ImGui::Dummy(ImVec2(w, top + fs->FontSize + Dp(2)));
}
}  // namespace

void SectionHeader(const char* title, const char* subtitle) { SectionHeaderImpl(title, subtitle, Icon::None); }

void Spacer(int space_units) {
    const ImGuiStyle& s = ImGui::GetStyle();
    // The cursor already sits one ItemSpacing below the previous item; land exactly space(n) below it.
    const float extra = T().space(space_units) - s.ItemSpacing.y;
    if (extra < 0.0f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + extra);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(s.ItemSpacing.x, 0.0f));
    ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, extra)));
    ImGui::PopStyleVar();
}

bool BeginCard(const char* id, const char* title, Icon icon, float height_px) {
    const Theme& t = T();
    if (title && *title) SectionHeaderImpl(title, nullptr, icon);
    ImGui::PushID(id);
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const float w = Snap(AvailW());
    const float radius = Dp(t.radius_lg);
    CardCtx c;
    c.pad_x = RowPadX();
    c.pad_y = CardPadY();

    if (height_px > 0.0f) {
        draw::GlassPane(ImGui::GetWindowDrawList(), p, ImVec2(p.x + w, p.y + height_px), radius);
        if (!ImGui::BeginChild("##card", ImVec2(w, height_px), ImGuiChildFlags_None, ImGuiWindowFlags_None)) {
            ImGui::EndChild();
            ImGui::PopID();
            return false;
        }
        const ImVec2 cp = ImGui::GetCursorScreenPos();
        c.child = true;
        c.dl = ImGui::GetWindowDrawList();
        c.x0 = cp.x;
        c.x1 = cp.x + ImGui::GetContentRegionAvail().x;
        c.y0 = cp.y;
    } else {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const size_t depth = g_cards.size();
        if (g_splitters.size() <= depth) g_splitters.push_back(std::make_unique<ImDrawListSplitter>());
        c.splitter = g_splitters[depth].get();
        c.splitter->Split(dl, 2);
        c.splitter->SetCurrentChannel(dl, 1);
        c.dl = dl;
        c.x0 = p.x;
        c.x1 = p.x + w;
        c.y0 = p.y;
    }
    c.content_y0 = c.y0 + c.pad_y;
    ImGui::SetCursorScreenPos(ImVec2(c.x0, c.content_y0));
    ImGui::Indent(c.pad_x);
    g_cards.push_back(c);
    return true;
}

void EndCard() {
    if (g_cards.empty()) return;
    const CardCtx c = g_cards.back();
    g_cards.pop_back();
    const Theme& t = T();
    ImGui::Unindent(c.pad_x);
    const float sy = ImGui::GetStyle().ItemSpacing.y;
    const float cur = ImGui::GetCursorScreenPos().y;
    bool ends_with_row = c.rows > 0 && std::fabs(cur - (c.last_row_end + c.pad_y)) < 0.5f;
    float bottom;
    if (ends_with_row) bottom = c.last_row_end;
    else if (cur <= c.content_y0 + 0.5f) bottom = c.y0 + 2.0f * c.pad_y;
    else bottom = cur - sy + c.pad_y;
    bottom = Snap(bottom);

    if (c.child) {
        if (!ends_with_row && cur > c.content_y0 + 0.5f) ImGui::Dummy(ImVec2(1.0f, std::max(0.0f, c.pad_y - sy)));
        ImGui::EndChild();
        ImGui::PopID();
        return;
    }
    c.splitter->SetCurrentChannel(c.dl, 0);
    draw::GlassPane(c.dl, ImVec2(c.x0, c.y0), ImVec2(c.x1, bottom), Dp(t.radius_lg));
    c.splitter->Merge(c.dl);
    ImGui::SetCursorScreenPos(ImVec2(c.x0, c.y0));
    ImGui::Dummy(ImVec2(c.x1 - c.x0, bottom - c.y0));
    ImGui::PopID();
}

bool BeginAdvanced(const char* id, const char* label, int count) {
    char counted[128];
    if (count >= 0) {
        std::snprintf(counted, sizeof(counted), "%s (%d)", label ? label : "", count);
        label = counted;
    }
    const Theme& t = T();
    ImGui::PushID(id);
    const ImGuiID aid = ImGui::GetID("##adv");
    ImGuiStorage* st = ImGui::GetStateStorage();
    bool open = st->GetBool(aid, false);
    // A pending search jump may target a row inside: open (and stay open) so that row can consume it.
    // The rows are unknown until drawn, so any pending request opens every closed section it passes.
    if (!open && AnySettingFocusPending()) {
        open = true;
        st->SetBool(aid, true);
    }

    const RowPlace place = PlaceRow();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = Compact() ? Dp(t.row_compact_height) : Dp(38);
    const float pad = RowPadX();
    if (place.divider) DrawRowDivider(dl, place.x0, place.x1, place.y0);
    ImGui::SetCursorScreenPos(ImVec2(place.x0, place.y0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    const bool pressed = ImGui::InvisibleButton("##hdr", ImVec2(std::max(1.0f, place.x1 - place.x0), h));
    ImGui::PopStyleVar();
    const ImGuiID hid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), foc = ImGui::IsItemFocused();
    if (pressed) {
        open = !open;
        st->SetBool(aid, open);
    }
    const ImVec2 a(place.x0, place.y0 + (place.divider ? Hairline() : 0.0f)), b(place.x1, place.y0 + h);
    DrawRowWash(dl, a, b, motion::Tween(Salt(hid, kSaltWash), (hov || VisibleFocus(foc)) ? 1.0f : 0.0f, t.dur_fast), 0.0f);
    const bool show = open;
    const ImU32 col = A(Mix(t.text_secondary, t.text_primary, HoverTween(hid, hov)));
    const float isz = Dp(13);
    const float cy = place.y0 + h * 0.5f;
    DrawIcon(dl, ImVec2(place.x0 + pad, cy - isz * 0.5f), isz, show ? Icon::ChevronDown : Icon::ChevronRight, col);
    ImFont* f = FontBody();
    draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(place.x0 + pad + isz + Dp(8)), Snap(cy - f->FontSize * 0.5f)), col,
                       label ? label : "", std::max(1.0f, place.x1 - place.x0 - 2.0f * pad - isz - Dp(8)));
    if (foc) {
        draw::FocusRing(dl, ImVec2(a.x + Dp(4), a.y + Dp(2)), ImVec2(b.x - Dp(4), b.y - Dp(2)),
                        Software() ? Dp(t.radius_sm) : Dp(t.radius_md));
    }
    FinishRow(place, h);

    const ImGuiID fade = Salt(aid, kSaltFade);
    if (!show) {
        motion::Forget(fade);
        ImGui::PopID();
        return false;
    }
    // Start partly visible: the section reserves its full height on the first frame, so starting from 0 would
    // flash an empty block. Settled / reduced motion return 1 at once.
    const float alpha = motion::TweenFrom(fade, 0.4f, 1.0f, t.dur_normal);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * alpha);
    g_adv.push_back(AdvCtx{aid});
    return true;
}

void EndAdvanced() {
    if (g_adv.empty()) return;
    const AdvCtx c = g_adv.back();
    g_adv.pop_back();
    (void)c;
    ImGui::PopStyleVar();
    ImGui::PopID();
}

// =========================================================================================================
// Setting rows

void BeginSettingRow(const SettingMeta& meta) { BeginRowImpl(meta, ImVec2(0, 0), true, false, false); }
void EndSettingRow() { EndRowImpl(); }

bool ToggleRow(const SettingMeta& meta, bool* value) {
    BeginRowImpl(meta, ImVec2(Dp(40), Dp(22)), false, false, false);
    const bool changed = Toggle("##toggle", value);
    EndRowImpl();
    return changed;
}

bool ComboRow(const SettingMeta& meta, int* current, const char* const* items, int count) {
    BeginRowImpl(meta, ImVec2(0, 0), false, false, false);
    const bool changed = Combo("##combo", current, items, count);
    EndRowImpl();
    return changed;
}

bool SegmentedRow(const SettingMeta& meta, int* current, const char* const* labels, int count) {
    BeginRowImpl(meta, ImVec2(0, SegmentHeight()), false, true, true);
    const bool changed = Segmented("##seg", current, labels, count);
    EndRowImpl();
    return changed;
}

bool SliderIntRow(const SettingMeta& meta, int* value, int lo, int hi, const char* format) {
    BeginRowImpl(meta, ImVec2(0, 0), false, false, false);
    const bool changed = SliderInt("##slider", value, lo, hi, format);
    EndRowImpl();
    return changed;
}

bool SliderFloatRow(const SettingMeta& meta, float* value, float lo, float hi, const char* format) {
    BeginRowImpl(meta, ImVec2(0, 0), false, false, false);
    const bool changed = SliderFloat("##slider", value, lo, hi, format);
    EndRowImpl();
    return changed;
}

float RowControlWidth() {
    if (g_row.active) return g_row.cw;
    if (const CardCtx* c = CurrentCard()) return ColumnWidthFor(c->x0, c->x1);
    const float x = ImGui::GetCursorScreenPos().x;
    return ColumnWidthFor(x, x + ImGui::GetContentRegionAvail().x);
}

float CardInnerWidth() {
    if (const CardCtx* c = CurrentCard()) return std::max(1.0f, c->x1 - c->x0 - 2.0f * c->pad_x);
    return std::max(1.0f, ImGui::GetContentRegionAvail().x);
}

void BeginRowControls() {
    if (!g_row.active) return;
    ImGui::GetStateStorage()->SetBool(Salt(g_row.id, kSaltRowGroup), true);
    g_rowctl.active = true;
    g_rowctl.dl = ImGui::GetWindowDrawList();
    g_rowctl.x = ImGui::GetCursorScreenPos().x;
    g_rowctl.cy = g_row.y0 + g_row.h * 0.5f;
}

void EndRowControls() { g_rowctl.active = false; }

void NoteRowItem() { MarkRowFocus(VisibleFocus(ImGui::IsItemFocused()) || ImGui::IsItemActive()); }

void ValueRow(const SettingMeta& meta, const char* value, Icon icon, const char* tooltip) {
    const Theme& t = T();
    if (!value) value = "";
    ImFont* f = FontBody();
    const bool has_icon = HasIcons() && icon != Icon::None;
    const float isz = Dp(16), lead = has_icon ? isz + Dp(8) : 0.0f;
    const float full = TextSize(f, value).x;
    const float w = std::max(1.0f, std::min(full + lead, RowControlWidth()));
    const float h = std::max(f->FontSize, has_icon ? isz : 0.0f);
    BeginRowImpl(meta, ImVec2(w, h), false, false, false);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    ImGui::InvisibleButton("##value", ImVec2(w, h));
    const bool foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc));
    if (has_icon) draw::IconGlyph(dl, ImVec2(p.x, p.y + (h - isz) * 0.5f), isz, icon, A(t.text_secondary));
    draw::TextEllipsis(dl, f, f->FontSize, ImVec2(p.x + lead, Snap(p.y + (h - f->FontSize) * 0.5f)), A(t.text_secondary),
                       value, std::max(1.0f, w - lead));
    const char* tip = (tooltip && *tooltip) ? tooltip : (full + lead > w + 0.5f ? value : nullptr);
    if (tip && ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(Dp(420));
        ImGui::TextUnformatted(tip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    if (foc) RowFocusRing();
    EndRowImpl();
}

void StatusRow(const SettingMeta& meta, const char* badge_text, Severity severity) {
    const bool has_badge = badge_text && *badge_text;
    const ImVec2 sz = has_badge ? BadgeSize(badge_text) : ImVec2(1.0f, Dp(20));
    BeginRowImpl(meta, sz, false, false, false);
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    ImGui::InvisibleButton("##status", sz);
    const bool foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc));
    if (has_badge) DrawBadge(ImGui::GetWindowDrawList(), p, badge_text, severity);
    if (foc) RowFocusRing();
    EndRowImpl();
}

// =========================================================================================================
// Controls

bool Toggle(const char* id, bool* value) {
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 sz(Dp(40), Dp(22));
    RowCtlPlace(sz);
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const bool pressed = ImGui::InvisibleButton(id, sz);
    RowCtlAdvance(sz);
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive(), foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc) || act);
    if (pressed && value) *value = !*value;
    const bool on = value && *value;

    const float k = motion::Tween(Salt(iid, kSaltOn), on ? 1.0f : 0.0f, t.dur_normal);
    const float hv = HoverTween(iid, hov);
    const float av = ActiveTween(iid, act);
    const ImU32 off_col = Mix(Mix(t.neutral[4], t.neutral[5], 0.35f), t.neutral[5], hv);
    const ImU32 on_col = Mix(t.accent, t.accent_hover, hv);
    const float rr = sz.y * 0.5f;
    const ImVec2 b(p.x + sz.x, p.y + sz.y);
    draw::Panel(dl, p, b, rr, A(Mix(off_col, on_col, k)), 0);

    const float d = Dp(14);
    const float inset = std::round((sz.y - d) * 0.5f);
    const float kw = d + Dp(4) * av;  // the knob stretches while pressed
    const float travel = sz.x - 2.0f * inset - kw;
    const float kx = p.x + inset + travel * k;
    const ImVec2 ka(kx, p.y + inset), kb(kx + kw, p.y + inset + d);
    if (!Software()) draw::SoftShadow(dl, ka, kb, d * 0.5f, Dp(2), WithAlpha(IM_COL32(0, 0, 0, 255), 0.25f * ImGui::GetStyle().Alpha), 2);
    draw::Fill(dl, ka, kb, d * 0.5f, A(t.text_primary));
    if (foc) draw::FocusRing(dl, p, b, rr);
    return pressed && value;
}

bool Segmented(const char* id, int* current, const char* const* labels, int count) {
    return SegmentedImpl(id, current, labels, count, 0.0f);
}

bool SliderInt(const char* id, int* value, int lo, int hi, const char* format) {
    return SliderImpl<int>(id, value, lo, hi, format, true);
}

bool SliderFloat(const char* id, float* value, float lo, float hi, const char* format) {
    return SliderImpl<float>(id, value, lo, hi, format, false);
}

bool BeginCombo(const char* id, const char* preview) {
    const Theme& t = T();
    ImGui::PushID(id);
    const bool icons = HasIcons();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 fpad = ImGui::GetStyle().FramePadding;

    // Software tier: the native frame is made invisible and unrounded, and the kit draws the rounded frame
    // itself (draw::Fill / Stroke) into a channel below the combo's text once its state is known.
    const bool sw = Software();
    const ImU32 none = IM_COL32(0, 0, 0, 0);
    const std::pair<ImGuiCol, ImU32> colors[] = {
        {ImGuiCol_FrameBg, sw ? none : t.raised},
        {ImGuiCol_FrameBgHovered, sw ? none : t.raised_hover},
        {ImGuiCol_FrameBgActive, sw ? none : t.raised_active},
        {ImGuiCol_Button, sw ? none : t.raised},
        {ImGuiCol_ButtonHovered, sw ? none : t.raised_hover},
        {ImGuiCol_ButtonActive, sw ? none : t.raised_active},
        {ImGuiCol_Border, t.border},
        {ImGuiCol_NavHighlight, none},
    };
    const ImGuiStyle& style = ImGui::GetStyle();
    if (sw) {
        g_combo_splitter.Split(dl, 2);
        g_combo_splitter.SetCurrentChannel(dl, 1);
    }
    for (const auto& c : colors) ImGui::PushStyleColor(c.first, c.second);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, sw ? 0.0f : Hairline());
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, sw ? 0.0f : Dp(t.radius_sm));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, sw ? 0.0f : Dp(t.radius_md));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, sw ? 0.0f : style.ScrollbarRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, sw ? 0.0f : style.GrabRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Dp(6), Dp(6)));
    const ImGuiComboFlags flags = icons ? ImGuiComboFlags_NoArrowButton : ImGuiComboFlags_None;
    const bool open = ImGui::BeginCombo("##combo", icons ? nullptr : (preview ? preview : ""), flags);
    // Popping inside the popup's Begin/End is the Push/Begin/Pop/End pattern Dear ImGui allows.
    ImGui::PopStyleVar(6);
    ImGui::PopStyleColor(int(sizeof(colors) / sizeof(colors[0])));
    if (sw) {
        // With the popup open the last item is the popup window, so the frame shows its active state.
        const bool hov = !open && ImGui::IsItemHovered();
        const bool act = open || ImGui::IsItemActive();
        g_combo_splitter.SetCurrentChannel(dl, 0);
        draw::Panel(dl, p, ImVec2(p.x + w, p.y + h), Dp(t.radius_sm),
                    A(act ? t.raised_active : (hov ? t.raised_hover : t.raised)), A(t.border));
        g_combo_splitter.Merge(dl);
    }

    if (icons) {
        const float isz = Dp(14);
        ImFont* f = FontBody();
        const float tx = p.x + fpad.x;
        draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(tx), Snap(p.y + (h - f->FontSize) * 0.5f)), A(t.text_primary),
                           preview ? preview : "", std::max(1.0f, w - 2.0f * fpad.x - isz - Dp(6)));
        draw::IconGlyph(dl, ImVec2(p.x + w - fpad.x - isz + Dp(2), p.y + (h - isz) * 0.5f), isz, Icon::ChevronDown,
                        A(t.text_secondary));
    }
    if (!open) {
        const bool foc = ImGui::IsItemFocused();
        MarkRowFocus(VisibleFocus(foc) || ImGui::IsItemActive());
        if (foc) draw::FocusRing(dl, p, ImVec2(p.x + w, p.y + h), Dp(t.radius_sm));
        ImGui::PopID();
        return false;
    }
    MarkRowFocus(true);
    return true;
}

void EndCombo() {
    ImGui::EndCombo();
    ImGui::PopID();
}

bool Combo(const char* id, int* current, const char* const* items, int count) {
    const int cur = current ? *current : -1;
    const char* preview = (items && cur >= 0 && cur < count && items[cur]) ? items[cur] : "";
    bool changed = false;
    if (BeginCombo(id, preview)) {
        for (int i = 0; items && i < count; ++i) {
            ImGui::PushID(i);
            const bool sel = i == cur;
            if (ImGui::Selectable(items[i] ? items[i] : "", sel) && current && *current != i) {
                *current = i;
                changed = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        EndCombo();
    }
    return changed;
}

bool Button(const char* label, ButtonKind kind, ImVec2 size_px, Icon icon) {
    const Theme& t = T();
    if (!label) label = "";
    const bool cta = kind == ButtonKind::Cta;
    const ButtonGeom g = MeasureButton(label, kind, size_px, icon);
    ImFont* f = g.font;
    const char* end = g.end;
    const float tw = g.tw, isz = g.isz, igap = g.igap, padx = g.padx;
    const bool has_icon = g.has_icon;
    const float w = g.size.x, h = g.size.y;

    RowCtlPlace(g.size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(w, h));
    RowCtlAdvance(g.size);
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive(), foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc) || act);
    const float hv = HoverTween(iid, hov), av = ActiveTween(iid, act);

    ImU32 base = 0, hover = 0, press = 0, border = 0, text = t.text_primary;
    switch (kind) {
        case ButtonKind::Primary:
        case ButtonKind::Cta:
            base = t.accent;
            hover = t.accent_hover;
            press = t.accent_pressed;
            text = t.text_on_accent;
            break;
        case ButtonKind::Secondary:
            base = t.raised;
            hover = t.raised_hover;
            press = t.raised_active;
            border = Mix(t.border, t.border_strong, hv);
            break;
        case ButtonKind::Subtle:
            base = WithAlpha(t.raised_hover, 0.0f);
            hover = Software() ? t.raised : MulAlpha(t.raised_hover, 0.85f);
            press = t.raised_active;
            text = Mix(t.text_secondary, t.text_primary, std::max(hv, av));
            break;
        case ButtonKind::Danger:
            base = t.bad.bg;
            hover = MulAlpha(t.bad.bg, 1.7f);
            press = MulAlpha(t.bad.bg, 2.4f);
            border = t.bad.border;
            text = t.bad.fg;
            break;
    }
    const ImU32 fill = Mix(Mix(base, hover, hv), press, av);
    const float rounding = cta ? Dp(t.radius_md) : Dp(t.radius_sm);
    const ImVec2 b(p.x + w, p.y + h);
    if (cta && !Software()) {
        draw::Glow(dl, p, b, rounding, Dp(14), A(WithAlpha(t.accent, 0.30f + 0.15f * hv)));
    }
    draw::Panel(dl, p, b, rounding, A(fill), A(border));

    const float content_w = (has_icon ? isz + igap : 0.0f) + tw;
    float x = p.x + std::max(padx * 0.5f, (w - content_w) * 0.5f);
    if (has_icon) {
        draw::IconGlyph(dl, ImVec2(x, p.y + (h - isz) * 0.5f), isz, icon, A(text));
        x += isz + igap;
    }
    if (tw > 0.0f) {
        const float ty = p.y + (h - f->FontSize) * 0.5f;
        if (x + tw <= b.x - padx * 0.5f + 0.5f) DrawText(dl, f, ImVec2(x, ty), A(text), label, end);
        else DrawTextCentered(dl, f, x, b.x - padx * 0.5f, ty, A(text), label, end);
    }
    if (foc) draw::FocusRing(dl, p, b, rounding);
    return pressed;
}

bool IconButton(const char* id, Icon icon, const char* tooltip) {
    const float side = Dp(T().control_height);
    RowCtlPlace(ImVec2(side, side));
    const bool pressed = IconButtonImpl(id, icon, tooltip, side);
    RowCtlAdvance(ImVec2(side, side));
    return pressed;
}

ImVec2 ButtonSize(const char* label, ButtonKind kind, Icon icon) {
    return MeasureButton(label ? label : "", kind, ImVec2(0, 0), icon).size;
}

bool ChoiceCard(const char* id, const char* title, const char* subtitle, Icon icon, bool selected, ImVec2 size_px) {
    const Theme& t = T();
    ImFont* fs = FontStrong();
    ImFont* fc = FontCaption();
    const float pad = Dp(14);
    const bool has_icon = HasIcons() && icon != Icon::None;
    const float isz = Dp(24);
    float w = size_px.x > 0.0f ? size_px.x : std::min(AvailW(), Dp(220));
    const float text_w = std::max(1.0f, w - 2.0f * pad);
    const float sub_h = (subtitle && *subtitle) ? TextSize(fc, subtitle, nullptr, text_w).y : 0.0f;
    float h = size_px.y > 0.0f
                  ? size_px.y
                  : std::ceil(2.0f * pad + (has_icon ? isz + Dp(10) : 0.0f) + fs->FontSize + (sub_h > 0 ? Dp(3) + sub_h : 0.0f));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    const ImGuiID iid = ImGui::GetItemID();
    const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive(), foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc) || act);
    const float hv = HoverTween(iid, hov), av = ActiveTween(iid, act);
    const float s = motion::Tween(Salt(iid, kSaltSelected), selected ? 1.0f : 0.0f, t.dur_normal);
    const ImVec2 b(p.x + w, p.y + h);
    const float r = Software() ? Dp(t.radius_md) : Dp(t.radius_md + 2.0f);

    const ImU32 base = Mix(t.glass_subtle, MulAlpha(t.glass_subtle, 2.2f), std::max(hv, av * 1.5f));
    draw::Panel(dl, p, b, r, A(base), A(Mix(t.border, t.border_strong, hv)));
    if (s > 0.001f) {
        draw::Panel(dl, p, b, r, A(MulAlpha(t.accent_subtle, s)), 0);
        const float bw = std::max(1.0f, Dp(1.5f));
        const float hb = bw * 0.5f;
        draw::Stroke(dl, ImVec2(p.x + hb, p.y + hb), ImVec2(b.x - hb, b.y - hb), r - hb, A(MulAlpha(t.accent_bright, s)), bw);
    }

    dl->PushClipRect(p, b, true);
    float y = p.y + pad;
    const float check = Dp(18);
    if (has_icon) {
        draw::IconGlyph(dl, ImVec2(p.x + pad, y), isz, icon, A(Mix(t.text_secondary, t.text_primary, std::max(s, hv))));
        y += isz + Dp(10);
    }
    const float title_w = text_w - (has_icon ? 0.0f : check + Dp(6));
    draw::TextEllipsis(dl, fs, fs->FontSize, ImVec2(Snap(p.x + pad), Snap(y)), A(t.text_primary), title ? title : "",
                       std::max(1.0f, title_w));
    y += fs->FontSize + Dp(3);
    if (subtitle && *subtitle) DrawText(dl, fc, ImVec2(p.x + pad, y), A(t.text_tertiary), subtitle, nullptr, text_w);
    if (s > 0.001f) {
        const ImVec2 cc(b.x - pad - check * 0.5f + Dp(4), p.y + pad + check * 0.5f - Dp(4));
        dl->AddCircleFilled(cc, check * 0.5f, A(MulAlpha(t.accent_bright, s)), 20);
        const ImU32 mark = A(MulAlpha(ContrastText(t.accent_bright), s));
        const ImVec2 cp(cc.x - check * 0.5f, cc.y - check * 0.5f);
        if (HasIcons()) draw::IconGlyph(dl, ImVec2(cp.x + check * 0.15f, cp.y + check * 0.15f), check * 0.7f, Icon::Check, mark);
        else VectorIcon(dl, cp, check, Icon::Check, mark);
    }
    dl->PopClipRect();
    if (foc) draw::FocusRing(dl, p, b, r);
    return pressed;
}

bool SearchBox(const char* id, char* buffer, size_t capacity, const char* hint) {
    const Theme& t = T();
    if (!buffer || capacity == 0) return false;
    ImGui::PushID(id);
    const bool icons = HasIcons();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth();
    const float h = ImGui::GetFrameHeight();
    const float r = h * 0.5f;
    const float isz = Dp(14);
    const ImVec2 fpad = ImGui::GetStyle().FramePadding;
    const float padx = Dp(12) + (icons ? isz + Dp(8) : 0.0f);
    // Software tier: the native frame is invisible and unrounded; the kit draws the pill underneath.
    const bool sw = Software();
    const ImU32 none = IM_COL32(0, 0, 0, 0);
    const ImU32 fill_idle = TrackFill();
    const ImU32 fill_hover = sw ? Mix(TrackFill(), t.raised, 0.5f) : WithAlpha(t.neutral[0], 0.30f);
    const ImU32 fill_active = sw ? Mix(TrackFill(), t.neutral[0], 0.4f) : WithAlpha(t.neutral[0], 0.55f);

    const std::pair<ImGuiCol, ImU32> colors[] = {
        {ImGuiCol_FrameBg, sw ? none : fill_idle},
        {ImGuiCol_FrameBgHovered, sw ? none : fill_hover},
        {ImGuiCol_FrameBgActive, sw ? none : fill_active},
        {ImGuiCol_Border, t.border},
        {ImGuiCol_TextDisabled, t.text_tertiary},
        {ImGuiCol_NavHighlight, none},
    };
    if (sw) {
        g_combo_splitter.Split(dl, 2);
        g_combo_splitter.SetCurrentChannel(dl, 1);
    }
    for (const auto& c : colors) ImGui::PushStyleColor(c.first, c.second);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, sw ? 0.0f : r);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, sw ? 0.0f : Hairline());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padx, fpad.y));
    ImGui::SetNextItemWidth(w);
    const bool changed = ImGui::InputTextWithHint("##q", hint ? hint : "", buffer, capacity);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(int(sizeof(colors) / sizeof(colors[0])));
    const bool act = ImGui::IsItemActive(), foc = ImGui::IsItemFocused();
    MarkRowFocus(VisibleFocus(foc) || act);
    const ImVec2 b(p.x + w, p.y + h);
    if (sw) {
        const bool hov = ImGui::IsItemHovered();
        g_combo_splitter.SetCurrentChannel(dl, 0);
        draw::Panel(dl, p, b, r, A(act ? fill_active : (hov ? fill_hover : fill_idle)), act ? 0 : A(t.border));
        g_combo_splitter.Merge(dl);
    }
    if (icons) {
        draw::IconGlyph(dl, ImVec2(p.x + Dp(12), p.y + (h - isz) * 0.5f), isz, Icon::Search,
                        A(act ? t.text_secondary : t.text_tertiary));
    }
    if (act) {
        const float bw = Hairline(), hb = bw * 0.5f;
        draw::Stroke(dl, ImVec2(p.x + hb, p.y + hb), ImVec2(b.x - hb, b.y - hb), r - hb, A(WithAlpha(t.accent_bright, 0.85f)), bw);
    } else if (foc) {
        draw::FocusRing(dl, p, b, r);
    }
    ImGui::PopID();
    return changed;
}

// =========================================================================================================
// Status

void Badge(const char* text, Severity severity) {
    const ImVec2 sz = BadgeSize(text);
    RowCtlPlace(sz);
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    DrawBadge(ImGui::GetWindowDrawList(), p, text, severity);
    ImGui::Dummy(sz);
    RowCtlAdvance(sz);
}

void Chip(const char* text, Icon icon) {
    const Theme& t = T();
    ImFont* f = FontCaption();
    const float h = Dp(24), padx = Dp(10), isz = Dp(13);
    const bool has_icon = HasIcons() && icon != Icon::None;
    const float w = TextSize(f, text ? text : "").x + 2.0f * padx + (has_icon ? isz + Dp(6) : 0.0f);
    RowCtlPlace(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    draw::Panel(dl, p, ImVec2(p.x + w, p.y + h), h * 0.5f, 0, A(t.border_strong));
    float x = p.x + padx;
    if (has_icon) {
        draw::IconGlyph(dl, ImVec2(x, p.y + (h - isz) * 0.5f), isz, icon, A(t.text_secondary));
        x += isz + Dp(6);
    }
    DrawText(dl, f, ImVec2(x, p.y + (h - f->FontSize) * 0.5f), A(t.text_secondary), text ? text : "");
    ImGui::Dummy(ImVec2(w, h));
    RowCtlAdvance(ImVec2(w, h));
}

void StatusText(Severity severity, const char* text) {
    const Theme& t = T();
    ImFont* f = FontBody();
    const ImU32 col = severity == Severity::Neutral ? t.text_secondary : ToneOf(severity).fg;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float lh = f->FontSize;
    const float lead_pre = HasIcons() ? Dp(16) + Dp(6) : 2.0f * Dp(3.5f) + Dp(7);
    const ImVec2 size_pre(lead_pre + TextSize(f, text ? text : "").x, lh);
    RowCtlPlace(size_pre);
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    float lead;
    if (HasIcons()) {
        const float isz = Dp(16);
        draw::IconGlyph(dl, ImVec2(p.x, p.y + (lh - isz) * 0.5f), isz, StatusIcon(severity), A(col));
        lead = isz + Dp(6);
    } else {
        const float rr = Dp(3.5f);
        const ImU32 dot = severity == Severity::Neutral ? t.text_tertiary : ToneOf(severity).fg;
        dl->AddCircleFilled(ImVec2(p.x + rr, p.y + lh * 0.5f), rr, A(dot), 12);
        lead = 2.0f * rr + Dp(7);
    }
    DrawText(dl, f, ImVec2(p.x + lead, p.y), A(col), text ? text : "");
    ImGui::Dummy(ImVec2(lead + TextSize(f, text ? text : "").x, lh));
    RowCtlAdvance(size_pre);
}

namespace {
// Track plus determinate fill or indeterminate sweep in [a, b]. Shared by Progress and InfoBar.
void ProgressBar(ImDrawList* dl, ImVec2 a, ImVec2 b, float fraction) {
    const Theme& t = T();
    const float bw = b.x - a.x;
    const float r = (b.y - a.y) * 0.5f;
    draw::Panel(dl, a, b, r, A(t.neutral[3]), 0);
    if (fraction >= 0.0f) {
        const float fw = bw * std::clamp(fraction, 0.0f, 1.0f);
        if (fw >= 1.0f) draw::Panel(dl, a, ImVec2(a.x + std::max(fw, b.y - a.y), b.y), r, A(t.accent_bright), 0);
    } else {
        motion::RequestFrames(2);
        const double period = 1.4;
        // Phase offset by half a period so the frozen Settled clock (Time() == 0) shows the segment mid-track.
        const float ph = float(std::fmod(motion::Time() + 0.5 * period, period) / period);
        const float seg = bw * 0.32f;
        const float x = a.x - seg + motion::Evaluate(motion::Ease::InOutSine, ph) * (bw + seg);
        dl->PushClipRect(a, b, true);
        draw::Panel(dl, ImVec2(x, a.y), ImVec2(x + seg, b.y), r, A(t.accent_bright), 0);
        dl->PopClipRect();
    }
}
}  // namespace

void Progress(float fraction, const char* overlay, float width_px) {
    const Theme& t = T();
    ImFont* f = FontCaption();
    const float w = width_px > 0.0f ? width_px : AvailW();
    const float bar_h = Dp(6);
    const bool has_text = overlay && *overlay;
    const float tw = has_text ? TextSize(f, overlay).x : 0.0f;
    const float text_gap = has_text ? Dp(10) : 0.0f;
    const float line_h = std::max(bar_h, has_text ? f->FontSize : 0.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const float bw = std::max(Dp(24), w - tw - text_gap);
    const float by = Snap(p.y + (line_h - bar_h) * 0.5f);
    const ImVec2 a(p.x, by), b(p.x + bw, by + bar_h);
    ProgressBar(dl, a, b, fraction);
    if (has_text) DrawText(dl, f, ImVec2(b.x + text_gap, p.y + (line_h - f->FontSize) * 0.5f), A(t.text_secondary), overlay);
    ImGui::Dummy(ImVec2(w, line_h));
}

int InfoBar(const char* id, Severity severity, const char* title, const char* message, const InfoBarAction* actions,
            int action_count, bool* dismissed, float progress, const char* tooltip) {
    const Theme& t = T();
    ImGui::PushID(id);
    const ImGuiID iid = ImGui::GetID("##info");
    const bool has_bar = progress >= -1.0f;
    const float bar_h = Dp(6), bar_gap = Dp(10);
    const Tone& tone = ToneOf(severity);
    const int n = actions ? std::clamp(action_count, 0, 3) : 0;
    const float w = AvailW();
    const float pad = Dp(14), isz = Dp(18), igap = Dp(12), btn_gap = Dp(8);
    const float btn_h = Dp(t.control_height);
    const float close_side = Dp(28);
    ImFont* fs = FontStrong();
    ImFont* fb = FontBody();

    const float appear = motion::TweenFrom(Salt(iid, kSaltAppear), 0.0f, 1.0f, t.dur_slow);
    const float dy = std::round((1.0f - appear) * -Dp(8));

    float btn_w[3] = {0, 0, 0};
    float total_bw = 0.0f;
    for (int i = 0; i < n; ++i) {
        btn_w[i] = std::ceil(TextSize(fb, actions[i].label ? actions[i].label : "", LabelEnd(actions[i].label)).x + 2.0f * Dp(12));
        total_bw += btn_w[i] + (i > 0 ? btn_gap : 0.0f);
    }
    const float text_x = pad + isz + igap;
    const float close_w = dismissed ? close_side + Dp(6) : 0.0f;
    const float text_w = std::max(Dp(60), w - text_x - pad - close_w);
    const bool inline_actions = n > 0 && text_w - total_bw - Dp(16) >= Dp(220);
    const float msg_w = inline_actions ? text_w - total_bw - Dp(16) : text_w;
    const bool has_title = title && *title;
    const bool has_msg = message && *message;
    const float title_h = has_title ? fs->FontSize : 0.0f;
    const float msg_h = has_msg ? TextSize(fb, message, nullptr, msg_w).y : 0.0f;
    const float block_h = title_h + (has_title && has_msg ? Dp(2) : 0.0f) + msg_h;
    const float body_h = std::max(block_h, inline_actions ? btn_h : 0.0f);
    const float content_h = body_h + (!inline_actions && n > 0 ? Dp(10) + btn_h : 0.0f);
    const float h = std::ceil(2.0f * pad + content_h + (has_bar ? bar_gap + bar_h : 0.0f));

    const ImVec2 origin(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const ImVec2 p(origin.x, origin.y + dy);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * appear);
    const float r = Software() ? Dp(t.radius_md) : Dp(t.radius_md + 2.0f);
    draw::Panel(dl, p, ImVec2(p.x + w, p.y + h), r, A(tone.bg), A(tone.border));
    const float by = p.y + pad + (body_h - block_h) * 0.5f;
    const float icon_y = has_title ? by + (title_h - isz) * 0.5f : by + (std::max(block_h, isz) - isz) * 0.5f;
    DrawIcon(dl, ImVec2(p.x + pad, icon_y), isz, StatusIcon(severity), A(tone.fg));
    if (has_title) {
        draw::TextEllipsis(dl, fs, fs->FontSize, ImVec2(Snap(p.x + text_x), Snap(by)), A(t.text_primary), title, msg_w);
    }
    if (has_msg) {
        DrawText(dl, fb, ImVec2(p.x + text_x, by + title_h + (has_title ? Dp(2) : 0.0f)), A(t.text_secondary), message,
                 nullptr, msg_w);
    }

    // With a tooltip the text block is a focusable item, so gamepad users can reach the long text too.
    const bool has_tip = tooltip && *tooltip;
    bool show_tip = false;
    if (has_tip) {
        ImGui::SetCursorScreenPos(ImVec2(Snap(p.x + text_x), Snap(by)));
        ImGui::InvisibleButton("##tip", ImVec2(std::max(1.0f, msg_w), std::max(1.0f, block_h)));
        const bool tip_focus = VisibleFocus(ImGui::IsItemFocused());
        show_tip = tip_focus || ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
        if (tip_focus) draw::FocusRing(dl, p, ImVec2(p.x + w, p.y + h), r);
    }

    int result = -1;
    float bx = inline_actions ? p.x + w - pad - close_w - total_bw : p.x + text_x;
    // Actions are centred on the text block (not on the whole bar, which may include the progress row).
    const float bty = inline_actions ? p.y + pad + (body_h - btn_h) * 0.5f : p.y + pad + block_h + Dp(10);
    for (int i = 0; i < n; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(Snap(bx), Snap(bty)));
        ImGui::PushID(i);
        const bool off = actions[i].disabled;
        if (off) {
            ImGui::BeginDisabled();
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        }
        if (Button(actions[i].label ? actions[i].label : "", actions[i].primary ? ButtonKind::Primary : ButtonKind::Secondary,
                   ImVec2(btn_w[i], btn_h)) &&
            !off) {
            result = i;
        }
        if (VisibleFocus(ImGui::IsItemFocused())) show_tip = show_tip || has_tip;
        if (off) {
            ImGui::PopItemFlag();
            ImGui::EndDisabled();
        }
        ImGui::PopID();
        bx += btn_w[i] + btn_gap;
    }
    if (dismissed) {
        const float cy = inline_actions || n == 0 ? p.y + pad + (body_h - close_side) * 0.5f : p.y + pad - Dp(5);
        ImGui::SetCursorScreenPos(ImVec2(Snap(p.x + w - pad - close_side + Dp(6)), Snap(cy)));
        if (IconButtonImpl("##close", Icon::Close, nullptr, close_side)) *dismissed = true;
        if (VisibleFocus(ImGui::IsItemFocused())) show_tip = show_tip || has_tip;
    }
    if (has_bar) {
        // Along the bottom, aligned with the text column; drawn inside the fade and slide.
        const float y = Snap(p.y + pad + content_h + bar_gap);
        ProgressBar(dl, ImVec2(p.x + text_x, y), ImVec2(std::max(p.x + text_x + Dp(24), p.x + w - pad), y + bar_h),
                    progress >= 0.0f ? std::min(progress, 1.0f) : -1.0f);
    }
    ImGui::PopStyleVar();
    if (show_tip) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(Dp(420));
        ImGui::TextUnformatted(tooltip);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
    return result;
}

// =========================================================================================================
// Input hints

namespace {
// Lays out (and, when dl is non-null, draws at p) a hint bar; returns the size it occupies. HintBar and
// HintBarSize both go through here so the measurement cannot drift from the drawing.
ImVec2 HintBarLayout(ImDrawList* dl, ImVec2 p, const Hint* hints, int count, PadStyle style) {
    const Theme& t = T();
    ImFont* f = FontCaption();
    const float ch = CapHeight();
    const float line_h = std::max(ch, f->FontSize);
    float x = p.x;
    for (int i = 0; i < count; ++i) {
        CapGlyph caps[4];
        char storage[4][16];
        const int nc = MapHint(hints[i].button, style, caps, storage, 4);
        for (int k = 0; k < nc; ++k) {
            if (dl) DrawCap(dl, ImVec2(Snap(x), Snap(p.y + (line_h - ch) * 0.5f)), caps[k]);
            x += CapWidth(caps[k]) + (k + 1 < nc ? Dp(3) : 0.0f);
        }
        if (hints[i].label && *hints[i].label) {
            x += nc > 0 ? Dp(6) : 0.0f;
            if (dl) DrawText(dl, f, ImVec2(x, p.y + (line_h - f->FontSize) * 0.5f), A(t.text_secondary), hints[i].label);
            x += TextSize(f, hints[i].label).x;
        }
        if (i + 1 < count) x += Dp(14);
    }
    return ImVec2(std::max(1.0f, x - p.x), line_h);
}
}  // namespace

void HintBar(const Hint* hints, int count, PadStyle style) {
    if (!hints || count <= 0) return;
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    ImGui::Dummy(HintBarLayout(ImGui::GetWindowDrawList(), p, hints, count, style));
}

ImVec2 HintBarSize(const Hint* hints, int count, PadStyle style) {
    if (!hints || count <= 0) return ImVec2(0.0f, 0.0f);
    return HintBarLayout(nullptr, ImVec2(0.0f, 0.0f), hints, count, style);
}

void KeyCap(const char* text) {
    const CapGlyph g{text ? text : "", CapShape::Text};
    const ImVec2 sz(CapWidth(g), CapHeight());
    RowCtlPlace(sz);
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    DrawCap(ImGui::GetWindowDrawList(), p, g);
    ImGui::Dummy(sz);
    RowCtlAdvance(sz);
}

ImVec2 KeyCapSize(const char* text) {
    const CapGlyph g{text ? text : "", CapShape::Text};
    return ImVec2(CapWidth(g), CapHeight());
}

// =========================================================================================================
// Text

namespace {
void FontText(ImFont* f, ImU32 col, const char* text) {
    ImGui::PushFont(f);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(text ? text : "");
    ImGui::PopStyleColor();
    ImGui::PopFont();
}
}  // namespace

void TextBody(const char* text) { FontText(FontBody(), T().text_primary, text); }
void TextSecondary(const char* text) { FontText(FontBody(), T().text_secondary, text); }
void TextCaption(const char* text) { FontText(FontCaption(), T().text_tertiary, text); }
void TextTitle(const char* text) { FontText(FontTitle(), T().text_primary, text); }

void IconText(Icon icon, const char* text) {
    if (HasIcons() && icon != Icon::None) {
        ImGui::PushFont(FontBody());
        ImGui::PushStyleColor(ImGuiCol_Text, T().text_primary);
        ImGui::Text("%s  %s", IconUtf8(icon), text ? text : "");
        ImGui::PopStyleColor();
        ImGui::PopFont();
    } else {
        TextBody(text);
    }
}

void TextWrappedSecondary(const char* text) {
    // Wrap at the inner edge of the current card (local window coordinates), else at the window edge.
    float wrap_local = 0.0f;
    if (const CardCtx* c = CurrentCard()) wrap_local = c->x1 - c->pad_x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
    ImGui::PushFont(FontBody());
    ImGui::PushStyleColor(ImGuiCol_Text, T().text_secondary);
    ImGui::PushTextWrapPos(wrap_local);
    ImGui::TextUnformatted(text ? text : "");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void TextWrappedCaption(const char* text) {
    float wrap_local = 0.0f;
    if (const CardCtx* c = CurrentCard()) wrap_local = c->x1 - c->pad_x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
    ImGui::PushFont(FontCaption());
    ImGui::PushStyleColor(ImGuiCol_Text, T().text_secondary);
    ImGui::PushTextWrapPos(wrap_local);
    ImGui::TextUnformatted(text ? text : "");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

namespace {
constexpr int kTableColors = 6;
constexpr int kTableVars = 3;
}  // namespace

void PushTableStyle() {
    const Theme& t = T();
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, Software() ? Mix(t.glass, t.neutral[0], 0.35f) : WithAlpha(t.neutral[0], 0.35f));
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, t.border_strong);
    // Software tier: no inner border lines (use TableRowSeparator).
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, Software() ? WithAlpha(t.divider, 0.0f) : t.divider);
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, WithAlpha(t.glass_subtle, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, Software() ? t.glass_subtle : MulAlpha(t.glass_subtle, 0.8f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, t.glass_subtle);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, Compact() ? ImVec2(Dp(8), Dp(4)) : ImVec2(Dp(10), Dp(7)));
    // Scrolling tables get a child window with a scrollbar: keep it unrounded on the Software tier.
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, Software() ? 0.0f : style.ScrollbarRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, Software() ? 0.0f : style.GrabRounding);
}

void PopTableStyle() {
    ImGui::PopStyleVar(kTableVars);
    ImGui::PopStyleColor(kTableColors);
}

void TableRowSeparator() {
    const Theme& t = T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float hl = Hairline();
    const ImU32 col = A(t.divider);
    if (ImGui::TableGetColumnCount() > 0) {
        // First column, before the cell content: the cursor sits one cell padding inside the row.
        const ImVec2 cell = ImGui::GetCursorScreenPos();
        const ImVec2 pad = ImGui::GetStyle().CellPadding;
        // Column 0 has no outer padding unless the table has outer vertical borders: never start left of the
        // card's (or window's) content edge, where the row background starts too.
        const CardCtx* c = CurrentCard();
        const float win_x = ImGui::GetWindowPos().x, win_pad = ImGui::GetStyle().WindowPadding.x;
        const float left_bound = c ? c->x0 + c->pad_x : win_x + win_pad - ImGui::GetScrollX();
        const float x0 = std::max(cell.x - pad.x, left_bound);
        // Right end: the card's edge, or without a card the window's padded edge.
        const float x1 = c ? c->x1 : win_x + ImGui::GetWindowWidth() - win_pad;
        const float y = Snap(cell.y - pad.y);
        if (x1 <= x0) return;
        // The column clips to its own cell; the divider spans the row.
        dl->PushClipRect(ImVec2(x0, y - 1.0f), ImVec2(x1, y + hl + 1.0f), false);
        draw::Fill(dl, ImVec2(x0, y), ImVec2(x1, y + hl), 0.0f, col);
        dl->PopClipRect();
        return;
    }
    const ImVec2 p(Snap(ImGui::GetCursorScreenPos().x), Snap(ImGui::GetCursorScreenPos().y));
    const float w = CardInnerWidth();
    draw::Fill(dl, p, ImVec2(p.x + std::min(w, AvailW()), p.y + hl), 0.0f, col);
    ImGui::Dummy(ImVec2(std::min(w, AvailW()), hl));
}

void ResetWidgets() {
    g_cards.clear();
    g_combo_splitter.ClearFreeMemory();
    for (auto& s : g_splitters) {
        if (s) s->ClearFreeMemory();
    }
    g_splitters.clear();
    g_row = RowCtx{};
    g_rowctl = RowCtlCtx{};
    g_adv.clear();
    g_last_row_dl = nullptr;
    g_last_row_end = -FLT_MAX;
    g_last_row_gap = 0.0f;
}

}  // namespace ui_kit
