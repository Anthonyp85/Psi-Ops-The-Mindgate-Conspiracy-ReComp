// SPDX-License-Identifier: GPL-2.0-or-later
// Shared Mindgate/Psi-Ops ImGui theme, font loader, BMP writer, gamepad nav helper, UTF-8 / CLI / Gamescope
// helpers and update prefs. The live-synced Settings panels live in ui_panels_*.cpp.

#include "common/ui_common.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

#include <toml++/toml.hpp>

#include "core/input.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ui_common {

namespace {

namespace fs = std::filesystem;

}  // namespace

void ApplyMindgateTheme(float dpi_scale) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark(&st);

    st.WindowRounding = 8.0f;
    st.ChildRounding = 6.0f;
    st.FrameRounding = 5.0f;
    st.PopupRounding = 6.0f;
    st.ScrollbarRounding = 6.0f;
    st.GrabRounding = 5.0f;
    st.TabRounding = 6.0f;
    st.WindowBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;
    st.WindowPadding = ImVec2(14.0f, 12.0f);
    st.FramePadding = ImVec2(10.0f, 6.0f);
    st.ItemSpacing = ImVec2(10.0f, 8.0f);
    st.ScrollbarSize = 14.0f;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.95f, 0.98f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.55f, 0.62f, 0.70f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.075f, 0.105f, 0.97f);
    c[ImGuiCol_ChildBg] = ImVec4(0.080f, 0.108f, 0.150f, 0.95f);
    c[ImGuiCol_PopupBg] = ImVec4(0.070f, 0.095f, 0.135f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.16f, 0.27f, 0.38f, 0.85f);
    c[ImGuiCol_FrameBg] = ImVec4(0.10f, 0.14f, 0.20f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.14f, 0.22f, 0.30f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.17f, 0.30f, 0.42f, 1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.05f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.08f, 0.14f, 0.21f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(0.24f, 0.85f, 0.96f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.20f, 0.76f, 0.88f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.32f, 0.90f, 1.00f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.12f, 0.22f, 0.33f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.17f, 0.36f, 0.50f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.20f, 0.52f, 0.66f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.14f, 0.26f, 0.38f, 0.90f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.18f, 0.38f, 0.52f, 0.95f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.22f, 0.50f, 0.66f, 1.00f);
    c[ImGuiCol_Separator] = ImVec4(0.18f, 0.30f, 0.42f, 0.80f);
    c[ImGuiCol_Tab] = ImVec4(0.09f, 0.14f, 0.21f, 1.00f);
    c[ImGuiCol_TabHovered] = ImVec4(0.16f, 0.36f, 0.50f, 1.00f);
    c[ImGuiCol_TabSelected] = ImVec4(0.15f, 0.44f, 0.58f, 1.00f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.10f, 0.16f, 0.24f, 1.00f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.07f, 0.10f, 0.14f, 0.50f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(0.09f, 0.13f, 0.18f, 0.65f);
    c[ImGuiCol_NavHighlight] = ImVec4(0.28f, 0.88f, 0.98f, 1.00f);

    float sc = std::clamp(dpi_scale, 0.85f, 2.5f);
    st.ScaleAllSizes(sc);
}

void LoadUiFont(ImGuiIO& io, float dpi_scale) {
    float sc = std::clamp(dpi_scale, 0.85f, 2.5f);
    float px = std::round(16.0f * sc);
    std::error_code ec;
    // Safe to call again on DPI change: rebuild the atlas from scratch (callers invalidate the backend's font
    // texture before and recreate it after).
    io.Fonts->Clear();

#ifdef _WIN32
    static const char* const kFonts[] = {
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
    };
#else
    static const char* const kFonts[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    };
#endif

    for (const char* fpath : kFonts) {
        if (fs::is_regular_file(fpath, ec)) {
            ImFontConfig cfg;
            cfg.OversampleH = 2;
            cfg.OversampleV = 2;
            if (io.Fonts->AddFontFromFileTTF(fpath, px, &cfg)) return;
        }
    }
    ImFontConfig cfg;
    cfg.SizePixels = px;
    io.Fonts->AddFontDefault(&cfg);
}

bool WriteBmp32File(const fs::path& path, uint32_t width, uint32_t height, const uint8_t* pixels, uint32_t row_pitch,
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

void DrawBadge(const char* text, const ImVec4& bg_color, const ImVec4& text_color) {
    ImGui::PushStyleColor(ImGuiCol_Button, bg_color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg_color);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg_color);
    ImGui::PushStyleColor(ImGuiCol_Text, text_color);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
    ImGui::SmallButton(text);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
}

namespace {

uint16_t g_nav_prev_mask = 0;
bool g_nav_primed = false;

}  // namespace

void ResetGamepadNavState(bool prime_held) {
    g_nav_prev_mask = prime_held ? input::HeldOnAnyController() : 0u;
    g_nav_primed = true;
}

void SyncGamepadBackendFlag(ImGuiIO& io) {
    if (input::GetDeviceInfo(0).connected) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    else io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
}

void ReleaseGamepadNavKeys(ImGuiIO& io) {
    static constexpr ImGuiKey kPadKeys[] = {
        ImGuiKey_GamepadDpadUp,   ImGuiKey_GamepadDpadDown,  ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
        ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight, ImGuiKey_GamepadFaceLeft, ImGuiKey_GamepadFaceUp,
        ImGuiKey_GamepadL1,       ImGuiKey_GamepadR1,
    };
    for (ImGuiKey k : kPadKeys) io.AddKeyEvent(k, false);
    // Next poll primes from whatever is physically held then, so a held chord isn't seen as a fresh press.
    g_nav_primed = false;
}

GamepadNavEvents PollGamepadNavToImGui(ImGuiIO& io) {
    // On disconnect HeldOnAnyController() drops to 0, so every key below is released on the same frame;
    // HasGamepad is cleared too so ImGui stops gamepad navigation until a pad is back.
    SyncGamepadBackendFlag(io);
    uint16_t now = input::HeldOnAnyController();
    if (!g_nav_primed) {
        g_nav_prev_mask = now;
        g_nav_primed = true;
    }
    uint16_t pressed = uint16_t(now & ~g_nav_prev_mask);
    g_nav_prev_mask = now;

    // Standard XInput / SDL gamepad bitmask from core/input.h:
    // 0x0001 UP, 0x0002 DOWN, 0x0004 LEFT, 0x0008 RIGHT, 0x0010 START, 0x0020 BACK,
    // 0x0100 LB, 0x0200 RB, 0x1000 A, 0x2000 B, 0x4000 X, 0x8000 Y
    io.AddKeyEvent(ImGuiKey_GamepadDpadUp, (now & 0x0001u) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown, (now & 0x0002u) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, (now & 0x0004u) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (now & 0x0008u) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadFaceDown, (now & 0x1000u) != 0);   // A
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, (now & 0x2000u) != 0);  // B
    io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, (now & 0x4000u) != 0);   // X
    io.AddKeyEvent(ImGuiKey_GamepadFaceUp, (now & 0x8000u) != 0);     // Y
    io.AddKeyEvent(ImGuiKey_GamepadL1, (now & 0x0100u) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadR1, (now & 0x0200u) != 0);

    GamepadNavEvents ev{};
    ev.tab_prev = (pressed & 0x0100u) != 0;
    ev.tab_next = (pressed & 0x0200u) != 0;
    ev.start_pressed = (pressed & 0x0010u) != 0;
    ev.back_pressed = (pressed & 0x0020u) != 0;
    ev.confirm_pressed = (pressed & 0x1000u) != 0;
    ev.cancel_pressed = (pressed & 0x2000u) != 0;
    return ev;
}

#ifdef _WIN32
std::wstring Utf8ToWideStr(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string WideToUtf8Str(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
#endif

std::vector<std::string> GetProcessArgsUtf8() {
    std::vector<std::string> args;
#ifdef _WIN32
    const wchar_t* cmd = GetCommandLineW();
    if (!cmd) return args;
    const wchar_t* p = cmd;
    while (*p) {
        while (*p && std::iswspace(*p)) ++p;
        if (!*p) break;
        std::wstring a;
        bool q = false;
        while (*p && (q || !std::iswspace(*p))) {
            if (*p == L'"') q = !q;
            else a.push_back(*p);
            ++p;
        }
        args.push_back(WideToUtf8Str(a));
    }
#else
    std::ifstream f("/proc/self/cmdline", std::ios::binary);
    if (!f) return args;
    std::string raw((std::istreambuf_iterator<char>(f)), {});
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t nul = raw.find('\0', pos);
        if (nul == std::string::npos) nul = raw.size();
        args.emplace_back(raw.substr(pos, nul - pos));
        pos = nul + 1;
    }
#endif
    return args;
}

bool IsGamescope() {
#ifdef _WIN32
    return false;
#else
    if (const char* gs = std::getenv("GAMESCOPE_WAYLAND_DISPLAY"); gs && *gs) return true;
    if (const char* sd = std::getenv("SteamDeck"); sd && std::strcmp(sd, "1") == 0) return true;
    return false;
#endif
}

namespace {
std::mutex g_update_prefs_lock;
UpdateUiPrefs g_update_prefs{};
}  // namespace

UpdateUiPrefs& GetUpdatePrefs() { return g_update_prefs; }

void LoadUpdatePrefs(const void* toml_table) {
    if (!toml_table) return;
    const auto& root = *static_cast<const toml::table*>(toml_table);
    std::lock_guard<std::mutex> lk(g_update_prefs_lock);
    g_update_prefs.check_updates_on_startup =
        root["check_updates_on_startup"].value_or(g_update_prefs.check_updates_on_startup);
    if (auto tag = root["dismissed_update_tag"].value<std::string>()) {
        g_update_prefs.dismissed_update_tag = *tag;
    } else {
        g_update_prefs.dismissed_update_tag.clear();
    }
    g_update_prefs.show_cheats_hud =
        root["show_cheats_hud"].value_or(g_update_prefs.show_cheats_hud);
}

void SaveUpdatePrefs(void* toml_table) {
    if (!toml_table) return;
    auto& root = *static_cast<toml::table*>(toml_table);
    std::lock_guard<std::mutex> lk(g_update_prefs_lock);
    root.insert_or_assign("check_updates_on_startup", g_update_prefs.check_updates_on_startup);
    root.insert_or_assign("dismissed_update_tag", g_update_prefs.dismissed_update_tag);
    root.insert_or_assign("show_cheats_hud", g_update_prefs.show_cheats_hud);
}

std::string SanitizeUiText(const std::string& s, bool single_line, size_t max_chars) {
    std::string out;
    out.reserve(s.size());
    bool prev_space = true;
    size_t i = 0;
    while (i < s.size()) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        // Normalize common UTF-8 typographic punctuation into crisp ASCII equivalents for Latin-1 fonts
        if (c == 0xE2u && i + 2 < s.size()) {
            uint8_t b1 = static_cast<uint8_t>(s[i + 1]);
            uint8_t b2 = static_cast<uint8_t>(s[i + 2]);
            if (b1 == 0x80u && (b2 == 0x93u || b2 == 0x94u)) {
                out.push_back('-');
                prev_space = false;
                i += 3;
                continue;
            }
            if (b1 == 0x80u && (b2 == 0x98u || b2 == 0x99u)) {
                out.push_back('\'');
                prev_space = false;
                i += 3;
                continue;
            }
            if (b1 == 0x80u && (b2 == 0x9Cu || b2 == 0x9Du)) {
                out.push_back('"');
                prev_space = false;
                i += 3;
                continue;
            }
            if (b1 == 0x80u && b2 == 0xA2u) {
                out += "*";
                prev_space = false;
                i += 3;
                continue;
            }
            if (b1 == 0x80u && b2 == 0xA6u) {
                out += "...";
                prev_space = false;
                i += 3;
                continue;
            }
            if (b1 == 0x86u && b2 == 0x92u) {
                out += "->";
                prev_space = false;
                i += 3;
                continue;
            }
        }
        if (c == '\r') {
            ++i;
            continue;
        }
        if (c == '\n') {
            if (single_line) {
                if (!out.empty() && !prev_space) {
                    out += "  |  ";
                    prev_space = true;
                }
            } else if (!out.empty() && out.back() != '\n') {
                out.push_back('\n');
                prev_space = true;
            }
            ++i;
            continue;
        }
        if (c < 0x20u || c == 0x7Fu) {
            if (c == '\t' && !prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
            ++i;
            continue;
        }
        if (c == ' ') {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
            ++i;
            continue;
        }
        // Keep printable ASCII + valid 2-byte UTF-8 Latin-1 (U+00A0..U+00FF); skip higher planes
        if (c < 0x80u) {
            out.push_back(static_cast<char>(c));
            prev_space = false;
            ++i;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            uint32_t cp = ((uint32_t(c) & 0x1Fu) << 6) | (uint32_t(static_cast<uint8_t>(s[i + 1])) & 0x3Fu);
            if (cp >= 0xA0u && cp <= 0xFFu) {
                out.push_back(static_cast<char>(c));
                out.push_back(s[i + 1]);
                prev_space = false;
            }
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            i += 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            i += 4;
        } else {
            ++i;
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '|' || out.back() == '\n')) {
        out.pop_back();
    }
    if (max_chars > 4 && out.size() > max_chars) {
        size_t cut = max_chars - 3;
        while (cut > 0 && (static_cast<uint8_t>(out[cut]) & 0xC0u) == 0x80u) --cut;
        while (cut > max_chars / 2 && out[cut] != ' ') --cut;
        while (cut > 0 && (out[cut - 1] == ' ' || out[cut - 1] == '|')) --cut;
        out.resize(cut);
        out += "...";
    }
    return out;
}

}  // namespace ui_common
