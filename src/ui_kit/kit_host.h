// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: host loop. One implementation per platform/renderer creates the window, the device, the
// Dear ImGui context and backends, runs the frame loop (render on demand), handles capture, and tears
// everything down. Host tier: implementations include platform, renderer and ImGui backend headers; this
// header itself stays platform-neutral.
//
// Provided implementations:
//   kit_host_win32_d3d12.cpp   Windows, Win32 window + dedicated D3D12 device
//   kit_host_sdl_renderer.cpp  Linux, SDL3 window + SDL_Renderer (software by default)
// A Vulkan-only project supplies its own file implementing the same Run().
//
// Teardown contract (order matters, see the spec's host checklist): the loop ends -> on_before_teardown
// -> backends and ImGui context destroyed -> device and window destroyed -> pending quit/window events
// drained so the game's own window does not see them -> Run returns.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <imgui.h>

#include "kit_backdrop.h"

namespace ui_kit::host {

// Where a resizable window is. Hosts report it in Frame::placement every frame; a game that wants the window
// to reopen where the user left it stores that value and passes it back in Config::placement.
struct WindowPlacement {
    bool valid = false;         // the fields below are meaningful
    bool has_position = false;  // x / y are known (some window systems do not tell a window where it is)
    int x = 0, y = 0;           // top-left corner of the window while not maximized, in screen coordinates
    int width_dp = 0;           // client size while not maximized, in dp at scale 1 (like Config::width_dp)
    int height_dp = 0;
    bool maximized = false;
};

struct Config {
    std::string title_utf8;
    std::string window_class = "UiKitLauncherWnd";  // Windows only
    int icon_resource_id = 1;                        // Windows only

    // Client size in dp at scale 1. Windows multiplies by the monitor DPI scale and clamps to the work area.
    int width_dp = 1280;
    int height_dp = 800;
    float forced_scale = 0.0f;  // > 0 overrides the automatic scale (tests, high-DPI review)

    bool custom_frame = true;   // Windows: borderless window, client-drawn title bar
    bool borderless = false;    // Linux: SDL_WINDOW_BORDERLESS (Steam Deck / Gamescope)
    // The user may resize, maximize and (on Windows) snap the window. Every size change re-runs
    // Callbacks::setup with the new size (first = false), and the host keeps drawing while a border is
    // dragged. The window never gets smaller than the minimum size (dp at scale 1, like width_dp).
    bool resizable = false;
    int min_width_dp = 960;
    int min_height_dp = 600;
    bool start_maximized = false;  // only with `resizable`
    // Reopen a resizable window as it was (a Frame::placement saved earlier). The size replaces width_dp /
    // height_dp, `maximized` adds to start_maximized, and the position is used only when it still lies on a
    // connected screen; otherwise the window opens centred as usual.
    WindowPlacement placement;

    float clear_rgb[3] = {0.045f, 0.062f, 0.090f};

    // Captures. While one is requested the host feeds Dear ImGui a fixed frame time and drops every input
    // event from the window system (pointer, keyboard, focus): only input the game queues from its own
    // callbacks, such as a scripted pad, reaches the UI, so two runs produce identical files.
    // Screenshot of the settled UI after `capture_after_frames` frames, then the loop ends.
    std::filesystem::path capture_bmp;
    uint32_t capture_after_frames = 4;
    // Frame-sequence capture: writes `capture_seq_frames` consecutive frames into the directory, then
    // the loop ends. Implies always_render.
    std::filesystem::path capture_seq_dir;
    uint32_t capture_seq_frames = 0;

    bool always_render = false;  // disable render-on-demand (capture, autoplay, perf measurement)
    bool perf_log = false;       // log average build / render / present times every 120 frames
};

// Passed to Callbacks::setup at startup and again whenever the scale or framebuffer size changes.
struct SetupContext {
    ImGuiIO& io;
    float scale;
    ImVec2 size_px;
    TextureBackend& textures;
    bool first;  // false on a rebuild
    // Window size in Dear ImGui display coordinates: what the shell lays out in. Equal to size_px except where
    // the framebuffer is denser than the window (a HiDPI compositor on Linux); bake textures at size_px and
    // scale display-coordinate rects by size_px / display_size.
    ImVec2 display_size{};
    // True at startup and whenever the scale changed: build the font atlas (the host has released the
    // backend's font texture and uploads the new atlas afterwards). False when only the size changed: the
    // atlas and the scale-dependent style are still valid and the font atlas MUST NOT be touched.
    bool rebuild_fonts = true;
};

struct Frame {
    uint32_t index = 0;       // frames rendered so far
    double elapsed_s = 0.0;   // wall time since the window opened
    double delta_s = 0.0;     // wall time since the previous rendered frame
    float scale = 1.0f;
    ImVec2 size_px{};
    ImVec2 display_size{};    // see SetupContext::display_size
    // Create and Destroy may be called from the frame callback. A texture that this frame's draw lists
    // already reference must not be destroyed until the next frame: swap textures before drawing.
    TextureBackend* textures = nullptr;
    void* native_window = nullptr;  // HWND or SDL_Window*
    bool maximized = false;         // the window is maximized (for the title bar's maximize / restore button)
    WindowPlacement placement;      // current placement; while maximized or minimized, the last normal one
};

// What the UI asks of the window this frame.
struct WindowRequest {
    bool quit = false;      // end the loop (Play or Exit was chosen)
    bool minimize = false;
    bool toggle_maximize = false;  // maximize, or restore when maximized (ignored unless Config::resizable)
    // Custom-frame hit testing, in Dear ImGui display coordinates (the space of ImGuiIO::DisplaySize, which
    // is what the shell lays out in; hosts convert to their native units): dragging inside drag_rect moves
    // the window, except over the no_drag_rects (buttons, search box).
    ImVec4 drag_rect{};
    std::vector<ImVec4> no_drag_rects;
};

struct Callbacks {
    // Build fonts (when SetupContext::rebuild_fonts), apply the style, create textures. Must be callable
    // repeatedly: it runs again on every scale or size change, many times a second while the user drags a
    // window border, so keep the size-only path cheap.
    std::function<void(const SetupContext&)> setup;
    // Called after the platform and renderer backends' NewFrame and before ImGui::NewFrame, every rendered
    // frame. The place to adjust ImGuiIO backend flags (for example ui_kit::PadSyncBackendFlag) so they
    // apply to this frame. May be null.
    std::function<void(ImGuiIO&)> before_new_frame;
    // Build one ImGui frame. Called between ImGui::NewFrame and ImGui::Render. The callback owns the
    // animation clock: it calls ui_kit::motion::NewFrame(frame.delta_s) first. Hosts never advance it; they
    // only read ui_kit::motion::AnyActive() and call ui_kit::motion::Reset() after destroying the context.
    std::function<WindowRequest(const Frame&)> frame;
    // Polled while idle: return true to render another frame (gamepad activity, background work).
    // Gamepad and sensor events do not wake the loop by themselves, so pad input must be reported here.
    std::function<bool()> needs_frame;
    // True while a gamepad is connected (idle wait uses a shorter timeout so presses are seen promptly).
    std::function<bool()> pad_connected;
    std::function<void(int width_px, int height_px, float scale)> on_opened;
    std::function<void(const std::filesystem::path& path, int width_px, int height_px, bool ok)> on_captured;
    // The loop has ended; ImGui and the device are still alive. Release textures, cancel pending input.
    std::function<void(TextureBackend&)> on_before_teardown;
    // Diagnostics (window creation failures, perf log). May be null.
    std::function<void(const char* message)> log;
};

enum class RunResult : uint8_t {
    Completed,     // the loop ran and ended normally (UI request, OS close, or capture finished)
    InitFailed,    // window, device or renderer could not be created; nothing was shown
    DeviceLost,    // the renderer stopped working after the window was shown; the loop ended early
};

// Runs the launcher window until the UI or the OS ends it. `native_instance` is the HINSTANCE on Windows
// and ignored elsewhere. `closed_by_os` (optional) is set when the user closed the window from outside.
RunResult Run(const Config& config, const Callbacks& callbacks, void* native_instance = nullptr,
              bool* closed_by_os = nullptr);

}  // namespace ui_kit::host
