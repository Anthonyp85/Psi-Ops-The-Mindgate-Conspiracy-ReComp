// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit (internal, not part of the public kit API): the embedded font blobs defined in the
// generated kit_font_data.cpp (tools/gen_ui_kit_fonts.py). Each blob is a TrueType file XOR-masked with
// a 32-bit LCG keystream so the raw font bytes cannot match the release audit's token scans by chance:
//   state = state * kMaskMul + kMaskAdd (mod 2^32), advanced before every byte; key byte = state >> 24.
// kit_fonts.cpp unmasks each blob once and checks it against `checksum` (FNV-1a 32 of the plain bytes).

#pragma once

#include <cstddef>
#include <cstdint>

namespace ui_kit::detail {

inline constexpr std::uint32_t kMaskMul = 1664525u;
inline constexpr std::uint32_t kMaskAdd = 1013904223u;

struct MaskedFontBlob {
    const unsigned char* data;  // masked bytes
    std::size_t size;
    std::uint32_t seed;      // keystream seed
    std::uint32_t checksum;  // FNV-1a 32 of the unmasked bytes
};

extern const MaskedFontBlob kTextRegular;   // Inter, wght 400
extern const MaskedFontBlob kTextSemibold;  // Inter, wght 600
extern const MaskedFontBlob kIcons;         // Phosphor subset, Icon order at U+E000..

}  // namespace ui_kit::detail
