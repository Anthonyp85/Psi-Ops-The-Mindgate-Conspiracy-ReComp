// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: design tokens. BuildTheme derives every colour from the brand accent in OKLCH (a perceptual
// space), so lightness steps look even and the accent hue carries into the neutrals at a controlled
// strength. Contrast requirements are enforced numerically (WCAG 2.x formulas) after derivation, so they
// hold for any accent colour.
//
// Blending convention: Mix() and the internal compositing helper work component-wise on gamma-encoded sRGB
// values with straight (non-premultiplied) alpha. That is what Dear ImGui's renderers do (no sRGB render
// target), so contrast measured on composited colours matches what reaches the screen.

#include "kit_tokens.h"

#include <algorithm>
#include <cstring>

namespace ui_kit {

namespace {

// ---------------------------------------------------------------------------------------------------------
// Channel access (ImU32 layout follows IM_COL32).

struct Rgba {
    float r = 0, g = 0, b = 0, a = 1;  // gamma-encoded sRGB, 0..1
};

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline Rgba Unpack(ImU32 c) {
    Rgba o;
    o.r = float((c >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f;
    o.g = float((c >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f;
    o.b = float((c >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f;
    o.a = float((c >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
    return o;
}

inline ImU32 Pack(const Rgba& c) {
    auto q = [](float v) { return ImU32(std::lround(Clamp01(v) * 255.0f)); };
    return IM_COL32(q(c.r), q(c.g), q(c.b), q(c.a));
}

// ---------------------------------------------------------------------------------------------------------
// sRGB <-> linear <-> OKLab <-> OKLCH

inline float SrgbToLinear(float v) {
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
inline float LinearToSrgb(float v) {
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

struct Lab {
    float L = 0, a = 0, b = 0;
};
struct Lch {
    float L = 0, C = 0, h = 0;  // h in radians
};

Lab LinearToOklab(float r, float g, float b) {
    const float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
    const float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
    const float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;
    const float l_ = std::cbrt(l), m_ = std::cbrt(m), s_ = std::cbrt(s);
    return {0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
            1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
            0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_};
}

void OklabToLinear(const Lab& c, float& r, float& g, float& b) {
    const float l_ = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
    const float m_ = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
    const float s_ = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;
    const float l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;
    r = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

Lch ToLch(ImU32 c) {
    const Rgba s = Unpack(c);
    const Lab lab = LinearToOklab(SrgbToLinear(s.r), SrgbToLinear(s.g), SrgbToLinear(s.b));
    Lch o;
    o.L = lab.L;
    o.C = std::sqrt(lab.a * lab.a + lab.b * lab.b);
    o.h = std::atan2(lab.b, lab.a);
    return o;
}

bool InGamut(float r, float g, float b) {
    const float e = 1e-4f;
    return r >= -e && r <= 1.0f + e && g >= -e && g <= 1.0f + e && b >= -e && b <= 1.0f + e;
}

// OKLCH -> packed sRGB. Out-of-gamut colours keep lightness and hue and lose chroma (bisection), which is
// the perceptually least disruptive way back into sRGB.
ImU32 FromLch(Lch c, float alpha = 1.0f) {
    c.L = Clamp01(c.L);
    c.C = std::max(0.0f, c.C);
    auto to_rgb = [&](float chroma, float& r, float& g, float& b) {
        OklabToLinear({c.L, chroma * std::cos(c.h), chroma * std::sin(c.h)}, r, g, b);
    };
    float r, g, b;
    to_rgb(c.C, r, g, b);
    if (!InGamut(r, g, b)) {
        float lo = 0.0f, hi = c.C;
        for (int i = 0; i < 24; ++i) {
            const float mid = 0.5f * (lo + hi);
            to_rgb(mid, r, g, b);
            if (InGamut(r, g, b)) lo = mid; else hi = mid;
        }
        to_rgb(lo, r, g, b);
    }
    Rgba o;
    o.r = LinearToSrgb(Clamp01(r));
    o.g = LinearToSrgb(Clamp01(g));
    o.b = LinearToSrgb(Clamp01(b));
    o.a = Clamp01(alpha);
    return Pack(o);
}

// Straight-alpha "fg over opaque bg" in gamma sRGB (what the renderer does). Result is opaque.
ImU32 Over(ImU32 fg, ImU32 bg) {
    const Rgba f = Unpack(fg), b = Unpack(bg);
    Rgba o;
    o.r = f.r * f.a + b.r * (1.0f - f.a);
    o.g = f.g * f.a + b.g * (1.0f - f.a);
    o.b = f.b * f.a + b.b * (1.0f - f.a);
    o.a = 1.0f;
    return Pack(o);
}

// Raises (dark theme: text and indicators are lighter than the surface) the OKLCH lightness of `c` until
// it reaches `target` contrast against the opaque `bg`. If even L = 1 at the given chroma misses (it
// cannot for the dark surfaces built here, but the guarantee must not depend on that), chroma is dropped
// toward white, which is the maximum-contrast colour against any surface darker than mid grey.
ImU32 EnsureContrast(Lch c, ImU32 bg, float target, float alpha = 1.0f) {
    for (int i = 0; i < 200; ++i) {
        const ImU32 col = FromLch(c, alpha);
        const ImU32 seen = alpha >= 1.0f ? col : Over(col, bg);
        if (ContrastRatio(seen, bg) >= target) return col;
        if (c.L < 1.0f) c.L = std::min(1.0f, c.L + 0.005f);
        else if (c.C > 0.0f) c.C = std::max(0.0f, c.C - 0.01f);
        else break;
    }
    return FromLch(c, alpha);
}

// Opaque `c` if it already reaches `target` against `bg` (kept bit-exact), else its lightness raised.
ImU32 LiftToContrast(ImU32 c, ImU32 bg, float target) {
    c |= IM_COL32(0, 0, 0, 255);
    return ContrastRatio(c, bg) >= target ? c : EnsureContrast(ToLch(c), bg, target);
}

// Text colours ContrastText chooses between.
constexpr ImU32 kTextDark = IM_COL32(14, 16, 20, 255);
constexpr ImU32 kTextLight = IM_COL32(250, 251, 252, 255);

// Fill accent that carries text: returns `fill` unchanged when near-black or near-white text already
// reaches `target` on it. Otherwise moves its OKLCH lightness by the smallest step that lets one of them
// pass (darker when near-white reads better, lighter when near-black does), keeping hue and chroma
// (FromLch only drops chroma when the new lightness is out of gamut). *nudge receives the signed change.
ImU32 FitFillForText(ImU32 fill, float target, float* nudge) {
    *nudge = 0.0f;
    const float on_dark = ContrastRatio(kTextDark, fill), on_light = ContrastRatio(kTextLight, fill);
    if (std::max(on_dark, on_light) >= target) return fill;
    const bool darken = on_light >= on_dark;
    const ImU32 text = darken ? kTextLight : kTextDark;
    const Lch c = ToLch(fill);
    constexpr float kStep = 0.0005f;
    for (int i = 1; i <= 2000; ++i) {
        Lch n = c;
        n.L = Clamp01(c.L + (darken ? -kStep : kStep) * float(i));
        const ImU32 col = FromLch(n);
        if (ContrastRatio(text, col) >= target || n.L <= 0.0f || n.L >= 1.0f) {
            *nudge = n.L - c.L;
            return col;
        }
    }
    return fill;  // unreachable: L = 0 or 1 always passes against the opposite text colour
}

constexpr float kDeg = 3.14159265358979323846f / 180.0f;

// Neutral ramp lightness steps (OKLab L). Wider gaps toward the light end, where text and icons live;
// tight gaps at the dark end, where surfaces stack.
constexpr float kRampL[10] = {0.145f, 0.185f, 0.225f, 0.270f, 0.335f, 0.425f, 0.540f, 0.660f, 0.790f, 0.915f};

// Accent presets. Names and values are the kit's own. Each one already gives text_on_accent >= 4.5:1, so
// BuildTheme uses it unadjusted.
const AccentSwatch kSwatches[] = {
    {"glacier", "Glacier Cyan", IM_COL32(64, 216, 245, 255)},
    {"ember", "Ember Red", IM_COL32(226, 68, 72, 255)},
    {"brass", "Brass Gold", IM_COL32(214, 168, 72, 255)},
    {"orchid", "Orchid Violet", IM_COL32(160, 112, 240, 255)},
    {"moss", "Moss Green", IM_COL32(104, 196, 118, 255)},
    {"cobalt", "Cobalt Blue", IM_COL32(72, 128, 240, 255)},
};

const Theme kDefaultTheme = BuildTheme(GameBrand{}, 1.0f, RenderTier::Gpu, Density::Comfortable, false);
const Theme* g_theme = nullptr;

Tone MakeTone(float hue_deg, float chroma, ImU32 surface) {
    const float h = hue_deg * kDeg;
    Tone t;
    t.bg = FromLch({0.62f, chroma * 0.85f, h}, 0.18f);
    const ImU32 bg_seen = Over(t.bg, surface);
    t.fg = EnsureContrast({0.82f, chroma, h}, bg_seen, 4.5f);
    t.border = FromLch({0.72f, chroma, h}, 0.42f);
    return t;
}

}  // namespace

// -------------------------------------------------------------------------------------------------------------

const AccentSwatch* AccentSwatches(int* count) {
    if (count) *count = int(sizeof(kSwatches) / sizeof(kSwatches[0]));
    return kSwatches;
}

ImU32 AccentFromId(const char* id, ImU32 fallback) {
    if (!id || !*id) return fallback;
    for (const AccentSwatch& s : kSwatches) {
        if (std::strcmp(s.id, id) == 0) return s.color;
    }
    return fallback;
}

Theme BuildTheme(const GameBrand& brand, float scale, RenderTier tier, Density density, bool reduced_motion) {
    Theme t{};
    t.scale = scale > 0.0f ? scale : 1.0f;
    t.tier = tier;
    t.density = density;
    t.reduced_motion = reduced_motion;

    const ImU32 accent = brand.accent | IM_COL32(0, 0, 0, 255);  // accent is always used opaque
    const Lch acc = ToLch(accent);
    const float hue = acc.h;
    // How much of the accent hue reaches the neutrals: tint_strength scaled by how chromatic the accent
    // is, so a grey accent yields grey neutrals instead of a random hue.
    const float tint = Clamp01(brand.tint_strength) * Clamp01(acc.C / 0.10f);
    const float neutral_c = 0.032f * tint;

    // Neutral ramp: chroma tapers at both ends so the darkest and lightest steps stay clean.
    for (int i = 0; i < 10; ++i) {
        const float taper = (i == 0 || i == 9) ? 0.7f : 1.0f;
        t.neutral[i] = FromLch({kRampL[i], neutral_c * taper, hue});
    }

    // Surfaces
    t.surface_base = FromLch({kRampL[0] - 0.01f, neutral_c * 0.8f, hue});
    const ImU32 glass_rgb = FromLch({0.215f, neutral_c * 1.3f, hue});
    const ImU32 glass_strong_rgb = FromLch({0.190f, neutral_c * 1.2f, hue});
    const ImU32 subtle_rgb = FromLch({0.940f, neutral_c * 0.6f, hue});
    t.glass = WithAlpha(glass_rgb, 0.62f);
    t.glass_strong = WithAlpha(glass_strong_rgb, 0.88f);
    t.glass_subtle = WithAlpha(subtle_rgb, 0.055f);
    t.raised = FromLch({0.265f, neutral_c * 1.1f, hue});
    t.raised_hover = FromLch({0.305f, neutral_c * 1.1f, hue});
    t.raised_active = FromLch({0.345f, neutral_c * 1.1f, hue});
    t.overlay_scrim = WithAlpha(FromLch({0.08f, neutral_c * 0.5f, hue}), 0.62f);
    const ImU32 line_rgb = FromLch({0.93f, neutral_c * 0.6f, hue});
    t.border = WithAlpha(line_rgb, 0.11f);
    t.border_strong = WithAlpha(line_rgb, 0.22f);
    t.divider = WithAlpha(line_rgb, 0.075f);

    if (tier == RenderTier::Software) {
        // Opaque equivalents: blended fills are expensive on the CPU rasteriser. Normal and strong glass are
        // pre-mixed over surface_base; the subtle wash is pre-mixed over the (opaque) normal glass so it
        // stays a lighter step on the pane it decorates rather than a dark hole.
        t.glass = Over(t.glass, t.surface_base);
        t.glass_strong = Over(t.glass_strong, t.surface_base);
        t.glass_subtle = Over(t.glass_subtle, t.glass);
        t.radius_md = std::min(t.radius_md, 6.0f);
        t.radius_lg = std::min(t.radius_lg, 8.0f);
        t.shadow_layers = 2;
    }

    // Reference surface for every contrast check: glass composited over neutral[1].
    const ImU32 ref = Over(t.glass, t.neutral[1]);

    // Text tiers (enforced, then kept ordered).
    const float text_c = neutral_c * 0.5f;
    t.text_primary = EnsureContrast({0.965f, text_c, hue}, ref, 7.0f);
    t.text_secondary = EnsureContrast({0.790f, text_c, hue}, ref, 4.5f);
    t.text_tertiary = EnsureContrast({0.640f, text_c, hue}, ref, 3.0f);
    t.text_disabled = FromLch({0.480f, text_c, hue});

    // Fill accent: carries text, so text_on_accent must reach 4.5:1 on it. A mid-lightness brand accent
    // that fails with both near-black and near-white text is nudged in lightness (hue and chroma kept).
    float fill_nudge = 0.0f;
    t.accent = FitFillForText(accent, 4.5f, &fill_nudge);
    const Lch fill = fill_nudge != 0.0f ? ToLch(t.accent) : acc;
    if (fill.L > 0.92f) {
        // Near-white accent cannot get lighter; hover dims slightly instead so the state stays visible.
        t.accent_hover = FromLch({fill.L - 0.05f, fill.C, fill.h});
        t.accent_pressed = FromLch({fill.L - 0.13f, fill.C, fill.h});
    } else {
        t.accent_hover = FromLch({std::min(1.0f, fill.L + 0.06f), fill.C, fill.h});
        t.accent_pressed = FromLch({std::max(0.0f, fill.L - 0.08f), fill.C, fill.h});
    }
    t.text_on_accent = ContrastText(t.accent);

    // Indicator accent: the brand's explicit colour, or the accent lifted to OKLCH L ~0.82 (same hue;
    // FromLch keeps the chroma within gamut). Either way at least 3:1 against the reference surface.
    t.accent_bright = brand.accent_bright != 0
                          ? LiftToContrast(brand.accent_bright, ref, 3.0f)
                          : EnsureContrast({std::max(acc.L, 0.82f), acc.C, hue}, ref, 3.0f);
    t.focus_ring = LiftToContrast(t.accent_bright, ref, 3.0f);
    t.accent_subtle = WithAlpha(t.accent_bright, 0.14f);

    // Semantic tones: fixed hues, independent of the accent.
    t.good = MakeTone(148.0f, 0.15f, ref);
    t.warn = MakeTone(78.0f, 0.14f, ref);
    t.bad = MakeTone(25.0f, 0.16f, ref);
    t.info = MakeTone(232.0f, 0.12f, ref);
    t.neutral_tone = MakeTone(0.0f, 0.0f, ref);

    if (density == Density::Compact) {
        t.control_height = 28.0f;
        t.row_min_height = 40.0f;
        t.row_compact_height = 28.0f;
        t.titlebar_height = 32.0f;
        t.tabstrip_height = 34.0f;
        t.footer_height = 26.0f;
        t.rail_width = 200.0f;
        t.rail_collapsed_width = 56.0f;
    }

    if (reduced_motion) {
        t.dur_fast = 0.0f;
        t.dur_normal = 0.0f;
        t.dur_slow = 0.0f;
    }
    return t;
}

void ApplyToImGuiStyle(const Theme& t, ImGuiStyle& style) {
    style = ImGuiStyle();
    const bool compact = t.density == Density::Compact;
    const float bw = std::max(1.0f, t.dp(t.border_width));
    auto v2 = [&](float x, float y) { return ImVec2(t.dp(x), t.dp(y)); };

    // Metrics (already in pixels; ScaleAllSizes must not be called on top).
    style.Alpha = 1.0f;
    style.DisabledAlpha = 0.5f;
    style.WindowPadding = compact ? v2(10, 10) : v2(16, 16);
    style.WindowRounding = t.dp(t.radius_lg);
    style.WindowBorderSize = bw;
    style.WindowMinSize = v2(32, 32);
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.ChildRounding = t.dp(t.radius_md);
    style.ChildBorderSize = bw;
    style.PopupRounding = t.dp(t.radius_md);
    style.PopupBorderSize = bw;
    // Frame height = font size + 2 * FramePadding.y, sized to land near Theme::control_height.
    const float pad_y = std::max(2.0f, std::floor((t.control_height - t.type_body) * 0.5f));
    style.FramePadding = v2(compact ? 8.0f : 12.0f, pad_y);
    style.FrameRounding = t.dp(t.radius_sm);  // matches kit-drawn controls; popups keep radius_md
    style.FrameBorderSize = 0.0f;
    style.ItemSpacing = compact ? v2(8, 5) : v2(10, 8);
    style.ItemInnerSpacing = compact ? v2(6, 4) : v2(8, 6);
    style.CellPadding = compact ? v2(6, 3) : v2(8, 6);
    style.TouchExtraPadding = ImVec2(0, 0);
    style.IndentSpacing = t.dp(compact ? 16.0f : 20.0f);
    style.ColumnsMinSpacing = t.dp(6.0f);
    style.ScrollbarSize = t.dp(compact ? 10.0f : 12.0f);
    style.ScrollbarRounding = t.dp(compact ? 5.0f : 6.0f);
    style.GrabMinSize = t.dp(compact ? 10.0f : 12.0f);
    style.GrabRounding = t.dp(t.radius_sm);
    style.TabRounding = t.dp(t.radius_sm);
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = bw;
    style.TabBarOverlineSize = std::max(1.0f, t.dp(2.0f));
    style.SeparatorTextBorderSize = bw;
    style.SeparatorTextPadding = compact ? v2(14, 2) : v2(20, 3);
    style.SelectableTextAlign = ImVec2(0.0f, 0.5f);
    style.DisplaySafeAreaPadding = v2(3, 3);

    if (t.tier == RenderTier::Software) {
        // SDL's software renderer drops part of Dear ImGui's texture-based anti-aliased lines (the first part of
        // each thin horizontal line went missing); geometric anti-aliased lines render completely.
        style.AntiAliasedLinesUseTex = false;
    }

    ImVec4* c = style.Colors;
    auto set = [&](ImGuiCol idx, ImU32 col) { c[idx] = ImGui::ColorConvertU32ToFloat4(col); };
    const ImU32 none = WithAlpha(t.surface_base, 0.0f);
    // Indicator colours (marks drawn on surfaces, never behind text) use accent_bright; `bright_hi` is its
    // second, lighter shade for active / hovered indicators. Fills that carry text keep `accent`.
    const ImU32 bright = t.accent_bright;
    const ImU32 bright_hi = Mix(t.accent_bright, IM_COL32(255, 255, 255, 255), 0.25f);

    set(ImGuiCol_Text, t.text_primary);
    set(ImGuiCol_TextDisabled, t.text_disabled);
    set(ImGuiCol_WindowBg, t.glass);
    set(ImGuiCol_ChildBg, none);          // intentional: children inherit their parent's pane
    set(ImGuiCol_PopupBg, t.glass_strong);
    set(ImGuiCol_Border, t.border);
    set(ImGuiCol_BorderShadow, none);     // intentional: no embossed border shadow
    set(ImGuiCol_FrameBg, t.raised);
    set(ImGuiCol_FrameBgHovered, t.raised_hover);
    set(ImGuiCol_FrameBgActive, t.raised_active);
    set(ImGuiCol_TitleBg, t.neutral[1]);
    set(ImGuiCol_TitleBgActive, t.neutral[2]);
    set(ImGuiCol_TitleBgCollapsed, WithAlpha(t.neutral[1], 0.75f));
    set(ImGuiCol_MenuBarBg, t.neutral[1]);
    set(ImGuiCol_ScrollbarBg, WithAlpha(t.neutral[0], 0.30f));
    set(ImGuiCol_ScrollbarGrab, t.neutral[4]);
    set(ImGuiCol_ScrollbarGrabHovered, t.neutral[5]);
    set(ImGuiCol_ScrollbarGrabActive, t.neutral[6]);
    set(ImGuiCol_CheckMark, bright);
    set(ImGuiCol_SliderGrab, bright);
    set(ImGuiCol_SliderGrabActive, bright_hi);
    set(ImGuiCol_Button, t.raised);
    set(ImGuiCol_ButtonHovered, t.raised_hover);
    set(ImGuiCol_ButtonActive, t.raised_active);
    set(ImGuiCol_Header, t.accent_subtle);
    set(ImGuiCol_HeaderHovered, MulAlpha(t.accent_subtle, 1.45f));
    set(ImGuiCol_HeaderActive, MulAlpha(t.accent_subtle, 1.9f));
    set(ImGuiCol_Separator, t.divider);
    set(ImGuiCol_SeparatorHovered, WithAlpha(t.accent, 0.60f));
    set(ImGuiCol_SeparatorActive, t.accent);
    set(ImGuiCol_ResizeGrip, WithAlpha(t.accent, 0.20f));
    set(ImGuiCol_ResizeGripHovered, WithAlpha(t.accent, 0.55f));
    set(ImGuiCol_ResizeGripActive, WithAlpha(t.accent, 0.85f));
    set(ImGuiCol_TabHovered, t.raised_hover);
    set(ImGuiCol_Tab, t.neutral[2]);
    set(ImGuiCol_TabSelected, Mix(t.raised_active, t.accent, 0.16f));
    set(ImGuiCol_TabSelectedOverline, bright);
    set(ImGuiCol_TabDimmed, t.neutral[1]);
    set(ImGuiCol_TabDimmedSelected, t.raised);
    set(ImGuiCol_TabDimmedSelectedOverline, WithAlpha(bright, 0.50f));
    set(ImGuiCol_PlotLines, t.text_secondary);
    set(ImGuiCol_PlotLinesHovered, bright_hi);
    set(ImGuiCol_PlotHistogram, bright);
    set(ImGuiCol_PlotHistogramHovered, bright_hi);
    set(ImGuiCol_TableHeaderBg, t.neutral[2]);
    set(ImGuiCol_TableBorderStrong, t.neutral[4]);
    set(ImGuiCol_TableBorderLight, t.neutral[3]);
    set(ImGuiCol_TableRowBg, none);       // intentional: even rows show the pane
    set(ImGuiCol_TableRowBgAlt, t.glass_subtle);
    set(ImGuiCol_TextLink, bright);
    set(ImGuiCol_TextSelectedBg, WithAlpha(t.accent, 0.35f));
    set(ImGuiCol_DragDropTarget, bright);
    set(ImGuiCol_NavHighlight, t.focus_ring);  // focus ring: derived from accent_bright
    set(ImGuiCol_NavWindowingHighlight, WithAlpha(t.text_primary, 0.70f));
    set(ImGuiCol_NavWindowingDimBg, MulAlpha(t.overlay_scrim, 0.6f));
    set(ImGuiCol_ModalWindowDimBg, t.overlay_scrim);
}

void SetTheme(const Theme* theme) { g_theme = theme; }
const Theme& T() { return g_theme ? *g_theme : kDefaultTheme; }

ImU32 Mix(ImU32 a, ImU32 b, float t) {
    t = Clamp01(t);
    const Rgba x = Unpack(a), y = Unpack(b);
    Rgba o;
    o.r = x.r + (y.r - x.r) * t;
    o.g = x.g + (y.g - x.g) * t;
    o.b = x.b + (y.b - x.b) * t;
    o.a = x.a + (y.a - x.a) * t;
    return Pack(o);
}

ImU32 WithAlpha(ImU32 c, float alpha) {
    const ImU32 a = ImU32(std::lround(Clamp01(alpha) * 255.0f));
    return (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

ImU32 MulAlpha(ImU32 c, float factor) {
    const float a = float((c >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
    return WithAlpha(c, a * std::max(0.0f, factor));
}

ImU32 ContrastText(ImU32 background) {
    const ImU32 bg = background | IM_COL32(0, 0, 0, 255);
    return ContrastRatio(kTextDark, bg) >= ContrastRatio(kTextLight, bg) ? kTextDark : kTextLight;
}

float RelativeLuminance(ImU32 c) {
    const Rgba s = Unpack(c);
    return 0.2126f * SrgbToLinear(s.r) + 0.7152f * SrgbToLinear(s.g) + 0.0722f * SrgbToLinear(s.b);
}

float ContrastRatio(ImU32 a, ImU32 b) {
    float la = RelativeLuminance(a), lb = RelativeLuminance(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05f) / (lb + 0.05f);
}

}  // namespace ui_kit
