// SPDX-License-Identifier: GPL-3.0-or-later
// Menu layout, touch detection and page navigation. No game calls, so it can be tested on a PC.
// Measurements are from ii's Stupid Menu (Frontend/Menu.cs), converted to metres.
#pragma once
#include <algorithm>
#include <array>

#include "math.hpp"

namespace menu {

// Menu space: +x points out of the panel, +y is left, +z is up.
struct Box { Vec3 pos, size; };
struct Label { Vec3 pos; Vec2 size; };

inline constexpr int kRows = 8;
enum Button { kFirstRow = 0, kPrevious = kRows, kNext, kLeave, kBack, kSearch, kIllegal, kPlatforms, kButtonCount };

inline constexpr Box kPanel{{0.05f, 0, 0}, {0.01f, 0.30f, 0.3825f}};
inline constexpr Label kTitle{{0.06f, 0, 0.1675f}, {0.27f, 0.034f}};
inline constexpr Label kStatus{{0.06f, 0, 0.137f}, {0.27f, 0.018f}};
inline constexpr Label kFooter{{0.06f, 0, -0.1838f}, {0.28f, 0.011f}};

inline constexpr Box box(int b) {
    if (b == kPrevious) return {{0.056f, 0.195f, 0}, {0.009f, 0.06f, 0.344f}};
    if (b == kNext) return {{0.056f, -0.195f, 0}, {0.009f, 0.06f, 0.344f}};
    if (b == kPlatforms) return {{0.056f, 0, 0.297f}, {0.009f, 0.052f, 0.026f}};  // small icon above Illegal
    if (b == kIllegal) return {{0.056f, 0, 0.2581f}, {0.009f, 0.27f, 0.0306f}};  // above Disconnect
    if (b == kLeave) return {{0.056f, 0, 0.2218f}, {0.009f, 0.27f, 0.0306f}};
    if (b == kSearch) return {{0.056f, -0.195f, -0.2218f}, {0.009f, 0.0306f, 0.0306f}};
    if (b == kBack) return {{0.056f, 0, -0.2218f}, {0.009f, 0.27f, 0.0306f}};
    return {{0.056f, 0, 0.1071f - 0.03825f * static_cast<float>(b)}, {0.009f, 0.27f, 0.0306f}};
}
inline constexpr Label label(int b) {
    Box at = box(b);
    bool arrow = b == kPrevious || b == kNext;
    if (b == kPlatforms) return {{0.064f, at.pos.y, at.pos.z}, {0.038f, 0.014f}};
    return {{0.064f, at.pos.y, at.pos.z}, arrow ? Vec2{0.05f, 0.05f} : Vec2{b < kRows ? 0.215f : 0.235f, 0.021f}};
}

inline constexpr float kPanelRadius = 0.026f;
inline constexpr Box kOutline{{0.0485f, 0, 0}, {0.01f, 0.312f, 0.3945f}};  // just behind the panel's front
inline constexpr Box kLine{{0.0555f, 0, 0.1262f}, {0.002f, 0.2f, 0.0016f}};  // under the title
// A mod's own page: text over all rows but the last, which has the mod's button
inline constexpr Box kAbout{{0.056f, 0, -0.00765f}, {0.009f, 0.27f, 0.2601f}};
inline constexpr float kAboutLine = 0.0172f, kAboutWidth = 0.25f;
inline constexpr int kAboutLines = 14;
inline constexpr float kDotSize = 0.011f;  // at the end of a row, lit when the mod is on
inline constexpr Vec3 lamp(int row) { return {0.0606f, -0.1195f, box(row).pos.z}; }

// Quaternion.Euler(180, 90, 90), which turns text to face out of the panel.
inline constexpr float kHalf = 0.70710678f;
inline const Quat kTextRot = Quat{0, kHalf, 0, kHalf} * Quat{1, 0, 0, 0} * Quat{0, 0, kHalf, kHalf};
inline constexpr Vec3 kFingertip{0, -0.1f, 0};  // from the hand
inline constexpr float kTouchDepth = 0.015f;
inline constexpr double kCooldown = 0.2;
inline constexpr std::array<float, 3> kScales{0.8f, 1.0f, 1.3f};

// ---- Search: the menu floats in front of you, above a keyboard ----
struct Key { char id; float y, z, width; };  // a letter, a digit, a space or one of these:
inline constexpr char kErase = '\b', kEnter = '\n', kClear = '\x7f', kClose = '\x1b';
inline constexpr float kKeyHeight = 0.033f, kKeyStep = 0.037f;
inline constexpr Box kKeyPanel{{0.05f, 0, 0}, {0.01f, 0.4f, 0.208f}};
inline constexpr std::array<Key, 41> kKeys = [] {
    std::array<Key, 41> keys{};
    size_t n = 0;
    float z = 2 * kKeyStep;
    for (char const* row : {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"}) {
        int count = 0;
        while (row[count]) count++;
        for (int i = 0; i < count; i++)
            keys[n++] = {row[i], (static_cast<float>(count - 1) / 2 - static_cast<float>(i)) * kKeyStep, z, kKeyHeight};
        z -= kKeyStep;
    }
    keys[n++] = {kClear, 0.1575f, -kKeyStep, 0.052f};
    keys[n++] = {kErase, -0.1575f, -kKeyStep, 0.052f};
    keys[n++] = {kClose, 0.1435f, -2 * kKeyStep, 0.08f};
    keys[n++] = {' ', 0, -2 * kKeyStep, 0.195f};
    keys[n++] = {kEnter, -0.1435f, -2 * kKeyStep, 0.08f};
    return keys;
}();
inline constexpr Box box(Key k) { return {{0.056f, k.y, k.z}, {0.009f, k.width, kKeyHeight}}; }
inline constexpr Label label(Key k) { return {{0.064f, k.y, k.z}, {k.width * 0.72f, 0.021f}}; }
inline constexpr size_t kMaxQuery = 24;
inline constexpr double kKeyCooldown = 0.1;  // shorter than for buttons, for typing

// Where the two float, worked out from where your head was: the menu upright, the keyboard below it and tilted up.
struct Spot { Vec3 head; float yaw = 0; };
inline constexpr float kFollow = 0.8f;  // they come along when you get this far away
inline Pose floating(Spot s, float ahead, float down, float tilt) {
    constexpr Quat kFacing{-0.5f, 0.5f, 0.5f, 0.5f};  // turns menu space so that it faces you
    Quat turn = yaw(s.yaw);
    return {s.head + rotate(turn, {0, -down, ahead}), turn * euler(tilt, 0, 0) * kFacing};
}
inline Pose floatingMenu(Spot s) { return floating(s, 0.55f, 0.04f, 0); }
inline Pose floatingKeys(Spot s, float scale) { return floating(s, 0.46f, 0.04f + 0.375f * scale, 40); }

// Which button the fingertip is touching, or -1.
inline bool inside(Box b, Vec3 p) {
    Vec3 d = p - b.pos;
    return std::fabs(d.x) <= kTouchDepth && std::fabs(d.y) <= b.size.y / 2 && std::fabs(d.z) <= b.size.z / 2;
}
inline int touchedButton(Pose menu, float scale, Vec3 fingertip) {
    Vec3 p = rotate(inverse(menu.rot), fingertip - menu.pos) * (1 / scale);
    for (int i = 0; i < kButtonCount; i++)
        if (inside(box(i), p)) return i;
    return -1;
}
inline int touchedKey(Pose keys, float scale, Vec3 fingertip) {
    Vec3 p = rotate(inverse(keys.rot), fingertip - keys.pos) * (1 / scale);
    for (size_t i = 0; i < kKeys.size(); i++)
        if (inside(box(kKeys[i]), p)) return static_cast<int>(i);
    return -1;
}

// One press per touch: the finger must leave the buttons before the next one counts.
class Finger {
public:
    bool press(int button, double now, double cooldown = kCooldown) {
        bool fresh = button >= 0 && !touching_ && now - last_ >= cooldown;
        touching_ = button >= 0;
        if (fresh) last_ = now;
        return fresh;
    }

private:
    bool touching_ = false;
    double last_ = -1;
};

struct Theme { Color panelA, panelB, off, on, text; };
inline constexpr Color rgb(int r, int g, int b) {
    return {static_cast<float>(r) / 255, static_cast<float>(g) / 255, static_cast<float>(b) / 255, 1};
}
inline constexpr std::array<Theme, 32> kThemes{{
    {rgb(124, 58, 242), rgb(16, 9, 38), rgb(64, 52, 106), rgb(190, 112, 255), rgb(250, 245, 255)},  // main: violet to deep indigo
    {rgb(255, 128, 0), rgb(255, 102, 0), rgb(170, 85, 0), rgb(85, 42, 0), rgb(255, 190, 125)},  // ii's
    {rgb(24, 24, 30), rgb(34, 34, 44), rgb(50, 50, 64), rgb(110, 90, 220), rgb(235, 235, 245)},
    {rgb(0, 110, 190), rgb(0, 80, 160), rgb(0, 65, 120), rgb(0, 190, 210), rgb(215, 240, 255)},
    {rgb(40, 110, 55), rgb(28, 85, 45), rgb(20, 60, 32), rgb(130, 190, 60), rgb(225, 250, 215)},
    {rgb(255, 130, 195), rgb(245, 100, 175), rgb(205, 70, 140), rgb(120, 30, 90), rgb(255, 235, 245)},
    {rgb(140, 10, 15), rgb(100, 5, 10), rgb(65, 5, 8), rgb(225, 45, 40), rgb(255, 215, 210)},
    {rgb(105, 45, 165), rgb(80, 30, 135), rgb(55, 20, 95), rgb(185, 100, 245), rgb(240, 225, 255)},
    {rgb(5, 12, 5), rgb(8, 22, 8), rgb(10, 35, 12), rgb(0, 130, 35), rgb(70, 255, 100)},
    {rgb(255, 94, 58), rgb(190, 40, 90), rgb(115, 40, 75), rgb(255, 170, 70), rgb(255, 240, 225)},  // Sunset
    {rgb(150, 220, 255), rgb(70, 140, 210), rgb(65, 105, 140), rgb(35, 90, 160), rgb(245, 252, 255)},  // Ice
    {rgb(190, 150, 35), rgb(120, 85, 10), rgb(85, 65, 20), rgb(245, 205, 70), rgb(255, 250, 225)},  // Gold
    {rgb(240, 20, 150), rgb(30, 10, 80), rgb(55, 25, 90), rgb(0, 230, 255), rgb(240, 250, 255)},  // Cyberpunk
    {rgb(45, 190, 145), rgb(20, 110, 95), rgb(25, 80, 70), rgb(150, 245, 190), rgb(235, 255, 245)},  // Mint
    {rgb(185, 160, 255), rgb(120, 95, 205), rgb(90, 75, 155), rgb(235, 220, 255), rgb(250, 245, 255)},  // Lavender
    {rgb(225, 225, 230), rgb(150, 150, 160), rgb(185, 185, 195), rgb(40, 40, 50), rgb(20, 20, 25)},  // Mono Light
    {rgb(190, 20, 55), rgb(80, 5, 25), rgb(105, 25, 45), rgb(255, 90, 110), rgb(255, 235, 240)},  // Crimson
    {rgb(220, 70, 20), rgb(60, 15, 10), rgb(100, 45, 35), rgb(255, 140, 40), rgb(255, 240, 220)},  // Volcano
    {rgb(10, 150, 80), rgb(5, 55, 35), rgb(20, 85, 55), rgb(60, 230, 140), rgb(230, 255, 240)},  // Emerald
    {rgb(0, 160, 180), rgb(0, 60, 80), rgb(15, 85, 100), rgb(80, 235, 255), rgb(225, 250, 255)},  // Aqua
    {rgb(70, 150, 240), rgb(30, 70, 150), rgb(55, 90, 150), rgb(130, 200, 255), rgb(240, 248, 255)},  // Sky
    {rgb(255, 90, 140), rgb(120, 40, 110), rgb(150, 70, 120), rgb(255, 180, 90), rgb(255, 240, 250)},  // Candy
    {rgb(210, 120, 120), rgb(120, 70, 75), rgb(125, 85, 90), rgb(255, 190, 170), rgb(255, 242, 238)},  // Rose Gold
    {rgb(255, 150, 110), rgb(190, 90, 80), rgb(145, 85, 75), rgb(255, 205, 120), rgb(255, 245, 235)},  // Peach
    {rgb(125, 70, 210), rgb(55, 25, 110), rgb(75, 45, 125), rgb(195, 140, 255), rgb(245, 235, 255)},  // Amethyst
    {rgb(40, 25, 110), rgb(8, 5, 35), rgb(35, 28, 75), rgb(120, 100, 255), rgb(235, 235, 255)},  // Galaxy
    {rgb(5, 45, 15), rgb(0, 15, 5), rgb(10, 50, 20), rgb(40, 230, 90), rgb(200, 255, 210)},  // Matrix
    {rgb(255, 80, 190), rgb(50, 20, 140), rgb(90, 40, 130), rgb(80, 230, 255), rgb(255, 240, 255)},  // Vaporwave
    {rgb(110, 75, 50), rgb(55, 35, 25), rgb(80, 58, 42), rgb(205, 150, 95), rgb(250, 238, 220)},  // Coffee
    {rgb(80, 95, 115), rgb(35, 42, 55), rgb(55, 65, 80), rgb(140, 180, 225), rgb(232, 240, 250)},  // Steel
    {rgb(235, 242, 255), rgb(170, 190, 225), rgb(190, 202, 225), rgb(50, 100, 210), rgb(20, 30, 55)},  // Snow
    {rgb(12, 12, 14), rgb(30, 30, 34), rgb(38, 38, 44), rgb(230, 230, 235), rgb(245, 245, 250)},  // Noir
}};

// Which list is showing: the categories (category == -1) or the mods in one of them.
struct Navigator {
    int category = -1, page = 0;

    static int pages(int items, int rows = kRows) { return std::max(1, (items + rows - 1) / rows); }
    int item(int row) const { return page * kRows + row; }
    void turn(int by, int items, int rows = kRows) { page = (page + by + pages(items, rows)) % pages(items, rows); }
    void open(int c) { mainPage_ = page; category = c; page = 0; }
    void back() { if (category >= 0) { category = -1; page = mainPage_; } }

private:
    int mainPage_ = 0;  // so going back returns to the page you left
};

}  // namespace menu
