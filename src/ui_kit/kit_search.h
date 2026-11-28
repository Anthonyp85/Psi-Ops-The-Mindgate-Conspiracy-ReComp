// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: setting search. Pages register their SettingMeta tables; the shell queries the index for
// the keyboard search box and the gamepad quick-find list, then asks a row to take focus. Core tier.

#pragma once

#include <vector>

#include "kit_widgets.h"

namespace ui_kit {

struct SearchEntry {
    const SettingMeta* meta = nullptr;
    int page_index = 0;
    const char* page_title = "";
};

class SettingIndex {
public:
    void Clear();
    // Registers one page's table. The table and strings must outlive the index.
    void AddPage(int page_index, const char* page_title, const SettingMeta* settings, int count);

    int Count() const { return int(entries_.size()); }
    const SearchEntry& At(int i) const { return entries_[size_t(i)]; }

    // Case-insensitive match of every whitespace-separated term in `query` against label, description and
    // keywords. Results are ordered: label prefix matches, then label substring, then the rest; ties keep
    // registration order. An empty query returns every entry in registration order. max_results <= 0 means
    // unlimited.
    void Query(const char* query, std::vector<const SearchEntry*>& out, int max_results = 32) const;

private:
    std::vector<SearchEntry> entries_;
};

// Focus hand-off between the shell and the row that owns a setting.
// The shell calls RequestSettingFocus after switching to the entry's page. The request stays pending until
// a row consumes it, or for a few frames, whichever comes first.
void RequestSettingFocus(const char* setting_id);
// True while a request for exactly `setting_id` is pending (false for a null or empty id).
bool IsSettingFocusPending(const char* setting_id);
// True while any request is pending. BeginAdvanced uses it to open (and keep open) a closed section, since
// it cannot know which rows the section holds before drawing them.
bool AnySettingFocusPending();
// Called by BeginSettingRow. Returns true exactly once for the requested id and clears the request.
bool ConsumeSettingFocus(const char* setting_id);
// Call once per frame from the shell to expire stale requests.
void SearchNewFrame();
// Drops a pending focus request. Call when the UI that would have consumed it goes away (launcher teardown),
// so the request cannot leak into the next Dear ImGui context that uses the kit.
void ClearSettingFocus();

}  // namespace ui_kit
