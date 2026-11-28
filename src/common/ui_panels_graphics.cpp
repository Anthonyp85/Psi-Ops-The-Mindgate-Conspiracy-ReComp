// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Graphics" settings panel (hardware preset in game, upscaler, quality, textures) on launcher-kit cards
// and rows, used by the Pre-Game Launcher and the in-game F1 Overlay.

#include "common/ui_common.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "gpu/backend.h"
#include "ui_kit/kit_draw.h"
#include "ui_kit/kit_fonts.h"
#include "ui_kit/kit_tokens.h"
#include "ui_kit/kit_widgets.h"

namespace ui_common {

namespace {

namespace uk = ui_kit;

// ---- Setting table (search index and row labels) -----------------------------------------------------------

enum GraphicsRow {
    kRowUpscaler,
    kRowBackend,
    kRowQuality,
    kRowRenderScale,
    kRowRenderSize,
    kRowDlssPreset,
    kRowSharpness,
    kRowAspectCorrect,
    kRowAniso,
    kRowReplacement,
    kRowDump,
    kRowDumpFormat,
    kRowCount
};

const uk::SettingMeta kRows[kRowCount] = {
#ifdef _WIN32
    {"graphics.upscaler", "Upscaler", "Spatial upscalers are built in; DLSS, FSR 3.1 and XeSS need their plugin.",
     "upscaling backend fsr nis cas bicubic integer bilinear dlss fsr3 xess temporal spatial", false},
#else
    {"graphics.upscaler", "Upscaler", "Spatial upscalers are built in; DLSS, FSR 3.1 and XeSS are Windows only.",
     "upscaling backend fsr nis cas bicubic integer bilinear dlss fsr3 xess temporal spatial", false},
#endif
    {"graphics.backend_status", "Upscaler status", "Without its plugin a temporal upscaler falls back to FSR 1.0.",
     "plugin ready fallback built in", false},
    {"graphics.quality", "Upscale quality", "Internal render scale. Custom sets it with the render scale slider.",
     "quality native aa dlaa performance balanced ultra resolution scale", false},
    {"graphics.render_scale", "Render scale", "Custom internal resolution. Above 100% supersamples (SSAA).",
     "custom render scale percent resolution ssaa supersampling", false},
    {"graphics.render_resolution", "Render resolution", "Internal render size and the game viewport on this display.",
     "internal resolution viewport output preview", false},
    {"graphics.dlss_preset", "DLSS render preset", "DLSS model preset. Auto leaves the choice to the driver.",
     "dlss preset transformer cnn model", false},
    {"graphics.sharpness", "Sharpness", "Sharpening applied by the upscaler.", "sharpen sharpening rcas cas", false},
    {"graphics.aspect_correct", "Aspect-correct rendering",
     "Square pixels at 16:9, removing the stretch of the CRT pixel aspect.",
     "square pixel par aspect ratio 16:9 widescreen stretch crt", false},
    {"graphics.aniso", "Anisotropic filtering", "Default keeps the game's own texture filtering.",
     "anisotropic aniso af texture filtering sharp", false},
    {"graphics.replacement_textures", "Replacement textures", "Loads custom textures from textures/replacement/.",
     "custom replacement texture pack mod hd", false},
    {"graphics.dump_textures", "Dump textures on load", "Saves each texture the game loads to textures/dumps/.",
     "dump texture export mod", true},
    {"graphics.dump_format", "Dump format", "File format of dumped textures.", "dump texture format png dds", true},
};

// Rows drawn only in the in-game overlay. They are not in the launcher's search table.
const uk::SettingMeta kPresetRow = {"graphics.preset", "Hardware preset",
                                    "Sets resolution, upscaler and quality in one step.",
                                    "hardware preset steam deck handheld igpu 1080p 1440p 4k", false};
const uk::SettingMeta kActiveBackendRow = {"graphics.active_backend", "Active upscaler", nullptr,
                                           "live active backend runtime", false};

// ---- Small layout helpers ----------------------------------------------------------------------------------

float Dp(float v) { return uk::T().dp(v); }

// Widest control column a setting row in the current card can get (same rule as the kit's row layout). Call it
// inside a card, outside a row.
float RowControlMaxWidth() {
    const float pad = uk::T().density == uk::Density::Compact ? Dp(12) : Dp(16);
    const float inner = std::max(1.0f, ImGui::GetContentRegionAvail().x - pad);
    float cw = std::clamp(0.42f * inner, Dp(240), Dp(380));
    return std::min(cw, std::floor(inner * 0.6f));
}

// Status-only row: an optional badge followed by an optional fact chip in the control column.
void StatusRow(const uk::SettingMeta& meta, const char* badge, uk::Severity severity, const char* chip) {
    uk::BeginSettingRow(meta);
    const float y0 = ImGui::GetCursorPosY();
    if (badge) {
        if (chip) ImGui::SetCursorPosY(y0 + std::round((Dp(24) - Dp(20)) * 0.5f));
        uk::Badge(badge, severity);
    }
    if (chip) {
        if (badge) {
            ImGui::SameLine(0.0f, Dp(8));
            ImGui::SetCursorPosY(y0);
        }
        uk::Chip(chip);
    }
    uk::EndSettingRow();
}

// Read-only value row: the value in secondary text, right-aligned, clipped with an ellipsis to the control
// column. Hovering it shows `tooltip` (or the full value when it was clipped).
void ValueRow(const uk::SettingMeta& meta, const char* value, const char* tooltip) {
    const float max_w = RowControlMaxWidth();
    uk::BeginSettingRow(meta);
    ImFont* f = uk::FontBody();
    const float full_w = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, value).x;
    const float w = std::max(1.0f, std::min(std::ceil(full_w), max_w));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    uk::draw::TextEllipsis(ImGui::GetWindowDrawList(), f, f->FontSize, p, ImGui::GetColorU32(uk::T().text_secondary),
                           value, w);
    ImGui::Dummy(ImVec2(w, f->FontSize));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        const char* tip = (tooltip && *tooltip) ? tooltip : (full_w > w ? value : nullptr);
        if (tip) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(Dp(420));
            ImGui::TextUnformatted(tip);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    uk::EndSettingRow();
}

bool PluginReady(app::UpscalerMode m, const upscale::PluginProbe& probe) {
    if (m == app::UpscalerMode::Dlss) return probe.dlss_ready;
    if (m == app::UpscalerMode::Fsr3) return probe.fsr3_ready;
    if (m == app::UpscalerMode::Xess) return probe.xess_ready;
    return true;
}

// ---- Cards -------------------------------------------------------------------------------------------------

// In-game only: the launcher's Play page carries the preset control.
void DrawPresetCard(const upscale::PluginProbe& probe, app::Settings& s, bool& dirty, bool& needs_display_apply) {
    static constexpr app::HardwarePreset kPresets[6] = {
        app::HardwarePreset::SteamDeck, app::HardwarePreset::HandheldIgpu, app::HardwarePreset::Mainstream1080p,
        app::HardwarePreset::High1440p, app::HardwarePreset::Ultra4k, app::HardwarePreset::Custom};
    static constexpr const char* kPresetNames[6] = {"Steam Deck (1280x800)", "Handheld / iGPU", "1080p mainstream",
                                                    "1440p high", "4K ultra", "Custom"};
    if (!uk::BeginCard("##gfx_preset", "Hardware preset")) return;
    const char* preview = kPresetNames[5];
    for (int i = 0; i < 6; ++i) {
        if (s.hardware_preset == kPresets[i]) preview = kPresetNames[i];
    }
    uk::BeginSettingRow(kPresetRow);
    if (uk::BeginCombo("##preset", preview)) {
        for (int i = 0; i < 6; ++i) {
            const bool active = (s.hardware_preset == kPresets[i]);
            ImGui::PushID(i);
            // Every pick applies, including the current preset again (as the old preset buttons did).
            if (ImGui::Selectable(kPresetNames[i], active)) {
                if (kPresets[i] == app::HardwarePreset::Custom) {
                    s.hardware_preset = app::HardwarePreset::Custom;
                } else {
                    upscale::ApplyHardwarePreset(s, kPresets[i], probe);
                    needs_display_apply = true;
                }
                app::MarkHardwarePresetUserEdited();
                dirty = true;
            }
            if (active) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        uk::EndCombo();
    }
    uk::EndSettingRow();
    uk::EndCard();
}

void DrawUpscalingCard(const upscale::PluginProbe& probe, bool in_game, app::Settings& s, bool& dirty) {
    if (!uk::BeginCard("##gfx_upscaling", "Upscaling")) return;

    // Upscaler backend, with plugin readiness in the list.
    uk::BeginSettingRow(kRows[kRowUpscaler]);
    if (uk::BeginCombo("##upscaler", upscale::ModeName(s.upscaler))) {
        for (uint32_t i = 0; i < 9; ++i) {
            const auto m = app::UpscalerMode(i);
            std::string item = upscale::ModeName(m);
            if (upscale::IsTemporalMode(m)) item += PluginReady(m, probe) ? "  - plugin ready" : "  - falls back to FSR 1.0";
            const bool selected = (s.upscaler == m);
            ImGui::PushID(int(i));
            if (ImGui::Selectable(item.c_str(), selected)) {
                s.upscaler = m;
                s.hardware_preset = app::HardwarePreset::Custom;
                app::MarkUpscalerUserEdited();
                dirty = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        uk::EndCombo();
    }
    uk::EndSettingRow();

    // Live readiness of the selected backend.
    if (!upscale::IsTemporalMode(s.upscaler)) {
        StatusRow(kRows[kRowBackend], "Built in", uk::Severity::Success, nullptr);
    } else if (PluginReady(s.upscaler, probe)) {
        StatusRow(kRows[kRowBackend], "Plugin ready", uk::Severity::Success, nullptr);
    } else {
        StatusRow(kRows[kRowBackend], "Falls back to FSR 1.0", uk::Severity::Warning, nullptr);
    }

    // Quality tier.
    uk::BeginSettingRow(kRows[kRowQuality]);
    if (uk::BeginCombo("##quality", upscale::QualityName(s.upscale_quality))) {
        for (uint32_t i = 0; i < 7; ++i) {
            const auto q = app::UpscaleQuality(i);
            const bool selected = (s.upscale_quality == q);
            ImGui::PushID(int(i));
            if (ImGui::Selectable(upscale::QualityName(q), selected)) {
                s.upscale_quality = q;
                s.hardware_preset = app::HardwarePreset::Custom;
                app::MarkUpscalerUserEdited();
                dirty = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        uk::EndCombo();
    }
    uk::EndSettingRow();

    bool supersampling = false;
    if (s.upscale_quality == app::UpscaleQuality::Custom) {
        const bool temporal = upscale::IsTemporalMode(s.upscaler);
        int pct = int(s.render_percent);
        const int max_pct = temporal ? 100 : 200;
        uk::SettingMeta row = kRows[kRowRenderScale];
        if (temporal) row.description = "Custom internal resolution. Temporal upscalers stop at 100%.";
        if (uk::SliderIntRow(row, &pct, 33, max_pct, "%d%%")) {
            s.render_percent = uint32_t(std::clamp(pct, 33, max_pct));
            s.hardware_preset = app::HardwarePreset::Custom;
            app::MarkUpscalerUserEdited();
            dirty = true;
        }
        supersampling = !temporal && pct > 100;
    }

    // Live computed internal -> viewport resolution preview.
    {
        const app::Mode out_m = app::Output();
        const uint32_t disp_w = out_m.width ? out_m.width : 1920u;
        const uint32_t disp_h = out_m.height ? out_m.height : 1080u;
        const bool wide = (disp_w * 2u >= disp_h * 3u);
        const float asp = wide ? (16.0f / 9.0f) : (4.0f / 3.0f);
        const uint32_t vp_w =
            std::max(320u, uint32_t(std::lround(std::min<float>(float(disp_w), float(disp_h) * asp))));
        const uint32_t vp_h = std::max(240u, uint32_t(std::lround(float(vp_w) / asp)));
        uint32_t rw = 0, rh = 0;
        upscale::ComputeRenderSize(vp_w, vp_h, 640u, 480u, s.upscaler, s.upscale_quality, s.render_percent,
                                   s.aspect_correct_render, rw, rh);
        char sizes[96];
        std::snprintf(sizes, sizeof(sizes), "%ux%u  ->  %ux%u", rw, rh, vp_w, vp_h);
        char desc[160];
        std::snprintf(desc, sizeof(desc), "Internal render size, then the game viewport on the %ux%u display.", disp_w,
                      disp_h);
        uk::SettingMeta row = kRows[kRowRenderSize];
        row.description = desc;
        StatusRow(row, supersampling ? "SSAA" : nullptr, uk::Severity::Info, sizes);
    }

    if (s.upscaler == app::UpscalerMode::Dlss) {
        uk::BeginSettingRow(kRows[kRowDlssPreset]);
        if (uk::BeginCombo("##dlss_preset", upscale::DlssPresetName(s.dlss_preset))) {
            for (uint32_t i = 0; i < 4; ++i) {
                const auto dp = app::DlssPreset(i);
                const bool selected = (s.dlss_preset == dp);
                ImGui::PushID(int(i));
                if (ImGui::Selectable(upscale::DlssPresetName(dp), selected)) {
                    s.dlss_preset = dp;
                    app::MarkUpscalerUserEdited();
                    dirty = true;
                }
                if (selected) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            uk::EndCombo();
        }
        uk::EndSettingRow();
    }

    int sharp = int(s.upscale_sharpness);
    if (uk::SliderIntRow(kRows[kRowSharpness], &sharp, 0, 100, "%d%%")) {
        s.upscale_sharpness = uint32_t(std::clamp(sharp, 0, 100));
        s.hardware_preset = app::HardwarePreset::Custom;
        app::MarkUpscalerUserEdited();
        dirty = true;
    }

    if (uk::ToggleRow(kRows[kRowAspectCorrect], &s.aspect_correct_render)) {
        app::MarkUpscalerUserEdited();
        dirty = true;
    }

    if (in_game) {
        const gpu::UpscalerStatus st = gpu::GetUpscalerStatus();
        char value[192];
        std::snprintf(value, sizeof(value), "%s  %ux%u -> %ux%u",
                      st.active_label.empty() ? upscale::ModeShortName(s.upscaler) : st.active_label.c_str(),
                      st.render_w, st.render_h, st.vp_w, st.vp_h);
        uk::SettingMeta row = kActiveBackendRow;
        row.description = st.status_detail.empty() ? nullptr : st.status_detail.c_str();
        ValueRow(row, value, st.status_detail.c_str());
    }
    uk::EndCard();
}

void DrawTexturesCard(app::Settings& s, bool& dirty) {
    if (!uk::BeginCard("##gfx_textures", "Textures")) return;

    static constexpr uint32_t kAnisoVals[5] = {0, 2, 4, 8, 16};
    static constexpr const char* kAnisoNames[5] = {"Default", "2x", "4x", "8x", "16x"};
    int aniso_idx = 0;
    for (int i = 0; i < 5; ++i) {
        if (s.aniso == kAnisoVals[i]) aniso_idx = i;
    }
    if (uk::SegmentedRow(kRows[kRowAniso], &aniso_idx, kAnisoNames, 5)) {
        s.aniso = kAnisoVals[aniso_idx];
        app::MarkUpscalerUserEdited();
        dirty = true;
    }
    if (uk::ToggleRow(kRows[kRowReplacement], &s.custom_textures)) {
        dirty = true;
    }

    char adv_label[32];
    std::snprintf(adv_label, sizeof(adv_label), "Advanced (%d)", s.dump_textures ? 2 : 1);
    if (uk::BeginAdvanced("##gfx_textures_adv", adv_label)) {
        if (uk::ToggleRow(kRows[kRowDump], &s.dump_textures)) {
            dirty = true;
        }
        if (s.dump_textures) {
            static constexpr const char* kFormats[2] = {"PNG", "DDS"};
            int fmt_i = int(std::min(s.texture_dump_format, 1u));
            if (uk::SegmentedRow(kRows[kRowDumpFormat], &fmt_i, kFormats, 2)) {
                s.texture_dump_format = uint32_t(fmt_i);
                dirty = true;
            }
        }
        uk::EndAdvanced();
    }
    uk::EndCard();
}

}  // namespace

void DrawUpscalingGraphicsPanel(const upscale::PluginProbe& probe, bool in_game, bool& dirty,
                                bool& needs_display_apply) {
    app::Settings& s = app::Get();
    // The launcher's Play page carries the hardware preset; the overlay keeps its own preset row.
    if (in_game) DrawPresetCard(probe, s, dirty, needs_display_apply);
    DrawUpscalingCard(probe, in_game, s, dirty);
    DrawTexturesCard(s, dirty);
}

const ui_kit::SettingMeta* GraphicsPanelSettings(int* count) {
    if (count) *count = kRowCount;
    return kRows;
}

}  // namespace ui_common
