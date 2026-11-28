// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: backdrop (contract stub; the backdrop workstream replaces this file).

#include "kit_backdrop.h"

namespace ui_kit {

void GenerateBackdrop(const GameBrand&, const Theme&, int, int, BackdropBlur, ImageRGBA8& out) { out = ImageRGBA8{}; }
void PrepareUserBackdrop(const ImageRGBA8&, const Theme&, int, int, BackdropBlur, ImageRGBA8& out) {
    out = ImageRGBA8{};
}
void ComposeChrome(ImageRGBA8&, const Theme&, const ChromeRect*, int) {}
void BoxBlur(ImageRGBA8&, int, int) {}
void Resize(const ImageRGBA8&, int, int, ImageRGBA8& out) { out = ImageRGBA8{}; }

}  // namespace ui_kit
