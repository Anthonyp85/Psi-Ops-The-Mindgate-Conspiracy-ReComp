// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: screenshot output. WriteBmp32 matches the launcher's original BMP writer byte for byte.

#include "kit_capture.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <system_error>
#include <vector>

namespace ui_kit {

namespace fs = std::filesystem;

bool WriteBmp32(const fs::path& path, uint32_t width, uint32_t height, const uint8_t* pixels, uint32_t row_pitch,
                bool is_rgba, bool top_down) {
    if (!pixels || width == 0 || height == 0) return false;
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);

    const uint32_t dst_stride = width * 4u;
    const uint32_t img_bytes = dst_stride * height;
    const uint32_t file_bytes = 54u + img_bytes;

    uint8_t hdr[54] = {};
    hdr[0] = 'B';
    hdr[1] = 'M';
    std::memcpy(hdr + 2, &file_bytes, 4);
    uint32_t off = 54u;
    std::memcpy(hdr + 10, &off, 4);
    uint32_t dib = 40u;
    std::memcpy(hdr + 14, &dib, 4);
    int32_t w_i = int32_t(width);
    int32_t h_i = int32_t(height);  // positive = standard bottom-up BMP
    std::memcpy(hdr + 18, &w_i, 4);
    std::memcpy(hdr + 22, &h_i, 4);
    uint16_t planes = 1, bpp = 32;
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &img_bytes, 4);

    // std::ofstream on the path itself so wide (non-ACP) paths open correctly on Windows.
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));

    std::vector<uint8_t> row(dst_stride);
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t src_y = top_down ? (height - 1u - y) : y;
        const uint8_t* src = pixels + size_t(src_y) * row_pitch;
        if (is_rgba) {
            for (uint32_t x = 0; x < width; ++x) {
                row[x * 4 + 0] = src[x * 4 + 2];
                row[x * 4 + 1] = src[x * 4 + 1];
                row[x * 4 + 2] = src[x * 4 + 0];
                row[x * 4 + 3] = 255;
            }
        } else {
            for (uint32_t x = 0; x < width; ++x) {
                row[x * 4 + 0] = src[x * 4 + 0];
                row[x * 4 + 1] = src[x * 4 + 1];
                row[x * 4 + 2] = src[x * 4 + 2];
                row[x * 4 + 3] = 255;
            }
        }
        f.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size()));
    }
    return bool(f);
}

fs::path SequenceFramePath(const fs::path& dir, uint32_t index) {
    char name[32];
    std::snprintf(name, sizeof(name), "frame_%03u.bmp", static_cast<unsigned>(index));
    return dir / name;
}

}  // namespace ui_kit
