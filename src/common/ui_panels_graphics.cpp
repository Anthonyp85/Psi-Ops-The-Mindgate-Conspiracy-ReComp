// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Upscaling & Graphics" settings panel (hardware presets, upscaler, quality, textures),
// used by the Pre-Game Launcher and the in-game F1 Overlay.

#include "common/ui_common.h"
#include "common/ui_common_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "gpu/backend.h"

namespace ui_common {

using detail::kBadgeAmber;
using detail::kBadgeCyan;
using detail::kBadgeGreen;
using detail::SectionHeading;

void DrawUpscalingGraphicsPanel(const upscale::PluginProbe& probe, bool in_game, bool& dirty,
                                bool& needs_display_apply) {
    app::Settings& s = app::Get();

    SectionHeading("Hardware Presets");
    static constexpr app::HardwarePreset kPresets[6] = {
        app::HardwarePreset::SteamDeck, app::HardwarePreset::HandheldIgpu, app::HardwarePreset::Mainstream1080p,
        app::HardwarePreset::High1440p, app::HardwarePreset::Ultra4k, app::HardwarePreset::Custom};
    static constexpr const char* kPresetShort[6] = {
        "Steam Deck (1280x800)", "Handheld / iGPU", "1080p Mainstream", "1440p High", "4K Ultra", "Custom"};
    for (int i = 0; i < 6; ++i) {
        if (i > 0) ImGui::SameLine();
        // Snapshot before the button: clicking it changes s.hardware_preset, and Push/Pop must stay paired.
        const bool active = (s.hardware_preset == kPresets[i]);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.50f, 0.64f, 1.0f));
        }
        if (ImGui::Button(kPresetShort[i])) {
            if (kPresets[i] == app::HardwarePreset::Custom) {
                s.hardware_preset = app::HardwarePreset::Custom;
            } else {
                upscale::ApplyHardwarePreset(s, kPresets[i], probe);
                needs_display_apply = true;
            }
            app::MarkHardwarePresetUserEdited();
            dirty = true;
        }
        if (active) ImGui::PopStyleColor();
    }

    SectionHeading("9-Upscaler Suite & Resolution Scaling");

    // Upscaler backend selector with live readiness badges
    const char* cur_mode_label = upscale::ModeName(s.upscaler);
    if (ImGui::BeginCombo("Upscaler Backend", cur_mode_label)) {
        for (uint32_t i = 0; i < 9; ++i) {
            auto m = app::UpscalerMode(i);
            bool ready = true;
            const char* tag = " [Ready]";
            if (m == app::UpscalerMode::Dlss) {
                ready = probe.dlss_ready;
                tag = ready ? " [Ready]" : " [Fallback -> FSR 1.0]";
            } else if (m == app::UpscalerMode::Fsr3) {
                ready = probe.fsr3_ready;
                tag = ready ? " [Ready]" : " [Fallback -> FSR 1.0]";
            } else if (m == app::UpscalerMode::Xess) {
                ready = probe.xess_ready;
                tag = ready ? " [Ready]" : " [Fallback -> FSR 1.0]";
            }
            std::string item = std::string(upscale::ModeName(m)) + tag;
            bool selected = (s.upscaler == m);
            if (ImGui::Selectable(item.c_str(), selected)) {
                s.upscaler = m;
                s.hardware_preset = app::HardwarePreset::Custom;
                app::MarkUpscalerUserEdited();
                dirty = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    // Live badge row for the selected backend
    ImGui::SameLine();
    if (!upscale::IsTemporalMode(s.upscaler)) {
        DrawBadge("Built-In [Ready]", kBadgeGreen);
    } else if ((s.upscaler == app::UpscalerMode::Dlss && probe.dlss_ready) ||
               (s.upscaler == app::UpscalerMode::Fsr3 && probe.fsr3_ready) ||
               (s.upscaler == app::UpscalerMode::Xess && probe.xess_ready)) {
        DrawBadge("Plugin [Ready]", kBadgeGreen);
    } else {
        DrawBadge("Auto-Fallback -> FSR 1.0", kBadgeAmber);
    }

    // Quality tier selector
    if (ImGui::BeginCombo("Upscale Quality", upscale::QualityName(s.upscale_quality))) {
        for (uint32_t i = 0; i < 7; ++i) {
            auto q = app::UpscaleQuality(i);
            bool selected = (s.upscale_quality == q);
            if (ImGui::Selectable(upscale::QualityName(q), selected)) {
                s.upscale_quality = q;
                s.hardware_preset = app::HardwarePreset::Custom;
                app::MarkUpscalerUserEdited();
                dirty = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    if (s.upscale_quality == app::UpscaleQuality::Custom) {
        int pct = int(s.render_percent);
        int max_pct = upscale::IsTemporalMode(s.upscaler) ? 100 : 200;
        if (ImGui::SliderInt("Custom Render Scale (%)", &pct, 33, max_pct, "%d%%")) {
            s.render_percent = uint32_t(std::clamp(pct, 33, max_pct));
            s.hardware_preset = app::HardwarePreset::Custom;
            app::MarkUpscalerUserEdited();
            dirty = true;
        }
        if (!upscale::IsTemporalMode(s.upscaler) && pct > 100) {
            ImGui::SameLine();
            DrawBadge("SSAA Supersampling", kBadgeCyan);
        }
    }

    // Live computed internal -> display resolution preview
    app::Mode out_m = app::Output();
    uint32_t disp_w = out_m.width ? out_m.width : 1920u;
    uint32_t disp_h = out_m.height ? out_m.height : 1080u;
    bool wide = (disp_w * 2u >= disp_h * 3u);
    float asp = wide ? (16.0f / 9.0f) : (4.0f / 3.0f);
    uint32_t vp_w = std::max(320u, uint32_t(std::lround(std::min<float>(float(disp_w), float(disp_h) * asp))));
    uint32_t vp_h = std::max(240u, uint32_t(std::lround(float(vp_w) / asp)));
    uint32_t rw = 0, rh = 0;
    upscale::ComputeRenderSize(vp_w, vp_h, 640u, 480u, s.upscaler, s.upscale_quality, s.render_percent,
                               s.aspect_correct_render, rw, rh);
    ImGui::TextDisabled("Internal Render: %ux%u  ->  Viewport: %ux%u (Display: %ux%u)", rw, rh, vp_w, vp_h, disp_w,
                        disp_h);

    if (s.upscaler == app::UpscalerMode::Dlss) {
        if (ImGui::BeginCombo("DLSS 4 Render Preset", upscale::DlssPresetName(s.dlss_preset))) {
            for (uint32_t i = 0; i < 4; ++i) {
                auto dp = app::DlssPreset(i);
                bool selected = (s.dlss_preset == dp);
                if (ImGui::Selectable(upscale::DlssPresetName(dp), selected)) {
                    s.dlss_preset = dp;
                    app::MarkUpscalerUserEdited();
                    dirty = true;
                }
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    int sharp = int(s.upscale_sharpness);
    if (ImGui::SliderInt("Upscaler Sharpness (%)", &sharp, 0, 100, "%d%%")) {
        s.upscale_sharpness = uint32_t(std::clamp(sharp, 0, 100));
        s.hardware_preset = app::HardwarePreset::Custom;
        app::MarkUpscalerUserEdited();
        dirty = true;
    }

    if (ImGui::Checkbox("Square-Pixel 16:9 Aspect-Correct Rendering (Eliminates CRT PAR Stretch)",
                        &s.aspect_correct_render)) {
        app::MarkUpscalerUserEdited();
        dirty = true;
    }

    SectionHeading("Textures & Filtering");
    static constexpr uint32_t kAnisoVals[5] = {0, 2, 4, 8, 16};
    static constexpr const char* kAnisoNames[5] = {"Game Default", "2x", "4x", "8x", "16x"};
    int aniso_idx = 0;
    for (int i = 0; i < 5; ++i) {
        if (s.aniso == kAnisoVals[i]) aniso_idx = i;
    }
    if (ImGui::Combo("Anisotropic Filtering", &aniso_idx, kAnisoNames, 5)) {
        s.aniso = kAnisoVals[aniso_idx];
        app::MarkUpscalerUserEdited();
        dirty = true;
    }
    if (ImGui::Checkbox("Enable Custom Replacement Textures (textures/replacement/)", &s.custom_textures)) {
        dirty = true;
    }
    if (ImGui::Checkbox("Dump Textures on Load (textures/dumps/)", &s.dump_textures)) {
        dirty = true;
    }
    if (s.dump_textures) {
        const char* fmts[] = {"PNG", "DDS"};
        int fmt_i = int(std::min(s.texture_dump_format, 1u));
        if (ImGui::Combo("Texture Dump Format", &fmt_i, fmts, 2)) {
            s.texture_dump_format = uint32_t(fmt_i);
            dirty = true;
        }
    }

    if (in_game) {
        gpu::UpscalerStatus st = gpu::GetUpscalerStatus();
        ImGui::Spacing();
        ImGui::TextDisabled("Live Active Backend: %s (%ux%u -> %ux%u) | %s",
                            st.active_label.empty() ? upscale::ModeShortName(s.upscaler) : st.active_label.c_str(),
                            st.render_w, st.render_h, st.vp_w, st.vp_h, st.status_detail.c_str());
    }
}

// No launcher-kit rows yet: the launcher wraps this panel in a card and search skips it.
const ui_kit::SettingMeta* GraphicsPanelSettings(int* count) {
    if (count) *count = 0;
    return nullptr;
}

}  // namespace ui_common
