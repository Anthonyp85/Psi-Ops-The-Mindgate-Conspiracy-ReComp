// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: backdrop. A procedural, per-game background is generated on the CPU, blurred once, and the
// shell's fixed panes are composited into the same image. The host uploads it as one opaque texture and
// draws it 1:1, which is a plain blit even on SDL's software renderer. Core tier.

#pragma once

#include <cstdint>
#include <vector>

#include <imgui.h>

#include "kit_draw.h"
#include "kit_tokens.h"

namespace ui_kit {

// 8-bit RGBA image, row-major, top-down. Pixel value is R | G << 8 | B << 16 | A << 24 (same as IM_COL32).
struct ImageRGBA8 {
    int w = 0;
    int h = 0;
    std::vector<uint32_t> px;
    bool Empty() const { return w <= 0 || h <= 0 || px.size() != size_t(w) * size_t(h); }
};

enum class BackdropBlur : uint8_t { Off, Light, Strong };

// Fills `out` (w x h pixels, opaque) with the brand's procedural backdrop. Deterministic for a given
// brand (motif, seed, accent), theme and size. Internally renders at reduced resolution, blurs, upsamples
// and dithers so dark gradients do not band.
void GenerateBackdrop(const GameBrand& brand, const Theme& theme, int w, int h, BackdropBlur blur,
                      ImageRGBA8& out);

// Prepares a user-supplied picture as a backdrop: cover-fits `src` into w x h, darkens it toward the theme
// base so text stays readable, applies `blur`. `src` is not modified.
void PrepareUserBackdrop(const ImageRGBA8& src, const Theme& theme, int w, int h, BackdropBlur blur,
                         ImageRGBA8& out);

// A fixed pane to bake into the backdrop (title bar, navigation rail, content well, status bar).
struct ChromeRect {
    ImVec2 a;
    ImVec2 b;
    float rounding = 0.0f;
    draw::Glass glass = draw::Glass::Normal;
    bool shadow = false;
    bool border = true;
};
// Alpha-composites anti-aliased panes into `image` in place, using the theme's glass colours.
void ComposeChrome(ImageRGBA8& image, const Theme& theme, const ChromeRect* rects, int count);

// Separable box blur, `passes` iterations (3 approximates a Gaussian). In place.
void BoxBlur(ImageRGBA8& image, int radius, int passes = 3);
// Bilinear resize into `out`.
void Resize(const ImageRGBA8& src, int w, int h, ImageRGBA8& out);

// ---- Host texture interface -------------------------------------------------------------------------

struct Texture {
    ImTextureID id = nullptr;  // pass to ImDrawList::AddImage
    int w = 0;
    int h = 0;
    uint32_t slot = 0;         // backend bookkeeping (e.g. descriptor index)
    bool Valid() const { return id != nullptr; }
};

// Implemented once per host (D3D12, SDL_Renderer, Vulkan...). All calls happen on the UI thread.
class TextureBackend {
public:
    virtual ~TextureBackend() = default;
    // Synchronous upload. `opaque` lets the backend disable blending for this texture.
    virtual bool Create(const ImageRGBA8& image, bool opaque, Texture& out) = 0;
    // The host guarantees the GPU is idle. Safe to call with an invalid texture.
    virtual void Destroy(Texture& texture) = 0;
    // True for CPU rasterisers; the game uses it to choose RenderTier::Software.
    virtual bool IsSoftware() const = 0;
};

}  // namespace ui_kit
