// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: screenshot output (contract stub; the motion + pad + capture workstream replaces this file).

#include "kit_capture.h"

namespace ui_kit {

bool WriteBmp32(const std::filesystem::path&, uint32_t, uint32_t, const uint8_t*, uint32_t, bool, bool) {
    return false;
}

std::filesystem::path SequenceFramePath(const std::filesystem::path& dir, uint32_t) { return dir; }

}  // namespace ui_kit
