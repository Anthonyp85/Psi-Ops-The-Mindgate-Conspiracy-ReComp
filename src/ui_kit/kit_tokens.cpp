// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: design tokens (contract stub; the tokens workstream replaces this file).

#include "kit_tokens.h"

#include <cstring>

namespace ui_kit {

namespace {
const Theme kDefaultTheme{};
const Theme* g_theme = nullptr;
const AccentSwatch kSwatches[] = {
    {"default", "Default", IM_COL32(64, 216, 245, 255)},
};
}  // namespace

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
    t.scale = scale;
    t.tier = tier;
    t.density = density;
    t.reduced_motion = reduced_motion;
    t.accent = brand.accent;
    return t;
}

void ApplyToImGuiStyle(const Theme&, ImGuiStyle&) {}

void SetTheme(const Theme* theme) { g_theme = theme; }
const Theme& T() { return g_theme ? *g_theme : kDefaultTheme; }

ImU32 Mix(ImU32 a, ImU32, float) { return a; }
ImU32 WithAlpha(ImU32 c, float) { return c; }
ImU32 MulAlpha(ImU32 c, float) { return c; }
ImU32 ContrastText(ImU32) { return IM_COL32(255, 255, 255, 255); }
float RelativeLuminance(ImU32) { return 0.0f; }
float ContrastRatio(ImU32, ImU32) { return 1.0f; }

}  // namespace ui_kit
