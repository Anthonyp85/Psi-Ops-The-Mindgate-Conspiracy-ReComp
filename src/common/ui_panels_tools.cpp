// SPDX-License-Identifier: GPL-2.0-or-later
// Shared "Tools" panel (updates, upscaler plugins, maintenance actions, diagnostics) plus the update-checker /
// self-updater UI (header button, alert banner, updates section), drawn with launcher-kit cards and rows. Used by
// the pre-game launcher and the in-game F1 overlay.

#include "common/ui_common.h"
#include "common/update_checker.h"
#include "common/version.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

#include "gpu/backend.h"
#include "ui_kit/kit.h"

namespace ui_common {

namespace {

namespace fs = std::filesystem;
namespace uk = ui_kit;

std::string LowerAsciiUi(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return s;
}

float Dp(float v) { return uk::T().dp(v); }
bool CompactDensity() { return uk::T().density == uk::Density::Compact; }

// ---- Searchable rows ----------------------------------------------------------------------------------------

enum ToolsRow : int {
    kRowVersion,
    kRowStatus,
    kRowCheck,
    kRowReleasePage,
    kRowCheckOnStartup,
    kRowDlss,
    kRowFsr3,
    kRowXess,
    kRowSpatial,
    kRowShortcut,
    kRowClearCache,
    kRowWorkers,
    kRowExeDir,
    kToolsRowCount
};

const uk::SettingMeta kToolsRows[kToolsRowCount] = {
    {"tools.version", "Installed version", "Builds are published on GitHub Releases (" PSIOPS_GITHUB_REPO ").",
     "version build release github", false},
    {"tools.update_status", "Update status", "Result of the last update check.",
     "update status latest release check", false},
    {"tools.check_updates", "Check for updates", "Asks GitHub Releases for a newer build and shows a dismissed alert again.",
     "update check github release new version", false},
    {"tools.release_page", "Release page", "Release notes and manual downloads, in your browser.",
     "release notes download github browser", false},
    {"tools.check_on_startup", "Check for updates on startup", "Looks for a newer release each time the launcher or game starts.",
     "update automatic startup check", false},
    {"tools.plugin_dlss", "NVIDIA DLSS 4", nullptr, "dlss nvidia plugin temporal upscaler", false},
    {"tools.plugin_fsr3", "AMD FSR 3.1", nullptr, "fsr fsr3 amd plugin temporal upscaler", false},
    {"tools.plugin_xess", "Intel XeSS 2", nullptr, "xess intel plugin temporal upscaler", false},
    {"tools.plugin_spatial", "Built-in spatial upscalers",
     "FSR 1.0, NIS v1.0.3, CAS, Bicubic 5-tap, Integer and Bilinear are always available.",
     "spatial fsr1 nis cas bicubic integer bilinear upscaler", false},
    {"tools.shortcut", "Desktop shortcut", "Creates a desktop / app menu shortcut that starts this executable.",
     "shortcut desktop start menu app menu launcher icon", false},
    {"tools.clear_cache", "Clear shader and pipeline cache",
     "Deletes the on-disk cache now; shaders and pipelines rebuild as they are needed.",
     "shader pso pipeline cache clear delete reset", false},
    {"tools.compile_workers", "Recompile workers", "Parallel jobs recommended for recompiling the game code.",
     "compile jobs threads workers recompile first launch", true},
    {"tools.exe_dir", "Executable folder", nullptr, "folder directory path install location executable", true},
};

// Only drawn in game (the launcher has no live GPU device), so it stays out of the search table.
const uk::SettingMeta kGpuRow = {"tools.gpu", "GPU adapter", nullptr, "gpu adapter vendor device", true};

// ---- Small drawing helpers -----------------------------------------------------------------------------------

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

// In Compact density rows drop their descriptions; text the user must still see goes under the row instead.
void CompactDetail(const std::string& text) {
    if (!CompactDensity() || text.empty()) return;
    uk::TextWrappedSecondary(text.c_str());
}

// Badge followed by a button on one control line, both vertically centred (badges are shorter than buttons).
bool BadgeAndButton(const char* badge, uk::Severity sev, const char* label, uk::ButtonKind kind, uk::Icon icon) {
    const float y0 = ImGui::GetCursorPosY();
    const float ch = Dp(uk::T().control_height);
    ImGui::SetCursorPosY(y0 + std::max(0.0f, (ch - Dp(20)) * 0.5f));
    uk::Badge(badge, sev);
    ImGui::SameLine(0.0f, Dp(10));
    ImGui::SetCursorPosY(y0);
    return uk::Button(label, kind, ImVec2(0, 0), icon);
}

uk::Severity ActionStatusSeverity(const std::string& s) {
    const std::string low = LowerAsciiUi(s);
    if (low.find("error") != std::string::npos || low.find("fail") != std::string::npos ||
        low.find("could not") != std::string::npos) {
        return uk::Severity::Error;
    }
    return uk::Severity::Success;
}

std::string Printf(const char* fmt, ...) IM_FMTARGS(1);
std::string Printf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}

}  // namespace

void DrawToolsDiagnosticsPanel(const upscale::PluginProbe& probe, bool in_game, std::string& action_status) {
    // Upscaler plugins: the temporal ones load from plugins/ (Windows only), the spatial ones are built in.
    if (uk::BeginCard("##tools_plugins", "Upscaler plugins")) {
        auto plugin_row = [](const uk::SettingMeta& base, bool ready, const std::string& detail) {
            // The probe prefixes its detail with the state ("[Ready] ..."); the badge already says that.
            size_t skip = 0;
            if (!detail.empty() && detail[0] == '[') {
                const size_t close = detail.find("] ");
                if (close != std::string::npos) skip = close + 2;
            }
            uk::SettingMeta row = base;
            row.description = skip < detail.size() ? detail.c_str() + skip : nullptr;
            uk::BeginSettingRow(row);
            uk::Badge(ready ? "Ready" : "Unavailable", ready ? uk::Severity::Success : uk::Severity::Neutral);
            uk::EndSettingRow();
        };
        plugin_row(kToolsRows[kRowDlss], probe.dlss_ready, probe.dlss_detail);
        plugin_row(kToolsRows[kRowFsr3], probe.fsr3_ready, probe.fsr3_detail);
        plugin_row(kToolsRows[kRowXess], probe.xess_ready, probe.xess_detail);
        uk::BeginSettingRow(kToolsRows[kRowSpatial]);
        uk::Badge("Ready", uk::Severity::Success);
        uk::EndSettingRow();
        uk::EndCard();
    }

    if (uk::BeginCard("##tools_maintenance", "Maintenance")) {
        uk::BeginSettingRow(kToolsRows[kRowShortcut]);
        if (uk::Button("Create", uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::Desktop)) {
            fs::path out_lnk;
            std::string err;
            if (app::CreateShortcut({}, out_lnk, err)) {
                action_status = "Shortcut created: " + app::PathToUtf8(out_lnk);
            } else {
                action_status = "Shortcut error: " + err;
            }
        }
        uk::EndSettingRow();

        const gpu::CacheStats cs = gpu::GetCacheStats();
        const std::string cache_desc =
            Printf("Disk cache %s: %u shaders, %u pipelines, %.2f MB. Deleting it now makes shaders and pipelines "
                   "rebuild as they are needed.",
                   cs.enabled ? "enabled" : "on standby", unsigned(cs.shaders), unsigned(cs.psos),
                   double(cs.disk_bytes) / (1024.0 * 1024.0));
        uk::SettingMeta cache_row = kToolsRows[kRowClearCache];
        cache_row.description = cache_desc.c_str();
        uk::BeginSettingRow(cache_row);
        if (BadgeAndButton(cs.enabled ? "Enabled" : "Standby", cs.enabled ? uk::Severity::Success : uk::Severity::Neutral,
                           "Clear", uk::ButtonKind::Danger, uk::Icon::Trash)) {
            gpu::RequestCacheReset();
            std::error_code ec;
            fs::remove_all(app::ExeDir() / "cache" / "shaders", ec);
            action_status = "Shader & PSO cache cleared (will rebuild cleanly on next frames).";
        }
        uk::EndSettingRow();

        if (uk::BeginAdvanced("##tools_diag", "Diagnostics")) {
            const std::string workers = std::to_string(app::RecommendedCompileJobs()) + " recommended";
            uk::BeginSettingRow(kToolsRows[kRowWorkers]);
            ValueText(workers.c_str());
            uk::EndSettingRow();

            const std::string exe_dir = app::PathToUtf8(app::ExeDir());
            uk::SettingMeta dir_row = kToolsRows[kRowExeDir];
            dir_row.description = exe_dir.c_str();
            uk::BeginSettingRow(dir_row);
            ValueText(app::PathToUtf8(app::ExeDir().filename()).c_str());
            uk::EndSettingRow();
            CompactDetail(exe_dir);

            if (in_game) {
                const gpu::GpuCaps caps = gpu::GetGpuCaps();
                const std::string gpu_desc =
                    Printf("VID %04X, DID %04X, UMA %s, tearing %s", unsigned(caps.vendor_id), unsigned(caps.device_id),
                           caps.uma ? "yes" : "no", caps.allow_tearing ? "yes" : "no");
                uk::SettingMeta gpu_row = kGpuRow;
                gpu_row.description = gpu_desc.c_str();
                uk::BeginSettingRow(gpu_row);
                ValueText(caps.adapter_name.c_str());
                uk::EndSettingRow();
                CompactDetail(gpu_desc);
            }
            uk::EndAdvanced();
        }
        uk::EndCard();
    }

    if (!action_status.empty()) {
        uk::InfoBar("##tools_action_status", ActionStatusSeverity(action_status), nullptr, action_status.c_str(), nullptr,
                    0);
    }
}

bool ShouldShowUpdateBanner(const psiops::UpdateStatusSnapshot& snap, const std::string& dismissed_tag) {
    if (snap.state != psiops::UpdateState::UpdateAvailable &&
        snap.state != psiops::UpdateState::Downloading &&
        snap.state != psiops::UpdateState::ReadyToRestart) {
        return false;
    }
    if (snap.manual_check) return true;
    if (dismissed_tag.empty()) return true;
    return snap.latest_tag != dismissed_tag;
}

// Legacy title-bar button. The launcher now builds its own title-bar chip from the same snapshot, so nothing calls
// this any more; it stays as a kit button with the same states, tooltips and callback.
void DrawLauncherHeaderUpdateButton(const psiops::UpdateStatusSnapshot& snap, float ui_scale,
                                    const std::function<void()>& on_manual_check) {
    (void)ui_scale;  // sizes follow the kit theme's scale
    const UpdateUiPrefs& o = GetUpdatePrefs();
    const bool checking = (snap.state == psiops::UpdateState::Checking);
    const bool downloading = (snap.state == psiops::UpdateState::Downloading);
    const bool ready = (snap.state == psiops::UpdateState::ReadyToRestart);
    const bool has_banner = ShouldShowUpdateBanner(snap, o.dismissed_update_tag);

    const char* label = "Check for updates###LauncherHdrUpd";
    uk::Icon icon = uk::Icon::Refresh;
    uk::ButtonKind kind = uk::ButtonKind::Secondary;
    if (checking) {
        label = "Checking...###LauncherHdrUpd";
    } else if (downloading) {
        label = "Updating...###LauncherHdrUpd";
        icon = uk::Icon::Download;
    } else if (ready) {
        label = "Update staged###LauncherHdrUpd";
        icon = uk::Icon::Success;
        kind = uk::ButtonKind::Primary;
    } else if (has_banner) {
        label = "Update available###LauncherHdrUpd";
        icon = uk::Icon::Download;
        kind = uk::ButtonKind::Primary;
    }

    // Right-align on the current line when there is room.
    ImFont* f = uk::FontStrong();
    const char* label_end = label;
    while (*label_end && !(label_end[0] == '#' && label_end[1] == '#')) ++label_end;
    const float text_w = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, label, label_end).x;
    const float btn_w = std::max(std::ceil(text_w + Dp(24) + Dp(16) + Dp(8)), Dp(148));
    const float right_x = ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - btn_w;
    ImGui::SameLine();
    if (right_x > ImGui::GetCursorPosX() + Dp(8)) ImGui::SetCursorPosX(right_x);

    const bool disabled = checking || downloading;
    if (disabled) ImGui::BeginDisabled(true);
    if (uk::Button(label, kind, ImVec2(btn_w, 0.0f), icon)) {
        if (on_manual_check) on_manual_check();
    }
    if (disabled) ImGui::EndDisabled();

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (checking) {
            ImGui::SetTooltip("Querying GitHub Releases (%s)...", PSIOPS_GITHUB_REPO);
        } else if (has_banner && !snap.latest_tag.empty()) {
            ImGui::SetTooltip("New release %s is available (current %s). Click to check again.",
                              snap.latest_tag.c_str(), PSIOPS_VERSION_TAG);
        } else if (snap.state == psiops::UpdateState::UpToDate) {
            ImGui::SetTooltip("Up to date (%s). Click to check GitHub Releases again.", PSIOPS_VERSION_TAG);
        } else {
            ImGui::SetTooltip("Check GitHub Releases (%s) for a newer build.", PSIOPS_GITHUB_REPO);
        }
    }
}

// Update alert banner. The launcher draws its own banner from the same snapshot; the in-game overlay's updates
// section (DrawUpdatesDiagnosticsSection with in_launcher = false) still uses this one.
void DrawUpdateAlertCard(const psiops::UpdateStatusSnapshot& snap, const UpdateCardContext& uctx) {
    std::string tag = !snap.latest_tag.empty()
                          ? snap.latest_tag
                          : (!snap.latest_version.empty() ? ("v" + snap.latest_version) : std::string("New Release"));

    const bool ready = (snap.state == psiops::UpdateState::ReadyToRestart);
    const bool downloading = (snap.state == psiops::UpdateState::Downloading);
    // While downloading the primary action is unavailable (it used to be a disabled "Downloading..." button).
    const bool show_primary = ready || (!downloading && snap.can_self_update);
    const bool show_dismiss = !downloading;

    std::string title;
    if (ready) {
        title = "Update ready: " + tag + " (current " PSIOPS_VERSION_TAG ")";
    } else if (downloading) {
        title = "Downloading update " + tag + " (current " PSIOPS_VERSION_TAG ")";
    } else {
        title = "Update available: " + tag + " (current " PSIOPS_VERSION_TAG ")";
    }

    std::string message;
    float progress = -2.0f;  // none
    if (downloading) {
        const double dl_mb = double(snap.downloaded_bytes) / (1024.0 * 1024.0);
        if (snap.asset_size > 0) {
            const double tot_mb = double(snap.asset_size) / (1024.0 * 1024.0);
            const float frac = std::clamp(float(double(snap.downloaded_bytes) / double(snap.asset_size)), 0.0f, 1.0f);
            message = Printf("%.2f / %.2f MB (%.0f%%)  %s", dl_mb, tot_mb, double(frac * 100.0f), snap.asset_name.c_str());
            progress = frac;
        } else {
            message = Printf("%.2f MB downloaded  %s", dl_mb, snap.asset_name.c_str());
            progress = -1.0f;  // indeterminate
        }
    } else if (ready) {
        message = uctx.in_launcher
                      ? "Verified and staged in update_staging/. Restart and apply installs it; saves, settings and "
                        "the disc image are kept."
                      : "Update staged. Save your game progress first, then choose Save and exit to update to install "
                        "it and relaunch.";
    } else {
        const std::string clean_title = SanitizeUiText(snap.release_title, true, 76);
        const std::string clean_notes = SanitizeUiText(snap.release_notes_summary, true, 118);
        if (!clean_notes.empty() && !clean_title.empty() && LowerAsciiUi(clean_title) != LowerAsciiUi(tag) &&
            clean_notes.find(clean_title) == std::string::npos) {
            message = SanitizeUiText(clean_title + " - " + clean_notes, true, 118);
        } else if (!clean_notes.empty()) {
            message = clean_notes;
        } else if (!clean_title.empty()) {
            message = clean_title;
        } else {
            message = "A newer release of Psi-Ops: The Mindgate Conspiracy ReComp is available on GitHub Releases.";
        }
        if (show_primary && !snap.asset_name.empty() && snap.asset_size > 0) {
            const std::string asset = SanitizeUiText(snap.asset_name, true, 80);
            const double mb = double(snap.asset_size) / (1024.0 * 1024.0);
            message += uctx.in_launcher
                           ? Printf("\nUpdate now downloads and stages %s (%.1f MB).", asset.c_str(), mb)
                           : Printf("\nStage update downloads and verifies %s (%.1f MB) in the background.",
                                    asset.c_str(), mb);
        }
        if (!uctx.in_launcher) message += "\nSave your progress in game before closing it to apply an update.";
    }

    const char* prim_lbl = uctx.in_launcher ? "Update now" : "Stage update";
    if (ready) prim_lbl = uctx.in_launcher ? "Restart and apply" : "Save and exit to update";

    uk::InfoBarAction actions[2];
    int n = 0;
    int prim_idx = -1, rel_idx = -1;
    if (show_primary) {
        prim_idx = n;
        actions[n++] = {prim_lbl, true};
    }
    rel_idx = n;
    actions[n++] = {"Open release page", false};

    bool dismissed = false;
    const char* bar_id = uctx.in_launcher ? "##LauncherUpdateAlertCard" : "##InGameUpdateAlertCard";
    const int clicked = uk::InfoBar(bar_id, ready ? uk::Severity::Success : uk::Severity::Info, title.c_str(),
                                    message.c_str(), actions, n, show_dismiss ? &dismissed : nullptr, progress);
    if (clicked >= 0 && clicked == prim_idx) {
        if (ready) {
            if (uctx.on_apply_and_restart) uctx.on_apply_and_restart();
        } else {
            if (uctx.on_update_now) uctx.on_update_now();
        }
    } else if (clicked >= 0 && clicked == rel_idx) {
        if (uctx.on_open_release_page) uctx.on_open_release_page(snap.html_url);
    }
    if (dismissed && uctx.on_dismiss) uctx.on_dismiss(tag);
}

void DrawUpdatesDiagnosticsSection(const psiops::UpdateStatusSnapshot& snap, bool in_launcher, float ui_scale,
                                   bool& dirty, bool& manual_pending, std::string& status_msg,
                                   const std::function<void()>& on_apply_and_restart) {
    UpdateUiPrefs& o = GetUpdatePrefs();
    if (!in_launcher && ShouldShowUpdateBanner(snap, o.dismissed_update_tag)) {
        UpdateCardContext uctx{};
        uctx.in_launcher = false;
        uctx.ui_scale = ui_scale;
        uctx.on_update_now = [&] {
            if (psiops::StartDownloadAndStageUpdate()) {
                status_msg = "Downloading & staging " +
                             (snap.asset_name.empty() ? snap.latest_tag : snap.asset_name) +
                             " in the background...";
            } else {
                psiops::UpdateStatusSnapshot err_s = psiops::GetUpdateSnapshot();
                status_msg = err_s.status_message.empty() ? "Could not start self-update download."
                                                          : SanitizeUiText(err_s.status_message, true, 140);
            }
        };
        uctx.on_apply_and_restart = on_apply_and_restart;
        uctx.on_open_release_page = [&](const std::string& url) {
            std::string target = url.empty() ? std::string(PSIOPS_RELEASES_URL) : url;
            psiops::OpenReleasePageInBrowser(target);
            status_msg = IsGamescope() ? ("Release page: " + target + " (browse in Desktop Mode if hidden)")
                                       : ("Opened release page in browser: " + target);
        };
        uctx.on_dismiss = [&](const std::string& tag) {
            o.dismissed_update_tag = tag;
            dirty = true;
            status_msg = "Dismissed update alert for " + tag + " (choose Check for updates to show it again).";
        };
        DrawUpdateAlertCard(snap, uctx);
        uk::Spacer(2);
    }

    if (!uk::BeginCard("##tools_updates", "Updates")) return;

    uk::BeginSettingRow(kToolsRows[kRowVersion]);
    uk::Chip(PSIOPS_VERSION_TAG);
    uk::EndSettingRow();

    // Status: a short badge for the control column, the full sentence as the description.
    const char* badge = "Not checked";
    uk::Severity sev = uk::Severity::Neutral;
    std::string detail;
    bool detail_essential = false;  // shown under the row in Compact density too
    switch (snap.state) {
        case psiops::UpdateState::Checking:
            badge = "Checking";
            sev = uk::Severity::Info;
            detail = std::string("Querying GitHub Releases (") + PSIOPS_GITHUB_REPO + ")...";
            break;
        case psiops::UpdateState::UpToDate:
            badge = "Up to date";
            sev = uk::Severity::Success;
            detail = std::string("Up to date (") + PSIOPS_VERSION_TAG + ").";
            break;
        case psiops::UpdateState::UpdateAvailable:
            badge = "Update available";
            sev = uk::Severity::Warning;
            detail = in_launcher ? "Update " + snap.latest_tag + " is available: use the banner at the top to download and install it."
                                 : "Update " + snap.latest_tag + " is available: save your progress in game before updating.";
            detail_essential = true;
            break;
        case psiops::UpdateState::Downloading:
            badge = "Downloading";
            sev = uk::Severity::Info;
            detail = "Downloading " + snap.asset_name + "...";
            break;
        case psiops::UpdateState::ReadyToRestart:
            badge = "Staged";
            sev = uk::Severity::Success;
            detail = in_launcher ? "Update " + snap.latest_tag + " is staged. Choose Restart and apply in the banner to finish."
                                 : "Update " + snap.latest_tag +
                                       " is staged. Save your game progress, then choose Save and exit to update.";
            detail_essential = true;
            break;
        case psiops::UpdateState::Error:
            badge = "Error";
            sev = uk::Severity::Error;
            detail = snap.status_message.empty() ? std::string("Update check failed.")
                                                 : SanitizeUiText(snap.status_message, true, 120);
            detail_essential = true;
            break;
        case psiops::UpdateState::Idle:
        default:
            detail = std::string("No update check has run yet. Installed: ") + PSIOPS_VERSION_TAG + ".";
            break;
    }
    uk::SettingMeta status_row = kToolsRows[kRowStatus];
    status_row.description = detail.c_str();
    uk::BeginSettingRow(status_row);
    uk::Badge(badge, sev);
    uk::EndSettingRow();
    if (detail_essential) CompactDetail(detail);

    const bool upd_busy =
        (snap.state == psiops::UpdateState::Checking || snap.state == psiops::UpdateState::Downloading);
    uk::BeginSettingRow(kToolsRows[kRowCheck]);
    if (upd_busy) ImGui::BeginDisabled(true);
    if (uk::Button(snap.state == psiops::UpdateState::Checking ? "Checking...###DiagUpdBtn" : "Check now###DiagUpdBtn",
                   uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::Refresh)) {
        if (!o.dismissed_update_tag.empty()) {
            o.dismissed_update_tag.clear();
            dirty = true;
        }
        manual_pending = true;
        status_msg = "Checking GitHub Releases for updates...";
        psiops::StartUpdateCheck(true);
    }
    if (upd_busy) ImGui::EndDisabled();
    uk::EndSettingRow();

    uk::BeginSettingRow(kToolsRows[kRowReleasePage]);
    if (uk::Button("Open###DiagRelBtn", uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::ExternalLink)) {
        std::string target = snap.html_url.empty() ? std::string(PSIOPS_RELEASES_URL) : snap.html_url;
        psiops::OpenReleasePageInBrowser(target);
        status_msg = IsGamescope() ? ("GitHub Releases: " + target + " (browse in Desktop Mode if hidden)")
                                   : ("Opened GitHub Releases: " + target);
    }
    uk::EndSettingRow();

    if (uk::ToggleRow(kToolsRows[kRowCheckOnStartup], &o.check_updates_on_startup)) {
        dirty = true;
    }
    uk::EndCard();
}

const ui_kit::SettingMeta* ToolsPanelSettings(int* count) {
    if (count) *count = kToolsRowCount;
    return kToolsRows;
}

}  // namespace ui_common
