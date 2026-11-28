// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: embedded fonts. The UI text face (regular + semibold, Latin-1 plus a few punctuation marks)
// and an icon subset are compiled into the executable by tools/gen_ui_kit_fonts.py, so rendering never
// depends on fonts installed on the host. Core tier.

#pragma once

#include <imgui.h>

#include "kit_icons.h"

namespace ui_kit {

struct FontSet {
    ImFont* body = nullptr;            // Theme::type_body, regular, icons merged
    ImFont* body_strong = nullptr;     // Theme::type_body, semibold
    ImFont* caption = nullptr;         // Theme::type_caption, regular
    ImFont* caption_strong = nullptr;  // Theme::type_caption, semibold (section labels, key caps; no icons)
    ImFont* title = nullptr;           // Theme::type_title, semibold, icons merged
    ImFont* display = nullptr;         // Theme::type_display, semibold (optional)
    bool has_icons = false;
};

struct FontOptions {
    bool icons = true;
    bool display_size = true;  // false skips the largest face (in-game overlay)
    float body_px = 15.0f;     // dp; other sizes follow the same ratio as the Theme type scale
    float caption_px = 12.0f;
    float title_px = 22.0f;
    float display_px = 32.0f;
};

// Adds the kit fonts to `atlas` at `scale`. The caller must have called atlas->Clear() and must rebuild
// the backend's font texture afterwards. `body` becomes the atlas default font. Returns false (and leaves
// `out` empty) only if the embedded data cannot be decoded; callers then fall back to AddFontDefault().
bool LoadFonts(ImFontAtlas* atlas, float scale, const FontOptions& options, FontSet& out);

// Active font set for the current ImGui context. Null members fall back to ImGui::GetFont().
void SetFonts(const FontSet* fonts);
const FontSet& F();

// Convenience accessors that never return null.
ImFont* FontBody();
ImFont* FontStrong();
ImFont* FontCaption();
ImFont* FontCaptionStrong();  // falls back to FontCaption()
ImFont* FontTitle();
ImFont* FontDisplay();

// UTF-8 string for an icon, for inline use in labels: ImGui::Text("%s Play", IconUtf8(Icon::Play)).
// Returns "" when the active font set has no icons, so labels degrade to plain text.
// Icons must never be passed through text sanitisers that strip code points above U+00FF.
const char* IconUtf8(Icon icon);

}  // namespace ui_kit
