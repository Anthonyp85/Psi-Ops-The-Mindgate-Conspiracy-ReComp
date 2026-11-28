// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Display" settings panel (display mode, monitor, resolution, frame-rate cap, present mode, UI aspect,
// GPU adapter) on launcher-kit cards and rows, used by the Pre-Game Launcher and the in-game F1 Overlay.

#include "common/ui_common.h"
#include "common/ui_aspect.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "gpu/backend.h"
#include "ui_kit/kit_draw.h"
#include "ui_kit/kit_fonts.h"
#include "ui_kit/kit_tokens.h"
#include "ui_kit/kit_widgets.h"

namespace ui_common {

namespace {

namespace uk = ui_kit;
namespace ua = psiops::ui_aspect;

// ---- Setting table (search index and row labels) -----------------------------------------------------------

enum DisplayRow {
    kRowMode,
    kRowMonitor,
    kRowResolution,
    kRowFpsCap,
    kRowPresent,
    kRowUiAspect,
    kRowUiLayout,
    kRowGpu,
    kRowCount
};

const uk::SettingMeta kRows[kRowCount] = {
    {"display.mode", "Display mode", "Exclusive fullscreen, a borderless fullscreen window, or a normal window.",
     "fullscreen exclusive borderless windowed window mode", false},
    {"display.monitor", "Monitor", "The display the game opens on.", "monitor display screen target primary", false},
    {"display.resolution", "Resolution", "Window or fullscreen size. Desktop native follows the monitor.",
     "resolution size width height native desktop", false},
    {"display.fps_cap", "Frame rate cap",
     "60 FPS is recommended; 30 FPS is the original Xbox rate. Physics steps at 60 Hz at most; high-refresh and VRR "
     "displays are paced by the present mode.",
     "fps frame rate cap limit 30 60 physics havok", false},
    {"display.present_mode", "Present mode",
     "Auto picks smart VSync or VRR. VSync locks to the refresh rate, VRR allows tearing, Mailbox is tear-free.",
     "present vsync vrr gsync freesync tearing mailbox latency", false},
    {"display.ui_aspect", "UI and crosshair aspect", "How 2D menus, the HUD and crosshairs fit a widescreen display.",
     "ui hud menu crosshair aspect 4:3 16:9 pillarbox stretch widescreen", false},
    {"display.ui_layout", "Active UI layout", "What the current output shows.", "ui hud layout aspect status", false},
    {"display.gpu", "Preferred GPU", "Auto picks the high-performance GPU. A change applies when the game next starts.",
     "gpu adapter graphics card video igpu dgpu vram", false},
};

// Drawn only in the in-game overlay; not in the launcher's search table.
const uk::SettingMeta kActiveGpuRow = {"display.active_gpu", "Active GPU", nullptr, "runtime gpu adapter", false};

// Short labels and one-line summaries of the UI aspect modes (the full descriptions stay in the list tooltips).
const char* UiAspectLabel(ua::Mode m) {
    switch (m) {
        case ua::Mode::AspectCorrect: return "Aspect-correct 4:3 UI (recommended)";
        case ua::Mode::MenusAndCrosshair: return "4:3 menus, 16:9 edge HUD";
        case ua::Mode::Stretched16x9: return "Stretched 16:9 (original Xbox)";
        default: break;
    }
    return ua::ModeLabel(m);
}

const char* UiAspectSummary(ua::Mode m) {
    switch (m) {
        case ua::Mode::AspectCorrect: return "Menus and scope pillarboxed to 4:3, unstretched HUD, round 1:1 crosshairs.";
        case ua::Mode::MenusAndCrosshair:
            return "Menus and scope pillarboxed to 4:3, round 1:1 crosshairs, gameplay HUD at the 16:9 edges.";
        case ua::Mode::Stretched16x9: return "Original Xbox widescreen: 4:3 menus, HUD and crosshairs stretched to 16:9.";
        default: break;
    }
    return "";
}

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

void Tooltip(const char* text) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(Dp(420));
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// Read-only value row: the value in secondary text, clipped with an ellipsis to the control column. Hovering it
// shows `tooltip` (or the full value when it was clipped).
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
        if (tip) Tooltip(tip);
    }
    uk::EndSettingRow();
}

// ---- Cards -------------------------------------------------------------------------------------------------

void DrawOutputCard(const std::vector<app::MonitorInfo>& monitors, app::Settings& s, bool& dirty,
                    bool& needs_display_apply) {
    if (!uk::BeginCard("##disp_output", "Output")) return;

    static constexpr const char* kModes[3] = {"Fullscreen", "Borderless", "Windowed"};
    int dm = std::clamp(int(s.display_mode), 0, 2);
    if (uk::SegmentedRow(kRows[kRowMode], &dm, kModes, 3)) {
        s.display_mode = app::DisplayMode(dm);
        dirty = true;
        needs_display_apply = true;
    }

    // Monitor
    std::string mon_label = "Auto (primary display)";
    for (const auto& m : monitors) {
        if (!s.monitor.empty() && m.device == s.monitor) {
            mon_label = m.label;
            break;
        }
    }
    uk::BeginSettingRow(kRows[kRowMonitor]);
    if (uk::BeginCombo("##monitor", mon_label.c_str())) {
        if (ImGui::Selectable("Auto (primary display)", s.monitor.empty())) {
            s.monitor.clear();
            dirty = true;
            needs_display_apply = true;
        }
        if (s.monitor.empty()) ImGui::SetItemDefaultFocus();
        for (const auto& m : monitors) {
            const bool sel = (s.monitor == m.device);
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
        uk::EndCombo();
    }
    uk::EndSettingRow();

    // Resolution
    const auto modes = app::EnumerateResolutions(s.monitor);
    char cur_res[64];
    if (s.width == 0 || s.height == 0) std::snprintf(cur_res, sizeof(cur_res), "Desktop native");
    else std::snprintf(cur_res, sizeof(cur_res), "%ux%u", s.width, s.height);
    uk::BeginSettingRow(kRows[kRowResolution]);
    if (uk::BeginCombo("##resolution", cur_res)) {
        const bool native = (s.width == 0 && s.height == 0);
        if (ImGui::Selectable("Desktop native", native)) {
            s.width = 0;
            s.height = 0;
            dirty = true;
            needs_display_apply = true;
        }
        if (native) ImGui::SetItemDefaultFocus();
        for (size_t mi = 0; mi < modes.size(); ++mi) {
            const auto& m = modes[mi];
            char lb[64];
            std::snprintf(lb, sizeof(lb), "%ux%u", m.width, m.height);
            const bool sel = (s.width == m.width && s.height == m.height);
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
        uk::EndCombo();
    }
    uk::EndSettingRow();
    uk::EndCard();
}

void DrawPacingCard(app::Settings& s, bool& dirty) {
    if (!uk::BeginCard("##disp_pacing", "Frame pacing")) return;

    // Psi-Ops's Havok physics step (0x003052CE) skips simulation whenever step_dt <= 1/120s, causing severe
    // character/camera sawtooth desync and temporal ghosting above 60 FPS on high-Hz displays: only 30 and 60 are
    // valid caps, and anything else is sanitised to 60 here.
    if (s.fps_cap == 0u || s.fps_cap == app::kFpsCapRefresh || s.fps_cap > 60u) {
        s.fps_cap = 60u;
        dirty = true;
    }
    static constexpr uint32_t kCaps[2] = {30, 60};
    static constexpr const char* kCapNames[2] = {"30 FPS", "60 FPS"};
    int cap_idx = (s.fps_cap <= 30u) ? 0 : 1;
    if (uk::SegmentedRow(kRows[kRowFpsCap], &cap_idx, kCapNames, 2)) {
        s.fps_cap = kCaps[cap_idx];
        app::MarkFpsCapUserEdited();
        dirty = true;
    }

    static constexpr const char* kPresentNames[4] = {"Auto", "VSync", "VRR", "Mailbox"};
    int pm = std::clamp(int(s.present_mode), 0, 3);
    if (uk::SegmentedRow(kRows[kRowPresent], &pm, kPresentNames, 4)) {
        s.present_mode = app::PresentMode(pm);
        s.vsync = (s.present_mode == app::PresentMode::Auto || s.present_mode == app::PresentMode::VSync);
        app::MarkPresentModeUserEdited();
        dirty = true;
    }
    uk::EndCard();
}

void DrawInterfaceCard(bool& dirty) {
    if (!uk::BeginCard("##disp_interface", "Interface")) return;

    // Widescreen 2D UI and crosshair aspect ([ui_aspect]).
    const app::Mode ui_out = app::Output();
    const uint32_t ui_w = ui_out.width ? ui_out.width : 1920u;
    const uint32_t ui_h = ui_out.height ? ui_out.height : 1080u;
    const bool ui_wide = (ui_w * 2u >= ui_h * 3u);
    const ua::Mode cur = ua::GetMode();
    uk::BeginSettingRow(kRows[kRowUiAspect]);
    if (uk::BeginCombo("##ui_aspect", UiAspectLabel(cur))) {
        for (uint8_t i = 0; i < static_cast<uint8_t>(ua::Mode::Count); ++i) {
            const auto m = static_cast<ua::Mode>(i);
            const bool sel = (cur == m);
            ImGui::PushID(int(i));
            if (ImGui::Selectable(UiAspectLabel(m), sel)) {
                ua::SetMode(m);
                dirty = true;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) Tooltip(ua::ModeDescription(m));
            if (sel) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        uk::EndCombo();
    }
    uk::EndSettingRow();

    const char* badge = "Stretched 16:9";
    uk::Severity sev = uk::Severity::Warning;
    char desc[192];
    if (!ui_wide) {
        badge = "4:3 display (native)";
        sev = uk::Severity::Neutral;
        std::snprintf(desc, sizeof(desc), "This %ux%u output is 4:3, so the UI is already 1:1. Saved for widescreen.",
                      ui_w, ui_h);
    } else {
        if (cur == ua::Mode::AspectCorrect) {
            badge = "4:3 UI + 1:1 crosshair";
            sev = uk::Severity::Success;
        } else if (cur == ua::Mode::MenusAndCrosshair) {
            badge = "4:3 menus + 16:9 HUD";
            sev = uk::Severity::Info;
        }
        std::snprintf(desc, sizeof(desc), "%s", UiAspectSummary(cur));
    }
    uk::SettingMeta row = kRows[kRowUiLayout];
    row.description = desc;
    uk::BeginSettingRow(row);
    uk::Badge(badge, sev);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) Tooltip(ui_wide ? ua::ModeDescription(cur) : desc);
    uk::EndSettingRow();
    uk::EndCard();
}

void DrawAdapterCard(const std::vector<app::GpuAdapterInfo>& gpus, bool in_game, app::Settings& s, bool& dirty) {
    if (!uk::BeginCard("##disp_gpu", "Graphics adapter")) return;

    std::string gpu_label = "Auto (high-performance GPU)";
    for (const auto& g : gpus) {
        if (!s.gpu_adapter.empty() && g.key == s.gpu_adapter) {
            gpu_label = g.name;
            break;
        }
    }
    uk::BeginSettingRow(kRows[kRowGpu]);
    if (uk::BeginCombo("##gpu", gpu_label.c_str())) {
        if (ImGui::Selectable("Auto (high-performance GPU)", s.gpu_adapter.empty())) {
            s.gpu_adapter.clear();
            app::MarkGpuAdapterUserEdited();
            dirty = true;
        }
        if (s.gpu_adapter.empty()) ImGui::SetItemDefaultFocus();
        for (const auto& g : gpus) {
            char lb[256];
            std::snprintf(lb, sizeof(lb), "%s (%llu MB VRAM%s)", g.name.c_str(),
                          (unsigned long long)(g.dedicated_vram >> 20), g.likely_uma ? ", UMA / iGPU" : "");
            const bool sel = (s.gpu_adapter == g.key);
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
        uk::EndCombo();
    }
    uk::EndSettingRow();

    if (in_game) {
        const gpu::GpuCaps caps = gpu::GetGpuCaps();
        if (!caps.adapter_name.empty()) {
            char desc[160];
            std::snprintf(desc, sizeof(desc), "%04X:%04X, %llu MB VRAM. Changing the adapter applies on restart.",
                          caps.vendor_id, caps.device_id, (unsigned long long)(caps.dedicated_vram >> 20));
            uk::SettingMeta row = kActiveGpuRow;
            row.description = desc;
            if (uk::T().density == uk::Density::Compact) {
                // Compact rows hide the description: keep the VRAM next to the name (the IDs stay in the tooltip).
                char value[224];
                std::snprintf(value, sizeof(value), "%s, %llu MB VRAM", caps.adapter_name.c_str(),
                              (unsigned long long)(caps.dedicated_vram >> 20));
                ValueRow(row, value, desc);
            } else {
                ValueRow(row, caps.adapter_name.c_str(), desc);
            }
        }
    }
    uk::EndCard();
}

}  // namespace

void DrawDisplayGpuPanel(const std::vector<app::GpuAdapterInfo>& gpus,
                         const std::vector<app::MonitorInfo>& monitors, bool in_game, bool& dirty,
                         bool& needs_display_apply) {
    app::Settings& s = app::Get();
    DrawOutputCard(monitors, s, dirty, needs_display_apply);
    DrawPacingCard(s, dirty);
    DrawInterfaceCard(dirty);
    DrawAdapterCard(gpus, in_game, s, dirty);
}

const ui_kit::SettingMeta* DisplayPanelSettings(int* count) {
    if (count) *count = kRowCount;
    return kRows;
}

}  // namespace ui_common
