// SPDX-License-Identifier: GPL-3.0-or-later
// The ImGui Menu setting: the same menu as a flat window you point at. This only draws it, with Dear ImGui, and says
// what was clicked. It ends up as a list of triangles that Unity draws in the game.
#pragma once
#include <string>
#include <vector>

#include "game.hpp"

namespace imgui_menu {

inline constexpr int kWidth = 1200, kHeight = 860;

struct Pointer { bool on = false; float x = 0, y = 0; bool down = false; float scroll = 0; };
struct Row {
    enum Kind { Toggle, Action, Choice } kind = Toggle;
    std::string name, note;  // the note is shown when it can't be used
    std::string value;       // of a Choice
    bool on = false, usable = true;
    void const* id = nullptr;
};
struct View {
    std::vector<std::string> tabs;
    int tab = 0;
    std::vector<Row> rows;
    std::string status, empty;
    bool locked = false, canLeave = true;
    bool searching = false;
    bool asking = false;     // a row that can't be used can still be clicked, to read about it
    std::string hint;
    std::string title, what, how;  // a mod's own page, if there is a title. Its button is the only row.
    std::string query;
    std::string illegalLabel;  // the button above Disconnect
    bool illegalOn = false, illegalWarning = false;
    Color top, bottom, off, on, text;  // the theme
    int design = 0;  // 0 Gradient, 1 Flat, 2 Glass, 3 Neon, 4 Mono
};
struct Clicked { int tab = -1, row = -1; char key = 0; bool leave = false, back = false, illegal = false; };  // keys are those of menu::kKeys

struct Picture { unsigned char* pixels; int width, height; };
Picture start();  // the letters, once
Picture const& letters();  // the same picture, made on first use (also used by Info ESP)
Clicked draw(Pointer const& p, View const& view, float dt);
// The last thing drawn, one metre wide and centred.
void mesh(game::PanelMesh& out);
// Info ESP: text labels placed in the world, facing `eye`, drawn with the menu's font atlas.
// Vertices are in world space, so the Panel has to sit at the origin with scale 1.
struct Label { Vec3 at; std::string text; Color color; };
void labelMesh(game::PanelMesh& out, std::vector<Label> const& labels, Vec3 eye);

}  // namespace imgui_menu
