// SPDX-License-Identifier: GPL-3.0-or-later
// What each mod does and how to use it, for the page you get by holding A and picking a mod.
#pragma once
#include <string>
#include <vector>

struct Mod;

struct About { std::string what, how; };
About aboutMod(Mod const& mod);
size_t aboutCount();  // how many are written, so a test can find ones left over from removed mods

// Splits text into lines no wider than `width`, measured in letter heights of the game's font.
std::vector<std::string> wrapped(std::string const& text, float width, bool capitals);
