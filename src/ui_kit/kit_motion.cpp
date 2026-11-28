// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: motion (contract stub; the motion workstream replaces this file).

#include "kit_motion.h"

namespace ui_kit::motion {

namespace {
Config g_cfg{};
double g_time = 0.0;
float g_dt = 0.0f;
}  // namespace

void Configure(const Config& cfg) { g_cfg = cfg; }
const Config& GetConfig() { return g_cfg; }

void NewFrame(double real_dt) {
    g_dt = float(real_dt);
    g_time += real_dt;
}

double Time() { return g_time; }
float DeltaTime() { return g_dt; }

float Tween(ImGuiID, float target, float, Ease) { return target; }
ImVec2 TweenVec2(ImGuiID, ImVec2 target, float, Ease) { return target; }
ImVec4 TweenColor(ImGuiID, ImVec4 target, float, Ease) { return target; }
float TweenFrom(ImGuiID, float, float target, float, Ease) { return target; }
float Pulse(ImGuiID, bool, float) { return 0.0f; }
void Forget(ImGuiID) {}
void RequestFrames(int) {}
bool AnyActive() { return false; }

void Reset() {
    g_time = 0.0;
    g_dt = 0.0f;
}

float Evaluate(Ease, float t) { return t; }

}  // namespace ui_kit::motion
