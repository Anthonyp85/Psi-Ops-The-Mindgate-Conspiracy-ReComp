// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: gamepad bridge. The game reads its own input layer and hands the kit a button mask; the
// kit feeds Dear ImGui navigation keys and returns edge-detected shell events. Analog sticks are not used.
// Core tier. State is global (one ImGui context at a time).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

namespace ui_kit {

// Kit-defined button bits. The game maps its input layer onto these.
enum PadButton : uint16_t {
    kPadUp = 1u << 0,
    kPadDown = 1u << 1,
    kPadLeft = 1u << 2,
    kPadRight = 1u << 3,
    kPadA = 1u << 4,      // confirm
    kPadB = 1u << 5,      // cancel
    kPadX = 1u << 6,
    kPadY = 1u << 7,
    kPadL1 = 1u << 8,     // previous page
    kPadR1 = 1u << 9,     // next page
    kPadStart = 1u << 10, // play
    kPadBack = 1u << 11,  // quick find
};

struct PadEvents {
    bool page_prev = false;
    bool page_next = false;
    bool start = false;
    bool back = false;
    bool confirm = false;
    bool cancel = false;
};

// Re-primes the edge detector. With prime_held the buttons in `held` are treated as already down, so a
// button held while the UI opens does not fire.
void PadReset(uint16_t held, bool prime_held = true);

// Sets or clears ImGuiBackendFlags_HasGamepad. Call between the platform backend's NewFrame and
// ImGui::NewFrame.
void PadSyncBackendFlag(ImGuiIO& io, bool connected);

// Feeds held buttons to ImGui and returns the buttons pressed since the last call as shell events. Only
// the D-pad, A (ImGuiKey_GamepadFaceDown) and B (ImGuiKey_GamepadFaceRight) reach ImGui. X, Y, L1 and R1
// are never fed (in Dear ImGui v1.91.0 a held FaceLeft starts window switching and L1/R1 act as slider
// tweak modifiers); L1/R1 still produce page_prev/page_next. Call once per frame after ImGui::NewFrame.
PadEvents PadFeed(ImGuiIO& io, uint16_t held, bool connected);

// Releases the keys PadFeed drives (D-pad, A, B) and un-primes the detector. Call when the UI closes.
void PadRelease(ImGuiIO& io);

// ---- Scripted input for motion review and tests -----------------------------------------------------
// Script grammar: comma-separated "BUTTON@FRAME" or "BUTTON@FRAME+HOLD" items, e.g.
//   "R1@10,DOWN@20,DOWN@26,A@40+6"
// BUTTON is one of UP DOWN LEFT RIGHT A B X Y L1 R1 START BACK (case-insensitive). HOLD is the number of
// frames the button stays down (default 2).
struct PadScriptStep {
    uint16_t button = 0;
    uint32_t frame = 0;
    uint32_t hold = 2;
};
bool ParsePadScript(const std::string& text, std::vector<PadScriptStep>& out, std::string* error = nullptr);
// Mask of scripted buttons down at `frame`.
uint16_t PadScriptMask(const std::vector<PadScriptStep>& steps, uint32_t frame);

}  // namespace ui_kit
