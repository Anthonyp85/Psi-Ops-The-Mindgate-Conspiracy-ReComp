// SPDX-License-Identifier: GPL-2.0-or-later
// Single cross-platform command-line / environment parser for the Pre-Game Launcher.
// Pure (no writes, no logging): Parse() takes the UTF-8 argument vector and an environment lookup,
// ParseFromProcess() feeds it the real process arguments and a UTF-8-safe environment read.

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace launcher_cli {

// Returns the UTF-8 value of an environment variable, or "" when it is unset.
using EnvLookup = std::function<std::string(const char* name)>;

// Which clock drives launcher animation.
//   Realtime: wall-clock time (interactive use).
//   Settled:  every animation is at its end state from the first frame (deterministic captures/automation).
//   Fixed:    a fixed 1/60 s step per frame (frame-exact sequence captures).
enum class MotionClockChoice { Realtime, Settled, Fixed };

enum class LayoutChoice { Sidebar, Tabs };

struct Options {
    // --- Options shared with the legacy per-platform parsers (identical semantics). ---
    int initial_page = 0;           // --launcher-tab N / --launcher-tab=N, clamped to 0..5
    bool open_file_browser = false; // --open-file-browser
    std::filesystem::path capture_bmp; // --capture-launcher-bmp <path> (UTF-8 -> path via app::Utf8ToPath)
    int autoplay_ms = 0;            // XBE_LAUNCHER_AUTOPLAY_MS, then --launcher-autoplay-ms N (only values > 0)

    // --- New options (parsed and validated only). ---
    std::optional<MotionClockChoice> motion;   // --launcher-motion, else XBE_LAUNCHER_MOTION; invalid ignored
    bool reduced_motion = false;               // --launcher-reduced-motion
    std::optional<LayoutChoice> layout;        // --launcher-layout sidebar|tabs (unset = saved preference)
    float forced_scale = 0.0f;                 // --launcher-scale <0.75..3.0>, else 0 (= automatic)
    std::string accent;                        // --launcher-accent <id>
    std::filesystem::path capture_sequence_dir; // --capture-launcher-sequence <dir>
    int capture_frames = 0;                    // --capture-launcher-frames N (1..600); 60 when a dir is given
    std::string nav_script;                    // --launcher-nav-script "<script>" (raw, parsed later)
    int window_w_dp = 0;                       // --launcher-size <W>x<H> (640..7680 x 400..4320, dp); 0 = default
    int window_h_dp = 0;
    bool maximized = false;                    // --launcher-maximized (start maximized where the window allows it)
    bool perf_log = false;                     // XBE_LAUNCHER_PERF non-empty and not "0"
    bool native_frame = false;                 // XBE_LAUNCHER_NATIVE_FRAME non-empty and not "0"
};

// args_utf8[0] is the program and is skipped. Both "--flag value" and "--flag=value" are accepted.
Options Parse(const std::vector<std::string>& args_utf8, const EnvLookup& env);

// Parse(ui_common::GetProcessArgsUtf8(), <UTF-8 process environment>).
Options ParseFromProcess();

// Resolves the clock: an explicit --launcher-motion / XBE_LAUNCHER_MOTION wins; otherwise Settled when a BMP
// capture, autoplay, or any autotest / replay / record flag or variable is present; otherwise Fixed when a
// sequence capture is requested; otherwise Realtime.
MotionClockChoice EffectiveMotion(const Options& opts, const std::vector<std::string>& args_utf8,
                                  const EnvLookup& env);

// Process-backed convenience wrappers.
EnvLookup ProcessEnv();

const char* MotionToKey(MotionClockChoice m); // "realtime" | "settled" | "fixed"
const char* LayoutToKey(LayoutChoice l);      // "sidebar" | "tabs"

}  // namespace launcher_cli
