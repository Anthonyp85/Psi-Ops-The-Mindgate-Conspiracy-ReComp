// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Display & GPU" settings panel (display mode, monitor, resolution, FPS cap, present mode,
// UI aspect, GPU adapter), used by the Pre-Game Launcher and the in-game F1 Overlay.

#include "common/ui_common.h"
#include "common/ui_common_internal.h"
#include "common/ui_aspect.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "gpu/backend.h"

namespace ui_common {

using detail::kBadgeAmber;
using detail::kBadgeCyan;
using detail::kBadgeGray;
using detail::kBadgeGreen;
using detail::SectionHeading;

void DrawDisplayGpuPanel(const std::vector<app::GpuAdapterInfo>& gpus,
                         const std::vector<app::MonitorInfo>& monitors, bool in_game, bool& dirty,
                         bool& needs_display_apply) {
    app::Settings& s = app::Get();

    SectionHeading("Display Output & Frame Pacing");

    const char* dmodes[] = {"Exclusive Fullscreen", "Borderless Fullscreen", "Windowed"};
    int dm = std::clamp(int(s.display_mode), 0, 2);
    if (ImGui::Combo("Display Mode", &dm, dmodes, 3)) {
        s.display_mode = app::DisplayMode(dm);
        dirty = true;
        needs_display_apply = true;
    }

    // Monitor selector
    std::string mon_label = "Auto (Primary Display)";
    for (const auto& m : monitors) {
        if (!s.monitor.empty() && m.device == s.monitor) {
            mon_label = m.label;
            break;
        }
    }
    if (ImGui::BeginCombo("Target Display", mon_label.c_str())) {
        if (ImGui::Selectable("Auto (Primary Display)", s.monitor.empty())) {
            s.monitor.clear();
            dirty = true;
            needs_display_apply = true;
        }
        for (const auto& m : monitors) {
            bool sel = (s.monitor == m.device);
            // Identical monitor models share a label; scope the ID by the unique device name.
            ImGui::PushID(m.device.c_str());
            if (ImGui::Selectable(m.label.c_str(), sel)) {
                s.monitor = m.device;
                dirty = true;
                needs_display_apply = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    // Resolution selector
    auto modes = app::EnumerateResolutions(s.monitor);
    char cur_res[64];
    if (s.width == 0 || s.height == 0) std::snprintf(cur_res, sizeof(cur_res), "Desktop Native");
    else std::snprintf(cur_res, sizeof(cur_res), "%ux%u", s.width, s.height);
    if (ImGui::BeginCombo("Window / Fullscreen Resolution", cur_res)) {
        if (ImGui::Selectable("Desktop Native", s.width == 0 && s.height == 0)) {
            s.width = 0;
            s.height = 0;
            dirty = true;
            needs_display_apply = true;
        }
        for (size_t mi = 0; mi < modes.size(); ++mi) {
            const auto& m = modes[mi];
            char lb[64];
            std::snprintf(lb, sizeof(lb), "%ux%u", m.width, m.height);
            bool sel = (s.width == m.width && s.height == m.height);
            // The mode list can repeat a WxH (one entry per refresh rate); scope IDs by index.
            ImGui::PushID(int(mi));
            if (ImGui::Selectable(lb, sel)) {
                s.width = m.width;
                s.height = m.height;
                dirty = true;
                needs_display_apply = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    // FPS Cap selector — Psi-Ops's Havok physics step (0x003052CE) skips simulation whenever step_dt <= 1/120s,
    // causing severe character/camera sawtooth desync and temporal ghosting above 60 FPS on high-Hz displays.
    if (s.fps_cap == 0u || s.fps_cap == app::kFpsCapRefresh || s.fps_cap > 60u) {
        s.fps_cap = 60u;
        dirty = true;
    }
    static constexpr uint32_t kCaps[2] = {30, 60};
    static constexpr const char* kCapNames[2] = {"30 FPS (Xbox Original)", "60 FPS (Recommended - Native Physics Lockstep)"};
    int cap_idx = (s.fps_cap <= 30u) ? 0 : 1;
    if (ImGui::Combo("Frame Rate Cap", &cap_idx, kCapNames, 2)) {
        s.fps_cap = kCaps[cap_idx];
        app::MarkFpsCapUserEdited();
        dirty = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(420.0f);
        ImGui::TextUnformatted(
            "Psi-Ops's Havok physics engine steps at a 60 Hz ceiling (skipping physics steps above 60 FPS). "
            "On 120/144/165/240 Hz and VRR displays, 60 FPS is paced tear-free via Present / VSync Mode.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    // Present Mode selector
    const char* pmodes[] = {"Auto (Smart VSync / VRR)", "VSync (Locked)", "VRR / Allow Tearing", "Tear-Free Mailbox"};
    int pm = std::clamp(int(s.present_mode), 0, 3);
    if (ImGui::Combo("Present / VSync Mode", &pm, pmodes, 4)) {
        s.present_mode = app::PresentMode(pm);
        s.vsync = (s.present_mode == app::PresentMode::Auto || s.present_mode == app::PresentMode::VSync);
        app::MarkPresentModeUserEdited();
        dirty = true;
    }

    // Widescreen 2D UI & Crosshair Aspect Ratio selector ([ui_aspect])
    const app::Mode ui_out = app::Output();
    const uint32_t ui_w = ui_out.width ? ui_out.width : 1920u;
    const uint32_t ui_h = ui_out.height ? ui_out.height : 1080u;
    const bool ui_wide = (ui_w * 2u >= ui_h * 3u);
    const psiops::ui_aspect::Mode cur_ui_aspect = psiops::ui_aspect::GetMode();
    if (ImGui::BeginCombo("UI & Crosshair Aspect", psiops::ui_aspect::ModeLabel(cur_ui_aspect))) {
        for (uint8_t i = 0; i < static_cast<uint8_t>(psiops::ui_aspect::Mode::Count); ++i) {
            const auto m = static_cast<psiops::ui_aspect::Mode>(i);
            const bool sel = (cur_ui_aspect == m);
            if (ImGui::Selectable(psiops::ui_aspect::ModeLabel(m), sel)) {
                psiops::ui_aspect::SetMode(m);
                dirty = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(420.0f);
                ImGui::TextUnformatted(psiops::ui_aspect::ModeDescription(m));
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (!ui_wide) {
        DrawBadge("4:3 Display (Native)", kBadgeGray);
    } else if (cur_ui_aspect == psiops::ui_aspect::Mode::AspectCorrect) {
        DrawBadge("4:3 UI + 1:1 Crosshair", kBadgeGreen);
    } else if (cur_ui_aspect == psiops::ui_aspect::Mode::MenusAndCrosshair) {
        DrawBadge("4:3 Menus + 16:9 HUD", kBadgeCyan);
    } else {
        DrawBadge("Stretched 16:9", kBadgeAmber);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    if (ui_wide) {
        ImGui::TextWrapped("%s", psiops::ui_aspect::ModeDescription(cur_ui_aspect));
    } else {
        ImGui::TextWrapped(
            "Current output (%ux%u) is 4:3, where 2D menus, HUD widgets, and crosshairs already render at native 1:1 "
            "proportions. Your selection is saved for widescreen displays.",
            ui_w, ui_h);
    }
    ImGui::PopStyleColor();

    SectionHeading("Graphics Adapter (GPU)");
    std::string gpu_label = "Auto (High-Performance GPU)";
    for (const auto& g : gpus) {
        if (!s.gpu_adapter.empty() && g.key == s.gpu_adapter) {
            gpu_label = g.name;
            break;
        }
    }
    if (ImGui::BeginCombo("Preferred GPU Adapter", gpu_label.c_str())) {
        if (ImGui::Selectable("Auto (High-Performance GPU)", s.gpu_adapter.empty())) {
            s.gpu_adapter.clear();
            app::MarkGpuAdapterUserEdited();
            dirty = true;
        }
        for (const auto& g : gpus) {
            char lb[256];
            std::snprintf(lb, sizeof(lb), "%s (%llu MB VRAM%s)", g.name.c_str(),
                          (unsigned long long)(g.dedicated_vram >> 20), g.likely_uma ? ", UMA/iGPU" : "");
            bool sel = (s.gpu_adapter == g.key);
            // Two identical GPUs produce the same label; scope the ID by the unique adapter key.
            ImGui::PushID(g.key.c_str());
            if (ImGui::Selectable(lb, sel)) {
                s.gpu_adapter = g.key;
                app::MarkGpuAdapterUserEdited();
                dirty = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (in_game) {
        gpu::GpuCaps caps = gpu::GetGpuCaps();
        if (!caps.adapter_name.empty()) {
            ImGui::TextDisabled("Active Runtime GPU: %s (%04X:%04X, %llu MB VRAM) - changing adapter applies on restart.",
                                caps.adapter_name.c_str(), caps.vendor_id, caps.device_id,
                                (unsigned long long)(caps.dedicated_vram >> 20));
        }
    }
}

// No launcher-kit rows yet: the launcher wraps this panel in a card and search skips it.
const ui_kit::SettingMeta* DisplayPanelSettings(int* count) {
    if (count) *count = 0;
    return nullptr;
}

}  // namespace ui_common
