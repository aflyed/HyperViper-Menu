// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the menu and runs the mods.
#include "mod.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "about.hpp"
#include "game.hpp"
#include "imgui_menu.hpp"
#include "lang.hpp"
#include "log.hpp"
#include "menu_state.hpp"
#include "mods.hpp"
#include "rig.hpp"
#include "rounded.hpp"
#include "sound.hpp"
#include "stream.hpp"

namespace {

using game::Object, game::Shape;

menu::Navigator nav;
menu::Finger fingers[2];  // right, left
bool searching = false;   // the menu floats and the keyboard is out
std::string query;
int foundPage = 0;
menu::Spot spot;          // where your head was when they were put there
double quietUntil = 0;    // buttons that just appeared around your hand don't count as pressed
Lobby lobby = Lobby::Unknown;
float fps = 72;

bool active = false;
bool illegalMode = false;     // unlocked in public lobbies; not saved, so every start is safe again
bool illegalWarning = false;  // the ban warning page is open

bool allowedHere(Lobby l) { return modsAllowed(l) || illegalMode; }
// True while the player is looking at the Tag page (or has Tag mods on in the Enabled tab) in a lobby
// where normal mods are locked. Tag mods are usable there, so the status must not say LOCKED.
bool tagUnlockedHere() {
    if (allowedHere(lobby) || searching) return false;
    if (nav.category > 0) return categories()[static_cast<size_t>(nav.category - 1)].publicTag;
    if (nav.category == 0)  // Enabled tab
        for (auto& c : categories())
            if (c.publicTag)
                for (auto& m : c.mods)
                    if (m.enabled || m.running) return true;
    return false;
}
std::string statusText(Lobby l) {
    if (illegalMode) return tr("ILLEGAL MODE: ON - BAN RISK");
    if (illegalWarning) return tr("Ban warning: press %s", {tr("Confirm Illegal")});
    if (tagUnlockedHere()) return tr("Tag mode: public lobby");
    return tr(lobbyText(l));
}
Color dangerColor() { return {0.9f, 0.15f, 0.15f, 1}; }

// ---- A mod's own page ----
Mod* about = nullptr;  // the mod whose page is open
bool asking = false;   // A is held, so picking a mod opens its page instead of switching it
bool aimed = false;    // your hand is at the menu
// A press that starts at the menu is for the menu, until you let go. Otherwise you'd fly off while reading about Fly [A].
struct ForMenu {
    bool was = false, taken = false;
    void operator()(bool& button) {
        if (!button) taken = false;
        else if (!was && aimed) taken = true;
        was = button;
        if (taken) button = false;
    }
} forMenuA, forMenuX;
void takeForMenu(game::Input& in) {  // the same input can go through this more than once
    forMenuA(in.a);
    if (menuSettings.rightHand) forMenuX(in.x);  // then your left hand is the one that presses
}
char const* askButton() { return menuSettings.rightHand ? "X" : "A"; }

// The main list is the Enabled tab, then the categories.
constexpr int kEnabledTab = 0;
bool before(std::string const& a, std::string const& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
}
int categoryAt(int item) {  // which category a row of the main list is; Alphabetize Menu changes the order
    if (item == kEnabledTab || !menuSettings.alphabetical) return item;
    std::vector<int> order;
    for (int i = 1; i <= static_cast<int>(categories().size()); i++) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [](int a, int b) {
        return before(tr(categories()[static_cast<size_t>(a - 1)].name), tr(categories()[static_cast<size_t>(b - 1)].name));
    });
    return order[static_cast<size_t>(item - 1)];
}
Category& openCategory() { return categories()[static_cast<size_t>(nav.category - 1)]; }
std::vector<Mod*> enabledMods() {
    std::vector<Mod*> list;
    for (auto& c : categories())
        if (!c.alwaysAllowed)
            for (auto& m : c.mods)
                if (m.enabled) list.push_back(&m);
    return list;
}
std::vector<Mod*> foundMods();
std::vector<Mod*> openMods() {
    if (searching) return foundMods();
    if (nav.category == kEnabledTab) return enabledMods();
    std::vector<Mod*> list;
    for (auto& m : openCategory().mods) list.push_back(&m);
    if (menuSettings.alphabetical) std::stable_sort(list.begin(), list.end(), [](Mod* a, Mod* b) { return before(tr(a->name), tr(b->name)); });
    return list;
}
// Only letters and digits, so "wallwalk" finds "Wall Walk [Grips]". Accented letters from German and Spanish
// are mapped to the letters on the menu's keyboard.
std::string plain(std::string const& name) {
    std::string out;
    for (size_t i = 0; i < name.size(); i++) {
        auto c = static_cast<unsigned char>(name[i]);
        if (c < 0x80) {
            if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
            continue;
        }
        if (c != 0xC3 || i + 1 >= name.size()) continue;
        switch (static_cast<unsigned char>(name[++i])) {
            case 0xA4: case 0x84: out += 'a'; break;  // ä Ä
            case 0xB6: case 0x96: out += 'o'; break;  // ö Ö
            case 0xBC: case 0x9C: out += 'u'; break;  // ü Ü
            case 0x9F: out += "ss"; break;            // ß
            case 0xA1: case 0xA0: out += 'a'; break;  // á Á
            case 0xA9: case 0x89: out += 'e'; break;  // é É
            case 0xAD: case 0x8D: out += 'i'; break;  // í Í
            case 0xB3: case 0x93: out += 'o'; break;  // ó Ó
            case 0xBA: case 0x9A: out += 'u'; break;  // ú Ú
            case 0xB1: case 0x91: out += 'n'; break;  // ñ Ñ
            default: break;
        }
    }
    return out;
}
// Names that start with what you typed, then the other matches, both from A to Z.
std::vector<Mod*> foundMods() {
    struct Match { bool later; std::string name; Mod* mod; };
    std::vector<Match> matches;
    std::string want = plain(query);
    for (auto& c : categories())
        for (auto& m : c.mods) {
            std::string name = plain(tr(m.name)), english = plain(m.name);
            size_t at = name.find(want);
            if (at == std::string::npos) at = english.find(want);  // the English name always works too
            if (at != std::string::npos) matches.push_back({at > 0, name, &m});
        }
    std::stable_sort(matches.begin(), matches.end(), [](Match const& a, Match const& b) {
        return a.later != b.later ? b.later : a.name < b.name;
    });
    std::vector<Mod*> list;
    for (auto& m : matches) list.push_back(m.mod);
    return list;
}
// The search box takes the first row.
int firstRow() { return searching ? 1 : 0; }
int rowsShown() { return menu::kRows - firstRow(); }
int& openPage() { return searching ? foundPage : nav.page; }
int itemAt(int row) { return openPage() * rowsShown() + row - firstRow(); }
bool onMain() { return !searching && nav.category < 0; }
std::string mainRow(int item) {
    if (item == kEnabledTab) return tr("Enabled") + " (" + std::to_string(enabledMods().size()) + ")";
    return tr(categories()[static_cast<size_t>(categoryAt(item) - 1)].name);
}
int itemCount() {
    return static_cast<int>(onMain() ? categories().size() + 1 : openMods().size());
}
bool unlocked(Mod const& mod) {
    if (allowedHere(lobby)) return true;
    for (auto& c : categories())
        if (c.alwaysAllowed || c.publicTag)  // Tag modes stay available in public lobbies
            for (auto& m : c.mods)
                if (&m == &mod) return true;
    return false;
}

void nextAbout(int by) {  // the next or previous mod in the list you came from
    auto list = openMods();
    if (list.empty()) return;
    int count = static_cast<int>(list.size()), at = static_cast<int>(std::find(list.begin(), list.end(), about) - list.begin());
    about = list[static_cast<size_t>(at == count ? 0 : (at + by + count) % count)];
}

// Applies the text settings. Anything in <angle brackets> is formatting and stays as it is.
std::string styled(std::string text) {
    auto const& s = menuSettings;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '<')
            if (size_t end = text.find('>', i); end != text.npos) { i = end; continue; }
        auto c = static_cast<unsigned char>(text[i]);
        if (s.lower) text[i] = static_cast<char>(std::tolower(c));
        if (s.upper) text[i] = static_cast<char>(std::toupper(c));
    }
    if (text.empty()) return text;
    if (s.smallCaps) text = "<smallcaps>" + text + "</smallcaps>";
    if (s.underline) text = "<u>" + text + "</u>";
    if (s.strike) text = "<s>" + text + "</s>";
    return text;
}

// The theme with the chosen Menu Design applied: Gradient (normal), Flat, Glass, Neon or Mono.
menu::Theme activeTheme() {
    int count = static_cast<int>(menu::kThemes.size());
    menu::Theme t = menu::kThemes[static_cast<size_t>(std::clamp(menuSettings.theme, 0, count - 1))];
    auto gray = [](Color c) { float y = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; return Color{y, y, y, 1}; };
    switch (menuSettings.design) {
        case 1:  // Flat: solid panel colors, no gradient fade
            t.panelA = t.off;
            t.panelB = t.off;
            break;
        case 2:  // Glass: dark tinted panel
            t.panelA = lerp(t.panelA, {0.01f, 0.01f, 0.02f, 1}, 0.72f);
            t.panelB = lerp(t.panelB, {0, 0, 0, 1}, 0.8f);
            break;
        case 3:  // Neon: brighter on color and pure white text
            t.on = {std::min(1.0f, t.on.r * 1.3f), std::min(1.0f, t.on.g * 1.3f), std::min(1.0f, t.on.b * 1.3f), 1};
            t.text = {1, 1, 1, 1};
            break;
        case 4:  // Mono: greyscale palette
            t.panelA = gray(t.panelA), t.panelB = gray(t.panelB), t.off = gray(t.off), t.on = gray(t.on), t.text = gray(t.text);
            break;
        default: break;
    }
    return t;
}

// A box with rounded corners, made of cubes and flat columns. With slices, its color can change from top to bottom.
// The panel fades back and forth, about every 3 seconds, and the fade flows down it. 0 = top, 1 = bottom.
Color panelColor(double now, float level) {
    auto const& theme = activeTheme();
    if (menuSettings.slowFade) now /= 3;
    if (menuSettings.flipFade) level = 1 - level;
    if (menuSettings.rainbow) return rainbow(static_cast<float>(now) * 0.15f - level * 0.3f);
    Color c = lerp(theme.panelA, theme.panelB, 0.5f + 0.5f * static_cast<float>(std::sin(now * 2 - level * 1.6)));
    // A soft glow of accent color under the title, like light across glass
    float band = (level - 0.12f) / 0.26f;
    return lerp(c, theme.on, 0.15f * std::exp(-band * band));
}
Color edgeColor() {  // always a soft edge; the Outline setting makes it bright
    auto const& theme = activeTheme();
    return menuSettings.outline || menuSettings.design == 3 ? theme.on : lerp(theme.on, {0, 0, 0, 1}, 0.45f);
}
// The game's rich text color tag for a theme color
std::string hexColor(Color c) {
    auto byte = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255); };
    char out[24];
    std::snprintf(out, sizeof out, "<color=#%02X%02X%02X>", byte(c.r), byte(c.g), byte(c.b));
    return out;
}
float growth(double now, double opened) {  // things grow quickly into place when they open
    float left = 1 - std::min(1.0f, static_cast<float>(now - opened) / 0.15f);
    return 1 - 0.3f * left * left * left;
}
bool same(Pose a, Pose b) { return length(a.pos - b.pos) == 0 && a.rot.x == b.rot.x && a.rot.y == b.rot.y && a.rot.z == b.rot.z && a.rot.w == b.rot.w; }

class Keyboard {
public:
    bool open() const { return panel_.alive(); }

    void build(double now) {
        close();
        panel_.build(menu::kKeyPanel, 0.03f, 6);
        menu::Box edge = menu::kKeyPanel;
        edge.pos.x -= 0.0015f;
        edge.size = edge.size + Vec3{0, 0.012f, 0.012f};
        outline_.build(edge, 0.036f);
        for (size_t i = 0; i < keys_.size(); i++) {
            auto key = menu::kKeys[i];
            keys_[i].box.build(menu::box(key), 1);
            keys_[i].text = Object::text(menu::label(key).size, {});
            keys_[i].text.setText(name(key.id));
            keys_[i].pressed = -1;
        }
        opened_ = now;
        scale_ = -1;
        dirty = true;
    }
    void close() {
        panel_.destroy();
        outline_.destroy();
        for (auto& k : keys_) { k.box.destroy(); k.text.destroy(); }
    }
    void flash(int key, double now) { keys_[static_cast<size_t>(key)].pressed = now; }

    void draw(Pose at, float size, double now) {
        auto const& theme = activeTheme();
        float scale = size * growth(now, opened_);
        bool resize = scale != scale_, move = resize || !same(at, at_);
        scale_ = scale;
        at_ = at;
        panel_.setColors([&](float level) { return panelColor(now, 1 + level * 0.6f); });
        if (dirty) outline_.setColor(edgeColor());
        if (move) { panel_.place(at, scale, resize); outline_.place(at, scale, resize); }
        for (size_t i = 0; i < keys_.size(); i++) {
            auto& k = keys_[i];
            if (dirty) { k.box.setColor(theme.off); k.text.setColor(theme.text); }
            float t = 1;
            bool pressed = k.pressed >= 0;
            if (pressed) {
                t = std::min(1.0f, static_cast<float>(now - k.pressed) / 0.2f);
                k.box.setColor(lerp(theme.on, theme.off, t));
                if (t >= 1) k.pressed = -1;
            }
            if (!move && !pressed) continue;
            float in = 0.003f * (1 - t);
            k.box.place(at, scale, resize, in);
            if (resize) k.text.setSize(Vec3{1, 1, 1} * scale);
            k.text.setPose(at * Pose{(menu::label(menu::kKeys[i]).pos - Vec3{in, 0, 0}) * scale, menu::kTextRot});
        }
        dirty = false;
    }

    bool dirty = true;

private:
    struct KeyView { Rounded box; Object text; double pressed = -1; };
    static std::string name(char id) {
        if (id == menu::kErase) return tr("Del");
        if (id == menu::kEnter) return tr("Enter");
        if (id == menu::kClear) return tr("Clear");
        if (id == menu::kClose) return tr("Close");
        return id == ' ' ? tr("Space") : std::string(1, id);
    }
    Rounded panel_, outline_;
    std::array<KeyView, menu::kKeys.size()> keys_;
    Pose at_;
    float scale_ = -1;
    double opened_ = 0;
} keyboard;

class MenuView {
public:
    bool open() const { return panel_.alive(); }

    void build() {
        close();
        panel_.build(menu::kPanel, menu::kPanelRadius, 18);
        outline_.build(menu::kOutline, menu::kPanelRadius + 0.006f);
        line_.build(menu::kLine, 1);
        card_.build(menu::kAbout, 0.012f);
        for (auto& p : pointers_) p = Object::shape(Shape::Ball, {0.01f, 0.01f, 0.01f}, {}, false);
        // A magnifying glass
        Vec3 at = menu::box(menu::kSearch).pos + Vec3{0.0045f, 0.0018f, 0.0018f};
        lens_.build({at, {0.002f, 0.014f, 0.014f}}, 1);
        glass_.build({at + Vec3{0.0005f, 0, 0}, {0.002f, 0.0095f, 0.0095f}}, 1);
        handle_ = Object::shape(Shape::Cube, kHandle, {}, false);
        title_ = Object::text(menu::kTitle.size, {});
        status_ = Object::text(menu::kStatus.size, {});
        footer_ = Object::text(menu::kFooter.size, {});
        for (int i = 0; i < menu::kButtonCount; i++) {
            rows_[idx(i)].box.build(menu::box(i), 1);  // fully round ends
            rows_[idx(i)].text = Object::text(menu::label(i).size, {});
        }
        for (int i = 0; i < menu::kRows; i++)
            dots_[idx(i)].build({menu::lamp(i), {0.003f, menu::kDotSize, menu::kDotSize}}, 1);
        scale_ = opened_ = -1;
        dirty = true;
    }

    void close() {
        for (auto* o : {&title_, &status_, &footer_, &about_, &handle_, &pointers_[0], &pointers_[1]}) o->destroy();
        aboutShown_.clear();
        for (auto* o : {&panel_, &outline_, &line_, &card_, &lens_, &glass_}) o->destroy();
        for (auto& d : dots_) d.destroy();
        for (auto& r : rows_) { r.box.destroy(); r.text.destroy(); }
    }

    void flash(int button, double now) { flashed_ = button; flashedAt_ = now; }

    void grow() { opened_ = -1; }  // plays the opening again

    // `second` is only there while searching, when both hands can press
    void draw(Pose hand, Vec3 fingertip, Vec3 const* second, double now) {
        auto const& theme = activeTheme();
        bool changed = dirty;
        if (dirty) refresh(theme);
        bool blink = std::fmod(now, 1.0) < 0.5;
        if (searching && !::about && !illegalWarning && (changed || blink != blink_ || shownLanguage_ != menuSettings.language)) {
            std::string searchText = tr("Search");
            rows_[0].text.setText(query.empty() ? searchText + (blink ? "|" : " ") : query + (blink ? "|" : " "));
            blink_ = blink;
            shownLanguage_ = menuSettings.language;
        }
        dirty = false;
        if (now - statusAt_ > (menuSettings.slowFps ? 3 : 0.5) || shownStatusLanguage_ != menuSettings.language ||
            shownIllegal_ != illegalMode || shownWarning_ != illegalWarning) {
            statusAt_ = now;
            shownStatusLanguage_ = menuSettings.language;
            shownIllegal_ = illegalMode;
            shownWarning_ = illegalWarning;
            std::string s = statusText(lobby);
            if (menuSettings.showFps) s = "FPS: " + std::to_string(static_cast<int>(fps + 0.5f)) + "   " + s;
            status_.setText(styled(s));
        }

        panel_.setColors([&](float level) { return panelColor(now, level); });
        if (menuSettings.rainbowText) {
            Color ink = rainbow(static_cast<float>(now) * 0.25f);
            for (auto* t : {&title_, &status_, &footer_, &about_}) t->setColor(ink);
            for (auto& row : rows_) if (row.shown) row.text.setColor(ink);
        }
        if (illegalMode || illegalWarning) status_.setColor(dangerColor());
        int pressed = flashed_;
        float sink = 0;
        if (flashed_ >= 0) {
            float t = std::min(1.0f, static_cast<float>(now - flashedAt_) / 0.2f);
            auto& r = rows_[idx(flashed_)];
            r.box.setColor(lerp(theme.text, r.color, t));
            sink = 0.003f * (1 - t);  // pushed in, then slides back out
            if (t >= 1) flashed_ = -1;
        }

        if (opened_ < 0) opened_ = now;
        float scale = menu::kScales[idx(menuSettings.size)] * growth(now, opened_);
        bool resize = scale != scale_;
        pointers_[0].setPose({fingertip, {}});
        if (second) pointers_[1].setPose({*second, {}});
        // While it floats, nothing has to be moved
        if (!resize && !changed && pressed < 0 && same(hand, at_)) return;
        at_ = hand;
        scale_ = scale;
        auto place = [&](Object& o, Vec3 at, Vec3 size, Quat rot) {
            if (resize) o.setSize(size * scale);
            o.setPose(hand * Pose{at * scale, rot});
        };
        auto placeText = [&](Object& o, menu::Label const& l, float in = 0) {
            place(o, l.pos - Vec3{in, 0, 0}, {1, 1, 1}, menu::kTextRot);
        };
        for (auto* o : {&panel_, &outline_, &line_, &card_}) o->place(hand, scale, resize);
        float icon = pressed == menu::kSearch ? sink : 0;
        for (auto* o : {&lens_, &glass_}) o->place(hand, scale, resize, icon);
        place(handle_, menu::box(menu::kSearch).pos + Vec3{0.0045f - icon, -0.0051f, -0.0051f}, kHandle,
              {-0.38268343f, 0, 0, 0.92387953f});
        placeText(title_, menu::kTitle);
        placeText(status_, menu::kStatus);
        placeText(footer_, menu::kFooter);
        if (about_.alive()) placeText(about_, {{0.064f, 0, menu::kAbout.pos.z + menu::kAbout.size.z / 2 - 0.009f - aboutHeight_ / 2}, {}});
        for (int i = 0; i < menu::kButtonCount; i++) {
            auto& r = rows_[idx(i)];
            if (!r.shown && !resize) continue;  // hidden ones need the new size too, for when they show
            float in = i == pressed ? sink : 0;
            r.box.place(hand, scale, resize, in);
            placeText(r.text, menu::label(i), in);
            if (i < menu::kRows) dots_[idx(i)].place(hand, scale, resize, in);
        }
    }

    bool dirty = true;

private:
    struct Row { Rounded box; Object text; Color color; bool shown = true; };
    static size_t idx(int i) { return static_cast<size_t>(i); }

    // The text of the mod's page or of the ban warning. Lines are split here, so every page has letters of the same size.
    void writeAbout(menu::Theme const& theme) {
        card_.setVisible(::about != nullptr || illegalWarning);
        std::string text;
        int lines = 0;
        if (::about || illegalWarning) {
            std::string heading = hexColor(lerp(theme.on, theme.text, 0.45f));
            auto add = [&](std::string const& part, std::string const& before = "", std::string const& after = "") {
                // A line is 1.15 letters high. A little is left over, so the game never has to shrink it.
                for (auto& l : wrapped(part, menu::kAboutWidth / (menu::kAboutLine / 1.15f) * 0.95f, menuSettings.upper || menuSettings.smallCaps))
                    text += (lines++ ? "\n" : "") + (before + l) + after;
            };
            if (illegalWarning) {
                add(tr("Ban warning"), heading, "</color>");
                add(tr("Illegal Mode lets mods run in public lobbies. That is cheating and Gorilla Tag can ban your account."));
                add("");
                add(tr("How to continue"), heading, "</color>");
                add(tr("Press Confirm Illegal (or Enable anyway) to accept the risk. Press Return or Back to cancel."));
            } else {
                auto words = aboutMod(*::about);
                add(tr("What it does"), heading, "</color>");
                add(tr(words.what));
                add("");
                add(tr("How to use it"), heading, "</color>");
                add(tr(words.how));
            }
            text = styled(text);
        }
        if (text != aboutShown_) {
            about_.destroy();
            aboutShown_ = text;
            // Longer translations shrink to stay on the card instead of running past it.
            aboutHeight_ = std::min(menu::kAboutLine * static_cast<float>(lines), menu::kAbout.size.z - 0.02f);
            if (!text.empty()) {
                about_ = Object::text({menu::kAboutWidth, aboutHeight_}, theme.text, true);
                about_.setText(text);
                scale_ = -1;  // a new object needs its size
            }
        }
        about_.setColor(theme.text);
    }

    void refresh(menu::Theme const& theme) {
        card_.setColor(lerp(theme.off, {0, 0, 0, 1}, 0.6f));
        writeAbout(theme);
        for (auto* t : {&title_, &status_, &footer_}) t->setColor(theme.text);
        bool info = ::about != nullptr || illegalWarning;
        bool main = onMain();
        auto mods = main || info ? std::vector<Mod*>{} : openMods();
        int count = itemCount(), pages = menu::Navigator::pages(count, rowsShown());
        std::string page = std::to_string(openPage() + 1), title;
        if (!menuSettings.hideTitle)
            title = searching ? tr("Search") : main ? tr("HyperViper Menu") : nav.category == kEnabledTab ? tr("Enabled") : tr(openCategory().name);
        if (illegalWarning) title = tr("Ban warning");
        else if (::about) title = tr(::about->name);
        else if (!menuSettings.hidePages) {
            std::string pageTag = hexColor(lerp(theme.on, theme.text, 0.3f));
            title += (title.empty() ? "" : " ") + pageTag + "[" + page + "]</color>";
        }
        title_.setText(styled(title));
        std::string foot;
        if (illegalWarning) foot = tr("Ban risk: press Illegal again to confirm");
        else if (::about) foot = tr("The side buttons show the next mod");
        else {
            if (!menuSettings.hidePages) foot = tr("Page %s of %s", {page, std::to_string(pages)});
            if (!main) foot += (foot.empty() ? "" : "   ") + tr("Hold %s and press a mod to read about it", {askButton()});
            // On the Tag page, show what the probe found (missing API, or why tagging is off).
            if (!main && !searching && openCategory().publicTag) {
                if (!game::has(game::Need::Tag) || (game::tagHost() && !game::tagReady())) foot = "Tag API: " + game::tagDiagnostics();
                else if (!game::tagReady()) foot = tr("Tag: you must be It, or host (master client), to tag");
            }
        }
        footer_.setText(styled(foot));
        outline_.setColor(edgeColor());
        line_.setColor(lerp(theme.on, theme.text, 0.6f));
        for (auto& d : dots_) d.setVisible(false);
        pointers_[0].setVisible(!menuSettings.hidePointer);
        pointers_[1].setVisible(searching && !menuSettings.hidePointer);
        lens_.setColor(theme.text);
        handle_.setColor(theme.text);
        if (searching && !::about && !illegalWarning) set(0, true, "", lerp(theme.off, {0, 0, 0, 1}, 0.55f), theme.text);
        for (int i = 0; i < menu::kRows; i++) {
            if (searching && !::about && !illegalWarning && i == 0) continue;  // the search box
            if (illegalWarning) {
                if (i == menu::kRows - 1) set(i, true, tr("Enable anyway"), dangerColor(), theme.text);
                else set(i, false, "", theme.off, theme.text);
                continue;
            }
            if (::about && i < menu::kRows - 1) { set(i, false, "", theme.off, theme.text); continue; }
            int item = itemAt(i);
            if (!::about && item >= count) {
                bool empty = (searching || nav.category == kEnabledTab) && count == 0 && i == firstRow();
                set(i, empty, searching ? tr("No results found") : tr("Nothing is on yet"), theme.off, theme.text);
                continue;
            }
            if (main && !::about) { set(i, true, mainRow(item), theme.off, theme.text); continue; }
            auto const& mod = ::about ? *::about : *mods[idx(item)];
            Color box = mod.enabled ? theme.on : theme.off;
            Color grey{0.35f, 0.35f, 0.35f};
            bool missing = !game::has(mod.need);
            std::string check = menuSettings.checkboxes && mod.kind == Mod::Toggle ? (mod.enabled ? "[x] " : "[  ] ") : "";
            set(i, true, check + mod.label() + (missing ? " " + tr("(not in this version)") : ""),
                missing || !unlocked(mod) ? lerp(box, grey, 0.7f) : box, theme.text);
            dots_[idx(i)].setVisible(mod.kind == Mod::Toggle);
            dots_[idx(i)].setColor(mod.enabled ? theme.text : lerp(theme.off, {0, 0, 0, 1}, 0.55f));
        }
        Color side = menuSettings.swapColors ? theme.on : theme.off;
        set(menu::kPrevious, true, "<", side, theme.text);
        set(menu::kNext, true, ">", side, theme.text);
        set(menu::kLeave, game::has(game::Need::Leave) && !menuSettings.hideLeave, tr("Disconnect"), side, theme.text);
        set(menu::kBack, ::about != nullptr || illegalWarning || (!main && (searching || !menuSettings.hideReturn)), tr("Return"), side, theme.text);
        set(menu::kIllegal, true, illegalMode ? tr("Illegal: ON") : illegalWarning ? tr("Confirm Illegal") : tr("Illegal Mode"),
            illegalMode || illegalWarning ? dangerColor() : side, theme.text);
        set(menu::kPlatforms, !menuSettings.hidePlatformsIcon, "S/M", menuSettings.playerPlatforms ? theme.on : side, theme.text);  // small icon above Illegal
        Color lens = searching != menuSettings.swapColors ? theme.on : theme.off;
        bool search = searching || !menuSettings.hideSearch;
        set(menu::kSearch, search, "", lens, theme.text);
        glass_.setColor(lens);
        lens_.setVisible(search);
        glass_.setVisible(search);
        handle_.setVisible(search);
        statusAt_ = -1;
    }

    void set(int i, bool shown, std::string const& text, Color box, Color ink) {
        auto& r = rows_[idx(i)];
        r.color = box;
        r.shown = shown;
        r.box.setVisible(shown);
        r.text.setVisible(shown);
        if (!shown) return;
        r.box.setColor(box);
        r.text.setColor(ink);
        bool arrow = i == menu::kPrevious || i == menu::kNext;
        r.text.setText(arrow ? text : styled(text));
    }

    static constexpr Vec3 kHandle{0.002f, 0.0026f, 0.0085f};
    Rounded panel_, outline_, line_, card_, lens_, glass_;
    std::array<Rounded, menu::kRows> dots_;
    Object title_, status_, footer_, about_, handle_, pointers_[2];
    std::string aboutShown_;
    float aboutHeight_ = 0;
    Pose at_;
    bool blink_ = false;
    std::array<Row, menu::kButtonCount> rows_;
    int flashed_ = -1;
    double flashedAt_ = 0, statusAt_ = -1, opened_ = -1;
    float scale_ = -1;
    int shownLanguage_ = -1, shownStatusLanguage_ = -1;
    bool shownIllegal_ = false, shownWarning_ = false;
} view;

void feedback(bool left, bool key = false) {
    constexpr float kVolumes[]{0, 0.25f, 0.6f, 1};
    constexpr int kComputerKey = 66;  // the sound of the game's own computer, as in ii's
    float volume = kVolumes[menuSettings.volume];
    if (volume > 0 && key) game::playGameSound(kComputerKey, left, volume * 0.6f);
    else if (volume > 0) game::playClick(menuSettings.sound, volume);
    if (menuSettings.haptics) game::vibrate(left, menuSettings.haptics == 2 ? 0.8f : 0.35f, 0.04f);
}
void putInFront(Frame const& f) { spot = {f.head.pos, yawOf(f.head.rot)}; }
void search(bool on, Frame const& f) {
    searching = on;
    query.clear();
    foundPage = 0;
    about = nullptr;
    illegalWarning = false;
    quietUntil = f.time + 0.3;
    if (on) putInFront(f);
    else keyboard.close();
    view.grow();
}

// Turns Illegal Mode on or off at once: mods stop the moment it goes off, and saved mods come back when it goes on.
void applyIllegal(bool on) {
    illegalMode = on;
    illegalWarning = false;
    if (!allowedHere(lobby)) {
        if (active) { active = false; pauseMods(); }
    } else if (!active) {
        active = true;
        resumeMods();
    }
    view.dirty = true;
}

// The Illegal button: first press shows the ban warning, the second press accepts it. When on, one press stops it.
void pressIllegal(Frame& f) {
    if (illegalMode) applyIllegal(false);
    else if (illegalWarning) applyIllegal(true);
    else {
        if (searching) search(false, f);
        about = nullptr;
        illegalWarning = true;
        view.dirty = true;
    }
}

// Every mod is switched from here, so none can be while the lobby doesn't allow it.
bool pressMod(Mod& mod, Frame& f) {
    if (!unlocked(mod)) return false;
    press(mod, f);
    return true;
}

void typeKey(char id) {
    about = nullptr;
    if (id == menu::kClear) query.clear();
    else if (id == menu::kErase) { if (!query.empty()) query.pop_back(); }
    else if (query.size() < menu::kMaxQuery) query += static_cast<char>(std::tolower(static_cast<unsigned char>(id)));
}

void onKey(int key, bool left, Frame& f) {
    char id = menu::kKeys[static_cast<size_t>(key)].id;
    keyboard.flash(key, f.time);
    feedback(left, true);
    if (id == menu::kEnter) {
        auto found = foundMods();
        if (found.empty() || !pressMod(*found[0], f)) return;
    } else if (id == menu::kClose) search(false, f);
    else typeKey(id);
    if (id != menu::kEnter) foundPage = 0;
    view.dirty = keyboard.dirty = true;
}

void onButton(int button, bool left, Frame& f) {
    if ((about || illegalWarning) && (button == menu::kPrevious || button == menu::kNext)) {
        if (about) nextAbout(button == menu::kNext ? 1 : -1);
    } else if (button == menu::kPrevious || button == menu::kNext) {
        int by = button == menu::kNext ? 1 : -1, pages = menu::Navigator::pages(itemCount(), rowsShown());
        openPage() = (openPage() + by + pages) % pages;
    } else if (button == menu::kIllegal) {
        pressIllegal(f);
    } else if (button == menu::kPlatforms) {
        menuSettings.playerPlatforms = !menuSettings.playerPlatforms;
    } else if (button == menu::kSearch && !searching && menuSettings.hideSearch) return;
    else if (button == menu::kSearch) search(!searching, f);
    else if (button == menu::kBack && illegalWarning) illegalWarning = false;
    else if (button == menu::kBack && about) about = nullptr;
    else if (button == menu::kBack && searching) search(false, f);
    else if (button == menu::kLeave) { if (!game::has(game::Need::Leave) || menuSettings.hideLeave) return; illegalWarning = false; game::leaveLobby(); }
    else if (button == menu::kBack) { if (nav.category < 0 || menuSettings.hideReturn) return; nav.back(); }
    else if (illegalWarning) { if (button != menu::kRows - 1) return; applyIllegal(true); }
    else if (about) { if (button != menu::kRows - 1 || !pressMod(*about, f)) return; }
    else {
        int item = itemAt(button);
        if (item < 0 || button < firstRow() || item >= itemCount()) return;
        if (onMain()) {
            nav.open(categoryAt(item));
        } else if (asking) {
            about = openMods()[static_cast<size_t>(item)];
        } else {
            if (!pressMod(*openMods()[static_cast<size_t>(item)], f)) return;
            // Switching one off in the Enabled tab takes it out of the list, which can empty the last page
            openPage() = std::min(openPage(), menu::Navigator::pages(itemCount(), rowsShown()) - 1);
        }
    }
    feedback(left);
    view.flash(button, f.time);
    view.dirty = keyboard.dirty = true;
}

// The ImGui Menu: a window that floats in front of you. You point at it with the hand that doesn't open it.
class Window {
public:
    bool usable() const { return !failed_ && game::has(game::Need::Panel); }
    bool isOpen() const { return open_; }

    // Made before it's needed, so it opens the moment you press the button.
    void prepare() {
        if (failed_ || panel_.alive()) return;
        static imgui_menu::Picture letters = imgui_menu::start();
        failed_ = !panel_.create(letters.pixels, letters.width, letters.height);
        if (failed_) LOGE("couldn't make the ImGui Menu, so the normal one is used");
        else panel_.setVisible(false);
    }
    void open(Frame const& f) {
        putHere(f);
        open_ = true;
        drawn_ = -1;
        // A trigger or grip that is already held doesn't count
        waitTrigger_ = waitGrip_ = true;
        panel_.setVisible(true);
    }
    void close() {
        open_ = dragging_ = asked_ = wasDown_ = false;
        about = nullptr;
        panel_.setVisible(false);
        beam_.setVisible(false);
    }

    void update(Frame& f) {
        prepare();
        if (failed_) return close();
        if (f.pressed(menuSettings.rightHand ? &game::Input::b : &game::Input::y)) open_ ? close() : open(f);
        menuOpen = open_;
        if (!open_) return;
        if (length(f.pos + place_.pos - f.head.pos) > 3) putHere(f);  // left behind
        float size = 0.7f * menu::kScales[static_cast<size_t>(menuSettings.size)];
        auto pointer = point(f, size);
        panel_.setPose(at(f), size);
        if (drawn_ >= 0 && f.time - drawn_ < 1.0 / 36) return;
        std::vector<Mod*> mods;
        auto view = describe(f, mods);
        // A click counts when you let go of the trigger, but holding A when you pull it is enough
        bool down = pointer.on && pointer.down;
        if (down && !wasDown_) asked_ = asking;
        view.asking = asking || (asked_ && (down || wasDown_));
        wasDown_ = down;
        auto did = imgui_menu::draw(pointer, view, drawn_ < 0 ? 0.016f : std::min(static_cast<float>(f.time - drawn_), 0.1f));
        drawn_ = f.time;
        imgui_menu::mesh(shape_);
        panel_.setMesh(shape_);
        bool left = menuSettings.rightHand;
        if (did.tab >= 0) {
            tab_ = did.tab;
            about = nullptr;
            illegalWarning = false;
            query.clear();
            feedback(left);
        } else if (did.leave) {
            illegalWarning = false;
            game::leaveLobby();
            feedback(left);
        } else if (did.illegal) {
            pressIllegal(f);
            feedback(left);
        } else if (did.back) {
            if (illegalWarning) illegalWarning = false;
            about = nullptr;
            feedback(left);
        } else if (did.row >= 0 && illegalWarning) {
            if (did.row == 0) {
                applyIllegal(true);
                feedback(left);
            }
        } else if (did.key) {
            feedback(left, true);
            if (did.key == menu::kClose) { tab_ = kEnabledTab; query.clear(); }
            else if (did.key != menu::kEnter) typeKey(did.key);
            else if (auto found = foundMods(); !found.empty()) pressMod(*found[0], f);
        } else if (did.row >= 0 && did.row < static_cast<int>(mods.size())) {
            auto* mod = mods[static_cast<size_t>(did.row)];
            if (view.asking && !about) about = mod;
            else if (!pressMod(*mod, f)) return;
            feedback(left);
        }
    }

private:
    Pose at(Frame const& f) const { return {f.pos + place_.pos, place_.rot}; }
    void putHere(Frame const& f) {
        Vec3 ahead = flat(forward(f.head.rot));
        if (length(ahead) < 0.5f) ahead = {0, 0, 1};  // looking straight up or down
        place_ = {f.head.pos + ahead * 0.85f + Vec3{0, -0.05f, 0} - f.pos, lookAlong(ahead)};
        dragging_ = false;
    }

    // Where the hand points on the window, and moving it with grip
    imgui_menu::Pointer point(Frame& f, float size) {
        using namespace imgui_menu;
        bool left = menuSettings.rightHand;
        constexpr Quat kFingers{menu::kHalf, 0, 0, menu::kHalf};  // turns the hand's forward to where it faces, see pointing()
        Pose hand = left ? f.left : f.right;
        hand.rot = hand.rot * kFingers;
        bool &grab = left ? f.in.leftGrab : f.in.rightGrab, held = grab;
        float &trigger = left ? f.in.leftTrigger : f.in.rightTrigger, pull = trigger;
        if (!held) waitGrip_ = false;
        if (pull < 0.5f) waitTrigger_ = false;
        if (dragging_) {
            if (held) {
                Pose to = hand * inHand_;
                place_ = {to.pos - f.pos, lookAlong(forward(to.rot))};
            } else dragging_ = false;
        }
        Pose window = at(f);
        Pointer p;
        Vec3 from = rotate(inverse(window.rot), hand.pos - window.pos), d = rotate(inverse(window.rot), forward(hand.rot));
        float t = d.z > 0.01f ? -from.z / d.z : -1;
        Vec3 hit = (from + d * t) * (1 / size);
        p.x = (hit.x + 0.5f) * kWidth;
        p.y = kHeight * 0.5f - hit.y * kWidth;
        p.on = t > 0 && t < 5 && p.x >= 0 && p.x <= kWidth && p.y >= 0 && p.y <= kHeight;
        p.down = pull > 0.5f && !dragging_ && !waitTrigger_;
        p.scroll = (left ? f.in.leftStick : f.in.rightStick).y;
        bool show = p.on && !menuSettings.hidePointer;
        if (show && !beam_.alive()) beam_ = Object::shape(Shape::Cube, {}, {}, false);
        beam_.setVisible(show);
        if (show) {
            beam_.setColor(activeTheme().on);
            beam_.setSize({0.004f, 0.004f, t});
            beam_.setPose({hand.pos + forward(hand.rot) * (t / 2), hand.rot});
        }
        if (p.on && !dragging_ && held && !waitGrip_) {
            dragging_ = true;
            Quat back = inverse(hand.rot);
            inHand_ = {rotate(back, window.pos - hand.pos), back * window.rot};
        }
        if (!p.on && held) waitGrip_ = true;  // grabbing something else first and then moving over the window doesn't take it
        if (!p.on && pull > 0.5f) waitTrigger_ = true;
        aimed = p.on || dragging_;
        if (p.on || dragging_) grab = false, trigger = 0;  // these are for the window now, not for mods
        return p;
    }

    imgui_menu::View describe(Frame const& f, std::vector<Mod*>& mods) {
        imgui_menu::View v;
        for (int i = 0; i <= static_cast<int>(categories().size()); i++) v.tabs.push_back(mainRow(i));
        int find = static_cast<int>(v.tabs.size());
        if (!menuSettings.hideSearch) v.tabs.push_back(tr("Search"));
        tab_ = std::min(tab_, static_cast<int>(v.tabs.size()) - 1);
        v.tab = tab_;
        v.searching = tab_ == find;
        v.query = query;
        v.hint = tr("Hold %s: info", {askButton()});
        if (illegalWarning) {
            v.title = tr("Ban warning");
            v.what = tr("Illegal Mode lets mods run in public lobbies. That is cheating and Gorilla Tag can ban your account.");
            v.how = tr("Press Confirm Illegal (or Enable anyway) to accept the risk. Press Return or Back to cancel.");
            v.searching = false;
            imgui_menu::Row confirm;
            confirm.kind = imgui_menu::Row::Action;
            confirm.name = tr("Enable anyway");
            confirm.id = &illegalWarning;
            v.rows.push_back(std::move(confirm));
        } else if (about) {
            auto words = aboutMod(*about);
            v.title = tr(about->name), v.what = tr(words.what), v.how = tr(words.how);
            mods = {about};
            v.searching = false;  // no keyboard on this page
        } else if (v.searching) mods = foundMods();
        else {
            nav.category = categoryAt(tab_);
            mods = openMods();
            nav.back();
        }
        for (auto* m : mods) {
            imgui_menu::Row r;
            r.kind = m->kind == Mod::Toggle ? r.Toggle : m->kind == Mod::Action ? r.Action : r.Choice;
            r.name = tr(m->name);
            if (m->kind == Mod::Choice) r.value = tr(m->options[static_cast<size_t>(*m->value)]);
            r.on = m->enabled;
            r.id = m;
            if (!game::has(m->need)) r.note = tr("Not in this version of the game");
            else if (!unlocked(*m)) r.note = tr("Locked in this lobby");
            r.usable = r.note.empty();
            v.rows.push_back(std::move(r));
        }
        v.empty = v.searching ? tr("No results found") : tr("Nothing is on yet");
        if (f.time - statusAt_ > (menuSettings.slowFps ? 3 : 0.5) || shownLobby_ != lobby || shownLanguage_ != menuSettings.language ||
            shownIllegal_ != illegalMode || shownWarning_ != illegalWarning || shownTag_ != tagUnlockedHere()) {
            statusAt_ = f.time;
            shownLobby_ = lobby;
            shownLanguage_ = menuSettings.language;
            shownIllegal_ = illegalMode;
            shownWarning_ = illegalWarning;
            shownTag_ = tagUnlockedHere();
            status_ = statusText(lobby);
            if (menuSettings.showFps) status_ += "   " + std::to_string(static_cast<int>(fps + 0.5f)) + " fps";
        }
        v.status = status_;
        v.locked = (!allowedHere(lobby) && !tagUnlockedHere()) || illegalMode || illegalWarning;
        v.canLeave = game::has(game::Need::Leave) && !menuSettings.hideLeave;
        v.illegalLabel = illegalMode ? tr("Illegal: ON") : illegalWarning ? tr("Confirm Illegal") : tr("Illegal Mode");
        v.illegalOn = illegalMode;
        v.illegalWarning = illegalWarning;
        auto const& theme = activeTheme();
        v.design = menuSettings.design;
        v.top = panelColor(f.time, 0), v.bottom = panelColor(f.time, 1);
        v.off = theme.off, v.on = theme.on;
        v.text = menuSettings.rainbowText ? rainbow(static_cast<float>(f.time) * 0.25f) : theme.text;
        return v;
    }

    game::Panel panel_;
    game::PanelMesh shape_;
    Object beam_;
    Pose place_, inHand_;  // measured from the player, and from the hand that moves it
    bool open_ = false, failed_ = false, dragging_ = false, waitTrigger_ = false, waitGrip_ = false;
    bool asked_ = false, wasDown_ = false;  // for A, at the last drawing
    int tab_ = 1;
    double drawn_ = -1, statusAt_ = -100;
    Lobby shownLobby_ = Lobby::Unknown;
    int shownLanguage_ = -1;
    bool shownIllegal_ = false, shownWarning_ = false, shownTag_ = false;
    std::string status_;
} window;

void updateMenu(Frame& f) {
    asking = f.in.a || (menuSettings.rightHand && f.in.x);
    takeForMenu(f.in);
    aimed = false;
    static bool windowed = menuSettings.imgui;
    if (menuSettings.imgui && window.usable()) {
        if (searching) search(false, f);
        if (view.open()) { view.close(); about = nullptr; }
        window.prepare();
        if (!windowed) window.open(f);  // just switched on, so show it
        windowed = true;
        window.update(f);
        if (window.usable()) return;
    }
    if (windowed) { window.close(); query.clear(); view.dirty = true; }
    windowed = false;
    bool onRight = menuSettings.rightHand;
    auto button = onRight ? &game::Input::b : &game::Input::y;
    if (searching) {  // stays open by itself; the menu button brings it back in front of you
        if (f.pressed(button) || length(f.head.pos - spot.head) > menu::kFollow) putInFront(f);
    }
    menuOpen = searching || f.in.*button;
    if (!menuOpen) {
        for (auto& finger : fingers) finger.press(-1, f.time);
        if (view.open()) view.close();
        about = nullptr;
        if (menuSettings.hideReturn) nav.back();  // without the button, opening the menu again is the way back
        return;
    }
    if (!view.open()) view.build();
    auto tip = [&f](bool left) { Pose h = left ? f.left : f.right; return h.pos + rotate(h.rot, menu::kFingertip); };
    auto size = [] { return menu::kScales[static_cast<size_t>(menuSettings.size)]; };
    auto place = [&f] {
        if (searching) return menu::floatingMenu(spot);
        Pose hand = menuSettings.rightHand ? f.right : f.left;
        // The palms face opposite ways, so the right hand's menu is turned round
        if (menuSettings.rightHand != menuSettings.flip) hand.rot = hand.rot * Quat{0, 0, 1, 0};
        return hand;
    };
    for (bool left : {false, true}) {
        if (!searching && left != onRight) continue;  // the hand holding the menu can't press it
        Vec3 off = rotate(inverse(place().rot), tip(left) - place().pos) * (1 / size()) - menu::kPanel.pos;
        if (std::fabs(off.x) < 0.12f && std::fabs(off.y) < 0.24f && std::fabs(off.z) < 0.33f) aimed = true;
        int touched = menu::touchedButton(place(), size(), tip(left)), key = -1;
        if (searching && touched < 0) key = menu::touchedKey(menu::floatingKeys(spot, size()), size(), tip(left));
        bool pressed = fingers[left].press(touched >= 0 ? touched : key, f.time, key >= 0 ? menu::kKeyCooldown : menu::kCooldown);
        if (!pressed || f.time < quietUntil) continue;
        if (touched >= 0) onButton(touched, left, f);
        else onKey(key, left, f);
    }
    if (searching) {
        if (!keyboard.open()) keyboard.build(f.time);
        keyboard.draw(menu::floatingKeys(spot, size()), size(), f.time);
    }
    Vec3 second = tip(!onRight);
    view.draw(place(), tip(onRight), searching ? &second : nullptr, f.time);
}

}  // namespace

static double seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void beforeMovement() { beforeMovement(seconds()); }
// The game's own folders, which stay when the game closes or the mod is updated.
static std::string saveFile() {
    for (std::string dir : {"/sdcard/Android/data/com.AnotherAxiom.GorillaTag/files",
                            "/data/data/com.AnotherAxiom.GorillaTag/files"})
        if (access(dir.c_str(), W_OK) == 0) return dir + "/hyperviper-menu.txt";
    LOGE("nowhere to save settings");
    return "";
}

void modFrame() {
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        if (auto path = saveFile(); !path.empty()) loadMods(path, std::filesystem::path(path).replace_filename("private-platforms.txt").string());
    }
    modFrame(seconds());
    if (double wait = frameWait(seconds()); wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
}

void beforeMovement(double now) {
    if (!active || !allowedHere(classifyLobby(game::lobbyInfo()))) return;
    auto in = game::input();
    if (in) takeForMenu(*in);
    changeMovement(in && in->rightGrab);
    if (in && predictionsOn()) predictHands(now, *in);
}

void beforeRig() { restoreRig(); }
static bool allowedNow() { return active && allowedHere(classifyLobby(game::lobbyInfo())); }
void afterRig() {
    if (allowedNow()) poseRig();
}
bool beforeBend() {
    if (allowedNow()) return bendRig();
    restoreRig();
    return false;
}

void modFrame(double now) {
    restoreMovement();
    restoreHands();
    static double last = -1;
    static game::Input was{};
    float dt = last < 0 ? 0.014f : std::clamp(static_cast<float>(now - last), 0.001f, 0.05f);
    last = now;
    fps += (1 / dt - fps) * 0.05f;
    Lobby current = classifyLobby(game::lobbyInfo());
    if (current != lobby) {
        lobby = current;
        view.dirty = true;
    }
    if (active && !allowedHere(lobby)) {
        active = false;
        pauseMods();
    }
    auto in = game::input();
    auto left = game::hand(true), right = game::hand(false), head = game::head();
    if (!in || !left || !right || !head) return;
    if (!active && allowedHere(lobby)) {
        active = true;
        resumeMods();
    }
    game::watchRig(beforeRig, afterRig, beforeBend);
    Frame f{*in, was, *head, *left, *right, game::velocity(), game::position(), dt, now};
    was = *in;
    Vec3 vel = f.vel, pos = f.pos;

    updateMenu(f);
    micFrame(f);
    stream::frame(f);  // Streamer Mode link, Stream Chat and platform labels also work when mods are locked
    if (!active) {
        tickPublicMods(f);  // Tag Gun, Tag Blast and Auto Tag are available in public lobbies too
        return;
    }
    tickMods(f);
    if (game::has(game::Need::Move)) {
        bool moved = length(f.pos - pos) > 0;
        if (moved) game::setPosition(f.pos);
        if (moved || length(f.vel - vel) > 0) game::setVelocity(f.vel);  // a long teleport stops you, so set it again
    }
}
