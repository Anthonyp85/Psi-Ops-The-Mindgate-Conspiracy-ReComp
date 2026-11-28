// SPDX-License-Identifier: GPL-2.0-or-later
// Pre-game launcher pages on the launcher kit: brand, page table, the Play page (summary, game disc,
// hardware preset, launcher options), the shared settings panels hosted in the content column, the shader
// cache card, and the update checker's title chip, banner and status messages.

#include "common/launcher_pages.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

#include <imgui.h>

#include "common/mkb_input.h"
#include "common/ui_common.h"
#include "common/version.h"
#include "gpu/backend.h"

namespace launcher_pages {

namespace uk = ui_kit;
namespace fs = std::filesystem;

void LauncherState::RefreshDiscStatus() {
    has_valid_game = false;
    has_disc_info = false;
    disc_info = app::DiscValidation{};
    const std::string& iso = app::Get().iso_path;
    if (!iso.empty()) {
        fs::path p = app::Utf8ToPath(iso);
        if (p.is_relative()) p = (app::ExeDir() / p).lexically_normal();
        app::ValidateDiscImage(p, disc_info);
        has_disc_info = true;
        if (disc_info.valid) {
            has_valid_game = true;
            return;
        }
    }
    has_valid_game = app::HasValidConfiguredGame();
}

namespace {

// ---- Small helpers ------------------------------------------------------------------------------------------

float Dp(float v) { return uk::T().dp(v); }

std::string Printf(const char* fmt, ...) IM_FMTARGS(1);
std::string Printf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}

bool HasMockUpdateEnv() {
#ifdef _WIN32
    const wchar_t* v = _wgetenv(L"PSIOPS_UPDATE_MOCK_JSON");
    return v && *v;
#else
    const char* v = std::getenv("PSIOPS_UPDATE_MOCK_JSON");
    return v && *v;
#endif
}

std::string SanitizedStatus(const std::string& message, const char* fallback) {
    return message.empty() ? std::string(fallback) : ui_common::SanitizeUiText(message, true, 140);
}

// Release tag shown on the banner and stored when it is dismissed (same rule as the shared update card).
std::string UpdateTag(const psiops::UpdateStatusSnapshot& snap) {
    if (!snap.latest_tag.empty()) return snap.latest_tag;
    if (!snap.latest_version.empty()) return "v" + snap.latest_version;
    return "New release";
}

std::string LowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return s;
}

// Upscaler plugin readiness: the Windows-only temporal upscalers come from plugins/, the spatial ones are built in.
struct PluginRow {
    const char* name;
    bool ready;
};

// ---- Searchable rows drawn by this file ---------------------------------------------------------------------

const uk::SettingMeta kPlayRows[] = {
    {"play.disc", "Disc image", nullptr, "iso xiso disc game media browse file", false},
    {"play.preset", "Quick preset", "Sets resolution, upscaler and quality in one step.",
     "hardware preset steam deck handheld igpu 1080p 1440p 4k", false},
    {"play.skip", "Skip this launcher next time", "Hold Shift or pass --launcher to open it again.",
     "autostart skip launcher", false},
    {"play.plugins", "Upscaler plugins", nullptr, "dlss fsr xess plugin temporal spatial", false},
};
const uk::SettingMeta kGraphicsRows[] = {
    {"graphics.shader_cache", "Shader cache", "Compiled at boot so gameplay never waits for a shader.",
     "shader pso pipeline aot precompile", false},
};
const uk::SettingMeta kToolsRows[] = {
    {"tools.shader_cache", "Shader cache", "Clear it and rebuild everything on the next launch.",
     "shader pso pipeline aot precompile rebuild clear", false},
};

template <size_t N>
constexpr int Count(const uk::SettingMeta (&)[N]) {
    return int(N);
}

// ---- Hosting the shared Dear ImGui panels ---------------------------------------------------------------------

// A glass card around native Dear ImGui content. The panels keep their own headings and widgets; the card gives
// them padding on both sides inside the content column and a readable surface over the backdrop. The child
// window takes the height its content measured last frame (the content column scrolls) and shares the page's
// navigation scope. It is not an auto-resizing child: Dear ImGui hides those for one frame whenever they
// reappear, which would flash an empty page on every page switch.
std::vector<ImGuiID> g_panel_keys;  // open panel hosts (their height keys in the parent's storage)

void BeginPanelHost(const char* id) {
    const uk::Theme& t = uk::T();
    // The pane is drawn in the child's draw list over the child's whole rect, so clip it to what the content
    // column shows (never over the title or status bars when the page scrolls).
    ImDrawList* parent_dl = ImGui::GetWindowDrawList();
    const ImVec2 clip_min = parent_dl->GetClipRectMin(), clip_max = parent_dl->GetClipRectMax();
    const ImGuiID key = ImGui::GetID(id);
    float h = ImGui::GetStateStorage()->GetFloat(key, 0.0f);
    if (h <= 0.0f) h = std::max(Dp(120), ImGui::GetContentRegionAvail().y);  // first visit: corrected next frame
    g_panel_keys.push_back(key);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Dp(16), Dp(10)));
    ImGui::BeginChild(id, ImVec2(0.0f, std::round(h)), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetWindowPos();
    const ImVec2 b(a.x + ImGui::GetWindowSize().x, a.y + ImGui::GetWindowSize().y);
    dl->PushClipRect(ImVec2(std::max(a.x, clip_min.x), std::max(a.y, clip_min.y)),
                     ImVec2(std::min(b.x, clip_max.x), std::min(b.y, clip_max.y)), false);
    uk::draw::GlassPane(dl, a, b, Dp(t.radius_lg));
    dl->PopClipRect();
    // Give the panels' combos and sliders a share of the column so their values are not cut off.
    ImGui::PushItemWidth(std::round(ImGui::GetContentRegionAvail().x * 0.45f));
}

void EndPanelHost() {
    ImGui::PopItemWidth();
    // Content height (local coordinates; the child never scrolls) plus the bottom padding, for next frame.
    const float content_h = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + Dp(10);
    ImGui::EndChild();
    if (!g_panel_keys.empty()) {
        ImGui::GetStateStorage()->SetFloat(g_panel_keys.back(), std::max(1.0f, content_h));
        g_panel_keys.pop_back();
    }
    uk::Spacer(2);
}

// ---- Shader cache card (Graphics and Tools) -----------------------------------------------------------------

void DrawShaderCacheCard(LauncherState& st, const uk::SettingMeta& meta, bool with_rebuild) {
    if (!uk::BeginCard("##shader_cache", "Shader cache")) return;
    const gpu::CacheStats cs = gpu::GetCacheStats();
    uk::SettingMeta row = meta;
    row.label = "Shaders and pipelines";
    const std::string desc =
        Printf("%u compiled shaders, %u cached pipelines, %.2f MB on disk. NV2A shaders, pipelines and the active "
               "temporal upscaler compile at boot, before gameplay starts.",
               unsigned(cs.shaders), unsigned(cs.psos), double(cs.disk_bytes) / (1024.0 * 1024.0));
    row.description = desc.c_str();
    uk::BeginSettingRow(row);
    const float y0 = ImGui::GetCursorPosY();
    const float ch = Dp(uk::T().control_height);
    ImGui::SetCursorPosY(y0 + std::max(0.0f, (ch - Dp(20)) * 0.5f));
    if (cs.rebuild_pending) {
        uk::Badge("Rebuild on next launch", uk::Severity::Warning);
    } else if (cs.aot_ready && cs.shaders > 0) {
        uk::Badge("Ready", uk::Severity::Success);
    } else {
        uk::Badge("Compiles on boot", uk::Severity::Info);
    }
    if (with_rebuild) {
        ImGui::SameLine(0.0f, Dp(10));
        ImGui::SetCursorPosY(y0);
        if (uk::Button("Rebuild", uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::Refresh)) {
            gpu::ScheduleCacheRebuildOnNextLaunch();
            st.tools_status = "Shader & PSO cache cleared. Full AOT pre-compilation will run on next launch.";
        }
    }
    uk::EndSettingRow();
    uk::EndCard();
}

// ---- Play page --------------------------------------------------------------------------------------------------

constexpr app::HardwarePreset kPresets[5] = {app::HardwarePreset::SteamDeck, app::HardwarePreset::HandheldIgpu,
                                             app::HardwarePreset::Mainstream1080p, app::HardwarePreset::High1440p,
                                             app::HardwarePreset::Ultra4k};
const char* const kPresetLabels[5] = {"Steam Deck", "Handheld / iGPU", "1080p", "1440p", "4K"};

const char* DisplayModeName(app::DisplayMode m) {
    switch (m) {
        case app::DisplayMode::Fullscreen: return "Fullscreen";
        case app::DisplayMode::Borderless: return "Borderless";
        case app::DisplayMode::Windowed: return "Windowed";
    }
    return "";
}

void DrawSummaryCard(LauncherState& st, const uk::PageContext& ctx) {
    if (!uk::BeginCard("##summary")) return;
    const uk::Theme& t = uk::T();
    const app::Settings& s = app::Get();

    struct Stat {
        const char* key;
        std::string value;
        std::string sub;
    };
    Stat stats[5];
    stats[0].key = "Disc";
    if (st.has_disc_info && st.disc_info.valid) {
        stats[0].value = "Verified retail";
        stats[0].sub = Printf("XDK %u", unsigned(st.disc_info.xdk_build));
    } else if (st.has_valid_game) {
        stats[0].value = "Found";
        stats[0].sub = "Auto-discovered";
    } else if (st.has_disc_info) {
        stats[0].value = "Invalid";
        stats[0].sub = st.disc_info.code;
    } else {
        stats[0].value = "Required";
        stats[0].sub = "Choose it below";
    }
    stats[1].key = "Upscaler";
    stats[1].value = upscale::ModeName(s.upscaler);
    stats[1].sub = upscale::QualityName(s.upscale_quality);
    stats[2].key = "Output";
    if (s.width > 0 && s.height > 0) {
        stats[2].value = Printf("%u x %u", unsigned(s.width), unsigned(s.height));
    } else {
        const app::Mode d = app::Desktop();
        stats[2].value = (d.width > 0 && d.height > 0) ? Printf("%u x %u", unsigned(d.width), unsigned(d.height))
                                                        : std::string("Desktop");
    }
    stats[2].sub = DisplayModeName(s.display_mode);
    stats[3].key = "Frame rate";
    stats[3].value = s.fps_cap == 0 ? std::string("Unlimited")
                     : s.fps_cap == app::kFpsCapRefresh ? std::string("Monitor Hz")
                                                        : Printf("%u FPS", unsigned(s.fps_cap));
    stats[3].sub = "Cap";
    stats[4].key = "Present";
    stats[4].value = app::PresentModeName(s.present_mode);
    if (!stats[4].value.empty() && stats[4].value[0] >= 'a' && stats[4].value[0] <= 'z') {
        stats[4].value[0] = char(stats[4].value[0] - 'a' + 'A');
    }
    stats[4].sub = s.vsync ? "VSync on" : "VSync off";

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* fc = uk::FontCaption();
    ImFont* fs = uk::FontStrong();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = std::max(1.0f, std::min(ImGui::GetContentRegionAvail().x, ctx.content_width_px - 2.0f * Dp(16)));
    const float col = w / 5.0f;
    const float block = fc->FontSize + Dp(4) + fs->FontSize + Dp(3) + fc->FontSize;
    for (int i = 0; i < 5; ++i) {
        const float x = std::round(o.x + col * float(i));
        const float max_w = col - Dp(12);
        float y = o.y;
        uk::draw::TextEllipsis(dl, fc, fc->FontSize, ImVec2(x, y), t.text_tertiary, stats[i].key, max_w);
        y += fc->FontSize + Dp(4);
        uk::draw::TextEllipsis(dl, fs, fs->FontSize, ImVec2(x, y), t.text_primary, stats[i].value.c_str(), max_w);
        y += fs->FontSize + Dp(3);
        uk::draw::TextEllipsis(dl, fc, fc->FontSize, ImVec2(x, y), t.text_secondary, stats[i].sub.c_str(), max_w);
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(w, block));
    uk::Spacer(4);

    if (uk::Button("Play Psi-Ops", uk::ButtonKind::Cta, ImVec2(0, 0), uk::Icon::Play)) st.request_play = true;
    const ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
    const char* line1 = st.settings_modified  ? "Unsaved changes are saved when you press Play."
                        : st.has_valid_game   ? "Press Start on a controller to play from any page."
                                              : "Choose your game disc image below first.";
    const char* line2 = "In game: F1 opens settings, F2 quick cheats.";
    ImFont* fb = uk::FontBody();
    const float text_h = fb->FontSize + Dp(3) + fc->FontSize;
    ImGui::SetCursorScreenPos(ImVec2(bmax.x + Dp(16), std::round(bmin.y + (bmax.y - bmin.y - text_h) * 0.5f)));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, Dp(3)));
    uk::TextSecondary(line1);
    uk::TextCaption(line2);
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    // Continue below the button, whatever the height of the helper block.
    ImGui::SetCursorScreenPos(ImVec2(bmin.x, bmax.y));
    ImGui::Dummy(ImVec2(1.0f, 0.0f));
    uk::EndCard();
}

void DrawDiscCard(LauncherState& st) {
    if (!uk::BeginCard("##disc", "Game disc")) return;
    app::Settings& s = app::Get();
    std::string desc;
    const char* badge = "Required";
    uk::Severity sev = uk::Severity::Warning;
    if (st.has_disc_info && st.disc_info.valid) {
        badge = "Verified";
        sev = uk::Severity::Success;
        desc = Printf("%s, retail disc. Title ID 0x%08X, XDK %u. Mounted read-only.",
                      st.disc_info.title_name.c_str(), unsigned(st.disc_info.title_id),
                      unsigned(st.disc_info.xdk_build));
        desc += "\n" + s.iso_path;
    } else if (st.has_valid_game) {
        badge = "Found";
        sev = uk::Severity::Success;
        desc = "Verified Psi-Ops retail USA Xbox disc image detected automatically. No copyrighted files are "
               "bundled; your own disc image is mounted read-only.";
    } else if (st.has_disc_info) {
        badge = st.disc_info.code.empty() ? "Invalid" : st.disc_info.code.c_str();
        sev = uk::Severity::Error;
        desc = st.disc_info.error.empty() ? std::string("This file is not a usable Psi-Ops disc image.")
                                          : st.disc_info.error;
        if (!s.iso_path.empty()) desc += "\n" + s.iso_path;
    } else {
        desc = "Select your own Psi-Ops: The Mindgate Conspiracy (USA) Xbox disc image (.xiso.iso or .iso).";
    }
    uk::SettingMeta row = kPlayRows[0];
    row.description = desc.c_str();
    uk::BeginSettingRow(row);
    const float y0 = ImGui::GetCursorPosY();
    const float ch = Dp(uk::T().control_height);
    ImGui::SetCursorPosY(y0 + std::max(0.0f, (ch - Dp(20)) * 0.5f));
    uk::Badge(badge, sev);
    ImGui::SameLine(0.0f, Dp(12));
    ImGui::SetCursorPosY(y0);
    if (uk::Button("Browse", uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::FolderOpen)) st.browser.Open();
    ImGui::SameLine(0.0f, Dp(8));
    ImGui::SetCursorPosY(y0);  // SameLine keeps the line's first item (the badge) top
    if (uk::Button("System dialog")) {
        fs::path picked;
        if (app::BrowseDiscImage(st.native_window, picked)) {
            app::DiscValidation v;
            if (app::ValidateDiscImage(picked, v)) {
                s.iso_path = app::PathToUtf8(picked);
                st.settings_modified = true;
                st.RefreshDiscStatus();
                st.status_banner = "Verified retail disc image configured: " + app::PathToUtf8(picked.filename());
            } else {
                st.disc_info = v;
                st.has_disc_info = true;
                st.status_banner = "Invalid disc image: " + v.error;
            }
        }
    }
    uk::EndSettingRow();
    uk::EndCard();
}

void DrawPresetCard(LauncherState& st) {
    if (!uk::BeginCard("##preset", "Hardware preset")) return;
    app::Settings& s = app::Get();
    int current = -1;
    for (int i = 0; i < 5; ++i) {
        if (s.hardware_preset == kPresets[i]) current = i;
    }
    uk::SettingMeta row = kPlayRows[1];
    if (current < 0) row.description = "Sets resolution, upscaler and quality in one step. Current settings are custom.";
    if (uk::SegmentedRow(row, &current, kPresetLabels, 5) && current >= 0 && current < 5) {
        upscale::ApplyHardwarePreset(s, kPresets[current], st.probe);
        app::MarkHardwarePresetUserEdited();
        st.settings_modified = true;
    }
    uk::EndCard();
}

void DrawLauncherCard(LauncherState& st) {
    if (!uk::BeginCard("##launcher", "Launcher")) return;
    app::Settings& s = app::Get();
    if (uk::ToggleRow(kPlayRows[2], &s.skip_launcher)) st.settings_modified = true;

    const PluginRow temporal[3] = {{"DLSS 4", st.probe.dlss_ready}, {"FSR 3.1", st.probe.fsr3_ready},
                                   {"XeSS 2", st.probe.xess_ready}};
    std::string missing;
    for (const PluginRow& p : temporal) {
        if (p.ready) continue;
        if (!missing.empty()) missing += ", ";
        missing += p.name;
    }
#ifdef _WIN32
    std::string desc = missing.empty() ? std::string("All temporal upscaler plugins found in the plugins folder.")
                                       : "Not found in the plugins folder: " + missing + ".";
    desc += " Six spatial upscalers are built in.";
#else
    std::string desc = "Temporal upscalers (DLSS, FSR 3.1, XeSS) are Windows only. Six spatial upscalers are built in.";
#endif
    uk::SettingMeta row = kPlayRows[3];
    row.description = desc.c_str();
    uk::BeginSettingRow(row);
    for (int i = 0; i < 3; ++i) {
        uk::Badge(temporal[i].name, temporal[i].ready ? uk::Severity::Success : uk::Severity::Neutral);
        ImGui::SameLine(0.0f, Dp(6));
    }
    uk::Badge("6 spatial", uk::Severity::Success);
    uk::EndSettingRow();
    uk::EndCard();
}

void DrawPlayPage(LauncherState& st, uk::PageContext& ctx) {
    DrawSummaryCard(st, ctx);
    DrawDiscCard(st);
    DrawPresetCard(st);
    DrawLauncherCard(st);
}

// ---- Settings pages hosting the shared panels -------------------------------------------------------------------

// A panel that already draws launcher-kit cards and rows (it returns a setting table) is drawn straight into
// the content column; one that still draws plain Dear ImGui widgets gets the glass card host.
bool PanelUsesKit(const uk::SettingMeta* (*table)(int*)) {
    int n = 0;
    table(&n);
    return n > 0;
}

template <typename DrawFn>
void HostPanel(const char* id, const uk::SettingMeta* (*table)(int*), DrawFn&& draw) {
    if (PanelUsesKit(table)) {
        draw();
        return;
    }
    BeginPanelHost(id);
    draw();
    EndPanelHost();
}

void DrawGraphicsPage(LauncherState& st) {
    HostPanel("##graphics_panel", ui_common::GraphicsPanelSettings, [&st] {
        bool apply_unused = false;  // display changes apply when the game window opens
        ui_common::DrawUpscalingGraphicsPanel(st.probe, false, st.settings_modified, apply_unused);
    });
    DrawShaderCacheCard(st, kGraphicsRows[0], false);
}

void DrawDisplayPage(LauncherState& st) {
    HostPanel("##display_panel", ui_common::DisplayPanelSettings, [&st] {
        bool apply_unused = false;
        ui_common::DrawDisplayGpuPanel(st.gpus, st.monitors, false, st.settings_modified, apply_unused);
    });
}

void DrawAudioPage(LauncherState& st) {
    HostPanel("##audio_panel", ui_common::AudioPanelSettings,
              [&st] { ui_common::DrawAudioPanel(st.settings_modified); });
}

void DrawControlsPage(LauncherState& st) {
    if (!PanelUsesKit(mkb::ControlsPanelSettings)) uk::SectionHeader("Mouse and keyboard");
    HostPanel("##mkb_panel", mkb::ControlsPanelSettings,
              [&st] { mkb::DrawControlsSettingsPanel(false, &st.settings_modified); });
    HostPanel("##options_panel", ui_common::InGameControlsPanelSettings,
              [&st] { ui_common::DrawInGameControlsOptionsPanel(st.settings_modified); });
}

void ApplyStagedUpdate(LauncherState& st, std::string& status_out) {
    if (st.settings_modified || st.has_valid_game) SaveSettings(st);
    if (psiops::ApplyStagedUpdateAndRelaunch()) {
        st.request_play = false;
        st.request_exit = true;
    } else {
        status_out = SanitizedStatus(psiops::GetUpdateSnapshot().status_message, "Failed to launch staged update helper.");
    }
}

void DrawToolsPage(LauncherState& st) {
    HostPanel("##updates_panel", ui_common::ToolsPanelSettings, [&st] {
        ui_common::DrawUpdatesDiagnosticsSection(st.upd_snap, true, st.ui_scale, st.settings_modified,
                                                 st.upd_manual_pending, st.tools_status,
                                                 [&st] { ApplyStagedUpdate(st, st.tools_status); });
        ui_common::DrawToolsDiagnosticsPanel(st.probe, false, st.tools_status);
    });
    DrawShaderCacheCard(st, kToolsRows[0], true);
    if (!PanelUsesKit(ui_common::CheatsPanelSettings)) uk::SectionHeader("Cheats and trainer (F2)");
    HostPanel("##cheats_panel", ui_common::CheatsPanelSettings,
              [&st] { ui_common::DrawCheatsPanel(st.ui_scale, st.settings_modified, &st.tools_status); });
}

// ---- Update checker glue ----------------------------------------------------------------------------------------

void ManualUpdateCheck(LauncherState& st) {
    if (!ui_common::GetUpdatePrefs().dismissed_update_tag.empty()) {
        ui_common::GetUpdatePrefs().dismissed_update_tag.clear();
        if (!HasMockUpdateEnv()) st.settings_modified = true;
    }
    st.upd_manual_pending = true;
    st.status_banner = "Checking GitHub Releases for updates...";
    psiops::StartUpdateCheck(true);
}

void CollectTitleChips(LauncherState& st, std::vector<uk::TitleChip>& out) {
    const psiops::UpdateStatusSnapshot& snap = st.upd_snap;
    const bool checking = snap.state == psiops::UpdateState::Checking;
    const bool downloading = snap.state == psiops::UpdateState::Downloading;
    const bool ready = snap.state == psiops::UpdateState::ReadyToRestart;
    const bool has_banner = ui_common::ShouldShowUpdateBanner(snap, ui_common::GetUpdatePrefs().dismissed_update_tag);
    uk::TitleChip c;
    c.icon = uk::Icon::Refresh;
    c.label = "Check for updates";
    if (checking) {
        c.label = "Checking...";
        c.busy = true;
        c.enabled = false;
    } else if (downloading) {
        c.label = "Updating...";
        c.busy = true;
        c.enabled = false;
    } else if (ready) {
        c.label = "Update staged";
        c.icon = uk::Icon::Success;
        c.severity = uk::Severity::Success;
    } else if (has_banner) {
        c.label = "Update available";
        c.icon = uk::Icon::Download;
        c.severity = uk::Severity::Warning;
    }
    c.on_click = [&st] { ManualUpdateCheck(st); };
    out.push_back(std::move(c));
}

enum class BannerAct { UpdateNow, ApplyRestart, ReleasePage };

void CollectBanners(LauncherState& st, std::vector<uk::BannerSpec>& out) {
    const psiops::UpdateStatusSnapshot& snap = st.upd_snap;
    if (!ui_common::ShouldShowUpdateBanner(snap, ui_common::GetUpdatePrefs().dismissed_update_tag)) return;
    const std::string tag = UpdateTag(snap);
    const bool ready = snap.state == psiops::UpdateState::ReadyToRestart;
    const bool downloading = snap.state == psiops::UpdateState::Downloading;

    uk::BannerSpec b;
    b.id = "update";
    b.severity = ready ? uk::Severity::Success : uk::Severity::Info;
    if (ready) b.title = "Update ready: " + tag + " (current " PSIOPS_VERSION_TAG ")";
    else if (downloading) b.title = "Downloading update " + tag + " (current " PSIOPS_VERSION_TAG ")";
    else b.title = "Update available: " + tag + " (current " PSIOPS_VERSION_TAG ")";

    if (ready) {
        b.message = "Verified and staged. Restart and apply installs it; saves, settings and the disc image are kept.";
    } else if (downloading) {
        const double dl_mb = double(snap.downloaded_bytes) / (1024.0 * 1024.0);
        if (snap.asset_size > 0) {
            const double tot_mb = double(snap.asset_size) / (1024.0 * 1024.0);
            const float frac = std::clamp(float(double(snap.downloaded_bytes) / double(snap.asset_size)), 0.0f, 1.0f);
            b.message = Printf("%.2f / %.2f MB (%.0f%%)  %s", dl_mb, tot_mb, double(frac * 100.0f), snap.asset_name.c_str());
            b.progress = frac;
        } else {
            b.message = Printf("%.2f MB downloaded  %s", dl_mb, snap.asset_name.c_str());
            b.progress = -1.0f;
        }
    } else {
        const std::string title = ui_common::SanitizeUiText(snap.release_title, true, 76);
        const std::string notes = ui_common::SanitizeUiText(snap.release_notes_summary, true, 118);
        if (!notes.empty() && !title.empty() && LowerAscii(title) != LowerAscii(tag) &&
            notes.find(title) == std::string::npos) {
            b.message = ui_common::SanitizeUiText(title + " - " + notes, true, 118);
        } else if (!notes.empty()) {
            b.message = notes;
        } else if (!title.empty()) {
            b.message = title;
        } else {
            b.message = "A newer release of Psi-Ops: The Mindgate Conspiracy ReComp is available on GitHub Releases.";
        }
    }

    std::vector<BannerAct> acts;
    if (ready) {
        b.actions.push_back({"Restart and apply", true});
        acts.push_back(BannerAct::ApplyRestart);
    } else if (!downloading && snap.can_self_update) {
        b.actions.push_back({"Update now", true});
        acts.push_back(BannerAct::UpdateNow);
    }
    b.actions.push_back({"Open release page", false});
    acts.push_back(BannerAct::ReleasePage);

    const std::string asset_or_tag = snap.asset_name.empty() ? snap.latest_tag : snap.asset_name;
    const std::string html_url = snap.html_url;
    b.on_action = [&st, acts, asset_or_tag, html_url](int i) {
        if (i < 0 || i >= int(acts.size())) return;
        switch (acts[size_t(i)]) {
            case BannerAct::UpdateNow:
                if (psiops::StartDownloadAndStageUpdate()) {
                    st.status_banner = "Downloading & staging " + asset_or_tag + "...";
                } else {
                    st.status_banner = SanitizedStatus(psiops::GetUpdateSnapshot().status_message,
                                                       "Could not start self-update download.");
                }
                break;
            case BannerAct::ApplyRestart:
                ApplyStagedUpdate(st, st.status_banner);
                break;
            case BannerAct::ReleasePage: {
                const std::string target = html_url.empty() ? std::string(PSIOPS_RELEASES_URL) : html_url;
                psiops::OpenReleasePageInBrowser(target);
                st.status_banner = ui_common::IsGamescope()
                                       ? ("Release page: " + target + " (browse in Desktop Mode if hidden)")
                                       : ("Opened release page in browser: " + target);
                break;
            }
        }
    };
    b.dismissible = !downloading;
    b.on_dismiss = [&st, tag] {
        ui_common::GetUpdatePrefs().dismissed_update_tag = tag;
        st.settings_modified = true;
        st.status_banner = "Dismissed update alert for " + tag + " (choose Check for updates to show it again).";
    };
    out.push_back(std::move(b));
}

// ---- Status bar ---------------------------------------------------------------------------------------------------

bool ContainsAny(const std::string& hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (hay.find(n) != std::string::npos) return true;
    }
    return false;
}

void StatusLine(const LauncherState& st, std::string& text, uk::Severity& sev) {
    if (!st.status_banner.empty()) {
        text = st.status_banner;
        const std::string low = LowerAscii(text);
        if (ContainsAny(low, {"invalid", "fail", "could not", "error", "not found"})) {
            sev = uk::Severity::Error;
        } else if (ContainsAny(low, {"saved", "verified", "up to date", "staged", "configured", "selected"})) {
            sev = uk::Severity::Success;
        } else {
            sev = uk::Severity::Neutral;
        }
        return;
    }
    if (st.settings_modified) {
        text = "Unsaved changes";
        sev = uk::Severity::Warning;
    } else if (st.has_valid_game) {
        text = "Ready to play.";
        sev = uk::Severity::Success;
    } else {
        text = "Game disc image required.";
        sev = uk::Severity::Warning;
    }
}

}  // namespace

// ---- Public -------------------------------------------------------------------------------------------------------

const uk::GameBrand& Brand(ImU32 accent_override) {
    static uk::GameBrand brand;
    brand.title = "Psi-Ops: The Mindgate Conspiracy";
    brand.short_title = "Psi-Ops";
    brand.version_label = "v" PSIOPS_VERSION_STR;
    brand.cta_label = "Play Psi-Ops";
    brand.accent = IM_COL32(10, 122, 156, 255);
    brand.accent_bright = IM_COL32(70, 217, 245, 255);
    if (accent_override != 0) {
        brand.accent = accent_override;
        brand.accent_bright = 0;  // derived from the chosen accent
    }
    brand.tint_strength = 0.35f;
    brand.motif = uk::BackdropMotif::Rings;
    brand.seed = 0x50534930u;
    return brand;
}

std::vector<uk::PageDesc> BuildPages(LauncherState& st) {
    std::vector<uk::PageDesc> pages(kPageCount);
    auto set = [&](int i, const char* id, const char* title, const char* group, uk::Icon icon,
                   std::function<void(uk::PageContext&)> draw, const uk::SettingMeta* rows, int n) {
        uk::PageDesc& p = pages[size_t(i)];
        p.id = id;
        p.title = title;
        p.group = group;
        p.icon = icon;
        p.draw = std::move(draw);
        p.settings = rows;
        p.settings_count = n;
    };
    // Each page's search table: this file's own rows plus the tables of the panels the page hosts. The merged
    // tables live for the whole run because the shell keeps pointers into them.
    static std::vector<uk::SettingMeta> merged[kPageCount];
    auto add_rows = [](std::vector<uk::SettingMeta>& out, const uk::SettingMeta* rows, int n) {
        for (int i = 0; rows && i < n; ++i) out.push_back(rows[i]);
    };
    auto add_panel = [&add_rows](std::vector<uk::SettingMeta>& out, const uk::SettingMeta* (*table)(int*)) {
        int n = 0;
        const uk::SettingMeta* rows = table(&n);
        add_rows(out, rows, n);
    };
    for (auto& m : merged) m.clear();
    add_rows(merged[kPagePlay], kPlayRows, Count(kPlayRows));
    add_panel(merged[kPageGraphics], ui_common::GraphicsPanelSettings);
    add_rows(merged[kPageGraphics], kGraphicsRows, Count(kGraphicsRows));
    add_panel(merged[kPageDisplay], ui_common::DisplayPanelSettings);
    add_panel(merged[kPageAudio], ui_common::AudioPanelSettings);
    add_panel(merged[kPageControls], mkb::ControlsPanelSettings);
    add_panel(merged[kPageControls], ui_common::InGameControlsPanelSettings);
    add_panel(merged[kPageTools], ui_common::ToolsPanelSettings);
    add_rows(merged[kPageTools], kToolsRows, Count(kToolsRows));
    add_panel(merged[kPageTools], ui_common::CheatsPanelSettings);
    auto rows_of = [](int page) { return merged[size_t(page)].empty() ? nullptr : merged[size_t(page)].data(); };
    auto count_of = [](int page) { return int(merged[size_t(page)].size()); };

    set(kPagePlay, "play", "Play", "GAME", uk::Icon::Play, [&st](uk::PageContext& c) { DrawPlayPage(st, c); },
        rows_of(kPagePlay), count_of(kPagePlay));
    set(kPageGraphics, "graphics", "Graphics", "PICTURE", uk::Icon::Sparkle,
        [&st](uk::PageContext&) { DrawGraphicsPage(st); }, rows_of(kPageGraphics), count_of(kPageGraphics));
    set(kPageDisplay, "display", "Display", "PICTURE", uk::Icon::Monitor,
        [&st](uk::PageContext&) { DrawDisplayPage(st); }, rows_of(kPageDisplay), count_of(kPageDisplay));
    set(kPageAudio, "audio", "Audio", "SOUND & INPUT", uk::Icon::Speaker,
        [&st](uk::PageContext&) { DrawAudioPage(st); }, rows_of(kPageAudio), count_of(kPageAudio));
    set(kPageControls, "controls", "Controls", "SOUND & INPUT", uk::Icon::Gamepad,
        [&st](uk::PageContext&) { DrawControlsPage(st); }, rows_of(kPageControls), count_of(kPageControls));
    set(kPageTools, "tools", "Tools", "SYSTEM", uk::Icon::Wrench, [&st](uk::PageContext&) { DrawToolsPage(st); },
        rows_of(kPageTools), count_of(kPageTools));
    pages[kPagePlay].attention = [&st] { return !st.has_valid_game; };
    pages[kPageTools].attention = [&st] {
        return ui_common::ShouldShowUpdateBanner(st.upd_snap, ui_common::GetUpdatePrefs().dismissed_update_tag);
    };
    return pages;
}

uk::ShellCallbacks BuildShellCallbacks(LauncherState& st) {
    uk::ShellCallbacks cb;
    cb.can_play = [&st] { return st.has_valid_game; };
    cb.play_blocked_reason = []() -> const char* { return "Choose the game disc image on the Play page first."; };
    cb.is_dirty = [&st] { return st.settings_modified; };
    cb.on_save = [&st] {
        SaveSettings(st);
        st.status_banner = "Settings saved to settings.toml.";
    };
    cb.collect_banners = [&st](std::vector<uk::BannerSpec>& out) { CollectBanners(st, out); };
    cb.collect_title_chips = [&st](std::vector<uk::TitleChip>& out) { CollectTitleChips(st, out); };
    cb.status_line = [&st](std::string& text, uk::Severity& sev) { StatusLine(st, text, sev); };
    // A rebind capture only lives while the Controls page is on screen.
    cb.on_page_changed = [](int from, int) {
        if (from == kPageControls) mkb::CancelRebind();
    };
    return cb;
}

void MaybeStartUpdateCheck() {
    if ((ui_common::GetUpdatePrefs().check_updates_on_startup && psiops::ShouldAutoCheckForUpdates()) ||
        HasMockUpdateEnv()) {
        if (psiops::GetUpdateSnapshot().state == psiops::UpdateState::Idle) psiops::StartUpdateCheck(false);
    }
}

void BeginFrame(LauncherState& st) {
    st.upd_snap = psiops::GetUpdateSnapshot();
    const psiops::UpdateStatusSnapshot& snap = st.upd_snap;
    if (st.upd_manual_pending && snap.state != psiops::UpdateState::Checking &&
        snap.state != psiops::UpdateState::Idle) {
        st.upd_manual_pending = false;
        if (snap.state == psiops::UpdateState::UpToDate) {
            st.status_banner = std::string("Up to date (") + PSIOPS_VERSION_TAG + ")";
        } else if (snap.state == psiops::UpdateState::UpdateAvailable) {
            const std::string tag = !snap.latest_tag.empty() ? snap.latest_tag : ("v" + snap.latest_version);
            st.status_banner = "Update available: " + tag;
        } else if (snap.state == psiops::UpdateState::Error) {
            st.status_banner = SanitizedStatus(snap.status_message, "Update check failed (network error).");
        }
    } else if (st.prev_upd_state == psiops::UpdateState::Downloading &&
               snap.state != psiops::UpdateState::Downloading) {
        if (snap.state == psiops::UpdateState::ReadyToRestart) {
            st.status_banner = "Update " + snap.latest_tag + " verified & staged! Choose Restart and apply to install.";
        } else if (snap.state == psiops::UpdateState::Error) {
            st.status_banner = SanitizedStatus(snap.status_message, "Self-update download/staging failed.");
        }
    }
    st.prev_upd_state = snap.state;
}

void SaveSettings(LauncherState& st) {
    if (st.writes_allowed) app::Save();
    st.settings_modified = false;
}

}  // namespace launcher_pages
