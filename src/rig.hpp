// SPDX-License-Identifier: GPL-3.0-or-later
// The Rig tab: changes how your own monkey is posed. The game poses it from your headset every frame, and
// these mods adjust the result straight after.
#pragma once
#include "mods.hpp"

Category rigCategory();
void rigInput(Frame const& f);  // once per frame, before the poses below
void restoreRig();              // just before the game poses your monkey
void poseRig();                 // straight after
bool bendRig();                 // before the game bends your torso and arms; true if body tracking was read
