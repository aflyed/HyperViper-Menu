// SPDX-License-Identifier: GPL-3.0-or-later
// The Sound and Microphone tabs. The sounds play only on this headset; nothing is sent to other players.
#pragma once
#include "mods.hpp"

Category soundCategory();
Category micCategory();
// Every frame, so a muted microphone stays muted wherever you go.
void micFrame(Frame& f);
