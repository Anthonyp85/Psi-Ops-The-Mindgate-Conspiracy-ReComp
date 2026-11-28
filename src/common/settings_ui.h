// SPDX-License-Identifier: GPL-2.0-or-later
// Live-Synced In-Game F1 / F2 / BACK+L3 Settings Overlay (6 tabs) and Upgraded Live HUD
// (FPS | ms | Upscaler | Render -> Display), drawn on the launcher kit in Compact density.

#pragma once

#include <cstdint>

#include "core/input.h"

namespace settings_ui {

// Initializes CLI/env flags (--open-settings / XBE_OPEN_SETTINGS) and caches plugin/GPU probes.
void Init();

// Loads the launcher kit fonts into the game's Dear ImGui font atlas. Call from the game window hook, after the
// ImGui context exists and before the GPU backend's first ImGui frame builds and uploads the atlas. Only the first
// call does anything; if the atlas is already built the overlay keeps Dear ImGui's default font.
void LoadOverlayFonts();

// Lock-free visibility query used by GPU backends to skip ImGui frame overhead when UI is closed.
bool HasVisibleUi();

// Detects gamepad BACK + L3 chord to toggle the live F1 Settings Overlay.
void OnPadPoll(int port, const input::Pad& pad);

// Draws the Live HUD and (when open) the 6-tab Live-Synced Settings Overlay inside app::kGame.ui.
void Draw(double fps);

}  // namespace settings_ui
