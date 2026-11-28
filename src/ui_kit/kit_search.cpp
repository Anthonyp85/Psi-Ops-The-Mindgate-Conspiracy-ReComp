// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: setting search. A linear scan over the registered SettingMeta tables (a few hundred entries
// at most), ASCII case folding, and a one-slot focus hand-off between the shell and the row that owns a
// setting.

#include "kit_search.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace ui_kit {

namespace {

constexpr int kFocusLifetimeFrames = 8;

inline char Fold(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }
inline bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

struct Term {
    const char* begin;
    size_t len;
};

// Case-insensitive (ASCII) prefix test of `term` against `text`.
bool StartsWithFold(const char* text, const Term& term) {
    if (!text) return false;
    for (size_t i = 0; i < term.len; ++i) {
        if (text[i] == '\0' || Fold(text[i]) != Fold(term.begin[i])) return false;
    }
    return true;
}

// Case-insensitive (ASCII) substring test of `term` in `text`.
bool ContainsFold(const char* text, const Term& term) {
    if (!text) return false;
    if (term.len == 0) return true;
    for (const char* p = text; *p; ++p) {
        if (StartsWithFold(p, term)) return true;
    }
    return false;
}

// 0 = label prefix, 1 = label substring, 2 = description or keywords, -1 = no match.
int RankTerm(const SettingMeta& m, const Term& term) {
    if (StartsWithFold(m.label, term)) return 0;
    if (ContainsFold(m.label, term)) return 1;
    if (ContainsFold(m.description, term) || ContainsFold(m.keywords, term)) return 2;
    return -1;
}

struct PendingFocus {
    std::string id;
    int frames_left = 0;
    bool active = false;
};
PendingFocus g_focus;

}  // namespace

void SettingIndex::Clear() { entries_.clear(); }

void SettingIndex::AddPage(int page_index, const char* page_title, const SettingMeta* settings, int count) {
    for (int i = 0; settings && i < count; ++i) {
        entries_.push_back(SearchEntry{&settings[i], page_index, page_title ? page_title : ""});
    }
}

void SettingIndex::Query(const char* query, std::vector<const SearchEntry*>& out, int max_results) const {
    out.clear();
    const size_t limit = max_results > 0 ? size_t(max_results) : entries_.size();

    // Split the query into whitespace-separated terms (views into the query string).
    std::vector<Term> terms;
    for (const char* p = query ? query : ""; *p;) {
        while (*p && IsSpace(*p)) ++p;
        const char* b = p;
        while (*p && !IsSpace(*p)) ++p;
        if (p > b) terms.push_back(Term{b, size_t(p - b)});
    }

    if (terms.empty()) {
        for (const SearchEntry& e : entries_) {
            if (out.size() >= limit) break;
            if (e.meta) out.push_back(&e);
        }
        return;
    }

    // Every term must match somewhere. An entry ranks by its weakest term, so a multi-term query ranks an
    // entry as a label prefix match only when every term is a label prefix.
    struct Hit {
        const SearchEntry* entry;
        int rank;
    };
    std::vector<Hit> hits;
    for (const SearchEntry& e : entries_) {
        if (!e.meta) continue;
        int worst = 0;
        bool all = true;
        for (const Term& t : terms) {
            const int r = RankTerm(*e.meta, t);
            if (r < 0) {
                all = false;
                break;
            }
            worst = std::max(worst, r);
        }
        if (all) hits.push_back(Hit{&e, worst});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.rank < b.rank; });
    for (const Hit& h : hits) {
        if (out.size() >= limit) break;
        out.push_back(h.entry);
    }
}

void RequestSettingFocus(const char* setting_id) {
    if (!setting_id || !*setting_id) {
        g_focus = PendingFocus{};
        return;
    }
    g_focus.id = setting_id;
    g_focus.frames_left = kFocusLifetimeFrames;
    g_focus.active = true;
}

// A null or empty id asks whether ANY request is pending: BeginAdvanced cannot know which rows it holds
// before drawing them, so it opens on any pending request and lets the matching row consume it.
bool IsSettingFocusPending(const char* setting_id) {
    if (!g_focus.active) return false;
    if (!setting_id || !*setting_id) return true;
    return g_focus.id == setting_id;
}

bool ConsumeSettingFocus(const char* setting_id) {
    if (!g_focus.active || !setting_id || !*setting_id || g_focus.id != setting_id) return false;
    g_focus = PendingFocus{};
    return true;
}

// The request stays pending on the frame it was made and the following frames until the eighth call.
void SearchNewFrame() {
    if (!g_focus.active) return;
    if (--g_focus.frames_left <= 0) g_focus = PendingFocus{};
}

}  // namespace ui_kit
