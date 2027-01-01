// SPDX-License-Identifier: GPL-3.0-or-later
#include "mods.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "imgui_menu.hpp"
#include "lang.hpp"
#include "log.hpp"
#include "menu_state.hpp"
#include "rig.hpp"
#include "sound.hpp"
#include "soundboard.hpp"

using game::Need, game::Object, game::Shape, game::Tune, game::Quality;
using In = game::Input;

MenuSettings menuSettings;
bool menuOpen = false;

std::string Mod::label() const {
    return kind == Choice ? tr(name) + ": " + tr(options[static_cast<size_t>(*value)]) : tr(name);
}

namespace {

constexpr float kGravity = 9.81f;
constexpr Vec3 kUp{0, 1, 0};
constexpr Quat kNoTurn{};

// ---- Making a mod ----
using K = Mod::Kind;
Mod toggle(char const* n, Need need, void (*tick)(Frame&), void (*off)() = nullptr, void (*on)() = nullptr, int group = 0) {
    return {n, K::Toggle, need, tick, on, off, group, nullptr, {}, false};
}

// ---- Choices ----
int flySpeed = 1, boost = 1, armLength = 1, turnSpeed = 1;
int platSize = 1, platShape = 0, platColor = 0, buildColor = 0, drawSize = 1;
int maxSpeedSel = 0, blinkDist = 1;
constexpr float kMaxSpeeds[]{5, 8, 12, 18, 30, 50};
constexpr float kBlinkDists[]{3, 5, 10, 20};
float jumpCharge = 0;
constexpr float kFlySpeeds[]{5, 10, 20, 35};
constexpr float kBoosts[][2]{{7.5f, 1.15f}, {8.5f, 1.3f}, {11, 1.6f}, {16, 2.2f}};
constexpr float kArms[]{1.1f, 1.2f, 1.35f, 1.6f};
bool predictions = false, picoHands = false;
int predictionAmount = 1;
constexpr float kPredictions[]{0.0125f, 0.025f, 0.05f, 0.1f};  // seconds ahead, twice ii's amounts
constexpr float kTurnSpeeds[]{60, 120, 200};
constexpr Vec3 kPlatSizes[]{{0.025f, 0.15f, 0.2f}, {0.025f, 0.3f, 0.4f}, {0.025f, 0.3f, 0.8f}, {0.025f, 1, 1}};
constexpr Color kColors[]{{1, 0.5f, 0}, {0.2f, 0.45f, 0.85f}, {0.9f, 0.15f, 0.15f}, {0.2f, 0.75f, 0.3f},
                          {0.6f, 0.25f, 0.85f}, {1, 0.45f, 0.7f}, {1, 1, 1}, {0.05f, 0.05f, 0.05f}};
std::vector<char const*> colorNames() {
    return {"Orange", "Blue", "Red", "Green", "Purple", "Pink", "White", "Black"};
}
float fly() { return kFlySpeeds[flySpeed]; }

double clock_ = 0;  // time of the current frame

// ---- Objects made by mods ----
// A capped list, optionally with a lifetime, so nothing can pile up and slow the game.
struct Pool {
    size_t cap;
    double life;  // seconds, 0 = until cleared
    std::deque<std::pair<Object, double>> items = {};
    void add(Object o) {
        if (items.size() >= cap) pop();
        items.emplace_back(std::move(o), clock_);
    }
    void pop() { items.front().first.destroy(); items.pop_front(); }
    void expire() { while (life > 0 && !items.empty() && clock_ - items.front().second > life) pop(); }
    void clear() { while (!items.empty()) pop(); }
};
Pool ice{40, 3}, leftovers{12, 5}, builds{150, 0}, drawing{250, 0}, trails{90, 1.5}, crumbs{60, 30},
    sparks{40, 0.4}, floors{36, 1.2}, shots{40, 5}, bridges{16, 6}, streaks{20, 0.4};

// A fixed set of objects that follow the player while a mod is on.
template <size_t N>
struct Props {
    std::array<Object, N> items;
    template <class Make>
    void ensure(Make make) {
        for (size_t i = 0; i < N; i++)
            if (!items[i].alive()) { items[i].destroy(); items[i] = make(i); }
    }
    void clear() { for (auto& o : items) o.destroy(); }
};
Object cube(Vec3 size, Color c, bool solid = false) { return Object::shape(Shape::Cube, size, c, solid); }
Object ball(float size, Color c, bool solid = false) { return Object::shape(Shape::Ball, {size, size, size}, c, solid); }
void launchBall(Vec3 at, Vec3 velocity, float size, Color color) {
    auto o = ball(size, color, true);
    o.setPose({at, kNoTurn});
    o.addPhysics(velocity);
    leftovers.add(std::move(o));
}

struct Every {  // true at most once per interval
    double last = -1;
    bool operator()(double interval) {
        if (clock_ - last < interval) return false;
        last = clock_;
        return true;
    }
};

// ---- Movement helpers ----
void push(Frame& f, Vec3 accel) { f.vel = f.vel + accel * f.dt; }
void glide(Frame& f, Vec3 direction, float speed) { f.pos = f.pos + direction * (speed * f.dt); f.vel = {}; }
template <int Percent>
void gravity(Frame& f) { push(f, kUp * (kGravity * (1 - Percent / 100.0f))); }

float oldView, oldLod, oldTexture, oldSmoothing;
bool speedBoost, gripBoost, uncapped, alwaysMax, noJumps, slideControl, slippery, grippy;
std::vector<std::pair<Tune, float>> changed;  // what to put back after the game has moved you
void change(Tune t, float value) {
    changed.emplace_back(t, game::tune(t));
    game::setTune(t, value);
}
template <float* Old, Quality Q, int Value> void lowerQuality() { *Old = game::quality(Q); game::setQuality(Q, Value); }
template <float* Old, Quality Q> void restoreQuality() { game::setQuality(Q, *Old); }

// ---- Refresh rate ----
int hz = 0;
constexpr float kRates[]{0, 144, 120, 90, 80, 72, 60, 45, 30};  // 0 = the game's own
float oldRate = 0;      // the screen's rate before it was changed
bool holdBack = false;  // the screen runs faster than the chosen rate
double nextFrame = 0, framePeriod = 0;
void applyRate(float want) {
    holdBack = false;
    if (want == 0) {
        if (oldRate > 0) game::setDisplayRate(oldRate);
        oldRate = 0;
        return;
    }
    if (oldRate == 0) oldRate = game::displayRate();
    // Best screen rate: an exact multiple (so frames are evenly spaced), else the next one up,
    // else the highest there is.
    float multiple = 0, above = 0, highest = 0;
    for (float r : game::displayRates()) {
        highest = std::max(highest, r);
        if (r < want - 0.5f) continue;
        if (above == 0 || r < above) above = r;
        float times = r / want;
        if (std::fabs(times - std::round(times)) < 0.02f && (multiple == 0 || r < multiple)) multiple = r;
    }
    float screen = multiple > 0 ? multiple : above > 0 ? above : highest;
    if (screen > 0) game::setDisplayRate(screen);
    else screen = game::displayRate();
    holdBack = screen == 0 || want < screen - 1;
    nextFrame = 0;
    framePeriod = 1 / static_cast<double>(want);
}

// ---- Platforms ----
std::array<Object, 2> platforms, outlines;  // right, left
bool platTrigger = false, platStay = false, platRainbow = false, platOutline = false, platLoose = false, platFalls = false;
Shape platformShape() { return std::array{Shape::Cube, Shape::Ball, Shape::Column}[static_cast<size_t>(platShape)]; }
Color platformColor() { return platRainbow ? rainbow(static_cast<float>(clock_) * 0.3f) : kColors[platColor]; }
Vec3 platformSize() {
    if (platShape == 0) return kPlatSizes[platSize];
    float s = std::array{0.2f, 0.333f, 0.5f, 0.9f}[static_cast<size_t>(platSize)];
    return {s, s, s};
}
// Just past the palm, so the hand doesn't start inside it.
Vec3 palm(Pose hand, float thickness, bool left) {
    float d = 0.025f + thickness / 2;
    return hand.pos + rotate(hand.rot, {left ? d : -d, 0, 0});
}
void platform(Frame& f, bool left) {
    auto& p = platforms[left];
    bool wanted = platTrigger ? (left ? f.in.leftTrigger : f.in.rightTrigger) > 0.5f
                              : (left ? f.in.leftGrab : f.in.rightGrab);
    if (!wanted) {
        if ((platStay || platFalls) && p.alive()) {
            if (platFalls) p.addPhysics({});
            leftovers.add(std::move(p));
        }
        p.destroy();
        outlines[left].destroy();
        return;
    }
    if (p.alive()) {  // stays where it was placed
        if (platRainbow) p.setColor(platformColor());
        return;
    }
    Pose hand = left ? f.left : f.right;
    p = Object::shape(platformShape(), platformSize(), platformColor(), true);
    Pose at{palm(hand, platformSize().x, left), hand.rot};
    // Flat under your hand, so there is nothing to hold on to
    if (platLoose) at = {hand.pos - kUp * (0.06f + platformSize().x / 2), yaw(yawOf(hand.rot)) * Quat{0, 0, menu::kHalf, menu::kHalf}};
    p.setPose(at);
    if (platOutline && platShape == 0) {
        Vec3 s = platformSize();
        outlines[left].destroy();
        outlines[left] = cube({s.x * 0.8f, s.y + 0.03f, s.z + 0.03f}, {0, 0, 0});
        outlines[left].setPose(at);
    }
}
Object underfoot, bigFloor;
Props<1> movingPlatform, trampoline, railPlatform;
Props<3> stepPlatforms;

// ---- Teleporting ----
struct Spot { bool set = false; Vec3 pos; std::string map; Object marker; };
std::array<Spot, 3> spots;
bool hasLast = false;
Vec3 lastPlace;
std::string currentMap() {
    auto info = game::lobbyInfo();
    if (!info.gameMode) return {};
    std::string map = info.gameMode->substr(0, info.gameMode->find(';'));
    map.erase(std::remove_if(map.begin(), map.end(), [](unsigned char c) { return c <= ' '; }), map.end());
    return map;
}
void go(Frame& f, Vec3 to) {
    lastPlace = f.pos;
    hasLast = true;
    f.pos = to;
    f.vel = {};
}
template <int I> void saveSpot(Frame& f) {
    spots[I].set = true;
    spots[I].pos = f.pos;
    spots[I].map = currentMap();
    spots[I].marker.destroy();
}
template <int I> void goSpot(Frame& f) {
    if (!spots[I].set) return;
    std::string here = currentMap();
    if (!spots[I].map.empty() && !here.empty() && spots[I].map != here) return;  // saved on another map
    go(f, spots[I].pos);
}
std::deque<std::pair<Vec3, double>> history;
struct Hook { bool on = false; Vec3 at; std::array<Object, 12> rope; };
std::array<Hook, 2> hooks;  // right, left
template <bool Left> void grapple(Frame& f) {
    auto& h = hooks[Left];
    Pose hand = Left ? f.left : f.right;
    bool held = (Left ? f.in.leftTrigger : f.in.rightTrigger) > 0.5f;
    if (!held) {
        if (h.on) for (auto& r : h.rope) r.destroy();
        h.on = false;
        return;
    }
    if (!h.on) {
        auto hit = game::raycast(hand.pos, pointing(hand), 60);
        if (!hit) return;
        h.on = true;
        h.at = *hit;
        for (auto& r : h.rope) r = ball(0.03f, {1, 1, 1});
    }
    Vec3 to = h.at - hand.pos;
    if (length(to) > 1) push(f, normalized(to) * 28);
    for (size_t i = 0; i < h.rope.size(); i++)
        h.rope[i].setPose({hand.pos + to * (static_cast<float>(i + 1) / static_cast<float>(h.rope.size())), kNoTurn});
}
template <bool Left> void dropHook() { for (auto& r : hooks[Left].rope) r.destroy(); hooks[Left].on = false; }

}  // namespace

GunHand gunHand(Frame const& f) {
    bool left = menuSettings.gunLeft;
    bool grip = menuSettings.gripless || (left ? f.in.leftGrab : f.in.rightGrab);
    bool trigger = menuSettings.triggerless ? grip : (left ? f.in.leftTrigger : f.in.rightTrigger) > 0.5f;
    return {left ? f.left : f.right, grip, trigger, (left ? f.in.rightTrigger : f.in.leftTrigger) > 0.5f};
}

namespace {

// ---- Guns ----
// Hold the right grip to aim and pull the right trigger to use it. The gun settings can change both.
Vec3 dotPlace(Frame& f, Object& dot, Vec3 last, Vec3 to) {
    return menuSettings.smoothDot && dot.alive() ? last + (to - last) * std::min(1.0f, 12 * f.dt) : to;
}
struct Gun {
    Object dot;
    bool held = false, clicked = false, other = false, otherClicked = false;
    Pose hand;
    Vec3 shown;
    std::optional<Vec3> aim(Frame& f, float size = 0.12f, Color color = kColors[4]) {
        auto now = gunHand(f);
        clicked = now.trigger && !held;
        otherClicked = now.other && !other;
        held = now.trigger;
        other = now.other;
        hand = now.hand;
        auto hit = now.grip ? game::raycast(hand.pos, pointing(hand), 200) : std::nullopt;
        if (!hit) { dot.destroy(); return hit; }
        shown = dotPlace(f, dot, shown, *hit);
        if (!dot.alive()) { dot.destroy(); dot = ball(size, color); }
        dot.setPose({shown, kNoTurn});
        return hit;
    }
};
enum { kFlyGun, kTeleportGun, kStrikeGun, kPlatGun, kDrawGun, kPortalGun, kGuns };
std::array<Gun, kGuns> guns;
template <int I> void dropGun() { guns[I].dot.destroy(); }

// Tag Gun. A dot and a dotted line always show where you aim while right grip is held, even when
// no other monkey is under the crosshair. Green when you are It (or host) and the target is in range.
// The game allows 6 m; as master client the menu changes the game mode directly and reaches 24 m.
// The target is the other monkey nearest the aim line; walls are not checked.
constexpr size_t kTagBeamDots = 12;
struct TagGunState {
    Object dot;
    std::array<Object, kTagBeamDots> beam;
    bool held = false, clicked = false, visible = false;
    Pose hand;
    Vec3 shown;
    void clear() {
        dot.destroy();
        for (auto& b : beam) b.destroy();
    }
    std::optional<Vec3> aim(Frame& f) {
        auto now = gunHand(f);
        clicked = now.trigger && !held;
        held = now.trigger;
        hand = now.hand;
        if (!now.grip) {
            if (visible) { clear(); visible = false; }
            return std::nullopt;
        }
        visible = true;
        float reach = game::tagRange();
        Vec3 direction = pointing(hand);
        auto target = game::tagTarget(hand.pos, direction, 24.f);
        // Always show the aim point: the target, the wall in front of you, or one reach ahead.
        Vec3 to = hand.pos + direction * reach;
        if (target) to = *target;
        else if (auto wall = game::raycast(hand.pos, direction, reach)) to = *wall;
        shown = dotPlace(f, dot, shown, to);
        if (!dot.alive()) { dot.destroy(); dot = ball(0.2f, kColors[3]); }
        bool inRange = length(to - hand.pos) <= reach + 0.05f;  // the range reportTag checks
        Color color = target && inRange && game::tagReady() ? kColors[3] : kColors[0];
        dot.setColor(color);
        dot.setPose({shown, kNoTurn});
        Vec3 line = shown - hand.pos;
        for (size_t i = 0; i < beam.size(); i++) {
            float t = static_cast<float>(i + 1) / static_cast<float>(beam.size());
            if (!beam[i].alive()) { beam[i].destroy(); beam[i] = ball(0.035f, color); }
            beam[i].setColor(color);
            beam[i].setPose({hand.pos + line * t, kNoTurn});
        }
        return target;
    }
} tagGunState;
struct TagBlastState { bool was = false; } tagBlastState;
struct AutoTagState { Every ready; } autoTagState;

// Speed Boost Gun. Aims like the other guns, but fires a burst of speed even at nothing.
struct BoostGunState {
    Object dot;
    bool held = false, clicked = false;
    Pose hand;
    Vec3 shown;
    void aim(Frame& f) {
        auto now = gunHand(f);
        clicked = now.trigger && !held;
        held = now.trigger;
        hand = now.hand;
        auto hit = now.grip && game::has(Need::Raycast) ? game::raycast(hand.pos, pointing(hand), 200) : std::nullopt;
        if (!hit) { dot.destroy(); return; }
        shown = dotPlace(f, dot, shown, *hit);
        if (!dot.alive()) { dot.destroy(); dot = ball(0.2f, kColors[0]); }
        dot.setPose({shown, kNoTurn});
    }
} boostGun;
void dropBoostGun() { boostGun.dot.destroy(); boostGun = {}; }
// Moves you so that your head ends up at `to`.
void goHead(Frame& f, Vec3 to) { go(f, f.pos + (to - f.head.pos)); }

struct Pearl { bool holding = false, flying = false; Vec3 at, vel, hand; double thrown = 0; Object ball; } pearl;
void enderPearl(Frame& f) {
    auto& p = pearl;
    if (f.in.leftGrab) {
        if (!p.holding || !p.ball.alive()) { p.ball.destroy(); p.ball = ball(0.09f, {0.1f, 0.55f, 0.5f}); p.vel = {}; p.hand = f.left.pos; }
        p.holding = true;
        p.flying = false;
        p.vel = p.vel + ((f.left.pos - p.hand) * (1 / f.dt) - p.vel) * std::min(1.0f, f.dt / 0.05f);
        p.hand = p.at = f.left.pos;
    } else if (p.holding) {
        p.holding = false;
        p.flying = true;
        p.vel = p.vel * 1.5f;
        p.thrown = f.time;
    }
    if (p.flying) {
        p.vel = p.vel - kUp * (kGravity * 0.6f * f.dt);
        Vec3 step = p.vel * f.dt, normal;
        auto hit = game::raycast(p.at, normalized(step), length(step) + 0.05f, &normal);
        p.at = p.at + step;
        if (hit) goHead(f, *hit + normal * 0.4f + kUp * 0.6f);
        if (hit || f.time - p.thrown > 8) { p.flying = false; p.ball.destroy(); }
    }
    p.ball.setPose({p.at, kNoTurn});
}

struct Portal { bool set = false; Vec3 at; std::array<Object, 14> ring; };
std::array<Portal, 2> portals;
bool insidePortal = false;  // you have to step out before one works again
void portalGun(Frame& f) {
    auto at = guns[kPortalGun].aim(f);
    bool left = guns[kPortalGun].otherClicked;
    if (at && (guns[kPortalGun].clicked || left)) {
        auto& p = portals[left];
        p.set = true;
        p.at = *at - pointing(guns[kPortalGun].hand) * 0.3f + kUp * 1.0f;
        insidePortal = true;
        for (auto& o : p.ring) if (!o.alive()) { o.destroy(); o = ball(0.12f, left ? kColors[0] : kColors[1]); }
    }
    for (auto& p : portals) {
        if (!p.set) continue;
        // Turned to face you, so it looks like a ring from anywhere
        Pose center{p.at, lookAlong(p.at - f.head.pos)};
        for (size_t i = 0; i < p.ring.size(); i++) {
            float a = static_cast<float>(i) * 2 * kPi / static_cast<float>(p.ring.size()) + static_cast<float>(clock_);
            p.ring[i].setPose(center * Pose{{std::cos(a) * 0.6f, std::sin(a) * 0.95f, 0}, kNoTurn});
        }
    }
    if (!portals[0].set || !portals[1].set) return;
    auto in = [&f](Portal const& p) { Vec3 d = f.head.pos - p.at; return std::hypot(d.x, d.z) < 0.5f && std::fabs(d.y) < 1; };
    bool one = in(portals[0]), two = in(portals[1]);
    if ((one || two) && !insidePortal) {
        Vec3 keep = f.vel;
        goHead(f, portals[one ? 1 : 0].at);
        f.vel = keep;
        insidePortal = true;
    } else if (!one && !two) insidePortal = false;
}
void dropPortals() {
    dropGun<kPortalGun>();
    for (auto& p : portals) { p.set = false; for (auto& o : p.ring) o.destroy(); }
}

bool noclipWanted = false;  // set again every frame by whichever mod wants it
Vec3 wall;                  // points into the last wall you touched
void wallWalk(Frame& f) {
    bool holding = false;
    for (bool left : {true, false}) {
        if (!(left ? f.in.leftGrab : f.in.rightGrab)) continue;
        holding = true;
        Vec3 reach = (left ? f.left : f.right).pos - f.head.pos, normal;
        if (game::raycast(f.head.pos, normalized(reach), length(reach) + 0.25f, &normal)) wall = normal * -1;
    }
    if (!holding) wall = {};
    else if (length(wall) > 0) push(f, (kUp + wall) * kGravity);
}

Vec3 torso(Frame& f) { return f.head.pos - kUp * 0.35f; }

// ---- Touching surfaces ----
struct Contact { bool now[2]{}, before[2]{}; Vec3 normal[2]{kUp, kUp}; double at = -1; } contacts;  // right, left
// What each hand touches in this frame and touched in the last, and which way that surface faces.
Contact& contact(Frame& f) {
    auto& c = contacts;
    if (c.at == f.time) return c;
    bool stale = f.time - c.at > 0.1;
    c.at = f.time;
    for (bool left : {false, true}) {
        bool touching = game::touching(left);
        c.before[left] = stale ? touching : c.now[left];
        c.now[left] = touching;
        if (!touching) continue;
        Vec3 reach = (left ? f.left : f.right).pos - f.head.pos, normal = kUp;
        c.normal[left] = game::raycast(f.head.pos, normalized(reach), length(reach) + 0.25f, &normal) ? normal : kUp;
    }
    return c;
}

// Moves you a little further each time a hand pushes off, without changing your speed.
int pullPower = 0;
constexpr float kPulls[]{0.05f, 0.1f, 0.2f, 0.4f};
void pull(Frame& f) {
    auto& c = contact(f);
    for (bool left : {false, true}) {
        if (!(left ? f.in.leftGrab : f.in.rightGrab) || c.now[left] || !c.before[left]) continue;
        Vec3 speed{f.vel.x, 0, f.vel.z}, along = normalized(speed - c.normal[left] * dot(speed, c.normal[left]));
        float fastest = game::has(Need::Jump) ? std::max(game::tune(Tune::MaxJumpSpeed), 1.0f) : 6.5f;
        float step = length(speed) / fastest * kPulls[pullPower] * 5;
        // Not into a wall
        if (auto hit = game::raycast(f.head.pos, along, step + 0.3f)) step = std::max(0.0f, length(*hit - f.head.pos) - 0.3f);
        f.pos = f.pos + along * step;
    }
}

bool alongWall = false, wallTrigger = false;
Vec3 wallSide;
void wallHelper(Frame& f) {
    auto& c = contact(f);
    bool touching = c.now[0] || c.now[1], released = !touching && (c.before[0] || c.before[1]);
    bool trigger = f.in.leftTrigger > 0.5f || f.in.rightTrigger > 0.5f;
    if (touching) wallSide = c.normal[c.now[1]];
    if (released && f.in.rightGrab) alongWall = true;
    else if (touching || !f.in.rightGrab) alongWall = false;
    bool boosted = trigger && (released || !wallTrigger);
    wallTrigger = trigger;
    if (!alongWall) return;
    if (float away = dot(f.vel, wallSide); away > 0) f.vel = f.vel - wallSide * away;
    if (boosted && f.vel.y > 0) f.vel.y = std::max(f.vel.y, std::min(f.vel.y * 1.5f, 8.0f));
}

void barkFly(Frame& f) {
    Vec3 want = flat(right(f.head.rot)) * f.in.leftStick.x + kUp * f.in.rightStick.y + flat(forward(f.head.rot)) * f.in.leftStick.y;
    f.vel = f.vel + (want * fly() - f.vel) * (1 - std::exp(-10 * f.dt));
    push(f, kUp * kGravity);
}

void stickyDrive(Frame& f) {
    Vec2 s = f.in.leftStick;
    Vec3 way = flat(forward(f.head.rot)) * s.y + flat(right(f.head.rot)) * s.x;
    if (length(way) < 0.1f) return;
    Vec3 step = way * (fly() * f.dt);
    f.vel = {};
    if (game::raycast(f.head.pos, normalized(step), length(step) + 0.3f)) return;  // a wall
    if (auto ground = game::raycast(f.head.pos + step, kUp * -1, 50)) f.pos = f.pos + (*ground + kUp * 0.75f - f.head.pos);
}

struct { bool on = false; double until = 0; Vec3 vel; } jump;
void longJump(Frame& f) {
    if (!f.in.a) { jump.on = false; return; }
    if (!jump.on) jump = {true, f.time + 0.5, f.vel};
    if (f.time < jump.until) f.vel = jump.vel;
    Vec3 step = Vec3{jump.vel.x, 0, jump.vel.z} * (0.6f * f.dt);
    if (!game::raycast(f.head.pos, normalized(step), length(step) + 0.3f)) f.pos = f.pos + step;
}

Object bomb, checkpoint;
Vec3 bombAt, checkpointAt;
void c4(Frame& f) {
    if (f.in.rightGrab) {
        if (!bomb.alive()) { bomb.destroy(); bomb = ball(0.2f, kColors[2]); }
        bombAt = f.right.pos;
        bomb.setPose({bombAt, kNoTurn});
    }
    if (!bomb.alive() || !f.pressed(&In::a)) return;
    f.vel = f.vel + normalized(torso(f) - bombAt) * 25;
    bomb.destroy();
}
void placeCheckpoint(Frame& f) {
    if (f.in.rightGrab) {
        if (!checkpoint.alive()) { checkpoint.destroy(); checkpoint = ball(0.2f, kColors[3]); }
        checkpointAt = f.right.pos;
        checkpoint.setPose({checkpointAt, kNoTurn});
    }
    if (checkpoint.alive() && f.pressed(&In::a)) goHead(f, checkpointAt);
}
struct Flagged { Object ball; Vec3 at; };
std::deque<Flagged> flags;
int flagPicked = 0;
void manyCheckpoints(Frame& f) {
    if (f.pressed(&In::rightGrab)) {
        if (flags.size() >= 12) { flags.front().ball.destroy(); flags.pop_front(); }
        flags.push_back({ball(0.2f, kColors[3]), f.right.pos});
        flags.back().ball.setPose({f.right.pos, kNoTurn});
        flagPicked = static_cast<int>(flags.size()) - 1;
    }
    if (flags.empty()) return;
    int count = static_cast<int>(flags.size());
    float x = f.in.leftStick.x, before = f.was.leftStick.x;
    if (std::fabs(x) > 0.6f && std::fabs(before) <= 0.6f) flagPicked = (flagPicked + (x > 0 ? 1 : -1) + count) % count;
    flagPicked = std::min(flagPicked, count - 1);
    for (int i = 0; i < count; i++) flags[static_cast<size_t>(i)].ball.setColor(kColors[i == flagPicked ? 0 : 3]);
    if (f.pressed(&In::a)) goHead(f, Vec3(flags[static_cast<size_t>(flagPicked)].at));
}
Pool dropped{12, 0};
void dropPlatform(Frame& f) {
    static Every ready;
    if (!f.pressed(&In::a) || !ready(0.4)) return;
    auto o = cube({1.5f, 0.1f, 1.5f}, platformColor(), true);
    o.setPose({f.head.pos - kUp * 1.05f, kNoTurn});
    dropped.add(std::move(o));
}

// ---- Moving your hands ----
// Changes where the game thinks your hands are, just before it moves you. Put back straight after.
struct Hands {
    Vec3 at[2], speed[2];  // right, left. The speed is compared to your head.
    Pose head;
    game::Input in;
    double time;
    float dt;
    Vec3 body() const { return head.pos - kUp * 0.35f; }
};
using HandStep = void (*)(Hands&);
std::vector<HandStep> handSteps;
struct { bool on[2]{}; Vec3 at[2], vel[2]; } thrown, flicked, frozen;
template <HandStep Run> void handsOn() { thrown = {}; flicked = {}; frozen = {}; handSteps.push_back(Run); }
template <HandStep Run> void handsOff() { std::erase(handSteps, Run); }
template <HandStep Run> Mod handMod(char const* name, int group = 0) {
    // The tick does nothing: the work is done before the game moves you
    return toggle(name, Need::Hands, nullptr, handsOff<Run>, handsOn<Run>, group);
}
float turned(Hands& h, double speed) { return static_cast<float>(std::fmod(h.time * speed, 2 * static_cast<double>(kPi))); }
template <int Sideways, int Upwards> void stretch(Hands& h) {
    float longer = kArms[armLength];
    for (auto& p : h.at) {
        Vec3 d = p - h.head.pos;
        float s = Sideways ? longer : 1;
        p = h.head.pos + Vec3{d.x * s, d.y * (Upwards ? longer : 1), d.z * s};
    }
}
void autoWalk(Hands& h) {
    Vec2 s = h.in.leftStick;
    if (std::fabs(s.x) < 0.05f && std::fabs(s.y) < 0.05f) return;
    Vec3 ahead = flat(forward(h.head.rot)), side = flat(right(h.head.rot));
    float a = turned(h, 9);
    for (bool left : {false, true}) {
        float swing = std::sin(a) * (left ? 0.45f : -0.45f), lift = std::cos(a) * (left ? 0.2f : -0.2f);
        h.at[left] = h.body() + ahead * (swing * s.y) + side * (swing * s.x + (left ? -0.2f : 0.2f)) + kUp * (lift - 0.3f);
    }
}
void funnyRun(Hands& h) {
    if (!h.in.rightGrab) return;
    Vec3 ahead = flat(forward(h.head.rot)), side = flat(right(h.head.rot));
    for (bool left : {false, true}) {
        float a = turned(h, 30) + (left ? kPi : 0);
        h.at[left] = h.head.pos + ahead * (std::cos(a) / 10) + side * (left ? -0.05f : 0.05f) - kUp * (0.5f + std::sin(a) / 7);
    }
}
template <bool Both> void climb(Hands& h) {
    if (!h.in.rightGrab) return;
    float a = turned(h, 24), wide = 0.4f + std::cos(a) * 0.4f;
    for (bool left : {false, true}) {
        if (left && !Both) continue;
        h.at[left] = h.head.pos + right(h.head.rot) * (left ? -wide : wide) + rotate(h.head.rot, {0, std::sin(a) * 0.6f, 0.75f});
    }
}
void flickJump(Hands& h) { if (h.in.a) h.at[0] = h.at[0] - kUp * 1.5f; }
void flipHands(Hands& h) { std::swap(h.at[0], h.at[1]); }
template <bool Left> void freezeHand(Hands& h) {  // stays where it was compared to your head
    if (!frozen.on[Left]) { frozen.on[Left] = true; frozen.at[Left] = h.at[Left] - h.head.pos; }
    h.at[Left] = h.head.pos + frozen.at[Left];
}
void throwHands(Hands& h) {
    for (bool left : {false, true}) {
        if (!(left ? h.in.x : h.in.a)) { thrown.on[left] = false; continue; }
        if (!thrown.on[left]) { thrown.on[left] = true; thrown.at[left] = h.at[left]; thrown.vel[left] = h.speed[left]; }
        thrown.vel[left] = thrown.vel[left] - kUp * (kGravity * h.dt);
        thrown.at[left] = thrown.at[left] + thrown.vel[left] * h.dt;
        h.at[left] = thrown.at[left];
    }
}
void flickHands(Hands& h) {  // like a controller that lost tracking: it flies on the way it was going
    for (bool left : {false, true}) {
        if (!(left ? h.in.x : h.in.a)) { flicked.on[left] = false; continue; }
        if (!flicked.on[left]) { flicked.on[left] = true; flicked.at[left] = h.at[left] - h.head.pos; flicked.vel[left] = h.speed[left]; }
        flicked.at[left] = flicked.at[left] + flicked.vel[left] * h.dt;
        h.at[left] = h.head.pos + flicked.at[left];
    }
}
void stickArms(Hands& h) {
    for (bool left : {false, true})
        if (auto hand = game::hand(left)) h.at[left] = h.at[left] + forward(hand->rot) * (kArms[armLength] - 1);
}
void tinyHands(Hands& h) { for (auto& p : h.at) p = h.head.pos + (p - h.head.pos) * 0.65f; }
void giantHands(Hands& h) { for (auto& p : h.at) p = h.head.pos + (p - h.head.pos) * 1.45f; }
void wideHands(Hands& h) {
    for (bool left : {false, true}) h.at[left] = h.at[left] + right(h.head.rot) * (left ? -0.22f : 0.22f);
}
void crossedHands(Hands& h) {
    Vec3 side = right(h.head.rot);
    for (bool left : {false, true}) {
        Vec3 off = h.at[left] - h.head.pos;
        h.at[left] = h.head.pos + off - side * (2 * dot(off, side));
    }
}
void highHands(Hands& h) { for (auto& p : h.at) p = p + kUp * 0.28f; }
void lowHands(Hands& h) { for (auto& p : h.at) p = p - kUp * 0.32f; }
void orbitHands(Hands& h) {
    if (!h.in.rightGrab) return;
    float a = turned(h, 4.0), c = std::cos(a), s = std::sin(a);
    Vec3 side = right(h.head.rot), ahead = forward(h.head.rot);
    for (bool left : {false, true}) {
        Vec3 off = h.at[left] - h.head.pos;
        float x = dot(off, side), z = dot(off, ahead);
        h.at[left] = h.head.pos + side * (x * c - z * s) + ahead * (x * s + z * c) + kUp * off.y;
    }
}
void waveHands(Hands& h) {
    if (!h.in.rightGrab) return;
    float w = std::sin(static_cast<float>(h.time) * 8) * 0.2f;
    h.at[0] = h.at[0] + kUp * w;
    h.at[1] = h.at[1] - kUp * w;
}
int timerSpeed = 3;
constexpr float kTimers[]{0.1f, 0.5f, 0.75f, 1.25f, 1.5f, 2};
float extended = 0;
void extenders(Frame& f) {
    extended = std::clamp(extended + (f.in.rightTrigger > 0.5f ? -f.dt : f.dt), 0.0f, 1.0f);
    game::setArmLength(1 + (kArms[armLength] - 1) * extended);
}

// Where you'd land if you let go now
std::array<Object, 24> path;
void trajectory(Frame& f) {
    Vec3 at = f.head.pos - kUp * 0.4f, v = f.vel;
    bool landed = length(v) < 1.5f;
    for (auto& o : path) {
        if (landed) { o.destroy(); continue; }
        Vec3 step = v * 0.07f;
        auto hit = game::raycast(at, normalized(step), length(step));
        at = hit ? *hit : at + step;
        v = v - kUp * (kGravity * 0.07f);
        landed = hit.has_value();
        if (!o.alive()) { o.destroy(); o = ball(0.05f, kColors[4]); }
        o.setPose({at, kNoTurn});
    }
}

// ---- Building ----
// Pieces go in front of you, facing the way you look, with their base at chest height minus a metre.
struct Site { Pose at; Color color; };
Site site(Frame& f, float ahead) {
    Vec3 d = flat(forward(f.head.rot));
    return {{f.head.pos + d * ahead - kUp, yaw(std::atan2(d.x, d.z))}, kColors[buildColor]};
}
void piece(Site const& s, Shape shape, Vec3 offset, Vec3 size, Quat rot = {}) {
    auto o = Object::shape(shape, size, s.color, true);
    o.setPose(s.at * Pose{offset, rot});
    builds.add(std::move(o));
}
Quat tilt(float radians) { return {std::sin(radians / 2), 0, 0, std::cos(radians / 2)}; }
void draw(Frame& f, Color c) {
    static Every ready;
    if (f.in.rightTrigger < 0.5f || !ready(0.03)) return;
    auto o = ball(std::array{0.015f, 0.03f, 0.06f}[static_cast<size_t>(drawSize)], c);
    o.setPose({f.right.pos, kNoTurn});
    drawing.add(std::move(o));
}

// ---- Effects ----
bool rainbowTrails = false;
float seconds() { return static_cast<float>(clock_); }
Vec3 around(float angle, float radius, float y) { return {std::cos(angle) * radius, y, std::sin(angle) * radius}; }
template <bool Left> void trail(Frame& f) {
    static Every ready;
    if (!ready(0.04)) return;
    auto o = ball(0.035f, rainbowTrails ? rainbow(seconds() * 0.4f) : kColors[Left ? 1 : 0]);
    o.setPose({Left ? f.left.pos : f.right.pos, kNoTurn});
    trails.add(std::move(o));
}
Props<12> halo, bodyRing;
Props<4> orbit;
Props<5> crown;
Props<2> handCubes, lasers;
Props<8> wings, fireflies;
Props<6> tail;
Props<1> companion;
Props<2> devilHorns, glowingEyes, parrot;
Props<4> heartOrbs, scarf;
Props<8> footRing;
Props<3> orbGroup;

// ---- HUD ----
Object hudText;
bool hudSpeed, hudHeight, hudFps, hudClock, hudLobby, hudTravel, hudCompass, hudTimer, hudCoords, hudPlaytime,
    hudFrames, hudFrameTime, hudAverage, hudMemory, hudAngle, hudKmh, hudVel, hudTop, hudHand;
float topSpeed = 0, handSpeed = 0;
struct { double start = -1; long frames = 0; } session;
double timerStart = 0;
float travelled = 0, fps = 72;
template <bool* Flag> void setFlag() { *Flag = true; }
template <bool* Flag> void clearFlag() { *Flag = false; }
long memoryUsed() {
    std::ifstream in("/proc/self/status");
    for (std::string word; in >> word;)
        if (long kb = 0; word == "VmRSS:" && in >> kb) return kb / 1024;
    return 0;
}
void hud(Frame& f) {
    if (menuSettings.streamerMode) { hudText.destroy(); return; }  // keep overlays out of the stream
    static Every ready;
    static int shown = 0;
    int lines = hudSpeed + hudHeight + hudFps + hudClock + hudLobby + hudTravel + hudCompass + hudTimer + hudCoords + hudPlaytime +
                hudFrames + hudFrameTime + hudAverage + hudMemory + hudAngle + hudKmh + hudVel + hudTop + hudHand;
    if (!lines) { hudText.destroy(); return; }
    float height = std::max(0.06f, 0.022f * static_cast<float>(lines));  // grows, so the text stays readable
    if (!hudText.alive() || lines != shown) { hudText.destroy(); hudText = Object::text({0.3f, height}, {1, 0.75f, 0.49f}); ready.last = -1; }
    shown = lines;
    // Floats above the right wrist, facing you
    Vec3 at = f.right.pos + kUp * (0.06f + height / 2);
    hudText.setPose({at, lookAlong(at - f.head.pos)});
    if (hudTop) topSpeed = std::max(topSpeed, length(f.vel));
    {
        static Vec3 lastLeft, lastRight;
        static double lastSample = -1;
        if (hudHand) {
            if (lastSample >= 0 && f.time > lastSample) {
                float span = static_cast<float>(f.time - lastSample);
                handSpeed = (length(f.left.pos - lastLeft) + length(f.right.pos - lastRight)) * 0.5f / span;
            }
            lastLeft = f.left.pos;
            lastRight = f.right.pos;
            lastSample = f.time;
        } else {
            lastSample = -1;
        }
    }
    if (!ready(0.2)) return;
    std::string s;
    auto line = [&s](char const* format, auto... v) {
        char b[64];
        std::snprintf(b, sizeof b, format, v...);
        s += s.empty() ? "" : "\n";
        s += b;
    };
    if (hudSpeed) line("%.1f m/s", length(f.vel));
    if (hudHeight) line(tr("Height %.1f m").c_str(), f.pos.y);
    if (hudFps) line("%.0f FPS", fps);
    if (hudClock) {
        std::time_t t = std::time(nullptr);
        auto* now = std::localtime(&t);
        line("%02d:%02d", now->tm_hour, now->tm_min);
    }
    if (hudLobby) line("%s", tr(lobbyText(classifyLobby(game::lobbyInfo()))).c_str());
    if (hudTravel) line(tr("Travelled %.0f m").c_str(), travelled);
    if (hudCompass) {
        static char const* names[]{"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
        int i = static_cast<int>(std::lround(yawOf(f.head.rot) / (kPi / 4)) + 8) % 8;
        line(tr("Facing %s").c_str(), tr(names[i]).c_str());
    }
    if (hudAngle) {
        Vec3 d = forward(f.head.rot);
        line(tr("Angle %.0f, %.0f").c_str(), yawOf(f.head.rot) * 180 / kPi, std::asin(std::clamp(d.y, -1.0f, 1.0f)) * 180 / kPi);
    }
    if (hudTimer) { int t = static_cast<int>(clock_ - timerStart); line("%d:%02d", t / 60, t % 60); }
    if (hudCoords) line("%.1f, %.1f, %.1f", f.pos.x, f.pos.y, f.pos.z);
    int played = static_cast<int>(clock_ - session.start);
    if (hudPlaytime) line(tr("Played %d:%02d:%02d").c_str(), played / 3600, played / 60 % 60, played % 60);
    if (hudFrames) line(tr("Frame %ld").c_str(), session.frames);
    if (hudFrameTime) line("%.1f ms", 1000 / fps);
    if (hudAverage) line(tr("Average %.0f FPS").c_str(), static_cast<double>(session.frames) / std::max(1.0, clock_ - session.start));
    if (hudMemory) line(tr("Memory %ld MB").c_str(), memoryUsed());
    if (hudKmh) line("%.1f km/h", length(f.vel) * 3.6);
    if (hudVel) line("%.1f, %.1f, %.1f m/s", f.vel.x, f.vel.y, f.vel.z);
    if (hudTop) line(tr("Top %.1f m/s").c_str(), topSpeed);
    if (hudHand) line(tr("Hands %.1f m/s").c_str(), handSpeed);
    hudText.setText(s);
}

// ---- Enabled mods on screen ----
// Like ii's list: top left of your view, longest name first.
Object listText;
std::string listShown;
void enabledList(Frame& f) {
    if (menuSettings.streamerMode) { listText.destroy(); listShown.clear(); return; }
    constexpr size_t kMost = 18;
    constexpr float kLine = 0.02f, kWidth = 0.4f;
    std::vector<std::string> names;
    if (menuSettings.showList)
        for (auto& c : categories())
            if (!c.alwaysAllowed)
                for (auto& m : c.mods)
                    if (m.running) names.push_back(tr(m.name));
    std::stable_sort(names.begin(), names.end(), [](auto& a, auto& b) { return a.size() > b.size(); });
    if (names.size() > kMost) {
        std::string more = "+" + std::to_string(names.size() - kMost + 1) + " more";
        names.resize(kMost - 1);
        names.push_back(more);
    }
    float height = kLine * static_cast<float>(names.size());
    std::string text;
    for (auto& n : names) text += (text.empty() ? "" : "\n") + n;
    if (text != listShown || (!text.empty() && !listText.alive())) {
        listText.destroy();
        listShown = text;
        if (text.empty()) return;
        listText = Object::text({kWidth, height}, {1, 1, 1}, true);
        listText.setText(text);
    }
    if (text.empty()) return;
    auto const& theme = menu::kThemes[static_cast<size_t>(menuSettings.theme)];
    listText.setColor(menuSettings.rainbow ? rainbow(seconds() * 0.15f) : theme.panelA);
    listText.setPose(f.head * Pose{{-0.32f + kWidth / 2, 0.24f - height / 2, 0.8f}, kNoTurn});
}

// ---- ESP lines ----
// Each pool keeps its objects between frames and only hides unused ones, so no garbage piles up.
struct LinePool {
    std::vector<Object> items;
    size_t used = 0;
    void begin() { used = 0; }
    void add(Vec3 a, Vec3 b, float thick, Color c) {
        Vec3 d = b - a;
        float len = length(d);
        if (len < 0.01f) return;
        if (used >= items.size()) items.push_back(cube({thick, thick, 1}, c));
        items[used].setSize({thick, thick, len});
        items[used].setColor(c);
        items[used].setPose({a + d * 0.5f, lookAlong(d)});
        items[used].setVisible(true);
        used++;
    }
    void end() { for (size_t i = used; i < items.size(); i++) items[i].setVisible(false); }
    void clear() { for (auto& o : items) o.destroy(); items.clear(); used = 0; }
};
LinePool boneLines, tracerLines, boxLines;
int espColorSel = 0, espThickness = 1;
bool rainbowBones = false;
constexpr float kEspThick[]{0.008f, 0.016f, 0.03f};
constexpr Color kEspColors[]{{0.1f, 0.9f, 1}, {1, 0.15f, 0.15f}, {0.3f, 1, 0.3f}, {0.75f, 0.35f, 1}, {1, 1, 1}, {1, 0.55f, 0.1f}};
Color espColor() { return rainbowBones ? rainbow(seconds() * 0.15f) : kEspColors[espColorSel]; }
std::vector<char const*> espColorNames() { return {"Cyan", "Red", "Lime", "Purple", "White", "Orange"}; }
std::vector<game::PlayerBones> const& otherBones() {
    static std::vector<game::PlayerBones> list;
    static double at = -1;
    if (at != clock_) { at = clock_; list = game::playerBones(); }
    return list;
}
void boneEsp(Frame&) {
    boneLines.begin();
    float thick = kEspThick[espThickness];
    Color c = espColor();
    for (auto const& b : otherBones()) {
        boneLines.add(b.root, b.head, thick, c);
        boneLines.add(b.head, b.left, thick, c);
        boneLines.add(b.head, b.right, thick, c);
        boneLines.add(b.root, b.left, thick, c);
        boneLines.add(b.root, b.right, thick, c);
    }
    boneLines.end();
}
void tracerEsp(Frame& f) {
    tracerLines.begin();
    float thick = std::max(0.006f, kEspThick[espThickness] * 0.6f);
    Color c = espColor();
    Vec3 eye = f.head.pos + rotate(f.head.rot, {0, -0.32f, 0.35f});
    for (auto const& b : otherBones()) tracerLines.add(eye, b.head, thick, c);
    tracerLines.end();
}
void boxEsp(Frame& f) {
    boxLines.begin();
    float thick = std::max(0.007f, kEspThick[espThickness] * 0.7f);
    Color c = espColor();
    for (auto const& b : otherBones()) {
        Quat turn = yaw(yawOf(f.head.rot));
        float w = 0.34f, low = b.root.y - 0.55f, high = b.head.y + 0.22f;
        Vec3 corners[4];
        for (int i = 0; i < 4; i++) {
            float sx = (i == 0 || i == 3) ? -w : w, sz = (i < 2) ? -w : w;
            corners[i] = Vec3{b.root.x, 0, b.root.z} + rotate(turn, {sx, 0, sz});
        }
        for (int i = 0; i < 4; i++) {
            boxLines.add({corners[i].x, low, corners[i].z}, {corners[i].x, high, corners[i].z}, thick, c);
            Vec3 next = corners[(i + 1) % 4];
            boxLines.add({corners[i].x, high, corners[i].z}, {next.x, high, next.z}, thick, c);
            boxLines.add({corners[i].x, low, corners[i].z}, {next.x, low, next.z}, thick, c);
        }
    }
    boxLines.end();
}
void clearEsp() { boneLines.clear(); tracerLines.clear(); boxLines.clear(); }

// ---- Info ESP ----
// Platform (Steam or Meta) and FPS above every other player, drawn over walls with the menu's font.
// It uses the same UI panel as the ImGui Menu, with depth testing turned off.
game::Panel infoPanel;
game::PanelMesh infoMesh;
bool infoPanelFailed = false;
std::vector<game::PlayerInfo> const& otherInfos() {
    static std::vector<game::PlayerInfo> list;
    static double at = -1;
    if (at != clock_) { at = clock_; list = game::playerInfos(); }
    return list;
}
void infoEsp(Frame& f) {
    if (!game::has(game::Need::Panel)) return;  // no UI panel in this game build
    if (!infoPanel.alive() && !infoPanelFailed) {
        auto const& pic = imgui_menu::letters();
        if (!pic.pixels || pic.width <= 0 || !infoPanel.create(pic.pixels, pic.width, pic.height, true)) {
            infoPanelFailed = true;
            LOGE("couldn't make the Info ESP labels");
            return;
        }
        infoPanel.setPose({{0, 0, 0}, {}}, 1);  // the labels are already in world space
    }
    if (!infoPanel.alive()) return;
    std::vector<imgui_menu::Label> labels;
    for (auto const& p : otherInfos()) {
        Color c = p.platform == "Steam" ? Color{0.55f, 0.8f, 1.0f, 1}
                : p.platform == "Meta" ? Color{0.35f, 0.65f, 1.0f, 1} : Color{0.9f, 0.9f, 0.9f, 1};
        std::string who = p.platform.empty() ? "?" : p.platform;
        std::string fps = p.fps >= 0 ? std::to_string(p.fps) : "?";
        labels.push_back({{p.at.x, p.at.y + 0.12f, p.at.z}, who + "  " + fps + " FPS", c});
    }
    if (labels.empty()) {
        infoPanel.setVisible(false);
        return;
    }
    imgui_menu::labelMesh(infoMesh, labels, f.head.pos);
    infoPanel.setMesh(infoMesh);
    infoPanel.setVisible(true);
}
void clearInfoEsp() {
    if (infoPanel.alive()) infoPanel.setVisible(false);
}

// ---- Spider swing ----
// Holds you on a rope around the point the web hit. The game still moves you; this only keeps the
// rope length and pushes you along the swing, so the arc is real physics (gravity + rope constraint).
struct Web { bool on = false; Vec3 anchor; float rope = 0; std::array<Object, 12> strands; };
std::array<Web, 2> webs;  // right, left
int swingPower = 1;
constexpr float kSwingPush[]{8, 13, 18};
template <int I>
void spiderSwing(Frame& f) {
    auto& w = webs[I];
    Pose hand = I == 0 ? f.right : f.left;
    bool held = I == 0 ? f.in.rightTrigger > 0.5f : f.in.leftTrigger > 0.5f;
    if (!held) {
        if (w.on) for (auto& o : w.strands) o.destroy();
        w.on = false;
        return;
    }
    if (!w.on) {
        auto hit = game::raycast(hand.pos, pointing(hand), 45);
        if (!hit) return;
        w.on = true;
        w.anchor = *hit;
        w.rope = std::clamp(length(w.anchor - f.pos), 2.5f, 38.0f);
        for (auto& o : w.strands) o = cube({0.012f, 0.012f, 2}, {0.95f, 0.95f, 0.98f});
        f.vel = f.vel + normalized(w.anchor - hand.pos) * 4.0f;  // small pull on the first grab
    }
    Vec3 to = w.anchor - f.pos;
    float dist = length(to);
    if (dist > 0.01f) {
        Vec3 n = to * (1.0f / dist);
        if (dist > w.rope) {
            f.pos = f.pos + n * (dist - w.rope);  // rope is taut: stay on the sphere around the anchor
            float outward = -dot(f.vel, n);       // speed away from the anchor
            if (outward > 0) f.vel = f.vel + n * outward;  // remove it, keep the tangential swing
        }
        Vec3 dir = pointing(hand);
        if (length(flat(dir)) < 0.1f) dir = forward(f.head.rot);
        Vec3 tangent = dir - n * dot(dir, n);
        if (length(tangent) > 0.05f) push(f, normalized(tangent) * kSwingPush[swingPower]);
        if (std::fabs(f.in.leftStick.x) > 0.3f) {
            Vec3 side = right(f.head.rot) * f.in.leftStick.x;
            Vec3 sideTan = side - n * dot(side, n);
            if (length(sideTan) > 0.05f) push(f, normalized(sideTan) * 6.0f);
        }
    }
    Vec3 span = w.anchor - hand.pos, sideVec = normalized(cross(span, kUp));
    if (length(sideVec) < 0.01f) sideVec = right(f.head.rot);
    for (size_t i = 0; i < w.strands.size(); i++) {
        float t0 = static_cast<float>(i) / static_cast<float>(w.strands.size());
        float t1 = static_cast<float>(i + 1) / static_cast<float>(w.strands.size());
        float wob = std::sin(seconds() * 4 + t0 * 6) * 0.015f;
        Vec3 a = hand.pos + span * t0 + sideVec * wob, b = hand.pos + span * t1 + sideVec * wob;
        w.strands[i].setSize({0.012f, 0.012f, length(b - a)});
        w.strands[i].setPose({a + (b - a) * 0.5f, lookAlong(b - a)});
    }
}
template <int I> void dropWeb() { for (auto& o : webs[I].strands) o.destroy(); webs[I].on = false; }

// ---- Graphics presets ----
struct GfxSaved { float lod = 1, tex = 0, aa = 0, view = 500; bool valid = false; };
GfxSaved gfxSaved;
void applyGfx(float lod, float tex, float aa, float view) {
    if (!gfxSaved.valid) gfxSaved = {game::quality(Quality::Lod), game::quality(Quality::TextureLimit), game::quality(Quality::AntiAliasing), game::viewDistance(), true};
    game::setQuality(Quality::Lod, lod);
    game::setQuality(Quality::TextureLimit, tex);
    game::setQuality(Quality::AntiAliasing, aa);
    game::setViewDistance(view);
}
void restoreGfx() {
    if (!gfxSaved.valid) return;
    game::setQuality(Quality::Lod, gfxSaved.lod);
    game::setQuality(Quality::TextureLimit, gfxSaved.tex);
    game::setQuality(Quality::AntiAliasing, gfxSaved.aa);
    game::setViewDistance(gfxSaved.view);
    gfxSaved.valid = false;
}
float oldFov = 0;
bool fovSaved = false;
void setFovOffset(float delta) {
    if (!fovSaved && game::fieldOfView() > 0) { oldFov = game::fieldOfView(); fovSaved = true; }
    if (oldFov > 0) game::setFieldOfView(std::clamp(oldFov + delta, 40.0f, 120.0f));
}
void restoreFov() {
    if (fovSaved && oldFov > 0) game::setFieldOfView(oldFov);
    fovSaved = false;
}

// ---- The list ----
Mod action(char const* n, Need need, void (*run)(Frame&)) { return {n, K::Action, need, run, nullptr, nullptr, 0, nullptr, {}, false}; }
Mod choice(char const* n, int* v, std::vector<char const*> o, Need need = Need::None, void (*run)(Frame&) = nullptr) {
    return {n, K::Choice, need, run, nullptr, nullptr, 0, v, std::move(o), false};
}
template <bool* Flag> Mod flag(char const* n, Need need = Need::None, int group = 0) {
    return toggle(n, need, nullptr, clearFlag<Flag>, setFlag<Flag>, group);
}
enum Group { kNoGroup, kGravityGroup, kTime, kSlide, kRain, kFog, kSound, kTurn, kHands, kCap, kCase, kScale, kStretch, kAutoHands, kGraphics, kFov, kDayCycle };
void stormOn() { game::setRain(true); }
void stormOff() {
    bool rainRunning = false;
    for (auto& c : categories())
        for (auto& m : c.mods)
            if (m.running && m.name == "Rain") rainRunning = true;
    if (rainRunning) game::setRain(true);
    else game::resetWeather();
    game::resetFog();
}

std::vector<Category> build() {
    std::vector<Category> all;

    all.push_back({"Fly", {
        toggle("Fly [A]", Need::Move, [](Frame& f) { if (f.in.a) glide(f, forward(f.head.rot), fly()); }),
        toggle("Trigger Fly [RT]", Need::Move, [](Frame& f) { if (f.in.rightTrigger > 0.5f) glide(f, forward(f.head.rot), fly()); }),
        toggle("Joystick Fly [LS]", Need::Move, [](Frame& f) {
            Vec2 s = f.in.leftStick;
            if (std::fabs(s.x) < 0.3f && std::fabs(s.y) < 0.3f) return;
            glide(f, forward(f.head.rot) * s.y + right(f.head.rot) * s.x, fly());
        }),
        toggle("Hand Fly [RG]", Need::Move, [](Frame& f) { if (f.in.rightGrab) glide(f, pointing(f.right), fly()); }),
        toggle("Superman [Both Grips]", Need::Move, [](Frame& f) {
            Vec3 d = (f.left.pos + f.right.pos) * 0.5f - f.head.pos;
            if (f.in.leftGrab && f.in.rightGrab) glide(f, normalized(d), fly() * 1.5f);
        }),
        toggle("Slingshot Fly [A]", Need::Move, [](Frame& f) { if (f.in.a) push(f, forward(f.head.rot) * (fly() * 2)); }),
        toggle("Iron Man [X / A]", Need::Move, [](Frame& f) {
            if (f.in.x) push(f, right(f.left.rot) * -fly());
            if (f.in.a) push(f, right(f.right.rot) * fly());
        }),
        toggle("Jetpack [LT]", Need::Move, [](Frame& f) { if (f.in.leftTrigger > 0.1f) push(f, kUp * (22 * f.in.leftTrigger)); }),
        toggle("Bird Fly [Flap]", Need::Move, [](Frame& f) {
            static float last = 0;
            float y = (f.left.pos.y + f.right.pos.y) / 2 - f.head.pos.y;
            float down = (last - y) / f.dt;
            last = y;
            if (down > 1 && down < 15) push(f, kUp * (down * 14) + flat(forward(f.head.rot)) * (down * 5));
        }),
        toggle("Up and Down [LT / RT]", Need::Move, [](Frame& f) {
            float d = f.in.rightTrigger - f.in.leftTrigger;
            if (std::fabs(d) > 0.2f) glide(f, kUp, d * fly());
        }),
        toggle("Hover [Hold B]", Need::Move, [](Frame& f) { if (f.in.b) f.vel = {}; push(f, kUp * (f.in.b ? kGravity : 0)); }),
        toggle("Velocity Fly [A]", Need::Move, [](Frame& f) { if (f.in.a) push(f, forward(f.head.rot) * 40); }),
        toggle("Right & Left Fly [RT / LT]", Need::Move, [](Frame& f) {
            float d = f.in.rightTrigger - f.in.leftTrigger;
            if (std::fabs(d) > 0.2f) glide(f, right(f.head.rot), d * fly());
        }),
        toggle("Forward & Backward Fly [RT / LT]", Need::Move, [](Frame& f) {
            float d = f.in.rightTrigger - f.in.leftTrigger;
            if (std::fabs(d) > 0.2f) glide(f, forward(f.head.rot), d * fly());
        }),
        toggle("Fly Towards Gun [RG + RT]", Need::Raycast, [](Frame& f) {
            auto at = guns[kFlyGun].aim(f);
            if (at && guns[kFlyGun].held && length(*at - f.head.pos) > 1) glide(f, normalized(*at - f.head.pos), fly());
        }, dropGun<kFlyGun>),
        toggle("Noclip Fly [A]", Need::Noclip, [](Frame& f) {
            if (!f.in.a) return;
            noclipWanted = true;
            glide(f, forward(f.head.rot), fly());
        }),
        toggle("Dash Fly [A]", Need::Move, [](Frame& f) { if (f.in.a) f.vel = forward(f.head.rot) * 8; }),
        toggle("Bark Fly [Sticks]", Need::Move, barkFly),
        toggle("Slingshot Bark Fly [Sticks]", Need::Move, [](Frame& f) {
            for (float v : {f.in.leftStick.x, f.in.leftStick.y, f.in.rightStick.x, f.in.rightStick.y})
                if (std::fabs(v) > 0.3f) return barkFly(f);
        }),
        toggle("Zero Gravity Slingshot Fly [A]", Need::Move, [](Frame& f) { if (f.in.a) push(f, kUp * kGravity + forward(f.head.rot) * fly()); }),

        toggle("Left Hand Fly [LG]", Need::Move, [](Frame& f) { if (f.in.leftGrab) glide(f, pointing(f.left), fly()); }),
        toggle("Afterburner Fly [LG + RT]", Need::Move, [](Frame& f) {
            if (f.in.rightTrigger > 0.5f) glide(f, forward(f.head.rot), fly() * (f.in.leftGrab ? 2.0f : 1));
        }),
        toggle("Rocket Fly [A]", Need::Move, [](Frame& f) {
            if (!f.in.a) return;
            push(f, kUp * kGravity);
            push(f, forward(f.head.rot) * 34);
            if (float s = length(f.vel); s > 65) f.vel = normalized(f.vel) * 65;
        }),
        toggle("Spiral Fly [A]", Need::Move, [](Frame& f) {
            if (!f.in.a) return;
            float t = seconds() * 7;
            Vec3 dir = normalized(forward(f.head.rot) + right(f.head.rot) * (std::sin(t) * 0.55f) + kUp * (std::cos(t) * 0.55f));
            glide(f, dir, fly());
        }),
        toggle("Hover Glide [B]", Need::Move, [](Frame& f) {
            if (!f.in.b) return;
            push(f, kUp * kGravity);
            push(f, flat(forward(f.head.rot)) * 12);
        }),
        toggle("Backward Fly [Hold B]", Need::Move, [](Frame& f) { if (f.in.b) glide(f, forward(f.head.rot) * -1, fly() * 0.8f); }),
        choice("Fly Speed", &flySpeed, {"Slow", "Normal", "Fast", "Insane"}),
    }});

    all.push_back({"Speed", {
        flag<&speedBoost>("Speed Boost", Need::Jump),
        flag<&gripBoost>("Grip Speed Boost [RG]", Need::Jump),
        choice("Boost Strength", &boost, {"Light", "Normal", "Strong", "Insane"}),
        toggle("Speed Boost Gun [RG + RT]", Need::Move, [](Frame& f) {
            boostGun.aim(f);
            if (!boostGun.clicked) return;
            Vec3 dir = pointing(boostGun.hand);
            float d = length(dir);
            if (d < 1e-4f) return;
            f.vel = f.vel + dir * (kBoosts[boost][0] * 2.2f / d) + kUp * 3;
            game::vibrate(menuSettings.gunLeft, 1, 0.12f);
        }, dropBoostGun),
        toggle("Momentum Boost [A]", Need::Move, [](Frame& f) {
            if (!f.pressed(&In::a)) return;
            float speed = length(f.vel), most = 35;
            if (speed < 1 || speed >= most) return;
            f.vel = f.vel * (std::min(speed * 1.5f, most) / speed);
            game::vibrate(false, 0.6f, 0.08f);
        }),
        flag<&uncapped>("Uncap Max Velocity", Need::Jump, kCap),
        flag<&alwaysMax>("Always Max Velocity", Need::Jump, kCap),
        flag<&noJumps>("PBBV Walk", Need::Jump, kCap),
        toggle("Funny Movement", Need::Move, [](Frame& f) { if (length(f.vel) < 60) f.vel = f.vel * (1 + f.dt); }),
        toggle("Dynamic Strafe", Need::Touch, [](Frame& f) {
            Vec3 d = flat(forward(f.head.rot)), now{f.vel.x, 0, f.vel.z};
            if (length(d) == 0 || game::touching(true) || game::touching(false)) return;
            Vec3 turned = normalized(now + d * (length(now) * 6 * f.dt)) * length(now);
            f.vel = {turned.x, f.vel.y, turned.z};
        }),
        toggle("Dash [A]", Need::Move, [](Frame& f) { if (f.pressed(&In::a)) f.vel = f.vel + forward(f.head.rot) * fly(); }),
        toggle("Dash Back [X]", Need::Move, [](Frame& f) { if (f.pressed(&In::x)) f.vel = f.vel - forward(f.head.rot) * fly(); }),
        toggle("Dash Up [B]", Need::Move, [](Frame& f) { if (f.pressed(&In::b)) f.vel.y = std::max(f.vel.y, 0.0f) + 8; }),
        action("Super Launch", Need::Move, [](Frame& f) { f.vel = f.vel + kUp * 22; }),
        toggle("Auto Run", Need::Move, [](Frame& f) {
            Vec3 d = flat(forward(f.head.rot));
            if (dot(f.vel, d) < 6) push(f, d * 25);
        }),
        toggle("Drive [LS]", Need::Move, [](Frame& f) {
            Vec3 d = flat(forward(f.head.rot)) * f.in.leftStick.y + flat(right(f.head.rot)) * f.in.leftStick.x;
            if (length(d) > 0.2f) f.vel = {d.x * fly(), f.vel.y, d.z * fly()};
        }),
        toggle("Strafe", Need::Move, [](Frame& f) {
            Vec3 d = flat(forward(f.head.rot)) * length({f.vel.x, 0, f.vel.z});
            if (length(d) > 0) f.vel = {d.x, f.vel.y, d.z};  // nothing to follow when you look straight up
        }),
        toggle("Bunny Hop", Need::Touch, [](Frame& f) {
            static Every ready;
            if ((game::touching(true) || game::touching(false)) && ready(0.35)) f.vel.y = 6;
        }),
        toggle("Bouncy Hands", Need::Touch, [](Frame& f) {
            static bool was = false;
            static Vec3 before;
            bool now = game::touching(true) || game::touching(false);
            if (now && !was && before.y < -1) f.vel.y = -before.y * 0.9f;
            was = now;
            before = f.vel;
        }),
        toggle("Brake [LG]", Need::Move, [](Frame& f) { if (f.in.leftGrab) f.vel = f.vel * std::max(0.0f, 1 - 6 * f.dt); }),
        toggle("Reverse [X]", Need::Move, [](Frame& f) { if (f.pressed(&In::x)) f.vel = f.vel * -1; }),
        toggle("Speed Limit", Need::Move, [](Frame& f) { if (length(f.vel) > 8) f.vel = normalized(f.vel) * 8; }),
        toggle("Slow Motion", Need::TimeScale, [](Frame&) { game::setTimeScale(0.5f); }, [] { game::setTimeScale(1); }, nullptr, kTime),
        toggle("Fast Motion", Need::TimeScale, [](Frame&) { game::setTimeScale(1.5f); }, [] { game::setTimeScale(1); }, nullptr, kTime),
        toggle("Cinematic Slow Motion", Need::TimeScale, [](Frame&) { game::setTimeScale(0.25f); }, [] { game::setTimeScale(1); }, nullptr, kTime),
        toggle("Cinematic Fast Motion", Need::TimeScale, [](Frame&) { game::setTimeScale(1.25f); }, [] { game::setTimeScale(1); }, nullptr, kTime),
        toggle("Launch Burst [Both Triggers]", Need::Move, [](Frame& f) {
            static bool was = false;
            bool both = f.in.leftTrigger > 0.5f && f.in.rightTrigger > 0.5f;
            if (both && !was) f.vel = f.vel + forward(f.head.rot) * 12 + kUp * 5;
            was = both;
        }),
        toggle("Cruise Assist", Need::Touch, [](Frame& f) {  // in the air, you don't lose the speed you had
            static float best = 0;
            float now = length({f.vel.x, 0, f.vel.z});
            if (game::touching(true) || game::touching(false)) { best = std::min(now, 20.0f); return; }
            if (now > 1 && now < best) f.vel = {f.vel.x * best / now, f.vel.y, f.vel.z * best / now};
            else best = std::min(now, 20.0f);
        }),
        toggle("Side Glide [LS]", Need::Move, [](Frame& f) {
            if (std::fabs(f.in.leftStick.x) > 0.3f) push(f, flat(right(f.head.rot)) * (f.in.leftStick.x * 15));
        }),
        toggle("Hop Assist", Need::Touch, [](Frame& f) {  // a little extra height when you push off
            static bool was = false;
            bool now = game::touching(true) || game::touching(false);
            if (was && !now && f.vel.y > 1) f.vel.y = std::min(f.vel.y * 1.3f, std::max(f.vel.y, 12.0f));
            was = now;
        }),
        toggle("Soft Bounce", Need::Touch, [](Frame& f) {
            static bool was = false;
            static Vec3 before;
            bool now = game::touching(true) || game::touching(false);
            if (now && !was && before.y < -1) f.vel.y = -before.y * 0.4f;
            was = now;
            before = f.vel;
        }),
        toggle("Anchor Movement [LG]", Need::Move, [](Frame& f) { if (f.in.leftGrab) f.vel = kUp * (kGravity * f.dt); }),
        toggle("Pull Mod [Grips]", Need::Touch, pull),
        choice("Pull Mod Power", &pullPower, {"Normal", "Medium", "Strong", "Powerful"}),
        toggle("Dash Left [A]", Need::Move, [](Frame& f) { if (f.pressed(&In::a)) f.vel = f.vel - right(f.head.rot) * fly(); }),
        toggle("Dash Right [A]", Need::Move, [](Frame& f) { if (f.pressed(&In::a)) f.vel = f.vel + right(f.head.rot) * fly(); }),
        toggle("Noclip Dash [A]", Need::Noclip, [](Frame& f) {
            if (!f.in.a) return;
            noclipWanted = true;
            push(f, forward(f.head.rot) * 12);
        }),
        toggle("Sticky Drive [LS]", Need::Raycast, stickyDrive),
        toggle("Long Jump [A]", Need::Move, longJump, [] { jump.on = false; }),
        toggle("Ground Helper [RG]", Need::Move, [](Frame& f) { if (f.in.rightGrab) f.vel.y = std::min(f.vel.y, 0.0f); }),
        toggle("Timer", Need::TimeScale, [](Frame&) { game::setTimeScale(kTimers[timerSpeed]); }, [] { game::setTimeScale(1); }, nullptr, kTime),
        choice("Timer Speed", &timerSpeed, {"0.1x", "0.5x", "0.75x", "1.25x", "1.5x", "2x"}),
        toggle("Freeze Movement", Need::Freeze, [](Frame&) { game::setFrozen(true); }, [] { game::setFrozen(false); }),
        toggle("Spider Swing [RT]", Need::Raycast, spiderSwing<0>, dropWeb<0>),
        toggle("Spider Swing [LT]", Need::Raycast, spiderSwing<1>, dropWeb<1>),
        choice("Spider Swing Power", &swingPower, {"Gentle", "Normal", "Strong"}),
        toggle("Grip Launch [LG]", Need::Move, [](Frame& f) {
            if (!f.pressed(&In::leftGrab)) return;
            f.vel = f.vel + kUp * 8 + flat(forward(f.head.rot)) * 8;
        }),
        toggle("Grip Dash [RG]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::rightGrab)) f.vel = f.vel + pointing(f.right) * 9;
        }),
        toggle("Charge Jump [Hold LT]", Need::Move, [](Frame& f) {
            if (f.in.leftTrigger > 0.5f) { jumpCharge = std::min(1.0f, jumpCharge + f.dt); return; }
            if (jumpCharge > 0.05f) f.vel.y = std::max(f.vel.y, 6 + jumpCharge * 10);
            jumpCharge = 0;
        }, [] { jumpCharge = 0; }),
        toggle("Bounce Pad [Hold LT]", Need::Touch, [](Frame& f) {
            if (f.in.leftTrigger > 0.5f && (game::touching(true) || game::touching(false))) f.vel.y = std::max(f.vel.y, 10.0f);
        }),
        toggle("Sprint Assist [LS]", Need::Move, [](Frame& f) {
            if (f.in.leftStick.y <= 0.3f) return;
            Vec3 ahead = flat(forward(f.head.rot)), flatVel{f.vel.x, 0, f.vel.z};
            if (dot(flatVel, ahead) < 16) push(f, ahead * 24);
        }),
        toggle("Tailwind [RT]", Need::Move, [](Frame& f) {
            if (f.in.rightTrigger > 0.5f) push(f, flat(forward(f.head.rot)) * 18);
        }),
        toggle("Two Hand Boost [Grips]", Need::Move, [](Frame& f) {
            if (f.in.leftGrab && f.in.rightGrab) push(f, forward(f.head.rot) * 26);
        }),
        toggle("Bonus Jump [B]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::b) && f.vel.y < 4) f.vel.y = 9;
        }),
        toggle("Slide Hop [A]", Need::Move, [](Frame& f) {
            if (!f.pressed(&In::a)) return;
            f.vel = f.vel + flat(forward(f.head.rot)) * 9 + kUp * 5;
        }),
        toggle("Zero Fall [Hold X]", Need::Move, [](Frame& f) {
            if (f.in.x && f.vel.y < 0) f.vel.y = 0;
        }),
        choice("Max Speed", &maxSpeedSel, {"5", "8", "12", "18", "30", "50"}),
        toggle("Custom Speed Limit", Need::Move, [](Frame& f) {
            float cap = kMaxSpeeds[maxSpeedSel];
            if (float s = length(f.vel); s > cap) f.vel = normalized(f.vel) * cap;
        }),
    }});

    auto g = [](char const* n, void (*tick)(Frame&)) { return toggle(n, Need::Move, tick, nullptr, nullptr, kGravityGroup); };
    all.push_back(rigCategory());

    all.push_back({"Gravity", {
        g("Low Gravity", gravity<40>), g("Moon Gravity", gravity<17>), g("Mars Gravity", gravity<38>),
        g("Zero Gravity", gravity<0>), g("High Gravity", gravity<170>), g("Jupiter Gravity", gravity<250>),
        g("Reverse Gravity", gravity<-60>),
        g("Gravity Where You Look", [](Frame& f) { push(f, kUp * kGravity + forward(f.head.rot) * kGravity); }),
        g("Gravity to Right Hand", [](Frame& f) { push(f, kUp * kGravity + normalized(f.right.pos - f.head.pos) * kGravity); }),
        g("Pulsing Gravity", [](Frame& f) { push(f, kUp * (kGravity * (1 + std::sin(seconds() * 2)))); }),
        toggle("Feather Falling", Need::Move, [](Frame& f) { f.vel.y = std::max(f.vel.y, -2.5f); }),
        toggle("Gentle Landing", Need::Raycast, [](Frame& f) {  // slows you just before the ground
            if (f.vel.y < -3 && game::raycast(f.head.pos, kUp * -1, 1 - f.vel.y * 0.3f)) f.vel.y = -3;
        }),
        toggle("Float [Hold RT]", Need::Move, [](Frame& f) { if (f.in.rightTrigger > 0.5f) push(f, kUp * kGravity); }),
        toggle("Slam Down [LT]", Need::Move, [](Frame& f) { if (f.in.leftTrigger > 0.5f) push(f, kUp * -45); }),
        g("Side Gravity", [](Frame& f) { push(f, right(f.head.rot) * kGravity); }),
        g("Left Gravity", [](Frame& f) { push(f, right(f.head.rot) * -kGravity); }),
        g("Forward Gravity", [](Frame& f) { push(f, forward(f.head.rot) * kGravity); }),
        g("Backward Gravity", [](Frame& f) { push(f, forward(f.head.rot) * -kGravity); }),
        g("Spinning Gravity", [](Frame& f) {
            float a = seconds() * 2;
            push(f, (right(f.head.rot) * std::cos(a) + forward(f.head.rot) * std::sin(a)) * kGravity);
        }),
        g("Gravity to Left Hand", [](Frame& f) { push(f, kUp * kGravity + normalized(f.left.pos - f.head.pos) * kGravity); }),
    }});

    all.push_back({"Platforms", {
        toggle("Platforms [Grips]", Need::None, [](Frame& f) { platform(f, true); platform(f, false); },
               [] { for (auto& p : platforms) p.destroy(); for (auto& o : outlines) o.destroy(); leftovers.clear(); }),
        flag<&platTrigger>("Use Triggers Instead"),
        flag<&platStay>("Platforms Stay 5 Seconds"),
        flag<&platRainbow>("Rainbow Platforms"),
        flag<&platOutline>("Platform Outlines"),
        flag<&platLoose>("Non-Sticky Platforms"),
        flag<&platFalls>("Platform Gravity", Need::Physics),
        toggle("Platform Gun [RG + RT]", Need::Raycast, [](Frame& f) {
            static Every ready;
            auto at = guns[kPlatGun].aim(f);
            if (!at || !guns[kPlatGun].held || !ready(0.1)) return;
            auto o = cube({0.6f, 0.05f, 0.6f}, platformColor(), true);
            Vec3 way = pointing(guns[kPlatGun].hand);
            o.setPose({*at, yaw(std::atan2(way.x, way.z))});
            shots.add(std::move(o));
        }, [] { dropGun<kPlatGun>(); shots.clear(); }),
        choice("Platform Size", &platSize, {"Small", "Normal", "Long", "Huge"}),
        choice("Platform Shape", &platShape, {"Cube", "Ball", "Column"}),
        choice("Platform Color", &platColor, colorNames()),
        toggle("Air Walk [Hold X]", Need::None, [](Frame& f) {
            if (!f.in.x) { underfoot.destroy(); return; }
            Vec3 at = f.head.pos - kUp * 1.05f;
            static float y = 0;
            if (!underfoot.alive()) { underfoot.destroy(); underfoot = cube({2, 0.05f, 2}, kColors[platColor], true); y = at.y; }
            underfoot.setPose({{at.x, y, at.z}, kNoTurn});
        }, [] { underfoot.destroy(); }),
        toggle("Drop Platform [A]", Need::None, dropPlatform, [] { dropped.clear(); }),
        toggle("Ice Trail [Grips]", Need::None, [](Frame& f) {
            static Every ready;
            if (!(f.in.leftGrab || f.in.rightGrab) || !ready(0.05)) return;
            for (bool left : {true, false}) {
                if (!(left ? f.in.leftGrab : f.in.rightGrab)) continue;
                Pose hand = left ? f.left : f.right;
                auto o = cube({0.025f, 0.3f, 0.4f}, {0.6f, 0.9f, 1}, true);
                o.setPose({palm(hand, 0.025f, left), hand.rot});
                ice.add(std::move(o));
            }
        }, [] { ice.clear(); }),
        toggle("Big Floor Below You", Need::None, [](Frame& f) {
            if (bigFloor.alive()) return;
            bigFloor.destroy();
            bigFloor = cube({30, 0.1f, 30}, kColors[platColor], true);
            bigFloor.setPose({f.head.pos - kUp * 1.3f, kNoTurn});
        }, [] { bigFloor.destroy(); }),
        toggle("Moving Platform [Hold RG]", Need::None, [](Frame& f) {
            if (!f.in.rightGrab) { movingPlatform.clear(); return; }
            movingPlatform.ensure([](size_t) { return cube({0.9f, 0.06f, 0.9f}, kColors[platColor], true); });
            movingPlatform.items[0].setColor(platformColor());
            movingPlatform.items[0].setPose({f.head.pos - kUp * 1.15f, yaw(yawOf(f.head.rot))});
        }, [] { movingPlatform.clear(); }),
        toggle("Trampoline Platform [B]", Need::None, [](Frame& f) {
            if (!f.in.b) { trampoline.clear(); return; }
            trampoline.ensure([](size_t) { return cube({1.0f, 0.05f, 1.0f}, kColors[3], true); });
            trampoline.items[0].setPose({f.head.pos - kUp * 1.15f, yaw(yawOf(f.head.rot))});
            if (f.in.b && f.vel.y <= 0.5f) f.vel.y = 11;
        }, [] { trampoline.clear(); }),
        toggle("Bridge Builder [Both Grips]", Need::None, [](Frame& f) {
            static Every ready;
            if (!(f.in.leftGrab && f.in.rightGrab) || !ready(0.2)) return;
            Vec3 d = flat(forward(f.head.rot));
            auto o = cube({0.7f, 0.05f, 0.7f}, platformColor(), true);
            o.setPose({f.head.pos - kUp * 1.15f + d, yaw(std::atan2(d.x, d.z))});
            bridges.add(std::move(o));
        }, [] { bridges.clear(); }),
        toggle("Platform Steps [A]", Need::None, [](Frame& f) {
            if (!f.pressed(&In::a)) return;
            auto s = site(f, 1.4f);
            stepPlatforms.ensure([](size_t) { return cube({0.8f, 0.08f, 0.45f}, kColors[platColor], true); });
            for (size_t i = 0; i < 3; i++)
                stepPlatforms.items[i].setPose(s.at * Pose{{0, 0.1f + static_cast<float>(i + 1) * 0.28f, 0.45f + static_cast<float>(i) * 0.5f}, kNoTurn});
        }, [] { stepPlatforms.clear(); }),
        toggle("Platform Rail [RG + RT]", Need::None, [](Frame& f) {
            if (!(f.in.rightGrab && f.in.rightTrigger > 0.5f)) return;
            railPlatform.ensure([](size_t) { return cube({0.35f, 0.06f, 7.0f}, kColors[platColor], true); });
            Vec3 d = flat(forward(f.head.rot));
            railPlatform.items[0].setPose({f.head.pos - kUp * 1.15f + d * 2.5f, yaw(std::atan2(d.x, d.z))});
        }, [] { railPlatform.clear(); }),
    }});

    all.push_back({"Teleport", {
        toggle("Teleport Gun [RG + RT]", Need::Raycast, [](Frame& f) {
            auto& gun = guns[kTeleportGun];
            auto hit = gun.aim(f, 0.2f, kColors[0]);
            if (hit && gun.clicked) goHead(f, *hit - pointing(gun.hand) * 0.4f + kUp * 0.6f);
        }, dropGun<kTeleportGun>),
        toggle("Airstrike [RG + RT]", Need::Raycast, [](Frame& f) {
            auto at = guns[kStrikeGun].aim(f);
            if (!at || !guns[kStrikeGun].clicked) return;
            goHead(f, *at + kUp * 30);
            f.vel = kUp * -20;
        }, dropGun<kStrikeGun>),
        toggle("Ender Pearl [Throw with LG]", Need::Raycast, enderPearl, [] { pearl.ball.destroy(); pearl = {}; }),
        toggle("Portal Gun [RG + RT / LT]", Need::Raycast, portalGun, dropPortals),
        toggle("Checkpoint [RG / A]", Need::Move, placeCheckpoint, [] { checkpoint.destroy(); }),
        toggle("Advanced Checkpoints [RG / LS / A]", Need::Move, manyCheckpoints, [] { for (auto& c : flags) c.ball.destroy(); flags.clear(); flagPicked = 0; }),
        toggle("C4 [RG / A]", Need::Move, c4, [] { bomb.destroy(); }),
        action("Teleport Up", Need::Move, [](Frame& f) { go(f, f.pos + kUp * 10); }),
        action("Teleport Down", Need::Move, [](Frame& f) { go(f, f.pos - kUp * 10); }),
        toggle("Right Grapple [RT]", Need::Raycast, grapple<false>, dropHook<false>),
        toggle("Left Grapple [LT]", Need::Raycast, grapple<true>, dropHook<true>),
        toggle("Blink Forward [B]", Need::Move, [](Frame& f) { if (f.pressed(&In::b)) go(f, f.pos + forward(f.head.rot) * 5); }),
        toggle("Blink Up [X]", Need::Move, [](Frame& f) { if (f.pressed(&In::x)) go(f, f.pos + kUp * 5); }),
        toggle("Rewind [Hold LG]", Need::Move, [](Frame& f) {
            if (f.in.leftGrab) {
                if (history.empty()) return;
                f.pos = history.back().first;
                f.vel = {};
                history.pop_back();
                return;
            }
            history.emplace_back(f.pos, f.time);
            while (f.time - history.front().second > 15) history.pop_front();
        }, [] { history.clear(); }),
        action("Save Spot 1", Need::Move, saveSpot<0>), action("Go to Spot 1", Need::Move, goSpot<0>),
        action("Save Spot 2", Need::Move, saveSpot<1>), action("Go to Spot 2", Need::Move, goSpot<1>),
        action("Save Spot 3", Need::Move, saveSpot<2>), action("Go to Spot 3", Need::Move, goSpot<2>),
        action("Undo Last Teleport", Need::Move, [](Frame& f) { if (hasLast) go(f, Vec3(lastPlace)); }),
        toggle("Show Saved Spots", Need::None, [](Frame&) {
            for (size_t i = 0; i < spots.size(); i++) {
                if (!spots[i].set || spots[i].marker.alive()) continue;
                spots[i].marker.destroy();
                spots[i].marker = Object::shape(Shape::Column, {0.15f, 1.5f, 0.15f}, kColors[i], false);
                spots[i].marker.setPose({spots[i].pos + kUp, kNoTurn});
            }
        }, [] { for (auto& s : spots) s.marker.destroy(); }),
        toggle("Aim Blink [B]", Need::Move, [](Frame& f) {
            if (!f.pressed(&In::b)) return;
            if (auto hit = game::raycast(f.head.pos, forward(f.head.rot), 60)) goHead(f, *hit - normalized(forward(f.head.rot)) * 0.4f + kUp * 0.5f);
            else go(f, f.pos + forward(f.head.rot) * 8);
        }),
        toggle("Blink Back [X]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::x)) go(f, f.pos - forward(f.head.rot) * 5);
        }),
        toggle("Blink Down [A]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::a)) go(f, f.pos - kUp * 5);
        }),
        toggle("Hand Teleport [RG]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::rightGrab)) goHead(f, f.right.pos + kUp * 0.2f);
        }),
        toggle("Left Hand Teleport [LG]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::leftGrab)) goHead(f, f.left.pos + kUp * 0.2f);
        }),
        toggle("Random Teleport [A]", Need::Move, [](Frame& f) {
            if (!f.pressed(&In::a)) return;
            float a = static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX) * 2 * kPi;
            float r = 4 + 6 * static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX);
            go(f, f.pos + Vec3{std::cos(a) * r, 0.5f, std::sin(a) * r});
        }),
        choice("Blink Distance", &blinkDist, {"Small", "Normal", "Long", "Huge"}),
        toggle("Custom Blink [B]", Need::Move, [](Frame& f) {
            if (f.pressed(&In::b)) go(f, f.pos + forward(f.head.rot) * kBlinkDists[blinkDist]);
        }),
    }});

    all.push_back({"Tag", {
        toggle("Tag Gun [RG + RT]", Need::Tag, [](Frame& f) {
            tagGunState.aim(f);
            static double lastLog = -10;
            // What the gun sees goes to the headset log: every click (inside reportTag), every 2 s
            // while aiming, and a trigger pull without grip.
            if (tagGunState.clicked && !tagGunState.visible) {
                LOGI("tag gun: trigger without grip (hold right grip to aim; gripless=%d gunLeft=%d)", menuSettings.gripless ? 1 : 0,
                     menuSettings.gunLeft ? 1 : 0);
            } else if (tagGunState.visible && !tagGunState.clicked && f.time - lastLog >= 2.0) {
                lastLog = f.time;
                LOGI("tag gun aim: %s ready=%d host=%d",
                     game::tagAimReport(tagGunState.hand.pos, pointing(tagGunState.hand), game::tagRange()).c_str(), game::tagReady() ? 1 : 0,
                     game::tagHost() ? 1 : 0);
            }
            // reportTag logs the click and does the range check along the aim ray from the hand.
            if (tagGunState.clicked && tagGunState.visible &&
                game::reportTag(tagGunState.hand.pos, pointing(tagGunState.hand), game::tagRange()))
                game::vibrate(menuSettings.gunLeft, 1, 0.15f);
        }, [] { tagGunState.clear(); tagGunState = {}; }),
        toggle("Tag Blast [RT]", Need::Tag, [](Frame& f) {
            bool now = f.in.rightTrigger > 0.5f;
            if (now && !tagBlastState.was && game::reportTagsNear(f.pos, game::tagRange()) > 0) game::vibrate(false, 1, 0.15f);
            tagBlastState.was = now;
        }, [] { tagBlastState = {}; }),
        toggle("Auto Tag [Near]", Need::Tag, [](Frame& f) {
            if (autoTagState.ready(0.8) && game::reportTagsNear(f.pos, game::tagRange()) > 0) game::vibrate(false, 1, 0.12f);
        }, [] { autoTagState = {}; }),
        action("Tag Self", Need::Tag, [](Frame&) {
            if (game::tagSelf()) game::vibrate(false, 1, 0.15f);
        }),
        toggle("Tag Pulse [RT]", Need::Tag, [](Frame& f) {
            static Every ready;
            if (f.in.rightTrigger > 0.5f && ready(0.5) && game::reportTagsNear(f.pos, game::tagRange()) > 0) game::vibrate(false, 1, 0.1f);
        }),
        toggle("Tag Snap [A]", Need::Tag, [](Frame& f) {
            if (f.pressed(&In::a) && game::reportTag(f.head.pos, forward(f.head.rot), game::tagRange())) game::vibrate(false, 1, 0.12f);
        }),
        toggle("Tag Snap Back [X]", Need::Tag, [](Frame& f) {
            if (f.pressed(&In::x) && game::reportTag(f.head.pos, forward(f.head.rot) * -1, game::tagRange())) game::vibrate(false, 1, 0.12f);
        }),
    }, false, true});  // Tag mode is available in public lobbies too; the game still checks whether you are It

    all.push_back({"Build", {
        action("Spawn Cube", Need::None, [](Frame& f) { piece(site(f, 1.5f), Shape::Cube, {0, 0.25f, 0}, {0.5f, 0.5f, 0.5f}); }),
        action("Spawn Ball", Need::None, [](Frame& f) { piece(site(f, 1.5f), Shape::Ball, {0, 0.3f, 0}, {0.6f, 0.6f, 0.6f}); }),
        action("Spawn Column", Need::None, [](Frame& f) { piece(site(f, 1.5f), Shape::Column, {0, 1.5f, 0}, {0.4f, 1.5f, 0.4f}); }),
        action("Spawn Wall", Need::None, [](Frame& f) { piece(site(f, 2), Shape::Cube, {0, 1.25f, 0}, {3, 2.5f, 0.1f}); }),
        action("Spawn Ramp", Need::None, [](Frame& f) { piece(site(f, 2.5f), Shape::Cube, {0, 0.8f, 0}, {1.5f, 0.1f, 4}, tilt(-0.45f)); }),
        action("Spawn Stairs", Need::None, [](Frame& f) {
            auto s = site(f, 1.5f);
            for (int i = 0; i < 8; i++) { float n = static_cast<float>(i); piece(s, Shape::Cube, {0, 0.15f + n * 0.3f, n * 0.4f}, {1.5f, 0.1f, 0.4f}); }
        }),
        action("Spawn Tower", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            for (int i = 0; i < 10; i++) { float n = static_cast<float>(i); piece(s, Shape::Cube, {0, 0.3f + n * 0.6f, 0}, {0.9f, 0.5f, 0.9f}, yaw(n * 0.3f)); }
        }),
        action("Spawn Bridge", Need::None, [](Frame& f) {
            auto s = site(f, 1);
            for (int i = 0; i < 12; i++) piece(s, Shape::Cube, {0, 0, static_cast<float>(i) * 0.7f}, {1.5f, 0.08f, 0.6f});
        }),
        action("Spawn Arch", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            for (int i = 0; i <= 8; i++) { float a = kPi * static_cast<float>(i) / 8; piece(s, Shape::Cube, {std::cos(a) * 1.5f, std::sin(a) * 2, 0}, {0.4f, 0.4f, 0.4f}); }
        }),
        action("Spawn Room", Need::None, [](Frame& f) {
            auto s = site(f, 0);
            piece(s, Shape::Cube, {0, -0.1f, 0}, {5, 0.1f, 5});
            piece(s, Shape::Cube, {0, 3, 0}, {5, 0.1f, 5});
            for (float d : {-2.5f, 2.5f}) { piece(s, Shape::Cube, {d, 1.45f, 0}, {0.1f, 3, 5}); piece(s, Shape::Cube, {0, 1.45f, d}, {5, 3, 0.1f}); }
        }),
        action("Spawn Parkour", Need::None, [](Frame& f) {
            auto s = site(f, 1.5f);
            for (int i = 0; i < 10; i++) { float n = static_cast<float>(i); piece(s, Shape::Cube, {std::sin(n * 1.3f) * 1.2f, n * 0.35f, n * 1.3f}, {0.7f, 0.15f, 0.7f}); }
        }),
        toggle("Throw Balls [A]", Need::Physics, [](Frame& f) {
            if (!f.pressed(&In::a)) return;
            launchBall(f.right.pos + pointing(f.right) * 0.3f, pointing(f.right) * 12, 0.18f, kColors[buildColor]);
        }),
        toggle("Air Draw [RT]", Need::None, [](Frame& f) { draw(f, kColors[buildColor]); }),
        toggle("Rainbow Draw [RT]", Need::None, [](Frame& f) { draw(f, rainbow(seconds() * 0.4f)); }),
        toggle("Draw Gun [RG + RT]", Need::Raycast, [](Frame& f) {
            static Every ready;
            auto at = guns[kDrawGun].aim(f);
            if (!at || !guns[kDrawGun].held || !ready(0.03)) return;
            auto o = ball(std::array{0.05f, 0.1f, 0.2f}[static_cast<size_t>(drawSize)], kColors[buildColor]);
            o.setPose({*at, kNoTurn});
            drawing.add(std::move(o));
        }, dropGun<kDrawGun>),
        toggle("Ball Cannon [RG + RT]", Need::Physics, [](Frame& f) {
            static Every ready;
            if (!(f.in.rightGrab && f.in.rightTrigger > 0.5f) || !ready(0.08)) return;
            Vec3 dir = pointing(f.right);
            launchBall(f.right.pos + dir * 0.35f, dir * 24.0f + kUp * 1.5f, 0.16f, kColors[buildColor]);
        }),
        choice("Build Color", &buildColor, colorNames()),
        choice("Brush Size", &drawSize, {"Thin", "Normal", "Thick"}),
        action("Spawn Pillar", Need::None, [](Frame& f) {
            auto s = site(f, 2);
            for (int i = 0; i < 4; i++) piece(s, Shape::Cube, {0, 0.3f + static_cast<float>(i) * 0.55f, 0}, {0.6f, 0.5f, 0.6f});
        }),
        action("Spawn Pyramid", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            for (int layer = 0; layer < 4; layer++) {
                int n = 4 - layer;
                float y = 0.25f + static_cast<float>(layer) * 0.45f;
                for (int x = 0; x < n; x++) for (int z = 0; z < n; z++)
                    piece(s, Shape::Cube, {(static_cast<float>(x) - (n - 1) * 0.5f) * 0.6f, y, (static_cast<float>(z) - (n - 1) * 0.5f) * 0.6f}, {0.55f, 0.4f, 0.55f});
            }
        }),
        action("Spawn Slide", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            for (int i = 0; i < 8; i++) piece(s, Shape::Cube, {0, 1.3f - static_cast<float>(i) * 0.15f, static_cast<float>(i) * 0.6f}, {1.4f, 0.08f, 0.55f}, tilt(-0.2f));
        }),
        action("Spawn Spiral", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            for (int i = 0; i < 14; i++) {
                float a = static_cast<float>(i) * 0.65f;
                piece(s, Shape::Cube, {std::cos(a) * 1.5f, 0.25f + static_cast<float>(i) * 0.28f, std::sin(a) * 1.5f}, {0.8f, 0.12f, 0.5f}, yaw(a));
            }
        }),
        action("Spawn Maze", Need::None, [](Frame& f) {
            auto s = site(f, 0.5f);
            piece(s, Shape::Cube, {0, -0.05f, 0}, {7, 0.1f, 7});
            for (float d : {-3.4f, 3.4f}) {
                piece(s, Shape::Cube, {d, 1, 0}, {0.2f, 2, 7});
                piece(s, Shape::Cube, {0, 1, d}, {7, 2, 0.2f});
            }
            piece(s, Shape::Cube, {-1, 1, -1}, {0.2f, 2, 4});
            piece(s, Shape::Cube, {1, 1, 1}, {0.2f, 2, 4});
            piece(s, Shape::Cube, {0, 1, -2}, {3, 2, 0.2f});
            piece(s, Shape::Cube, {0, 1, 2}, {3, 2, 0.2f});
        }),
        action("Spawn Fort", Need::None, [](Frame& f) {
            auto s = site(f, 0.5f);
            piece(s, Shape::Cube, {0, -0.05f, 0}, {6, 0.1f, 6});
            for (float x : {-2.6f, 2.6f}) for (float z : {-2.6f, 2.6f})
                piece(s, Shape::Cube, {x, 1, z}, {0.5f, 2, 0.5f});
            for (float d : {-2.6f, 2.6f}) {
                piece(s, Shape::Cube, {0, 0.8f, d}, {5.2f, 1.4f, 0.2f});
                piece(s, Shape::Cube, {d, 0.8f, 0}, {0.2f, 1.4f, 5.2f});
            }
        }),
        action("Spawn Fountain", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            for (int i = 0; i < 8; i++) {
                float a = static_cast<float>(i) * kPi / 4;
                piece(s, Shape::Column, {std::cos(a) * 1.6f, 0.5f, std::sin(a) * 1.6f}, {0.22f, 0.5f, 0.22f});
            }
            piece(s, Shape::Ball, {0, 1.4f, 0}, {0.5f, 0.5f, 0.5f});
        }),
        action("Spawn Sky Island", Need::None, [](Frame& f) {
            auto s = site(f, 2.5f);
            piece(s, Shape::Cube, {0, 0.1f, 0}, {8, 0.2f, 8});
            piece(s, Shape::Cube, {0, -0.65f, 0}, {4, 1.2f, 4});
            for (float x : {-3.0f, 3.0f}) piece(s, Shape::Column, {x, 0.8f, 0}, {0.25f, 0.6f, 0.25f});
        }),
        action("Undo Last Piece", Need::None, [](Frame&) { if (!builds.items.empty()) { builds.items.back().first.destroy(); builds.items.pop_back(); } }),
        action("Clear Builds", Need::None, [](Frame&) { builds.clear(); }),
        action("Clear Drawing", Need::None, [](Frame&) { drawing.clear(); }),
    }});

    all.push_back({"Effects", {
        toggle("Left Hand Trail", Need::None, trail<true>), toggle("Right Hand Trail", Need::None, trail<false>),
        flag<&rainbowTrails>("Rainbow Trails"),
        toggle("Breadcrumbs", Need::None, [](Frame& f) {
            static Every ready;
            if (!ready(0.5)) return;
            auto o = ball(0.08f, rainbow(seconds() * 0.1f));
            o.setPose({f.head.pos - kUp * 0.8f, kNoTurn});
            crumbs.add(std::move(o));
        }, [] { crumbs.clear(); }),
        toggle("Halo", Need::None, [](Frame& f) {
            halo.ensure([](size_t) { return ball(0.04f, {1, 0.85f, 0.3f}); });
            for (size_t i = 0; i < 12; i++) halo.items[i].setPose({f.head.pos + around(seconds() + static_cast<float>(i) * kPi / 6, 0.18f, 0.28f), kNoTurn});
        }, [] { halo.clear(); }),
        toggle("Crown", Need::None, [](Frame& f) {
            crown.ensure([](size_t) { return cube({0.03f, 0.1f, 0.03f}, {1, 0.8f, 0.1f}); });
            for (size_t i = 0; i < 5; i++) crown.items[i].setPose(f.head * Pose{around(static_cast<float>(i) * 2 * kPi / 5, 0.11f, 0.2f), kNoTurn});
        }, [] { crown.clear(); }),
        toggle("Orbiting Balls", Need::None, [](Frame& f) {
            orbit.ensure([](size_t i) { return ball(0.1f, kColors[i]); });
            for (size_t i = 0; i < 4; i++) orbit.items[i].setPose({torso(f) + around(seconds() * 2 + static_cast<float>(i) * kPi / 2, 0.7f, std::sin(seconds() * 3 + static_cast<float>(i)) * 0.2f), kNoTurn});
        }, [] { orbit.clear(); }),
        toggle("Body Ring", Need::None, [](Frame& f) {
            bodyRing.ensure([](size_t) { return cube({0.05f, 0.05f, 0.05f}, {1, 1, 1}); });
            for (size_t i = 0; i < 12; i++) {
                float n = static_cast<float>(i);
                bodyRing.items[i].setPose({torso(f) + around(n * kPi / 6 - seconds(), 0.5f, std::sin(seconds() * 1.5f) * 0.4f), yaw(seconds() * 3)});
                bodyRing.items[i].setColor(rainbow(n / 12 + seconds() * 0.3f));
            }
        }, [] { bodyRing.clear(); }),
        toggle("Hand Cubes", Need::None, [](Frame& f) {
            handCubes.ensure([](size_t i) { return cube({0.07f, 0.07f, 0.07f}, kColors[i]); });
            for (size_t i = 0; i < 2; i++) handCubes.items[i].setPose({(i ? f.left : f.right).pos + kUp * 0.15f, yaw(seconds() * 3)});
        }, [] { handCubes.clear(); }),
        toggle("Wings", Need::None, [](Frame& f) {
            wings.ensure([](size_t) { return cube({0.28f, 0.03f, 0.1f}, {1, 1, 1}); });
            Pose back{torso(f), yaw(yawOf(f.head.rot))};
            for (size_t i = 0; i < 8; i++) {
                float side = i < 4 ? 1.0f : -1.0f, n = static_cast<float>(i % 4), a = side * (0.5f + 0.35f * std::sin(seconds() * 4));
                Quat r{0, 0, std::sin(a / 2), std::cos(a / 2)};
                wings.items[i].setPose(back * Pose{Vec3{0, 0, -0.18f - n * 0.05f} + rotate(r, {side * (0.2f + n * 0.17f), 0, 0}), r});
            }
        }, [] { wings.clear(); }),
        toggle("Tail", Need::None, [](Frame& f) {
            tail.ensure([](size_t i) { return ball(0.09f - static_cast<float>(i) * 0.01f, {0.45f, 0.3f, 0.2f}); });
            Pose back{f.head.pos - kUp * 0.6f, yaw(yawOf(f.head.rot))};
            for (size_t i = 0; i < 6; i++) { float n = static_cast<float>(i); tail.items[i].setPose(back * Pose{{std::sin(seconds() * 3 - n * 0.5f) * 0.03f * n, n * n * 0.01f, -0.2f - n * 0.08f}, kNoTurn}); }
        }, [] { tail.clear(); }),
        toggle("Fireflies", Need::None, [](Frame& f) {
            fireflies.ensure([](size_t) { return ball(0.025f, {1, 1, 0.4f}); });
            for (size_t i = 0; i < 8; i++) {
                float n = static_cast<float>(i) * 1.7f, t = seconds();
                fireflies.items[i].setPose({f.head.pos + Vec3{std::sin(t * 0.7f + n) * 1.3f, std::sin(t * 1.1f + n * 2) * 0.6f, std::cos(t * 0.9f + n * 3) * 1.3f}, kNoTurn});
            }
        }, [] { fireflies.clear(); }),
        toggle("Sparkle Hands", Need::None, [](Frame& f) {
            static Every ready;
            static int n = 0;
            if (!ready(0.03)) return;
            float a = static_cast<float>(n++) * 2.4f;
            auto o = ball(0.015f, rainbow(a));
            o.setPose({(n & 1 ? f.left : f.right).pos + around(a, 0.09f, std::sin(a * 1.7f) * 0.09f), kNoTurn});
            sparks.add(std::move(o));
        }, [] { sparks.clear(); }),
        toggle("Laser Pointers", Need::None, [](Frame& f) {
            lasers.ensure([](size_t) { return cube({0.006f, 20, 0.006f}, {1, 0.1f, 0.1f}); });
            for (size_t i = 0; i < 2; i++) lasers.items[i].setPose((i ? f.left : f.right) * Pose{{0, -10, 0}, kNoTurn});
        }, [] { lasers.clear(); }),
        toggle("Jump Trajectory", Need::Raycast, trajectory, [] { for (auto& o : path) o.destroy(); }),
        toggle("Disco Floor", Need::None, [](Frame& f) {
            static Every ready;
            if (!ready(0.15)) return;
            Vec3 at = f.head.pos - kUp * 1.05f;
            auto o = cube({0.45f, 0.02f, 0.45f}, rainbow(seconds()));
            o.setPose({{std::round(at.x * 2) / 2, at.y, std::round(at.z * 2) / 2}, kNoTurn});
            floors.add(std::move(o));
        }, [] { floors.clear(); }),
        toggle("Companion Cube", Need::None, [](Frame& f) {
            companion.ensure([](size_t) { return cube({0.18f, 0.18f, 0.18f}, {1, 1, 1}); });
            Vec3 at = f.head.pos + right(f.head.rot) * 0.55f + forward(f.head.rot) * 0.95f - kUp * 0.25f +
                      kUp * (std::sin(seconds() * 2) * 0.08f);
            companion.items[0].setPose({at, yaw(seconds() * 2)});
            companion.items[0].setColor(rainbow(seconds() * 0.3f));
        }, [] { companion.clear(); }),
        toggle("Fireworks [RT]", Need::Physics, [](Frame& f) {
            static Every ready;
            if (f.in.rightTrigger < 0.5f || !ready(0.12)) return;
            float a = seconds() * 3.7f;
            launchBall(f.right.pos + pointing(f.right) * 0.25f,
                       pointing(f.right) * (6.0f + std::sin(a) * 2.0f) + kUp * (9.0f + std::cos(a * 1.3f) * 2.0f), 0.07f,
                       rainbow(a));
        }),
        toggle("Devil Horns", Need::None, [](Frame& f) {
            devilHorns.ensure([](size_t) { return cube({0.045f, 0.16f, 0.045f}, {0.95f, 0.1f, 0.1f}); });
            for (size_t i = 0; i < 2; i++) {
                float side = i ? 1.0f : -1.0f;
                devilHorns.items[i].setPose(f.head * Pose{{side * 0.11f, 0.2f, 0.02f}, euler(0, 0, side * -18)});
            }
        }, [] { devilHorns.clear(); }),
        toggle("Heart Orbs", Need::None, [](Frame& f) {
            heartOrbs.ensure([](size_t i) { return ball(0.055f, i % 2 ? Color{1, 0.35f, 0.6f} : Color{1, 0.55f, 0.75f}); });
            float t = seconds();
            for (size_t i = 0; i < 4; i++) {
                float a = t * 1.4f + static_cast<float>(i) * kPi / 2;
                heartOrbs.items[i].setPose({f.head.pos + Vec3{std::cos(a) * 0.32f, 0.28f + std::sin(t * 2 + static_cast<float>(i)) * 0.08f, std::sin(a) * 0.32f}, kNoTurn});
            }
        }, [] { heartOrbs.clear(); }),
        toggle("Shoulder Parrot", Need::None, [](Frame& f) {
            parrot.ensure([](size_t i) { return ball(i ? 0.055f : 0.075f, i ? Color{1, 0.85f, 0.15f} : Color{0.2f, 0.85f, 0.3f}); });
            Pose where = f.head * Pose{{0.28f, -0.22f, 0.02f}, kNoTurn};
            float bob = std::sin(seconds() * 4) * 0.02f;
            parrot.items[0].setPose({{where.pos.x, where.pos.y + bob, where.pos.z}, kNoTurn});
            parrot.items[1].setPose({{where.pos.x, where.pos.y + 0.105f + bob, where.pos.z}, kNoTurn});
        }, [] { parrot.clear(); }),
        toggle("Sprint Lines", Need::Move, [](Frame& f) {
            static Every ready;
            float speed = length(f.vel);
            if (speed < 2.5f || !ready(0.04)) return;
            Vec3 d = normalized(f.vel), side = normalized(cross(d, kUp));
            if (length(side) < 0.01f) side = right(f.head.rot);
            float a = seconds() * 9.7f;
            auto o = cube({0.015f, 0.015f, 0.28f}, {0.9f, 0.95f, 1});
            Vec3 at = torso(f) + side * (std::sin(a * 3.1f) * 0.35f) + kUp * (std::cos(a) * 0.25f);
            o.setPose({at, lookAlong(d)});
            streaks.add(std::move(o));
        }, [] { streaks.clear(); }),
        toggle("Glowing Eyes", Need::None, [](Frame& f) {
            glowingEyes.ensure([](size_t) { return ball(0.04f, {0.3f, 1, 1}); });
            for (bool left : {false, true}) {
                Vec3 at = f.head.pos + rotate(f.head.rot, {left ? -0.065f : 0.065f, 0.03f, 0.13f});
                glowingEyes.items[left ? 1 : 0].setPose({at, kNoTurn});
            }
        }, [] { glowingEyes.clear(); }),
        toggle("Scarf", Need::None, [](Frame& f) {
            scarf.ensure([](size_t) { return cube({0.11f, 0.045f, 0.11f}, {0.9f, 0.15f, 0.15f}); });
            Pose back{f.head.pos - kUp * 0.25f, yaw(yawOf(f.head.rot))};
            for (size_t i = 0; i < 4; i++) {
                float n = static_cast<float>(i);
                scarf.items[i].setPose(back * Pose{{std::sin(seconds() * 3 - n) * 0.035f * n, -n * 0.02f, -0.16f - n * 0.1f}, yaw(seconds() * 0.5f)});
            }
        }, [] { scarf.clear(); }),
        toggle("Ground Ring", Need::None, [](Frame& f) {
            footRing.ensure([](size_t) { return ball(0.045f, {0.25f, 0.8f, 1}); });
            Vec3 at = f.head.pos - kUp * 0.95f;
            for (size_t i = 0; i < 8; i++) {
                float a = seconds() * 1.5f + static_cast<float>(i) * kPi / 4;
                footRing.items[i].setPose({at + Vec3{std::cos(a) * 0.55f, 0.05f, std::sin(a) * 0.55f}, kNoTurn});
            }
        }, [] { footRing.clear(); }),
        toggle("Orbiting Orbs [A]", Need::None, [](Frame& f) {
            orbGroup.ensure([](size_t) { return ball(0.06f, kColors[0]); });
            float pace = f.in.a ? 5.0f : 1.8f, t = seconds();
            for (size_t i = 0; i < 3; i++) {
                float a = t * pace + static_cast<float>(i) * 2 * kPi / 3;
                Vec3 at = f.head.pos + Vec3{std::cos(a) * 0.45f, 0.35f + std::sin(t * 2 + static_cast<float>(i)) * 0.12f, std::sin(a) * 0.45f};
                orbGroup.items[i].setColor(rainbow(t * 0.25f + static_cast<float>(i) / 3));
                orbGroup.items[i].setPose({at, kNoTurn});
            }
        }, [] { orbGroup.clear(); }),
    }});

    {
        auto& v = all.back().mods;  // Effects also holds the ESP and FOV options
        v.push_back(toggle("Bone ESP", Need::Players, boneEsp, [] { boneLines.clear(); }));
        v.push_back(toggle("Player Tracers", Need::Players, tracerEsp, [] { tracerLines.clear(); }));
        v.push_back(toggle("Player Box ESP", Need::Players, boxEsp, [] { boxLines.clear(); }));
        v.push_back(toggle("Info ESP", Need::InfoEsp, infoEsp, clearInfoEsp));
        v.push_back(flag<&rainbowBones>("Rainbow ESP"));
        v.push_back(choice("ESP Color", &espColorSel, espColorNames()));
        v.push_back(choice("ESP Thickness", &espThickness, {"Thin", "Normal", "Thick"}));
        v.push_back(toggle("Narrow FOV", Need::View, [](Frame&) { setFovOffset(-12); }, restoreFov, nullptr, kFov));
        v.push_back(toggle("Wide FOV", Need::View, [](Frame&) { setFovOffset(15); }, restoreFov, nullptr, kFov));
        v.push_back(toggle("Ultra Wide FOV", Need::View, [](Frame&) { setFovOffset(30); }, restoreFov, nullptr, kFov));
    }

    auto fog = [](char const* n, void (*tick)(Frame&)) { return toggle(n, Need::Fog, tick, game::resetFog, nullptr, kFog); };
    all.push_back({"World", {
        action("Morning", Need::Sky, [](Frame&) { game::setTimeOfDay(1); }),
        action("Day", Need::Sky, [](Frame&) { game::setTimeOfDay(3); }),
        action("Evening", Need::Sky, [](Frame&) { game::setTimeOfDay(7); }),
        action("Night", Need::Sky, [](Frame&) { game::setTimeOfDay(0); }),
        action("Next Time of Day", Need::Sky, [](Frame&) { game::stepTimeOfDay(1); }),
        action("Previous Time of Day", Need::Sky, [](Frame&) { game::stepTimeOfDay(-1); }),
        toggle("Fast Day Cycle", Need::Sky, [](Frame&) { static Every ready; if (ready(4)) game::stepTimeOfDay(1); }, game::resetTimeOfDay, nullptr, kDayCycle),
        action("Reset Time", Need::Sky, [](Frame&) { game::resetTimeOfDay(); }),
        toggle("Rain", Need::Weather, nullptr, game::resetWeather, [] { game::setRain(true); }, kRain),
        toggle("Clear Skies", Need::Weather, nullptr, game::resetWeather, [] { game::setRain(false); }, kRain),
        fog("No Fog", [](Frame&) { game::setFog({0, 0, 0, 0}, 0, 0, 0); }),
        fog("White Fog", [](Frame&) { game::setFog({0.9f, 0.9f, 0.95f, 0.6f}, 25, 10, 40); }),
        fog("Pink Fog", [](Frame&) { game::setFog({1, 0.4f, 0.75f, 0.5f}, 30, 10, 40); }),
        fog("Blue Fog", [](Frame&) { game::setFog({0.2f, 0.4f, 1, 0.5f}, 30, 10, 40); }),
        fog("Toxic Fog", [](Frame&) { game::setFog({0.3f, 0.9f, 0.2f, 0.5f}, 30, 10, 40); }),
        fog("Rainbow Fog", [](Frame&) { Color c = rainbow(seconds() * 0.1f); c.a = 0.5f; game::setFog(c, 30, 10, 40); }),
        toggle("Fullbright", Need::Light, [](Frame&) { game::setFullbright(true); }, [] { game::setFullbright(false); }),
        fog("Red Fog", [](Frame&) { game::setFog({1, 0.15f, 0.15f, 0.5f}, 30, 10, 40); }),
        fog("Purple Fog", [](Frame&) { game::setFog({0.55f, 0.2f, 0.9f, 0.5f}, 30, 10, 40); }),
        fog("Sunset Fog", [](Frame&) { game::setFog({1, 0.5f, 0.2f, 0.5f}, 30, 10, 40); }),
        fog("Dark Fog", [](Frame&) { game::setFog({0.02f, 0.02f, 0.04f, 0.75f}, 20, 4, 28); }),
        toggle("Slow Day Cycle", Need::Sky, [](Frame&) { static Every ready; if (ready(12)) game::stepTimeOfDay(1); }, game::resetTimeOfDay, nullptr, kDayCycle),
        action("Time Forward 3", Need::Sky, [](Frame&) { for (int i = 0; i < 3; i++) game::stepTimeOfDay(1); }),
        action("Time Back 3", Need::Sky, [](Frame&) { for (int i = 0; i < 3; i++) game::stepTimeOfDay(-1); }),
        toggle("Thunderstorm", Need::Weather, [](Frame&) {
            static Every ready;
            if (!ready(0.12)) return;
            float flash = 0.5f + 0.5f * std::sin(seconds() * 23) * std::sin(seconds() * 7);
            game::setFog({0.05f, 0.06f, 0.1f, 0.7f + 0.25f * flash}, 14, 2, 25);
        }, stormOff, stormOn, kFog),
    }});

    all.push_back({"Movement", {
        flag<&picoHands>("Pico 4 Physics", Need::Hands, kHands),
        flag<&predictions>("Predictions", Need::Hands, kHands),
        choice("Prediction Amount", &predictionAmount, {"Low", "Normal", "High", "Extreme"}, Need::Hands),
        toggle("Smooth Turn [RS]", Need::Turn, [](Frame& f) { float x = f.in.rightStick.x; if (std::fabs(x) > 0.3f) game::turn(x * kTurnSpeeds[turnSpeed] * f.dt); }, nullptr, nullptr, kTurn),
        choice("Turn Speed", &turnSpeed, {"Slow", "Normal", "Fast"}),
        toggle("Quick 180 [RS Down]", Need::Turn, [](Frame& f) { if (f.in.rightStick.y < -0.8f && f.was.rightStick.y >= -0.8f) game::turn(180); }),
        toggle("Spin", Need::Turn, [](Frame& f) { game::turn(180 * f.dt); }, nullptr, nullptr, kTurn),
        toggle("Long Arms", Need::Arms, [](Frame&) { game::setArmLength(kArms[armLength]); }, [] { game::setArmLength(1); }, nullptr, kScale),
        choice("Arm Length", &armLength, {"Slightly Long", "Long", "Very Long", "Huge"}),
        toggle("Extenders [RT]", Need::Arms, extenders, [] { game::setArmLength(1); }, [] { extended = 0; }, kScale),
        handMod<stickArms>("Stick Long Arms", kStretch), handMod<stretch<1, 1>>("Multiplied Long Arms", kStretch),
        handMod<stretch<0, 1>>("Vertical Long Arms", kStretch), handMod<stretch<1, 0>>("Horizontal Long Arms", kStretch),
        flag<&slideControl>("Slide Control", Need::Slide),
        flag<&slippery>("Slippery Hands", Need::Slide, kSlide),
        flag<&grippy>("Grippy Hands", Need::Slide, kSlide),
        toggle("Noclip [RT]", Need::Noclip, [](Frame& f) { if (f.in.rightTrigger > 0.5f) noclipWanted = true; }),
        toggle("Wall Walk [Grips]", Need::Raycast, wallWalk),
        toggle("Legitimate Wall Walk [Grips]", Need::Touch, [](Frame& f) {
            auto& c = contact(f);
            for (bool left : {false, true}) {
                Vec3 normal;
                if ((left ? f.in.leftGrab : f.in.rightGrab) && game::raycast((left ? f.left : f.right).pos, c.normal[left] * -1, 0.2f, &normal))
                    push(f, normal * -2);
            }
        }),
        toggle("Wall Helper [RG]", Need::Touch, wallHelper, [] { alongWall = wallTrigger = false; }),
        toggle("Play Space Drag [Grips]", Need::Move, [](Frame& f) {
            static Vec3 last[2];
            for (bool left : {false, true}) {
                Vec3 reach = (left ? f.left : f.right).pos - f.head.pos;
                if (left ? f.in.leftGrab && f.was.leftGrab : f.in.rightGrab && f.was.rightGrab) f.vel = f.vel - (reach - last[left]) * 10;
                last[left] = reach;
            }
        }),
        handMod<autoWalk>("Auto Walk [LS]", kAutoHands), handMod<funnyRun>("Auto Funny Run [RG]", kAutoHands),
        handMod<climb<true>>("Auto Pinch Climb [RG]", kAutoHands), handMod<climb<false>>("Auto Elevator Climb [RG]", kAutoHands),
        handMod<flickJump>("Flick Jump [A]"), handMod<throwHands>("Throw Controllers [X / A]", kAutoHands),
        handMod<flickHands>("Controller Flick [X / A]", kAutoHands), handMod<flipHands>("Flip Hands"),
        handMod<freezeHand<true>>("Freeze Left Hand"), handMod<freezeHand<false>>("Freeze Right Hand"),
        toggle("Lock Height", Need::Move, [](Frame& f) { f.vel.y = kGravity * f.dt; }),
        toggle("Clockwise Rotating Playspace", Need::Turn, [](Frame& f) { game::turn(40 * f.dt); }, nullptr, nullptr, kTurn),
        toggle("Counter Clockwise Rotating Playspace", Need::Turn, [](Frame& f) { game::turn(-40 * f.dt); }, nullptr, nullptr, kTurn),
        toggle("Zero Gravity Menu", Need::Move, [](Frame& f) { if (menuOpen) push(f, kUp * kGravity); }),
        toggle("Freeze Player in Menu", Need::Move, [](Frame& f) { if (menuOpen) f.vel = kUp * (kGravity * f.dt); }),
        toggle("Rumble", Need::None, [](Frame&) {
            static Every ready;
            if (ready(0.05)) for (bool left : {true, false}) game::vibrate(left, 1, 0.06f);
        }),
        handMod<tinyHands>("Tiny Hands"), handMod<giantHands>("Giant Hands"),
        handMod<wideHands>("Wide Hands"), handMod<crossedHands>("Crossed Hands"),
        handMod<highHands>("High Hands"), handMod<lowHands>("Low Hands"),
        handMod<orbitHands>("Hand Orbit [RG]"), handMod<waveHands>("Wave Hands [RG]"),
        toggle("Stick Spin [LS]", Need::Turn, [](Frame& f) {
            if (std::fabs(f.in.leftStick.x) > 0.3f) game::turn(f.in.leftStick.x * 180 * f.dt);
        }, nullptr, nullptr, kTurn),
        toggle("Trigger Spin [RT]", Need::Turn, [](Frame& f) {
            if (f.in.rightTrigger > 0.5f) game::turn(300 * f.dt);
        }, nullptr, nullptr, kTurn),
    }});

    all.push_back(soundCategory());
    for (auto& m : soundboard::soundboardCategory().mods) all.back().mods.push_back(std::move(m));  // Soundboard lives in the Sound tab
    all.push_back(micCategory());

    all.push_back({"Info Display", {
        flag<&hudSpeed>("Speed"), flag<&hudHeight>("Height"), flag<&hudFps>("FPS"), flag<&hudClock>("Clock"),
        flag<&hudLobby>("Lobby Type"), flag<&hudTravel>("Distance Travelled"), flag<&hudCompass>("Compass"),
        toggle("Stopwatch", Need::None, nullptr, clearFlag<&hudTimer>, [] { hudTimer = true; timerStart = clock_; }),
        flag<&hudCoords>("Coordinate Overlay"), flag<&hudPlaytime>("Playtime Overlay"), flag<&hudFrames>("Frame Counter Overlay"),
        flag<&hudFrameTime>("Frametime Counter"), flag<&hudAverage>("Average FPS Counter"), flag<&hudMemory>("Memory Overlay"), flag<&hudAngle>("Angle Overlay"),
        action("Reset Distance", Need::None, [](Frame&) { travelled = 0; }),
        flag<&hudKmh>("Speed in km/h"),
        flag<&hudVel>("Velocity XYZ"),
        toggle("Highest Speed", Need::None, nullptr, [] { hudTop = false; topSpeed = 0; }, [] { hudTop = true; topSpeed = 0; }),
        flag<&hudHand>("Hand Speed"),
    }});

    all.push_back({"Performance", {
        choice("Hz", &hz, {"Default", "144", "120", "90", "80", "72", "60", "45", "30"}, Need::None, [](Frame&) { applyRate(kRates[hz]); }),
        toggle("Low Detail Models", Need::Lod, nullptr, restoreQuality<&oldLod, Quality::Lod>, [] { oldLod = game::quality(Quality::Lod); game::setQuality(Quality::Lod, 0.4f); }, kGraphics),
        toggle("Potato Textures", Need::Textures, nullptr, restoreQuality<&oldTexture, Quality::TextureLimit>, lowerQuality<&oldTexture, Quality::TextureLimit, 3>, kGraphics),
        toggle("No Edge Smoothing", Need::Smoothing, nullptr, restoreQuality<&oldSmoothing, Quality::AntiAliasing>, lowerQuality<&oldSmoothing, Quality::AntiAliasing, 0>, kGraphics),
        toggle("Short View Distance", Need::View, nullptr, [] { game::setViewDistance(oldView); }, [] { oldView = game::viewDistance(); game::setViewDistance(60); }, kGraphics),
        toggle("Potato Graphics", Need::Graphics, nullptr, restoreGfx, [] { applyGfx(0.25f, 3, 0, 45); }, kGraphics),
        toggle("Ultra Graphics", Need::Graphics, nullptr, restoreGfx, [] { applyGfx(2.0f, 0, 2, 500); }, kGraphics),
        toggle("Mute Game", Need::Volume, nullptr, [] { game::setVolume(1); }, [] { game::setVolume(0); }, kSound),
        toggle("Half Volume", Need::Volume, nullptr, [] { game::setVolume(1); }, [] { game::setVolume(0.5f); }, kSound),
        toggle("High Detail Models", Need::Lod, nullptr, restoreQuality<&oldLod, Quality::Lod>, [] { oldLod = game::quality(Quality::Lod); game::setQuality(Quality::Lod, 1.8f); }, kGraphics),
        toggle("Crisp Edges", Need::Smoothing, nullptr, restoreQuality<&oldSmoothing, Quality::AntiAliasing>, [] { oldSmoothing = game::quality(Quality::AntiAliasing); game::setQuality(Quality::AntiAliasing, 8); }, kGraphics),
        toggle("Far View Distance", Need::View, nullptr, [] { game::setViewDistance(oldView); }, [] { oldView = game::viewDistance(); game::setViewDistance(1000); }, kGraphics),
    }});

    all.push_back({"Menu Settings", {
        action("Turn Everything Off", Need::None, [](Frame&) { turnAllOff(); }),
        flag<&menuSettings.imgui>("ImGui Menu", Need::Panel),
        choice("Language", &menuSettings.language, {"English", "Deutsch", "Español"}),
        choice("Theme", &menuSettings.theme, {"HyperViper", "ii Orange", "Midnight", "Ocean", "Forest", "Bubblegum", "Blood", "Grape", "Hacker",
                                             "Sunset", "Ice", "Gold", "Cyberpunk", "Mint", "Lavender", "Mono Light",
                                             "Crimson", "Volcano", "Emerald", "Aqua", "Sky", "Candy", "Rose Gold", "Peach",
                                             "Amethyst", "Galaxy", "Matrix", "Vaporwave", "Coffee", "Steel", "Snow", "Noir"}),
        choice("Menu Design", &menuSettings.design, {"Gradient", "Flat", "Glass", "Neon", "Mono"}),
        flag<&menuSettings.rainbow>("Rainbow Menu"),
        choice("Menu Size", &menuSettings.size, {"Small", "Normal", "Big"}),
        choice("Click Sound", &menuSettings.sound, {"Creamy", "Click", "Can"}),
        choice("Click Volume", &menuSettings.volume, {"Off", "Quiet", "Normal", "Loud"}),
        choice("Vibration", &menuSettings.haptics, {"Off", "Normal", "Strong"}),
        flag<&menuSettings.rightHand>("Right Hand Menu [B]"),
        flag<&menuSettings.flip>("Flip Menu"),
        flag<&menuSettings.outline>("Outline Menu"),
        flag<&menuSettings.checkboxes>("Checkbox Buttons"),
        flag<&menuSettings.rainbowText>("Rainbow Text"),
        flag<&menuSettings.lower>("Lowercase Mode", Need::None, kCase),
        flag<&menuSettings.upper>("Uppercase Mode", Need::None, kCase),
        flag<&menuSettings.smallCaps>("Small-Caps Text", Need::None, kCase),
        flag<&menuSettings.underline>("Underline Text"),
        flag<&menuSettings.strike>("Strikethrough Text"),
        flag<&menuSettings.hidePointer>("Hide Pointer"),
        flag<&menuSettings.hidePages>("Disable Page Number"),
        flag<&menuSettings.hideTitle>("Disable Menu Title"),
        flag<&menuSettings.hideLeave>("Disable Disconnect Button"),
        flag<&menuSettings.hideSearch>("Disable Search Button"),
        flag<&menuSettings.hideReturn>("Disable Return Button"),
        flag<&menuSettings.alphabetical>("Alphabetize Menu"),
        flag<&menuSettings.slowFade>("Slow Gradient Fade"),
        flag<&menuSettings.flipFade>("Flip Gradients"),
        flag<&menuSettings.swapColors>("Swap Button Colors"),
        flag<&menuSettings.slowFps>("Slow FPS Counter"),
        flag<&menuSettings.gripless>("Gripless Guns"),
        flag<&menuSettings.triggerless>("Triggerless Guns"),
        flag<&menuSettings.gunLeft>("Swap Gun Hand"),
        flag<&menuSettings.smoothDot>("Smooth Gun Pointer"),
        toggle("Hide Enabled Mods List", Need::None, nullptr, [] { menuSettings.showList = true; }, [] { menuSettings.showList = false; }),
        toggle("Hide FPS", Need::None, nullptr, [] { menuSettings.showFps = true; }, [] { menuSettings.showFps = false; }),
        flag<&menuSettings.streamerMode>("Streamer Mode"),
        flag<&menuSettings.streamChat>("Stream Chat [R3]"),
        flag<&menuSettings.playerPlatforms>("Player Platforms"),
        flag<&menuSettings.hidePlatformsIcon>("Hide S/M Icon"),
    }, true});
    return all;
}

void setRunning(Mod& m, bool on) {
    if (m.running == on) return;
    m.running = on;
    if (on ? m.on : m.off) (on ? m.on : m.off)();
}

// ---- Saving ----
// One line per item, by name, so the file still works after mods are added or moved.
std::string savePath, guardPath;
bool guardWanted = false;
double guardUntil = 0;
void endGuard() {
    if (guardUntil != 0) std::remove(guardPath.c_str());
    guardUntil = 0;
}

void save() {
    if (savePath.empty()) return;
    std::string temp = savePath + ".new";
    {
        std::ofstream out(temp, std::ios::binary);
        for (auto& c : categories())
            for (auto& m : c.mods) {
                if (m.kind == Mod::Choice) {
                    std::string value;
                    if (m.choiceName) value = m.choiceName();
                    else if (m.value && *m.value >= 0 && static_cast<size_t>(*m.value) < m.options.size())
                        value = m.options[static_cast<size_t>(*m.value)];
                    if (!value.empty()) out << m.name << '\t' << value << '\n';
                }
                if (m.kind == Mod::Toggle && m.enabled) out << m.name << "\ton\n";
            }
        for (size_t i = 0; i < spots.size(); i++) {
            if (!spots[i].set) continue;
            char line[192];
            std::snprintf(line, sizeof line, "@spot%zu\t%s %.9g %.9g %.9g\n", i + 1, spots[i].map.c_str(),
                          static_cast<double>(spots[i].pos.x), static_cast<double>(spots[i].pos.y),
                          static_cast<double>(spots[i].pos.z));
            out << line;
        }
        if (!out.flush()) { LOGE("couldn't save settings"); return; }
    }
    // Replaced in one step, so closing the game midway can't leave half a file.
    std::error_code error;
    std::filesystem::rename(temp, savePath, error);
    if (error) LOGE("couldn't save settings");
}

}  // namespace

double frameWait(double now) {
    if (!holdBack) return 0;
    double period = framePeriod;
    nextFrame += period;
    if (nextFrame < now - period || nextFrame > now + period) nextFrame = now;  // just started, or fell behind
    return std::max(0.0, nextFrame - now);
}

void changeMovement(bool rightGrab) {
    restoreMovement();
    if (speedBoost || (gripBoost && rightGrab) || uncapped || alwaysMax || noJumps) {
        // Never slower than the game's own speed, which goes up when you're tagged
        float most = game::tune(Tune::MaxJumpSpeed), multiplier = game::tune(Tune::JumpMultiplier);
        if (speedBoost || (gripBoost && rightGrab)) {
            most = std::max(most, kBoosts[boost][0]);
            multiplier = std::max(multiplier, kBoosts[boost][1]);
        }
        if (uncapped) most = 1000;
        if (alwaysMax) multiplier = 99999;
        if (noJumps) most = 0;
        change(Tune::MaxJumpSpeed, most);
        change(Tune::JumpMultiplier, multiplier);
    }
    if (slideControl) change(Tune::SlideControl, 1);
    if (slippery) game::slipThisFrame();
    // A surface counts as slippery if it's above both of these, and nothing is above 1
    if (grippy) { change(Tune::SlideFactor, 1); change(Tune::IceThreshold, 1); }
}
void restoreMovement() {
    for (auto& [tune, value] : changed) game::setTune(tune, value);
    changed.clear();
}

bool predictionsOn() { return predictions || picoHands || !handSteps.empty(); }

namespace {
struct TrackedHand { Vec3 last, velocity, offset; };
TrackedHand trackedHands[2];
}

void predictHands(double now, game::Input const& in) {
    static double before = -1;
    float dt = static_cast<float>(now - before);
    bool fresh = before < 0 || dt > 0.2f;  // just switched on, or the game paused
    before = now;
    auto head = game::head();
    if (!head || dt <= 0) return;
    Hands all{{}, {}, *head, in, now, std::min(dt, 0.05f)};
    Vec3 real[2];
    bool found[2]{};
    for (bool left : {false, true}) {
        auto at = game::controller(left);
        if (!at) continue;
        auto& h = trackedHands[left];
        Vec3 reach = *at - head->pos;  // from the head, so flying or falling doesn't count
        if (fresh) h.velocity = {};
        else h.velocity = h.velocity + ((reach - h.last) * (1 / dt) - h.velocity) * std::min(1.0f, dt / (picoHands ? 0.07f : 0.04f));
        h.last = reach;
        // Pico 4 Physics is an imitation: Pico's tracking is known for hands that lead a swing and
        // glide past the point where you stop. The slower average above gives that glide.
        Vec3 ahead = h.velocity * (picoHands ? 0.035f : predictions ? kPredictions[predictionAmount] : 0);
        if (float n = length(ahead); n > 1) ahead = ahead * (1 / n);
        found[left] = true;
        real[left] = *at;
        all.at[left] = *at + ahead;
        all.speed[left] = h.velocity;
    }
    if (found[0] && found[1]) for (auto step : handSteps) step(all);
    for (bool left : {false, true}) {
        if (!found[left]) continue;
        trackedHands[left].offset = all.at[left] - real[left];
        game::setController(left, all.at[left]);
    }
}

void restoreHands() {
    for (bool left : {false, true}) {
        auto& h = trackedHands[left];
        if (length(h.offset) > 0)
            if (auto at = game::controller(left)) game::setController(left, *at - h.offset);
        h.offset = {};
    }
}

std::vector<Category>& categories() {
    static std::vector<Category> all = build();
    return all;
}

void press(Mod& m, Frame& f) {
    if (!game::has(m.need)) return;
    clock_ = f.time;
    if (m.kind == Mod::Choice) *m.value = (*m.value + 1) % static_cast<int>(m.options.size());
    if (m.kind == Mod::Toggle) {
        // Switch off the rest of the group first, so what they changed is restored before
        // this one records the original values.
        if (!m.enabled && m.group)
            for (auto& c : categories())
                for (auto& other : c.mods)
                    if (&other != &m && other.group == m.group) { other.enabled = false; setRunning(other, false); }
        m.enabled = !m.enabled;
        setRunning(m, m.enabled);
    } else if (m.tick) {
        m.tick(f);
    }
    save();  // also after an action, because Reset Rig switches mods off
}

void pauseMods() {
    endGuard();
    for (auto& c : categories())
        if (!c.alwaysAllowed && !c.publicTag)
            for (auto& m : c.mods) setRunning(m, false);
    for (auto* p : {&ice, &leftovers, &builds, &drawing, &trails, &crumbs, &sparks, &floors, &shots, &dropped, &bridges, &streaks}) p->clear();
    clearEsp();
    soundboard::stopAll();
    game::setCollisions(true);
    hudText.destroy();
    listText.destroy();
    applyRate(0);
}

void resumeMods() {
    if (guardWanted) {
        std::ofstream guard(guardPath);
        guardUntil = -1;  // the time is set on the first frame
        guardWanted = false;
    }
    for (auto& c : categories())
        for (auto& m : c.mods)
            if (m.enabled) setRunning(m, true);
    if (hz) applyRate(kRates[hz]);
}

void turnAllOff() {
    pauseMods();
    for (auto& c : categories())
        if (!c.alwaysAllowed)
            for (auto& m : c.mods) {
                if (c.publicTag) setRunning(m, false);  // pauseMods leaves Tag on across lobbies
                m.enabled = false;
            }
    hz = 0;
    save();
}

void loadMods(std::string const& path, std::string const& oldPath) {
    savePath = path;
    guardPath = path + ".starting";
    // Still there from last time means the game closed within seconds of switching mods on.
    // One of them may be crashing it, so keep the settings but leave the mods off.
    bool crashed = std::ifstream(guardPath).good();
    bool renamed = !std::ifstream(path).good();
    for (auto& s : spots) { s.set = false; s.pos = {}; s.map.clear(); s.marker.destroy(); }
    std::ifstream in(renamed ? oldPath : path, std::ios::binary);
    int count = 0;
    for (std::string line; std::getline(in, line);) {
        size_t tab = line.find('\t');
        if (tab == line.npos) continue;
        std::string name = line.substr(0, tab), value = line.substr(tab + 1);
        if (renamed && name == "Theme") continue;  // start on the new main theme
        if (name.size() == 6 && name.compare(0, 5, "@spot") == 0 && name[5] >= '1' && name[5] <= '3') {
            float x = 0, y = 0, z = 0;
            char map[48] = "";
            bool valid = std::sscanf(value.c_str(), "%47s %f %f %f", map, &x, &y, &z) == 4;
            if (!valid) {
                map[0] = '\0';
                valid = std::sscanf(value.c_str(), "%f %f %f", &x, &y, &z) == 3;  // files before v1.0.3
            }
            if (valid && std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) {
                auto& s = spots[static_cast<size_t>(name[5] - '1')];
                s.set = true;
                s.pos = {x, y, z};
                s.map = map;
            }
            continue;
        }
        for (auto& c : categories())
            for (auto& m : c.mods) {
                if (m.name != name) continue;
                if (m.kind == Mod::Choice) {
                    bool found = false;
                    for (size_t i = 0; i < m.options.size(); i++)
                        if (value == m.options[i]) { *m.value = static_cast<int>(i); found = true; break; }
                    if (!found && m.restoreChoice) m.restoreChoice(value);
                }
                if (m.kind != Mod::Toggle || !game::has(m.need) || (crashed && !c.alwaysAllowed)) continue;
                if (m.group)
                    for (auto& c2 : categories())
                        for (auto& other : c2.mods)
                            if (&other != &m && other.group == m.group) { other.enabled = false; setRunning(other, false); }
                m.enabled = true;
                count++;
                if (c.alwaysAllowed || c.publicTag) setRunning(m, true);
            }
    }
    if (crashed) hz = 0;
    if (crashed) LOGI("the game closed right after mods came on last time, so they stay off");
    else LOGI("restored %d saved mods", count);
    std::remove(guardPath.c_str());
    guardWanted = count > 0 && !crashed;
}

void tickPublicMods(Frame& f) {
    for (auto& c : categories())
        if (c.publicTag)
            for (auto& m : c.mods)
                if (m.running && m.tick) m.tick(f);
    enabledList(f);  // Tag mods running in a public lobby still show top left (unless Streamer Mode hides it)
}

void tickMods(Frame& f) {
    clock_ = f.time;
    static Vec3 before = f.pos;
    float step = length(f.pos - before);
    if (step < 5) travelled += step;  // ignore teleports
    before = f.pos;
    fps += (1 / f.dt - fps) * 0.05f;
    if (session.start < 0) session.start = f.time;
    session.frames++;
    noclipWanted = false;
    rigInput(f);
    soundboard::tick(f);  // refresh the imported sound list and start finished downloads
    for (auto& c : categories())
        for (auto& m : c.mods)
            if (m.running && m.tick) m.tick(f);
    game::setCollisions(!noclipWanted);
    for (auto* p : {&ice, &leftovers, &trails, &crumbs, &sparks, &floors, &shots, &bridges, &streaks}) p->expire();
    hud(f);
    enabledList(f);
    if (guardUntil < 0) guardUntil = f.time + 10;
    if (guardUntil > 0 && f.time > guardUntil) endGuard();
}
