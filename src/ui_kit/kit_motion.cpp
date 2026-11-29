// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: motion. Per-ImGuiID tweens advanced lazily against one global clock.
//
// Storage: one std::unordered_map per value kind (float, ImVec2, ImVec4, pulse), so the same ImGuiID used
// for a float tween and a colour tween never collide. A track remembers the frame and clock time it was
// last advanced; the next call on a later frame adds the clock time elapsed since then, so a widget that
// is skipped for a few frames resumes where the clock says it should be. Tracks not touched for more
// than kGcFrames frames are treated as absent on lookup (exact semantics) and swept from the maps
// periodically in NewFrame (memory only).

#include "kit_motion.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace ui_kit::motion {

namespace {

constexpr uint32_t kGcFrames = 120;     // a track untouched for more than this many frames is forgotten
constexpr uint32_t kSweepInterval = 64; // how often NewFrame walks the maps to free forgotten tracks
constexpr double kMaxRealDt = 1.0 / 15.0;
// Absolute slack when deciding a tween has finished, so float accumulation of a fixed step (12 x 1/60 is
// 0.19999999 or 0.20000002 depending on rounding) lands on the target on the expected frame.
constexpr float kDoneEpsilon = 1e-5f;

template <typename T>
struct Track {
    T start{};
    T target{};
    T value{};
    float elapsed = 0.0f;
    float duration = 0.0f;
    Ease ease = Ease::OutCubic;
    bool settled = true;
    uint32_t last_frame = 0;
    double last_time = 0.0;
};

struct PulseTrack {
    float elapsed = 0.0f;
    float duration = 0.0f;
    float value = 0.0f;
    bool settled = true;
    uint32_t last_frame = 0;
    double last_time = 0.0;
};

Config g_cfg{};
double g_time = 0.0;
float g_dt = 0.0f;
uint32_t g_frame = 0;
int g_requested = 0;

std::unordered_map<ImGuiID, Track<float>> g_f1;
std::unordered_map<ImGuiID, Track<ImVec2>> g_f2;
std::unordered_map<ImGuiID, Track<ImVec4>> g_f4;
std::unordered_map<ImGuiID, PulseTrack> g_pulse;

bool Snapping() { return g_cfg.clock == Clock::Settled || g_cfg.reduced; }

inline float LerpV(float a, float b, float e) { return a + (b - a) * e; }
inline ImVec2 LerpV(ImVec2 a, ImVec2 b, float e) { return ImVec2(a.x + (b.x - a.x) * e, a.y + (b.y - a.y) * e); }
inline ImVec4 LerpV(ImVec4 a, ImVec4 b, float e) {
    return ImVec4(a.x + (b.x - a.x) * e, a.y + (b.y - a.y) * e, a.z + (b.z - a.z) * e, a.w + (b.w - a.w) * e);
}

inline bool SameV(float a, float b) { return a == b; }
inline bool SameV(ImVec2 a, ImVec2 b) { return a.x == b.x && a.y == b.y; }
inline bool SameV(ImVec4 a, ImVec4 b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }

inline bool Expired(uint32_t last_frame) { return uint32_t(g_frame - last_frame) > kGcFrames; }

// Adds the clock time since the track was last advanced (once per frame).
template <typename Tr>
inline void Advance(Tr& t) {
    if (t.last_frame == g_frame) return;
    t.elapsed += float(g_time - t.last_time);
    t.last_frame = g_frame;
    t.last_time = g_time;
}

template <typename Tr>
inline void Stamp(Tr& t) {
    t.last_frame = g_frame;
    t.last_time = g_time;
}

template <typename T>
void SettleAt(Track<T>& t, const T& target) {
    t.start = target;
    t.target = target;
    t.value = target;
    t.elapsed = 0.0f;
    t.settled = true;
}

template <typename T>
void EvalTrack(Track<T>& t) {
    if (t.settled) return;
    if (t.duration <= 0.0f || t.elapsed + kDoneEpsilon >= t.duration) {
        t.value = t.target;  // exact, not start + (target - start) * 1
        t.settled = true;
        return;
    }
    t.value = LerpV(t.start, t.target, Evaluate(t.ease, t.elapsed / t.duration));
}

template <typename T>
T TweenImpl(std::unordered_map<ImGuiID, Track<T>>& map, ImGuiID id, const T* initial, const T& target,
            float duration, Ease ease) {
    auto it = map.find(id);
    if (it == map.end() || Expired(it->second.last_frame)) {
        if (it == map.end()) it = map.emplace(id, Track<T>{}).first;
        Track<T>& t = it->second;
        t = Track<T>{};
        Stamp(t);
        SettleAt(t, target);
        if (initial && !Snapping() && duration > 0.0f && !SameV(*initial, target)) {
            t.start = *initial;
            t.value = *initial;
            t.duration = duration;
            t.ease = ease;
            t.settled = false;
        }
        return t.value;
    }

    Track<T>& t = it->second;
    if (Snapping()) {
        Stamp(t);
        SettleAt(t, target);
        return target;
    }

    Advance(t);
    EvalTrack(t);  // value under the current target at this frame's time
    if (!SameV(t.target, target)) {
        // Retarget from wherever the value is now; elapsed restarts so there is no jump.
        t.start = t.value;
        t.target = target;
        t.elapsed = 0.0f;
        t.duration = duration;
        t.ease = ease;
        t.settled = false;
        if (duration <= 0.0f || SameV(t.start, target)) SettleAt(t, target);
    }
    // An unchanged target keeps the in-flight duration and ease: adopting new ones mid-flight would
    // change the curve parameter and make the value jump. They take effect on the next retarget.
    return t.value;
}

template <typename Map>
void Sweep(Map& map) {
    for (auto it = map.begin(); it != map.end();) {
        if (Expired(it->second.last_frame)) it = map.erase(it);
        else ++it;
    }
}

template <typename Map>
bool AnyLive(const Map& map) {
    for (const auto& kv : map) {
        const auto& t = kv.second;
        if (!t.settled && uint32_t(g_frame - t.last_frame) <= 1u) return true;
    }
    return false;
}

}  // namespace

void Configure(const Config& cfg) {
    g_cfg = cfg;
    if (g_cfg.clock == Clock::Settled) g_requested = 0;
}

const Config& GetConfig() { return g_cfg; }

void NewFrame(double real_dt) {
    double dt;
    if (g_cfg.clock == Clock::Settled) {
        dt = 0.0;  // frozen clock: anything drawn from Time() is identical on every frame
    } else if (g_cfg.clock == Clock::FixedStep) {
        dt = double(g_cfg.fixed_dt);
        if (!(dt > 0.0)) dt = 0.0;
    } else {
        dt = real_dt;
        if (!(dt > 0.0)) dt = 0.0;  // also rejects NaN
        if (dt > kMaxRealDt) dt = kMaxRealDt;
    }
    g_dt = float(dt);
    g_time += double(g_dt);
    ++g_frame;
    if (g_requested > 0) --g_requested;

    if (g_frame % kSweepInterval == 0) {
        Sweep(g_f1);
        Sweep(g_f2);
        Sweep(g_f4);
        Sweep(g_pulse);
    }
}

double Time() { return g_time; }
float DeltaTime() { return g_dt; }

float Tween(ImGuiID id, float target, float duration, Ease ease) {
    return TweenImpl(g_f1, id, static_cast<const float*>(nullptr), target, duration, ease);
}

ImVec2 TweenVec2(ImGuiID id, ImVec2 target, float duration, Ease ease) {
    return TweenImpl(g_f2, id, static_cast<const ImVec2*>(nullptr), target, duration, ease);
}

ImVec4 TweenColor(ImGuiID id, ImVec4 target, float duration, Ease ease) {
    return TweenImpl(g_f4, id, static_cast<const ImVec4*>(nullptr), target, duration, ease);
}

float TweenFrom(ImGuiID id, float initial, float target, float duration, Ease ease) {
    return TweenImpl(g_f1, id, &initial, target, duration, ease);
}

float Pulse(ImGuiID id, bool trigger, float duration) {
    auto it = g_pulse.find(id);
    if (Snapping()) {
        if (it != g_pulse.end()) {
            it->second.value = 0.0f;
            it->second.settled = true;
            Stamp(it->second);
        }
        return 0.0f;
    }
    if (it != g_pulse.end() && Expired(it->second.last_frame)) {
        it->second = PulseTrack{};
        Stamp(it->second);
    }
    if (trigger) {
        if (it == g_pulse.end()) it = g_pulse.emplace(id, PulseTrack{}).first;
        PulseTrack& p = it->second;
        Stamp(p);
        p.elapsed = 0.0f;
        p.duration = duration;
        p.value = 1.0f;
        p.settled = false;  // stays live until a later frame has returned 0
        return 1.0f;
    }
    if (it == g_pulse.end()) return 0.0f;
    PulseTrack& p = it->second;
    if (p.settled) {
        Stamp(p);
        return 0.0f;
    }
    Advance(p);
    if (p.duration <= 0.0f || p.elapsed + kDoneEpsilon >= p.duration) {
        p.value = 0.0f;
        p.settled = true;
    } else {
        p.value = 1.0f - Evaluate(Ease::OutCubic, p.elapsed / p.duration);
    }
    return p.value;
}

void Forget(ImGuiID id) {
    g_f1.erase(id);
    g_f2.erase(id);
    g_f4.erase(id);
    g_pulse.erase(id);
}

void RequestFrames(int frames) {
    if (g_cfg.clock == Clock::Settled) return;
    g_requested = std::max(g_requested, frames);
}

bool AnyActive() {
    if (g_cfg.clock == Clock::Settled) return false;
    if (g_requested > 0) return true;
    if (g_cfg.reduced) return false;
    return AnyLive(g_f1) || AnyLive(g_f2) || AnyLive(g_f4) || AnyLive(g_pulse);
}

void Reset() {
    g_f1.clear();
    g_f2.clear();
    g_f4.clear();
    g_pulse.clear();
    g_time = 0.0;
    g_dt = 0.0f;
    g_frame = 0;
    g_requested = 0;
}

float Evaluate(Ease ease, float t) {
    if (!(t > 0.0f)) return 0.0f;  // clamps negatives and NaN
    if (t >= 1.0f) return 1.0f;
    switch (ease) {
        case Ease::Linear:
            return t;
        case Ease::OutCubic: {
            float u = 1.0f - t;
            return 1.0f - u * u * u;
        }
        case Ease::InOutSine:
            return -(std::cos(3.14159265358979323846f * t) - 1.0f) * 0.5f;
        case Ease::OutBack: {
            constexpr float c1 = 1.70158f;
            constexpr float c3 = c1 + 1.0f;
            float u = t - 1.0f;
            return 1.0f + c3 * u * u * u + c1 * u * u;
        }
    }
    return t;
}

}  // namespace ui_kit::motion
