// SPDX-License-Identifier: GPL-2.0-or-later
// Live-Synced In-Game F1 / F2 / BACK+L3 Settings & Cheats Overlay (6 tabs) and Upgraded Live HUD
// (FPS | ms | Upscaler | Render -> Display + Active Cheats Pill), drawn on the launcher kit in Compact density:
// the overlay builds its own kit theme (the launcher's brand and saved accent) and uses the kit fonts loaded
// into the game's Dear ImGui context by LoadOverlayFonts.

#include "common/settings_ui.h"
#include "../game/cheats.h"
#include "../game/guest_settings.h"
#include "common/input_recorder.h"
#include "common/launcher_cli.h"
#include "common/launcher_pages.h"
#include "common/launcher_prefs.h"
#include "common/mkb_input.h"
#include "common/ui_common.h"
#include "common/update_checker.h"
#include "common/version.h"
#include "upscale/upscaler_common.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "ui_kit/kit.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <SDL3/SDL.h>
#endif

namespace settings_ui {

namespace {

namespace uk = ui_kit;

constexpr int kSettingsTabCount = 6;
constexpr int kTabGraphics = 0;
constexpr int kTabControls = 3;
constexpr int kTabDiagnostics = 4;
constexpr int kTabCheats = 5;

struct OverlayState {
    bool initialized = false;
    bool show_hud = false;
    int active_tab = 0;
    bool chord_prev = false;
    bool f2_prev_down = false;
    bool was_open = false;
    upscale::PluginProbe probe{};
    std::vector<app::GpuAdapterInfo> gpus;
    std::vector<app::MonitorInfo> monitors;
    std::string diag_status;
    bool upd_manual_pending = false;
    psiops::UpdateState prev_upd_state = psiops::UpdateState::Idle;
};

std::atomic<bool> g_show_hud{false};
std::atomic<bool> g_suppress_warmup_toast{false};
std::atomic<bool> g_deferred_guest_save{false};
std::atomic<uint64_t> g_last_frame_poll_us{0};
// 0 = waiting for boot AOT completion, 1..UINT64_MAX-1 = steady_clock start ms, UINT64_MAX = finished/suppressed.
std::atomic<uint64_t> g_warmup_toast_start_ms{0};

OverlayState& St() {
    static OverlayState s;
    return s;
}

// ---- Kit theme, fonts and motion for the game's Dear ImGui context ------------------------------------------
//
// The launcher has shut down (and cleared its theme and font pointers) before the game window exists, so the
// kit's one-context-at-a-time state belongs to the overlay from here on. The font set lives for the whole run:
// the atlas keeps pointers to its fonts and the backends upload the atlas on their first ImGui frame.

uk::FontSet g_fonts;
bool g_fonts_loaded = false;

struct KitFrameState {
    bool tier_resolved = false;
    uk::RenderTier tier = uk::RenderTier::Gpu;
    bool theme_valid = false;
    ImU32 accent = 0;
    bool reduced = false;
    uk::Theme theme;
    bool motion_configured = false;
    uk::motion::Clock base_clock = uk::motion::Clock::RealTime;  // from the command line / environment
    uk::motion::Clock clock = uk::motion::Clock::RealTime;
    bool motion_reduced = false;
};

KitFrameState& Kit() {
    static KitFrameState k;
    return k;
}

bool IsSoftwareAdapterName(std::string_view name) {
    if (name.empty()) return false;
    std::string low;
    low.reserve(name.size());
    for (unsigned char c : name) {
        low.push_back(char(std::tolower(c)));
    }
    static constexpr std::string_view kTokens[] = {
        "llvmpipe", "lavapipe", "softpipe", "swiftshader", "software", "microsoft basic render", "warp",
    };
    for (std::string_view tok : kTokens) {
        if (low.find(tok) != std::string::npos) return true;
    }
    return false;
}

bool AutomationActive() {
    return g_suppress_warmup_toast.load(std::memory_order_relaxed) || app::IsReplayOrAutotestActive() ||
           input::AutotestActive() || mkb::IsAutotestActive() || input_rec::IsReplayActive() ||
           input_rec::IsRecordActive();
}

// Once per Draw: theme (rebuilt only when the accent, reduced-motion preference or render tier changes), ImGui
// style, fonts and the motion clock. Software rasterizers (llvmpipe/lavapipe/WARP) switch to RenderTier::Software
// so the overlay skips multi-layer soft shadows, translucent glass blending and anti-aliased convex fans.
// Captures, autotests, replays and recordings run the clock Settled so every frame of a capture is identical.
void BeginKitFrame() {
    KitFrameState& k = Kit();
    if (!k.tier_resolved) {
        const gpu::GpuCaps caps = gpu::GetGpuCaps();
        if (!caps.adapter_name.empty()) {
            k.tier = IsSoftwareAdapterName(caps.adapter_name) ? uk::RenderTier::Software : uk::RenderTier::Gpu;
            k.tier_resolved = true;
            if (k.tier == uk::RenderTier::Software) {
                LOGR("overlay: software rasterizer detected (%s) -> using RenderTier::Software",
                     caps.adapter_name.c_str());
            }
        }
    }
    const uk::RenderTier tier = k.tier;
    const launcher_prefs::Prefs& prefs = launcher_prefs::Get();
    const ImU32 accent = prefs.accent.empty() ? 0u : uk::AccentFromId(prefs.accent.c_str(), 0u);
    const bool reduced = prefs.reduced_motion;
    if (!k.theme_valid || accent != k.accent || reduced != k.reduced || tier != k.theme.tier) {
        k.theme = uk::BuildTheme(launcher_pages::Brand(accent), 1.0f, tier, uk::Density::Compact, reduced);
        k.accent = accent;
        k.reduced = reduced;
        k.theme_valid = true;
    }
    uk::SetTheme(&k.theme);
    ImGuiStyle& style = ImGui::GetStyle();
    uk::ApplyToImGuiStyle(k.theme, style);
    if (tier == uk::RenderTier::Software) {
        style.AntiAliasedFill = false;
        style.AntiAliasedLines = false;
        if (ImDrawList* bdl = ImGui::GetBackgroundDrawList()) {
            bdl->Flags &= ~(ImDrawListFlags_AntiAliasedFill | ImDrawListFlags_AntiAliasedLines);
        }
    }
    uk::SetFonts(g_fonts_loaded ? &g_fonts : nullptr);

    const uk::motion::Clock clock = AutomationActive() ? uk::motion::Clock::Settled : k.base_clock;
    if (!k.motion_configured || clock != k.clock || reduced != k.motion_reduced) {
        if (!k.motion_configured) uk::motion::Reset();  // drop anything the launcher's tweens left behind
        uk::motion::Config mc;
        mc.clock = clock;
        mc.reduced = reduced;
        uk::motion::Configure(mc);
        k.motion_configured = true;
        k.clock = clock;
        k.motion_reduced = reduced;
    }
    uk::motion::NewFrame(double(ImGui::GetIO().DeltaTime));
}

float Dp(float v) { return uk::T().dp(v); }

ImVec2 TextSizeA(ImFont* f, const char* text) { return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, text); }

// ---- HUD, cheats pill and toasts --------------------------------------------------------------------------------
//
// Drawn every frame of gameplay while visible, so they are plain draw-list work on the background list: no
// windows, no allocations (stack buffers only), and never in front of the settings window.

// Glass panel with a hairline border; `tint` (optional) is a semantic wash over the glass.
void HudPane(ImDrawList* dl, ImVec2 a, ImVec2 b, float alpha, const uk::Tone* tint) {
    const uk::Theme& t = uk::T();
    if (t.tier == uk::RenderTier::Software) {
        const ImU32 base = t.glass_strong | IM_COL32_A_MASK;
        const ImU32 fill = tint ? uk::Mix(base, tint->bg | IM_COL32_A_MASK, 0.25f) : base;
        const ImU32 line = (tint ? tint->border : t.border_strong) | IM_COL32_A_MASK;
        uk::draw::Panel(dl, a, b, 0.0f, fill, line, base);
        return;
    }
    const float r = Dp(t.radius_md);
    uk::draw::Panel(dl, a, b, r, uk::MulAlpha(t.glass_strong, alpha), 0);
    if (tint) {
        uk::draw::Panel(dl, a, b, r, uk::MulAlpha(tint->bg, 1.4f * alpha), uk::MulAlpha(tint->border, alpha));
    } else {
        uk::draw::Panel(dl, a, b, r, 0, uk::MulAlpha(t.border_strong, alpha));
    }
}

float HudKeyCapWidth(const char* text) {
    return std::max(Dp(20), std::ceil(TextSizeA(uk::FontCaptionStrong(), text).x) + 2.0f * Dp(6));
}

// Same metrics as ui_kit::KeyCap (18 dp tall pill, raised fill, strong border, caption semibold).
void HudKeyCap(ImDrawList* dl, ImVec2 p, const char* text, float alpha) {
    const uk::Theme& t = uk::T();
    ImFont* f = uk::FontCaptionStrong();
    const float w = HudKeyCapWidth(text), h = Dp(18);
    const float r = (t.tier == uk::RenderTier::Software) ? 0.0f : (h * 0.5f);
    uk::draw::Panel(dl, p, ImVec2(p.x + w, p.y + h), r, uk::MulAlpha(t.raised, alpha),
                    uk::MulAlpha(t.border_strong, alpha));
    const float tw = TextSizeA(f, text).x;
    dl->AddText(f, f->FontSize, ImVec2(std::round(p.x + (w - tw) * 0.5f), std::round(p.y + (h - f->FontSize) * 0.5f)),
                uk::MulAlpha(t.text_primary, alpha), text);
}

// Single-line toast / pill: optional icon in the tone colour, then the text. `anchor` is the corner the pill
// is attached to (pivot 0/1 per axis, like SetNextWindowPos).
void HudMessage(ImVec2 anchor, ImVec2 pivot, const uk::Tone& tone, uk::Icon icon, ImFont* font, ImU32 text_col,
                const char* text, float alpha) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const bool has_icon = uk::F().has_icons && icon != uk::Icon::None;
    const float isz = Dp(15), igap = Dp(7), padx = Dp(10), h = Dp(28);
    const float tw = std::ceil(TextSizeA(font, text).x);
    const float w = padx * 2.0f + tw + (has_icon ? isz + igap : 0.0f);
    const ImVec2 a(std::round(anchor.x - w * pivot.x), std::round(anchor.y - h * pivot.y));
    const ImVec2 b(a.x + w, a.y + h);
    HudPane(dl, a, b, alpha, &tone);
    float x = a.x + padx;
    if (has_icon) {
        uk::draw::IconGlyph(dl, ImVec2(x, a.y + (h - isz) * 0.5f), isz, icon, uk::MulAlpha(tone.fg, alpha));
        x += isz + igap;
    }
    dl->AddText(font, font->FontSize, ImVec2(x, std::round(a.y + (h - font->FontSize) * 0.5f)),
                uk::MulAlpha(text_col, alpha), text);
}

uint64_t SteadyNowMs() {
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now().time_since_epoch())
                  .count();
    uint64_t u = (ms > 0) ? uint64_t(ms) : 1ull;
    return (u == UINT64_MAX) ? (UINT64_MAX - 1ull) : u;
}

bool IsAutomationCliArg(std::string_view arg) {
    return arg.rfind("--capture-", 0) == 0 || arg == "--replay" || arg.rfind("--replay=", 0) == 0 ||
           arg.rfind("--replay-", 0) == 0 || arg.rfind("--record-input", 0) == 0 ||
           arg.rfind("--state-log", 0) == 0 || arg == "--open-settings" || arg == "--open-cheats" ||
           arg.rfind("--settings-tab", 0) == 0;
}

bool CheckSuppressWarmupToastCliOrEnv() {
#ifdef _WIN32
    static constexpr const wchar_t* kEnvVars[] = {
        L"XBE_OPEN_SETTINGS",    L"XBE_OPEN_CHEATS",      L"XBE_SETTINGS_TAB", L"XBE_CAPTURE_UI_BMP",
        L"XBE_CAPTURE_DIR",      L"XBE_AUTOTEST_OUT_DIR", L"XBE_AUTOTEST_SCRIPT", L"XBE_INPUT_RECORD",
        L"XBE_INPUT_REPLAY",     L"XBE_STATE_LOG",
    };
    for (const wchar_t* name : kEnvVars) {
        if (const wchar_t* v = _wgetenv(name); v && *v && std::wcscmp(v, L"0") != 0) return true;
    }
    const wchar_t* cmd = GetCommandLineW();
    if (!cmd) return false;
    const wchar_t* p = cmd;
    bool first = true;
    while (*p) {
        while (*p && std::iswspace(*p)) ++p;
        if (!*p) break;
        std::string tok;
        bool q = false;
        while (*p && (q || !std::iswspace(*p))) {
            if (*p == L'"') q = !q;
            else tok.push_back((*p < 0x80) ? char(*p) : '?');
            ++p;
        }
        if (!first && IsAutomationCliArg(tok)) return true;
        first = false;
    }
    return false;
#else
    static constexpr const char* kEnvVars[] = {
        "XBE_OPEN_SETTINGS",    "XBE_OPEN_CHEATS",      "XBE_SETTINGS_TAB", "XBE_CAPTURE_UI_BMP",
        "XBE_CAPTURE_DIR",      "XBE_AUTOTEST_OUT_DIR", "XBE_AUTOTEST_SCRIPT", "XBE_INPUT_RECORD",
        "XBE_INPUT_REPLAY",     "XBE_STATE_LOG",
    };
    for (const char* name : kEnvVars) {
        if (const char* v = std::getenv(name); v && *v && std::strcmp(v, "0") != 0) return true;
    }
    std::ifstream f("/proc/self/cmdline", std::ios::binary);
    if (!f) return false;
    std::string raw((std::istreambuf_iterator<char>(f)), {});
    size_t pos = 0;
    bool first = true;
    while (pos < raw.size()) {
        size_t nul = raw.find('\0', pos);
        if (nul == std::string::npos) nul = raw.size();
        std::string_view arg(raw.data() + pos, nul - pos);
        if (!first && IsAutomationCliArg(arg)) return true;
        first = false;
        pos = nul + 1;
    }
    return false;
#endif
}

bool ShouldShowShaderWarmupToast(gpu::CacheStats* out_cs, float* out_alpha) {
    uint64_t start_ms = g_warmup_toast_start_ms.load(std::memory_order_relaxed);
    if (start_ms == UINT64_MAX) return false;

    if (g_suppress_warmup_toast.load(std::memory_order_relaxed) || app::IsReplayOrAutotestActive() ||
        input::AutotestActive() || mkb::IsAutotestActive() || input_rec::IsReplayActive() ||
        input_rec::IsRecordActive()) {
        g_warmup_toast_start_ms.store(UINT64_MAX, std::memory_order_relaxed);
        return false;
    }

    gpu::CacheStats cs{};
    bool have_cs = false;
    if (start_ms == 0) {
        cs = gpu::GetCacheStats();
        have_cs = true;
        if (!cs.enabled) {
            g_warmup_toast_start_ms.store(UINT64_MAX, std::memory_order_relaxed);
            return false;
        }
        if (!cs.aot_ready) return false;
        if (cs.shaders == 0 && cs.psos == 0 && cs.aot_compiled_shaders == 0 && cs.aot_built_psos == 0) {
            g_warmup_toast_start_ms.store(UINT64_MAX, std::memory_order_relaxed);
            return false;
        }
        uint64_t now_init = SteadyNowMs();
        uint64_t expected = 0;
        if (g_warmup_toast_start_ms.compare_exchange_strong(expected, now_init, std::memory_order_relaxed)) {
            start_ms = now_init;
        } else {
            start_ms = expected;
            if (start_ms == UINT64_MAX) return false;
        }
    }

    const uint64_t now_ms = SteadyNowMs();
    const uint64_t age_ms = (now_ms >= start_ms) ? (now_ms - start_ms) : 0ull;
    constexpr uint64_t kShowDurationMs = 3500;
    constexpr uint64_t kFadeStartMs = 2750;
    if (age_ms >= kShowDurationMs) {
        g_warmup_toast_start_ms.store(UINT64_MAX, std::memory_order_relaxed);
        return false;
    }
    const float alpha =
        (age_ms <= kFadeStartMs)
            ? 1.0f
            : std::clamp(float(kShowDurationMs - age_ms) / float(kShowDurationMs - kFadeStartMs), 0.0f, 1.0f);
    if (alpha <= 0.02f) {
        g_warmup_toast_start_ms.store(UINT64_MAX, std::memory_order_relaxed);
        return false;
    }

    if (out_cs) *out_cs = have_cs ? cs : gpu::GetCacheStats();
    if (out_alpha) *out_alpha = alpha;
    return true;
}

// Bottom-right, success tone.
void DrawShaderWarmupToast(const gpu::CacheStats& cs, float alpha) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) return;
    char text[160];
    if (cs.aot_compiled_shaders > 0) {
        std::snprintf(text, sizeof(text), "Shader Cache Ready: %u compiled | %u Shaders, %u PSOs (%.0f ms)",
                      cs.aot_compiled_shaders, cs.shaders, cs.psos, double(cs.aot_ms));
    } else if (cs.aot_built_psos > 0) {
        std::snprintf(text, sizeof(text), "Shader Cache Ready: %u PSOs built | %u Shaders, %u PSOs (%.0f ms)",
                      cs.aot_built_psos, cs.shaders, cs.psos, double(cs.aot_ms));
    } else {
        std::snprintf(text, sizeof(text), "Shader Cache Loaded: %u Shaders | %u PSOs (%.0f ms)", cs.shaders, cs.psos,
                      double(cs.aot_ms));
    }
    HudMessage(ImVec2(io.DisplaySize.x - 16.0f, io.DisplaySize.y - 16.0f), ImVec2(1.0f, 1.0f), uk::T().good,
               uk::Icon::Success, uk::FontBody(), uk::T().text_primary, text, alpha);
}

bool HasMockUpdateEnv() {
#ifdef _WIN32
    const wchar_t* allow = _wgetenv(L"PSIOPS_ALLOW_UPDATE_MOCK");
    if (!allow || std::wcscmp(allow, L"1") != 0) return false;
    const wchar_t* v = _wgetenv(L"PSIOPS_UPDATE_MOCK_JSON");
    if (!v) return false;
    while (*v && std::iswspace(*v)) ++v;
    return *v != L'\0';
#else
    const char* allow = std::getenv("PSIOPS_ALLOW_UPDATE_MOCK");
    if (!allow || std::strcmp(allow, "1") != 0) return false;
    const char* v = std::getenv("PSIOPS_UPDATE_MOCK_JSON");
    if (!v) return false;
    while (*v && std::isspace(static_cast<unsigned char>(*v))) ++v;
    return *v != '\0';
#endif
}

std::mutex g_update_toast_lock;
std::string g_update_toast_tag;
uint64_t g_update_toast_start_ms = 0;
bool g_update_toast_dismissed = false;

bool ShouldShowUpdateAvailableToast(psiops::UpdateStatusSnapshot* out_snap, float* out_alpha) {
    if (g_suppress_warmup_toast.load(std::memory_order_relaxed) || app::IsReplayOrAutotestActive() ||
        input::AutotestActive() || mkb::IsAutotestActive() || input_rec::IsReplayActive() ||
        input_rec::IsRecordActive()) {
        return false;
    }

    psiops::UpdateStatusSnapshot snap = psiops::GetUpdateSnapshot();
    if (snap.state != psiops::UpdateState::UpdateAvailable || snap.manual_check || snap.latest_tag.empty()) {
        return false;
    }
    const std::string& dismissed_tag = ui_common::GetUpdatePrefs().dismissed_update_tag;
    if (!dismissed_tag.empty() && snap.latest_tag == dismissed_tag) return false;

    const bool overlay_open = mkb::IsOverlayOpen();
    const uint64_t now_ms = SteadyNowMs();
    uint64_t start_ms = 0;
    {
        std::lock_guard<std::mutex> lk(g_update_toast_lock);
        if (g_update_toast_tag != snap.latest_tag) {
            g_update_toast_tag = snap.latest_tag;
            g_update_toast_start_ms = now_ms;
            g_update_toast_dismissed = false;
        }
        if (overlay_open) {
            g_update_toast_dismissed = true;
            return false;
        }
        if (g_update_toast_dismissed) return false;
        start_ms = g_update_toast_start_ms;
    }

    const uint64_t age_ms = (now_ms >= start_ms) ? (now_ms - start_ms) : 0ull;
    constexpr uint64_t kShowDurationMs = 6000;
    constexpr uint64_t kFadeStartMs = 5100;
    if (age_ms >= kShowDurationMs) {
        std::lock_guard<std::mutex> lk(g_update_toast_lock);
        g_update_toast_dismissed = true;
        return false;
    }
    const float alpha =
        (age_ms <= kFadeStartMs)
            ? 1.0f
            : std::clamp(float(kShowDurationMs - age_ms) / float(kShowDurationMs - kFadeStartMs), 0.0f, 1.0f);
    if (alpha <= 0.02f) return false;

    if (out_snap) *out_snap = std::move(snap);
    if (out_alpha) *out_alpha = alpha;
    return true;
}

// Top-right, warning tone.
void DrawUpdateAvailableToast(const psiops::UpdateStatusSnapshot& snap, float alpha) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) return;
    char text[160];
    std::snprintf(text, sizeof(text), "Update %s available - press F1 -> Diagnostics", snap.latest_tag.c_str());
    HudMessage(ImVec2(io.DisplaySize.x - 16.0f, 16.0f), ImVec2(1.0f, 0.0f), uk::T().warn, uk::Icon::Download,
               uk::FontBody(), uk::T().text_primary, text, alpha);
}

void PollInGameUpdateTransitions(OverlayState& st, const psiops::UpdateStatusSnapshot& snap) {
    if (st.upd_manual_pending && snap.state != psiops::UpdateState::Checking &&
        snap.state != psiops::UpdateState::Idle) {
        st.upd_manual_pending = false;
        if (snap.state == psiops::UpdateState::UpToDate) {
            st.diag_status = std::string("Up to date (") + PSIOPS_VERSION_TAG + ")";
        } else if (snap.state == psiops::UpdateState::UpdateAvailable) {
            std::string tag = !snap.latest_tag.empty() ? snap.latest_tag : ("v" + snap.latest_version);
            st.diag_status = "Update available: " + tag;
        } else if (snap.state == psiops::UpdateState::Error) {
            st.diag_status = snap.status_message.empty()
                                 ? "Update check failed (network error)."
                                 : ui_common::SanitizeUiText(snap.status_message, true, 140);
        }
    } else if (st.prev_upd_state == psiops::UpdateState::Downloading &&
               snap.state != psiops::UpdateState::Downloading) {
        if (snap.state == psiops::UpdateState::ReadyToRestart) {
            st.diag_status =
                "Update " + snap.latest_tag +
                " staged! Save your game progress first, then click 'Save & Exit to Update'.";
        } else if (snap.state == psiops::UpdateState::Error) {
            st.diag_status = snap.status_message.empty()
                                 ? "Self-update download/staging failed."
                                 : ui_common::SanitizeUiText(snap.status_message, true, 140);
        }
    }
    st.prev_upd_state = snap.state;
}

int ParseSettingsTabToken(std::string_view raw) {
    if (raw.empty()) return -1;
    std::string low;
    low.reserve(raw.size());
    bool all_digits = true;
    for (char c : raw) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isdigit(uc)) all_digits = false;
        low.push_back(static_cast<char>(std::tolower(uc)));
    }
    if (all_digits) {
        return std::clamp(std::atoi(low.c_str()), 0, kSettingsTabCount - 1);
    }
    if (low == "upscaling" || low == "graphics") return 0;
    if (low == "display" || low == "gpu") return 1;
    if (low == "audio") return 2;
    if (low == "controls" || low == "input") return kTabControls;
    if (low == "diagnostics" || low == "tools") return kTabDiagnostics;
    if (low == "cheats" || low == "cheat" || low == "trainer") return kTabCheats;
    return -1;
}

void ApplyStartupOverlayCliAndEnv(OverlayState& st) {
    bool open_overlay = false;
    int req_tab = -1;
#ifdef _WIN32
    if (const wchar_t* v = _wgetenv(L"XBE_OPEN_SETTINGS"); v && *v && std::wcscmp(v, L"0") != 0) {
        open_overlay = true;
    }
    if (const wchar_t* v = _wgetenv(L"XBE_OPEN_CHEATS"); v && *v && std::wcscmp(v, L"0") != 0) {
        open_overlay = true;
        req_tab = kTabCheats;
    }
    if (const wchar_t* v = _wgetenv(L"XBE_SETTINGS_TAB"); v && *v) {
        int parsed = ParseSettingsTabToken(ui_common::WideToUtf8Str(v));
        if (parsed >= 0) req_tab = parsed;
    }
#else
    if (const char* v = std::getenv("XBE_OPEN_SETTINGS"); v && *v && std::strcmp(v, "0") != 0) {
        open_overlay = true;
    }
    if (const char* v = std::getenv("XBE_OPEN_CHEATS"); v && *v && std::strcmp(v, "0") != 0) {
        open_overlay = true;
        req_tab = kTabCheats;
    }
    if (const char* v = std::getenv("XBE_SETTINGS_TAB"); v && *v) {
        int parsed = ParseSettingsTabToken(v);
        if (parsed >= 0) req_tab = parsed;
    }
#endif
    const std::vector<std::string> args = ui_common::GetProcessArgsUtf8();
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--open-settings") {
            open_overlay = true;
        } else if (a == "--open-cheats") {
            open_overlay = true;
            req_tab = kTabCheats;
        } else if (a == "--settings-tab" && i + 1 < args.size()) {
            int parsed = ParseSettingsTabToken(args[++i]);
            if (parsed >= 0) {
                req_tab = parsed;
                open_overlay = true;
            }
        } else if (a.rfind("--settings-tab=", 0) == 0) {
            int parsed = ParseSettingsTabToken(std::string_view(a).substr(15));
            if (parsed >= 0) {
                req_tab = parsed;
                open_overlay = true;
            }
        }
    }
    if (req_tab >= 0) {
        st.active_tab = req_tab;
    }
    if (open_overlay) {
        mkb::SetOverlayOpen(true);
    }
}

void ToggleOrSwitchCheatsOverlay(OverlayState& st) {
    const bool open_now = mkb::IsOverlayOpen();
    if (!open_now) {
        mkb::CancelRebind();
        st.active_tab = kTabCheats;
        mkb::SetOverlayOpen(true);
    } else if (st.active_tab == kTabCheats) {
        mkb::CancelRebind();
        mkb::SetOverlayOpen(false);
    } else {
        mkb::CancelRebind();
        st.active_tab = kTabCheats;
    }
}

void PollF2QuickCheatsHotkey(OverlayState& st) {
    if (app::IsReplayOrAutotestActive() || input::AutotestActive() || mkb::IsAutotestActive() ||
        input_rec::IsReplayActive() || input_rec::IsRecordActive()) {
        st.f2_prev_down = false;
        return;
    }
    bool down = false;
#ifdef _WIN32
    if (HWND fg = GetForegroundWindow()) {
        DWORD fg_pid = 0;
        GetWindowThreadProcessId(fg, &fg_pid);
        if (fg_pid == GetCurrentProcessId() && !IsIconic(fg)) {
            down = (GetAsyncKeyState(VK_F2) & 0x8000) != 0;
        }
    }
#else
    if (SDL_GetKeyboardFocus() != nullptr) {
        int num_keys = 0;
        const bool* ks = SDL_GetKeyboardState(&num_keys);
        if (ks && int(SDL_SCANCODE_F2) < num_keys) {
            down = ks[SDL_SCANCODE_F2];
        }
    }
#endif
    const bool rising = down && !st.f2_prev_down;
    st.f2_prev_down = down;
    if (rising && !mkb::IsRebinding()) {
        ToggleOrSwitchCheatsOverlay(st);
    }
}

bool ShouldShowActiveCheatsHud(uint32_t* out_count) {
    if (!ui_common::GetUpdatePrefs().show_cheats_hud) return false;
    if (g_suppress_warmup_toast.load(std::memory_order_relaxed) || app::IsReplayOrAutotestActive() ||
        input::AutotestActive() || mkb::IsAutotestActive() || input_rec::IsReplayActive() ||
        input_rec::IsRecordActive()) {
        return false;
    }
    const uint32_t active_cnt = psiops::cheats::GetActiveToggleCount();
    if (active_cnt == 0) return false;
    if (out_count) *out_count = active_cnt;
    return true;
}

// Bottom-left pill, warning tone.
void DrawActiveCheatsHud(uint32_t active_cnt) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) return;
    char text[48];
    std::snprintf(text, sizeof(text), "CHEATS ACTIVE (%u)", active_cnt);
    HudMessage(ImVec2(14.0f, io.DisplaySize.y - 14.0f), ImVec2(0.0f, 1.0f), uk::T().warn, uk::Icon::Lightning,
               uk::FontCaptionStrong(), uk::T().warn.fg, text, 1.0f);
}

// Top-left performance strip: FPS | frame time | upscaler | render -> display | input device | F1 / F2 hints.
void DrawLiveHud(double fps) {
    gpu::UpscalerStatus ust = gpu::GetUpscalerStatus();
    const app::Settings& s = app::Get();
    double ms = (fps > 0.1) ? (1000.0 / fps) : 0.0;
    const char* up_name =
        !ust.active_label.empty() ? ust.active_label.c_str() : upscale::ModeShortName(s.upscaler);
    uint32_t rw = ust.render_w ? ust.render_w : 640u;
    uint32_t rh = ust.render_h ? ust.render_h : 480u;
    uint32_t dw = ust.vp_w ? ust.vp_w : (ust.bb_w ? ust.bb_w : 1280u);
    uint32_t dh = ust.vp_h ? ust.vp_h : (ust.bb_h ? ust.bb_h : 720u);
    const char* dev_str = (mkb::GetActiveDevice() == mkb::ActiveDevice::Controller) ? "Gamepad" : "M&K";

    char fps_s[32], ms_s[32], res_s[64];
    std::snprintf(fps_s, sizeof(fps_s), "%.1f FPS", fps);
    std::snprintf(ms_s, sizeof(ms_s), "%.1f ms", ms);
    std::snprintf(res_s, sizeof(res_s), "%ux%u -> %ux%u", rw, rh, dw, dh);
    const char* const values[4] = {ms_s, up_name, res_s, dev_str};

    const uk::Theme& t = uk::T();
    ImFont* fs = uk::FontStrong();
    ImFont* fb = uk::FontBody();
    ImFont* fc = uk::FontCaption();
    const float padx = Dp(10), gap = Dp(10), h = Dp(28), cap_gap = Dp(5), hint_gap = Dp(10);
    const float div_w = 1.0f;

    // Measure.
    float w = padx + std::ceil(TextSizeA(fs, fps_s).x);
    for (const char* v : values) w += gap + div_w + gap + std::ceil(TextSizeA(fb, v).x);
    w += gap + div_w + gap + HudKeyCapWidth("F1") + cap_gap + std::ceil(TextSizeA(fc, "Settings").x) + hint_gap +
         HudKeyCapWidth("F2") + cap_gap + std::ceil(TextSizeA(fc, "Cheats").x) + padx;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 a(14.0f, 14.0f), b(a.x + w, a.y + h);
    HudPane(dl, a, b, 1.0f, nullptr);
    auto text_y = [&](ImFont* f) { return std::round(a.y + (h - f->FontSize) * 0.5f); };
    auto divider = [&](float x) {
        dl->AddRectFilled(ImVec2(x, a.y + Dp(7)), ImVec2(x + div_w, b.y - Dp(7)), t.border_strong);
    };

    float x = a.x + padx;
    dl->AddText(fs, fs->FontSize, ImVec2(x, text_y(fs)), t.accent_bright, fps_s);
    x += std::ceil(TextSizeA(fs, fps_s).x);
    for (const char* v : values) {
        x += gap;
        divider(x);
        x += div_w + gap;
        dl->AddText(fb, fb->FontSize, ImVec2(x, text_y(fb)), t.text_primary, v);
        x += std::ceil(TextSizeA(fb, v).x);
    }
    x += gap;
    divider(x);
    x += div_w + gap;
    const float cap_y = std::round(a.y + (h - Dp(18)) * 0.5f);
    const char* const hints[2][2] = {{"F1", "Settings"}, {"F2", "Cheats"}};
    for (int i = 0; i < 2; ++i) {
        if (i > 0) x += hint_gap;
        HudKeyCap(dl, ImVec2(x, cap_y), hints[i][0], 1.0f);
        x += HudKeyCapWidth(hints[i][0]) + cap_gap;
        dl->AddText(fc, fc->FontSize, ImVec2(x, text_y(fc)), t.text_secondary, hints[i][1]);
        x += std::ceil(TextSizeA(fc, hints[i][1]).x);
    }
}

// ---- Overlay window pieces ------------------------------------------------------------------------------------

// Same tabs and order as before; text-only segments like the launcher's tab strip.
const uk::NavItem kTabs[kSettingsTabCount] = {
    {"Upscaling"}, {"Display"}, {"Audio"}, {"Controls"}, {"Diagnostics"}, {"Cheats"},
};

// Overlay-only rows (not part of the launcher's search tables).
const uk::SettingMeta kShaderCacheRow = {"overlay.shader_cache", "Shaders and pipelines", nullptr, nullptr, false};
const uk::SettingMeta kShaderBootRow = {"overlay.shader_boot", "Boot pre-compile", nullptr, nullptr, false};
const uk::SettingMeta kShaderRebuildRow = {"overlay.shader_rebuild", "Rebuild on next launch", nullptr, nullptr, false};

// Chip followed by a badge on one control line, both centred on the control height.
void ChipAndBadge(const char* chip, const char* badge, uk::Severity sev) {
    const float y0 = ImGui::GetCursorPosY();
    const float ch = Dp(uk::T().control_height);
    ImGui::SetCursorPosY(y0 + std::max(0.0f, std::round((ch - Dp(24)) * 0.5f)));
    uk::Chip(chip);
    if (badge) {
        ImGui::SameLine(0.0f, Dp(8));
        ImGui::SetCursorPosY(y0 + std::max(0.0f, std::round((ch - Dp(20)) * 0.5f)));
        uk::Badge(badge, sev);
    }
}

// The AOT shader / pipeline cache, as a kit card: a summary on Upscaling, the full card with the rebuild action
// on Diagnostics.
void DrawShaderCacheCard(OverlayState& st, bool with_rebuild) {
    if (!uk::BeginCard("##ov_shader_cache", "Shader cache")) return;
    const gpu::CacheStats cs = gpu::GetCacheStats();
    char counts[96];
    std::snprintf(counts, sizeof(counts), "%u compiled shaders, %u cached PSOs", cs.shaders, cs.psos);
    const char* badge = "Standby";
    uk::Severity sev = uk::Severity::Neutral;
    if (cs.rebuild_pending) {
        badge = "Rebuild scheduled";
        sev = uk::Severity::Warning;
    } else if (cs.aot_ready) {
        badge = "AOT ready";
        sev = uk::Severity::Success;
    }
    uk::BeginSettingRow(kShaderCacheRow);
    ChipAndBadge(counts, badge, sev);
    uk::EndSettingRow();

    char boot[96];
    if (with_rebuild) {
        std::snprintf(boot, sizeof(boot), "%.1f ms at boot, %.2f MB on disk", double(cs.aot_ms),
                      double(cs.disk_bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(boot, sizeof(boot), "%.1f ms at boot", double(cs.aot_ms));
    }
    uk::BeginSettingRow(kShaderBootRow);
    ChipAndBadge(boot, nullptr, uk::Severity::Neutral);
    uk::EndSettingRow();

    if (with_rebuild) {
        uk::BeginSettingRow(kShaderRebuildRow);
        if (uk::Button("Rebuild", uk::ButtonKind::Secondary, ImVec2(0, 0), uk::Icon::Refresh)) {
            gpu::ScheduleCacheRebuildOnNextLaunch();
            st.diag_status = "Shader & PSO cache reset scheduled. Full AOT pre-compilation will run on next launch.";
        }
        uk::EndSettingRow();
    }
    uk::EndCard();
}

// Title bar: brand title, em dash, active tab; key hints and the close button on the right. Returns true when
// the close button was clicked.
bool DrawOverlayHeader(int active_tab) {
    const uk::Theme& t = uk::T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o(std::round(ImGui::GetCursorScreenPos().x), std::round(ImGui::GetCursorScreenPos().y));
    const float avail = ImGui::GetContentRegionAvail().x;
    const float h = Dp(t.titlebar_height);

    // Close button: pointer only (F1, F2 on Cheats, BACK+L3 and Resume close it too), so gamepad focus never starts on it.
    const float side = Dp(t.control_height);
    const float close_x = o.x + avail - side;
    ImGui::SetCursorScreenPos(ImVec2(close_x, o.y + std::round((h - side) * 0.5f)));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    const bool close = uk::IconButton("##ov_close", uk::Icon::Close, "Resume game (F1)");
    ImGui::PopItemFlag();

    static const uk::Hint kHints[] = {{"F1", "Resume"}, {"F2", "Cheats"}, {"LB RB", "Tabs"}};
    const ImVec2 hs = uk::HintBarSize(kHints, 3, uk::PadStyle::Xbox);
    const float hints_x = close_x - Dp(12) - hs.x;
    const float title_x = o.x + Dp(4);
    const bool show_hints = hints_x > title_x + Dp(220);
    if (show_hints) {
        ImGui::SetCursorScreenPos(ImVec2(std::round(hints_x), o.y + std::round((h - hs.y) * 0.5f)));
        uk::HintBar(kHints, 3, uk::PadStyle::Xbox);
    }

    // Title, clipped to the room left of the hints.
    float max_x = (show_hints ? hints_x : close_x) - Dp(16);
    ImFont* fs = uk::FontStrong();
    ImFont* fb = uk::FontBody();
    ImFont* fc = uk::FontCaption();
    const float ty = std::round(o.y + (h - fs->FontSize) * 0.5f);
    float x = title_x;
    const char* brand = "Psi-Ops: The Mindgate Conspiracy";
    const float bw = std::ceil(TextSizeA(fs, brand).x);
    uk::draw::TextEllipsis(dl, fs, fs->FontSize, ImVec2(x, ty), t.text_primary, brand, std::max(1.0f, max_x - x));
    x += bw + Dp(8);
    const char* dash = fb->FindGlyphNoFallback(ImWchar(0x2014)) ? "\xE2\x80\x94" : "-";
    const char* page = kTabs[std::clamp(active_tab, 0, kSettingsTabCount - 1)].label;
    const float dw = std::ceil(TextSizeA(fb, dash).x);
    const float pw = std::ceil(TextSizeA(fb, page).x);
    if (x + dw + Dp(8) + pw <= max_x) {
        dl->AddText(fb, fb->FontSize, ImVec2(x, ty), t.text_tertiary, dash);
        x += dw + Dp(8);
        dl->AddText(fb, fb->FontSize, ImVec2(x, ty), t.text_secondary, page);
        x += pw + Dp(10);
        const char* ver = "v" PSIOPS_VERSION_STR;
        const float vw = std::ceil(TextSizeA(fc, ver).x);
        if (x + vw <= max_x) {
            dl->AddText(fc, fc->FontSize, ImVec2(x, std::round(o.y + (h - fc->FontSize) * 0.5f) + Dp(1)),
                        t.text_tertiary, ver);
        }
    }

    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(avail, h));
    return close;
}

// Slim status bar: HUD switch, status line, Quit and Resume. Returns 1 for Resume, 2 for Quit, 0 otherwise.
int DrawOverlayFooter(OverlayState& st, const char* status, uk::Severity sev) {
    const uk::Theme& t = uk::T();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o(std::round(ImGui::GetCursorScreenPos().x), std::round(ImGui::GetCursorScreenPos().y));
    const float avail = ImGui::GetContentRegionAvail().x;
    const float h = Dp(t.control_height);
    ImFont* fb = uk::FontBody();
    ImFont* fs = uk::FontStrong();
    int result = 0;

    // Right: Quit to desktop (subtle) and Resume game (primary), measured like ui_kit::Button.
    auto button_w = [&](const char* label) {
        return std::ceil(2.0f * Dp(10) + TextSizeA(fs, label).x + (uk::F().has_icons ? Dp(16) + Dp(8) : 0.0f));
    };
    const char* resume = "Resume game";
    const char* quit = "Quit to desktop";
    const float rw = button_w(resume), qw = button_w(quit);
    const float resume_x = o.x + avail - rw;
    const float quit_x = resume_x - Dp(8) - qw;
    ImGui::SetCursorScreenPos(ImVec2(quit_x, o.y));
    if (uk::Button(quit, uk::ButtonKind::Subtle, ImVec2(qw, h), uk::Icon::Exit)) result = 2;
    ImGui::SetCursorScreenPos(ImVec2(resume_x, o.y));
    if (uk::Button(resume, uk::ButtonKind::Primary, ImVec2(rw, h), uk::Icon::Play)) result = 1;

    // Left: Performance HUD switch with its label.
    ImGui::SetCursorScreenPos(ImVec2(o.x + Dp(4), o.y + std::round((h - Dp(22)) * 0.5f)));
    if (uk::Toggle("##ov_hud", &st.show_hud)) {
        g_show_hud.store(st.show_hud, std::memory_order_relaxed);
    }
    float x = ImGui::GetItemRectMax().x + Dp(8);
    const float ty = std::round(o.y + (h - fb->FontSize) * 0.5f);
    const char* hud_label = "Performance HUD";
    dl->AddText(fb, fb->FontSize, ImVec2(x, ty), t.text_secondary, hud_label);
    x += std::ceil(TextSizeA(fb, hud_label).x) + Dp(12);

    // Status line between the HUD switch and the buttons: a tone dot and the text, clipped with an ellipsis.
    const float max_w = quit_x - Dp(12) - x;
    if (status && *status && max_w > Dp(60)) {
        dl->AddRectFilled(ImVec2(x, o.y + Dp(7)), ImVec2(x + 1.0f, o.y + h - Dp(7)), t.border_strong);
        x += Dp(12);
        const float rr = Dp(3.5f);
        const ImU32 dot = sev == uk::Severity::Neutral   ? t.text_tertiary
                          : sev == uk::Severity::Success ? t.good.fg
                          : sev == uk::Severity::Warning ? t.warn.fg
                          : sev == uk::Severity::Error   ? t.bad.fg
                                                         : t.info.fg;
        dl->AddCircleFilled(ImVec2(x + rr, o.y + h * 0.5f), rr, dot, 12);
        x += 2.0f * rr + Dp(7);
        uk::draw::TextEllipsis(dl, fb, fb->FontSize, ImVec2(x, ty), t.text_secondary, status,
                               std::max(1.0f, quit_x - Dp(12) - x));
    }

    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(avail, h));
    return result;
}

uk::Severity StatusSeverity(const std::string& s) {
    std::string low(s);
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (low.find("fail") != std::string::npos || low.find("error") != std::string::npos ||
        low.find("could not") != std::string::npos) {
        return uk::Severity::Error;
    }
    return uk::Severity::Success;
}

// Runs once-per-frame hotkey polling and pending guest->host save latching, debounced so repeated
// HasVisibleUi() queries within the same present frame remain side-effect-free.
void PollOverlayFrameSideEffects(OverlayState& st) {
    const auto now_us_raw =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count();
    const uint64_t now_us = (now_us_raw > 0) ? uint64_t(now_us_raw) : 1ull;
    const uint64_t prev_us = g_last_frame_poll_us.load(std::memory_order_relaxed);
    if (prev_us != 0 && now_us >= prev_us && (now_us - prev_us) < 250ull) {
        return;
    }
    g_last_frame_poll_us.store(now_us, std::memory_order_relaxed);

    if (st.initialized) {
        PollF2QuickCheatsHotkey(st);
    }
    const bool guest_save = psiops::guest_settings::ConsumePendingHostSaveRequest();
    const bool cheats_save = psiops::cheats::ConsumePendingHostSaveRequest();
    const bool mkb_save = mkb::ConsumePendingHostSaveRequest();
    if (guest_save || cheats_save || mkb_save) {
        g_deferred_guest_save.store(true, std::memory_order_release);
    }
}

bool IsAnyUiElementVisible() {
    return mkb::IsOverlayOpen() || g_show_hud.load(std::memory_order_relaxed) ||
           g_deferred_guest_save.load(std::memory_order_acquire) || ShouldShowActiveCheatsHud(nullptr) ||
           ShouldShowShaderWarmupToast(nullptr, nullptr) || ShouldShowUpdateAvailableToast(nullptr, nullptr);
}

}  // namespace

void LoadOverlayFonts() {
    static bool attempted = false;
    if (attempted) return;  // the window hook runs again when the window is reopened; the atlas stays as built
    attempted = true;
    if (!ImGui::GetCurrentContext()) return;
    std::lock_guard<std::recursive_mutex> lock(app::UiLock());
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    // The GPU backends build and upload the atlas on their first ImGui frame; once that happened (or a font was
    // added by someone else) the atlas is no longer ours to replace.
    if (atlas->IsBuilt() || atlas->TexID != ImTextureID{} || atlas->Fonts.Size > 0) {
        LOGW("overlay: font atlas already in use; the overlay keeps Dear ImGui's default font");
        return;
    }
    atlas->Clear();
    uk::FontOptions opts;
    opts.display_size = false;  // the overlay never draws the 32 dp face
    if (uk::LoadFonts(atlas, 1.0f, opts, g_fonts)) {
        g_fonts_loaded = true;
        LOGR("overlay: kit fonts loaded into the game UI atlas (icons %s)", g_fonts.has_icons ? "on" : "off");
    } else {
        atlas->Clear();
        atlas->AddFontDefault();
        g_fonts = uk::FontSet{};
        LOGW("overlay: kit fonts could not be decoded; using Dear ImGui's default font");
    }
}

bool HasVisibleUi() {
    PollOverlayFrameSideEffects(St());
    return IsAnyUiElementVisible();
}

void Init() {
    OverlayState& st = St();
    st.probe = upscale::ProbePlugins(false);
    st.gpus = app::EnumerateGpuAdapters();
    st.monitors = app::EnumerateMonitors();
    st.initialized = true;
    g_show_hud.store(st.show_hud, std::memory_order_relaxed);
    const bool suppress_auto = CheckSuppressWarmupToastCliOrEnv();
    g_suppress_warmup_toast.store(suppress_auto, std::memory_order_relaxed);
    {
        // Same clock resolution as the launcher (explicit --launcher-motion / XBE_LAUNCHER_MOTION, else Settled
        // for automation); BeginKitFrame additionally settles it while any capture or autotest is active.
        const launcher_cli::MotionClockChoice m = launcher_cli::EffectiveMotion(
            launcher_cli::ParseFromProcess(), ui_common::GetProcessArgsUtf8(), launcher_cli::ProcessEnv());
        Kit().base_clock = m == launcher_cli::MotionClockChoice::Settled ? uk::motion::Clock::Settled
                           : m == launcher_cli::MotionClockChoice::Fixed ? uk::motion::Clock::FixedStep
                                                                         : uk::motion::Clock::RealTime;
    }
    gpu::SetUiVisibleCallback(HasVisibleUi);
    ApplyStartupOverlayCliAndEnv(st);
    const bool has_mock_upd = HasMockUpdateEnv();
    if ((!suppress_auto && !app::IsReplayOrAutotestActive()) || has_mock_upd) {
        if ((ui_common::GetUpdatePrefs().check_updates_on_startup && psiops::ShouldAutoCheckForUpdates()) ||
            has_mock_upd) {
            if (psiops::GetUpdateSnapshot().state == psiops::UpdateState::Idle) {
                psiops::StartUpdateCheck(false);
            }
        }
    }
    st.prev_upd_state = psiops::GetUpdateSnapshot().state;
}

void OnPadPoll(int port, const input::Pad& pad) {
    if (port != 0) return;
    OverlayState& st = St();
    // Xbox pad bits: bit 5 = BACK (0x20), bit 6 = LTHUMB/L3 (0x40)
    bool chord = ((pad.buttons & 0x0060u) == 0x0060u);
    if (chord && !st.chord_prev) {
        mkb::SetOverlayOpen(!mkb::IsOverlayOpen());
    }
    st.chord_prev = chord;
}

void Draw(double fps) {
    OverlayState& st = St();
    if (!st.initialized) Init();
    g_last_frame_poll_us.store(0, std::memory_order_relaxed);

    const bool deferred_save = g_deferred_guest_save.exchange(false, std::memory_order_acq_rel);
    const bool guest_save = psiops::guest_settings::ConsumePendingHostSaveRequest();
    const bool cheats_save = psiops::cheats::ConsumePendingHostSaveRequest();
    const bool mkb_save = mkb::ConsumePendingHostSaveRequest();
    const bool pending_host_save =
        (deferred_save || guest_save || cheats_save || mkb_save) && !app::IsReplayOrAutotestActive() &&
        !input::AutotestActive() && !mkb::IsAutotestActive() && !input_rec::IsReplayActive() &&
        !input_rec::IsRecordActive();

    BeginKitFrame();
    const uk::Theme& t = uk::T();

    const bool open_now = mkb::IsOverlayOpen();
    if (st.show_hud || open_now) {
        DrawLiveHud(fps);
    }
    uint32_t active_cheats_cnt = 0;
    if (ShouldShowActiveCheatsHud(&active_cheats_cnt)) {
        DrawActiveCheatsHud(active_cheats_cnt);
    }
    gpu::CacheStats warmup_cs{};
    float warmup_alpha = 0.0f;
    if (ShouldShowShaderWarmupToast(&warmup_cs, &warmup_alpha)) {
        DrawShaderWarmupToast(warmup_cs, warmup_alpha);
    }
    psiops::UpdateStatusSnapshot upd_toast_snap{};
    float upd_toast_alpha = 0.0f;
    if (ShouldShowUpdateAvailableToast(&upd_toast_snap, &upd_toast_alpha)) {
        DrawUpdateAvailableToast(upd_toast_snap, upd_toast_alpha);
    }
    if (!open_now) {
        if (pending_host_save) {
            app::Save();
        }
        if (st.was_open) {
            // Overlay just closed (F1 / F2 / BACK+L3 / Resume): don't leave gamepad keys latched in ImGui,
            // and drop any half-finished click-to-rebind capture.
            st.was_open = false;
            ui_common::ReleaseGamepadNavKeys(ImGui::GetIO());
            mkb::CancelRebind();
        }
        return;
    }
    st.was_open = true;

    ImGuiIO& io = ImGui::GetIO();
    ui_common::GamepadNavEvents nav = ui_common::PollGamepadNavToImGui(io);
    // LB/RB tab switching is suspended while a rebind capture is pending on the Controls tab.
    if (mkb::IsRebinding()) nav.tab_prev = nav.tab_next = false;
    if (nav.tab_prev) {
        st.active_tab = (st.active_tab + kSettingsTabCount - 1) % kSettingsTabCount;
    }
    if (nav.tab_next) {
        st.active_tab = (st.active_tab + 1) % kSettingsTabCount;
    }

    ImVec2 ds = io.DisplaySize;
    float w = std::min(ds.x * 0.86f, 880.0f);
    float h = std::min(ds.y * 0.82f, 640.0f);
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);

    bool keep_open = true;
    bool dirty = pending_host_save;
    bool needs_display_apply = false;
    psiops::UpdateStatusSnapshot upd_snap = psiops::GetUpdateSnapshot();
    PollInGameUpdateTransitions(st, upd_snap);

    // The window draws its own glass pane (glass_strong, readable over gameplay) instead of WindowBg.
    const bool sw_tier = (t.tier == uk::RenderTier::Software);
    const float win_rounding = sw_tier ? 0.0f : Dp(t.radius_lg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Dp(12), Dp(8)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, win_rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(Dp(420), Dp(300)));
    constexpr ImGuiWindowFlags kWindowFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                              ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                                              ImGuiWindowFlags_NoScrollWithMouse;
    const bool visible = ImGui::Begin("##PsiOpsLiveSettings", nullptr, kWindowFlags);
    ImGui::PopStyleVar(4);
    if (visible) {
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (sw_tier) {
                dl->Flags &= ~(ImDrawListFlags_AntiAliasedFill | ImDrawListFlags_AntiAliasedLines);
            }
            const ImVec2 wa = ImGui::GetWindowPos();
            const ImVec2 wb(wa.x + ImGui::GetWindowSize().x, wa.y + ImGui::GetWindowSize().y);
            if (sw_tier) {
                uk::draw::Panel(dl, wa, wb, 0.0f, t.glass_strong, t.border_strong, t.surface_base);
            } else {
                const float r = Dp(t.radius_lg);
                dl->PushClipRectFullScreen();
                uk::draw::SoftShadow(dl, wa, wb, r, Dp(18), 0);
                uk::draw::GlassPane(dl, wa, wb, r, uk::draw::Glass::Strong);
                dl->PopClipRect();
            }
        }

        if (DrawOverlayHeader(st.active_tab)) keep_open = false;
        {
            // Hairline under the title bar, edge to edge like the launcher's.
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float y = std::round(ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y * 0.5f);
            const float x0 = ImGui::GetWindowPos().x, x1 = x0 + ImGui::GetWindowSize().x;
            dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x1 - 1.0f, y + 1.0f), t.divider);
        }
        uk::Spacer(1);
        const int clicked = uk::TabStrip("##ov_tabs", kTabs, kSettingsTabCount, st.active_tab);
        if (clicked >= 0) st.active_tab = clicked;
        uk::Spacer(2);

        // Scrolling body. One child per tab so each tab keeps its own scroll position (as the old tab items did).
        const float footer_h = Dp(t.control_height) + Dp(8) + ImGui::GetStyle().ItemSpacing.y;
        const float body_h = std::max(Dp(120), ImGui::GetContentRegionAvail().y - footer_h);
        ImGui::PushID(st.active_tab);
        if (ImGui::BeginChild("OverlayTabBody", ImVec2(0.0f, body_h), ImGuiChildFlags_None,
                              ImGuiWindowFlags_None)) {
            if (sw_tier) {
                ImGui::GetWindowDrawList()->Flags &=
                    ~(ImDrawListFlags_AntiAliasedFill | ImDrawListFlags_AntiAliasedLines);
            }
            const int tab = st.active_tab;
            if (tab == kTabGraphics) {
                ui_common::DrawUpscalingGraphicsPanel(st.probe, true, dirty, needs_display_apply);
                DrawShaderCacheCard(st, false);
            } else if (tab == 1) {
                ui_common::DrawDisplayGpuPanel(st.gpus, st.monitors, true, dirty, needs_display_apply);
            } else if (tab == 2) {
                ui_common::DrawAudioPanel(dirty);
            } else if (tab == kTabControls) {
                // auto_save=false: the overlay's own `if (dirty) app::Save()` below is the single save for this
                // frame; saving inside the panel as well would write settings.toml twice.
                mkb::DrawControlsSettingsPanel(false, &dirty);
                ui_common::DrawInGameControlsOptionsPanel(dirty);
            } else if (tab == kTabDiagnostics) {
                ui_common::DrawUpdatesDiagnosticsSection(
                    upd_snap, false, 1.0f, dirty, st.upd_manual_pending, st.diag_status, [&] {
                        app::Save();
                        dirty = false;
                        if (psiops::ApplyStagedUpdateAndRelaunch()) {
                            app::RequestExit();
                        } else {
                            psiops::UpdateStatusSnapshot err_s = psiops::GetUpdateSnapshot();
                            st.diag_status =
                                err_s.status_message.empty()
                                    ? "Failed to launch staged update helper."
                                    : ui_common::SanitizeUiText(err_s.status_message, true, 140);
                        }
                    });
                ui_common::DrawToolsDiagnosticsPanel(st.probe, true, st.diag_status);
                DrawShaderCacheCard(st, true);
            } else if (tab == kTabCheats) {
                ui_common::DrawCheatsPanel(1.0f, dirty, &st.diag_status);
            }
            uk::Spacer(2);
        }
        ImGui::EndChild();
        ImGui::PopID();
        // A rebind capture only lives while the Controls tab is the one on screen.
        if (st.active_tab != kTabControls) mkb::CancelRebind();

        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float y = std::round(ImGui::GetCursorScreenPos().y);
            const float x0 = ImGui::GetWindowPos().x, x1 = x0 + ImGui::GetWindowSize().x;
            dl->AddRectFilled(ImVec2(x0 + 1.0f, y), ImVec2(x1 - 1.0f, y + 1.0f), t.divider);
            ImGui::Dummy(ImVec2(0.0f, Dp(8) - ImGui::GetStyle().ItemSpacing.y));
        }
        // The status line: the last action result outside Diagnostics (which shows it in its own banner).
        const bool show_action = !st.diag_status.empty() && st.active_tab != kTabDiagnostics;
        const int footer = DrawOverlayFooter(st, show_action ? st.diag_status.c_str() : "Changes save and apply live.",
                                             show_action ? StatusSeverity(st.diag_status) : uk::Severity::Neutral);
        if (footer == 1) keep_open = false;
        if (footer == 2) app::RequestExit();
    }
    ImGui::End();

    if (dirty) {
        app::Save();
    }
    if (needs_display_apply) {
        app::ApplyDisplay();
    }
    if (!keep_open) {
        st.was_open = false;
        ui_common::ReleaseGamepadNavKeys(ImGui::GetIO());
        mkb::CancelRebind();
        mkb::SetOverlayOpen(false);
    }
}

}  // namespace settings_ui
