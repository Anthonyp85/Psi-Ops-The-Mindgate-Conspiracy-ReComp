// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: Linux host loop, SDL3 window + SDL_Renderer
// (contract stub; the Linux host workstream replaces this file).

#ifndef _WIN32

#include "kit_host.h"

namespace ui_kit::host {

RunResult Run(const Config&, const Callbacks&, void*, bool* closed_by_os) {
    if (closed_by_os) *closed_by_os = false;
    return RunResult::InitFailed;
}

}  // namespace ui_kit::host

#endif  // !_WIN32
