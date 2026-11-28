// SPDX-License-Identifier: GPL-2.0-or-later
// Internal helpers shared by the ui_panels_*.cpp settings panels (section heading and
// badge colours). Not part of the public ui_common API.

#pragma once

#include <imgui.h>

namespace ui_common::detail {

inline constexpr ImVec4 kBadgeGreen(0.11f, 0.45f, 0.28f, 1.0f);
inline constexpr ImVec4 kBadgeCyan(0.10f, 0.42f, 0.52f, 1.0f);
inline constexpr ImVec4 kBadgeAmber(0.55f, 0.36f, 0.08f, 1.0f);
inline constexpr ImVec4 kBadgeGray(0.24f, 0.28f, 0.34f, 1.0f);

inline void SectionHeading(const char* title) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.32f, 0.86f, 0.96f, 1.0f));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::Separator();
    ImGui::Spacing();
}

}  // namespace ui_common::detail
