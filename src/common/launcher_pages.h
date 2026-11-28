// SPDX-License-Identifier: GPL-2.0-or-later
// Pre-game launcher content on the launcher kit: the Psi-Ops brand, the launcher state, the six-page table
// (Play built from kit widgets; Graphics, Display, Audio, Controls and Tools hosting the shared settings
// panels, plus the launcher's own Appearance card on Tools), and the shell glue for the update checker
// (title chip, banner), the status line and Save.

#pragma once

#include <cstdint>
#include <filesystem>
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

// The launcher's look: the saved [launcher] preferences with this run's command-line overrides applied.
struct Look {
    bool sidebar = false;
    std::string accent;                   // validated swatch id; empty = the game's own accent
    bool reduced_motion = false;
    std::string backdrop = "procedural";  // procedural | picture | none
    std::string backdrop_image;           // UTF-8 path (relative = against the executable's folder)
    std::string backdrop_blur = "strong"; // strong | light | off
    bool operator==(const Look&) const = default;
};

// One-run command-line overrides (--launcher-layout, --launcher-accent, --launcher-reduced-motion). Each one
// wins until the user changes that row; it is never written to the preferences by itself.
struct LookOverrides {
    bool layout = false;
    bool layout_sidebar = false;
    bool accent = false;
    std::string accent_id;  // validated; empty = game accent
    bool reduced_motion = false;
};

// What the shared in-app file browser was opened for.
enum class BrowsePurpose { DiscImage, Picture };

struct LauncherState {
    bool settings_modified = false;  // a user change since the last save
    bool request_play = false;
    bool request_exit = false;
    // False during BMP / sequence captures: nothing the scripted input changes is ever written.
    bool writes_allowed = true;
    // The user moved, resized or maximized the window in this run: Play saves it with the settings (it never
    // shows as an unsaved change, and Exit does not write it).
    bool window_placement_changed = false;
    bool has_valid_game = false;
    app::DiscValidation disc_info{};
    bool has_disc_info = false;
    upscale::PluginProbe probe{};
    std::vector<app::GpuAdapterInfo> gpus;
    std::vector<app::MonitorInfo> monitors;
    file_browser_ui::FileBrowserUi browser;
    BrowsePurpose browse_purpose = BrowsePurpose::DiscImage;
    // Appearance: overrides from the command line, a revision bumped by every appearance change (the launcher
    // rebuilds theme, layout and backdrop when it moves), and the result of the last picture bake.
    LookOverrides look_cli;
    uint32_t look_rev = 0;
    std::string picture_error;  // why the chosen picture is not shown (empty: shown, or none chosen)
    std::string picture_badge;  // short form of picture_error for the status badge
    std::string picture_info;   // "1920 x 1080 PNG" once it was loaded
    bool picture_feedback = false;  // the user just chose a picture: report the bake in the status bar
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

// Saved preferences plus the command-line overrides still in force.
Look EffectiveLook(const LauncherState& st);

// Picture path as used for loading: UTF-8 -> path, relative to the executable's folder.
std::filesystem::path ResolvePicturePath(const std::string& utf8);

// The file browser confirmed `picked` (a disc image or a picture, per st.browse_purpose).
void OnBrowserPicked(LauncherState& st, const std::filesystem::path& picked);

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
