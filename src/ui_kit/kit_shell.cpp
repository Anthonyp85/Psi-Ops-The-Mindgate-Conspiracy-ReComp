// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: shell (contract stub; the shell workstream replaces this file).

#include "kit_shell.h"

namespace ui_kit {

ShellLayout ComputeShellLayout(ImVec2, const Theme&, const ShellConfig&) { return ShellLayout{}; }
int ChromeRects(const ShellLayout&, const Theme&, const ShellConfig&, ChromeRect*, int) { return 0; }

ShellResult DrawShell(const ShellConfig&, const PageDesc*, int, ShellState&, const ShellCallbacks&,
                      const ShellInput&) {
    return ShellResult{};
}

}  // namespace ui_kit
