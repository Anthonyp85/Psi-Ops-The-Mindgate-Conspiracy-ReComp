// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: Linux host loop, SDL3 window + SDL_Renderer (software rasteriser by default).
//
// Host tier: SDL3, the Dear ImGui SDL3 + SDL_Renderer backends, the kit headers and the standard library.
// Nothing from the game or the SDK; diagnostics go through Callbacks::log.
//
// Notes for this host:
//  - `native_instance` and `Config::custom_frame` are ignored. The window gets the system decorations unless
//    Config::borderless is set; when the game wants a title bar it draws one itself. WindowRequest::drag_rect
//    is honoured with SDL_SetWindowHitTest only for a borderless window outside Gamescope (Gamescope owns
//    window placement); if SDL refuses the hit test the window simply is not draggable.
//  - Scale is Config::forced_scale when > 0, otherwise 1.0: the Linux launcher does not auto-scale. On a
//    HiDPI compositor SDL_WINDOW_HIGH_PIXEL_DENSITY makes the pixel size larger than the window size; the
//    ImGui SDL3 backend then reports io.DisplayFramebufferScale > 1 and SetupContext/Frame::size_px is the
//    renderer output size in pixels (ImGui display coordinates are size_px / io.DisplayFramebufferScale).
//    ImGui display coordinates are SDL window coordinates here (the SDL3 backend sets DisplaySize from
//    SDL_GetWindowSize), so drag rects need no conversion for the hit test.
//  - The frame callback owns the animation clock (motion::NewFrame); the host only reads
//    motion::AnyActive() for render-on-demand and calls motion::Reset() after destroying the context.
//  - Gamepads are fed to ImGui by the game (the SDL3 backend runs in Manual mode with no pads). The backend
//    clears ImGuiBackendFlags_HasGamepad in its NewFrame; the game sets it again in
//    Callbacks::before_new_frame. pad_connected only shortens the idle timeout, and pad input wakes the
//    loop only through needs_frame.
//  - This file must stay inside `#ifndef _WIN32`: the build compiles every src file on both platforms.

#ifndef _WIN32

#include "kit_host.h"

#include "kit_capture.h"
#include "kit_motion.h"
#include "kit_widgets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>

namespace ui_kit::host {

namespace {

using Clock = std::chrono::steady_clock;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
void Logf(const Callbacks& cb, const char* fmt, ...) {
    if (!cb.log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    cb.log(buf);
}

double MsSince(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

// Removes the quit and window events that destroying the launcher window (or a failed start) leaves in the
// queue. The game creates its own window right after Run returns and must never see a stale
// SDL_EVENT_QUIT / SDL_EVENT_WINDOW_* from ours, or it exits or mis-sizes on frame 0.
void DrainWindowEvents() {
    SDL_PumpEvents();
    SDL_FlushEvent(SDL_EVENT_QUIT);
    SDL_FlushEvents(SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
}

bool IsGamescopeSession() {
    if (const char* gs = std::getenv("GAMESCOPE_WAYLAND_DISPLAY"); gs && *gs) return true;
    if (const char* sd = std::getenv("SteamDeck"); sd && std::strcmp(sd, "1") == 0) return true;
    if (const char* de = std::getenv("XDG_CURRENT_DESKTOP"); de && std::strstr(de, "gamescope")) return true;
    return false;
}

// ---- Textures ------------------------------------------------------------------------------------------

class SdlTextureBackend final : public TextureBackend {
public:
    explicit SdlTextureBackend(SDL_Renderer* ren) : ren_(ren) {
        const char* name = SDL_GetRendererName(ren);
        software_ = name && std::strcmp(name, "software") == 0;
    }

    bool Create(const ImageRGBA8& image, bool opaque, Texture& out) override {
        out = Texture{};
        if (!ren_ || image.Empty()) return false;
        // ImageRGBA8 stores R | G << 8 | B << 16 | A << 24 per uint32, which is SDL's packed ABGR8888 on every
        // endianness (and SDL_PIXELFORMAT_RGBA32, i.e. bytes R,G,B,A, on the little-endian targets we ship).
        SDL_Texture* tex =
            SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, image.w, image.h);
        if (!tex) return false;
        if (!SDL_UpdateTexture(tex, nullptr, image.px.data(), image.w * 4)) {
            SDL_DestroyTexture(tex);
            return false;
        }
        // Opaque textures skip blending: drawn 1:1 with a white vertex colour, the software renderer turns
        // the ImGui quad into a straight surface copy.
        SDL_SetTextureBlendMode(tex, opaque ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
        // Whether a texture will be drawn 1:1 is not known here. A 1:1 copy never samples, so linear only
        // costs anything when the texture really is scaled.
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        live_.push_back(tex);
        // imgui_impl_sdlrenderer3 (v1.91.0) casts ImTextureID straight back to SDL_Texture*.
        out.id = (ImTextureID)(intptr_t)tex;
        out.w = image.w;
        out.h = image.h;
        out.slot = ++next_slot_;
        return true;
    }

    void Destroy(Texture& texture) override {
        if (texture.id) {
            auto* tex = (SDL_Texture*)(intptr_t)texture.id;
            auto it = std::find(live_.begin(), live_.end(), tex);
            // Only destroy what this backend still owns: a texture already released by DestroyAll (or a
            // foreign id) is just forgotten, never double-freed.
            if (it != live_.end()) {
                SDL_DestroyTexture(tex);
                live_.erase(it);
            }
        }
        texture = Texture{};
    }

    bool IsSoftware() const override { return software_; }

    bool Owns(const SDL_Texture* tex) const { return std::find(live_.begin(), live_.end(), tex) != live_.end(); }
    bool Empty() const { return live_.empty(); }

    size_t DestroyAll() {
        size_t n = live_.size();
        for (SDL_Texture* tex : live_) SDL_DestroyTexture(tex);
        live_.clear();
        return n;
    }

private:
    SDL_Renderer* ren_ = nullptr;
    bool software_ = false;
    uint32_t next_slot_ = 0;
    std::vector<SDL_Texture*> live_;
};

// ---- Axis-aligned quads as blits and rect fills (software renderer) ------------------------------------
//
// ImGui draws AddImage as two textured triangles, and every solid shape (AddRectFilled, window and button
// backgrounds) as triangles sampling the font atlas's white pixel. SDL's software renderer is meant to turn
// such quads back into a rect copy or rect fill, but its UV range check (SDL_SW_RenderGeometryRaw, "Check if
// UVs within range") steps through the UVs with the *colour* stride. imgui_impl_sdlrenderer3 passes colours in
// a separate SDL_FColor array (16-byte stride) while the UVs keep the 20-byte ImDrawVert stride, so the check
// reads unrelated floats and the quads fall through to the per-pixel triangle rasteriser. That costs about
// 1 ms per 280x350 rectangle, and it refuses large textured triangles outright ("triangle area overflow"),
// so a full-window backdrop silently does not draw at all.
//
// So, on the software renderer only, after ImGui::Render the host splits each draw command's index range
// into runs, at triangle granularity, and emits them in their original order:
//   - quads as written by ImDrawList::PrimRect / PrimRectUV (indices a,b,c,a,c,d; axis-aligned; one colour):
//       * sampling a kit texture with an unflipped UV rectangle -> SDL_RenderTexture (a blit when 1:1);
//       * sampling the font atlas with all four UVs on the white pixel -> SDL_RenderFillRect, blended only
//         when the colour's alpha is below 255. The rect is snapped exactly as the triangle path snaps its
//         vertices ((int) truncation of each edge), so coverage is identical;
//     each run becomes an ImDrawList user callback, which the backend calls in draw order;
//   - everything else (glyphs, anti-aliased fringes, rounded shapes, lines) stays a normal command over the
//     remaining index sub-range and goes through the backend unchanged.

struct QuadOp {
    SDL_Texture* tex = nullptr;  // non-null: blit from tex; null: solid fill
    SDL_FRect src{};
    SDL_FRect dst{};
    Uint8 r = 255, g = 255, b = 255, a = 255;
};

struct QuadRun {
    ImVec4 clip{};
    uint32_t first = 0;
    uint32_t count = 0;
};

struct BlitState {
    SDL_Renderer* ren = nullptr;
    ImVec2 clip_off{};
    ImVec2 clip_scale{1.0f, 1.0f};
    ImVec2 render_scale{1.0f, 1.0f};
    float fb_w = 0.0f;
    float fb_h = 0.0f;
    bool fills = true;
    std::vector<QuadOp> quads;
    std::vector<QuadRun> runs;
    ImVector<ImDrawCmd> scratch;
    uint32_t fill_quads = 0;
    uint32_t blit_quads = 0;
};

BlitState* g_blit = nullptr;  // valid only while ImGui_ImplSDLRenderer3_RenderDrawData runs (UI thread)

void QuadRunCallback(const ImDrawList*, const ImDrawCmd* cmd) {
    BlitState* st = g_blit;
    if (!st || !cmd) return;
    const size_t index = size_t(reinterpret_cast<intptr_t>(cmd->UserCallbackData));
    if (index >= st->runs.size()) return;
    const QuadRun& run = st->runs[index];
    // Same clip projection as imgui_impl_sdlrenderer3 (which sets the clip only for non-callback commands).
    float x0 = std::max(0.0f, (run.clip.x - st->clip_off.x) * st->clip_scale.x);
    float y0 = std::max(0.0f, (run.clip.y - st->clip_off.y) * st->clip_scale.y);
    float x1 = std::min(st->fb_w, (run.clip.z - st->clip_off.x) * st->clip_scale.x);
    float y1 = std::min(st->fb_h, (run.clip.w - st->clip_off.y) * st->clip_scale.y);
    if (x1 <= x0 || y1 <= y0) return;
    const SDL_Rect r{int(x0), int(y0), int(x1 - x0), int(y1 - y0)};
    SDL_SetRenderClipRect(st->ren, &r);
    Uint8 dr = 0, dg = 0, db = 0, da = 0;
    SDL_BlendMode dblend = SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawColor(st->ren, &dr, &dg, &db, &da);
    SDL_GetRenderDrawBlendMode(st->ren, &dblend);
    for (uint32_t i = run.first; i < run.first + run.count && i < st->quads.size(); ++i) {
        const QuadOp& q = st->quads[i];
        if (q.tex) {
            SDL_SetTextureColorMod(q.tex, q.r, q.g, q.b);
            SDL_SetTextureAlphaMod(q.tex, q.a);
            SDL_RenderTexture(st->ren, q.tex, &q.src, &q.dst);
            SDL_SetTextureColorMod(q.tex, 255, 255, 255);
            SDL_SetTextureAlphaMod(q.tex, 255);
        } else if (q.dst.w > 0.0f && q.dst.h > 0.0f) {
            SDL_SetRenderDrawBlendMode(st->ren, q.a < 255 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(st->ren, q.r, q.g, q.b, q.a);
            SDL_RenderFillRect(st->ren, &q.dst);
        }
    }
    SDL_SetRenderDrawColor(st->ren, dr, dg, db, da);
    SDL_SetRenderDrawBlendMode(st->ren, dblend);
}

// The quad starting at index `elem` of `cmd`, if it is one written by PrimRect / PrimRectUV: indices
// (a, b, c, a, c, d), corners a=min, b=(max.x, min.y), c=max, d=(min.x, max.y), one colour.
bool QuadAt(const ImDrawList* dl, const ImDrawCmd& cmd, uint32_t elem, const ImDrawVert** out) {
    const uint32_t base = cmd.IdxOffset + elem;
    if (base + 6u > uint32_t(dl->IdxBuffer.Size)) return false;
    const ImDrawIdx* idx = dl->IdxBuffer.Data + base;
    if (idx[3] != idx[0] || idx[4] != idx[2]) return false;
    const uint32_t vsize = uint32_t(dl->VtxBuffer.Size);
    const uint32_t nv = vsize - std::min(vsize, cmd.VtxOffset);
    const uint32_t ia = idx[0], ib = idx[1], ic = idx[2], id = idx[5];
    if (ia >= nv || ib >= nv || ic >= nv || id >= nv) return false;
    const ImDrawVert* v = dl->VtxBuffer.Data + cmd.VtxOffset;
    const ImDrawVert &a = v[ia], &b = v[ib], &c = v[ic], &d = v[id];
    if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || c.pos.y != d.pos.y || d.pos.x != a.pos.x) return false;
    if (!(a.pos.x < c.pos.x) || !(a.pos.y < c.pos.y)) return false;
    if (a.col != b.col || a.col != c.col || a.col != d.col) return false;
    out[0] = &a;
    out[1] = &b;
    out[2] = &c;
    out[3] = &d;
    return true;
}

void ColourOf(ImU32 col, QuadOp& op) {
    op.r = Uint8((col >> IM_COL32_R_SHIFT) & 0xFFu);
    op.g = Uint8((col >> IM_COL32_G_SHIFT) & 0xFFu);
    op.b = Uint8((col >> IM_COL32_B_SHIFT) & 0xFFu);
    op.a = Uint8((col >> IM_COL32_A_SHIFT) & 0xFFu);
}

// Blit candidate: unflipped UV rectangle inside [0, 1].
bool BlitQuad(const ImDrawVert* const* q, SDL_Texture* tex, float tw, float th, QuadOp& op) {
    const ImDrawVert &a = *q[0], &b = *q[1], &c = *q[2], &d = *q[3];
    if (a.uv.y != b.uv.y || b.uv.x != c.uv.x || c.uv.y != d.uv.y || d.uv.x != a.uv.x) return false;
    if (!(a.uv.x < c.uv.x) || !(a.uv.y < c.uv.y)) return false;  // flipped or degenerate: leave to the backend
    if (a.uv.x < 0.0f || a.uv.y < 0.0f || c.uv.x > 1.0f || c.uv.y > 1.0f) return false;
    op.tex = tex;
    op.dst = SDL_FRect{a.pos.x, a.pos.y, c.pos.x - a.pos.x, c.pos.y - a.pos.y};
    op.src = SDL_FRect{a.uv.x * tw, a.uv.y * th, (c.uv.x - a.uv.x) * tw, (c.uv.y - a.uv.y) * th};
    ColourOf(a.col, op);
    return true;
}

// Fill candidate: all four UVs on the font atlas's white pixel, so the sampled texel is opaque white and the
// result is the vertex colour.
bool FillQuad(const ImDrawVert* const* q, ImVec2 white, ImVec2 rs, QuadOp& op) {
    for (int k = 0; k < 4; ++k) {
        if (q[k]->uv.x != white.x || q[k]->uv.y != white.y) return false;
    }
    const ImDrawVert &a = *q[0], &c = *q[2];
    // The triangle path truncates each scaled vertex to an int and covers [x0, x1) x [y0, y1); SDL's
    // FillRect truncates x and w separately, so hand it an already integral rect.
    const float px0 = float(int(a.pos.x * rs.x)), px1 = float(int(c.pos.x * rs.x));
    const float py0 = float(int(a.pos.y * rs.y)), py1 = float(int(c.pos.y * rs.y));
    op.tex = nullptr;
    op.dst = SDL_FRect{px0 / rs.x, py0 / rs.y, (px1 - px0) / rs.x, (py1 - py0) / rs.y};
    ColourOf(a.col, op);
    return true;
}

// Rewrites the draw lists in place. Returns the number of quads taken off the backend path.
uint32_t PrepareQuadRuns(ImDrawData* dd, const SdlTextureBackend& textures, BlitState& st) {
    st.quads.clear();
    st.runs.clear();
    st.fill_quads = 0;
    st.blit_quads = 0;
    if (!dd) return 0;
    const ImGuiIO& io = ImGui::GetIO();
    const ImTextureID font_tex = io.Fonts ? io.Fonts->TexID : ImTextureID{};
    const ImVec2 white = io.Fonts ? io.Fonts->TexUvWhitePixel : ImVec2(-1.0f, -1.0f);
    for (int n = 0; n < dd->CmdListsCount; ++n) {
        ImDrawList* dl = dd->CmdLists[n];
        bool changed = false;
        st.scratch.resize(0);
        for (int ci = 0; ci < dl->CmdBuffer.Size; ++ci) {
            const ImDrawCmd cmd = dl->CmdBuffer[ci];  // copy: scratch may hold references otherwise
            const ImTextureID tid = cmd.GetTexID();
            auto* tex = (SDL_Texture*)(intptr_t)tid;
            const bool fill_ok = st.fills && tid && tid == font_tex;
            const bool blit_ok = !fill_ok && tex && textures.Owns(tex);
            float tw = 0.0f, th = 0.0f;
            if (cmd.UserCallback || cmd.ElemCount < 6u || (!fill_ok && !blit_ok) ||
                (blit_ok && !SDL_GetTextureSize(tex, &tw, &th))) {
                st.scratch.push_back(cmd);
                continue;
            }
            uint32_t pos = 0;
            uint32_t other_start = 0;
            int run = -1;
            bool any = false;
            const size_t scratch_before = size_t(st.scratch.Size);
            while (pos + 3u <= cmd.ElemCount) {
                const ImDrawVert* q[4];
                QuadOp op;
                bool hit = pos + 6u <= cmd.ElemCount && QuadAt(dl, cmd, pos, q) &&
                           (fill_ok ? FillQuad(q, white, st.render_scale, op) : BlitQuad(q, tex, tw, th, op));
                if (!hit) {
                    pos += 3u;
                    run = -1;
                    continue;
                }
                if (pos > other_start) {
                    ImDrawCmd rest = cmd;
                    rest.IdxOffset = cmd.IdxOffset + other_start;
                    rest.ElemCount = pos - other_start;
                    st.scratch.push_back(rest);
                }
                if (run < 0) {
                    QuadRun qr;
                    qr.clip = cmd.ClipRect;
                    qr.first = uint32_t(st.quads.size());
                    run = int(st.runs.size());
                    st.runs.push_back(qr);
                    ImDrawCmd cb = cmd;
                    cb.UserCallback = QuadRunCallback;
                    cb.UserCallbackData = reinterpret_cast<void*>(intptr_t(run));
                    st.scratch.push_back(cb);
                }
                st.quads.push_back(op);
                ++st.runs[size_t(run)].count;
                if (op.tex) ++st.blit_quads;
                else ++st.fill_quads;
                any = true;
                pos += 6u;
                other_start = pos;
            }
            if (!any) {
                st.scratch.resize(int(scratch_before));
                st.scratch.push_back(cmd);
                continue;
            }
            if (other_start < cmd.ElemCount) {
                ImDrawCmd rest = cmd;
                rest.IdxOffset = cmd.IdxOffset + other_start;
                rest.ElemCount = cmd.ElemCount - other_start;
                st.scratch.push_back(rest);
            }
            changed = true;
        }
        if (changed) dl->CmdBuffer.swap(st.scratch);
    }
    return st.fill_quads + st.blit_quads;
}

// ---- Window drag hit test ------------------------------------------------------------------------------

struct HitTestState {
    ImVec4 drag{};  // Dear ImGui display coordinates, (x0, y0, x1, y1)
    std::vector<ImVec4> no_drag;
};

bool RectValid(const ImVec4& r) { return r.z > r.x && r.w > r.y; }
bool RectContains(const ImVec4& r, float x, float y) { return x >= r.x && y >= r.y && x < r.z && y < r.w; }

SDL_HitTestResult SDLCALL HitTestCallback(SDL_Window*, const SDL_Point* area, void* data) {
    const auto* st = static_cast<const HitTestState*>(data);
    if (!st || !area || !RectValid(st->drag)) return SDL_HITTEST_NORMAL;
    // SDL reports window coordinates, which are Dear ImGui display coordinates for the SDL3 backend
    // (DisplaySize = SDL_GetWindowSize, single viewport at DisplayPos 0,0): no conversion needed.
    const float x = float(area->x);
    const float y = float(area->y);
    if (!RectContains(st->drag, x, y)) return SDL_HITTEST_NORMAL;
    for (const ImVec4& r : st->no_drag) {
        if (RectContains(r, x, y)) return SDL_HITTEST_NORMAL;
    }
    return SDL_HITTEST_DRAGGABLE;
}

// ---- Capture -------------------------------------------------------------------------------------------

// Reads the current render target back (before present, while the back buffer still holds the frame) and
// writes it as a BMP.
bool CaptureToBmp(SDL_Renderer* ren, const std::filesystem::path& path, int& w, int& h) {
    w = 0;
    h = 0;
    SDL_Surface* surf = SDL_RenderReadPixels(ren, nullptr);
    if (!surf) return false;
    SDL_Surface* bgra = SDL_ConvertSurface(surf, SDL_PIXELFORMAT_BGRA32);
    SDL_DestroySurface(surf);
    if (!bgra) return false;
    w = bgra->w;
    h = bgra->h;
    bool ok = WriteBmp32(path, uint32_t(bgra->w), uint32_t(bgra->h), static_cast<const uint8_t*>(bgra->pixels),
                         uint32_t(bgra->pitch), false, true);
    SDL_DestroySurface(bgra);
    return ok;
}

// Events that say nothing about the UI. They still go to the ImGui backend, but do not by themselves wake a
// frame: a connected pad or sensor streams them continuously, and pad input reaches the UI through
// Callbacks::needs_frame instead.
bool IsNoiseEvent(Uint32 type) {
    switch (type) {
        case SDL_EVENT_JOYSTICK_AXIS_MOTION:
        case SDL_EVENT_JOYSTICK_BALL_MOTION:
        case SDL_EVENT_JOYSTICK_HAT_MOTION:
        case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        case SDL_EVENT_JOYSTICK_BUTTON_UP:
        case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
        case SDL_EVENT_JOYSTICK_UPDATE_COMPLETE:  // sent after every axis or sensor report
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
        case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
        case SDL_EVENT_GAMEPAD_UPDATE_COMPLETE:
        case SDL_EVENT_SENSOR_UPDATE:
            return true;
        default:
            return false;
    }
}

// How long the loop keeps rendering after the last input while an item is hovered or focused: longer than
// Dear ImGui's tooltip delays (0.30 s for the pointer, 0.40 s for keyboard / gamepad focus).
constexpr double kTooltipSettleS = 0.6;
// Dear ImGui's frame time while capturing (the same on every run).
constexpr float kCaptureDeltaS = 1.0f / 60.0f;

struct PerfAccum {
    double build_ms = 0.0;
    double render_ms = 0.0;
    double present_ms = 0.0;
    uint32_t frames = 0;
    uint32_t idles = 0;
    uint64_t fill_quads = 0;
    uint64_t blit_quads = 0;
    void Reset() { *this = PerfAccum{}; }
};

}  // namespace

RunResult Run(const Config& config, const Callbacks& callbacks, void* native_instance, bool* closed_by_os) {
    (void)native_instance;  // HINSTANCE on Windows; unused here
    if (closed_by_os) *closed_by_os = false;

    const float scale = config.forced_scale > 0.0f ? config.forced_scale : 1.0f;
    // A saved placement replaces the default size (and below, the position) of a resizable, decorated window.
    const bool restore = config.resizable && !config.borderless && config.placement.valid;
    const int want_w_dp = (restore && config.placement.width_dp > 0) ? config.placement.width_dp : config.width_dp;
    const int want_h_dp = (restore && config.placement.height_dp > 0) ? config.placement.height_dp : config.height_dp;
    const int win_w = std::max(1, int(std::lround(float(std::max(1, want_w_dp)) * scale)));
    const int win_h = std::max(1, int(std::lround(float(std::max(1, want_h_dp)) * scale)));

    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (config.resizable) flags |= SDL_WINDOW_RESIZABLE;
    if (config.resizable && !config.borderless && (config.start_maximized || (restore && config.placement.maximized))) {
        flags |= SDL_WINDOW_MAXIMIZED;
    }
    if (config.borderless) flags |= SDL_WINDOW_BORDERLESS;
    SDL_Window* win = SDL_CreateWindow(config.title_utf8.c_str(), win_w, win_h, flags);
    if (!win) {
        Logf(callbacks, "kit_host: SDL_CreateWindow failed: %s", SDL_GetError());
        DrainWindowEvents();
        return RunResult::InitFailed;
    }
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

    // Default the lightweight 2D launcher to SDL3's software renderer so X11/Xvfb/Wayland never recreates the
    // window for GLX, loads Mesa OpenGL into RTLD_GLOBAL before the game's Vulkan window opens, or hits
    // unchecked GLX/Vulkan fallback function pointers on headless/software drivers. SDL_RENDER_DRIVER still
    // overrides it (diagnostics, comparisons).
    const char* req_drv = std::getenv("SDL_RENDER_DRIVER");
    SDL_Renderer* ren = SDL_CreateRenderer(win, (req_drv && *req_drv) ? req_drv : "software");
    if (!ren) ren = SDL_CreateRenderer(win, nullptr);
    if (!ren) {
        Logf(callbacks, "kit_host: SDL_CreateRenderer failed: %s", SDL_GetError());
        SDL_DestroyWindow(win);
        DrainWindowEvents();
        return RunResult::InitFailed;
    }
    SDL_SetRenderVSync(ren, 1);
    // Window positions exist on X11; a Wayland compositor neither reports nor accepts them.
    const char* video_driver = SDL_GetCurrentVideoDriver();
    const bool positions = video_driver && std::strcmp(video_driver, "wayland") != 0;
    if (restore && positions && config.placement.has_position) {
        const SDL_Point grab{config.placement.x + win_w / 2, config.placement.y + 16};
        if (SDL_GetDisplayForPoint(&grab) != 0) SDL_SetWindowPosition(win, config.placement.x, config.placement.y);
    }
    // The normal (not maximized) placement; known from the request even when the window opens maximized.
    WindowPlacement placement{};
    if (config.resizable && !config.borderless) {
        placement.valid = true;
        placement.width_dp = want_w_dp;
        placement.height_dp = want_h_dp;
        placement.has_position = restore && positions && config.placement.has_position;
        placement.x = placement.has_position ? config.placement.x : 0;
        placement.y = placement.has_position ? config.placement.y : 0;
    }
    if (config.resizable) {
        SDL_SetWindowMinimumSize(win, std::max(1, int(std::lround(float(std::max(1, config.min_width_dp)) * scale))),
                                 std::max(1, int(std::lround(float(std::max(1, config.min_height_dp)) * scale))));
    }
    const char* ren_name_c = SDL_GetRendererName(ren);
    const std::string ren_name = ren_name_c ? ren_name_c : "?";

    IMGUI_CHECKVERSION();
    ImGuiContext* const prev_ctx = ImGui::GetCurrentContext();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);  // CreateContext keeps an already current context current
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    // A capture must not depend on the desktop: where the pointer is or moves, which keys are down, when the
    // window gains focus. While capturing, Dear ImGui accepts input events only inside the game's callbacks
    // (the scripted pad), never from SDL events or the platform backend (see the frame loop).
    const bool capture_mode =
        !config.capture_bmp.empty() || (!config.capture_seq_dir.empty() && config.capture_seq_frames > 0);
    if (capture_mode) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
        io.SetAppAcceptingEvents(false);
    }
    if (!ImGui_ImplSDL3_InitForSDLRenderer(win, ren)) {
        Logf(callbacks, "kit_host: ImGui_ImplSDL3_InitForSDLRenderer failed: %s", SDL_GetError());
        ResetWidgets();
        ImGui::DestroyContext(ctx);
        if (prev_ctx) ImGui::SetCurrentContext(prev_ctx);
        motion::Reset();
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        DrainWindowEvents();
        return RunResult::InitFailed;
    }
    // The game feeds gamepad navigation keys itself.
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
    ImGui_ImplSDLRenderer3_Init(ren);

    SdlTextureBackend textures(ren);

    auto output_size = [&]() {
        int w = 0, h = 0;
        if (!SDL_GetCurrentRenderOutputSize(ren, &w, &h)) SDL_GetWindowSizeInPixels(win, &w, &h);
        return ImVec2(float(w), float(h));
    };
    // The window size in Dear ImGui display coordinates (the SDL3 backend sets DisplaySize from it). Smaller
    // than the pixel size on a HiDPI compositor.
    auto display_size = [&]() {
        int w = 0, h = 0;
        SDL_GetWindowSize(win, &w, &h);
        return ImVec2(float(std::max(1, w)), float(std::max(1, h)));
    };
    ImVec2 size_px = output_size();
    float display_scale = SDL_GetWindowDisplayScale(win);

    {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(win, &pw, &ph);
        Logf(callbacks, "kit_host: opened SDL3 window %dx%d px (renderer %s, scale %.2f)", pw, ph, ren_name.c_str(),
             double(scale));
        if (callbacks.on_opened) callbacks.on_opened(pw, ph, scale);
    }
    if (callbacks.setup) callbacks.setup(SetupContext{io, scale, size_px, textures, true, display_size()});

    // ---- Loop state ----
    const bool want_bmp = !config.capture_bmp.empty();
    const bool want_seq = !config.capture_seq_dir.empty() && config.capture_seq_frames > 0;
    const uint32_t bmp_after = std::max<uint32_t>(1u, config.capture_after_frames);
    const bool always = config.always_render || want_bmp || want_seq;
    bool bmp_done = !want_bmp;
    bool seq_done = !want_seq;
    bool seq_ok = true;
    int seq_w = 0, seq_h = 0;

    HitTestState hit{};
    const bool hit_test_allowed = config.borderless && !IsGamescopeSession();
    bool hit_test_installed = false;
    bool hit_test_failed = false;

    const Clock::time_point t_open = Clock::now();
    Clock::time_point t_prev_frame = t_open;
    Clock::time_point t_activity = t_open;
    uint32_t rendered = 0;
    uint32_t idle_iters = 0;
    uint32_t frames_since_activity = 0;
    bool event_pending = true;  // render the first frame unconditionally
    bool rebuild_pending = false;
    bool running = true;
    PerfAccum perf{};
    BlitState blit{};

    auto handle_event = [&](const SDL_Event& ev) {
        ImGui_ImplSDL3_ProcessEvent(&ev);
        const SDL_WindowID my_id = SDL_GetWindowID(win);
        switch (ev.type) {
            case SDL_EVENT_QUIT:
                running = false;
                if (closed_by_os) *closed_by_os = true;
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (ev.window.windowID == my_id) {
                    running = false;
                    if (closed_by_os) *closed_by_os = true;
                }
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                if (ev.window.windowID == my_id) rebuild_pending = true;
                break;
            default:
                break;
        }
        if (!IsNoiseEvent(ev.type)) event_pending = true;
    };

    while (running) {
        SDL_Event ev{};
        while (SDL_PollEvent(&ev)) handle_event(ev);
        if (!running) break;

        const bool minimized = (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) != 0;

        // Size / scale change: rebuild fonts and textures through the game's setup. ImGui's font atlas may be
        // rebuilt only while its backend texture is released, and outside NewFrame/Render.
        if (rebuild_pending && !minimized) {
            rebuild_pending = false;
            const ImVec2 new_size = output_size();
            const float new_display_scale = SDL_GetWindowDisplayScale(win);
            if (new_size.x > 0.0f && new_size.y > 0.0f &&
                (new_size.x != size_px.x || new_size.y != size_px.y || new_display_scale != display_scale)) {
                size_px = new_size;
                display_scale = new_display_scale;
                Logf(callbacks, "kit_host: rebuild for %dx%d px (display scale %.2f)", int(size_px.x),
                     int(size_px.y), double(display_scale));
                ImGui_ImplSDLRenderer3_DestroyFontsTexture();
                if (callbacks.setup) {
                    callbacks.setup(SetupContext{io, scale, size_px, textures, false, display_size()});
                }
                ImGui_ImplSDLRenderer3_CreateFontsTexture();
                event_pending = true;
            }
        }

        // ---- Render on demand ----
        bool active = event_pending;
        if (!active) {
            for (bool down : io.MouseDown) {
                if (down) {
                    active = true;
                    break;
                }
            }
        }
        if (!active && io.WantTextInput) active = true;
        if (!active && motion::AnyActive()) active = true;
        if (!active && callbacks.needs_frame && callbacks.needs_frame()) active = true;
        if (active) {
            frames_since_activity = 0;
            t_activity = Clock::now();
        }
        // Dear ImGui shows a tooltip only after its hover / focus delay has passed in rendered frames, so keep
        // rendering for a short while after the last input while an item is hovered or holds visible focus.
        const bool tooltip_wait = (ImGui::IsAnyItemHovered() || (io.NavVisible && ImGui::IsAnyItemFocused())) &&
                                  std::chrono::duration<double>(Clock::now() - t_activity).count() < kTooltipSettleS;
        const bool render = !minimized && (always || frames_since_activity < 3 || tooltip_wait);

        if (!render) {
            // Idle: sleep until input arrives. Every skipped frame saves a full-window CPU rasterisation on the
            // software renderer. Poll faster while a pad is connected so presses (seen via needs_frame) are
            // picked up promptly.
            ++idle_iters;
            ++perf.idles;
            const bool pad = callbacks.pad_connected && callbacks.pad_connected();
            if (SDL_WaitEventTimeout(&ev, pad ? 16 : 100)) handle_event(ev);
            continue;
        }
        event_pending = false;

        // ---- Build ----
        const Clock::time_point t_frame = Clock::now();
        Frame frame{};
        frame.index = rendered;
        frame.elapsed_s = std::chrono::duration<double>(t_frame - t_open).count();
        frame.delta_s = rendered == 0 ? 0.0 : std::chrono::duration<double>(t_frame - t_prev_frame).count();
        frame.scale = scale;
        frame.size_px = size_px;
        frame.display_size = display_size();
        frame.textures = &textures;
        frame.native_window = win;
        frame.maximized = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;
        if (config.resizable && !config.borderless && !frame.maximized && !minimized) {
            int ww = 0, wh = 0, wx = 0, wy = 0;
            if (SDL_GetWindowSize(win, &ww, &wh) && ww > 0 && wh > 0) {
                placement.valid = true;
                placement.width_dp = int(std::lround(float(ww) / scale));
                placement.height_dp = int(std::lround(float(wh) / scale));
                placement.has_position = positions && SDL_GetWindowPosition(win, &wx, &wy);
                placement.x = wx;
                placement.y = wy;
            }
        }
        frame.placement = placement;
        frame.placement.maximized = frame.maximized;
        t_prev_frame = t_frame;

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if (capture_mode) io.SetAppAcceptingEvents(true);  // the game's callbacks may queue input
        // Backend flags the game adjusts (HasGamepad, which the SDL3 backend clears every frame) must be set
        // after the backends' NewFrame and before ImGui::NewFrame to apply to this frame.
        if (callbacks.before_new_frame) callbacks.before_new_frame(io);
        // A capture must not depend on how long each frame took (key repeat, tooltip delays, caret blink).
        if (want_bmp || want_seq) io.DeltaTime = kCaptureDeltaS;
        ImGui::NewFrame();
        WindowRequest req = callbacks.frame ? callbacks.frame(frame) : WindowRequest{};
        ImGui::Render();
        if (capture_mode) io.SetAppAcceptingEvents(false);
        const Clock::time_point t_built = Clock::now();

        // ---- Render ----
        auto to8 = [](float v) { return Uint8(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
        SDL_SetRenderDrawColor(ren, to8(config.clear_rgb[0]), to8(config.clear_rgb[1]), to8(config.clear_rgb[2]),
                               255);
        SDL_RenderClear(ren);
        ImDrawData* dd = ImGui::GetDrawData();
        // HiDPI: ImGui works in window coordinates; let SDL scale them to pixels (the backend's documented
        // usage). A no-op at density 1.
        SDL_SetRenderScale(ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        if (textures.IsSoftware() && dd) {
            float rsx = 1.0f, rsy = 1.0f;
            SDL_GetRenderScale(ren, &rsx, &rsy);
            blit.ren = ren;
            blit.clip_off = dd->DisplayPos;
            blit.clip_scale = ImVec2(rsx == 1.0f ? dd->FramebufferScale.x : 1.0f,
                                     rsy == 1.0f ? dd->FramebufferScale.y : 1.0f);
            blit.render_scale = ImVec2(rsx > 0.0f ? rsx : 1.0f, rsy > 0.0f ? rsy : 1.0f);
            blit.fb_w = float(int(dd->DisplaySize.x * blit.clip_scale.x));
            blit.fb_h = float(int(dd->DisplaySize.y * blit.clip_scale.y));
            PrepareQuadRuns(dd, textures, blit);
            perf.fill_quads += blit.fill_quads;
            perf.blit_quads += blit.blit_quads;
        }
        g_blit = &blit;
        ImGui_ImplSDLRenderer3_RenderDrawData(dd, ren);
        g_blit = nullptr;
        // SDL batches draw commands until present; in perf mode flush here so (b) measures the rasterisation and
        // (c) only the present itself.
        if (config.perf_log) SDL_FlushRenderer(ren);
        const Clock::time_point t_rendered = Clock::now();
        ++rendered;
        ++frames_since_activity;

        // ---- Capture (read back before present, as the original launcher did) ----
        if (!seq_done) {
            int w = 0, h = 0;
            const uint32_t index = rendered - 1u;
            if (!CaptureToBmp(ren, SequenceFramePath(config.capture_seq_dir, index), w, h)) seq_ok = false;
            if (w > 0) {
                seq_w = w;
                seq_h = h;
            }
            if (rendered >= config.capture_seq_frames) {
                seq_done = true;
                Logf(callbacks, "kit_host: captured %u-frame sequence (%dx%d, %s)", config.capture_seq_frames, seq_w,
                     seq_h, seq_ok ? "ok" : "failed");
                if (callbacks.on_captured) callbacks.on_captured(config.capture_seq_dir, seq_w, seq_h, seq_ok);
            }
        }
        if (!bmp_done && rendered >= bmp_after) {
            int w = 0, h = 0;
            const bool ok = CaptureToBmp(ren, config.capture_bmp, w, h);
            bmp_done = true;
            Logf(callbacks, "kit_host: captured BMP after %u frames (%dx%d, %s)", rendered, w, h, ok ? "ok" : "failed");
            if (callbacks.on_captured) callbacks.on_captured(config.capture_bmp, w, h, ok);
        }

        SDL_RenderPresent(ren);
        const Clock::time_point t_presented = Clock::now();

        // ---- Perf log ----
        if (config.perf_log) {
            perf.build_ms += MsSince(t_frame, t_built);
            perf.render_ms += MsSince(t_built, t_rendered);
            perf.present_ms += MsSince(t_rendered, t_presented);
            ++perf.frames;
            if (perf.frames >= 120) {
                const double n = double(perf.frames);
                Logf(callbacks,
                     "kit_host: perf renderer=%s avg build=%.3f ms render=%.3f ms present=%.3f ms "
                     "(last window: %u rendered, %u idle, %.1f fill + %.1f blit quads/frame; total: %u rendered, "
                     "%u idle)",
                     ren_name.c_str(), perf.build_ms / n, perf.render_ms / n, perf.present_ms / n, perf.frames,
                     perf.idles, double(perf.fill_quads) / n, double(perf.blit_quads) / n, rendered, idle_iters);
                perf.Reset();
            }
        }

        // ---- Window requests ----
        if (req.quit) running = false;
        if (req.minimize) {
            SDL_MinimizeWindow(win);
        } else if (req.toggle_maximize && config.resizable) {
            if (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(win);
            else SDL_MaximizeWindow(win);
        }
        hit.drag = req.drag_rect;
        hit.no_drag = std::move(req.no_drag_rects);
        if (hit_test_allowed && !hit_test_installed && !hit_test_failed && RectValid(hit.drag)) {
            if (SDL_SetWindowHitTest(win, HitTestCallback, &hit)) {
                hit_test_installed = true;
                Logf(callbacks, "kit_host: window drag hit test installed");
            } else {
                hit_test_failed = true;
                Logf(callbacks, "kit_host: SDL_SetWindowHitTest failed (%s); window drag disabled", SDL_GetError());
            }
        }

        if (want_bmp || want_seq) {
            if (bmp_done && seq_done) running = false;
        }
    }

    if (config.perf_log) {
        const double n = perf.frames > 0 ? double(perf.frames) : 1.0;
        Logf(callbacks,
             "kit_host: perf summary renderer=%s %u frames rendered, %u idle iterations, %.2f s open "
             "(last partial window: %u frames, avg build=%.3f render=%.3f present=%.3f ms)",
             ren_name.c_str(), rendered, idle_iters, std::chrono::duration<double>(Clock::now() - t_open).count(),
             perf.frames, perf.build_ms / n, perf.render_ms / n, perf.present_ms / n);
    }

    // ---- Teardown. The order fixed real bugs; keep it. ----
    // 1. The game releases its textures and cancels pending input (e.g. a key rebind capture) while ImGui
    //    and the renderer are still alive.
    if (callbacks.on_before_teardown) callbacks.on_before_teardown(textures);
    // 2. Whatever the game did not release goes now, before the renderer that owns it.
    if (size_t leftover = textures.DestroyAll()) {
        Logf(callbacks, "kit_host: destroyed %zu texture(s) left alive by the UI", leftover);
    }
    // 3. Backends and context before the renderer and window they reference (the renderer backend destroys
    //    its font texture through the SDL_Renderer).
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    blit.scratch.clear();  // ImGui-allocated (it may hold a former draw-list command buffer)
    ResetWidgets();        // release ImGui-allocated splitter buffers and clear draw-list pointers before DestroyContext
    ImGui::DestroyContext(ctx);
    if (prev_ctx) ImGui::SetCurrentContext(prev_ctx);
    motion::Reset();  // tween state is keyed by ImGuiIDs of the context just destroyed
    if (hit_test_installed) SDL_SetWindowHitTest(win, nullptr, nullptr);
    // 4. Device, then window.
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    // 5. Pump and drain any SDL_EVENT_QUIT / SDL_EVENT_WINDOW_* emitted while tearing the launcher window
    //    down, so the game window created next cannot exit or resize on frame 0. SDL itself stays up: the game
    //    keeps using it, so no SDL_Quit / SDL_QuitSubSystem here.
    DrainWindowEvents();
    return RunResult::Completed;
}

}  // namespace ui_kit::host

#endif  // !_WIN32
