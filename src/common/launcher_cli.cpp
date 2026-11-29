// SPDX-License-Identifier: GPL-2.0-or-later
// Single cross-platform Pre-Game Launcher CLI / environment parser (see launcher_cli.h).
// Must stay pure: no file writes, no logging.

#include "common/launcher_cli.h"

#include "app/app.h"
#include "common/ui_common.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace launcher_cli {

namespace {

constexpr int kMaxPage = 5;
constexpr float kMinScale = 0.75f;
constexpr float kMaxScale = 3.0f;
constexpr int kMinFrames = 1;
constexpr int kMaxFrames = 600;
constexpr int kDefaultFrames = 60;

std::string Lookup(const EnvLookup& env, const char* name) {
    return env ? env(name) : std::string();
}

// Non-empty and not exactly "0" (the SDK's EnvTruthy rule).
bool Truthy(const std::string& v) { return !v.empty() && v != "0"; }

std::string LowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::optional<MotionClockChoice> ParseMotion(std::string_view raw) {
    const std::string s = LowerAscii(raw);
    if (s == "settled") return MotionClockChoice::Settled;
    if (s == "realtime") return MotionClockChoice::Realtime;
    if (s == "fixed") return MotionClockChoice::Fixed;
    return std::nullopt;
}

std::optional<LayoutChoice> ParseLayout(std::string_view raw) {
    const std::string s = LowerAscii(raw);
    if (s == "sidebar") return LayoutChoice::Sidebar;
    if (s == "tabs") return LayoutChoice::Tabs;
    return std::nullopt;
}

// Strict whole-string integer parse (new options only; legacy options keep atoi semantics).
std::optional<int> ParseIntStrict(std::string_view s) {
    if (s.empty()) return std::nullopt;
    int v = 0;
    const char* b = s.data();
    const char* e = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(b, e, v);
    if (ec != std::errc() || ptr != e) return std::nullopt;
    return v;
}

std::optional<float> ParseFloatStrict(std::string_view s) {
    if (s.empty()) return std::nullopt;
    float v = 0.0f;
    const char* b = s.data();
    const char* e = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(b, e, v, std::chars_format::general);
    if (ec != std::errc() || ptr != e) return std::nullopt;
    return v;
}

// Legacy numeric rule: both platform parsers used the C runtime's atoi (_wtoi on Windows, whose behaviour on
// ASCII digits is identical) on the raw value text.
int LegacyAtoi(const std::string& s) { return std::atoi(s.c_str()); }

// Matches "--flag value" (consuming the next argument when there is one) or "--flag=value".
// For "--flag value" the next argument is always consumed, exactly like the legacy parsers.
bool TakeValue(const std::vector<std::string>& args, size_t& i, std::string_view flag, std::string& out) {
    const std::string& a = args[i];
    if (a == flag) {
        if (i + 1 < args.size()) {
            out = args[++i];
            return true;
        }
        return false;
    }
    if (a.size() > flag.size() && a.compare(0, flag.size(), flag) == 0 && a[flag.size()] == '=') {
        out = a.substr(flag.size() + 1);
        return true;
    }
    return false;
}

// The SDK's HasCliFlag rule: exact match, or "--flag=<non-empty>".
bool HasCliFlag(const std::vector<std::string>& args, std::string_view flag) {
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == flag) return true;
        if (a.size() > flag.size() + 1 && a.compare(0, flag.size(), flag) == 0 && a[flag.size()] == '=') return true;
    }
    return false;
}

}  // namespace

const char* MotionToKey(MotionClockChoice m) {
    switch (m) {
        case MotionClockChoice::Settled: return "settled";
        case MotionClockChoice::Fixed: return "fixed";
        case MotionClockChoice::Realtime:
        default: return "realtime";
    }
}

const char* LayoutToKey(LayoutChoice l) {
    return l == LayoutChoice::Tabs ? "tabs" : "sidebar";
}

Options Parse(const std::vector<std::string>& args, const EnvLookup& env) {
    Options o{};

    // Environment first; the flag overrides it only with a value > 0 (legacy precedence).
    if (const std::string ap = Lookup(env, "XBE_LAUNCHER_AUTOPLAY_MS"); !ap.empty()) {
        const int ms = LegacyAtoi(ap);
        if (ms > 0) o.autoplay_ms = ms;
    }

    std::optional<MotionClockChoice> flag_motion;
    bool frames_valid = false;
    int frames = 0;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        std::string v;
        // ---- legacy options: branch order and semantics mirror the old ParseLauncherCli() exactly ----
        if (a == "--launcher-tab" && i + 1 < args.size()) {
            o.initial_page = std::clamp(LegacyAtoi(args[++i]), 0, kMaxPage);
        } else if (a.rfind("--launcher-tab=", 0) == 0) {
            o.initial_page = std::clamp(std::atoi(a.c_str() + 15), 0, kMaxPage);
        } else if (a == "--open-file-browser") {
            o.open_file_browser = true;
        } else if (a == "--capture-launcher-bmp" && i + 1 < args.size()) {
            o.capture_bmp = app::Utf8ToPath(args[++i]);
        } else if (a.rfind("--capture-launcher-bmp=", 0) == 0) {
            o.capture_bmp = app::Utf8ToPath(std::string_view(a).substr(23));
        } else if (a == "--launcher-autoplay-ms" && i + 1 < args.size()) {
            const int ms = LegacyAtoi(args[++i]);
            if (ms > 0) o.autoplay_ms = ms;
        } else if (a.rfind("--launcher-autoplay-ms=", 0) == 0) {
            const int ms = std::atoi(a.c_str() + 23);
            if (ms > 0) o.autoplay_ms = ms;
        }
        // ---- new options ----
        else if (a == "--launcher-reduced-motion") {
            o.reduced_motion = true;
        } else if (TakeValue(args, i, "--launcher-motion", v)) {
            if (auto m = ParseMotion(v)) flag_motion = m;
        } else if (TakeValue(args, i, "--launcher-layout", v)) {
            if (auto l = ParseLayout(v)) o.layout = l;
        } else if (TakeValue(args, i, "--launcher-scale", v)) {
            const auto f = ParseFloatStrict(v);
            o.forced_scale = (f && *f >= kMinScale && *f <= kMaxScale) ? *f : 0.0f;
        } else if (TakeValue(args, i, "--launcher-accent", v)) {
            o.accent = v;
        } else if (TakeValue(args, i, "--capture-launcher-sequence", v)) {
            o.capture_sequence_dir = app::Utf8ToPath(v);
        } else if (TakeValue(args, i, "--capture-launcher-frames", v)) {
            const auto n = ParseIntStrict(v);
            frames_valid = n && *n >= kMinFrames && *n <= kMaxFrames;
            frames = frames_valid ? *n : 0;
        } else if (TakeValue(args, i, "--launcher-nav-script", v)) {
            o.nav_script = v;
        } else if (TakeValue(args, i, "--launcher-size", v)) {
            // "<W>x<H>" in dp; anything else leaves the default size.
            const size_t x = v.find_first_of("xX");
            const auto w = x == std::string::npos ? std::nullopt : ParseIntStrict(std::string_view(v).substr(0, x));
            const auto h = x == std::string::npos ? std::nullopt : ParseIntStrict(std::string_view(v).substr(x + 1));
            const bool ok = w && h && *w >= 640 && *w <= 7680 && *h >= 400 && *h <= 4320;
            o.window_w_dp = ok ? *w : 0;
            o.window_h_dp = ok ? *h : 0;
        } else if (a == "--launcher-maximized") {
            o.maximized = true;
        }
    }

    if (flag_motion) {
        o.motion = flag_motion;
    } else if (auto m = ParseMotion(Lookup(env, "XBE_LAUNCHER_MOTION"))) {
        o.motion = m;
    }

    // Frame count only applies to a sequence capture; default 60 when a directory is given.
    if (o.capture_sequence_dir.empty()) {
        o.capture_frames = 0;
    } else {
        o.capture_frames = frames_valid ? frames : kDefaultFrames;
    }

    o.perf_log = Truthy(Lookup(env, "XBE_LAUNCHER_PERF"));
    o.native_frame = Truthy(Lookup(env, "XBE_LAUNCHER_NATIVE_FRAME"));
    return o;
}

MotionClockChoice EffectiveMotion(const Options& opts, const std::vector<std::string>& args, const EnvLookup& env) {
    if (opts.motion) return *opts.motion;
    if (!opts.capture_bmp.empty() || opts.autoplay_ms > 0) return MotionClockChoice::Settled;

    // Automation that must render deterministically. Derived from:
    //   SDK runtime/app/main.cpp + main_linux.cpp ShouldBypassLauncher() (autotest / replay / record group):
    //     --replay-input  --record-input  --replay-mode  --replay-exit  --state-log
    //     XBE_INPUT_REPLAY  XBE_INPUT_RECORD  XBE_AUTOTEST  PSIOPS_AUTOTEST  XBE_MKB_AUTOTEST
    //   src/common/input_recorder.cpp (flag env fallbacks): XBE_REPLAY_MODE  XBE_STATE_LOG  XBE_REPLAY_EXIT
    //   SDK runtime/core/input.cpp + app/game_code.cpp: XBE_AUTOTEST_SCRIPT  XBE_AUTOTEST_OUT_DIR
    //   src/common/mkb_input.cpp: XBE_MKB_AUTOTEST_SCRIPT
    // Flags match like the SDK's HasCliFlag (exact, or "--flag=<non-empty>"); variables count when non-empty
    // and not "0" (the SDK's EnvTruthy).
    static constexpr const char* kFlags[] = {
        "--replay-input", "--record-input", "--replay-mode", "--replay-exit", "--state-log",
    };
    static constexpr const char* kEnv[] = {
        "XBE_INPUT_REPLAY",  "XBE_INPUT_RECORD",    "XBE_AUTOTEST",         "PSIOPS_AUTOTEST",
        "XBE_MKB_AUTOTEST",  "XBE_REPLAY_MODE",     "XBE_STATE_LOG",        "XBE_REPLAY_EXIT",
        "XBE_AUTOTEST_SCRIPT", "XBE_AUTOTEST_OUT_DIR", "XBE_MKB_AUTOTEST_SCRIPT",
    };
    for (const char* f : kFlags) {
        if (HasCliFlag(args, f)) return MotionClockChoice::Settled;
    }
    for (const char* name : kEnv) {
        if (Truthy(Lookup(env, name))) return MotionClockChoice::Settled;
    }

    if (!opts.capture_sequence_dir.empty()) return MotionClockChoice::Fixed;
    return MotionClockChoice::Realtime;
}

EnvLookup ProcessEnv() {
    return [](const char* name) -> std::string {
        if (!name || !*name) return {};
#ifdef _WIN32
        const std::wstring wname = ui_common::Utf8ToWideStr(name);
        if (wname.empty()) return {};
        const wchar_t* wv = _wgetenv(wname.c_str());
        if (!wv || !*wv) return {};
        return ui_common::WideToUtf8Str(wv);
#else
        const char* v = std::getenv(name);
        return (v && *v) ? std::string(v) : std::string();
#endif
    };
}

Options ParseFromProcess() {
    return Parse(ui_common::GetProcessArgsUtf8(), ProcessEnv());
}

}  // namespace launcher_cli
