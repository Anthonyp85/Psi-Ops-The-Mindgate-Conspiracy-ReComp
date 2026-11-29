// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: backdrop. Everything here runs once per backdrop change on the UI thread, on the CPU, so the
// result can be drawn as one opaque texture even by SDL's software renderer.
//
// Pipeline (GenerateBackdrop): render at reduced resolution into three float planes (gamma-encoded sRGB,
// 0..255) -> theme base colour, soft accent-derived glows, the brand motif drawn faintly -> separable box blur
// (3 passes approximate a Gaussian) -> brightness limiter (scales the image toward the base until the
// luminance limits hold) -> bilinear upsample fused with a gentle vignette and an 8x8 ordered dither.
// PrepareUserBackdrop runs the same tail on a cover-fitted, area-resampled user picture.
//
// Compositing follows the kit convention (kit_tokens.cpp): straight alpha, component-wise on gamma-encoded
// sRGB, which is what the ImGui renderers do, so baked panes match panes drawn live.
//
// Determinism: the per-pixel work uses only IEEE basic operations (+ - * / sqrt, floor) and integer hashing;
// the sine used by the motifs is a local polynomial, not the C library's. Library transcendental functions
// (pow, cbrt, atan2, cos, sin) are used only to derive a handful of colours and lookup tables, and the
// derived colours are quantised, so standard-library differences are very unlikely to reach the pixels.

#include "kit_backdrop.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ui_kit {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kMaxSide = 16384;  // larger requests produce an empty image instead of a huge allocation

// ---------------------------------------------------------------------------------------------------------
// Small utilities

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float Smooth(float t) {
    t = Clamp01(t);
    return t * t * (3.0f - 2.0f * t);
}
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }

inline uint32_t Fmix(uint32_t h) {
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}
// Deterministic per-seed random stream: value `index` of stream `seed`, in [0, 1).
inline float Rand(uint32_t seed, uint32_t index) {
    const uint32_t h = Fmix(seed * 0x9E3779B9u ^ Fmix(index + 0x632BE5ABu));
    return float(h >> 8) * (1.0f / 16777216.0f);
}
inline float RandRange(uint32_t seed, uint32_t index, float lo, float hi) { return lo + (hi - lo) * Rand(seed, index); }

// sin(2 pi t) with a local odd polynomial (Taylor to x^11 on [-pi/2, pi/2], |error| < 1e-7). Identical on
// every IEEE platform, unlike std::sin.
float Sin2Pi(float t) {
    t -= std::floor(t);
    float x = t * (2.0f * kPi);
    if (x > kPi) x -= 2.0f * kPi;
    if (x > 0.5f * kPi) x = kPi - x;
    else if (x < -0.5f * kPi) x = -kPi - x;
    const float x2 = x * x;
    return x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f +
                x2 * (1.0f / 362880.0f + x2 * (-1.0f / 39916800.0f))))));
}
inline float Cos2Pi(float t) { return Sin2Pi(t + 0.25f); }

// ---------------------------------------------------------------------------------------------------------
// Colour (a local OKLab round trip; only used for a few colours per backdrop)

struct Rgb {
    float r = 0, g = 0, b = 0;  // gamma-encoded sRGB, 0..255
};

inline Rgb Unpack(ImU32 c) {
    return {float((c >> IM_COL32_R_SHIFT) & 0xFF), float((c >> IM_COL32_G_SHIFT) & 0xFF),
            float((c >> IM_COL32_B_SHIFT) & 0xFF)};
}
inline float AlphaOf(ImU32 c) { return float((c >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f; }

float SrgbToLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float LinearToSrgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }

struct Lch {
    float L = 0, C = 0, h = 0;  // OKLCH, h in radians
};

Lch ToLch(ImU32 c) {
    const Rgb s = Unpack(c);
    const float r = SrgbToLinear(s.r / 255.0f), g = SrgbToLinear(s.g / 255.0f), b = SrgbToLinear(s.b / 255.0f);
    const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float q = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    const float L = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * q;
    const float A = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * q;
    const float B = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * q;
    return {L, std::sqrt(A * A + B * B), std::atan2(B, A)};
}

void LchToLinear(const Lch& c, float chroma, float& r, float& g, float& b) {
    const float A = chroma * std::cos(c.h), B = chroma * std::sin(c.h);
    const float l_ = c.L + 0.3963377774f * A + 0.2158037573f * B;
    const float m_ = c.L - 0.1055613458f * A - 0.0638541728f * B;
    const float s_ = c.L - 0.0894841775f * A - 1.2914855480f * B;
    const float l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;
    r = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

// OKLCH -> gamma sRGB 0..255, gamut-mapped by reducing chroma, quantised to 1/16 of an 8-bit step so that
// last-bit differences between maths libraries do not propagate into the image.
Rgb FromLch(Lch c) {
    c.L = Clamp01(c.L);
    c.C = std::max(0.0f, c.C);
    auto in_gamut = [](float r, float g, float b) {
        const float e = 1e-4f;
        return r >= -e && r <= 1.0f + e && g >= -e && g <= 1.0f + e && b >= -e && b <= 1.0f + e;
    };
    float r, g, b;
    LchToLinear(c, c.C, r, g, b);
    if (!in_gamut(r, g, b)) {
        float lo = 0.0f, hi = c.C;
        for (int i = 0; i < 20; ++i) {
            const float mid = 0.5f * (lo + hi);
            LchToLinear(c, mid, r, g, b);
            if (in_gamut(r, g, b)) lo = mid; else hi = mid;
        }
        LchToLinear(c, lo, r, g, b);
    }
    auto q = [](float lin) { return std::round(LinearToSrgb(Clamp01(lin)) * 255.0f * 16.0f) / 16.0f; };
    return {q(r), q(g), q(b)};
}

// OKLCH hue band (degrees) where dark colours turn into brown or olive.
constexpr float kMudLo = 50.0f, kMudHi = 125.0f;
constexpr float kMudEdgeLo = 28.0f, kMudEdgeHi = 145.0f;  // where a displaced hue lands

inline float HueDeg(float h) {
    float d = std::fmod(h * (180.0f / kPi), 360.0f);
    return d < 0.0f ? d + 360.0f : d;
}
inline bool InMudBand(float h) {
    const float d = HueDeg(h);
    return d > kMudLo && d < kMudHi;
}
// Returns hue + shift, or hue - shift, or the nearest hue just outside the mud band (radians, unwrapped).
float NeighbourHue(float hue, float shift) {
    if (!InMudBand(hue + shift)) return hue + shift;
    if (!InMudBand(hue - shift)) return hue - shift;
    const float d = HueDeg(hue);
    const float down = d - kMudEdgeLo, up = kMudEdgeHi - d;
    return down <= up ? hue - down * (kPi / 180.0f) : hue + up * (kPi / 180.0f);
}

// Relative luminance of a gamma 0..255 colour, via a table (1024 segments, linear interpolation).
struct LumTable {
    float t[1026];
    LumTable() {
        for (int i = 0; i <= 1025; ++i) t[i] = SrgbToLinear(std::min(1.0f, float(i) / 1024.0f));
    }
    float Channel(float v) const {
        const float x = std::clamp(v, 0.0f, 255.0f) * (1024.0f / 255.0f);
        const int i = int(x);
        return t[i] + (t[i + 1] - t[i]) * (x - float(i));
    }
    float Lum(float r, float g, float b) const {
        return 0.2126f * Channel(r) + 0.7152f * Channel(g) + 0.0722f * Channel(b);
    }
};
const LumTable& Lut() {
    static const LumTable table;
    return table;
}

// ---------------------------------------------------------------------------------------------------------
// Float planes

struct Planes {
    int w = 0, h = 0;
    std::vector<float> c[3];
    void Init(int width, int height, const Rgb& fill) {
        w = width;
        h = height;
        const size_t n = size_t(w) * size_t(h);
        c[0].assign(n, fill.r);
        c[1].assign(n, fill.g);
        c[2].assign(n, fill.b);
    }
};

// Running-sum box blur of one plane, edge-clamped, `passes` times. `scratch` holds w*h floats.
void BlurPlane(float* p, int w, int h, int radius, int passes, std::vector<float>& scratch) {
    if (w <= 0 || h <= 0 || radius <= 0 || passes <= 0) return;
    radius = std::min(radius, 1 << 14);
    const float inv = 1.0f / float(2 * radius + 1);
    scratch.resize(size_t(w) * size_t(h));
    std::vector<float> colsum(static_cast<size_t>(w));
    for (int pass = 0; pass < passes; ++pass) {
        // Horizontal: p -> scratch.
        for (int y = 0; y < h; ++y) {
            const float* src = p + size_t(y) * size_t(w);
            float* dst = scratch.data() + size_t(y) * size_t(w);
            float sum = src[0] * float(radius + 1);
            for (int i = 1; i <= radius; ++i) sum += src[std::min(i, w - 1)];
            for (int x = 0; x < w; ++x) {
                dst[x] = sum * inv;
                sum += src[std::min(x + radius + 1, w - 1)] - src[std::max(x - radius, 0)];
            }
        }
        // Vertical, row-oriented for cache friendliness: scratch -> p.
        auto row = [&](int y) { return scratch.data() + size_t(std::clamp(y, 0, h - 1)) * size_t(w); };
        {
            const float* r0 = row(0);
            for (int x = 0; x < w; ++x) colsum[x] = r0[x] * float(radius + 1);
            for (int i = 1; i <= radius; ++i) {
                const float* ri = row(i);
                for (int x = 0; x < w; ++x) colsum[x] += ri[x];
            }
        }
        for (int y = 0; y < h; ++y) {
            float* dst = p + size_t(y) * size_t(w);
            const float* add = row(y + radius + 1);
            const float* sub = row(y - radius);
            for (int x = 0; x < w; ++x) {
                dst[x] = colsum[x] * inv;
                colsum[x] += add[x] - sub[x];
            }
        }
    }
}

// Working resolution for a blur level: Strong renders at ~1/4 linear, Light at ~1/2, Off at full size; the
// short side never drops below 160 px (or the output size, if that is smaller).
void WorkSize(int w, int h, BackdropBlur blur, int& lw, int& lh) {
    float f = blur == BackdropBlur::Strong ? 0.25f : (blur == BackdropBlur::Light ? 0.5f : 1.0f);
    const int s = std::min(w, h);
    if (float(s) * f < 160.0f) f = std::min(1.0f, 160.0f / float(s));
    lw = std::clamp(int(std::lround(float(w) * f)), 1, w);
    lh = std::clamp(int(std::lround(float(h) * f)), 1, h);
}

// Blur radius in working pixels, proportional to the image so the look is resolution independent. Three box
// passes of radius r give a near-Gaussian with sigma ~ r: Strong ~ 2.2 % of the short side (about 18 px at
// 800 px), Light ~ 0.8 % (about 6 px at 800 px).
int BlurRadius(int lw, int lh, BackdropBlur blur) {
    const float s = float(std::min(lw, lh));
    if (blur == BackdropBlur::Strong) return std::max(2, int(std::lround(s * 0.022f)));
    if (blur == BackdropBlur::Light) return std::max(1, int(std::lround(s * 0.008f)));
    return 0;
}

void BlurPlanes(Planes& pl, int radius) {
    if (radius <= 0) return;
    std::vector<float> scratch;
    for (auto& c : pl.c) BlurPlane(c.data(), pl.w, pl.h, radius, 3, scratch);
}

// Luminance limits for everything behind text. Margins leave room for the dither (+0.5 step at most).
constexpr float kMaxLum = 0.068f;
constexpr float kMeanLum = 0.0165f;

// Finds the largest k in [0, 1] such that base + k * (p - base) meets the limits, and applies it.
void LimitBrightness(Planes& pl, const Rgb& base) {
    const LumTable& lut = Lut();
    const size_t n = size_t(pl.w) * size_t(pl.h);
    if (n == 0) return;
    const float* r = pl.c[0].data();
    const float* g = pl.c[1].data();
    const float* b = pl.c[2].data();
    auto ok = [&](float k) {
        double sum = 0.0;
        float mx = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            const float l = lut.Lum(base.r + k * (r[i] - base.r), base.g + k * (g[i] - base.g),
                                    base.b + k * (b[i] - base.b));
            sum += double(l);
            mx = std::max(mx, l);
        }
        return mx <= kMaxLum && sum / double(n) <= double(kMeanLum);
    };
    if (ok(1.0f)) return;
    float lo = 0.0f, hi = 1.0f;
    for (int it = 0; it < 14; ++it) {
        const float mid = 0.5f * (lo + hi);
        if (ok(mid)) lo = mid; else hi = mid;
    }
    const float k = lo;
    const float bc[3] = {base.r, base.g, base.b};
    for (int ch = 0; ch < 3; ++ch) {
        float* p = pl.c[ch].data();
        for (size_t i = 0; i < n; ++i) p[i] = bc[ch] + k * (p[i] - bc[ch]);
    }
}

constexpr uint8_t kBayer8[64] = {
    0,  32, 8,  40, 2,  34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4,  36, 14, 46, 6,  38,
    60, 28, 52, 20, 62, 30, 54, 22, 3,  35, 11, 43, 1,  33, 9,  41, 51, 19, 59, 27, 49, 17, 57, 25,
    15, 47, 7,  39, 13, 45, 5,  37, 63, 31, 55, 23, 61, 29, 53, 21};

// Bilinear upsample of the working planes to w x h, fused with the vignette and the ordered dither.
void Finish(const Planes& pl, int w, int h, ImageRGBA8& out) {
    out.w = w;
    out.h = h;
    out.px.resize(size_t(w) * size_t(h));
    const int lw = pl.w, lh = pl.h;
    std::vector<int> x0(static_cast<size_t>(w)), x1(static_cast<size_t>(w));
    std::vector<float> fx(static_cast<size_t>(w)), vx(static_cast<size_t>(w));
    const float sx = float(lw) / float(w), sy = float(lh) / float(h);
    for (int x = 0; x < w; ++x) {
        const float s = std::clamp((float(x) + 0.5f) * sx - 0.5f, 0.0f, float(lw - 1));
        const int i = std::min(int(s), lw - 1);
        x0[x] = i;
        x1[x] = std::min(i + 1, lw - 1);
        fx[x] = s - float(i);
        const float nx = (float(x) + 0.5f) / float(w) * 2.0f - 1.0f;
        vx[x] = nx * nx;
    }
    float dither[64];
    for (int i = 0; i < 64; ++i) dither[i] = (float(kBayer8[i]) + 0.5f) / 64.0f - 0.5f + 0.5f;  // + 0.5 = rounding
    std::vector<float> row[3];
    for (auto& r : row) r.resize(size_t(lw));
    for (int y = 0; y < h; ++y) {
        const float s = std::clamp((float(y) + 0.5f) * sy - 0.5f, 0.0f, float(lh - 1));
        const int j0 = std::min(int(s), lh - 1), j1 = std::min(j0 + 1, lh - 1);
        const float fy = s - float(j0);
        for (int ch = 0; ch < 3; ++ch) {
            const float* a = pl.c[ch].data() + size_t(j0) * size_t(lw);
            const float* b = pl.c[ch].data() + size_t(j1) * size_t(lw);
            float* d = row[ch].data();
            for (int i = 0; i < lw; ++i) d[i] = a[i] + (b[i] - a[i]) * fy;
        }
        const float ny = (float(y) + 0.5f) / float(h) * 2.0f - 1.0f;
        const float vy = ny * ny;
        const float* dr = dither + (y & 7) * 8;
        const float* R = row[0].data();
        const float* G = row[1].data();
        const float* B = row[2].data();
        uint32_t* dst = out.px.data() + size_t(y) * size_t(w);
        for (int x = 0; x < w; ++x) {
            const int i0 = x0[x], i1 = x1[x];
            const float f = fx[x];
            // Vignette: 0 inside an ellipse of half the frame, easing to -26 % in the corners.
            const float t = Clamp01((vx[x] + vy - 0.30f) * (1.0f / 1.70f));
            const float vig = 1.0f - 0.26f * t * t * (3.0f - 2.0f * t);
            const float dd = dr[x & 7];
            const float r = (R[i0] + (R[i1] - R[i0]) * f) * vig + dd;
            const float g = (G[i0] + (G[i1] - G[i0]) * f) * vig + dd;
            const float b = (B[i0] + (B[i1] - B[i0]) * f) * vig + dd;
            const uint32_t ri = uint32_t(std::clamp(r, 0.0f, 255.0f));
            const uint32_t gi = uint32_t(std::clamp(g, 0.0f, 255.0f));
            const uint32_t bi = uint32_t(std::clamp(b, 0.0f, 255.0f));
            dst[x] = (ri << IM_COL32_R_SHIFT) | (gi << IM_COL32_G_SHIFT) | (bi << IM_COL32_B_SHIFT) |
                     (0xFFu << IM_COL32_A_SHIFT);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------
// Procedural content. Coordinates are in units of the working image's short side, so a motif looks the same
// at every resolution: u = x / S, v = y / S, with W = lw / S and H = lh / S.

struct Space {
    int w = 0, h = 0;
    float S = 1.0f, W = 1.0f, H = 1.0f;
};

inline void MixInto(Planes& pl, size_t i, const Rgb& c, float a) {
    pl.c[0][i] += (c.r - pl.c[0][i]) * a;
    pl.c[1][i] += (c.g - pl.c[1][i]) * a;
    pl.c[2][i] += (c.b - pl.c[2][i]) * a;
}

struct GlowSpec {
    float cx, cy;  // centre in units
    float rx, ry;  // radii in units
    float alpha;   // peak mix amount
    Rgb color;
};

// Flat-topped soft glow: weight (1 - d^2)^3 on the normalised ellipse distance; smooth at centre and rim.
void DrawGlow(Planes& pl, const Space& sp, const GlowSpec& g) {
    const float irx = 1.0f / (g.rx * sp.S), iry = 1.0f / (g.ry * sp.S);
    const float cx = g.cx * sp.S, cy = g.cy * sp.S;
    const int y0 = std::max(0, int(std::floor(cy - g.ry * sp.S))), y1 = std::min(sp.h, int(std::ceil(cy + g.ry * sp.S)) + 1);
    const int x0 = std::max(0, int(std::floor(cx - g.rx * sp.S))), x1 = std::min(sp.w, int(std::ceil(cx + g.rx * sp.S)) + 1);
    for (int y = y0; y < y1; ++y) {
        const float dy = (float(y) + 0.5f - cy) * iry;
        const float dy2 = dy * dy;
        if (dy2 >= 1.0f) continue;
        for (int x = x0; x < x1; ++x) {
            const float dx = (float(x) + 0.5f - cx) * irx;
            const float q = dx * dx + dy2;
            if (q >= 1.0f) continue;
            const float f = (1.0f - q);
            MixInto(pl, size_t(y) * size_t(sp.w) + size_t(x), g.color, g.alpha * f * f * f);
        }
    }
}

// Profile of a soft stroke: 1 at the centre line, 0 at |t| >= 1, smooth at both.
inline float Stroke(float t) {
    const float a = 1.0f - t * t;
    return a > 0.0f ? a * a : 0.0f;
}

void MotifRings(Planes& pl, const Space& sp, uint32_t seed, const Rgb& col, float strength) {
    const float cx = sp.W * RandRange(seed, 10, 0.62f, 0.76f);
    const float cy = sp.H * RandRange(seed, 11, 0.30f, 0.46f);
    const float sc = RandRange(seed, 12, 0.92f, 1.12f);
    const float jitter = RandRange(seed, 13, -0.02f, 0.02f);
    const float radius[4] = {0.11f * sc, 0.24f * sc + jitter, 0.39f * sc - jitter, 0.57f * sc};
    const float half[4] = {0.034f, 0.024f, 0.016f, 0.011f};
    const float level[4] = {1.0f, 0.86f, 0.72f, 0.58f};
    const float iS = 1.0f / sp.S;
    for (int y = 0; y < sp.h; ++y) {
        const float v = (float(y) + 0.5f) * iS - cy;
        for (int x = 0; x < sp.w; ++x) {
            const float u = (float(x) + 0.5f) * iS - cx;
            const float d = std::sqrt(u * u + v * v);
            float m = 0.0f;
            for (int k = 0; k < 4; ++k) m += level[k] * Stroke((d - radius[k]) / half[k]);
            if (m > 0.0f) MixInto(pl, size_t(y) * size_t(sp.w) + size_t(x), col, strength * std::min(m, 1.0f));
        }
    }
}

void MotifWaves(Planes& pl, const Space& sp, uint32_t seed, const Rgb& col, float strength) {
    constexpr int kBands = 4;
    struct Band {
        float y0, a1, f1, p1, a2, f2, p2, half, level;
    } band[kBands];
    const float ph = Rand(seed, 20);
    for (int i = 0; i < kBands; ++i) {
        Band& b = band[i];
        const uint32_t k = 30 + uint32_t(i) * 8;
        if (i == kBands - 1) {
            // One broad, faint band that carries the others.
            b.y0 = sp.H * RandRange(seed, k, 0.70f, 0.78f);
            b.half = 0.10f;
            b.level = 0.30f;
        } else {
            b.y0 = sp.H * (0.56f + 0.13f * float(i) + RandRange(seed, k, -0.03f, 0.03f));
            b.half = 0.026f - 0.006f * float(i);
            b.level = 1.0f - 0.18f * float(i);
        }
        b.a1 = sp.H * RandRange(seed, k + 1, 0.045f, 0.075f);
        b.f1 = RandRange(seed, k + 2, 0.55f, 0.95f) / sp.W;  // cycles per unit
        b.p1 = ph + 0.11f * float(i) + RandRange(seed, k + 3, -0.04f, 0.04f);
        b.a2 = b.a1 * RandRange(seed, k + 4, 0.22f, 0.38f);
        b.f2 = RandRange(seed, k + 5, 1.6f, 2.4f) / sp.W;
        b.p2 = Rand(seed, k + 6);
    }
    // Per column: centre line and the perpendicular-distance correction 1 / sqrt(1 + slope^2).
    std::vector<float> yc(size_t(sp.w) * kBands), corr(size_t(sp.w) * kBands);
    const float iS = 1.0f / sp.S;
    for (int x = 0; x < sp.w; ++x) {
        const float u = (float(x) + 0.5f) * iS;
        for (int i = 0; i < kBands; ++i) {
            const Band& b = band[i];
            const float t1 = u * b.f1 + b.p1, t2 = u * b.f2 + b.p2;
            yc[size_t(x) * kBands + i] = b.y0 + b.a1 * Sin2Pi(t1) + b.a2 * Sin2Pi(t2);
            const float slope = 2.0f * kPi * (b.a1 * b.f1 * Cos2Pi(t1) + b.a2 * b.f2 * Cos2Pi(t2));
            corr[size_t(x) * kBands + i] = 1.0f / (std::sqrt(1.0f + slope * slope) * b.half);
        }
    }
    for (int y = 0; y < sp.h; ++y) {
        const float v = (float(y) + 0.5f) * iS;
        for (int x = 0; x < sp.w; ++x) {
            float m = 0.0f;
            for (int i = 0; i < kBands; ++i) {
                const size_t k = size_t(x) * kBands + size_t(i);
                m += band[i].level * Stroke((v - yc[k]) * corr[k]);
            }
            if (m > 0.0f) MixInto(pl, size_t(y) * size_t(sp.w) + size_t(x), col, strength * std::min(m, 1.0f));
        }
    }
}

// Perspective floor grid, rotated in the ground plane, lines of constant world width that fade with depth.
void MotifGrid(Planes& pl, const Space& sp, uint32_t seed, const Rgb& col, float strength, float thick) {
    const float horizon = sp.H * RandRange(seed, 40, 0.44f, 0.54f);
    const float cx = sp.W * RandRange(seed, 41, 0.40f, 0.60f);
    const float theta = RandRange(seed, 42, 0.035f, 0.075f) * (Rand(seed, 43) < 0.5f ? -1.0f : 1.0f);  // turns
    const float cs = Cos2Pi(theta), sn = Sin2Pi(theta);
    const float cam = 0.30f;    // camera height
    const float cell = 0.22f;   // world units between lines
    const float halfw = 0.018f * thick;  // world half-width of a line
    const float offx = Rand(seed, 44), offz = Rand(seed, 45);
    const float iS = 1.0f / sp.S;
    const float icell = 1.0f / cell;
    const float hline = 0.035f;  // half-height of the soft horizon line
    const int ystart = std::max(0, int(std::floor((horizon - hline) * sp.S)));
    for (int y = ystart; y < sp.h; ++y) {
        const float dy = (float(y) + 0.5f) * iS - horizon;
        const float horizon_m = 0.55f * Stroke(dy / hline);
        const float Z = cam / std::max(dy, 1e-4f);
        const float fade = 1.0f / (1.0f + 0.55f * Z * Z);         // depth fade
        const float hz = Smooth((dy * sp.S - 1.5f) * 0.25f);       // no aliasing right at the horizon
        if (dy <= 1e-4f || fade * hz < 1e-3f) {
            if (horizon_m <= 0.0f) continue;
            for (int x = 0; x < sp.w; ++x) MixInto(pl, size_t(y) * size_t(sp.w) + size_t(x), col, strength * horizon_m);
            continue;
        }
        for (int x = 0; x < sp.w; ++x) {
            const float X = ((float(x) + 0.5f) * iS - cx) * Z;
            const float Xr = X * cs - Z * sn, Zr = X * sn + Z * cs;
            // Screen-space gradients of the rotated world coordinates (per pixel).
            const float gxu = cs * Z, gxv = (-X * cs + Z * sn) / dy;
            const float gzu = sn * Z, gzv = (-X * sn - Z * cs) / dy;
            const float gx = std::sqrt(gxu * gxu + gxv * gxv) * iS * icell;
            const float gz = std::sqrt(gzu * gzu + gzv * gzv) * iS * icell;
            float m = 0.0f;
            {
                const float t = Xr * icell + offx;
                const float dist = std::fabs(t - std::floor(t + 0.5f));      // cells
                const float wpx = halfw * icell / gx;                        // half-width in pixels
                const float eff = std::max(wpx, 1.0f);
                m += Stroke(dist / (gx * eff)) * std::min(1.0f, wpx);
            }
            {
                const float t = Zr * icell + offz;
                const float dist = std::fabs(t - std::floor(t + 0.5f));
                // Cross lines are foreshortened on screen; widen them in the world to balance the rails.
                const float wpx = 1.6f * halfw * icell / gz;
                const float eff = std::max(wpx, 1.0f);
                m += Stroke(dist / (gz * eff)) * std::min(1.0f, wpx);
            }
            m = m * fade * hz + horizon_m;
            if (m > 0.0f) MixInto(pl, size_t(y) * size_t(sp.w) + size_t(x), col, strength * std::min(m, 1.0f));
        }
    }
}

inline float Lattice(int ix, int iy, uint32_t s) {
    const uint32_t h = Fmix(uint32_t(ix) * 0x8DA6B343u ^ uint32_t(iy) * 0xD8163841u ^ s * 0xCB1AB31Fu);
    return float(h >> 8) * (1.0f / 16777216.0f);
}
float ValueNoise(float x, float y, uint32_t s) {
    const float fx0 = std::floor(x), fy0 = std::floor(y);
    const int ix = int(fx0), iy = int(fy0);
    float tx = x - fx0, ty = y - fy0;
    tx = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);
    ty = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);
    const float a = Lattice(ix, iy, s), b = Lattice(ix + 1, iy, s);
    const float c = Lattice(ix, iy + 1, s), d = Lattice(ix + 1, iy + 1, s);
    return Lerp(Lerp(a, b, tx), Lerp(c, d, tx), ty);
}

void MotifNebula(Planes& pl, const Space& sp, uint32_t seed, const Rgb& col, const Rgb& col2, float strength) {
    const float f0 = RandRange(seed, 50, 2.4f, 3.0f);
    const float ox = RandRange(seed, 51, 0.0f, 64.0f), oy = RandRange(seed, 52, 0.0f, 64.0f);
    const uint32_t s = Fmix(seed ^ 0xA5A5A5A5u);
    const float iS = 1.0f / sp.S;
    // The clouds gather along a broad diagonal stream (a galactic band) instead of filling the frame evenly.
    const float bx = sp.W * RandRange(seed, 53, 0.45f, 0.62f), by = sp.H * RandRange(seed, 54, 0.40f, 0.58f);
    const float ang = RandRange(seed, 55, 0.04f, 0.10f) * (Rand(seed, 56) < 0.5f ? -1.0f : 1.0f);  // turns
    const float nx = -Sin2Pi(ang), ny = Cos2Pi(ang);  // band normal
    const float band_half = 0.48f;
    for (int y = 0; y < sp.h; ++y) {
        const float v = (float(y) + 0.5f) * iS;
        for (int x = 0; x < sp.w; ++x) {
            const float u = (float(x) + 0.5f) * iS;
            const float band = Stroke(((u - bx) * nx + (v - by) * ny) / band_half);
            if (band <= 0.0f) continue;
            // Low-frequency warp, then four octaves.
            const float wx = ValueNoise(u * 0.9f + ox, v * 0.9f + oy, s + 7u) - 0.5f;
            const float wy = ValueNoise(u * 0.9f + ox + 19.3f, v * 0.9f + oy - 7.1f, s + 8u) - 0.5f;
            float px = (u + 0.55f * wx) * f0 + ox, py = (v + 0.55f * wy) * f0 + oy;
            float n = 0.0f, amp = 0.5f;
            for (int o = 0; o < 4; ++o) {
                n += amp * ValueNoise(px, py, s + uint32_t(o));
                px = px * 2.03f + 1.7f;
                py = py * 2.03f - 3.1f;
                amp *= 0.5f;
            }
            n = n * (1.0f / 0.9375f) * (0.55f + 0.6f * band);
            // Dense cloud cores over a faint haze, with dark gaps between them.
            const float m = (0.75f * Smooth((n - 0.50f) * (1.0f / 0.24f)) +
                             0.25f * Smooth((n - 0.30f) * (1.0f / 0.40f))) * band;
            if (m <= 0.0f) continue;
            const float t = Clamp01(wx * 1.4f + 0.3f);  // mostly the accent; the neighbour hue in places
            const Rgb c = {Lerp(col.r, col2.r, t), Lerp(col.g, col2.g, t), Lerp(col.b, col2.b, t)};
            MixInto(pl, size_t(y) * size_t(sp.w) + size_t(x), c, strength * m);
        }
    }
}

bool BadSize(int w, int h) { return w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide; }

// ---------------------------------------------------------------------------------------------------------
// Chrome compositing

struct Rgb8 {
    int r, g, b;
};
inline Rgb8 Unpack8(ImU32 c) {
    return {int((c >> IM_COL32_R_SHIFT) & 0xFF), int((c >> IM_COL32_G_SHIFT) & 0xFF), int((c >> IM_COL32_B_SHIFT) & 0xFF)};
}

// Straight-alpha "colour over pixel", alpha in 0..256.
inline uint32_t Blend(uint32_t px, const Rgb8& c, int a) {
    if (a <= 0) return px;
    if (a >= 256) {
        return (uint32_t(c.r) << IM_COL32_R_SHIFT) | (uint32_t(c.g) << IM_COL32_G_SHIFT) |
               (uint32_t(c.b) << IM_COL32_B_SHIFT) | (0xFFu << IM_COL32_A_SHIFT);
    }
    const int ia = 256 - a;
    const int r = int((px >> IM_COL32_R_SHIFT) & 0xFF), g = int((px >> IM_COL32_G_SHIFT) & 0xFF);
    const int b = int((px >> IM_COL32_B_SHIFT) & 0xFF), al = int((px >> IM_COL32_A_SHIFT) & 0xFF);
    const int ro = (r * ia + c.r * a + 128) >> 8;
    const int go = (g * ia + c.g * a + 128) >> 8;
    const int bo = (b * ia + c.b * a + 128) >> 8;
    const int ao = (al * ia + 255 * a + 128) >> 8;
    return (uint32_t(ro) << IM_COL32_R_SHIFT) | (uint32_t(go) << IM_COL32_G_SHIFT) |
           (uint32_t(bo) << IM_COL32_B_SHIFT) | (uint32_t(ao) << IM_COL32_A_SHIFT);
}
inline int A256(float a) { return int(Clamp01(a) * 256.0f + 0.5f); }

// Signed distance from (px, py) to a rounded box (centre c, half extents h, corner radius r); < 0 inside.
inline float RoundedBoxSdf(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::fabs(px - cx) - (hx - r), qy = std::fabs(py - cy) - (hy - r);
    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    const float outside = (ox > 0.0f && oy > 0.0f) ? std::sqrt(ox * ox + oy * oy) : (ox + oy);
    return outside + std::min(std::max(qx, qy), 0.0f) - r;
}

// Keeps far off-screen coordinates in a range where float pixel maths stays exact enough, while leaving
// corners and shadows of any realistically sized pane outside the image where they belong.
inline float ClampCoord(float v, float lim) { return std::clamp(v, -65536.0f, lim + 65536.0f); }

}  // namespace

// -------------------------------------------------------------------------------------------------------------

void GenerateBackdrop(const GameBrand& brand, const Theme& theme, int w, int h, BackdropBlur blur, ImageRGBA8& out) {
    if (BadSize(w, h)) {
        out = ImageRGBA8{};
        return;
    }
    int lw = 0, lh = 0;
    WorkSize(w, h, blur, lw, lh);
    const Rgb base = Unpack(theme.surface_base);
    Planes pl;
    pl.Init(lw, lh, base);
    Space sp;
    sp.w = lw;
    sp.h = lh;
    sp.S = float(std::min(lw, lh));
    sp.W = float(lw) / sp.S;
    sp.H = float(lh) / sp.S;

    const uint32_t seed = Fmix(brand.seed * 0x27D4EB2Fu + uint32_t(brand.motif) * 0x165667B1u + 0x2545F491u);
    const Lch acc = ToLch(brand.accent | IM_COL32(0, 0, 0, 255));
    const float hue = acc.h;
    const float ca = std::min(acc.C, 0.13f);
    // Neighbouring hue for the second glow: +-(28..44) degrees, side chosen by the seed. Dark orange, yellow
    // and olive read as brown mud at these lightness levels, so a neighbour that lands in that band takes
    // the other side, and if both sides are in it (a gold or yellow accent) it moves just past the band edge.
    const float shift = RandRange(seed, 1, 28.0f, 44.0f) * (kPi / 180.0f) * (Rand(seed, 2) < 0.5f ? -1.0f : 1.0f);
    const float hue_b = NeighbourHue(hue, shift);
    const float hue_c = hue - 0.5f * (hue_b - hue);

    const Rgb glow_a = FromLch({0.50f, ca * 0.90f, hue});
    const Rgb glow_b = FromLch({0.36f, ca * 0.85f, hue_b});
    const Rgb glow_c = FromLch({0.44f, ca * 0.70f, InMudBand(hue_c) ? hue : hue_c});
    // The motif is mixed in at low strength, so its colour is a light, fully saturated accent (gamut mapping
    // trims the chroma); a faint stroke of a pale colour would otherwise read as grey haze. A grey accent
    // stays grey.
    const float cm = acc.C < 0.03f ? acc.C : std::max(acc.C, 0.16f);
    const Rgb motif = FromLch({0.80f, cm, hue});
    const Rgb motif2 = FromLch({0.72f, cm, hue_b});

    // Glows: a key light high on one side, a darker neighbour-hue pool low on the other, and a faint third.
    const bool flip = Rand(seed, 3) < 0.5f;
    auto side = [&](float fx) { return flip ? sp.W * (1.0f - fx) : sp.W * fx; };
    GlowSpec ga{side(RandRange(seed, 4, 0.16f, 0.30f)), sp.H * RandRange(seed, 5, 0.02f, 0.14f),
                sp.W * 0.62f, sp.H * 0.78f, InMudBand(hue) ? 0.26f : 0.34f, glow_a};  // dark gold reads as brown: less of it
    GlowSpec gb{side(RandRange(seed, 6, 0.80f, 0.94f)), sp.H * RandRange(seed, 7, 0.88f, 1.02f),
                sp.W * 0.58f, sp.H * 0.88f, 0.46f, glow_b};
    GlowSpec gc{side(RandRange(seed, 8, 0.50f, 0.66f)), sp.H * RandRange(seed, 9, 0.42f, 0.58f),
                sp.W * 0.34f, sp.H * 0.40f, 0.10f, glow_c};
    DrawGlow(pl, sp, gb);
    DrawGlow(pl, sp, ga);
    DrawGlow(pl, sp, gc);

    switch (brand.motif) {
        case BackdropMotif::Rings: MotifRings(pl, sp, seed, motif, 0.15f); break;
        case BackdropMotif::Waves: MotifWaves(pl, sp, seed, motif, 0.16f); break;
        case BackdropMotif::Grid:
            // Thicker lines under heavy blur so the grid still reads as lines, not haze.
            MotifGrid(pl, sp, seed, motif, 0.15f, blur == BackdropBlur::Strong ? 1.6f : (blur == BackdropBlur::Light ? 1.2f : 1.0f));
            break;
        case BackdropMotif::Nebula: MotifNebula(pl, sp, seed, motif, motif2, 0.16f); break;
    }

    BlurPlanes(pl, BlurRadius(lw, lh, blur));
    LimitBrightness(pl, base);
    Finish(pl, w, h, out);
}

void PrepareUserBackdrop(const ImageRGBA8& src, const Theme& theme, int w, int h, BackdropBlur blur,
                         ImageRGBA8& out) {
    if (BadSize(w, h)) {
        out = ImageRGBA8{};
        return;
    }
    const Rgb base = Unpack(theme.surface_base);
    if (src.Empty()) {
        out.w = w;
        out.h = h;
        out.px.assign(size_t(w) * size_t(h), theme.surface_base | IM_COL32(0, 0, 0, 255));
        return;
    }
    int lw = 0, lh = 0;
    WorkSize(w, h, blur, lw, lh);

    // Cover fit: centre crop of the source with the output's aspect ratio.
    const double sa = double(src.w) / double(src.h), ta = double(w) / double(h);
    double cx0 = 0.0, cy0 = 0.0, cw = double(src.w), ch = double(src.h);
    if (sa > ta) {
        cw = double(src.h) * ta;
        cx0 = (double(src.w) - cw) * 0.5;
    } else {
        ch = double(src.w) / ta;
        cy0 = (double(src.h) - ch) * 0.5;
    }

    // Separable resampling weights: area average when shrinking, bilinear when enlarging.
    struct Tap {
        int first = 0;
        std::vector<float> wt;
    };
    auto build = [](int n_out, double start, double len, int n_src) {
        std::vector<Tap> taps(static_cast<size_t>(n_out));
        const double step = len / double(n_out);
        for (int i = 0; i < n_out; ++i) {
            Tap& t = taps[size_t(i)];
            if (step > 1.0) {
                const double a = start + step * double(i), b = a + step;
                const int j0 = std::clamp(int(std::floor(a)), 0, n_src - 1);
                const int j1 = std::clamp(int(std::ceil(b)) - 1, j0, n_src - 1);
                t.first = j0;
                double total = 0.0;
                for (int j = j0; j <= j1; ++j) {
                    const double ov = std::min(b, double(j + 1)) - std::max(a, double(j));
                    t.wt.push_back(float(std::max(ov, 0.0)));
                    total += std::max(ov, 0.0);
                }
                if (total <= 0.0) {
                    t.wt.assign(1, 1.0f);
                } else {
                    for (float& v : t.wt) v = float(double(v) / total);
                }
            } else {
                const double c = std::clamp(start + step * (double(i) + 0.5) - 0.5, 0.0, double(n_src - 1));
                const int j0 = std::min(int(c), n_src - 1);
                const float f = float(c - double(j0));
                t.first = j0;
                if (j0 + 1 < n_src && f > 0.0f) t.wt = {1.0f - f, f};
                else t.wt = {1.0f};
            }
        }
        return taps;
    };
    const std::vector<Tap> tx = build(lw, cx0, cw, src.w);
    const std::vector<Tap> ty = build(lh, cy0, ch, src.h);
    const int ry0 = ty.front().first;
    const int ry1 = ty.back().first + int(ty.back().wt.size());  // exclusive
    const int rows = ry1 - ry0;

    // Horizontal pass over the rows the vertical taps touch.
    std::vector<float> tmp[3];
    for (auto& t : tmp) t.assign(size_t(lw) * size_t(rows), 0.0f);
    for (int r = 0; r < rows; ++r) {
        const uint32_t* s = src.px.data() + size_t(ry0 + r) * size_t(src.w);
        for (int x = 0; x < lw; ++x) {
            const Tap& t = tx[size_t(x)];
            float ar = 0, ag = 0, ab = 0;
            for (size_t k = 0; k < t.wt.size(); ++k) {
                const uint32_t p = s[t.first + int(k)];
                const float wv = t.wt[k];
                ar += wv * float((p >> IM_COL32_R_SHIFT) & 0xFF);
                ag += wv * float((p >> IM_COL32_G_SHIFT) & 0xFF);
                ab += wv * float((p >> IM_COL32_B_SHIFT) & 0xFF);
            }
            const size_t o = size_t(r) * size_t(lw) + size_t(x);
            tmp[0][o] = ar;
            tmp[1][o] = ag;
            tmp[2][o] = ab;
        }
    }
    Planes pl;
    pl.Init(lw, lh, base);
    for (int y = 0; y < lh; ++y) {
        const Tap& t = ty[size_t(y)];
        for (int ch3 = 0; ch3 < 3; ++ch3) {
            float* d = pl.c[ch3].data() + size_t(y) * size_t(lw);
            std::fill(d, d + lw, 0.0f);
            for (size_t k = 0; k < t.wt.size(); ++k) {
                const float* s = tmp[ch3].data() + size_t(t.first + int(k) - ry0) * size_t(lw);
                const float wv = t.wt[k];
                for (int x = 0; x < lw; ++x) d[x] += wv * s[x];
            }
        }
    }

    // Calm the picture: 30 % desaturation and a fixed 45 % mix toward the theme base, then blur, then the
    // limiter scales it further toward the base as far as this particular picture needs.
    const size_t n = size_t(lw) * size_t(lh);
    for (size_t i = 0; i < n; ++i) {
        const float r = pl.c[0][i], g = pl.c[1][i], b = pl.c[2][i];
        const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        pl.c[0][i] = base.r + 0.55f * (Lerp(r, y, 0.30f) - base.r);
        pl.c[1][i] = base.g + 0.55f * (Lerp(g, y, 0.30f) - base.g);
        pl.c[2][i] = base.b + 0.55f * (Lerp(b, y, 0.30f) - base.b);
    }
    BlurPlanes(pl, BlurRadius(lw, lh, blur));
    LimitBrightness(pl, base);
    Finish(pl, w, h, out);
}

void ComposeChrome(ImageRGBA8& image, const Theme& theme, const ChromeRect* rects, int count) {
    if (image.Empty() || !rects || count <= 0) return;
    const int W = image.w, H = image.h;
    const float bw = std::max(1.0f, theme.dp(theme.border_width));
    const bool gpu = theme.tier == RenderTier::Gpu;
    for (int ri = 0; ri < count; ++ri) {
        const ChromeRect& rc = rects[ri];
        if (!std::isfinite(rc.a.x) || !std::isfinite(rc.a.y) || !std::isfinite(rc.b.x) || !std::isfinite(rc.b.y))
            continue;
        const float x0 = ClampCoord(std::min(rc.a.x, rc.b.x), float(W));
        const float x1 = ClampCoord(std::max(rc.a.x, rc.b.x), float(W));
        const float y0 = ClampCoord(std::min(rc.a.y, rc.b.y), float(H));
        const float y1 = ClampCoord(std::max(rc.a.y, rc.b.y), float(H));
        if (x1 - x0 <= 0.0f || y1 - y0 <= 0.0f) continue;
        const float hx = 0.5f * (x1 - x0), hy = 0.5f * (y1 - y0);
        const float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1);
        const float rad = std::isfinite(rc.rounding) ? std::clamp(rc.rounding, 0.0f, std::min(hx, hy)) : 0.0f;

        ImU32 fill = theme.glass, line = theme.border;
        switch (rc.glass) {
            case draw::Glass::Normal: break;
            case draw::Glass::Strong: fill = theme.glass_strong; line = theme.border_strong; break;
            case draw::Glass::Subtle: fill = theme.glass_subtle; line = theme.divider; break;
        }
        const Rgb8 fc = Unpack8(fill), lc = Unpack8(line);
        const float fa = AlphaOf(fill), la = rc.border ? AlphaOf(line) : 0.0f;
        const int fa256 = A256(fa);

        // Shadow: an offset copy of the shape with a quadratic falloff over `spread`, never under the pane.
        if (rc.shadow && theme.shadow_alpha > 0.0f) {
            const float spread = std::max(2.0f, theme.dp(theme.tier == RenderTier::Software ? 10.0f : 18.0f));
            const float drop = std::round(spread * 0.25f);
            const float sa = std::clamp(theme.shadow_alpha, 0.0f, 1.0f) * 0.85f;
            const Rgb8 black{0, 0, 0};
            const int sy0 = std::max(0, int(std::floor(y0 - spread + drop)));
            const int sy1 = std::min(H, int(std::ceil(y1 + spread + drop)));
            const int sx0 = std::max(0, int(std::floor(x0 - spread)));
            const int sx1 = std::min(W, int(std::ceil(x1 + spread)));
            const float ispread = 1.0f / spread;
            for (int y = sy0; y < sy1; ++y) {
                uint32_t* row = image.px.data() + size_t(y) * size_t(W);
                const float py = float(y) + 0.5f;
                for (int x = sx0; x < sx1; ++x) {
                    const float px = float(x) + 0.5f;
                    const float dp = RoundedBoxSdf(px, py, cx, cy, hx, hy, rad);
                    const float cov = Clamp01(0.5f - dp);
                    if (cov >= 1.0f) {  // under the pane: skip the rest of its interior quickly
                        continue;
                    }
                    const float ds = RoundedBoxSdf(px, py - drop, cx, cy, hx, hy, rad);
                    const float f = 1.0f - Clamp01(ds * ispread);
                    const float a = sa * f * f * (1.0f - cov);
                    if (a > 0.0f) row[x] = Blend(row[x], black, A256(a));
                }
            }
        }

        // Pane: fill with SDF coverage, top highlight (GPU tier, like draw::GlassPane), inner hairline border.
        const int py0 = std::max(0, int(std::floor(y0))), py1 = std::min(H, int(std::ceil(y1)));
        const int px0 = std::max(0, int(std::floor(x0))), px1 = std::min(W, int(std::ceil(x1)));
        if (py0 >= py1 || px0 >= px1) continue;
        const bool highlight = gpu && rc.glass != draw::Glass::Subtle;
        const Rgb8 hc = Unpack8(theme.neutral[9]);
        const float ha = AlphaOf(theme.neutral[9]) * 0.10f;
        const float inset = std::max(rad, bw);
        const float hl_y0 = y0 + bw, hl_y1 = y0 + 2.0f * bw;
        const float hl_x0 = x0 + inset, hl_x1 = x1 - inset;
        const bool hl_on = highlight && hl_x1 > hl_x0;
        // Rows whose pixels away from the left/right edges are plain interior (no corner, border or highlight).
        const float edge = std::max(rad, 2.0f * bw) + 1.0f;
        const float sx_in0 = x0 + bw + 1.0f, sx_in1 = x1 - bw - 1.0f;
        const int ix_in0 = std::max(px0, int(std::ceil(sx_in0))), ix_in1 = std::min(px1, int(std::floor(sx_in1)));
        for (int y = py0; y < py1; ++y) {
            uint32_t* row = image.px.data() + size_t(y) * size_t(W);
            const float py = float(y) + 0.5f;
            const bool straight = py - 0.5f >= y0 + edge && py + 0.5f <= y1 - edge;
            float hcov_y = 0.0f;
            if (hl_on) hcov_y = std::max(0.0f, std::min(py + 0.5f, hl_y1) - std::max(py - 0.5f, hl_y0));
            auto shade = [&](int x) {
                const float px = float(x) + 0.5f;
                const float d = RoundedBoxSdf(px, py, cx, cy, hx, hy, rad);
                const float cov = Clamp01(0.5f - d);
                if (cov <= 0.0f) return;
                uint32_t p = Blend(row[x], fc, A256(fa * cov));
                if (hcov_y > 0.0f) {
                    const float hcx = std::max(0.0f, std::min(px + 0.5f, hl_x1) - std::max(px - 0.5f, hl_x0));
                    if (hcx > 0.0f) p = Blend(p, hc, A256(ha * hcx * hcov_y * cov));
                }
                if (la > 0.0f) {
                    const float bcov = cov - Clamp01(0.5f - (d + bw));
                    if (bcov > 0.0f) p = Blend(p, lc, A256(la * bcov));
                }
                row[x] = p;
            };
            if (straight && ix_in0 < ix_in1) {
                for (int x = px0; x < ix_in0; ++x) shade(x);
                for (int x = ix_in0; x < ix_in1; ++x) row[x] = Blend(row[x], fc, fa256);
                for (int x = ix_in1; x < px1; ++x) shade(x);
            } else {
                for (int x = px0; x < px1; ++x) shade(x);
            }
        }
    }
}

void BoxBlur(ImageRGBA8& image, int radius, int passes) {
    if (image.Empty() || radius <= 0 || passes <= 0) return;
    passes = std::min(passes, 16);  // more passes change nothing visible; caps a runaway argument
    const size_t n = size_t(image.w) * size_t(image.h);
    std::vector<float> plane(n), scratch;
    for (int ch = 0; ch < 4; ++ch) {
        const int shift = ch * 8;
        for (size_t i = 0; i < n; ++i) plane[i] = float((image.px[i] >> shift) & 0xFF);
        BlurPlane(plane.data(), image.w, image.h, radius, passes, scratch);
        const uint32_t mask = ~(0xFFu << shift);
        for (size_t i = 0; i < n; ++i) {
            const uint32_t v = uint32_t(std::clamp(plane[i] + 0.5f, 0.0f, 255.0f));
            image.px[i] = (image.px[i] & mask) | (v << shift);
        }
    }
}

void Resize(const ImageRGBA8& src, int w, int h, ImageRGBA8& out) {
    if (BadSize(w, h) || src.Empty()) {
        out = ImageRGBA8{};
        return;
    }
    out.w = w;
    out.h = h;
    out.px.resize(size_t(w) * size_t(h));
    const float sx = float(src.w) / float(w), sy = float(src.h) / float(h);
    std::vector<int> x0(static_cast<size_t>(w)), x1(static_cast<size_t>(w));
    std::vector<int> fx(static_cast<size_t>(w));
    for (int x = 0; x < w; ++x) {
        const float s = std::clamp((float(x) + 0.5f) * sx - 0.5f, 0.0f, float(src.w - 1));
        const int i = std::min(int(s), src.w - 1);
        x0[x] = i;
        x1[x] = std::min(i + 1, src.w - 1);
        fx[x] = int((s - float(i)) * 256.0f + 0.5f);
    }
    for (int y = 0; y < h; ++y) {
        const float s = std::clamp((float(y) + 0.5f) * sy - 0.5f, 0.0f, float(src.h - 1));
        const int j0 = std::min(int(s), src.h - 1), j1 = std::min(j0 + 1, src.h - 1);
        const int fy = int((s - float(j0)) * 256.0f + 0.5f);
        const uint32_t* ra = src.px.data() + size_t(j0) * size_t(src.w);
        const uint32_t* rb = src.px.data() + size_t(j1) * size_t(src.w);
        uint32_t* dst = out.px.data() + size_t(y) * size_t(w);
        for (int x = 0; x < w; ++x) {
            const uint32_t p00 = ra[x0[x]], p10 = ra[x1[x]], p01 = rb[x0[x]], p11 = rb[x1[x]];
            const int f = fx[x];
            uint32_t o = 0;
            for (int sh = 0; sh < 32; sh += 8) {
                const int a = int((p00 >> sh) & 0xFF), b = int((p10 >> sh) & 0xFF);
                const int c = int((p01 >> sh) & 0xFF), d = int((p11 >> sh) & 0xFF);
                const int top = a * (256 - f) + b * f, bot = c * (256 - f) + d * f;  // x256
                const int v = (top * (256 - fy) + bot * fy + 32768) >> 16;
                o |= uint32_t(std::clamp(v, 0, 255)) << sh;
            }
            dst[x] = o;
        }
    }
}

}  // namespace ui_kit
