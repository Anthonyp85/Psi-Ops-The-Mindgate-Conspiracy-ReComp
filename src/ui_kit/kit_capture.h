// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: screenshot output for the headless launcher tests and motion review. Core tier.

#pragma once

#include <cstdint>
#include <filesystem>

namespace ui_kit {

// Writes a 32-bit uncompressed bottom-up BMP with alpha forced to 255. `pixels` is BGRA unless is_rgba.
// `top_down` describes the source row order. Creates parent directories. Returns false on any I/O error.
bool WriteBmp32(const std::filesystem::path& path, uint32_t width, uint32_t height, const uint8_t* pixels,
                uint32_t row_pitch, bool is_rgba, bool top_down);

// Path of frame `index` in a frame-sequence capture: <dir>/frame_000.bmp, frame_001.bmp, ...
std::filesystem::path SequenceFramePath(const std::filesystem::path& dir, uint32_t index);

}  // namespace ui_kit
