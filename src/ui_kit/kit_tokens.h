// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: design tokens. One GameBrand derives a full Theme (palette, type scale, spacing, radii,
// motion durations). Core tier: depends on Dear ImGui's public API and the C++ standard library only.

#pragma once

#include <cmath>
#include <cstdint>

#include <imgui.h>

namespace ui_kit {

// Which rasteriser draws the UI. Software = SDL's CPU renderer: no glow, fewer shadow layers, small radii.
enum class RenderTier : uint8_t { Gpu, Software };

// Comfortable = pre-game launcher (rows with descriptions). Compact = in-game overlay (label | control).
enum class Density : uint8_t { Comfortable, Compact };

// Procedural backdrop families. Each is generated in code from the brand accent and seed; no image assets.
enum class BackdropMotif : uint8_t { Waves, Rings, Grid, Nebula };

// Everything game-specific about the look. All strings must outlive the Theme built from it.
struct GameBrand {
    const char* title = "";          // full title shown in the title bar and the Play page lockup
    const char* short_title = "";    // compact form for narrow layouts
    const char* version_label = "";  // e.g. "v1.2.3"
    const char* cta_label = "PLAY";  // primary action label
    // Fill accent: the colour of surfaces that carry text (primary buttons, the on-state of toggles).
    // BuildTheme may nudge its lightness so text on it reaches 4.5:1.
    ImU32 accent = IM_COL32(64, 216, 245, 255);
    ImU32 accent_bright = 0;         // indicator colour; 0 derives it by lightening the accent
    float tint_strength = 0.35f;     // 0..1: how far the accent tints neutral surfaces and glass
    BackdropMotif motif = BackdropMotif::Waves;
    uint32_t seed = 1;               // deterministic backdrop variation
};

// Foreground / background / border triple for semantic status colours.
struct Tone {
    ImU32 fg = 0;
    ImU32 bg = 0;
    ImU32 border = 0;
};

struct Theme {
    // Context
    float scale = 1.0f;  // UI scale (Windows: DPI / 96; Linux: 1.0)
    RenderTier tier = RenderTier::Gpu;
    Density density = Density::Comfortable;
    bool reduced_motion = false;

    // Neutral ramp, index 0 = darkest. Tinted toward the accent by GameBrand::tint_strength.
    ImU32 neutral[10] = {};

    // Surfaces
    ImU32 surface_base = 0;   // opaque fallback behind everything
    ImU32 glass = 0;          // translucent pane over the backdrop
    ImU32 glass_strong = 0;   // more opaque pane (popups, title and status bars)
    ImU32 glass_subtle = 0;   // faint pane (hover wash, row background)
    ImU32 raised = 0;         // opaque raised control (buttons, inputs)
    ImU32 raised_hover = 0;
    ImU32 raised_active = 0;
    ImU32 overlay_scrim = 0;  // dims the page behind a modal
    ImU32 border = 0;
    ImU32 border_strong = 0;
    ImU32 divider = 0;

    // Text
    ImU32 text_primary = 0;
    ImU32 text_secondary = 0;
    ImU32 text_tertiary = 0;
    ImU32 text_disabled = 0;
    ImU32 text_on_accent = 0;

    // Accent. Two colours: `accent` is the FILL that carries text (text_on_accent reaches 4.5:1 on it);
    // `accent_bright` is the INDICATOR (slider fill and knob, navigation mark, focus ring, links, progress),
    // at least 3:1 against the reference surface.
    ImU32 accent = 0;
    ImU32 accent_hover = 0;
    ImU32 accent_pressed = 0;
    ImU32 accent_subtle = 0;  // low-alpha wash of accent_bright (selected nav item, active preset)
    ImU32 accent_bright = 0;  // indicator colour (see above)
    ImU32 focus_ring = 0;     // derived from accent_bright

    // Semantic
    Tone good, warn, bad, info, neutral_tone;

    // Shape, in dp (multiply through dp()).
    float radius_sm = 6.0f;   // buttons, inputs
    float radius_md = 8.0f;   // segmented tracks, popups
    float radius_lg = 14.0f;  // cards
    float radius_pill = 999.0f;
    float border_width = 1.0f;

    // Type scale, in dp. Fonts are loaded at these sizes by kit_fonts.
    float type_caption = 12.0f;
    float type_body = 15.0f;
    float type_title = 22.0f;
    float type_display = 32.0f;

    // Component metrics, in dp.
    float control_height = 32.0f;
    float row_min_height = 48.0f;   // Comfortable setting row
    float row_compact_height = 34.0f;
    float titlebar_height = 36.0f;
    float rail_width = 224.0f;
    float rail_collapsed_width = 64.0f;
    float tabstrip_height = 40.0f;  // pill track of the top tab strip
    float footer_height = 30.0f;    // status bar (status text, input hints, version)
    float content_max_width = 920.0f;

    // Elevation
    int shadow_layers = 4;      // Software tier uses fewer
    float shadow_alpha = 0.35f;

    // Motion durations in seconds. All zero when reduced_motion is set.
    float dur_fast = 0.06f;    // hover and focus feedback
    float dur_normal = 0.12f;  // selection pill, toggle knob, popups
    float dur_slow = 0.18f;    // banners

    // dp -> pixels at this theme's scale, rounded to whole pixels.
    float dp(float v) const { return std::round(v * scale); }
    // 4-pt spacing scale: space(1) = 4 dp, space(4) = 16 dp.
    float space(int n) const { return dp(4.0f * float(n)); }
};

// Named accent presets offered in the Appearance settings. Names are the kit's own.
struct AccentSwatch {
    const char* id;    // stable key persisted in settings
    const char* name;  // display name
    ImU32 color;
};
const AccentSwatch* AccentSwatches(int* count);
// Returns the swatch colour for `id`, or `fallback` when the id is unknown or empty.
ImU32 AccentFromId(const char* id, ImU32 fallback);

// Derives the whole theme from the brand. Pure function: same inputs, same Theme.
Theme BuildTheme(const GameBrand& brand, float scale, RenderTier tier, Density density, bool reduced_motion);

// Writes the theme into an ImGuiStyle (colours, rounding, padding; already scaled). Does not touch fonts.
void ApplyToImGuiStyle(const Theme& theme, ImGuiStyle& style);

// Active theme for the current ImGui context. The pointer must stay valid until replaced or cleared.
// One context at a time: the launcher sets it once; the overlay sets it at the start of each of its frames.
void SetTheme(const Theme* theme);
const Theme& T();

// Colour helpers (ImU32 is ABGR as produced by IM_COL32).
ImU32 Mix(ImU32 a, ImU32 b, float t);
ImU32 WithAlpha(ImU32 c, float alpha);     // replaces alpha with alpha * 255
ImU32 MulAlpha(ImU32 c, float factor);     // scales existing alpha
ImU32 ContrastText(ImU32 background);      // near-black or near-white, whichever reads better
float RelativeLuminance(ImU32 c);          // WCAG relative luminance, 0..1
float ContrastRatio(ImU32 a, ImU32 b);     // WCAG contrast ratio, 1..21

}  // namespace ui_kit
