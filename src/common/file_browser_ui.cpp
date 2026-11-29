// SPDX-License-Identifier: GPL-2.0-or-later
// In-App Gamepad/Touch/Mouse XISO File Browser with Steam Deck microSD Quick-Jump
// and live app::ValidateDiscImage() status badges. OpenOptions turn the same browser into a picture picker
// (other extensions, no disc validation, a listed file is selectable at once).
//
// Drawn with the launcher kit: one full-display window (no background) carries a dimming scrim and a centred
// opaque panel with a header (title, disc-image filter, Up, current path), a quick-jump list on the left, the
// folder listing on the right (clipped, so large folders stay fast), a status strip with the validation result
// of the highlighted file, and a footer with input hints and the action buttons. Both lists live in
// navigation-flattened children, so the D-pad moves freely between header, quick jumps, rows and footer.

#include "common/file_browser_ui.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <imgui.h>

#include "ui_kit/kit_draw.h"
#include "ui_kit/kit_fonts.h"
#include "ui_kit/kit_tokens.h"
#include "ui_kit/kit_widgets.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace file_browser_ui {

namespace {

namespace fs = std::filesystem;
namespace uk = ui_kit;

std::string LowerAscii(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool EndsWithAny(const std::string& name, const std::vector<std::string>& endings) {
    const std::string l = LowerAscii(name);
    for (const std::string& e : endings) {
        if (!e.empty() && l.size() >= e.size() && l.compare(l.size() - e.size(), e.size(), e) == 0) return true;
    }
    return false;
}

// "PNG" for "photo.png": the extension in upper case, or "" when there is none.
std::string UpperExtension(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return std::string();
    std::string e = name.substr(dot + 1);
    for (char& c : e) c = char(std::toupper(static_cast<unsigned char>(c)));
    return e;
}

std::string FormatBytes(uint64_t b) {
    char buf[48];
    if (b >= (1ull << 30)) std::snprintf(buf, sizeof(buf), "%.2f GB", double(b) / double(1ull << 30));
    else if (b >= (1ull << 20)) std::snprintf(buf, sizeof(buf), "%.1f MB", double(b) / double(1ull << 20));
    else if (b >= (1ull << 10)) std::snprintf(buf, sizeof(buf), "%.1f KB", double(b) / double(1ull << 10));
    else std::snprintf(buf, sizeof(buf), "%llu B", (unsigned long long)b);
    return buf;
}

// ---- Layout helpers ------------------------------------------------------------------------------------------

inline float Dp(float v) { return uk::T().dp(v); }
inline float Snap(float v) { return std::round(v); }
inline float Hairline() { return std::max(1.0f, uk::T().dp(uk::T().border_width)); }

ImU32 OpaqueOverBase(ImU32 c) {
    const float a = float((c >> IM_COL32_A_SHIFT) & 0xFFu) / 255.0f;
    return uk::Mix(uk::T().surface_base | IM_COL32_A_MASK, c | IM_COL32_A_MASK, a);
}

float TextW(ImFont* f, const char* b, const char* e = nullptr) {
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, b, e).x;
}

float LineY(float y0, float h, const ImFont* f) { return Snap(y0 + (h - f->FontSize) * 0.5f); }

void Label(ImDrawList* dl, ImFont* f, float x, float y, ImU32 col, const char* s, float max_w) {
    if (max_w <= 1.0f || !s || !*s) return;
    uk::draw::TextEllipsis(dl, f, f->FontSize, ImVec2(Snap(x), Snap(y)), col, s, max_w);
}

bool IsSep(char c) {
#ifdef _WIN32
    return c == '\\' || c == '/';
#else
    return c == '/';
#endif
}

// Single line ellipsised from the LEFT ("...\deep\folder"), so the deepest folders stay visible. Cuts on a
// UTF-8 code point boundary and, where possible, just before a path separator.
void LabelLeftEllipsis(ImDrawList* dl, ImFont* f, float x, float y, ImU32 col, const std::string& s, float max_w) {
    if (max_w <= 1.0f || s.empty()) return;
    const ImVec2 pos(Snap(x), Snap(y));
    if (TextW(f, s.c_str()) <= max_w) {
        dl->AddText(f, f->FontSize, pos, col, s.c_str());
        return;
    }
    const char* ell = "...";
    const float avail = max_w - TextW(f, ell);
    size_t cut = s.size();
    for (size_t i = 1; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0u) == 0x80u) continue;  // UTF-8 continuation byte
        if (TextW(f, s.c_str() + i) <= avail) {
            cut = i;
            break;
        }
    }
    if (cut >= s.size()) {
        dl->AddText(f, f->FontSize, pos, col, ell);
        return;
    }
    for (size_t j = cut; j + 1 < s.size(); ++j) {
        if (IsSep(s[j])) {
            cut = j;
            break;
        }
    }
    const std::string shown = std::string(ell) + s.substr(cut);
    dl->AddText(f, f->FontSize, pos, col, shown.c_str());
}

// Width a kit Button would choose for this label (same formula as ui_kit::Button), so a row of buttons can be
// right-aligned before it is drawn.
float ButtonWidth(const char* label, bool icon) {
    const float tw = TextW(uk::FontStrong(), label);
    const bool has_icon = icon && uk::F().has_icons;
    return std::ceil(2.0f * Dp(12) + tw + (has_icon ? Dp(16) + Dp(8) : 0.0f));
}

// Transparent Selectable colours: the kit draws row washes and the focus ring itself.
void PushInvisibleSelectable() {
    const ImU32 none = IM_COL32(0, 0, 0, 0);
    ImGui::PushStyleColor(ImGuiCol_Header, none);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, none);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, none);
    ImGui::PushStyleColor(ImGuiCol_NavHighlight, none);
}
void PopInvisibleSelectable() { ImGui::PopStyleColor(4); }

// Row wash (hover / selected) and focus ring, inset inside the row so the ring is not clipped by the list.
void DrawRowState(ImDrawList* dl, ImVec2 a, ImVec2 b, bool selected, bool hovered, bool focused, ImU32 under) {
    const uk::Theme& t = uk::T();
    const ImVec2 wa(a.x + Dp(4), a.y + Dp(2)), wb(b.x - Dp(4), b.y - Dp(2));
    const float r = Dp(t.radius_sm);
    if (selected) {
        uk::draw::Fill(dl, wa, wb, r, t.accent_subtle, under);
    } else if (hovered) {
        uk::draw::Fill(dl, wa, wb, r, t.glass_subtle, under);
    }
    if (focused) uk::draw::FocusRing(dl, wa, wb, r);
}

}  // namespace

OpenOptions PictureOptions() {
    OpenOptions o;
    o.title = "Choose a background picture";
    o.extensions = {".png", ".bmp"};
    o.filter_label = "Pictures only";
    o.type_label = "Picture";
    o.select_label = "Use picture";
    o.empty_label = "No folders or pictures here.";
    o.hint = "Highlight a .png or .bmp picture to use it as the launcher background.";
    o.icon = uk::Icon::Image;
    o.validate_disc = false;
    return o;
}

bool FileBrowserUi::Matches(const std::string& name) const { return EndsWithAny(name, opts_.extensions); }

bool FileBrowserUi::CanConfirm(int idx) const {
    if (idx < 0 || idx >= int(entries_.size())) return false;
    const Entry& e = entries_[size_t(idx)];
    if (e.is_dir) return false;
    return opts_.validate_disc ? IsVerified(idx) : Matches(e.name);
}

// ---- Quick jumps ---------------------------------------------------------------------------------------------

void FileBrowserUi::RefreshQuickJumps() {
    std::vector<QuickJump> qj;
    std::error_code ec;
    auto add_unique = [&](const std::string& label, const fs::path& p, bool require_dir, uk::Icon icon,
                          const char* group) {
        if (p.empty()) return;
        if (require_dir && !fs::is_directory(p, ec)) return;
        for (const auto& existing : qj) {
            if (existing.dir == p) return;
        }
        qj.push_back({label, p, icon, group});
    };

    add_unique("Game folder", app::ExeDir(), true, uk::Icon::Folder, "Places");

#ifdef _WIN32
    auto known_dir = [](REFKNOWNFOLDERID fid) -> fs::path {
        PWSTR raw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &raw)) && raw) {
            fs::path p(raw);
            CoTaskMemFree(raw);
            return p;
        }
        return {};
    };
    fs::path home = known_dir(FOLDERID_Profile);
    if (home.empty()) {
        if (const wchar_t* up = _wgetenv(L"USERPROFILE"); up && *up) {
            home = fs::path(up);
        } else if (const wchar_t* hd = _wgetenv(L"HOMEDRIVE"), *hp = _wgetenv(L"HOMEPATH"); hd && hp && *hd && *hp) {
            home = fs::path(std::wstring(hd) + std::wstring(hp));
        } else if (const wchar_t* hm = _wgetenv(L"HOME"); hm && *hm) {
            home = fs::path(hm);
        }
    }
    fs::path downloads = known_dir(FOLDERID_Downloads);
    if (downloads.empty() && !home.empty()) downloads = home / "Downloads";
    fs::path desktop = known_dir(FOLDERID_Desktop);
    if (desktop.empty() && !home.empty()) desktop = home / "Desktop";

    add_unique("Home", home, false, uk::Icon::Home, "Places");
    add_unique("Downloads", downloads, false, uk::Icon::Download, "Places");
    add_unique("Desktop", desktop, false, uk::Icon::Desktop, "Places");

    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (mask & (1u << i)) {
            char root[4] = {char('A' + i), ':', '\\', '\0'};
            UINT dt = GetDriveTypeA(root);
            if (dt == DRIVE_FIXED || dt == DRIVE_REMOVABLE || dt == DRIVE_REMOTE) {
                std::string lbl = std::string("Drive ") + char('A' + i) + ":";
                add_unique(lbl, fs::path(root), true, dt == DRIVE_REMOVABLE ? uk::Icon::SdCard : uk::Icon::HardDrive,
                           "Drives");
            }
        }
    }
#else
    fs::path home;
    if (const char* hm = std::getenv("HOME"); hm && *hm) {
        home = fs::path(hm);
    } else if (fs::is_directory("/home/deck", ec)) {
        home = fs::path("/home/deck");
    }
    if (!home.empty()) {
        add_unique("Home", home, false, uk::Icon::Home, "Places");
        add_unique("Downloads", home / "Downloads", false, uk::Icon::Download, "Places");
        add_unique("Desktop", home / "Desktop", false, uk::Icon::Desktop, "Places");
        add_unique("Games", home / "Games", true, uk::Icon::Folder, "Places");
    }

    // Auto-detected Steam Deck microSD mounts (/run/media/mmcblk0p1 & /run/media/<user>/*)
    add_unique("Steam Deck microSD", fs::path("/run/media/mmcblk0p1"), true, uk::Icon::SdCard, "Drives");
    auto scan_media_user = [&](const fs::path& base) {
        if (!fs::is_directory(base, ec)) return;
        for (auto it = fs::directory_iterator(base, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (it->is_directory(ec)) {
                add_unique("microSD: " + app::PathToUtf8(it->path().filename()), it->path(), true, uk::Icon::SdCard,
                           "Drives");
            }
        }
    };
    if (const char* user = std::getenv("USER"); user && *user) {
        scan_media_user(fs::path("/run/media") / user);
    }
    scan_media_user(fs::path("/run/media/deck"));
    if (fs::is_directory("/run/media", ec)) {
        for (auto it = fs::directory_iterator("/run/media", fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code dec;
            if (it->is_directory(dec) && it->path().filename() != "mmcblk0p1") {
                scan_media_user(it->path());
            }
        }
    }

    add_unique("File system root", fs::path("/"), true, uk::Icon::HardDrive, "Drives");
#endif
    jumps_ = std::move(qj);
}

// ---- State ---------------------------------------------------------------------------------------------------

void FileBrowserUi::Open(const fs::path& start_dir, const OpenOptions& options) {
    // The filter toggle keeps its state between visits of the same kind; a different kind starts filtered.
    if (options.extensions != opts_.extensions || options.validate_disc != opts_.validate_disc) {
        iso_filter_only_ = true;
    }
    opts_ = options;
    open_ = true;
    status_error_.clear();
    has_validation_ = false;
    inspected_path_.clear();
    selected_idx_ = -1;
    focus_on_open_ = true;

    std::error_code ec;
    fs::path target = start_dir;
    if (target.empty() && opts_.validate_disc && !app::Get().iso_path.empty()) {
        fs::path p = app::Utf8ToPath(app::Get().iso_path);
        if (p.is_relative()) p = (app::ExeDir() / p).lexically_normal();
        if (fs::is_regular_file(p, ec)) target = p.parent_path();
        else if (fs::is_directory(p, ec)) target = p;
    }
    if (target.empty() || !fs::is_directory(target, ec)) {
        target = app::ExeDir();
    }
    NavigateTo(target);  // also rebuilds the quick jumps, so media mounted since the last visit appears
}

void FileBrowserUi::Close() { open_ = false; }

void FileBrowserUi::NavigateTo(const fs::path& dir) {
    std::error_code ec;
    fs::path norm = fs::weakly_canonical(dir, ec);
    if (ec || !fs::is_directory(norm, ec)) norm = dir;
    current_dir_ = norm;
    selected_idx_ = -1;
    pending_row_focus_ = -1;
    has_validation_ = false;
    inspected_path_.clear();
    status_error_.clear();
    RefreshEntries();
    RefreshQuickJumps();

    // Highlight the quick jump that contains the current folder most closely (longest matching prefix).
    active_jump_ = -1;
    size_t best = 0;
    for (int i = 0; i < int(jumps_.size()); ++i) {
        const fs::path& jd = jumps_[size_t(i)].dir;
        size_t n = 0;
        auto a = jd.begin(), b = current_dir_.begin();
        bool prefix = true;
        for (; a != jd.end(); ++a, ++b) {
            if (b == current_dir_.end() || *a != *b) {
                prefix = false;
                break;
            }
            ++n;
        }
        if (prefix && n > best) {
            best = n;
            active_jump_ = i;
        }
    }
}

void FileBrowserUi::RefreshEntries() {
    entries_.clear();
    std::error_code ec;
    if (!fs::is_directory(current_dir_, ec)) {
        status_error_ = "This folder cannot be read: " + app::PathToUtf8(current_dir_);
        return;
    }
    std::vector<Entry> dirs;
    std::vector<Entry> files;
    try {
        for (auto it = fs::directory_iterator(current_dir_, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code iec;
            bool is_d = it->is_directory(iec);
            std::string name = app::PathToUtf8(it->path().filename());
            if (name.empty()) continue;
            if (is_d) {
                dirs.push_back({it->path(), name, true, 0});
            } else if (it->is_regular_file(iec)) {
                if (!iso_filter_only_ || Matches(name)) {
                    files.push_back({it->path(), name, false, it->file_size(iec)});
                }
            }
        }
    } catch (...) {
        status_error_ = "Error while reading this folder: " + app::PathToUtf8(current_dir_);
    }
    auto cmp = [](const Entry& a, const Entry& b) { return LowerAscii(a.name) < LowerAscii(b.name); };
    std::sort(dirs.begin(), dirs.end(), cmp);
    std::sort(files.begin(), files.end(), cmp);
    for (auto& d : dirs) entries_.push_back(std::move(d));
    for (auto& f : files) entries_.push_back(std::move(f));
}

void FileBrowserUi::InspectSelectedFile(const fs::path& p) {
    if (!opts_.validate_disc) return;  // pictures are checked by the caller when they are used
    if (inspected_path_ == p && has_validation_) return;
    inspected_path_ = p;
    validation_ = app::DiscValidation{};
    app::ValidateDiscImage(p, validation_);
    has_validation_ = true;
}

bool FileBrowserUi::HasResultFor(int idx) const {
    if (idx < 0 || idx >= int(entries_.size())) return false;
    const Entry& e = entries_[size_t(idx)];
    return !e.is_dir && has_validation_ && inspected_path_ == e.path;
}

bool FileBrowserUi::IsVerified(int idx) const { return HasResultFor(idx) && validation_.valid; }

// ---- Drawing -------------------------------------------------------------------------------------------------

bool FileBrowserUi::Draw(fs::path& out_selected) {
    if (!open_) return false;

    const uk::Theme& t = uk::T();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 disp = io.DisplaySize;
    const bool pad = (io.BackendFlags & ImGuiBackendFlags_HasGamepad) != 0;
    const char* key_a = pad ? "A" : "Enter";

    if (focus_on_open_) {
        // A gamepad / keyboard user (navigation visible, e.g. after pressing Browse with A) starts on the first row.
        if (io.NavVisible && !entries_.empty()) focus_list_pending_ = true;
        focus_on_open_ = false;
    }
    {
        // Focus last frame is where the press happened (a move resolves on the next frame).
        const bool k_right = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight) || ImGui::IsKeyPressed(ImGuiKey_RightArrow);
        const bool k_down = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) || ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        if (io.NavVisible) {
            if (k_right && prev_jump_focus_ >= 0 && !entries_.empty()) {
                pending_row_focus_ = (selected_idx_ >= 0 && selected_idx_ < int(entries_.size())) ? selected_idx_ : 0;
                pending_row_delay_ = 0;
            }
            if (k_down && ((prev_row_focus_ >= 0 && prev_row_focus_ == int(entries_.size()) - 1) ||
                           (prev_jump_focus_ >= 0 && prev_jump_focus_ == int(jumps_.size()) - 1))) {
                pending_footer_focus_ = true;
            }
            const bool k_up = ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp) || ImGui::IsKeyPressed(ImGuiKey_UpArrow);
            if (k_up && prev_footer_focus_ && !entries_.empty()) {
                pending_row_focus_ = (selected_idx_ >= 0 && selected_idx_ < int(entries_.size()))
                                         ? selected_idx_
                                         : int(entries_.size()) - 1;
                // Dear ImGui resolves its own Up move from the footer in the same frame; override it one frame later.
                pending_row_delay_ = 1;
            }
        }
        prev_row_focus_ = -1;
        prev_jump_focus_ = -1;
        prev_footer_focus_ = false;
    }

    // Panel: up to 92 % x 88 % of the display, capped.
    const float w = Snap(std::min(disp.x * 0.92f, Dp(1080)));
    const float h = Snap(std::min(disp.y * 0.88f, Dp(680)));
    const ImVec2 p0(Snap((disp.x - w) * 0.5f), Snap((disp.y - h) * 0.5f));
    const ImVec2 p1(p0.x + w, p0.y + h);

    // One full-display window: it dims the page, blocks mouse input to it, and never paints a background of its
    // own (NoBackground also neutralises any WindowBg colour the caller pushes).
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(disp, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    const ImGuiWindowFlags wflags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                                    ImGuiWindowFlags_NoScrollWithMouse;
    const bool visible = ImGui::Begin("##psiops_disc_browser", nullptr, wflags);
    ImGui::PopStyleVar(3);

    bool confirmed = false;
    if (visible) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImFont* fb = uk::FontBody();
        ImFont* fs_ = uk::FontStrong();
        ImFont* fc = uk::FontCaption();
        ImFont* fcs = uk::FontCaptionStrong();
        ImFont* ft = uk::FontTitle();

        // Scrim and panel.
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), disp, t.overlay_scrim);
        const ImU32 panel = OpaqueOverBase(t.glass_strong);
        const float radius = Dp(t.radius_lg);
        uk::draw::SoftShadow(dl, p0, p1, radius, Dp(24), 0);
        uk::draw::Panel(dl, p0, p1, radius, panel, t.border_strong, panel);

        const float padx = Dp(20);
        int navigate_idx = -1;      // entry folder to open after the list is drawn
        int jump_idx = -1;          // quick jump picked this frame
        bool jump_focused = false;  // a quick jump has navigation focus (the A hint then says "Go")
        bool go_up = false;

        // ---- Header row 1: title, filter toggle, close ---------------------------------------------------
        const float row1_y = p0.y + Dp(14);
        const float row1_h = Dp(36);
        float tx = p0.x + padx;
        if (uk::F().has_icons) {
            const float isz = Dp(22);
            uk::draw::IconGlyph(dl, ImVec2(tx, Snap(row1_y + (row1_h - isz) * 0.5f)), isz, opts_.icon,
                                t.accent_bright);
            tx += isz + Dp(10);
        }
        const float close_w = Dp(t.control_height);
        const float toggle_w = Dp(40), toggle_h = Dp(22);
        const char* filter_label = opts_.filter_label.c_str();
        const float filter_lw = TextW(fb, filter_label);
        const float close_x = p1.x - padx - close_w;
        const float toggle_x = close_x - Dp(16) - toggle_w;
        const float filter_x = toggle_x - Dp(10) - filter_lw;
        Label(dl, ft, tx, LineY(row1_y, row1_h, ft), t.text_primary, opts_.title.c_str(),
              filter_x - Dp(16) - tx);
        Label(dl, fb, filter_x, LineY(row1_y, row1_h, fb), t.text_secondary, filter_label, filter_lw + 1.0f);
        ImGui::SetCursorScreenPos(ImVec2(toggle_x, Snap(row1_y + (row1_h - toggle_h) * 0.5f)));
        if (uk::Toggle("##fb_filter", &iso_filter_only_)) {
            RefreshEntries();
            selected_idx_ = -1;  // indices refer to the old listing
        }
        ImGui::SetCursorScreenPos(ImVec2(close_x, Snap(row1_y + (row1_h - close_w) * 0.5f)));
        if (uk::IconButton("##fb_close", uk::Icon::Close, "Cancel")) open_ = false;

        // ---- Header row 2: Up + current path ---------------------------------------------------------------
        const float row2_y = row1_y + row1_h + Dp(10);
        const float ctl_h = Dp(36);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + padx, row2_y));
        const bool can_up = current_dir_.has_parent_path() && current_dir_.parent_path() != current_dir_;
        // In an empty or unreadable folder there is no row to take focus after a folder change: use Up instead.
        if (focus_list_pending_ && entries_.empty() && can_up) {
            ImGui::SetKeyboardFocusHere();
            focus_list_pending_ = false;
        }
        ImGui::BeginDisabled(!can_up);
        const float up_w = ButtonWidth("Up", true);
        if (uk::Button("Up##fb_up", uk::ButtonKind::Secondary, ImVec2(up_w, ctl_h), uk::Icon::ArrowUp)) go_up = true;
        ImGui::EndDisabled();
        {
            const ImVec2 a(p0.x + padx + up_w + Dp(8), row2_y), b(p1.x - padx, row2_y + ctl_h);
            uk::draw::Panel(dl, a, b, Dp(t.radius_sm), uk::Mix(panel, t.neutral[0] | IM_COL32_A_MASK, 0.35f),
                            t.border, panel);
            float x = a.x + Dp(12);
            if (uk::F().has_icons) {
                const float isz = Dp(16);
                uk::draw::IconGlyph(dl, ImVec2(x, Snap(a.y + (ctl_h - isz) * 0.5f)), isz, uk::Icon::FolderOpen,
                                    t.text_tertiary);
                x += isz + Dp(8);
            }
            LabelLeftEllipsis(dl, fb, x, LineY(a.y, ctl_h, fb), t.text_primary, app::PathToUtf8(current_dir_),
                              b.x - Dp(12) - x);
        }
        const float head_bottom = row2_y + ctl_h + Dp(14);
        dl->AddRectFilled(ImVec2(p0.x + Hairline(), head_bottom - Hairline()), ImVec2(p1.x - Hairline(), head_bottom),
                          t.divider);

        // ---- Footer geometry ------------------------------------------------------------------------------
        const float foot_h = Dp(60);
        const float status_h = Dp(46);
        const float foot_top = p1.y - foot_h;
        const float status_top = foot_top - status_h;
        dl->AddRectFilled(ImVec2(p0.x + Hairline(), status_top), ImVec2(p1.x - Hairline(), status_top + Hairline()),
                          t.divider);

        // ---- Body: quick jumps (left) and entries (right) ---------------------------------------------------
        const float body_top = head_bottom + Dp(8);
        const float body_bottom = status_top - Dp(8);
        const float body_h = std::max(Dp(80), body_bottom - body_top);
        const float side_x = p0.x + Dp(12);
        const float side_w = Snap(std::min(Dp(228), w * 0.3f));
        const float list_x = side_x + side_w + Dp(12);
        const float list_w = p1.x - Dp(12) - list_x;
        dl->AddRectFilled(ImVec2(list_x - Dp(6), body_top + Dp(4)), ImVec2(list_x - Dp(6) + Hairline(), body_bottom - Dp(4)),
                          t.divider);

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        PushInvisibleSelectable();

        // Quick-jump list.
        ImGui::SetCursorScreenPos(ImVec2(side_x, body_top));
        if (ImGui::BeginChild("##fb_jumps", ImVec2(side_w, body_h), ImGuiChildFlags_NavFlattened,
                              ImGuiWindowFlags_NoBackground)) {
            ImDrawList* jdl = ImGui::GetWindowDrawList();
            const float row_w = ImGui::GetContentRegionAvail().x;
            const float jrow_h = Dp(40);
            const char* last_group = nullptr;
            for (int i = 0; i < int(jumps_.size()); ++i) {
                const QuickJump& q = jumps_[size_t(i)];
                if (!last_group || std::string(last_group) != q.group) {
                    last_group = q.group;
                    const ImVec2 c = ImGui::GetCursorScreenPos();
                    const float cap_h = Dp(i == 0 ? 24 : 34);
                    Label(jdl, fcs, c.x + Dp(12), c.y + cap_h - fcs->FontSize - Dp(6), t.text_tertiary, q.group,
                          row_w - Dp(24));
                    ImGui::Dummy(ImVec2(row_w, cap_h));
                }
                ImGui::PushID(i);
                const ImVec2 a = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##jump", false, ImGuiSelectableFlags_None, ImVec2(row_w, jrow_h))) jump_idx = i;
                const bool foc = ImGui::IsItemFocused(), hov = ImGui::IsItemHovered();
                if (foc) {
                    jump_focused = true;
                    prev_jump_focus_ = i;
                }
                const ImVec2 b(a.x + row_w, a.y + jrow_h);
                const bool active = i == active_jump_;
                DrawRowState(jdl, a, b, active, hov, foc, panel);
                if (active) {
                    // Selection mark: a short accent bar at the left edge, like the kit's navigation rail.
                    const float bh = Dp(16);
                    uk::draw::Fill(jdl, ImVec2(a.x + Dp(4), Snap(a.y + (jrow_h - bh) * 0.5f)),
                                   ImVec2(a.x + Dp(7), Snap(a.y + (jrow_h + bh) * 0.5f)), Dp(1.5f), t.accent_bright,
                                   panel);
                }
                float x = a.x + Dp(16);
                if (uk::F().has_icons) {
                    const float isz = Dp(18);
                    uk::draw::IconGlyph(jdl, ImVec2(x, Snap(a.y + (jrow_h - isz) * 0.5f)), isz, q.icon,
                                        active ? t.accent_bright : t.text_secondary);
                    x += isz + Dp(10);
                }
                Label(jdl, active ? fs_ : fb, x, LineY(a.y, jrow_h, fb), active ? t.text_primary : t.text_secondary,
                      q.label.c_str(), b.x - Dp(10) - x);
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        // Entry list: column header, then a clipped list of rows.
        const float head_row_h = Dp(28);
        const float row_h = Dp(40);
        const float type_w = Dp(104);
        const float size_w = Dp(92);
        float col_type_x = 0.0f, col_size_r = 0.0f, col_name_x = 0.0f;  // set inside the child, used by the header
        ImGui::SetCursorScreenPos(ImVec2(list_x, body_top + head_row_h));
        if (focus_list_pending_) ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
        if (ImGui::BeginChild("##fb_entries", ImVec2(list_w, body_h - head_row_h), ImGuiChildFlags_NavFlattened,
                              ImGuiWindowFlags_NoBackground)) {
            ImDrawList* ldl = ImGui::GetWindowDrawList();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float row_w = ImGui::GetContentRegionAvail().x;
            col_name_x = origin.x + Dp(16) + (uk::F().has_icons ? Dp(20) + Dp(12) : 0.0f);
            col_size_r = origin.x + row_w - Dp(16);
            col_type_x = col_size_r - size_w - type_w;

            if (entries_.empty()) {
                const char* msg = !status_error_.empty() ? status_error_.c_str()
                                  : iso_filter_only_     ? opts_.empty_label.c_str()
                                                         : "This folder is empty.";
                const ImU32 col = !status_error_.empty() ? t.bad.fg : t.text_tertiary;
                Label(ldl, fb, origin.x + Dp(16), origin.y + Dp(12), col, msg, row_w - Dp(32));
                ImGui::Dummy(ImVec2(row_w, Dp(40)));
                focus_list_pending_ = false;  // nothing to focus in an empty / unreadable folder
            }

            // Row washes go to a channel under the row content and are drawn after the loop, so a highlight that
            // follows focus to a later row this frame never leaves the previous row washed for a frame.
            struct RowState {
                ImVec2 a, b;
                int idx;
                bool hov, foc;
            };
            std::vector<RowState> row_states;
            ImDrawListSplitter splitter;
            splitter.Split(ldl, 2);
            splitter.SetCurrentChannel(ldl, 1);

            ImGuiListClipper clipper;
            clipper.Begin(int(entries_.size()), row_h);
            if (focus_list_pending_ && !entries_.empty()) clipper.IncludeItemByIndex(0);
            if (pending_row_focus_ >= int(entries_.size())) pending_row_focus_ = -1;
            const bool row_focus_now = pending_row_focus_ >= 0 && pending_row_delay_ <= 0;
            if (pending_row_delay_ > 0) --pending_row_delay_;
            if (row_focus_now) clipper.IncludeItemByIndex(pending_row_focus_);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const Entry& e = entries_[size_t(i)];
                    ImGui::PushID(i);
                    if (i == 0 && focus_list_pending_) {
                        ImGui::SetKeyboardFocusHere();
                        focus_list_pending_ = false;
                        pending_row_focus_ = -1;
                    } else if (row_focus_now && i == pending_row_focus_) {
                        ImGui::SetKeyboardFocusHere();
                        pending_row_focus_ = -1;
                    }
                    const ImVec2 a = ImGui::GetCursorScreenPos();
                    const bool sel = selected_idx_ == i;
                    const bool pressed = ImGui::Selectable("##entry", sel, ImGuiSelectableFlags_AllowDoubleClick,
                                                           ImVec2(row_w, row_h));
                    // The first D-pad / arrow press in a browser with nothing focused lands on the first row.
                    if (i == 0) ImGui::SetItemDefaultFocus();
                    const bool foc = ImGui::IsItemFocused(), hov = ImGui::IsItemHovered();
                    // The highlight follows D-pad / arrow-key focus; the mouse highlights by clicking.
                    if (foc && io.NavVisible && !sel && !pressed) selected_idx_ = i;
                    if (foc) prev_row_focus_ = i;
                    if (pressed) {
                        const bool dbl = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                        const bool by_mouse = dbl || ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                                              ImGui::IsMouseReleased(ImGuiMouseButton_Left);
                        const bool was_verified = IsVerified(i);
                        selected_idx_ = i;
                        if (e.is_dir) {
                            // Double-click, or A / Enter on the row, opens the folder; a single click highlights.
                            if (dbl || !by_mouse) navigate_idx = i;
                        } else if (!opts_.validate_disc) {
                            // Picture mode: double-click, or A / Enter, on a listed picture selects it at once.
                            if (Matches(e.name) && (dbl || !by_mouse)) {
                                out_selected = e.path;
                                confirmed = true;
                                open_ = false;
                            }
                        } else {
                            InspectSelectedFile(e.path);
                            // Double-click on a verified image, or A / Enter on an already verified one, selects it.
                            if (IsVerified(i) && (dbl || (!by_mouse && was_verified))) {
                                out_selected = e.path;
                                confirmed = true;
                                open_ = false;
                            }
                        }
                    }
                    const ImVec2 b(a.x + row_w, a.y + row_h);
                    row_states.push_back({a, b, i, hov, foc});

                    const bool iso = !e.is_dir && Matches(e.name);
                    const uk::Icon icon = e.is_dir ? uk::Icon::Folder : (iso ? opts_.icon : uk::Icon::File);
                    if (uk::F().has_icons) {
                        const float isz = Dp(20);
                        const ImU32 icol = e.is_dir ? t.accent_bright : t.text_secondary;
                        uk::draw::IconGlyph(ldl, ImVec2(a.x + Dp(16), Snap(a.y + (row_h - isz) * 0.5f)), isz, icon, icol);
                    }
                    // Validation mark after the name of the file that was checked.
                    float name_max = col_type_x - Dp(12) - col_name_x;
                    if (HasResultFor(i) && uk::F().has_icons) {
                        const float msz = Dp(16);
                        const float nw = std::min(TextW(fb, e.name.c_str()), name_max - msz - Dp(8));
                        const float mx = col_name_x + std::max(0.0f, nw) + Dp(8);
                        uk::draw::IconGlyph(ldl, ImVec2(mx, Snap(a.y + (row_h - msz) * 0.5f)), msz,
                                            validation_.valid ? uk::Icon::Success : uk::Icon::Error,
                                            validation_.valid ? t.good.fg : t.bad.fg);
                        name_max -= msz + Dp(8);
                    }
                    Label(ldl, fb, col_name_x, LineY(a.y, row_h, fb), t.text_primary, e.name.c_str(), name_max);
                    Label(ldl, fb, col_type_x, LineY(a.y, row_h, fb), t.text_secondary,
                          e.is_dir ? "Folder" : (iso ? opts_.type_label.c_str() : "File"), type_w - Dp(8));
                    const std::string size = e.is_dir ? std::string("--") : FormatBytes(e.size_bytes);
                    const float sw = TextW(fb, size.c_str());
                    Label(ldl, fb, col_size_r - sw, LineY(a.y, row_h, fb), t.text_tertiary, size.c_str(), sw + 1.0f);
                    ImGui::PopID();
                }
            }
            clipper.End();
            splitter.SetCurrentChannel(ldl, 0);
            for (const RowState& r : row_states) {
                DrawRowState(ldl, r.a, r.b, selected_idx_ == r.idx, r.hov, r.foc, panel);
            }
            splitter.Merge(ldl);
        }
        ImGui::EndChild();
        PopInvisibleSelectable();
        ImGui::PopStyleVar();  // ItemSpacing

        // Column header (positions computed inside the list, so they follow its scrollbar).
        if (col_size_r > 0.0f) {
            const float hy = LineY(body_top, head_row_h, fcs);
            Label(dl, fcs, col_name_x, hy, t.text_tertiary, "Name", col_type_x - col_name_x - Dp(8));
            Label(dl, fcs, col_type_x, hy, t.text_tertiary, "Type", type_w - Dp(8));
            const float sw = TextW(fcs, "Size");
            Label(dl, fcs, col_size_r - sw, hy, t.text_tertiary, "Size", sw + 1.0f);
        }

        // ---- Status strip: what the highlighted entry is, and its validation result -------------------------
        const bool sel_valid = selected_idx_ >= 0 && selected_idx_ < int(entries_.size());
        const Entry* sel_entry = sel_valid ? &entries_[size_t(selected_idx_)] : nullptr;
        {
            const float sx = p0.x + padx;
            const float sr = p1.x - padx;
            const float badge_h = Dp(20);
            const char* badge = nullptr;
            uk::Severity sev = uk::Severity::Neutral;
            std::string msg;
            char buf[256];
            std::string ext_badge;
            if (!sel_entry) {
                msg = opts_.hint;
            } else if (sel_entry->is_dir) {
                badge = "Folder";
                std::snprintf(buf, sizeof(buf), "Press %s to open it.", key_a);
                msg = sel_entry->name + ". " + buf;
            } else if (!opts_.validate_disc) {
                // Picture mode: the file's type and size; a listed picture is selectable at once.
                if (Matches(sel_entry->name)) {
                    ext_badge = UpperExtension(sel_entry->name);
                    badge = ext_badge.empty() ? opts_.type_label.c_str() : ext_badge.c_str();
                    sev = uk::Severity::Info;
                    std::snprintf(buf, sizeof(buf), "Press %s to use it.", key_a);
                    msg = sel_entry->name + ", " + FormatBytes(sel_entry->size_bytes) + ". " + buf;
                } else {
                    badge = "Not supported";
                    sev = uk::Severity::Warning;
                    msg = sel_entry->name + " cannot be used here.";
                }
            } else if (!HasResultFor(selected_idx_)) {
                badge = "Not checked";
                std::snprintf(buf, sizeof(buf), "Press %s to check this disc image.", key_a);
                msg = buf;
            } else if (validation_.valid) {
                badge = "Verified";
                sev = uk::Severity::Success;
                std::snprintf(buf, sizeof(buf), "%s, title ID 0x%08X, XDK %u, SHA-1 %.12s...",
                              validation_.title_name.c_str(), unsigned(validation_.title_id),
                              unsigned(validation_.xdk_build), validation_.sha1.c_str());
                msg = buf;
            } else {
                badge = validation_.code.empty() ? "Invalid" : validation_.code.c_str();
                sev = uk::Severity::Error;
                msg = validation_.error.empty() ? std::string("This file is not a usable Psi-Ops disc image.")
                                                : validation_.error;
            }
            float x = sx;
            if (badge) {
                ImGui::SetCursorScreenPos(ImVec2(x, Snap(status_top + (status_h - badge_h) * 0.5f)));
                uk::Badge(badge, sev);
                x = ImGui::GetItemRectMax().x + Dp(10);
            } else if (uk::F().has_icons) {
                const float isz = Dp(16);
                uk::draw::IconGlyph(dl, ImVec2(x, Snap(status_top + (status_h - isz) * 0.5f)), isz, uk::Icon::Info,
                                    t.text_tertiary);
                x += isz + Dp(8);
            }
            const ImU32 mcol = sev == uk::Severity::Error ? t.text_primary : t.text_secondary;
            Label(dl, fb, x, LineY(status_top, status_h, fb), mcol, msg.c_str(), sr - x);
            // Long validator messages are ellipsised; hovering the strip shows the whole text.
            if (TextW(fb, msg.c_str()) > sr - x &&
                ImGui::IsMouseHoveringRect(ImVec2(sx, status_top), ImVec2(sr, status_top + status_h)) &&
                ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
                ImGui::SetTooltip("%s", msg.c_str());
            }
        }

        // ---- Footer: hints (left) and actions (right) -----------------------------------------------------
        {
            const bool can_open_dir = sel_entry && sel_entry->is_dir;
            const bool can_confirm = sel_entry && CanConfirm(selected_idx_);
            const char* a_label = jump_focused                        ? "Go"
                                  : can_open_dir                      ? "Open"
                                  : can_confirm                       ? "Select"
                                  : (sel_entry && opts_.validate_disc) ? "Check"
                                                                       : "Select";
            const uk::Hint hints[] = {{"A", a_label}, {"B", "Cancel"}};
            const uk::PadStyle style = pad ? uk::PadStyle::Xbox : uk::PadStyle::Keyboard;
            const ImVec2 hs = uk::HintBarSize(hints, 2, style);
            ImGui::SetCursorScreenPos(ImVec2(p0.x + padx, Snap(foot_top + (foot_h - hs.y) * 0.5f)));
            uk::HintBar(hints, 2, style);

            const char* l_open = "Open folder";
            const char* l_select = opts_.select_label.c_str();
            const char* l_cancel = "Cancel";
            const float bw_open = ButtonWidth(l_open, true);
            const float bw_select = ButtonWidth(l_select, true);
            const float bw_cancel = std::max(ButtonWidth(l_cancel, false), Dp(96));
            const float gap = Dp(8);
            const float by = Snap(foot_top + (foot_h - ctl_h) * 0.5f);
            float bx = p1.x - padx - bw_select - gap - bw_cancel - gap - bw_open;
            // Down from the last row of a list lands on the action that fits the highlight.
            const int footer_target = !pending_footer_focus_ ? -1 : (can_confirm ? 2 : (can_open_dir ? 0 : 1));
            pending_footer_focus_ = false;
            ImGui::SetCursorScreenPos(ImVec2(bx, by));
            if (footer_target == 0) ImGui::SetKeyboardFocusHere();
            ImGui::BeginDisabled(!can_open_dir);
            if (uk::Button("Open folder##fb_open", uk::ButtonKind::Secondary, ImVec2(bw_open, ctl_h),
                           uk::Icon::FolderOpen) &&
                can_open_dir) {
                navigate_idx = selected_idx_;
            }
            if (ImGui::IsItemFocused()) prev_footer_focus_ = true;
            ImGui::EndDisabled();
            bx += bw_open + gap;
            ImGui::SetCursorScreenPos(ImVec2(bx, by));
            if (footer_target == 1) ImGui::SetKeyboardFocusHere();
            if (uk::Button("Cancel##fb_cancel", uk::ButtonKind::Secondary, ImVec2(bw_cancel, ctl_h))) open_ = false;
            if (ImGui::IsItemFocused()) prev_footer_focus_ = true;
            bx += bw_cancel + gap;
            ImGui::SetCursorScreenPos(ImVec2(bx, by));
            if (footer_target == 2) ImGui::SetKeyboardFocusHere();
            ImGui::BeginDisabled(!can_confirm);
            // Disabled, the primary action is drawn as a secondary button so it does not read as available.
            const std::string select_id = opts_.select_label + "##fb_select";
            if (uk::Button(select_id.c_str(), can_confirm ? uk::ButtonKind::Primary : uk::ButtonKind::Secondary,
                           ImVec2(bw_select, ctl_h),
                           uk::Icon::Check) &&
                can_confirm && !confirmed) {
                out_selected = sel_entry->path;
                confirmed = true;
                open_ = false;
            }
            if (ImGui::IsItemFocused()) prev_footer_focus_ = true;
            ImGui::EndDisabled();
        }

        // Gamepad B and Esc cancel only while the browser has focus.
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if (focused && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
            open_ = false;
        }

        // Folder changes are applied after drawing, so no list is mutated while it is being iterated.
        if (open_ && !confirmed) {
            if (navigate_idx >= 0 && navigate_idx < int(entries_.size()) && entries_[size_t(navigate_idx)].is_dir) {
                const fs::path target = entries_[size_t(navigate_idx)].path;
                NavigateTo(target);
                focus_list_pending_ = true;
            } else if (go_up && can_up) {
                const fs::path parent = current_dir_.parent_path();
                NavigateTo(parent);
                focus_list_pending_ = true;
            } else if (jump_idx >= 0 && jump_idx < int(jumps_.size())) {
                const fs::path target = jumps_[size_t(jump_idx)].dir;
                NavigateTo(target);
            }
        }
    }
    ImGui::End();
    if (!open_) focus_list_pending_ = false;
    return confirmed;
}

}  // namespace file_browser_ui
