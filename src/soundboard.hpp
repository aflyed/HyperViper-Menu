// SPDX-License-Identifier: GPL-3.0-or-later
// Soundboard: MP3 files are imported and decoded in the launcher. The launcher serves the
// decoded sounds on 127.0.0.1:47805; these mods pick and play them inside the game.
#pragma once
#include <string>
#include <vector>

#include "mods.hpp"

namespace soundboard {

struct Item {
    std::string id, name;
    int rate = 44100;
};

Category soundboardCategory();
// Called every frame from tickMods: refreshes the sound list and plays finished downloads.
void tick(Frame& f);
void stopAll();  // stops playback and forgets the queue
void resetForTest();
// Host-testable helpers (the network part runs only on Android).
std::vector<Item> parseList(std::string const& text);
std::vector<float> decodePcm(std::string const& bytes);
void setItemsForTest(std::vector<Item> items);
void injectReadyForTest(std::string const& key, std::vector<float> samples, int rate);  // simulates a finished download

}  // namespace soundboard
