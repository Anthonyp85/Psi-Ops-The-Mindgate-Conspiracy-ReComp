// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: gamepad bridge (contract stub; the motion + pad + capture workstream replaces this file).

#include "kit_pad.h"

namespace ui_kit {

void PadReset(uint16_t, bool) {}
void PadSyncBackendFlag(ImGuiIO&, bool) {}
PadEvents PadFeed(ImGuiIO&, uint16_t, bool) { return PadEvents{}; }
void PadRelease(ImGuiIO&) {}

bool ParsePadScript(const std::string&, std::vector<PadScriptStep>& out, std::string*) {
    out.clear();
    return true;
}
uint16_t PadScriptMask(const std::vector<PadScriptStep>&, uint32_t) { return 0; }

}  // namespace ui_kit
