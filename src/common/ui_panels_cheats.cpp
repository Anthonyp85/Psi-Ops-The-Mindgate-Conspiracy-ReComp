// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Cheats" panel (live status, persistent toggles, instant actions, indicator option and shortcut legend),
// drawn with launcher-kit cards and rows. Used by the pre-game launcher and the in-game F1 / F2 overlay. Every
// change goes through the psiops::cheats queue; guest memory is only touched on the guest thread.

#include "common/ui_common.h"
#include "../game/cheats.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>

#include "ui_kit/kit.h"

namespace ui_common {

namespace {

namespace uk = ui_kit;
using psiops::cheats::CheatAction;
using psiops::cheats::CheatToggle;

float Dp(float v) { return uk::T().dp(v); }

// ---- Searchable rows ----------------------------------------------------------------------------------------

enum CheatsRow : int {
    kRowStatus,
    kRowArmed,
    kRowGodMode,  // toggles, in CheatToggle order
    kRowInfinitePsi,
    kRowBottomlessClip,
    kRowInfiniteReserve,
    kRowSuperPsi,
    kRowOneHitKills,
    kRowHeal,  // actions, in CheatAction order
    kRowRefillAmmo,
    kRowUnlockPsi,
    kRowGiveWeapons,
    kRowShowIndicator,
    kRowKeyQuick,
    kRowKeyOverlay,
    kRowKeyTabs,
    kCheatsRowCount
};

const uk::SettingMeta kCheatsRows[kCheatsRowCount] = {
    {"cheats.status", "Game state", nullptr, "cheats trainer status mission level player", false},
    {"cheats.disable_all", "Armed toggles", "Turns off every armed toggle at once.",
     "cheats disable all off reset armed active", false},
    {"cheats.god_mode", "God mode", "Nick takes no damage and stays at full health.",
     "cheats invulnerable invincible health damage", false},
    {"cheats.infinite_psi", "Infinite Psi", "Psi energy stays at 100% and never drains.",
     "cheats psi energy mana unlimited", false},
    {"cheats.bottomless_clip", "Bottomless clip", "Equipped and holstered magazines never run dry, so no reloading.",
     "cheats ammo magazine reload clip unlimited", false},
    {"cheats.infinite_reserve_ammo", "Infinite reserve ammo", "Reserve ammo for every owned weapon stays at maximum.",
     "cheats ammo reserve unlimited", false},
    {"cheats.super_psi", "Super Psi", "The game's own Super Psi amplifier: stronger telekinesis and pyrokinesis.",
     "cheats psi power damage telekinesis pyrokinesis", false},
    {"cheats.one_hit_kills", "One-hit kills",
     "Hostile soldiers die in one hit. Bosses, mind-controlled puppets and scripted NPCs are protected.",
     "cheats kill enemies damage instant", false},
    {"cheats.full_heal", "Full heal and Psi", "Restores Nick's health and Psi energy to 100%.",
     "cheats heal health psi restore", false},
    {"cheats.refill_ammo", "Refill all ammo", "Fills magazines and reserve ammo for every owned weapon.",
     "cheats ammo refill", false},
    {"cheats.unlock_psi", "Unlock all Psi powers",
     "Grants telekinesis, remote view, mind drain, pyrokinesis, mind control and aura view in this mission.",
     "cheats psi powers unlock abilities", false},
    {"cheats.give_weapons", "Give all weapons", "Grants the full arsenal and fills every magazine and reserve.",
     "cheats weapons arsenal guns ammo", false},
    {"cheats.show_indicator", "Show cheats indicator",
     "A small CHEATS ACTIVE (N) pill in the bottom-left corner while cheats are armed.",
     "cheats hud badge indicator pill overlay", false},
    {"cheats.key_quick", "Quick cheats", "Opens the cheats tab in game.", "cheats shortcut key f2 hotkey", false},
    {"cheats.key_overlay", "Settings overlay", "Opens the in-game settings.",
     "overlay shortcut key f1 back l3 hotkey", false},
    {"cheats.key_tabs", "Switch tabs", "Moves between the overlay tabs.", "overlay tabs shoulder lb rb", false},
};

// Live readouts, only drawn during a mission; not worth a search entry.
const uk::SettingMeta kVitalsRow = {"cheats.vitals", "Health and Psi", nullptr, nullptr, false};
const uk::SettingMeta kAmmoRow = {"cheats.ammo", "Ammo", "Active magazine + reserve pool, and weapons owned.", nullptr,
                                  false};

const uk::SettingMeta& ToggleMeta(CheatToggle id) {
    const int i = int(id);
    return kCheatsRows[kRowGodMode + std::clamp(i, 0, int(psiops::cheats::kCheatToggleCount) - 1)];
}

const uk::SettingMeta& ActionMeta(CheatAction id) {
    const int i = int(id);
    return kCheatsRows[kRowHeal + std::clamp(i, 0, int(psiops::cheats::kCheatActionCount) - 1)];
}

const psiops::cheats::CheatActionInfo* FindCheatActionInfo(CheatAction action) {
    const auto& infos = psiops::cheats::GetActionInfos();
    const size_t idx = static_cast<size_t>(action);
    if (idx < infos.size() && infos[idx].id == action) return &infos[idx];
    for (const auto& info : infos) {
        if (info.id == action) return &info;
    }
    return nullptr;
}

// Row control: right-aligned secondary text, clipped with an ellipsis so it never leaves the control column.
void ValueText(const char* text) {
    const uk::Theme& t = uk::T();
    ImFont* f = uk::FontBody();
    const float cap = Dp(240);
    const float tw = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, text).x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    uk::draw::TextEllipsis(ImGui::GetWindowDrawList(), f, f->FontSize, ImVec2(std::round(p.x), std::round(p.y)),
                           uk::MulAlpha(t.text_secondary, ImGui::GetStyle().Alpha), text, cap);
    ImGui::Dummy(ImVec2(std::min(std::ceil(tw), cap), f->FontSize));
}

// Key caps with short separators ("or", "+", "/") between them, all on one vertically centred line.
// parts alternate: key, separator, key, separator, key ...
void KeySequence(std::initializer_list<const char*> parts) {
    const float y0 = ImGui::GetCursorPosY();
    ImFont* fc = uk::FontCaption();
    float cap_h = fc->FontSize;
    int i = 0;
    for (const char* part : parts) {
        if (i > 0) ImGui::SameLine(0.0f, Dp(5));
        if (i % 2 == 0) {
            ImGui::SetCursorPosY(y0);
            uk::KeyCap(part);
            cap_h = ImGui::GetItemRectSize().y;
        } else {
            ImGui::SetCursorPosY(y0 + std::max(0.0f, std::round((cap_h - fc->FontSize) * 0.5f)));
            uk::TextCaption(part);
        }
        ++i;
    }
}

}  // namespace

void DrawCheatsPanel(float ui_scale, bool& dirty, std::string* out_status) {
    (void)ui_scale;  // sizes follow the kit theme's scale
    UpdateUiPrefs& ui_prefs = GetUpdatePrefs();
    const psiops::cheats::CheatRuntimeStatus st = psiops::cheats::GetRuntimeStatus();
    const bool replay_locked = st.replay_active;
    const bool has_active_cheats = !replay_locked && st.active_toggle_count > 0;
    const bool can_run_actions = !replay_locked && st.in_level && st.player_alive;

    // 1. Live status
    uk::SectionHeader("Cheats", "F2 opens them in game");
    if (uk::BeginCard("##cheats_status")) {
        const char* badge = "No mission";
        uk::Severity sev = uk::Severity::Neutral;
        std::string desc;
        if (replay_locked) {
            badge = "Replay lock";
            sev = uk::Severity::Error;
            desc = "A deterministic replay or autotest is running: every cheat and action is suppressed.";
        } else if (st.in_level) {
            if (!st.player_alive) {
                badge = "Player down";
                sev = uk::Severity::Error;
            } else if (st.mind_controlling) {
                badge = "Mind control";
                sev = uk::Severity::Info;
            } else {
                badge = "In mission";
                sev = uk::Severity::Success;
            }
            desc = "Toggles apply live; instant actions need Nick alive.";
        } else {
            desc = "Load a mission or the training room for instant actions. Toggles can be armed any time.";
        }
        uk::SettingMeta status_row = kCheatsRows[kRowStatus];
        status_row.description = desc.c_str();
        uk::BeginSettingRow(status_row);
        uk::Badge(badge, sev);
        uk::EndSettingRow();
        if (replay_locked && uk::T().density == uk::Density::Compact) uk::TextWrappedSecondary(desc.c_str());

        if (st.in_level && !replay_locked) {
            char vit[96];
            std::snprintf(vit, sizeof(vit), "HP %.0f / %.0f   Psi %.0f / %.0f", double(st.health),
                          double(st.max_health), double(st.psi), double(st.max_psi));
            uk::BeginSettingRow(kVitalsRow);
            ValueText(vit);
            uk::EndSettingRow();

            char ammo[96];
            std::snprintf(ammo, sizeof(ammo), "%d / %d + %d / %d, %u weapons", int(st.clip_ammo),
                          int(st.max_clip_ammo), int(st.reserve_ammo), int(st.max_reserve_ammo),
                          unsigned(st.owned_weapon_count));
            uk::BeginSettingRow(kAmmoRow);
            ValueText(ammo);
            uk::EndSettingRow();
        }

        uk::BeginSettingRow(kCheatsRows[kRowArmed]);
        if (has_active_cheats) {
            char dis[64];
            std::snprintf(dis, sizeof(dis), "Disable all (%u)###DisableAllCheatsBtn", unsigned(st.active_toggle_count));
            if (uk::Button(dis, uk::ButtonKind::Danger, ImVec2(0, 0), uk::Icon::Close)) {
                psiops::cheats::DisableAllCheats();
                dirty = true;
                if (out_status) *out_status = "Disabled all active persistent cheats.";
            }
        } else {
            uk::Badge(replay_locked ? "Suppressed" : "None armed", uk::Severity::Neutral);
        }
        uk::EndSettingRow();
        uk::EndCard();
    }

    if (!replay_locked && !st.last_action_feedback.empty()) {
        const std::string clean_fb = SanitizeUiText(st.last_action_feedback, true, 118);
        bool dismissed = false;
        uk::InfoBar("##cheat_feedback", st.last_action_is_warning ? uk::Severity::Warning : uk::Severity::Success,
                    nullptr, clean_fb.c_str(), nullptr, 0, &dismissed);
        if (dismissed) psiops::cheats::ClearActionFeedback();
    }

    // 2. Persistent toggles
    uk::SectionHeader("Toggles", "Saved in settings.toml; arm any time");
    if (uk::BeginCard("##cheats_toggles")) {
        if (replay_locked) ImGui::BeginDisabled(true);
        for (const psiops::cheats::CheatToggleInfo& info : psiops::cheats::GetToggleInfos()) {
            const uk::SettingMeta& meta = ToggleMeta(info.id);
            bool armed = !replay_locked && psiops::cheats::GetToggle(info.id);
            const bool effective = armed && st.in_level && psiops::cheats::IsToggleEffective(info.id);
            bool changed = false;
            if (effective) {
                // Armed and active in the current mission: say so next to the switch.
                uk::BeginSettingRow(meta);
                const float y0 = ImGui::GetCursorPosY();
                ImGui::SetCursorPosY(y0 + Dp(1));
                uk::Badge("Active", uk::Severity::Success);
                ImGui::SameLine(0.0f, Dp(10));
                ImGui::SetCursorPosY(y0);
                changed = uk::Toggle("##toggle", &armed);
                uk::EndSettingRow();
            } else {
                changed = uk::ToggleRow(meta, &armed);
            }
            if (changed) {
                psiops::cheats::SetToggle(info.id, armed);
                dirty = true;
            }
        }
        if (replay_locked) ImGui::EndDisabled();
        uk::EndCard();
    }

    // 3. Instant actions (queued; the guest thread runs them)
    const char* actions_note = can_run_actions ? "Ready"
                               : replay_locked ? "Suppressed during replays and autotests"
                                               : "Need an active mission with Nick alive";
    uk::SectionHeader("Instant actions", actions_note);
    if (uk::BeginCard("##cheats_actions")) {
        if (!can_run_actions) ImGui::BeginDisabled(true);
        constexpr CheatAction kActions[] = {CheatAction::FullHealAndPsi, CheatAction::RefillAllAmmo,
                                            CheatAction::UnlockAllPsiPowers, CheatAction::GiveAllWeaponsAndAmmo};
        for (CheatAction action : kActions) {
            const uk::SettingMeta& meta = ActionMeta(action);
            uk::BeginSettingRow(meta);
            if (uk::Button("Run", uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::Lightning)) {
                psiops::cheats::EnqueueAction(action);
                if (out_status) {
                    const psiops::cheats::CheatActionInfo* info = FindCheatActionInfo(action);
                    const char* label = (info && info->label && *info->label) ? info->label : meta.label;
                    *out_status = std::string("Queued cheat action: ") + label;
                }
            }
            uk::EndSettingRow();
        }
        if (!can_run_actions) ImGui::EndDisabled();
        uk::EndCard();
    }

    // 4. Indicator and shortcut legend
    // The legend rows hold no focusable control, so the toggle goes last: gamepad focus on it scrolls the whole
    // card into view.
    if (uk::BeginCard("##cheats_hud", "Shortcuts and indicator")) {
        uk::BeginSettingRow(kCheatsRows[kRowKeyQuick]);
        KeySequence({"F2"});
        uk::EndSettingRow();
        uk::BeginSettingRow(kCheatsRows[kRowKeyOverlay]);
        KeySequence({"F1", "or", "Back", "+", "L3"});
        uk::EndSettingRow();
        uk::BeginSettingRow(kCheatsRows[kRowKeyTabs]);
        KeySequence({"LB", "/", "RB"});
        uk::EndSettingRow();
        if (uk::ToggleRow(kCheatsRows[kRowShowIndicator], &ui_prefs.show_cheats_hud)) {
            dirty = true;
        }
        uk::EndCard();
    }
}

const ui_kit::SettingMeta* CheatsPanelSettings(int* count) {
    if (count) *count = kCheatsRowCount;
    return kCheatsRows;
}

}  // namespace ui_common
