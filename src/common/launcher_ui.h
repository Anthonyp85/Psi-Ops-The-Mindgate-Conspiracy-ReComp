// SPDX-License-Identifier: GPL-2.0-or-later
// Pre-game launcher on the launcher kit (Win32 + D3D12 on Windows, SDL3 + SDL_Renderer on Linux / Steam Deck).
// Torn down cleanly before game boot; guarantees zero settings.toml writes on an unconfigured exit.

#pragma once

namespace launcher_ui {

// Entry point assigned to app::kGame.launcher.
// Returns true to launch Psi-Ops, or false to exit cleanly without booting the game.
bool RunLauncher(void* hinstance);

}  // namespace launcher_ui
