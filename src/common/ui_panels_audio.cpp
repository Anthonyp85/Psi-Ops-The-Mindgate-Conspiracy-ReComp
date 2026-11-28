// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Audio" settings panel (host output/mixing and synced in-game [game_options] volumes),
// used by the Pre-Game Launcher and the in-game F1 Overlay.

#include "common/ui_common.h"
#include "common/ui_common_internal.h"
#include "../game/guest_settings.h"

#include <algorithm>
#include <cstdint>

#include "audio/audio.h"

namespace ui_common {

using detail::SectionHeading;

void DrawAudioPanel(bool& dirty) {
    app::Settings& s = app::Get();
    SectionHeading("Audio Output & Mixing");

    const char* outs[] = {"Auto (System Default)", "Stereo (2.0)", "Surround (5.1)", "Mono (1.0)"};
    int out_idx = int(std::min(s.audio_output, audio::kOutputMono));
    if (ImGui::Combo("Speaker Configuration", &out_idx, outs, 4)) {
        s.audio_output = uint32_t(out_idx);
        audio::SetOutputMode(s.audio_output);
        dirty = true;
    }

    int vol = int(std::min(s.master_volume, 100u));
    if (ImGui::SliderInt("Master Volume (%)", &vol, 0, 100, "%d%%")) {
        s.master_volume = uint32_t(std::clamp(vol, 0, 100));
        audio::SetMasterVolume(float(s.master_volume) / 100.0f);
        dirty = true;
    }

    if (ImGui::Checkbox("Mute Audio", &s.audio_mute)) {
        audio::SetMuted(s.audio_mute);
        dirty = true;
    }

    if (ImGui::Checkbox("Mute When Window Loses Focus", &s.mute_unfocused)) {
        dirty = true;
    }

    SectionHeading("In-Game Audio (Synced with Xbox Profile & [game_options])");
    psiops::guest_settings::GuestUserSettings gs = psiops::guest_settings::GetSettings();
    bool gs_changed = false;

    int sfx_vol = std::clamp(int(gs.sfx_volume), 0, 100);
    if (ImGui::SliderInt("SFX / Voice / FMV Volume (%)", &sfx_vol, 0, 100, "%d%%")) {
        gs.sfx_volume = std::clamp(sfx_vol, 0, 100);
        gs_changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Synced 1:1 with in-game Options -> Audio -> SFX Volume and persisted in settings.toml [game_options].");
    }

    int mus_vol = std::clamp(int(gs.music_volume), 0, 100);
    if (ImGui::SliderInt("Music Volume (%)", &mus_vol, 0, 100, "%d%%")) {
        gs.music_volume = std::clamp(mus_vol, 0, 100);
        gs_changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Synced 1:1 with in-game Options -> Audio -> Music Volume and persisted in settings.toml [game_options].");
    }

    if (gs_changed) {
        psiops::guest_settings::ApplyUiSettings(gs);
        dirty = true;
    }
}

// No launcher-kit rows yet: the launcher wraps this panel in a card and search skips it.
const ui_kit::SettingMeta* AudioPanelSettings(int* count) {
    if (count) *count = 0;
    return nullptr;
}

}  // namespace ui_common
