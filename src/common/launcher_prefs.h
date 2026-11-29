// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher look-and-feel preferences persisted in the OPTIONAL [launcher] settings.toml table.
// The table is omitted while every field is at its default (same pattern as [ui_aspect]).

#pragma once

#include <string>
#include <string_view>

namespace launcher_prefs {

struct Prefs {
    std::string layout = "tabs";          // tabs | sidebar
    std::string accent;                   // accent id; empty = theme default
    bool reduced_motion = false;
    std::string backdrop = "procedural";  // procedural | picture | none
    std::string backdrop_image;           // UTF-8 host path (convert with app::Utf8ToPath when used)
    std::string backdrop_blur = "strong"; // strong | light | off
    // Where the launcher window was when settings were last saved. Size: client size in dp at host scale 1
    // (0 = not saved). Position: screen coordinates, only with window_has_pos.
    int window_width = 0;
    int window_height = 0;
    bool window_has_pos = false;
    int window_x = 0;
    int window_y = 0;
    bool window_maximized = false;
};

// Process-wide preferences (UI thread).
Prefs& Get();

// True when every field equals the default-constructed value.
bool IsDefault(const Prefs& p);

// Replaces unknown enum-like values with their defaults, an accent id that is not one of the kit's swatches
// (ui_kit::AccentSwatches) with the empty game default, and an implausible window size or position with
// "not saved".
void Sanitize(Prefs& p);

// Lowercased `id` when it names one of the kit's accent swatches, otherwise "" (the game's own accent).
std::string ValidAccent(std::string_view id);

// toml_table is a toml::table*. Load without a [launcher] table yields defaults.
void Load(const void* toml_table);
// Default prefs: erases any [launcher] table. Otherwise writes only the [launcher] table.
void Save(void* toml_table);

}  // namespace launcher_prefs
