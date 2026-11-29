// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "In-Game Options" panel (controller layout, camera, look sensitivity, gameplay toggles synced
// with [game_options]), used by the Pre-Game Launcher and the in-game F1 Overlay. Drawn with launcher-kit
// cards and rows.

#include "common/ui_common.h"
#include "../game/guest_settings.h"
#include "common/mkb_input.h"

#include <algorithm>
#include <cstdint>

#include "core/input.h"
#include "ui_kit/kit_widgets.h"

namespace ui_common {

namespace {

namespace uk = ui_kit;

// Search table and row labels, in drawing order. Row helpers take these entries directly.
enum OptionsRow : int {
    kRowLayout,
    kRowCamera,
    kRowYaw,
    kRowPitch,
    kRowInvertY,
    kRowInvertX,
    kRowVibration,
    kRowLookSpring,
    kRowQuickTips,
    kRowHud,
    kRowAutoHideHud,
    kRowReset,
    kOptionsRowCount
};

const uk::SettingMeta kOptionsRows[kOptionsRowCount] = {
    {"controls.game_button_layout", "Button layout", "The game's controller config. Config 1 is the default.",
     "controller button layout config game_options", false},
    {"controls.game_camera", "Camera preset", "The game's camera preset. B is the default.",
     "camera preset game_options", false},
    {"controls.game_look_horizontal", "Horizontal look speed", "Right stick turn speed. The default is 44.",
     "look sensitivity yaw turn speed right stick controller game_options", false},
    {"controls.game_look_vertical", "Vertical look speed", "Right stick pitch speed. The default is 43.",
     "look sensitivity pitch speed right stick controller game_options", false},
    {"controls.game_invert_y", "Invert Y axis", "Right stick pitch. Inverted on the Xbox; mouse invert is separate.",
     "invert y pitch controller right stick game_options", false},
    {"controls.game_invert_x", "Invert X axis", "Right stick yaw. Normal by default.",
     "invert x yaw controller right stick game_options", false},
    {"controls.game_vibration", "Vibration", "Turns the controller rumble motors on or off in game.",
     "vibration rumble force feedback controller game_options", false},
    {"controls.game_look_spring", "Look spring", "Recenters the camera pitch while moving. Off while aiming with the mouse.",
     "look spring auto center pitch camera game_options", false},
    {"controls.game_quick_tips", "Quick tips", "Shows the game's tutorial pop-ups.", "tips tutorial hints game_options",
     false},
    {"controls.game_hud", "Show HUD", "Health, Psi energy and weapon display in gameplay.",
     "hud visibility interface overlay game_options", false},
    {"controls.game_auto_hide_hud", "Auto-hide HUD", "Fades the HUD out when out of combat.",
     "hud auto hide fade game_options", false},
    {"controls.game_reset", "Reset in-game options", "Restores the game's default controller and gameplay options.",
     "reset defaults restore game_options", false},
};

const char* const kLayoutLabels[3] = {"Config 1", "Config 2", "Config 3"};
const char* const kCameraLabels[3] = {"A", "B", "C"};

}  // namespace

void DrawInGameControlsOptionsPanel(bool& dirty) {
    psiops::guest_settings::GuestUserSettings gs = psiops::guest_settings::GetSettings();
    bool gs_changed = false;
    const bool rebind_dis = mkb::IsRebinding();
    ImGui::BeginDisabled(rebind_dis);

    // Everything here lives in the guest profile and settings.toml [game_options].
    uk::SectionHeader("In-game controller", "Synced with the game's options");
    if (uk::BeginCard("##game_controller")) {
        int layout_idx = std::clamp(int(gs.controller_layout) - 2, 0, 2);
        if (uk::SegmentedRow(kOptionsRows[kRowLayout], &layout_idx, kLayoutLabels, 3)) {
            gs.controller_layout = uint32_t(layout_idx + 2);
            gs_changed = true;
        }

        int cam_idx = std::clamp(int(gs.camera_config), 0, 2);
        if (uk::SegmentedRow(kOptionsRows[kRowCamera], &cam_idx, kCameraLabels, 3)) {
            gs.camera_config = uint32_t(cam_idx);
            gs_changed = true;
        }

        int yaw_spd = std::clamp(int(gs.yaw_speed), 0, 100);
        if (uk::SliderIntRow(kOptionsRows[kRowYaw], &yaw_spd, 0, 100)) {
            gs.yaw_speed = std::clamp(yaw_spd, 0, 100);
            gs_changed = true;
        }

        int pitch_spd = std::clamp(int(gs.pitch_speed), 0, 100);
        if (uk::SliderIntRow(kOptionsRows[kRowPitch], &pitch_spd, 0, 100)) {
            gs.pitch_speed = std::clamp(pitch_spd, 0, 100);
            gs_changed = true;
        }

        if (uk::ToggleRow(kOptionsRows[kRowInvertY], &gs.controller_invert_y)) {
            gs_changed = true;
        }

        if (uk::ToggleRow(kOptionsRows[kRowInvertX], &gs.controller_invert_x)) {
            gs_changed = true;
        }

        if (uk::ToggleRow(kOptionsRows[kRowVibration], &gs.vibration)) {
            if (!gs.vibration) input::Rumble(0, 0, 0);
            gs_changed = true;
        }

        if (uk::ToggleRow(kOptionsRows[kRowLookSpring], &gs.look_spring)) {
            gs_changed = true;
        }
        uk::EndCard();
    }

    uk::SectionHeader("Gameplay", "Synced with the game's options");
    if (uk::BeginCard("##game_gameplay")) {
        if (uk::ToggleRow(kOptionsRows[kRowQuickTips], &gs.quick_tips)) {
            gs_changed = true;
        }

        if (uk::ToggleRow(kOptionsRows[kRowHud], &gs.hud_visible)) {
            gs_changed = true;
        }

        if (uk::ToggleRow(kOptionsRows[kRowAutoHideHud], &gs.auto_hide_hud)) {
            gs_changed = true;
        }

        uk::BeginSettingRow(kOptionsRows[kRowReset]);
        if (uk::Button("Reset##game_options")) {
            psiops::guest_settings::ResetToDefaults(true);
            psiops::guest_settings::ApplyUiSettings(psiops::guest_settings::MakeDefaultSettings());
            dirty = true;
        }
        uk::EndSettingRow();
        uk::EndCard();
    }
    ImGui::EndDisabled();

    if (gs_changed && !rebind_dis) {
        psiops::guest_settings::ApplyUiSettings(gs);
        dirty = true;
    }
}

const ui_kit::SettingMeta* InGameControlsPanelSettings(int* count) {
    if (count) *count = kOptionsRowCount;
    return kOptionsRows;
}

}  // namespace ui_common
