// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: components (contract stub; the widgets workstream replaces this file).

#include "kit_widgets.h"

namespace ui_kit {

int NavRail(const char*, const NavItem*, int, int, float) { return -1; }
int TabStrip(const char*, const NavItem*, int, int) { return -1; }

void PageHeader(const char*, const char*, Icon) {}
void SectionHeader(const char*, const char*) {}
void Spacer(int) {}

bool BeginCard(const char*, const char*, Icon, float) { return false; }
void EndCard() {}
bool BeginAdvanced(const char*, const char*) { return false; }
void EndAdvanced() {}

void BeginSettingRow(const SettingMeta&) {}
void EndSettingRow() {}
bool ToggleRow(const SettingMeta&, bool*) { return false; }
bool ComboRow(const SettingMeta&, int*, const char* const*, int) { return false; }
bool SegmentedRow(const SettingMeta&, int*, const char* const*, int) { return false; }
bool SliderIntRow(const SettingMeta&, int*, int, int, const char*) { return false; }
bool SliderFloatRow(const SettingMeta&, float*, float, float, const char*) { return false; }

bool Toggle(const char*, bool*) { return false; }
bool Segmented(const char*, int*, const char* const*, int) { return false; }
bool SliderInt(const char*, int*, int, int, const char*) { return false; }
bool SliderFloat(const char*, float*, float, float, const char*) { return false; }
bool Combo(const char*, int*, const char* const*, int) { return false; }
bool BeginCombo(const char*, const char*) { return false; }
void EndCombo() {}

bool Button(const char*, ButtonKind, ImVec2, Icon) { return false; }
bool IconButton(const char*, Icon, const char*) { return false; }
bool ChoiceCard(const char*, const char*, const char*, Icon, bool, ImVec2) { return false; }
bool SearchBox(const char*, char*, size_t, const char*) { return false; }

void Badge(const char*, Severity) {}
void Chip(const char*, Icon) {}
void StatusText(Severity, const char*) {}
void Progress(float, const char*, float) {}
int InfoBar(const char*, Severity, const char*, const char*, const InfoBarAction*, int, bool*) { return -1; }

void HintBar(const Hint*, int, PadStyle) {}
void KeyCap(const char*) {}

void TextBody(const char*) {}
void TextSecondary(const char*) {}
void TextCaption(const char*) {}
void TextTitle(const char*) {}
void IconText(Icon, const char*) {}
void TextWrappedSecondary(const char*) {}

void PushTableStyle() {}
void PopTableStyle() {}

}  // namespace ui_kit
