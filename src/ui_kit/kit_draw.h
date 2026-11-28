// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: draw primitives. Everything goes through ImDrawList so it works on SDL's software renderer:
// no shaders, no render targets, no imgui_internal.h. Core tier.
//
// Software-tier rule: axis-aligned, unrounded, single-colour quads are cheap (they become blits); rounded
// fills and multi-colour gradients are expensive. Primitives below degrade on RenderTier::Software.

#pragma once

#include <cstdint>

#include <imgui.h>

#include "kit_icons.h"
#include "kit_tokens.h"

namespace ui_kit::draw {

enum class Glass : uint8_t { Normal, Strong, Subtle };

// Translucent tinted pane with a hairline border. Rounding is in pixels (already scaled).
void GlassPane(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, Glass kind = Glass::Normal);

// Layered soft drop shadow around the rect [a, b]. `layers` <= 0 uses the theme's shadow_layers. On the Software
// tier: a single unrounded translucent strip under the bottom edge.
void SoftShadow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float spread, ImU32 color, int layers = 0);

// Soft outer glow in `color`. No-op on the Software tier.
void Glow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float radius, ImU32 color);

// Vertical two-stop gradient. On the Software tier this draws a flat fill of Mix(top, bottom, 0.5).
void GradientV(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom, float rounding = 0.0f);

// Keyboard / gamepad focus indicator. Draws only while ImGui navigation highlight is visible.
void FocusRing(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding);

// Rounded fill + optional border in one call, with the theme's border width. Built on Fill and Stroke;
// under is passed to Fill (see there).
void Panel(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, ImU32 fill, ImU32 border = 0, ImU32 under = 0);

// Rounded rect fill that stays on the software rasteriser's fast path.
//  - Gpu: one rounded AddRectFilled.
//  - Software: a 9-slice of three UNROUNDED rects (full-height centre column, left and right bands) plus
//    four small corner fans. A translucent color is first pre-mixed to an opaque colour over under
//    (0 = Theme::glass), because blended fills cost about four times as much and overlapping translucent
//    slices would show seams. A fully transparent colour draws nothing.
//  - rounding <= 0: a single unrounded rect on both tiers.
void Fill(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, ImU32 color, ImU32 under = 0);

// Rounded rect outline centred on the rect's edges (same geometry as ImDrawList::AddRect).
//  - Gpu: AddRect.
//  - Software: never an anti-aliased outline. Four thin UNROUNDED filled strips inset by the rounding so
//    they stay inside the rounded corners, plus a short staircase of small unrounded blocks per corner
//    (at most 8) so pills and focus rings stay closed. A translucent colour is pre-mixed over `under`
//    (0 = Theme::glass) like Fill, so the overlapping blocks show no darker joins.
void Stroke(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, ImU32 color, float thickness, ImU32 under = 0);

// Draws one icon glyph centred in the square of side `size` whose top-left corner is `pos`.
// No-op when the active font set has no icons.
void IconGlyph(ImDrawList* dl, ImVec2 pos, float size, Icon icon, ImU32 color);

// Single-line text clipped to max_width with a trailing ellipsis when it does not fit.
void TextEllipsis(ImDrawList* dl, ImFont* font, float font_size, ImVec2 pos, ImU32 color, const char* text,
                  float max_width);

// Single line clipped from the LEFT with a leading ellipsis when it does not fit (for paths: the file name
// stays visible). Cuts only on UTF-8 code point boundaries.
void TextEllipsisLeft(ImDrawList* dl, ImFont* font, float font_size, ImVec2 pos, ImU32 color, const char* text,
                      float max_width);

// Modal surfaces. ModalScrim dims the whole display with Theme::overlay_scrim (one unrounded rect, drawn
// outside the current clip rect). ModalPanel is the opaque strong pane a modal sits on: glass_strong
// composited over surface_base, border_strong hairline, radius_lg, and a soft shadow (one strip on the
// Software tier). Same look as the shell's quick-find panel and the file browser.
void ModalScrim(ImDrawList* dl);
void ModalPanel(ImDrawList* dl, ImVec2 a, ImVec2 b);

// Indeterminate activity spinner (arc rotating with motion::Time()). Requests frames while visible.
void Spinner(ImDrawList* dl, ImVec2 center, float radius, float thickness, ImU32 color);

}  // namespace ui_kit::draw
