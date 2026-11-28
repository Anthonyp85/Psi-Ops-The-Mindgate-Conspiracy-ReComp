// SPDX-License-Identifier: GPL-2.0-or-later
// Pre-game launcher entry point. Runs the launcher kit shell through ui_kit::host::Run (Win32 + D3D12 on
// Windows, SDL3 + SDL_Renderer on Linux / Steam Deck) with the Psi-Ops pages from launcher_pages, and owns
// the hand-off to the game: save on Play, Start-release debounce, log markers, and strictly zero
// settings.toml writes on an unconfigured exit, a window close or a capture.

#include "common/launcher_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include "app/app.h"
#include "common/launcher_cli.h"
#include "common/launcher_pages.h"
#include "common/launcher_prefs.h"
#include "common/mkb_input.h"
#include "common/ui_common.h"
#include "common/update_checker.h"
#include "common/version.h"
#include "core/input.h"
#include "core/log.h"
#include "ui_kit/kit.h"
#include "ui_kit/kit_host.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace launcher_ui {

namespace {

namespace fs = std::filesystem;
namespace uk = ui_kit;
namespace lp = launcher_pages;

#ifdef _WIN32
constexpr const char* kPlatform = "Win64";
#else
constexpr const char* kPlatform = "Linux";
#endif

// core/input.h button mask (HeldOnAnyController): 0x0001 UP, 0x0002 DOWN, 0x0004 LEFT, 0x0008 RIGHT,
// 0x0010 START, 0x0020 BACK, 0x0100 LB, 0x0200 RB, 0x1000 A, 0x2000 B, 0x4000 X, 0x8000 Y.
constexpr uint16_t kInputStart = 0x0010u;

uint16_t ToKitPad(uint16_t held) {
    struct Map {
        uint16_t from;
        uint16_t to;
    };
    static constexpr Map kMap[] = {
        {0x0001u, uk::kPadUp},    {0x0002u, uk::kPadDown},  {0x0004u, uk::kPadLeft}, {0x0008u, uk::kPadRight},
        {0x0010u, uk::kPadStart}, {0x0020u, uk::kPadBack},  {0x0100u, uk::kPadL1},   {0x0200u, uk::kPadR1},
        {0x1000u, uk::kPadA},     {0x2000u, uk::kPadB},     {0x4000u, uk::kPadX},    {0x8000u, uk::kPadY},
    };
    uint16_t out = 0;
    for (const Map& m : kMap) {
        if (held & m.from) out = uint16_t(out | m.to);
    }
    return out;
}

// If gamepad Start triggered Play, wait briefly for its release so Start cannot misfire on the game's first
// frame, then re-prime both pad edge detectors (the kit's and the in-game overlay's).
void DebounceStartRelease() {
    if ((input::HeldOnAnyController() & kInputStart) != 0u) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        while ((input::HeldOnAnyController() & kInputStart) != 0u && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    uk::PadReset(ToKitPad(input::HeldOnAnyController()), true);
    ui_common::ResetGamepadNavState(true);
}

#ifndef _WIN32
bool EnvIsOne(const char* name) {
    const char* v = std::getenv(name);
    return v && std::strcmp(v, "1") == 0;
}
#endif

// Window size in dp: 1280 x 800, or the previous 1180 x 740 when 1280 x 800 does not fit the work area.
#ifdef _WIN32
void ChooseWindowSize(const launcher_cli::Options& opts, bool custom_frame, int& w_dp, int& h_dp) {
    w_dp = 1280;
    h_dp = 800;
    if (!opts.capture_bmp.empty()) return;  // captures are always taken at the reference size
    const UINT dpi = GetDpiForSystem();
    const float scale = opts.forced_scale > 0.0f ? opts.forced_scale : std::clamp(float(dpi) / 96.0f, 1.0f, 2.5f);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
    LONG frame_w = 0, frame_h = 0;
    if (!custom_frame) {
        RECT fr{0, 0, 100, 100};
        AdjustWindowRectExForDpi(&fr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0, dpi);
        frame_w = (fr.right - fr.left) - 100;
        frame_h = (fr.bottom - fr.top) - 100;
    }
    const LONG work_w = mi.rcWork.right - mi.rcWork.left - frame_w;
    const LONG work_h = mi.rcWork.bottom - mi.rcWork.top - frame_h;
    if (std::lround(1280.0f * scale) > work_w || std::lround(800.0f * scale) > work_h) {
        w_dp = 1180;
        h_dp = 740;
    }
}
#else
void ChooseWindowSize(const launcher_cli::Options& opts, bool borderless, int& w_dp, int& h_dp) {
    w_dp = 1280;
    h_dp = 800;
    if (!opts.capture_bmp.empty() || borderless) return;
    const app::Mode desk = app::Desktop();
    // Room for the system title bar and a panel when the window is decorated.
    if (desk.width > 0 && desk.height > 0 && (desk.width < 1280 || desk.height < 800 + 64)) {
        w_dp = 1180;
        h_dp = 740;
    }
}
#endif

uk::motion::Clock ToKitClock(launcher_cli::MotionClockChoice c) {
    switch (c) {
        case launcher_cli::MotionClockChoice::Settled: return uk::motion::Clock::Settled;
        case launcher_cli::MotionClockChoice::Fixed: return uk::motion::Clock::FixedStep;
        case launcher_cli::MotionClockChoice::Realtime: break;
    }
    return uk::motion::Clock::RealTime;
}

uk::BackdropBlur ToKitBlur(const std::string& key) {
    if (key == "off") return uk::BackdropBlur::Off;
    if (key == "light") return uk::BackdropBlur::Light;
    return uk::BackdropBlur::Strong;
}

}  // namespace

bool RunLauncher(void* hinstance) {
    const launcher_cli::Options opts = launcher_cli::ParseFromProcess();
    const launcher_cli::MotionClockChoice clock =
        launcher_cli::EffectiveMotion(opts, ui_common::GetProcessArgsUtf8(), launcher_cli::ProcessEnv());
    input::Init();
    ui_common::ResetGamepadNavState(true);
    uk::PadReset(ToKitPad(input::HeldOnAnyController()), true);

    // One-run CLI overrides win over the saved [launcher] preferences; neither is ever written from here.
    const launcher_prefs::Prefs& prefs = launcher_prefs::Get();
    const launcher_cli::LayoutChoice layout =
        opts.layout ? *opts.layout
                    : (prefs.layout == "sidebar" ? launcher_cli::LayoutChoice::Sidebar : launcher_cli::LayoutChoice::Tabs);
    const std::string& accent_id = !opts.accent.empty() ? opts.accent : prefs.accent;
    const ImU32 accent = accent_id.empty() ? 0u : uk::AccentFromId(accent_id.c_str(), 0u);
    const bool reduced_motion = opts.reduced_motion || prefs.reduced_motion;
    const bool backdrop_on = prefs.backdrop != "none";
    const uk::BackdropBlur blur = ToKitBlur(prefs.backdrop_blur);

    const bool capture_mode = !opts.capture_bmp.empty() || !opts.capture_sequence_dir.empty();
    const bool autoplay = opts.autoplay_ms > 0 && opts.capture_bmp.empty() && opts.capture_sequence_dir.empty();

    lp::LauncherState st;
    st.writes_allowed = !capture_mode;
    st.probe = upscale::ProbePlugins(false);
    st.gpus = app::EnumerateGpuAdapters();
    st.monitors = app::EnumerateMonitors();
    st.RefreshDiscStatus();
    if (opts.open_file_browser) st.browser.Open();
    lp::MaybeStartUpdateCheck();
    st.prev_upd_state = psiops::GetUpdateSnapshot().state;

    // Scripted pad input (motion review, tests). A script counts as a connected pad.
    std::vector<uk::PadScriptStep> pad_steps;
    if (!opts.nav_script.empty()) {
        std::string err;
        if (!uk::ParsePadScript(opts.nav_script, pad_steps, &err)) LOGR("launcher: nav script ignored: %s", err.c_str());
    }
    uint32_t script_end = 0;
    for (const uk::PadScriptStep& s : pad_steps) script_end = std::max(script_end, s.frame + s.hold + 2u);
    auto pad_connected = [&pad_steps] { return !pad_steps.empty() || input::GetDeviceInfo(0).connected; };

    const uk::GameBrand& brand = lp::Brand(accent);
    std::vector<uk::PageDesc> pages = lp::BuildPages(st);
    const uk::ShellCallbacks shell_cb = lp::BuildShellCallbacks(st);
    uk::ShellState shell;
    shell.active = std::clamp(opts.initial_page, 0, lp::kPageCount - 1);

#ifdef _WIN32
    const bool custom_frame = !opts.native_frame;
    const bool borderless = false;
#else
    const bool custom_frame = false;
    const app::Mode desk = app::Desktop();
    const bool borderless = EnvIsOne("SteamDeck") || (desk.width == 1280 && desk.height == 800);
#endif

    uk::ShellConfig cfg;
    cfg.brand = &brand;
    cfg.layout = layout == launcher_cli::LayoutChoice::Sidebar ? uk::NavLayout::Sidebar : uk::NavLayout::TopTabs;
    cfg.custom_titlebar = custom_frame;
    cfg.show_window_buttons = custom_frame;
    cfg.allow_play_when_blocked = true;
    cfg.pad_style = uk::PadStyle::Xbox;

    uk::motion::Config mc;
    mc.clock = ToKitClock(clock);
    mc.reduced = reduced_motion;
    uk::motion::Reset();
    uk::motion::Configure(mc);

    uk::host::Config hc;
    hc.title_utf8 = "Psi-Ops: The Mindgate Conspiracy v" PSIOPS_VERSION_STR " - Launcher";
    hc.window_class = "PsiOpsLauncherWnd";
    hc.icon_resource_id = 1;
    ChooseWindowSize(opts,
#ifdef _WIN32
                     custom_frame,
#else
                     borderless,
#endif
                     hc.width_dp, hc.height_dp);
    hc.forced_scale = opts.forced_scale;
    hc.custom_frame = custom_frame;
    hc.borderless = borderless;
#ifdef _WIN32
    hc.resizable = false;  // fixed size, as before; per-monitor DPI changes still rebuild
#else
    hc.resizable = !borderless;
#endif
    hc.capture_bmp = opts.capture_bmp;
    hc.capture_after_frames = 4;
    hc.capture_seq_dir = opts.capture_sequence_dir;
    hc.capture_seq_frames = opts.capture_sequence_dir.empty() ? 0u : uint32_t(std::max(1, opts.capture_frames));
    hc.always_render = autoplay;
    hc.perf_log = opts.perf_log;

    uk::Theme theme;
    uk::FontSet fonts;
    uk::Texture backdrop;
    uint32_t frames_rendered = 0;
    uint16_t idle_mask = 0;
    bool play_ignored_logged = false;

    uk::host::Callbacks hcb;
    hcb.log = [](const char* message) { LOGR("%s", message); };
    hcb.setup = [&](const uk::host::SetupContext& ctx) {
        ctx.io.Fonts->Clear();
        if (!uk::LoadFonts(ctx.io.Fonts, ctx.scale, uk::FontOptions{}, fonts)) {
            ctx.io.Fonts->AddFontDefault();
            fonts = uk::FontSet{};
        }
        uk::SetFonts(&fonts);
        const uk::RenderTier tier = ctx.textures.IsSoftware() ? uk::RenderTier::Software : uk::RenderTier::Gpu;
        theme = uk::BuildTheme(brand, ctx.scale, tier, uk::Density::Comfortable, reduced_motion);
        uk::ApplyToImGuiStyle(theme, ImGui::GetStyle());
        uk::SetTheme(&theme);
        if (!ctx.first) {
            uk::motion::Reset();
            uk::motion::Configure(mc);
        }
        if (backdrop.Valid()) ctx.textures.Destroy(backdrop);
        cfg.backdrop = nullptr;
        cfg.chrome_baked = false;
        if (backdrop_on) {
            const uk::ShellLayout sl = uk::ComputeShellLayout(ctx.size_px, theme, cfg);
            uk::ChromeRect rects[4];
            const int n = uk::ChromeRects(sl, theme, cfg, rects, 4);
            uk::ImageRGBA8 img;
            uk::GenerateBackdrop(brand, theme, int(ctx.size_px.x), int(ctx.size_px.y), blur, img);
            uk::ComposeChrome(img, theme, rects, n);
            if (ctx.textures.Create(img, true, backdrop)) {
                cfg.backdrop = &backdrop;
                cfg.chrome_baked = true;
            } else {
                LOGR("launcher: backdrop texture upload failed; drawing a plain background");
            }
        }
        st.ui_scale = ctx.scale;
    };
    hcb.before_new_frame = [&](ImGuiIO& io) { uk::PadSyncBackendFlag(io, pad_connected()); };
    hcb.frame = [&](const uk::host::Frame& f) -> uk::host::WindowRequest {
        frames_rendered = f.index + 1;
        st.native_window = f.native_window;
        st.ui_scale = f.scale;
        uk::motion::NewFrame(f.delta_s);
        lp::BeginFrame(st);

        ImGuiIO& io = ImGui::GetIO();
        const bool connected = pad_connected();
        uint16_t mask = ToKitPad(input::HeldOnAnyController());
        if (!pad_steps.empty()) mask = uint16_t(mask | uk::PadScriptMask(pad_steps, f.index));
        const uk::PadEvents ev = uk::PadFeed(io, mask, connected);

        uk::ShellInput in;
        in.page_prev = ev.page_prev;
        in.page_next = ev.page_next;
        in.start = ev.start;
        in.back = ev.back;
        in.has_gamepad = connected;
        // LB / RB / Start / quick find are suspended while the file browser or a key-rebind capture is up.
        in.modal_blocking = st.browser.IsOpen() || mkb::IsRebinding();
        const uk::ShellResult r = uk::DrawShell(cfg, pages.data(), int(pages.size()), shell, shell_cb, in);

        // In-app disc image browser: a modal on top of the shell, on an opaque surface over a dimming scrim (the
        // kit's window colour is translucent glass, which would let the page show through).
        const bool browser_open = st.browser.IsOpen();
        if (browser_open) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, theme.overlay_scrim);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::Begin("##launcher_browser_scrim", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoMove);
            ImGui::End();
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor();
            const float glass_a = float((theme.glass_strong >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f;
            ImGui::PushStyleColor(ImGuiCol_WindowBg, uk::Mix(theme.surface_base | IM_COL32_A_MASK,
                                                             theme.glass_strong | IM_COL32_A_MASK, glass_a));
        }
        fs::path picked_iso;
        const bool picked = st.browser.Draw(picked_iso);
        if (browser_open) ImGui::PopStyleColor();
        if (picked) {
            app::Get().iso_path = app::PathToUtf8(picked_iso);
            st.settings_modified = true;
            st.RefreshDiscStatus();
            st.status_banner = "Verified retail disc image selected: " + app::PathToUtf8(picked_iso.filename());
        }

        if (r.play) st.request_play = true;
        if (r.exit) st.request_exit = true;
        if (autoplay && !st.request_play && !st.request_exit && frames_rendered >= 2) {
            const long long elapsed_ms = (long long)(f.elapsed_s * 1000.0);
            if (elapsed_ms >= opts.autoplay_ms) {
                LOGR("launcher: autoplay triggered after %lld ms (%u frames) -> PLAY PSI-OPS", elapsed_ms,
                     frames_rendered);
                st.request_play = true;
            }
        }
        // Captures end as an exit: scripted input may press Play, but it never starts the game or saves.
        if (capture_mode && st.request_play) {
            if (!play_ignored_logged) LOGR("launcher: Play ignored while capturing (frame %u)", frames_rendered);
            play_ignored_logged = true;
            st.request_play = false;
        }

        uk::host::WindowRequest req;
        req.quit = st.request_play || st.request_exit;
        req.minimize = r.minimize;
        req.drag_rect = r.drag_rect;
        req.no_drag_rects = r.no_drag_rects;
        return req;
    };
    hcb.needs_frame = [&] {
        const uint16_t held = ToKitPad(input::HeldOnAnyController());
        const bool changed = held != idle_mask;
        idle_mask = held;
        if (changed || held != 0) return true;
        if (frames_rendered < script_end) return true;
        const psiops::UpdateState us = psiops::GetUpdateSnapshot().state;
        if (us == psiops::UpdateState::Checking || us == psiops::UpdateState::Downloading) return true;
        return autoplay && !st.request_play;
    };
    hcb.pad_connected = pad_connected;
    hcb.on_opened = [&](int w, int h, float scale) {
        LOGR("launcher: opened %s %s window (%dx%d, autoplay_ms=%d)", kPlatform,
#ifdef _WIN32
             "D3D12",
#else
             "SDL3",
#endif
             w, h, opts.autoplay_ms);
        LOGR("launcher: kit shell (scale %.2f, %s layout, motion %s%s)", double(scale),
             launcher_cli::LayoutToKey(layout), launcher_cli::MotionToKey(clock), reduced_motion ? ", reduced" : "");
    };
    hcb.on_captured = [&opts](const fs::path& path, int w, int h, bool ok) {
        const bool sequence = !opts.capture_sequence_dir.empty() && path == opts.capture_sequence_dir;
        LOGR("launcher: captured %s %s %s (%dx%d, %s)", kPlatform, sequence ? "sequence" : "BMP",
             app::PathToUtf8(path).c_str(), w, h, ok ? "ok" : "failed");
    };
    hcb.on_before_teardown = [&](uk::TextureBackend& textures) {
        textures.Destroy(backdrop);
        cfg.backdrop = nullptr;
        cfg.chrome_baked = false;
        uk::PadRelease(ImGui::GetIO());
        mkb::CancelRebind();  // never carry a pending capture into the game window
        st.browser.Close();
    };

    bool closed_by_os = false;
    const uk::host::RunResult rr = uk::host::Run(hc, hcb, hinstance, &closed_by_os);
    uk::SetTheme(nullptr);
    uk::SetFonts(nullptr);
    if (rr == uk::host::RunResult::InitFailed) LOGE("launcher: window or renderer could not be created");

    bool launch_game = false;
    if (rr == uk::host::RunResult::Completed && st.request_play && !closed_by_os) {
        // Play saves pending changes first; an unchanged configuration is never written.
        if (st.settings_modified) lp::SaveSettings(st);
        launch_game = true;
    } else {
        // Exit, window close, capture or init failure: strictly ZERO settings.toml writes.
        psiops::ShutdownUpdateChecker();
    }
    if (launch_game) DebounceStartRelease();
    LOGR("launcher: closed %s launcher (launch_game=%s, frames=%u)", kPlatform, launch_game ? "true" : "false",
         frames_rendered);
    logx::Flush();  // the launcher markers reach the log file even if the game's boot fails afterwards
    return launch_game;
}

}  // namespace launcher_ui
