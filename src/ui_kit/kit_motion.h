// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: motion. Per-ImGuiID tweens driven by one clock that can run in real time, at a fixed step
// (deterministic frame-sequence capture) or "settled" (every tween sits at its target; used for screenshot
// capture, autoplay, autotests and replays). Core tier: Dear ImGui public API + standard library only.
//
// State is global and belongs to one ImGui context at a time. Not thread-safe.

#pragma once

#include <cstdint>

#include <imgui.h>

namespace ui_kit::motion {

enum class Clock : uint8_t {
    RealTime,   // wall-clock delta per frame (clamped)
    FixedStep,  // Config::fixed_dt per frame, regardless of wall time
    // Tweens return their target immediately and AnyActive() is always false. The clock is FROZEN:
    // Time() keeps the value it had when Settled was selected (0 after Reset()) and DeltaTime() is 0, so
    // anything drawn from Time() (spinners, indeterminate bars) is identical in every capture.
    Settled,
};

enum class Ease : uint8_t { Linear, OutCubic, InOutSine, OutBack };

struct Config {
    Clock clock = Clock::RealTime;
    float fixed_dt = 1.0f / 60.0f;
    // Reduced motion: tweens snap to target like Settled, but unlike Settled the clock keeps running
    // (Time() advances under RealTime / FixedStep as usual) so progress indicators still move.
    bool reduced = false;
};

void Configure(const Config& cfg);
const Config& GetConfig();

// Call once per frame, right after ImGui::NewFrame(). real_dt is the wall-clock frame time in seconds;
// it is clamped to 1/15 s so a stalled frame (modal dialog, debugger) cannot jump animations. FixedStep
// ignores real_dt and advances by Config::fixed_dt; Settled ignores it and does not advance at all.
void NewFrame(double real_dt);

// Animation time in seconds since Reset(), and the delta applied this frame. Both follow the clock mode:
// RealTime and FixedStep advance, Settled is frozen (Time() constant, DeltaTime() 0).
double Time();
float DeltaTime();

// Moves the value stored for `id` toward `target` over `duration` seconds and returns the current value.
// The first call for an id returns `target` (nothing animates in from zero). A new target restarts the
// tween from the current value. duration <= 0 snaps.
float Tween(ImGuiID id, float target, float duration, Ease ease = Ease::OutCubic);
ImVec2 TweenVec2(ImGuiID id, ImVec2 target, float duration, Ease ease = Ease::OutCubic);
ImVec4 TweenColor(ImGuiID id, ImVec4 target, float duration, Ease ease = Ease::OutCubic);

// Like Tween, but the first call starts from `initial` instead of the target (enter animations).
float TweenFrom(ImGuiID id, float initial, float target, float duration, Ease ease = Ease::OutCubic);

// One-shot decay: returns 1 on the frame `trigger` is true, easing to 0 over `duration`.
// Used for the search-hit highlight and press feedback.
float Pulse(ImGuiID id, bool trigger, float duration);

// Forgets the value stored for `id`, so its next Tween call starts fresh.
void Forget(ImGuiID id);

// Ask the host to keep rendering for at least `frames` more frames (indeterminate progress, spinners).
void RequestFrames(int frames);

// True while any tween has not reached its target or requested frames remain. The host uses this to
// decide between rendering the next frame and sleeping until input arrives.
bool AnyActive();

// Drops all state. Call when the ImGui context is destroyed or the theme/fonts are rebuilt.
void Reset();

// Easing curve evaluation, t in [0, 1]. Exposed for draw code that animates off Time() directly.
float Evaluate(Ease ease, float t);

}  // namespace ui_kit::motion
