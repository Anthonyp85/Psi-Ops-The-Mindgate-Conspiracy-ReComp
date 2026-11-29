// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Audio" settings panel (host output/mixing and synced in-game [game_options] volumes),
// used by the Pre-Game Launcher and the in-game F1 Overlay. Drawn with launcher-kit cards and rows.

#include "common/ui_common.h"
#include "../game/guest_settings.h"

#include <algorithm>
#include <cstdint>

#include "audio/audio.h"
#include "ui_kit/kit_widgets.h"

namespace ui_common {

namespace {

namespace uk = ui_kit;

// Search table and row labels, in drawing order. Row helpers take these entries directly.
enum AudioRow : int { kRowSpeakers, kRowMaster, kRowMute, kRowMuteUnfocused, kRowSfx, kRowMusic, kAudioRowCount };

const uk::SettingMeta kAudioRows[kAudioRowCount] = {
    {"audio.speakers", "Speakers", "Auto follows the system's default output.",
     "speaker configuration output channels stereo surround 5.1 mono", false},
    {"audio.master_volume", "Master volume", "Scales everything the game plays.", "volume loudness level", false},
    {"audio.mute", "Mute", "Silences all game audio.", "silence sound off", false},
    {"audio.mute_unfocused", "Mute when the window loses focus", "Silent while another window is in front.",
     "background focus alt-tab silence", false},
    {"audio.sfx_volume", "Effects and voice volume", "Also sets cutscene volume. Same as the game's SFX volume.",
     "sfx sound effects voice dialogue fmv cutscene video game_options", false},
    {"audio.music_volume", "Music volume", "Same as the game's music volume.", "music soundtrack game_options",
     false},
};

// Speaker modes, indexed like audio::kOutput* (Auto, Stereo, Surround, Mono).
const char* const kSpeakerLabels[4] = {"Auto", "Stereo", "5.1", "Mono"};

}  // namespace

void DrawAudioPanel(bool& dirty) {
    app::Settings& s = app::Get();

    if (uk::BeginCard("##audio_output", "Output")) {
        int out_idx = int(std::min(s.audio_output, audio::kOutputMono));
        if (uk::SegmentedRow(kAudioRows[kRowSpeakers], &out_idx, kSpeakerLabels, 4)) {
            s.audio_output = uint32_t(out_idx);
            audio::SetOutputMode(s.audio_output);
            dirty = true;
        }

        int vol = int(std::min(s.master_volume, 100u));
        if (uk::SliderIntRow(kAudioRows[kRowMaster], &vol, 0, 100, "%d%%")) {
            s.master_volume = uint32_t(std::clamp(vol, 0, 100));
            audio::SetMasterVolume(float(s.master_volume) / 100.0f);
            dirty = true;
        }

        if (uk::ToggleRow(kAudioRows[kRowMute], &s.audio_mute)) {
            audio::SetMuted(s.audio_mute);
            dirty = true;
        }

        if (uk::ToggleRow(kAudioRows[kRowMuteUnfocused], &s.mute_unfocused)) {
            dirty = true;
        }
        uk::EndCard();
    }

    // In-game volumes live in the guest profile and settings.toml [game_options].
    uk::SectionHeader("In-game audio", "Synced with the game's audio options");
    if (uk::BeginCard("##audio_game")) {
        psiops::guest_settings::GuestUserSettings gs = psiops::guest_settings::GetSettings();
        bool gs_changed = false;

        int sfx_vol = std::clamp(int(gs.sfx_volume), 0, 100);
        if (uk::SliderIntRow(kAudioRows[kRowSfx], &sfx_vol, 0, 100, "%d%%")) {
            gs.sfx_volume = std::clamp(sfx_vol, 0, 100);
            gs_changed = true;
        }

        int mus_vol = std::clamp(int(gs.music_volume), 0, 100);
        if (uk::SliderIntRow(kAudioRows[kRowMusic], &mus_vol, 0, 100, "%d%%")) {
            gs.music_volume = std::clamp(mus_vol, 0, 100);
            gs_changed = true;
        }

        if (gs_changed) {
            psiops::guest_settings::ApplyUiSettings(gs);
            dirty = true;
        }
        uk::EndCard();
    }
}

const ui_kit::SettingMeta* AudioPanelSettings(int* count) {
    if (count) *count = kAudioRowCount;
    return kAudioRows;
}

}  // namespace ui_common
