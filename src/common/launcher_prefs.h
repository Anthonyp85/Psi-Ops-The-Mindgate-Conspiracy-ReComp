// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher look-and-feel preferences persisted in the OPTIONAL [launcher] settings.toml table.
// The table is omitted while every field is at its default (same pattern as [ui_aspect]).

#pragma once

#include <string>

namespace launcher_prefs {

struct Prefs {
    std::string layout = "sidebar";       // sidebar | tabs
    std::string accent;                   // accent id; empty = theme default
    bool reduced_motion = false;
    std::string backdrop = "procedural";  // procedural | picture | none
    std::string backdrop_image;           // UTF-8 host path (convert with app::Utf8ToPath when used)
    std::string backdrop_blur = "strong"; // strong | light | off
};

// Process-wide preferences (UI thread).
Prefs& Get();

// True when every field equals the default-constructed value.
bool IsDefault(const Prefs& p);

// Replaces unknown enum-like values with their defaults.
void Sanitize(Prefs& p);

// toml_table is a toml::table*. Load without a [launcher] table yields defaults.
void Load(const void* toml_table);
// Default prefs: erases any [launcher] table. Otherwise writes only the [launcher] table.
void Save(void* toml_table);

}  // namespace launcher_prefs
