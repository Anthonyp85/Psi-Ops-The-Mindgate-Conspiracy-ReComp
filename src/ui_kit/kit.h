// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: umbrella header for the core tier. Game pages include this; host loops additionally
// include kit_host.h. See docs/LAUNCHER_KIT_SPEC.md for the design contract.
//
// Tiers:
//   core  kit_tokens, kit_motion, kit_draw, kit_icons, kit_fonts, kit_widgets, kit_search, kit_backdrop,
//         kit_shell, kit_pad, kit_capture - Dear ImGui public API + C++ standard library only.
//   host  kit_host + one kit_host_<platform>.cpp - adds platform, renderer and ImGui backend headers.
// Nothing in the kit includes game or SDK headers; the game reaches the kit through callbacks.

#pragma once

#define UI_KIT_VERSION_MAJOR 0
#define UI_KIT_VERSION_MINOR 1
#define UI_KIT_VERSION_STRING "0.1"

#include "kit_backdrop.h"
#include "kit_capture.h"
#include "kit_draw.h"
#include "kit_fonts.h"
#include "kit_icons.h"
#include "kit_motion.h"
#include "kit_pad.h"
#include "kit_search.h"
#include "kit_shell.h"
#include "kit_tokens.h"
#include "kit_widgets.h"
