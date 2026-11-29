// SPDX-License-Identifier: GPL-2.0-or-later
// Pre-game launcher entry point. Runs the launcher kit shell through ui_kit::host::Run (Win32 + D3D12 on
// Windows, SDL3 + SDL_Renderer on Linux / Steam Deck) with the Psi-Ops pages from launcher_pages, and owns
// the hand-off to the game: save on Play, Start-release debounce, log markers, and strictly zero
// settings.toml writes on an unconfigured exit, a window close or a capture. It also builds the launcher's
// look (theme, shell layout, baked backdrop, including a user picture decoded with SDL3) at setup and again
// live whenever the Appearance card changes it.

#include "common/launcher_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>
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

// Interface size. The kit's reference type scale is small for a desktop window, so the launcher draws
// everything (text, rows, controls, paddings) at 110% of the host's scale; a window opened at the default size
// grows by the same factor on Windows, so the layout keeps its room.
constexpr float kUiZoom = 1.1f;
// Smallest window the shell lays out without overlapping the title bar's controls (dp at host scale 1).
constexpr int kMinWindowWDp = 1040;
constexpr int kMinWindowHDp = 620;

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
UINT PrimaryMonitorDpi() {
    UINT dpi = GetDpiForSystem();
    if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        const auto fn =
            reinterpret_cast<GetDpiForMonitorFn>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
        UINT dx = 0, dy = 0;
        const HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        if (fn && SUCCEEDED(fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx != 0) dpi = dx;
        FreeLibrary(shcore);
    }
    return dpi;
}

void ChooseWindowSize(const launcher_cli::Options& opts, bool custom_frame, int& w_dp, int& h_dp) {
    w_dp = 1280;
    h_dp = 800;
    if (opts.window_w_dp > 0 && opts.window_h_dp > 0) {
        w_dp = opts.window_w_dp;
        h_dp = opts.window_h_dp;
        return;
    }
    if (!opts.capture_bmp.empty()) return;  // captures are always taken at the reference size
    const UINT dpi = PrimaryMonitorDpi();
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
    // Preferred: the reference size grown by the interface zoom. Then the reference size, then a smaller one.
    const int zw = int(std::lround(1280.0f * kUiZoom)), zh = int(std::lround(800.0f * kUiZoom));
    if (std::lround(float(zw) * scale) <= work_w && std::lround(float(zh) * scale) <= work_h) {
        w_dp = zw;
        h_dp = zh;
    } else if (std::lround(1280.0f * scale) > work_w || std::lround(800.0f * scale) > work_h) {
        w_dp = 1180;
        h_dp = 740;
    }
}
#else
void ChooseWindowSize(const launcher_cli::Options& opts, bool borderless, int& w_dp, int& h_dp) {
    w_dp = 1280;
    h_dp = 800;
    if (opts.window_w_dp > 0 && opts.window_h_dp > 0) {
        w_dp = opts.window_w_dp;
        h_dp = opts.window_h_dp;
        return;
    }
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

// ---- User picture ----------------------------------------------------------------------------------------------
//
// Decoded with SDL3's built-in loader (BMP and PNG; no video device needed), converted to ImageRGBA8 and
// handed to ui_kit::PrepareUserBackdrop by the caller. Nothing decoded is kept after the bake.

constexpr uint64_t kPictureMaxBytes = 64ull << 20;
constexpr int64_t kPictureMaxSide = 8192;

struct PictureResult {
    bool ok = false;
    std::string badge;   // short status badge text
    std::string reason;  // one sentence for the row description and the status bar
    std::string info;    // "1920 x 1080 PNG"
};

PictureResult PictureFail(const char* badge, const char* reason) {
    PictureResult r;
    r.badge = badge;
    r.reason = reason;
    return r;
}

bool ReadWholeFile(const fs::path& p, uint64_t size, std::vector<uint8_t>& out) {
#ifdef _WIN32
    FILE* f = _wfopen(p.c_str(), L"rb");
#else
    FILE* f = std::fopen(p.c_str(), "rb");
#endif
    if (!f) return false;
    out.resize(size_t(size));
    const size_t got = size > 0 ? std::fread(out.data(), 1, out.size(), f) : 0;
    std::fclose(f);
    return got == out.size();
}

uint32_t Be32(const uint8_t* d) { return (uint32_t(d[0]) << 24) | (uint32_t(d[1]) << 16) | (uint32_t(d[2]) << 8) | d[3]; }
uint32_t Le32(const uint8_t* d) { return uint32_t(d[0]) | (uint32_t(d[1]) << 8) | (uint32_t(d[2]) << 16) | (uint32_t(d[3]) << 24); }
uint32_t Le16(const uint8_t* d) { return uint32_t(d[0]) | (uint32_t(d[1]) << 8); }

enum class PicFormat { Unknown, Png, Bmp, Jpeg, OtherImage };

// Recognises the format and reads the pixel size from the header, before anything is decoded.
PicFormat SniffPicture(const std::vector<uint8_t>& d, int64_t& w, int64_t& h) {
    w = h = 0;
    const size_t n = d.size();
    static const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n >= 8 && std::memcmp(d.data(), kPng, 8) == 0) {
        if (n >= 24) {
            w = int64_t(Be32(&d[16]));
            h = int64_t(Be32(&d[20]));
        }
        return PicFormat::Png;
    }
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') {
        if (n >= 26) {
            const uint32_t dib = Le32(&d[14]);
            if (dib == 12) {
                w = int64_t(Le16(&d[18]));
                h = int64_t(Le16(&d[20]));
            } else {
                w = int64_t(int32_t(Le32(&d[18])));
                h = int64_t(int32_t(Le32(&d[22])));
                if (h < 0) h = -h;  // top-down bitmap
            }
        }
        return PicFormat::Bmp;
    }
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return PicFormat::Jpeg;
    if (n >= 4 && std::memcmp(d.data(), "GIF8", 4) == 0) return PicFormat::OtherImage;
    if (n >= 12 && std::memcmp(d.data(), "RIFF", 4) == 0 && std::memcmp(d.data() + 8, "WEBP", 4) == 0) {
        return PicFormat::OtherImage;
    }
    if (n >= 4 && ((d[0] == 'I' && d[1] == 'I' && d[2] == 42) || (d[0] == 'M' && d[1] == 'M' && d[3] == 42))) {
        return PicFormat::OtherImage;  // TIFF
    }
    return PicFormat::Unknown;
}

// Loads `path` into `out` (opaque: transparent areas are composited over `base`), already scaled down to at
// most twice the cover size of a `win_w` x `win_h` window, so PrepareUserBackdrop's area filter stays fast.
PictureResult LoadPicture(const fs::path& path, int win_w, int win_h, ImU32 base, uk::ImageRGBA8& out) {
    out = uk::ImageRGBA8{};
    std::error_code ec;
    if (!fs::exists(path, ec)) return PictureFail("Not found", "The file was not found.");
    if (!fs::is_regular_file(path, ec)) return PictureFail("Not a file", "This is not a file.");
    const uint64_t size = fs::file_size(path, ec);
    if (ec) return PictureFail("Unreadable", "The file could not be read.");
    if (size > kPictureMaxBytes) return PictureFail("Too large", "The file is larger than 64 MB.");
    if (size < 8) return PictureFail("Damaged", "The file is empty or damaged.");

    std::vector<uint8_t> bytes;
    if (!ReadWholeFile(path, size, bytes)) return PictureFail("Unreadable", "The file could not be read.");
    int64_t pw = 0, ph = 0;
    const PicFormat fmt = SniffPicture(bytes, pw, ph);
    if (fmt == PicFormat::Jpeg) {
        return PictureFail("Not supported", "JPEG is not supported. Save the picture as PNG or BMP.");
    }
    if (fmt == PicFormat::OtherImage) return PictureFail("Not supported", "Only PNG and BMP pictures are supported.");
    if (fmt == PicFormat::Unknown) return PictureFail("Not supported", "This is not a PNG or BMP picture.");
    if (pw <= 0 || ph <= 0) return PictureFail("Damaged", "The picture header is damaged.");
    if (pw > kPictureMaxSide || ph > kPictureMaxSide) {
        return PictureFail("Too large", "The picture is larger than 8192 pixels on a side.");
    }

    SDL_IOStream* io = SDL_IOFromConstMem(bytes.data(), bytes.size());
    SDL_Surface* surf = io ? SDL_LoadSurface_IO(io, true) : nullptr;
    std::vector<uint8_t>().swap(bytes);  // the encoded file is no longer needed
    if (!surf) {
        LOGR("launcher: background picture not decoded: %s", SDL_GetError());
        return PictureFail("Damaged", "The picture could not be decoded. It may be damaged.");
    }
    if (surf->format != SDL_PIXELFORMAT_ABGR8888) {
        SDL_Surface* conv = SDL_ConvertSurface(surf, SDL_PIXELFORMAT_ABGR8888);
        SDL_DestroySurface(surf);
        surf = conv;
        if (!surf) {
            LOGR("launcher: background picture not converted: %s", SDL_GetError());
            return PictureFail("Damaged", "The picture could not be converted.");
        }
    }
    PictureResult r;
    r.info = std::to_string(surf->w) + " x " + std::to_string(surf->h) + (fmt == PicFormat::Png ? " PNG" : " BMP");

    // Larger than twice the cover size: scale down first (bilinear), the kit's area filter does the rest.
    const double cover = std::max(double(std::max(win_w, 1)) / double(surf->w), double(std::max(win_h, 1)) / double(surf->h));
    if (cover < 0.5) {
        const int tw = std::max(1, int(std::ceil(double(surf->w) * cover * 2.0)));
        const int th = std::max(1, int(std::ceil(double(surf->h) * cover * 2.0)));
        if (SDL_Surface* scaled = SDL_ScaleSurface(surf, tw, th, SDL_SCALEMODE_LINEAR)) {
            SDL_DestroySurface(surf);
            surf = scaled;
            if (surf->format != SDL_PIXELFORMAT_ABGR8888) {
                SDL_Surface* conv = SDL_ConvertSurface(surf, SDL_PIXELFORMAT_ABGR8888);
                SDL_DestroySurface(surf);
                surf = conv;
                if (!surf) return PictureFail("Damaged", "The picture could not be converted.");
            }
        }
    }

    // A packed ABGR8888 pixel is A << 24 | B << 16 | G << 8 | R, the same value as an ImageRGBA8 pixel.
    if (SDL_MUSTLOCK(surf) && !SDL_LockSurface(surf)) {
        SDL_DestroySurface(surf);
        return PictureFail("Damaged", "The picture could not be read.");
    }
    out.w = surf->w;
    out.h = surf->h;
    out.px.resize(size_t(out.w) * size_t(out.h));
    const uint32_t br = base & 0xFFu, bg = (base >> 8) & 0xFFu, bb = (base >> 16) & 0xFFu;
    for (int y = 0; y < out.h; ++y) {
        const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(surf->pixels) + size_t(y) * size_t(surf->pitch));
        uint32_t* dst = out.px.data() + size_t(y) * size_t(out.w);
        for (int x = 0; x < out.w; ++x) {
            const uint32_t c = row[x];
            const uint32_t a = c >> 24;
            if (a == 255u) {
                dst[x] = c;
                continue;
            }
            const uint32_t ia = 255u - a;
            const uint32_t rr = ((c & 0xFFu) * a + br * ia + 127u) / 255u;
            const uint32_t gg = (((c >> 8) & 0xFFu) * a + bg * ia + 127u) / 255u;
            const uint32_t bl = (((c >> 16) & 0xFFu) * a + bb * ia + 127u) / 255u;
            dst[x] = rr | (gg << 8) | (bl << 16) | 0xFF000000u;
        }
    }
    if (SDL_MUSTLOCK(surf)) SDL_UnlockSurface(surf);
    SDL_DestroySurface(surf);
    r.ok = true;
    return r;
}

}  // namespace

bool RunLauncher(void* hinstance) {
    const launcher_cli::Options opts = launcher_cli::ParseFromProcess();
    const launcher_cli::MotionClockChoice clock =
        launcher_cli::EffectiveMotion(opts, ui_common::GetProcessArgsUtf8(), launcher_cli::ProcessEnv());
    input::Init();
    ui_common::ResetGamepadNavState(true);
    uk::PadReset(ToKitPad(input::HeldOnAnyController()), true);

    const bool capture_mode = !opts.capture_bmp.empty() || !opts.capture_sequence_dir.empty();
    const bool autoplay = opts.autoplay_ms > 0 && opts.capture_bmp.empty() && opts.capture_sequence_dir.empty();

    lp::LauncherState st;
    st.writes_allowed = !capture_mode;
    st.probe = upscale::ProbePlugins(false);
    st.gpus = app::EnumerateGpuAdapters();
    st.monitors = app::EnumerateMonitors();
    st.RefreshDiscStatus();
    // One-run CLI overrides win over the saved [launcher] preferences until the user changes that row; they
    // are never written by themselves.
    st.look_cli.layout = opts.layout.has_value();
    st.look_cli.layout_sidebar = opts.layout && *opts.layout == launcher_cli::LayoutChoice::Sidebar;
    st.look_cli.accent = !opts.accent.empty();
    st.look_cli.accent_id = launcher_prefs::ValidAccent(opts.accent);
    st.look_cli.reduced_motion = opts.reduced_motion;
    const lp::Look initial_look = lp::EffectiveLook(st);
    const launcher_cli::LayoutChoice layout =
        initial_look.sidebar ? launcher_cli::LayoutChoice::Sidebar : launcher_cli::LayoutChoice::Tabs;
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

    // Brand() returns the same static brand every call; a later accent change updates it in place.
    const uk::GameBrand& brand = lp::Brand(0u);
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
    cfg.layout = initial_look.sidebar ? uk::NavLayout::Sidebar : uk::NavLayout::TopTabs;
    cfg.custom_titlebar = custom_frame;
    cfg.show_window_buttons = custom_frame;
    cfg.show_maximize_button = custom_frame;
    cfg.allow_play_when_blocked = true;
    cfg.pad_style = uk::PadStyle::Xbox;

    uk::motion::Config mc;
    mc.clock = ToKitClock(clock);
    mc.reduced = initial_look.reduced_motion;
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
    hc.resizable = true;  // resize, maximize and snap; the title bar has a maximize button
#else
    hc.resizable = !borderless;
#endif
    hc.min_width_dp = std::min(hc.width_dp, kMinWindowWDp);
    hc.min_height_dp = std::min(hc.height_dp, kMinWindowHDp);
    hc.start_maximized = opts.maximized;
    // The window reopens where it was when settings were last saved, and its placement is tracked for the next
    // save. Not for captures, automated runs, one-run CLI size/scale/maximize overrides or a fixed window.
    const bool track_window = hc.resizable && !capture_mode && !autoplay && opts.window_w_dp == 0 &&
                              opts.forced_scale <= 0.0f && !opts.maximized;
    if (track_window) {
        const launcher_prefs::Prefs& wp = launcher_prefs::Get();
        if (wp.window_width > 0 && wp.window_height > 0) {
            hc.placement.valid = true;
            hc.placement.width_dp = std::max(wp.window_width, hc.min_width_dp);
            hc.placement.height_dp = std::max(wp.window_height, hc.min_height_dp);
            hc.placement.has_position = wp.window_has_pos;
            hc.placement.x = wp.window_x;
            hc.placement.y = wp.window_y;
            hc.placement.maximized = wp.window_maximized;
        }
    }
    uk::host::WindowPlacement baseline_placement;  // as the window opened (or was last saved), once settled
    uk::host::WindowPlacement last_tracked_placement;
    bool placement_latched = false;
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

    // The look currently built into the theme, the shell layout and the backdrop, and the appearance revision
    // it was built from (LauncherState::look_rev moves on every appearance change).
    lp::Look applied_look = initial_look;
    uint32_t applied_rev = st.look_rev;
    bool look_built = false;

    // The decoded background picture, kept while the launcher runs so a resize or an accent change re-bakes
    // without reading the file again. Decoded for at least the desktop size, so growing the window reuses it.
    struct PictureCache {
        std::string key;  // path, file size, modification time, base colour
        int for_w = 0, for_h = 0;
        uk::ImageRGBA8 image;
        PictureResult result;
    };
    PictureCache pic_cache;

    // Bakes the backdrop for the current theme and shell layout (ComputeShellLayout -> ChromeRects -> generated,
    // picture or plain image -> ComposeChrome -> one opaque texture). The new texture is created before the old
    // one is destroyed; both hosts allow this from setup and from a frame callback.
    auto bake_backdrop = [&](uk::TextureBackend& textures, ImVec2 size_px, ImVec2 display_size, const lp::Look& look,
                             bool report) {
        const int w = std::max(1, int(size_px.x)), h = std::max(1, int(size_px.y));
        const uk::BackdropBlur blur = ToKitBlur(look.backdrop_blur);
        // The shell lays out in display coordinates; the image is in pixels. They differ only where the
        // framebuffer is denser than the window (a HiDPI compositor on Linux).
        const ImVec2 disp = (display_size.x > 0.0f && display_size.y > 0.0f) ? display_size : size_px;
        const uk::ShellLayout sl = uk::ComputeShellLayout(disp, theme, cfg);
        uk::ChromeRect rects[4];
        const int n = uk::ChromeRects(sl, theme, cfg, rects, 4);
        const float px_x = float(w) / disp.x, px_y = float(h) / disp.y;
        if (px_x != 1.0f || px_y != 1.0f) {
            for (int i = 0; i < n; ++i) {
                rects[i].a = ImVec2(std::round(rects[i].a.x * px_x), std::round(rects[i].a.y * px_y));
                rects[i].b = ImVec2(std::round(rects[i].b.x * px_x), std::round(rects[i].b.y * px_y));
                rects[i].rounding *= std::min(px_x, px_y);
            }
        }
        uk::ImageRGBA8 img;
        st.picture_error.clear();
        st.picture_badge.clear();
        st.picture_info.clear();
        if (look.backdrop == "none") {
            // Plain background: surface_base with the bars baked on, still one opaque texture.
            img.w = w;
            img.h = h;
            img.px.assign(size_t(w) * size_t(h), theme.surface_base | IM_COL32_A_MASK);
        } else if (look.backdrop == "picture" && !look.backdrop_image.empty()) {
            const fs::path pic_path = lp::ResolvePicturePath(look.backdrop_image);
            std::error_code pic_ec;
            const auto pic_size = fs::file_size(pic_path, pic_ec);
            const auto pic_time = fs::last_write_time(pic_path, pic_ec);
            const std::string pic_key = app::PathToUtf8(pic_path) + "|" + std::to_string(pic_ec ? 0 : pic_size) + "|" +
                                        std::to_string(pic_ec ? 0 : pic_time.time_since_epoch().count()) + "|" +
                                        std::to_string(theme.surface_base);
            if (pic_cache.key != pic_key || pic_cache.for_w < w || pic_cache.for_h < h) {
                const app::Mode desk = app::Desktop();
                pic_cache = PictureCache{};
                pic_cache.key = pic_key;
                pic_cache.for_w = std::max(w, int(desk.width));
                pic_cache.for_h = std::max(h, int(desk.height));
                pic_cache.result =
                    LoadPicture(pic_path, pic_cache.for_w, pic_cache.for_h, theme.surface_base, pic_cache.image);
            }
            PictureResult pr = pic_cache.result;
            if (pr.ok) uk::PrepareUserBackdrop(pic_cache.image, theme, w, h, blur, img);
            if (pr.ok && !img.Empty()) {
                st.picture_info = pr.info;
            } else {
                if (pr.ok) pr = PictureFail("Damaged", "The picture could not be prepared.");
                st.picture_error = pr.reason;
                st.picture_badge = pr.badge;
                img = uk::ImageRGBA8{};
                LOGR("launcher: background picture not used (%s); using the generated backdrop", pr.reason.c_str());
            }
            // The user just chose this picture, or a saved one failed at startup: say so in the status bar.
            if (st.picture_feedback || (report && !st.picture_error.empty())) {
                const std::string name = app::PathToUtf8(app::Utf8ToPath(look.backdrop_image).filename());
                st.status_banner = st.picture_error.empty()
                                       ? "Background picture selected: " + name
                                       : "Background picture could not be loaded: " + st.picture_error;
            }
        }
        st.picture_feedback = false;
        if (img.Empty()) uk::GenerateBackdrop(brand, theme, w, h, blur, img);
        uk::ComposeChrome(img, theme, rects, n);
        uk::Texture fresh;
        if (textures.Create(img, true, fresh)) {
            textures.Destroy(backdrop);
            backdrop = fresh;
            cfg.backdrop = &backdrop;
            cfg.chrome_baked = true;
        } else {
            // The old bake no longer matches the layout or theme: let the shell draw the bars live instead.
            textures.Destroy(backdrop);
            cfg.backdrop = nullptr;
            cfg.chrome_baked = false;
            LOGR("launcher: backdrop texture upload failed; drawing a plain background");
        }
    };

    // Builds everything the look depends on. full: after a (re)setup (scale, size, fonts may all be new);
    // otherwise a live change from the Appearance card, which rebuilds only what the change touches:
    //   accent / reduce motion -> brand accent, theme, ImGui style (and the motion config) + backdrop bake
    //   navigation             -> shell layout + backdrop bake (the baked bars follow the layout)
    //   background / picture / blur -> backdrop bake only
    auto apply_look = [&](uk::TextureBackend& textures, ImVec2 size_px, ImVec2 display_size, float scale,
                          const lp::Look& look, bool full) {
        const bool theme_change =
            full || !look_built || look.accent != applied_look.accent || look.reduced_motion != applied_look.reduced_motion;
        if (theme_change) {
            const ImU32 accent = look.accent.empty() ? 0u : uk::AccentFromId(look.accent.c_str(), 0u);
            lp::Brand(accent);  // updates `brand` in place
            const uk::RenderTier tier = textures.IsSoftware() ? uk::RenderTier::Software : uk::RenderTier::Gpu;
            theme = uk::BuildTheme(brand, scale, tier, uk::Density::Comfortable, look.reduced_motion);
            uk::ApplyToImGuiStyle(theme, ImGui::GetStyle());
            uk::SetTheme(&theme);
        }
        cfg.layout = look.sidebar ? uk::NavLayout::Sidebar : uk::NavLayout::TopTabs;
        if (!full && look.reduced_motion != applied_look.reduced_motion) {
            mc.reduced = look.reduced_motion;
            uk::motion::Configure(mc);
        }
        bake_backdrop(textures, size_px, display_size, look, full && !look_built);
        applied_look = look;
        look_built = true;
    };

    uk::host::Callbacks hcb;
    hcb.log = [](const char* message) { LOGR("%s", message); };
    hcb.setup = [&](const uk::host::SetupContext& ctx) {
        const float ui_scale = ctx.scale * kUiZoom;
        if (ctx.rebuild_fonts) {  // not on a size-only change: the atlas is still valid
            ctx.io.Fonts->Clear();
            if (!uk::LoadFonts(ctx.io.Fonts, ui_scale, uk::FontOptions{}, fonts)) {
                ctx.io.Fonts->AddFontDefault();
                fonts = uk::FontSet{};
            }
        }
        uk::SetFonts(&fonts);
        // A rebuild also picks up an appearance change that has not been applied yet.
        const lp::Look look = lp::EffectiveLook(st);
        applied_rev = st.look_rev;
        mc.reduced = look.reduced_motion;
        if (!ctx.first && ctx.rebuild_fonts) {  // a new scale: tween state in old pixels is meaningless
            uk::motion::Reset();
            uk::motion::Configure(mc);
        }
        apply_look(ctx.textures, ctx.size_px, ctx.display_size, ui_scale, look, true);
        st.ui_scale = ui_scale;
    };
    hcb.before_new_frame = [&](ImGuiIO& io) { uk::PadSyncBackendFlag(io, pad_connected()); };
    hcb.frame = [&](const uk::host::Frame& f) -> uk::host::WindowRequest {
        frames_rendered = f.index + 1;
        st.native_window = f.native_window;
        const float ui_scale = f.scale * kUiZoom;
        st.ui_scale = ui_scale;
        uk::motion::NewFrame(f.delta_s);
        // An appearance change made last frame applies before anything is drawn (no style is pushed yet, and
        // no draw list of this frame refers to the old backdrop texture).
        if (st.look_rev != applied_rev && f.textures) {
            applied_rev = st.look_rev;
            apply_look(*f.textures, f.size_px, f.display_size, ui_scale, lp::EffectiveLook(st), false);
        }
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
        in.window_maximized = f.maximized;
        // Window placement: the start records how the window opened (on Linux for a second, because a window
        // manager may still place or maximize the window after it is shown); any later difference is the
        // user's doing and goes into the preferences, to be written by the next save.
        if (track_window && f.placement.valid) {
            const uk::host::WindowPlacement& p = f.placement;
            auto same = [](const uk::host::WindowPlacement& a, const uk::host::WindowPlacement& b) {
                return a.width_dp == b.width_dp && a.height_dp == b.height_dp && a.maximized == b.maximized &&
                       a.has_position == b.has_position && a.x == b.x && a.y == b.y;
            };
#ifdef _WIN32
            constexpr double kSettleS = 0.0;  // the first frame already has the final placement
#else
            constexpr double kSettleS = 1.0;
#endif
            if (f.elapsed_s < kSettleS || !baseline_placement.valid) {
                baseline_placement = p;
                last_tracked_placement = p;
            } else {
                if (placement_latched && !st.window_placement_changed) {
                    baseline_placement = last_tracked_placement;
                    placement_latched = false;
                }
                if (st.window_placement_changed || !same(p, baseline_placement)) {
                    launcher_prefs::Prefs& wp = launcher_prefs::Get();
                    wp.window_width = p.width_dp;
                    wp.window_height = p.height_dp;
                    wp.window_has_pos = p.has_position;
                    wp.window_x = p.x;
                    wp.window_y = p.y;
                    wp.window_maximized = p.maximized;
                    last_tracked_placement = p;
                    st.window_placement_changed = true;
                    placement_latched = true;
                }
            }
        }
        // Button glyphs follow the first connected controller's family.
        {
            const input::DeviceInfo pad = input::GetDeviceInfo(0);
            cfg.pad_style = pad.is_steam_deck  ? uk::PadStyle::SteamDeck
                            : pad.is_dualsense ? uk::PadStyle::PlayStation
                            : pad.is_switch    ? uk::PadStyle::Nintendo
                                               : uk::PadStyle::Xbox;
        }
        // LB / RB / Start / quick find are suspended while the file browser or a key-rebind capture is up.
        in.modal_blocking = st.browser.IsOpen() || mkb::IsRebinding();
        const uk::ShellResult r = uk::DrawShell(cfg, pages.data(), int(pages.size()), shell, shell_cb, in);

        // In-app file browser (disc image or background picture): a modal on top of the shell. It draws its
        // own scrim and panel.
        fs::path picked_path;
        if (st.browser.Draw(picked_path)) lp::OnBrowserPicked(st, picked_path);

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
        req.toggle_maximize = r.toggle_maximize;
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
        if (st.look_rev != applied_rev) return true;  // an appearance change waits for the next frame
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
        LOGR("launcher: kit shell (scale %.2f, %s layout, motion %s%s)", double(scale * kUiZoom),
             launcher_cli::LayoutToKey(layout), launcher_cli::MotionToKey(clock),
             initial_look.reduced_motion ? ", reduced" : "");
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
        pic_cache = PictureCache{};  // the game does not need the decoded picture
        uk::PadRelease(ImGui::GetIO());
        uk::ClearSettingFocus();  // a search jump that was never consumed must not reach the in-game overlay
        mkb::CancelRebind();  // never carry a pending capture into the game window
        st.browser.Close();
    };

    bool closed_by_os = false;
    const uk::host::RunResult rr = uk::host::Run(hc, hcb, hinstance, &closed_by_os);
    uk::SetTheme(nullptr);
    uk::SetFonts(nullptr);
    if (rr == uk::host::RunResult::InitFailed) LOGE("launcher: window or renderer could not be created");
    if (rr == uk::host::RunResult::DeviceLost) LOGE("launcher: the graphics device was lost; closing");

    bool launch_game = false;
    if (rr == uk::host::RunResult::Completed && st.request_play && !closed_by_os) {
        // Play saves pending changes first (a moved or resized window counts); an unchanged configuration
        // is never written.
        if (st.settings_modified || st.window_placement_changed) lp::SaveSettings(st);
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
