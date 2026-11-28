// SPDX-License-Identifier: GPL-2.0-or-later
// Pre-game launcher content on the launcher kit: the Psi-Ops brand, the launcher state, the six-page table
// (Play built from kit widgets; Graphics, Display, Audio, Controls and Tools hosting the shared settings
// panels), and the shell glue for the update checker (title chip, banner), the status line and Save.

#pragma once

#include <string>
#include <vector>

#include "app/app.h"
#include "common/file_browser_ui.h"
#include "common/update_checker.h"
#include "ui_kit/kit.h"
#include "upscale/upscaler_common.h"

namespace launcher_pages {

// Page indices are fixed: --launcher-tab N selects them.
enum PageIndex : int { kPagePlay = 0, kPageGraphics, kPageDisplay, kPageAudio, kPageControls, kPageTools, kPageCount };

struct LauncherState {
    bool settings_modified = false;  // a user change since the last save
    bool request_play = false;
    bool request_exit = false;
    // False during BMP / sequence captures: nothing the scripted input changes is ever written.
    bool writes_allowed = true;
    bool has_valid_game = false;
    app::DiscValidation disc_info{};
    bool has_disc_info = false;
    upscale::PluginProbe probe{};
    std::vector<app::GpuAdapterInfo> gpus;
    std::vector<app::MonitorInfo> monitors;
    file_browser_ui::FileBrowserUi browser;
    std::string status_banner;  // status bar text (empty: a ready / disc required line is shown instead)
    std::string tools_status;   // action feedback shown by the Tools panels
    bool upd_manual_pending = false;
    psiops::UpdateState prev_upd_state = psiops::UpdateState::Idle;
    psiops::UpdateStatusSnapshot upd_snap{};  // refreshed once per frame by BeginFrame
    void* native_window = nullptr;            // HWND or SDL_Window*, owner of the system file dialog
    float ui_scale = 1.0f;

    void RefreshDiscStatus();
};

// The launcher's brand. `accent` replaces the brand accent when non-zero (CLI or saved preference); the
// indicator colour is then derived from it.
const ui_kit::GameBrand& Brand(ImU32 accent_override);

// Six pages in canonical order (kPagePlay .. kPageTools). The draw callbacks reference `st`.
std::vector<ui_kit::PageDesc> BuildPages(LauncherState& st);

// Shell callbacks bound to `st` (can_play, Save, banners, title chips, status line, page change).
ui_kit::ShellCallbacks BuildShellCallbacks(LauncherState& st);

// Starts the startup update check when the preferences (or the mock environment) ask for it.
void MaybeStartUpdateCheck();

// Per frame, before DrawShell: snapshot the update checker and turn finished checks / downloads into
// status messages.
void BeginFrame(LauncherState& st);

// Writes settings.toml (only when writes are allowed) and clears the modified flag.
void SaveSettings(LauncherState& st);

}  // namespace launcher_pages
