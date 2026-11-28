// SPDX-License-Identifier: GPL-2.0-or-later
// [launcher] settings.toml persistence for launcher layout, accent, motion, backdrop and window placement.
// Omitted from the document while all values are default, so an untouched launcher writes nothing new.

#include "common/launcher_prefs.h"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>

#include <toml++/toml.hpp>

#include "ui_kit/kit_tokens.h"

namespace launcher_prefs {

namespace {

Prefs g_prefs{};

constexpr const char* kTable = "launcher";

std::string LowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// Returns the lowercased value when it is one of `allowed`, otherwise the fallback.
template <size_t N>
std::string OneOf(std::string_view raw, const char* const (&allowed)[N], const char* fallback) {
    const std::string s = LowerAscii(raw);
    for (const char* a : allowed) {
        if (s == a) return s;
    }
    return fallback;
}

constexpr const char* kLayouts[] = {"tabs", "sidebar"};
constexpr const char* kBackdrops[] = {"procedural", "picture", "none"};
constexpr const char* kBlurs[] = {"strong", "light", "off"};

}  // namespace

Prefs& Get() { return g_prefs; }

std::string ValidAccent(std::string_view id) {
    const std::string s = LowerAscii(id);
    if (s.empty()) return s;
    int n = 0;
    const ui_kit::AccentSwatch* sw = ui_kit::AccentSwatches(&n);
    for (int i = 0; sw && i < n; ++i) {
        if (s == sw[i].id) return s;
    }
    return std::string();  // unknown id: the game's own accent
}

void Sanitize(Prefs& p) {
    const Prefs d{};
    p.layout = OneOf(p.layout, kLayouts, d.layout.c_str());
    p.accent = ValidAccent(p.accent);
    p.backdrop = OneOf(p.backdrop, kBackdrops, d.backdrop.c_str());
    p.backdrop_blur = OneOf(p.backdrop_blur, kBlurs, d.backdrop_blur.c_str());
    // Same limits as --launcher-size; a size outside them means "not saved".
    if (p.window_width < 640 || p.window_width > 7680 || p.window_height < 400 || p.window_height > 4320) {
        p.window_width = p.window_height = 0;
    }
    constexpr int kMaxCoord = 100000;
    if (!p.window_has_pos || p.window_width == 0 || p.window_x < -kMaxCoord || p.window_x > kMaxCoord ||
        p.window_y < -kMaxCoord || p.window_y > kMaxCoord) {
        p.window_has_pos = false;
        p.window_x = p.window_y = 0;
    }
    if (p.window_width == 0) p.window_maximized = false;
}

bool IsDefault(const Prefs& p) {
    const Prefs d{};
    return p.layout == d.layout && p.accent == d.accent && p.reduced_motion == d.reduced_motion &&
           p.backdrop == d.backdrop && p.backdrop_image == d.backdrop_image && p.backdrop_blur == d.backdrop_blur &&
           p.window_width == d.window_width && p.window_height == d.window_height &&
           p.window_has_pos == d.window_has_pos && p.window_x == d.window_x && p.window_y == d.window_y &&
           p.window_maximized == d.window_maximized;
}

void Load(const void* toml_table) {
    Prefs p{};
    if (toml_table != nullptr) {
        const auto& root = *static_cast<const toml::table*>(toml_table);
        if (const auto* tbl = root[kTable].as_table()) {
            if (auto v = (*tbl)["layout"].value<std::string>()) p.layout = *v;
            if (auto v = (*tbl)["accent"].value<std::string>()) p.accent = *v;
            if (auto v = (*tbl)["reduced_motion"].value<bool>()) p.reduced_motion = *v;
            if (auto v = (*tbl)["backdrop"].value<std::string>()) p.backdrop = *v;
            if (auto v = (*tbl)["backdrop_image"].value<std::string>()) p.backdrop_image = *v;
            if (auto v = (*tbl)["backdrop_blur"].value<std::string>()) p.backdrop_blur = *v;
            if (auto v = (*tbl)["window_width"].value<int64_t>()) p.window_width = int(std::clamp<int64_t>(*v, 0, 1 << 20));
            if (auto v = (*tbl)["window_height"].value<int64_t>()) p.window_height = int(std::clamp<int64_t>(*v, 0, 1 << 20));
            const auto wx = (*tbl)["window_x"].value<int64_t>();
            const auto wy = (*tbl)["window_y"].value<int64_t>();
            if (wx && wy) {
                p.window_has_pos = true;
                p.window_x = int(std::clamp<int64_t>(*wx, -(1 << 20), 1 << 20));
                p.window_y = int(std::clamp<int64_t>(*wy, -(1 << 20), 1 << 20));
            }
            if (auto v = (*tbl)["window_maximized"].value<bool>()) p.window_maximized = *v;
        }
    }
    Sanitize(p);
    g_prefs = std::move(p);
}

void Save(void* toml_table) {
    if (toml_table == nullptr) return;
    auto& root = *static_cast<toml::table*>(toml_table);
    Prefs p = g_prefs;
    Sanitize(p);
    if (IsDefault(p)) {
        // Omit [launcher] while everything is default, and drop a stale table on a round-trip back to default.
        root.erase(kTable);
        return;
    }
    const Prefs d{};
    toml::table tbl;
    if (p.layout != d.layout) tbl.insert("layout", p.layout);
    if (p.accent != d.accent) tbl.insert("accent", p.accent);
    if (p.reduced_motion != d.reduced_motion) tbl.insert("reduced_motion", p.reduced_motion);
    if (p.backdrop != d.backdrop) tbl.insert("backdrop", p.backdrop);
    if (p.backdrop_image != d.backdrop_image) tbl.insert("backdrop_image", p.backdrop_image);
    if (p.backdrop_blur != d.backdrop_blur) tbl.insert("backdrop_blur", p.backdrop_blur);
    if (p.window_width > 0 && p.window_height > 0) {
        tbl.insert("window_width", int64_t(p.window_width));
        tbl.insert("window_height", int64_t(p.window_height));
        if (p.window_has_pos) {
            tbl.insert("window_x", int64_t(p.window_x));
            tbl.insert("window_y", int64_t(p.window_y));
        }
        if (p.window_maximized) tbl.insert("window_maximized", true);
    }
    root.insert_or_assign(kTable, std::move(tbl));
}

}  // namespace launcher_prefs
