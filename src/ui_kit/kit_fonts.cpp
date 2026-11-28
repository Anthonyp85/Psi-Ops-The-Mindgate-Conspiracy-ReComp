// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: embedded fonts (contract stub; the fonts workstream replaces this file).

#include "kit_fonts.h"

namespace ui_kit {

namespace {
const FontSet kNoFonts{};
const FontSet* g_fonts = nullptr;
}  // namespace

bool LoadFonts(ImFontAtlas*, float, const FontOptions&, FontSet& out) {
    out = FontSet{};
    return false;
}

void SetFonts(const FontSet* fonts) { g_fonts = fonts; }
const FontSet& F() { return g_fonts ? *g_fonts : kNoFonts; }

ImFont* FontBody() { return F().body ? F().body : ImGui::GetFont(); }
ImFont* FontStrong() { return F().body_strong ? F().body_strong : FontBody(); }
ImFont* FontCaption() { return F().caption ? F().caption : FontBody(); }
ImFont* FontTitle() { return F().title ? F().title : FontStrong(); }
ImFont* FontDisplay() { return F().display ? F().display : FontTitle(); }

const char* IconUtf8(Icon) { return ""; }

}  // namespace ui_kit
