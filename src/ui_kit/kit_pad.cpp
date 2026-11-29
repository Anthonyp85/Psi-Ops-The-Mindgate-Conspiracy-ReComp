// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: gamepad bridge. The caller reads its own input layer and passes a kit button mask
// (kit_pad.h) plus a connected flag; nothing here touches an input API.

#include "kit_pad.h"

#include <cctype>
#include <cstddef>
#include <utility>

namespace ui_kit {

namespace {

uint16_t g_prev_mask = 0;
bool g_primed = false;

struct KeyMap {
    uint16_t bit;
    ImGuiKey key;
};

// Held-state keys PadFeed drives: the D-pad, A (activate) and B (cancel) only. X, Y, L1, R1, START and
// BACK never reach ImGui: in v1.91.0 a held FaceLeft starts window switching and L1/R1 are slider tweak
// modifiers, while the shell consumes L1/R1 (page switching), START and BACK itself.
constexpr KeyMap kKeyMap[] = {
    {kPadUp, ImGuiKey_GamepadDpadUp},       {kPadDown, ImGuiKey_GamepadDpadDown},
    {kPadLeft, ImGuiKey_GamepadDpadLeft},   {kPadRight, ImGuiKey_GamepadDpadRight},
    {kPadA, ImGuiKey_GamepadFaceDown},      {kPadB, ImGuiKey_GamepadFaceRight},
};

struct ButtonName {
    const char* name;
    uint16_t bit;
};

constexpr ButtonName kButtonNames[] = {
    {"UP", kPadUp}, {"DOWN", kPadDown}, {"LEFT", kPadLeft}, {"RIGHT", kPadRight},
    {"A", kPadA},   {"B", kPadB},       {"X", kPadX},       {"Y", kPadY},
    {"L1", kPadL1}, {"R1", kPadR1},     {"START", kPadStart}, {"BACK", kPadBack},
};

bool IsSpace(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

std::string Trim(const std::string& s, size_t begin, size_t end) {
    while (begin < end && IsSpace(s[begin])) ++begin;
    while (end > begin && IsSpace(s[end - 1])) --end;
    return s.substr(begin, end - begin);
}

bool ParseButton(const std::string& tok, uint16_t& out) {
    for (const ButtonName& b : kButtonNames) {
        const char* n = b.name;
        size_t i = 0;
        for (; i < tok.size() && n[i]; ++i) {
            if (std::toupper(static_cast<unsigned char>(tok[i])) != n[i]) break;
        }
        if (i == tok.size() && n[i] == '\0') {
            out = b.bit;
            return true;
        }
    }
    return false;
}

bool ParseU32(const std::string& tok, uint32_t& out) {
    if (tok.empty()) return false;
    uint64_t v = 0;
    for (char c : tok) {
        if (c < '0' || c > '9') return false;
        v = v * 10u + uint64_t(c - '0');
        if (v > 0xFFFFFFFFull) return false;
    }
    out = uint32_t(v);
    return true;
}

bool Fail(std::string* error, size_t index, const std::string& item, const char* why) {
    if (error) *error = "pad script item " + std::to_string(index) + " '" + item + "': " + why;
    return false;
}

}  // namespace

void PadReset(uint16_t held, bool prime_held) {
    g_prev_mask = prime_held ? held : uint16_t(0);
    g_primed = true;
}

void PadSyncBackendFlag(ImGuiIO& io, bool connected) {
    if (connected) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    else io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
}

PadEvents PadFeed(ImGuiIO& io, uint16_t held, bool connected) {
    // On disconnect every key below is released on the same call, and HasGamepad is cleared so ImGui
    // stops gamepad navigation until a pad is back.
    if (!connected) {
        held = 0;
        io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    }
    // First call after PadRelease (or ever): prime from what is physically held now, so a chord held
    // while the UI opens is not seen as a fresh press.
    if (!g_primed) {
        g_prev_mask = held;
        g_primed = true;
    }
    const uint16_t pressed = uint16_t(held & ~g_prev_mask);
    g_prev_mask = held;

    // ImGui drops events that do not change a key's state, so feeding every call does not grow its queue.
    for (const KeyMap& k : kKeyMap) io.AddKeyEvent(k.key, (held & k.bit) != 0);

    PadEvents ev{};
    ev.page_prev = (pressed & kPadL1) != 0;
    ev.page_next = (pressed & kPadR1) != 0;
    ev.start = (pressed & kPadStart) != 0;
    ev.back = (pressed & kPadBack) != 0;
    ev.confirm = (pressed & kPadA) != 0;
    ev.cancel = (pressed & kPadB) != 0;
    return ev;
}

void PadRelease(ImGuiIO& io) {
    for (const KeyMap& k : kKeyMap) io.AddKeyEvent(k.key, false);
    // Next PadFeed primes from whatever is held then, so a held chord isn't seen as a fresh press.
    g_primed = false;
}

bool ParsePadScript(const std::string& text, std::vector<PadScriptStep>& out, std::string* error) {
    out.clear();
    if (error) error->clear();
    if (Trim(text, 0, text.size()).empty()) return true;

    std::vector<PadScriptStep> steps;
    size_t pos = 0;
    size_t index = 0;
    while (true) {
        ++index;
        size_t comma = text.find(',', pos);
        size_t end = comma == std::string::npos ? text.size() : comma;
        const std::string item = Trim(text, pos, end);
        if (item.empty()) return Fail(error, index, item, "empty item");

        const size_t at = item.find('@');
        if (at == std::string::npos) return Fail(error, index, item, "expected BUTTON@FRAME");
        PadScriptStep step;
        if (!ParseButton(Trim(item, 0, at), step.button)) return Fail(error, index, item, "unknown button");

        const size_t plus = item.find('+', at + 1);
        const size_t frame_end = plus == std::string::npos ? item.size() : plus;
        if (!ParseU32(Trim(item, at + 1, frame_end), step.frame)) {
            return Fail(error, index, item, "bad frame number");
        }
        if (plus != std::string::npos) {
            if (!ParseU32(Trim(item, plus + 1, item.size()), step.hold)) {
                return Fail(error, index, item, "bad hold count");
            }
            if (step.hold == 0) return Fail(error, index, item, "hold must be at least 1");
        }
        steps.push_back(step);

        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    out = std::move(steps);
    return true;
}

uint16_t PadScriptMask(const std::vector<PadScriptStep>& steps, uint32_t frame) {
    uint16_t mask = 0;
    for (const PadScriptStep& s : steps) {
        if (frame >= s.frame && uint64_t(frame) < uint64_t(s.frame) + uint64_t(s.hold)) mask |= s.button;
    }
    return mask;
}

}  // namespace ui_kit
