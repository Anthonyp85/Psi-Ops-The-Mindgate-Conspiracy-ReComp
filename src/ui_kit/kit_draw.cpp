// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: draw primitives (contract stub; the tokens + draw workstream replaces this file).

#include "kit_draw.h"

namespace ui_kit::draw {

void GlassPane(ImDrawList*, ImVec2, ImVec2, float, Glass) {}
void SoftShadow(ImDrawList*, ImVec2, ImVec2, float, float, ImU32, int) {}
void Glow(ImDrawList*, ImVec2, ImVec2, float, float, ImU32) {}
void GradientV(ImDrawList*, ImVec2, ImVec2, ImU32, ImU32, float) {}
void FocusRing(ImDrawList*, ImVec2, ImVec2, float) {}
void Panel(ImDrawList*, ImVec2, ImVec2, float, ImU32, ImU32) {}
void IconGlyph(ImDrawList*, ImVec2, float, Icon, ImU32) {}
void TextEllipsis(ImDrawList*, ImFont*, float, ImVec2, ImU32, const char*, float) {}
void Spinner(ImDrawList*, ImVec2, float, float, ImU32) {}

}  // namespace ui_kit::draw
