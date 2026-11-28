// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: setting search (contract stub; the widgets + search workstream replaces this file).

#include "kit_search.h"

namespace ui_kit {

void SettingIndex::Clear() { entries_.clear(); }

void SettingIndex::AddPage(int page_index, const char* page_title, const SettingMeta* settings, int count) {
    for (int i = 0; settings && i < count; ++i) {
        entries_.push_back(SearchEntry{&settings[i], page_index, page_title});
    }
}

void SettingIndex::Query(const char*, std::vector<const SearchEntry*>& out, int) const { out.clear(); }

void RequestSettingFocus(const char*) {}
bool IsSettingFocusPending(const char*) { return false; }
bool ConsumeSettingFocus(const char*) { return false; }
void SearchNewFrame() {}

}  // namespace ui_kit
