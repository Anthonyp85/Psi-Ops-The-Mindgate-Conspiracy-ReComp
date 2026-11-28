// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: draw primitives. Public ImDrawList API only; colours and metrics come from ui_kit::T().

#include "kit_draw.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "kit_fonts.h"
#include "kit_motion.h"

namespace ui_kit::draw {

namespace {

constexpr float kPi = 3.14159265358979323846f;

inline bool Software() { return T().tier == RenderTier::Software; }
inline float Hairline() { return std::max(1.0f, T().dp(T().border_width)); }
inline ImU32 AlphaOf(ImU32 c) { return (c >> IM_COL32_A_SHIFT) & 0xFF; }

inline ImVec2 Grow(ImVec2 p, float dx, float dy) { return ImVec2(p.x + dx, p.y + dy); }

}  // namespace

void GlassPane(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, Glass kind) {
    if (!dl || b.x <= a.x || b.y <= a.y) return;
    const Theme& t = T();
    ImU32 fill = t.glass;
    ImU32 line = t.border;
    switch (kind) {
        case Glass::Normal: break;
        case Glass::Strong: fill = t.glass_strong; line = t.border_strong; break;
        case Glass::Subtle: fill = t.glass_subtle; line = t.divider; break;
    }
    const float bw = Hairline();
    dl->AddRectFilled(a, b, fill, rounding);
    if (t.tier == RenderTier::Gpu && kind != Glass::Subtle) {
        // Faint top highlight: light catching the upper edge of the pane. Kept inside the rounded corners.
        const float inset = std::max(rounding, bw);
        const float y = a.y + bw + 0.5f;
        if (b.x - a.x > 2.0f * inset) {
            dl->AddLine(ImVec2(a.x + inset, y), ImVec2(b.x - inset, y), MulAlpha(t.neutral[9], 0.10f), bw);
        }
    }
    // Border inset by half a hairline so it sits on the pane edge instead of straddling it.
    const float h = bw * 0.5f;
    dl->AddRect(Grow(a, h, h), Grow(b, -h, -h), line, std::max(0.0f, rounding - h), 0, bw);
}

void SoftShadow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float spread, ImU32 color, int layers) {
    if (!dl || spread <= 0.0f) return;
    const Theme& t = T();
    if (AlphaOf(color) == 0) color = WithAlpha(IM_COL32(0, 0, 0, 255), t.shadow_alpha);
    const int n = std::max(1, layers > 0 ? layers : t.shadow_layers);
    const float base_a = float(AlphaOf(color)) / 255.0f;
    // Per-layer alphas sum to the requested alpha at the rect edge, then fall off linearly outward.
    const float norm = 2.0f / float(n + 1);
    const float drop = std::round(spread * 0.25f);  // slight downward offset reads as light from above
    for (int i = n - 1; i >= 0; --i) {
        const float f = float(i + 1) / float(n);
        const float e = std::round(spread * f);
        const float la = base_a * (1.0f - float(i) / float(n)) * norm;
        const ImU32 c = WithAlpha(color, la);
        if (AlphaOf(c) == 0) continue;
        dl->AddRectFilled(ImVec2(a.x - e, a.y - e + drop), ImVec2(b.x + e, b.y + e + drop), c, rounding + e);
    }
}

void Glow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float radius, ImU32 color) {
    if (!dl || radius <= 0.0f || Software()) return;
    // Nested bands, each a stroke covering [rect edge, edge + e_i]. Their inner edges coincide (hidden under
    // the element) and their outer edges are spread out, so the summed alpha falls off smoothly instead of
    // showing rings. Strokes rather than fills, so the glow never tints a translucent pane drawn over it.
    const int n = std::clamp(int(radius / 1.5f), 4, 12);
    const float base_a = float(AlphaOf(color)) / 255.0f;
    const float per = base_a * 0.9f / float(n);
    for (int i = n; i >= 1; --i) {
        const float e = radius * float(i) / float(n);
        const float h = e * 0.5f;
        const ImU32 c = WithAlpha(color, per);
        if (AlphaOf(c) == 0) continue;
        dl->AddRect(ImVec2(a.x - h, a.y - h), ImVec2(b.x + h, b.y + h), c, rounding + h, 0, e);
    }
}

void GradientV(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom, float rounding) {
    if (!dl || b.x <= a.x || b.y <= a.y) return;
    if (Software()) {
        dl->AddRectFilled(a, b, Mix(top, bottom, 0.5f), rounding);
        return;
    }
    if (rounding <= 0.0f) {
        dl->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
        return;
    }
    // Rounded: fill the shape in opaque white, then recolour the emitted vertices by their height. The
    // anti-aliasing fringe keeps its relative alpha, so edges stay smooth.
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, IM_COL32_WHITE, rounding);
    const int v1 = dl->VtxBuffer.Size;
    const float inv_h = 1.0f / (b.y - a.y);
    const ImVec4 ct = ImGui::ColorConvertU32ToFloat4(top);
    const ImVec4 cb = ImGui::ColorConvertU32ToFloat4(bottom);
    for (int i = v0; i < v1; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        const float f = std::clamp((v.pos.y - a.y) * inv_h, 0.0f, 1.0f);
        const float shape_a = float(AlphaOf(v.col)) / 255.0f;
        const ImVec4 c(ct.x + (cb.x - ct.x) * f, ct.y + (cb.y - ct.y) * f, ct.z + (cb.z - ct.z) * f,
                       (ct.w + (cb.w - ct.w) * f) * shape_a);
        v.col = ImGui::ColorConvertFloat4ToU32(c);
    }
}

void FocusRing(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding) {
    if (!dl || !ImGui::GetIO().NavVisible) return;
    const Theme& t = T();
    const float th = std::max(1.0f, t.dp(2.0f));
    const float gap = t.dp(2.0f);
    const float e = gap + th * 0.5f;
    dl->AddRect(ImVec2(a.x - e, a.y - e), ImVec2(b.x + e, b.y + e), t.focus_ring, rounding > 0.0f ? rounding + e : 0.0f,
                0, th);
}

void Panel(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, ImU32 fill, ImU32 border) {
    if (!dl || b.x <= a.x || b.y <= a.y) return;
    if (AlphaOf(fill) != 0) dl->AddRectFilled(a, b, fill, rounding);
    if (AlphaOf(border) != 0) {
        const float bw = Hairline();
        const float h = bw * 0.5f;
        dl->AddRect(Grow(a, h, h), Grow(b, -h, -h), border, std::max(0.0f, rounding - h), 0, bw);
    }
}

void IconGlyph(ImDrawList* dl, ImVec2 pos, float size, Icon icon, ImU32 color) {
    if (!dl || size <= 0.0f || icon == Icon::None || !F().has_icons) return;
    const char* s = IconUtf8(icon);
    if (!s || !*s) return;
    const ImWchar cp = ImWchar(icon);
    // Icons are merged into the body and title faces; use the one rasterised closest to the target size
    // so the glyph is scaled as little as possible.
    ImFont* body = FontBody();
    ImFont* title = FontTitle();
    ImFont* font = (std::fabs(title->FontSize - size) < std::fabs(body->FontSize - size)) ? title : body;
    const ImFontGlyph* g = font->FindGlyphNoFallback(cp);
    if (!g) {
        font = (font == title) ? body : title;
        g = font->FindGlyphNoFallback(cp);
        if (!g) return;
    }
    // Scale so the glyph's ink box fits the square, then centre that box.
    const float gw = g->X1 - g->X0, gh = g->Y1 - g->Y0;
    float font_size = size;
    const float ink = std::max(gw, gh) * (size / font->FontSize);
    if (ink > size * 0.92f && ink > 0.0f) font_size *= size * 0.92f / ink;
    const float k = font_size / font->FontSize;
    const float cx = pos.x + size * 0.5f, cy = pos.y + size * 0.5f;
    const ImVec2 p(std::round(cx - (g->X0 + gw * 0.5f) * k), std::round(cy - (g->Y0 + gh * 0.5f) * k));
    dl->AddText(font, font_size, p, color, s);
}

void TextEllipsis(ImDrawList* dl, ImFont* font, float font_size, ImVec2 pos, ImU32 color, const char* text,
                  float max_width) {
    if (!dl || !text || !*text) return;
    if (!font) font = ImGui::GetFont();
    if (font_size <= 0.0f) font_size = font->FontSize;
    const char* end = text;
    while (*end && *end != '\n') ++end;  // single line
    if (font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text, end).x <= max_width) {
        dl->AddText(font, font_size, pos, color, text, end);
        return;
    }
    const char* ell = font->FindGlyphNoFallback(ImWchar(0x2026)) ? "\xE2\x80\xA6" : "...";
    const float ell_w = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, ell).x;
    const float avail = max_width - ell_w;
    if (avail <= 0.0f) {
        if (ell_w <= max_width) dl->AddText(font, font_size, pos, color, ell);
        return;
    }
    const char* cut = text;
    const float w = font->CalcTextSizeA(font_size, avail, 0.0f, text, end, &cut).x;
    while (cut > text && (cut[-1] == ' ' || cut[-1] == '\t')) --cut;  // no "word …"
    float prefix_w = w;
    if (cut != text) prefix_w = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text, cut).x;
    if (cut > text) dl->AddText(font, font_size, pos, color, text, cut);
    dl->AddText(font, font_size, ImVec2(pos.x + (cut > text ? prefix_w : 0.0f), pos.y), color, ell);
}

void Spinner(ImDrawList* dl, ImVec2 center, float radius, float thickness, ImU32 color) {
    if (!dl || radius <= 0.0f) return;
    motion::RequestFrames(2);
    const float time = float(std::fmod(motion::Time(), 1000.0));
    const int segs = std::clamp(int(radius * 1.2f), 16, 48);
    // Track
    dl->AddCircle(center, radius, MulAlpha(color, 0.18f), segs, thickness);
    // Arc: head rotates steadily while the arc length breathes between ~0.15 and ~0.7 of a turn.
    const float head = time * 2.0f * kPi * 0.85f;
    const float breathe = 0.5f + 0.5f * std::sin(time * 2.0f * kPi * 0.6f);
    const float sweep = 2.0f * kPi * (0.15f + 0.55f * breathe);
    const float a0 = head - sweep;
    dl->PathClear();
    dl->PathArcTo(center, radius, a0, head, std::max(6, int(float(segs) * sweep / (2.0f * kPi)) + 2));
    dl->PathStroke(color, 0, thickness);
}

}  // namespace ui_kit::draw
