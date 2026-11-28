// SPDX-License-Identifier: GPL-2.0-or-later
// In-App Gamepad/Touch/Mouse XISO File Browser with Steam Deck microSD Quick-Jump
// and live app::ValidateDiscImage() status badges. Drawn with the launcher kit (src/ui_kit/) as a modal panel
// over its own scrim.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "app/app.h"
#include "ui_kit/kit_icons.h"

namespace file_browser_ui {

class FileBrowserUi {
public:
    void Open(const std::filesystem::path& start_dir = {});
    void Close();
    bool IsOpen() const { return open_; }

    // Draws the modal file browser inside an active ImGui frame (a full-display window: scrim plus centred
    // panel, so the caller needs no scrim or background of its own).
    // Returns true when the user confirmed a valid disc image (path written to out_selected).
    bool Draw(std::filesystem::path& out_selected);

private:
    struct Entry {
        std::filesystem::path path;
        std::string name;
        bool is_dir = false;
        uint64_t size_bytes = 0;
    };
    struct QuickJump {
        std::string label;
        std::filesystem::path dir;
        ui_kit::Icon icon = ui_kit::Icon::Folder;
        const char* group = "";  // caption drawn above the first entry of each run of equal groups
    };

    void NavigateTo(const std::filesystem::path& dir);
    void RefreshEntries();
    void RefreshQuickJumps();
    void InspectSelectedFile(const std::filesystem::path& p);
    // True when entry `idx` is a file whose cached validation result is the current one and passed.
    bool IsVerified(int idx) const;
    bool HasResultFor(int idx) const;

    bool open_ = false;
    bool iso_filter_only_ = true;
    std::filesystem::path current_dir_;
    std::vector<Entry> entries_;
    int selected_idx_ = -1;
    std::filesystem::path inspected_path_;
    app::DiscValidation validation_{};
    bool has_validation_ = false;
    std::string status_error_;
    // Set when the folder changes from the list / Up / Open Folder so gamepad & keyboard focus lands on the
    // new listing instead of a widget that no longer exists.
    bool focus_list_pending_ = false;
    // Set by Open(): on the first frame, a gamepad / keyboard user (navigation visible) gets focus on the first row.
    bool focus_on_open_ = false;
    // Directional hand-offs Dear ImGui's spatial navigation does not make reliably between the two lists and
    // the footer: Right from a quick jump to the entries, Down from the last row of either list to the footer.
    int prev_row_focus_ = -1;   // entry row that had navigation focus last frame, or -1
    int prev_jump_focus_ = -1;  // quick jump that had navigation focus last frame, or -1
    bool prev_footer_focus_ = false;  // a footer button had navigation focus last frame (Up returns to the rows)
    int pending_row_focus_ = -1;
    int pending_row_delay_ = 0;  // frames to wait before applying pending_row_focus_ (lets a native move settle)
    bool pending_footer_focus_ = false;
    // Quick-jump locations, rebuilt when the browser opens and when the folder changes (not every frame), so
    // newly mounted media appears after reopening or moving to another folder.
    std::vector<QuickJump> jumps_;
    int active_jump_ = -1;  // jump whose folder contains current_dir_ most closely, or -1
};

}  // namespace file_browser_ui
