// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: Windows host loop, Win32 window + dedicated D3D12 device
// (contract stub; the Windows host workstream replaces this file).

#ifdef _WIN32

#include "kit_host.h"

namespace ui_kit::host {

RunResult Run(const Config&, const Callbacks&, void*, bool* closed_by_os) {
    if (closed_by_os) *closed_by_os = false;
    return RunResult::InitFailed;
}

}  // namespace ui_kit::host

#endif  // _WIN32
