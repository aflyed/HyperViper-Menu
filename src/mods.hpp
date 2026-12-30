// SPDX-License-Identifier: GPL-3.0-or-later
// The list of mods, grouped into categories. Every mod affects only your own player or
// things only you can see, except Tag Gun, Tag Blast, Auto Tag and Tag Self, which change who is tagged.
#pragma once
#include <string>
#include <vector>

#include "game.hpp"

struct Frame {
    game::Input in, was;       // buttons now and last frame
    Pose head, left, right;
    Vec3 vel, pos;             // mods change these, and the result is applied once
    float dt;
    double time;
    bool pressed(bool game::Input::*button) const { return in.*button && !(was.*button); }
};

struct Mod {
    enum Kind { Toggle, Action, Choice };
    std::string name;
    Kind kind = Toggle;
    game::Need need = game::Need::None;
    void (*tick)(Frame&) = nullptr;   // every frame while on; once for an Action
    void (*on)() = nullptr;
    void (*off)() = nullptr;
    int group = 0;                    // turning one on turns off others in the same group
    int* value = nullptr;             // Choice: index into `options`
    std::vector<char const*> options;
    bool enabled = false;             // you switched it on; remembered and saved
    bool running = false;             // it is on and active in the game
    // A Choice whose list can arrive later (the soundboard). `choiceName` says what to save,
    // and `restoreChoice` takes a saved value that is not in the list yet.
    std::string (*choiceName)() = nullptr;
    void (*restoreChoice)(std::string const&) = nullptr;

    std::string label() const;
};

struct Category {
    std::string name;
    std::vector<Mod> mods;
    bool alwaysAllowed = false;
    bool publicTag = false;  // Tag Gun, Tag Blast, Auto Tag and Tag Self also work in public lobbies (the game still checks It)
};

std::vector<Category>& categories();
void press(Mod& m, Frame& f);
void turnAllOff();
void pauseMods();            // undoes every mod's effect but remembers which were on
void resumeMods();
// Reads what was saved last time and saves to the same file from then on.
// `oldPath` is used if there is nothing at `path` yet (the menu's name before it was renamed).
void loadMods(std::string const& path, std::string const& oldPath = "");
void tickMods(Frame& f);
void tickPublicMods(Frame& f);  // public-lobby Tag mods, for when normal mods are locked

// Predictions: moves your hands ahead of where they are going, by speed. It must happen before
// the game moves you, and is undone straight after so it can't add up.
// Speed and grip. The game sets its own values every frame before it moves you, so these go in just
// before that and come out just after.
void changeMovement(bool rightGrab);
void restoreMovement();
extern bool menuOpen;

bool predictionsOn();
void predictHands(double now, game::Input const& in);
void restoreHands();

// Seconds to wait before the next frame, to hold the frame rate picked in the Hz setting.
double frameWait(double now);

struct MenuSettings {
    int language = 0;  // 0 = English, 1 = Deutsch, 2 = Español
    int theme = 0, design = 0, size = 1, sound = 0, volume = 2, haptics = 1;  // design: Gradient, Flat, Glass, Neon, Mono
    bool imgui = false;  // a window you point at instead of the menu in your hand
    bool rainbow = false, showFps = true, showList = true;
    bool rightHand = false, flip = false, outline = false, checkboxes = false, hidePointer = false, hidePages = false,
         hideTitle = false, hideLeave = false, hideSearch = false, hideReturn = false;
    bool alphabetical = false, slowFade = false, flipFade = false, swapColors = false, slowFps = false;
    bool gripless = false, triggerless = false, gunLeft = false, smoothDot = false;  // for every gun
    bool rainbowText = false, lower = false, upper = false, underline = false, strike = false, smallCaps = false;
    bool streamerMode = false;     // no menu overlays in the stream; tells the launcher when the menu is open
    bool streamChat = false;       // Stream Chat overlay while right stick click (R3) is held
    bool playerPlatforms = false;  // Steam/Meta labels above other players (small icon above Illegal)
    bool hidePlatformsIcon = false;  // hides the small S/M button above Illegal Mode
};
extern MenuSettings menuSettings;

// The hand that aims guns and what it is pressing, with the gun settings applied.
struct GunHand { Pose hand; bool grip, trigger, other; };  // `other` = the other hand's trigger
GunHand gunHand(Frame const& f);
// Where your hand faces: along the fingers, like the ball you press the menu with. The hand's own
// forward() is the top of the controller, so anything you aim uses this instead.
inline Vec3 pointing(Pose const& hand) { return rotate(hand.rot, {0, -1, 0}); }
