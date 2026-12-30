// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the real menu and mods against a simulated game, on a PC. See README.md.
#include <cstring>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <unordered_map>

#include "about.hpp"
#include "game.hpp"
#include "imgui_menu.hpp"
#include "lang.hpp"
#include "menu_state.hpp"
#include "mod.hpp"
#include "mods.hpp"
#include "soundboard.hpp"
#include "stream.hpp"
#include "vtable.hpp"

static int failures = 0;
#define CHECK(x) ((x) ? void() : (failures++, void(std::printf("FAILED line %d: %s\n", __LINE__, #x))))

// ---- Simulated game ----
struct Il2CppObject { bool alive = true, visible = true, isText = false; game::Shape shape = game::Shape::Cube; Pose pose; Vec3 size; Color color; std::string text; };
static std::set<Il2CppObject*> live;
namespace il2cpp {
Ref::Ref(Il2CppObject* o) : handle_(reinterpret_cast<uintptr_t>(o)) {}
Ref& Ref::operator=(Ref&& o) noexcept { if (this != &o) { handle_ = o.handle_; o.handle_ = 0; } return *this; }
void Ref::reset() { handle_ = 0; }
Il2CppObject* Ref::get() const { return reinterpret_cast<Il2CppObject*>(handle_); }
}  // namespace il2cpp

namespace sim {
LobbyInfo lobby{true, true, "forest;DEFAULT;Infection;;"};
game::Input in{};
Pose head{{0, 2, 0}, {}}, left{{-0.3f, 1.7f, 0.4f}, {}}, right{{5, 5, 5}, {}};
Vec3 vel, pos{0, 1, 0};
float tunes[5]{6.5f, 1.1f, 0.00425f, 0.03f, 0.5f}, used[5]{}, gameSpeed = 6.5f, arm = 1, timeScale = 1, volume = 1, view = 500, fov = 90, quality[3]{1, 0, 4};
int pcmPlays = 0, pcmRate = 0, pcmSamples = 0;
float pcmVolume = 0;
std::string pcmKey;
bool slip = false, slipped = false, collisions = true, loaded = true;
bool touching = false, frozen = false, bright = false, fog = false, weather = false;
Vec3 hands[2]{{0.3f, 1.7f, 0.4f}, {-0.3f, 1.7f, 0.4f}};
float rate = 90;
std::vector<float> rates{72, 80, 90, 120};
int clicks = 0, leaves = 0, changes = 0;
std::set<game::Need> missing;
game::RigPose rig{{}, {}, {}, {}, euler(0, 0, 90), euler(0, 0, -90)};  // your monkey, as others see it
std::vector<game::PlayerLabel> players;  // other players for the Steam/Meta labels
std::vector<game::PlayerInfo> infos;  // other players for Info ESP
std::vector<std::pair<int, bool>> heard;  // sounds: number, left hand
bool micThere = true, recording = true, echo = false;
int restarts = 0;
game::MicQuality mic{16000, 20000};
bool rigFirst = true;  // whether the game poses your monkey before or after it moves you
bool tagged = true;  // whether the game says you are It
bool tagHost = false;  // whether the fake game says you are master client
bool tagTargetNone = false;  // aiming at nothing for the Tag Gun visual test
int tagReports = 0, tagSelfs = 0, jumps = 0;
float wallAt = -1;  // something this close in every direction, facing wallNormal
Vec3 wallNormal{0, 1, 0};
// Body tracking, like GorillaIK: your torso's real direction, stored compared to your monkey's
bool tracking = false, bending = false, bendFirst = false;
Quat torso;
game::Torso bend;
Quat seenTorso() { return rig.body.rot * (bending ? bend.body : Quat{}); }  // what everyone sees
size_t peak = 0;
struct { bool made = false, visible = false, works = true; Pose pose; float scale = 1; game::PanelMesh mesh; } panel, infoPanel;  // the ImGui Menu, the Info ESP labels
}  // namespace sim

namespace game {
bool has(Need n) { return n == Need::InfoEsp ? has(Need::Players) && has(Need::Panel) : !sim::missing.contains(n); }
LobbyInfo lobbyInfo() { return sim::lobby; }
std::optional<Input> input() { return sim::loaded ? std::optional(sim::in) : std::nullopt; }
std::optional<Pose> hand(bool l) { return l ? sim::left : sim::right; }
std::optional<Pose> head() { return sim::head; }
Vec3 velocity() { return sim::vel; }
void setVelocity(Vec3 v) { sim::vel = v; sim::changes++; }
Vec3 position() { return sim::pos; }
void setPosition(Vec3 p) {
    if (length(p - sim::pos) > 2) sim::vel = {};  // like the game's own teleport
    sim::pos = p;
    sim::changes++;
}
void slipThisFrame() { sim::slip = true; sim::changes++; }
void setCollisions(bool on) { if (on != sim::collisions) sim::changes++; sim::collisions = on; }
void turn(float) { sim::changes++; }
bool touching(bool) { return sim::touching; }
float tune(Tune t) { return sim::tunes[int(t)]; }
void setTune(Tune t, float v) { sim::tunes[int(t)] = v; sim::changes++; }
void setFrozen(bool on) { sim::frozen = on; sim::changes++; }
void setArmLength(float m) { sim::arm = m; sim::changes++; }
std::optional<Vec3> raycast(Vec3 from, Vec3 d, float far, Vec3* normal) {
    if (sim::wallAt >= 0) {
        if (far < sim::wallAt) return std::nullopt;
        if (normal) *normal = sim::wallNormal;
        return from + d * sim::wallAt;
    }
    if (far < 10) return std::nullopt;
    if (normal) *normal = d * -1;
    return from + d * 10;
}
bool tagReady() { return sim::tagged; }
float tagRange() { return 6.0f; }
bool tagHost() { return sim::tagHost; }
std::optional<Vec3> tagTarget(Vec3 from, Vec3 d, float far) {
    if (sim::tagTargetNone || far < 1.0f) return std::nullopt;
    return from + normalized(d) * std::min(far, 5.0f);
}
std::string tagAimReport(Vec3, Vec3, float) { return "aim test"; }
bool reportTag(Vec3 from, Vec3 d, float far) {
    if (!sim::tagged) return false;
    auto t = tagTarget(from, d, far);
    if (!t) return false;
    sim::tagReports++;
    sim::changes++;
    return true;
}
int reportTagsNear(Vec3, float far) {
    if (!sim::tagged || far <= 0) return 0;
    sim::tagReports++;
    sim::changes++;
    return 1;
}
bool tagSelf() {
    if (!sim::tagHost) return false;  // the game refuses self tags unless you are master client
    sim::tagSelfs++;
    sim::changes++;
    return true;
}
std::vector<PlayerLabel> playerPlatforms() { return sim::players; }
std::vector<PlayerInfo> playerInfos() {
    if (!sim::infos.empty()) return sim::infos;
    return {{{12, 2.1f, 0}, "Steam", 72}};  // one test player, like playerBones
}
std::vector<PlayerBones> playerBones() {
    std::vector<PlayerBones> out;
    if (!sim::players.empty()) {
        for (auto& p : sim::players)
            out.push_back({{p.at.x, p.at.y - 1.15f, p.at.z}, p.at, {p.at.x - 0.4f, p.at.y - 0.6f, p.at.z}, {p.at.x + 0.4f, p.at.y - 0.6f, p.at.z}, p.platform});
    } else {
        out.push_back({{12, 1, 0}, {12, 2.1f, 0}, {11.6f, 1.4f, 0}, {12.4f, 1.4f, 0}, "Steam"});
    }
    return out;
}
std::string tagDiagnostics() { return "test"; }
std::optional<RigPose> rig() { return sim::rig; }
void setRig(RigPose const& r) { sim::rig = r; sim::changes++; }
void rigTeleported() { sim::jumps++; }
void watchRig(void (*)(), void (*)(), bool (*)()) {}
Torso torso() { return sim::bending ? Torso{Torso::Held, sim::bend.body, sim::bend.leftElbow, sim::bend.rightElbow} : Torso{Torso::Straight, {}, {}, {}}; }
void trackTorso() {
    sim::bending = sim::tracking;
    if (sim::tracking) sim::bend = {Torso::Held, inverse(sim::rig.body.rot) * sim::torso, sim::left.pos, sim::right.pos};
}
void setTorso(Torso const& t) {
    if (t.kind == Torso::Live) return;
    sim::bending = sim::bending && t.kind == Torso::Held;
    if (sim::bending) sim::bend = t;
}
void vibrate(bool, float s, float) { if (s == 1) sim::changes++; }
void leaveLobby() { sim::leaves++; }
void setTimeScale(float s) { sim::timeScale = s; sim::changes++; }
void setTimeOfDay(int) { sim::changes++; }
void stepTimeOfDay(int) { sim::changes++; }
void resetTimeOfDay() { sim::changes++; }
void setRain(bool) { sim::weather = true; sim::changes++; }
void resetWeather() { sim::weather = false; }
void setFog(Color, float, float, float) { sim::fog = true; sim::changes++; }
void resetFog() { sim::fog = false; }
void setFullbright(bool on) { sim::bright = on; sim::changes++; }
float viewDistance() { return sim::view; }
void setViewDistance(float d) { sim::view = d; sim::changes++; }
float fieldOfView() { return sim::fov; }
void setFieldOfView(float d) { sim::fov = d; sim::changes++; }
float quality(Quality q) { return sim::quality[int(q)]; }
void setQuality(Quality q, float v) { sim::quality[int(q)] = v; sim::changes++; }
float displayRate() { return sim::rate; }
std::vector<float> displayRates() { return sim::rates; }
void setDisplayRate(float r) { if (std::find(sim::rates.begin(), sim::rates.end(), r) != sim::rates.end()) sim::rate = r; }
void setVolume(float v) { sim::volume = v; sim::changes++; }
void playClick(int, float) { sim::clicks++; }
bool playPcm(std::string const& key, std::vector<float> const& samples, int rate, float volume) {
    if (samples.empty() || rate <= 0) return false;
    sim::pcmPlays++;
    sim::pcmKey = key;
    sim::pcmSamples = static_cast<int>(samples.size());
    sim::pcmRate = rate;
    sim::pcmVolume = volume;
    sim::changes++;
    return true;
}
void stopPcm() { sim::changes++; }
void playGameSound(int id, bool left, float v) { sim::heard.emplace_back(id, left); sim::changes++; CHECK(id >= 0 && id < 340 && v <= 0.6f); }
std::optional<bool> micRecording() { return sim::micThere ? std::optional(sim::recording) : std::nullopt; }
void setMicRecording(bool on) { sim::recording = on; }
void restartMic() { sim::recording = true; sim::restarts++; }  // the real one starts it again too
void setMicEcho(bool on) { sim::echo = on; }
std::optional<MicQuality> micQuality() { return sim::micThere ? std::optional(sim::mic) : std::nullopt; }
void setMicQuality(MicQuality q) { sim::mic = q; sim::changes++; }

std::optional<Vec3> controller(bool l) { return sim::hands[l]; }
void setController(bool l, Vec3 p) { sim::hands[l] = p; sim::changes++; }

static Il2CppObject* make() { auto* o = new Il2CppObject; live.insert(o); sim::peak = std::max(sim::peak, live.size()); return o; }
Object Object::shape(Shape s, Vec3 size, Color c, bool) { Object o; auto* p = make(); p->shape = s; p->size = size; p->color = c; o.object_ = il2cpp::Ref(p); return o; }
Object Object::text(Vec2 size, Color c, bool) { Object o = shape(Shape::Cube, {size.x, size.y, 0}, c, false); o.object_.get()->isText = true; return o; }
bool Object::alive() const { return object_.get() && object_.get()->alive; }
void Object::destroy() { if (alive()) { object_.get()->alive = false; live.erase(object_.get()); } object_.reset(); }
void Object::setPose(Pose p) { if (alive()) object_.get()->pose = p; }
void Object::setSize(Vec3 s) { if (alive() && !object_.get()->isText) object_.get()->size = s; }
void Object::setColor(Color c) { if (alive()) object_.get()->color = c; }
void Object::setVisible(bool on) { if (alive()) object_.get()->visible = on; }
void Object::setText(std::string const& s) { if (alive()) object_.get()->text = s; }
void Object::addPhysics(Vec3) {}
namespace {
std::unordered_map<Panel const*, bool> panelOverWalls;  // per Panel: true for Info ESP panels
bool panelState(Panel const* p, bool& kind) {
    auto it = panelOverWalls.find(p);
    if (it == panelOverWalls.end()) return false;
    kind = it->second;
    return true;
}
}  // namespace
bool Panel::create(unsigned char const* pixels, int w, int h, bool overWalls) {
    panelOverWalls[this] = overWalls;
    auto& st = overWalls ? sim::infoPanel : sim::panel;
    if (!st.works) return false;
    std::ofstream("letters.raw", std::ios::binary).write(reinterpret_cast<char const*>(pixels), w * h * 4);
    std::ofstream("letters.txt") << w << ' ' << h;
    return st.made = true;
}
bool Panel::alive() const {
    bool walls = false;
    if (!panelState(this, walls)) return false;
    return (walls ? sim::infoPanel : sim::panel).made;
}
void Panel::setMesh(PanelMesh const& m) {
    bool walls = false;
    if (!panelState(this, walls)) return;
    (walls ? sim::infoPanel : sim::panel).mesh = m;
    if (walls && !m.at.empty()) sim::changes++;  // Info ESP drew labels: counts as an effect
}
void Panel::setPose(Pose p, float scale) {
    bool walls = false;
    if (!panelState(this, walls)) return;
    auto& st = walls ? sim::infoPanel : sim::panel;
    st.pose = p, st.scale = scale;
}
void Panel::setVisible(bool on) {
    bool walls = false;
    if (panelState(this, walls)) (walls ? sim::infoPanel : sim::panel).visible = on;
}
}  // namespace game

static double now = 1;
// Like VRRig.PostTick: from your headset, but the head's place also depends on how it was turned last time
static game::RigPose naturalRig(Quat headBefore) {
    Pose head{sim::head.pos + rotate(headBefore, {0, 0.1f, 0}), sim::head.rot};
    return {{sim::head.pos, yaw(yawOf(sim::head.rot))}, head, {sim::left.pos, sim::left.rot * sim::rig.leftTwist},
            {sim::right.pos, sim::right.rot * sim::rig.rightTwist}, sim::rig.leftTwist, sim::rig.rightTwist};
}
static void postTick() {
    beforeRig();
    sim::rig = naturalRig(sim::rig.head.rot);
    afterRig();
}
static void bend() { if (!beforeBend()) game::trackTorso(); }
static float difference(game::RigPose const& a, game::RigPose const& b) {
    float most = 0;
    for (auto p : {&game::RigPose::body, &game::RigPose::head, &game::RigPose::left, &game::RigPose::right})
        // The game shows only how the head is turned, not where it is
        most = std::max({most, p == &game::RigPose::head ? 0 : length((a.*p).pos - (b.*p).pos), angleBetween((a.*p).rot, (b.*p).rot) / 57});
    return most;
}
static float rigOff() {
    float torso = sim::tracking ? angleBetween(sim::seenTorso(), sim::torso) / 57 : 0;
    return std::max(torso, difference(sim::rig, naturalRig(sim::head.rot)));
}  // 0 = posed normally
static void frames(int n) {
    for (int i = 0; i < n; i++) {
        now += 1 / 72.0;
        // The real game writes both speeds every frame, before it moves you
        sim::tunes[0] = sim::gameSpeed;
        sim::tunes[1] = 1.1f;
        sim::slip = false;
        beforeMovement(now);
        std::copy(std::begin(sim::tunes), std::end(sim::tunes), sim::used);
        sim::slipped = sim::slip;
        if (sim::bendFirst) bend();
        if (sim::rigFirst) postTick();
        modFrame(now);
        if (!sim::rigFirst) postTick();
        if (!sim::bendFirst) bend();
    }
}

static void touch(int button) {
    float scale = menu::kScales[size_t(menuSettings.size)];
    sim::in.y = true;
    sim::right = {{5, 5, 5}, {}};
    frames(16);
    sim::right.pos = (sim::left * Pose{menu::box(button).pos * scale, {}}).pos - menu::kFingertip;
    frames(2);
    sim::right = {{5, 5, 5}, {}};
    frames(1);
}
static std::string rowText(int button) {
    float scale = menu::kScales[size_t(menuSettings.size)];
    for (auto* o : live) {
        if (!o->isText || !o->visible) continue;
        Vec3 off = rotate(inverse(sim::left.rot), o->pose.pos - sim::left.pos) - menu::label(button).pos * scale;
        // A button that was just pressed is pushed in a little
        if (std::fabs(off.y) < 1e-4f && std::fabs(off.z) < 1e-4f && off.x < 1e-4f && off.x > -0.0031f * scale) return o->text;
    }
    return "";
}
static void dump(char const* file) {  // for tests/render.py
    std::ofstream out(file);
    Quat back = inverse(sim::left.rot);
    for (auto* o : live) {
        if (!o->visible) continue;
        Vec3 p = rotate(back, o->pose.pos - sim::left.pos);
        std::string words = o->text;
        if (words.find('\n') != words.npos && std::fabs(p.x - 0.064f) > 0.001f) continue;  // the enabled mods list
        for (size_t at; (at = words.find('\n')) != words.npos;) words.replace(at, 1, "|");
        Vec3 s = o->size;
        if (o->shape == game::Shape::Column) s = {s.y * 2, s.x, s.z};  // turned to face you
        out << (o->isText ? "text" : o->shape == game::Shape::Cube ? "cube" : "round") << '\t'
            << p.x << '\t' << p.y << '\t' << p.z << '\t' << s.x << '\t' << s.y << '\t'
            << s.z << '\t' << o->color.r << '\t' << o->color.g << '\t' << o->color.b << '\t' << words << '\n';
    }
}
static bool restored() {
    return sim::tunes[0] == 6.5f && sim::tunes[1] == 1.1f && sim::tunes[2] == 0.00425f && sim::tunes[3] == 0.03f && sim::tunes[4] == 0.5f && sim::collisions && sim::mic.rate == 16000 && sim::mic.bits == 20000 &&
           sim::arm == 1 && sim::timeScale == 1 && sim::volume == 1 && sim::view == 500 && sim::quality[0] == 1 &&
           sim::quality[1] == 0 && sim::quality[2] == 4 && !sim::frozen && !sim::fog && !sim::weather && !sim::bright;
}

static void testLobby() {
    auto lobby = [](LobbyInfo i) { return classifyLobby(i); };
    std::string normal = "forest;DEFAULT;Infection;;";
    CHECK(lobby({}) == Lobby::Unknown);
    CHECK(lobby({false, {}, {}}) == Lobby::NotInRoom);
    CHECK(lobby({true, false, normal}) == Lobby::Public);
    CHECK(lobby({true, true, normal}) == Lobby::Private);
    CHECK(lobby({true, true, {}}) == Lobby::Private);
    CHECK(lobby({true, false, "forest;MODDED_DEFAULT;Infection;;"}) == Lobby::Modded);
    CHECK(lobby({true, false, "forest;DEFAULT;MODDED_Infection;;"}) == Lobby::Modded);
    // Marker in the wrong field, or an unexpected format, must not unlock anything
    CHECK(lobby({true, false, "forest;DEFAULT;Infection;MODDED_;"}) == Lobby::Public);
    CHECK(lobby({true, false, "MODDED_;DEFAULT;Infection;;"}) == Lobby::Public);
    CHECK(lobby({true, false, "MODDED_"}) == Lobby::Public);
    // Failed lookups stay locked
    CHECK(lobby({true, {}, normal}) == Lobby::Unknown);
    CHECK(lobby({true, false, {}}) == Lobby::Unknown);
    CHECK(!modsAllowed(Lobby::Unknown) && !modsAllowed(Lobby::Public) && modsAllowed(Lobby::NotInRoom));
    CHECK(lobby({true, true, "forest;DEFAULT;Casual;;"}) == Lobby::Private);
    CHECK(lobby({true, false, "forest;DEFAULT;Casual;;"}) == Lobby::Public);
}

static void testLayout() {
    CHECK(length(rotate(menu::kTextRot, {0, 0, -1}) - Vec3{1, 0, 0}) < 1e-5f);  // text faces out
    CHECK(length(rotate(menu::kTextRot, {0, 1, 0}) - Vec3{0, 0, 1}) < 1e-5f);   // and is upright
    CHECK(length(rotate(menu::kTextRot, {1, 0, 0}) - Vec3{0, -1, 0}) < 1e-5f);  // reading towards "next"
    for (int a = 0; a < menu::kButtonCount; a++)
        for (int b = 0; b < a; b++) {  // no two buttons overlap
            auto p = menu::box(a), q = menu::box(b);
            CHECK(std::fabs(p.pos.y - q.pos.y) >= (p.size.y + q.size.y) / 2 - 1e-5f ||
                  std::fabs(p.pos.z - q.pos.z) >= (p.size.z + q.size.z) / 2 - 1e-5f);
        }
    CHECK(length(forward(lookAlong({1, 2, 3})) - normalized({1, 2, 3})) < 1e-5f);
    CHECK(length(forward(lookAlong({-1, -0.5f, -3})) - normalized({-1, -0.5f, -3})) < 1e-5f);
}

// Opens every page of every category and presses every button.
static void testEveryMod() {
    auto& all = categories();
    size_t total = 0, dead = 0;
    sim::in.y = true;
    frames(16);  // until it has finished opening
    std::set<std::string> names;
    for (size_t c = 0; c < all.size(); c++) {
        int at = int(c) + 1;  // the Enabled tab comes first
        for (int p = 0; p < at / menu::kRows; p++) touch(menu::kNext);
        CHECK(rowText(at % menu::kRows) == all[c].name);
        touch(at % menu::kRows);
        for (size_t m = 0; m < all[c].mods.size(); m++) {
            auto& mod = all[c].mods[m];
            total++;
            CHECK(names.insert(mod.name).second);
            if (m && m % menu::kRows == 0) touch(menu::kNext);
            int row = int(m) % menu::kRows;
            CHECK(rowText(row) == mod.label());
            if (all[c].alwaysAllowed) continue;
            std::string before = mod.label();
            sim::in = {};
            frames(2);  // menu closed, so only things made by mods are counted
            size_t objects = live.size();
            touch(row);
            if (mod.kind == Mod::Choice) { CHECK(mod.label() != before); continue; }
            if (mod.kind == Mod::Action) continue;
            CHECK(mod.enabled);
            // Use each control on its own, then all together, while moving, falling and landing
            game::Input const uses[]{
                {.leftGrab = true}, {.rightGrab = true}, {.leftGrab = true, .rightGrab = true}, {.x = true}, {.a = true}, {.b = true},
                {.leftTrigger = 1}, {.rightTrigger = 1}, {.rightGrab = true, .rightTrigger = 1},
                {.rightGrab = true, .leftTrigger = 1}, {.leftStick = {0.9f, 0.9f}}, {.rightStick = {0.9f, -0.9f}}, {.y = true}};
            int changes = sim::changes;
            bool made = false;
            for (auto const& use : uses) {
                sim::vel = {6, -9, 4};
                sim::touching = false;
                sim::left.pos.y += 0.2f;
                sim::in = {};
                frames(6);
                sim::left.pos.y -= 0.2f;
                sim::touching = true;
                sim::in = use;
                frames(30);
                made = made || (!use.y && live.size() > objects);
            }
            // Helpers only change how another mod works, so they have no effect alone
            std::set<std::string> const helpers{"Use Triggers Instead", "Platforms Stay 5 Seconds", "Rainbow Platforms", "Rainbow Trails",
                "Platform Outlines", "Non-Sticky Platforms", "Platform Gravity"};
            if (sim::changes == changes && !made && !mod.on) { dead++; std::printf("no effect: %s\n", mod.name.c_str()); }
            if (sim::changes == changes && !made && mod.on && restored() && !helpers.contains(mod.name)) { dead++; std::printf("no effect: %s\n", mod.name.c_str()); }
            sim::in = {};
            touch(row);
            CHECK(!mod.enabled && !mod.running);
            if (menuSettings.language != 0) menuSettings.language = 0;  // Language was just pressed
        }
        for (int p = 0; p < menu::Navigator::pages(int(all[c].mods.size())); p++) if (rowText(menu::kBack) == "Return") break;
        touch(menu::kBack);
        // Going back returns to the page we came from; wrap round to the first
        while (rowText(0).rfind("Enabled", 0) != 0) touch(menu::kNext);
    }
    CHECK(dead == 0);
    CHECK(restored());
    std::printf("%zu categories, %zu mods and settings\n", all.size(), total);
    CHECK(total == 454);  // README.md says how many
}

static void enableAll(bool withPublicTag = false) {
    for (auto& c : categories())
        for (auto& m : c.mods)
            if (!c.alwaysAllowed && (withPublicTag || !c.publicTag) && m.kind == Mod::Toggle && !m.enabled) {
                Frame f{sim::in, sim::in, sim::head, sim::left, sim::right, sim::vel, sim::pos, 0.014f, now};
                press(m, f);
            }
}
static bool anyOn() {
    for (auto& c : categories()) for (auto& m : c.mods) if (!c.alwaysAllowed && m.running) return true;
    return false;
}

static void testLock() {
    sim::in = {true, true, true, false, true, true, 1, 1, {1, 1}, {1, 1}};
    enableAll(true);  // Tag mods are allowed in public lobbies now, so the lock test below leaves them out
    frames(72 * 20);  // 20 seconds of everything at once
    std::printf("most objects at once: %zu\n", sim::peak);
    CHECK(sim::peak < 900);
    turnAllOff();  // Tag mods are allowed in public lobbies, so they are left out of the lock test below
    // Every way of losing permission must switch everything off and undo it at once
    LobbyInfo const denied[]{{true, false, "forest;DEFAULT;Infection;;"}, {true, false, "forest;DEFAULT;Casual;;"}, {}, {true, {}, {}}, {true, false, {}}};
    for (auto const& lobby : denied) {
        sim::lobby = {true, true, "x"};
        frames(1);
        enableAll();
        frames(5);
        CHECK(anyOn());
        sim::lobby = lobby;
        frames(1);
        CHECK(!anyOn() && restored() && live.empty());
        int changes = sim::changes;
        frames(72);
        CHECK(sim::changes == changes && live.empty());
    }
    // In a public lobby the buttons do nothing, except menu settings
    sim::lobby = denied[0];
    sim::in = {};
    touch(1);
    int changes = sim::changes;
    for (int row = 0; row < menu::kRows; row++) touch(row);
    CHECK(!anyOn() && sim::changes == changes);
    dump("menu-locked.tsv");
    touch(menu::kBack);
    sim::lobby = {true, true, "x"};
    frames(2);
    CHECK(anyOn());  // leaving the public lobby brings them back
    sim::lobby = {false, {}, {}};
    frames(2);
    CHECK(anyOn());  // and they work outside a lobby
    turnAllOff();
    CHECK(!anyOn() && restored());
    sim::lobby = {true, true, "x"};
    frames(2);
    CHECK(!anyOn());
}

static void clean();
static Mod& named(char const* n);
static void pressMod(char const* n);

static void testIllegal() {
    clean();
    *named("Boost Strength").value = 1;  // Normal: 8.5 m/s
    sim::in = {};
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    frames(2);
    pressMod("Speed Boost"); pressMod("Halo");
    frames(2);
    CHECK(named("Speed Boost").running && named("Halo").running);
    // A public lobby pauses both, but keeps them selected
    sim::lobby = {true, false, "forest;DEFAULT;Infection;;"};
    frames(2);
    CHECK(!named("Speed Boost").running && !named("Halo").running && named("Speed Boost").enabled && named("Halo").enabled);
    sim::in = {}; frames(3);
    sim::in.y = true; frames(16);
    auto shown = [](char const* s) {
        for (auto* o : live) if (o->isText && o->visible && o->text.find(s) != o->text.npos) return true;
        return false;
    };
    auto mainMenu = [] {
        for (int guard = 0; guard < 20; guard++) {
            if (rowText(0).rfind("Enabled", 0) == 0) return;
            if (rowText(menu::kBack) == "Return") touch(menu::kBack);
            else touch(menu::kNext);
        }
    };
    mainMenu();
    CHECK(rowText(0).rfind("Enabled", 0) == 0);
    CHECK(rowText(menu::kIllegal) == "Illegal Mode" && shown("LOCKED: public lobby"));
    touch(0);
    CHECK(rowText(0) == "Speed Boost" && rowText(1) == "Halo");
    touch(0);
    CHECK(!named("Speed Boost").running);  // still locked
    // The first press only shows the ban warning
    touch(menu::kIllegal);
    CHECK(shown("Ban warning") && shown("can ban your account"));
    CHECK(rowText(menu::kIllegal) == "Confirm Illegal" && rowText(menu::kRows - 1) == "Enable anyway");
    CHECK(rowText(0).empty());
    frames(2);
    CHECK(!named("Speed Boost").running && !named("Halo").running && sim::used[0] == 6.5f);
    // Return cancels it
    touch(menu::kBack);
    CHECK(rowText(menu::kIllegal) == "Illegal Mode" && rowText(0) == "Speed Boost" && rowText(1) == "Halo");
    // First press again, then confirm with the Illegal button
    touch(menu::kIllegal);
    touch(menu::kIllegal);
    CHECK(named("Speed Boost").running && named("Halo").running);
    CHECK(rowText(menu::kIllegal) == "Illegal: ON" && shown("ILLEGAL MODE: ON - BAN RISK"));
    frames(2);
    CHECK(sim::used[0] == 8.5f);
    // Back on the categories page: Speed Boost can be switched in public now
    touch(menu::kBack);
    CHECK(rowText(0).rfind("Enabled", 0) == 0 && rowText(2) == "Speed");
    touch(2);
    CHECK(rowText(0) == "Speed Boost");
    touch(0);
    CHECK(!named("Speed Boost").running && named("Halo").running);
    touch(0);
    CHECK(named("Speed Boost").running);
    frames(2);
    CHECK(sim::used[0] == 8.5f);
    // Switching Illegal off pauses the mods at once
    touch(menu::kIllegal);
    CHECK(rowText(menu::kIllegal) == "Illegal Mode");
    frames(2);
    CHECK(!named("Speed Boost").running && !named("Halo").running && sim::used[0] == 6.5f);
    // Leaving the public lobby brings the saved mods back
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    frames(2);
    CHECK(named("Speed Boost").running && named("Halo").running && rowText(menu::kIllegal) == "Illegal Mode");
    clean();
    // Confirm with the last row instead of the button
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    sim::in = {}; frames(3); sim::in.y = true; frames(16);
    mainMenu();
    touch(menu::kIllegal);
    CHECK(rowText(menu::kIllegal) == "Confirm Illegal" && rowText(menu::kRows - 1) == "Enable anyway");
    touch(menu::kRows - 1);
    CHECK(rowText(menu::kIllegal) == "Illegal: ON" && rowText(0).rfind("Enabled", 0) == 0);
    touch(menu::kIllegal);  // off again
    CHECK(rowText(menu::kIllegal) == "Illegal Mode");
    clean();
    *named("Boost Strength").value = 0;
}

static void testPredictions() {
    Mod* mod = nullptr;
    for (auto& c : categories()) for (auto& m : c.mods) if (m.name == "Predictions") mod = &m;
    auto toggle = [&] { Frame f{sim::in, sim::in, sim::head, sim::left, sim::right, sim::vel, sim::pos, 0.014f, now}; press(*mod, f); };
    Vec3 start = sim::hands[1];
    // Moves the hand at 4 m/s, with the player also falling, and returns how far ahead it was put
    auto swing = [&] {
        Vec3 ahead;
        for (int i = 0; i < 40; i++) {
            now += 1 / 72.0;
            sim::hands[1].z += 4 / 72.0f;
            for (auto* p : {&sim::hands[0], &sim::hands[1], &sim::head.pos}) p->y -= 0.1f;
            Vec3 real = sim::hands[1];
            beforeMovement(now);
            ahead = sim::hands[1] - real;
            CHECK(length(sim::hands[0] - Vec3{0.3f, real.y, 0.4f}) < 1e-3f);  // the still hand stays put
            modFrame(now);
            CHECK(length(sim::hands[1] - real) < 1e-4f);  // put back afterwards
        }
        return ahead;
    };
    sim::in = {};
    sim::lobby = {true, true, "x"};
    frames(2);
    CHECK(length(swing()) == 0);  // off
    toggle();
    Vec3 ahead = swing();
    std::printf("4 m/s hand, High (2x): %.3f m ahead\n", double(ahead.z));
    CHECK(std::fabs(ahead.z - 4 * 0.05f) < 0.01f && std::fabs(ahead.y) < 0.01f);
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    CHECK(length(swing()) == 0);  // public: off from the very first frame
    CHECK(!mod->running && mod->enabled);
    toggle();
    sim::lobby = {true, true, "x"};
    frames(2);
    sim::hands[1] = start;
    sim::hands[0] = {0.3f, 1.7f, 0.4f};
    sim::head.pos = {0, 2, 0};
}

static void testRate() {
    Mod* mod = nullptr;
    for (auto& c : categories()) for (auto& m : c.mods) if (m.name == "Hz") mod = &m;
    auto next = [&] { Frame f{sim::in, sim::in, sim::head, sim::left, sim::right, sim::vel, sim::pos, 0.014f, now}; press(*mod, f); };
    auto measure = [&] {  // frames per second on a screen that shows frames only at its own rate
        double tick = 1 / double(sim::rate);
        long shown = 0;
        int n = 0;
        while (double(shown) * tick < 10) {
            double ready = 100 + double(shown) * tick + 0.004;
            ready += frameWait(ready);
            shown = std::max(shown + 1, long(std::ceil((ready - 100) / tick - 1e-6)));
            n++;
        }
        return n / 10.0;
    };
    while (*mod->value) next();
    CHECK(sim::rate == 90 && frameWait(1) == 0);
    struct { float screen, fps; } const cases[]{{120, 120}, {120, 120}, {90, 90}, {80, 80}, {72, 72}, {120, 60}, {90, 45}, {90, 30}};
    for (auto c : cases) {
        next();
        double got = measure();
        std::printf("%s: screen %g, %.1f fps\n", mod->label().c_str(), double(sim::rate), got);
        CHECK(sim::rate == c.screen && std::fabs(got - double(c.fps)) < 1.5);
    }
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    frames(1);
    CHECK(sim::rate == 90 && frameWait(1) == 0);  // public: back to normal
    sim::lobby = {true, true, "x"};
    frames(2);
    CHECK(mod->label() == "Hz: 30" && frameWait(1e6) >= 0 && frameWait(1e6) > 0.03);  // and 30 again after
    turnAllOff();
    CHECK(*mod->value == 0 && sim::rate == 90);
}

static Mod& named(char const* n) {
    for (auto& c : categories()) for (auto& m : c.mods) if (m.name == n) return m;
    std::abort();
}
static void pressMod(char const* n) {
    Frame f{sim::in, sim::in, sim::head, sim::left, sim::right, sim::vel, sim::pos, 0.014f, now};
    press(named(n), f);
}
static std::string onScreen() {  // the enabled mods list: the text ahead of your view
    for (auto* o : live) if (o->isText && std::fabs((o->pose.pos - sim::head.pos).z - 0.8f) < 1e-4f) return o->text;
    return "";
}
// As if the game closed and the mod was loaded again
static void restart() {
    sim::lobby = {};
    frames(1);
    for (auto& c : categories()) for (auto& m : c.mods) {
        if (m.running) { if (m.off) m.off(); m.running = false; }
        m.enabled = false;
        if (m.value) *m.value = 0;
    }
}
static bool exists(char const* f) { return std::ifstream(f).good(); }

static void testSaving() {
    std::remove("save.txt"); std::remove("save.txt.starting");
    sim::in = {};
    loadMods("save.txt");
    sim::lobby = {false, {}, {}};
    frames(2);
    CHECK(onScreen().empty());
    pressMod("Halo"); pressMod("Low Gravity"); pressMod("Pico 4 Physics"); pressMod("Theme"); pressMod("Hz"); pressMod("Rainbow Menu");
    frames(2);
    CHECK(onScreen() == "Pico 4 Physics\nLow Gravity\nHalo");
    pressMod("Predictions");  // replaces Pico hands
    CHECK(!named("Pico 4 Physics").enabled && named("Predictions").running);
    pressMod("Pico 4 Physics");
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    frames(1);
    CHECK(!anyOn() && onScreen().empty() && live.empty());

    auto theme = named("Theme").label();
    restart();
    CHECK(!named("Halo").enabled && named("Theme").label() != theme);
    std::ofstream("save.txt", std::ios::app) << "Some Removed Mod\ton\nTheme\tNo Such Theme\ngarbage\n";
    loadMods("save.txt");
    CHECK(named("Halo").enabled && named("Low Gravity").enabled && named("Pico 4 Physics").enabled);
    CHECK(named("Theme").label() == theme && named("Hz").label() == "Hz: 144" && menuSettings.rainbow);
    CHECK(!named("Predictions").enabled);
    CHECK(!anyOn());
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    frames(5);
    CHECK(!anyOn() && !exists("save.txt.starting"));  // saved mods stay off in a public lobby
    sim::lobby = {false, {}, {}};
    frames(2);
    CHECK(onScreen() == "Pico 4 Physics\nLow Gravity\nHalo" && exists("save.txt.starting"));
    frames(72 * 11);
    CHECK(!exists("save.txt.starting"));

    // Closed within 10 seconds of the mods coming on: they stay off once, settings stay
    restart(); loadMods("save.txt"); sim::lobby = {false, {}, {}}; frames(5);
    std::ofstream("save.txt.starting").put('x');
    for (auto& c : categories()) for (auto& m : c.mods) { if (m.running && m.off) m.off(); m.running = m.enabled = false; }
    sim::lobby = {}; 
    loadMods("save.txt");
    sim::lobby = {true, true, "x"}; frames(5);
    CHECK(!anyOn() && named("Theme").label() == theme);
    pressMod("Hide Enabled Mods List"); pressMod("Halo"); frames(2);
    CHECK(onScreen().empty() && named("Halo").running);
    pressMod("Hide Enabled Mods List");
    enableAll(); frames(2);
    auto full = onScreen();
    CHECK(std::count(full.begin(), full.end(), '\n') == 17 && full.find(" more") != full.npos);
    turnAllOff();
    if (menuSettings.rainbow) pressMod("Rainbow Menu");
    while (menuSettings.theme) pressMod("Theme");
    // Settings saved under the old name are used once, except the theme
    loadMods("");
    { std::ofstream f("old.txt", std::ios::binary); f << "Theme\tii Orange\nHalo\ton\nMenu Size\tBig\n"; }
    std::remove("save.txt");
    loadMods("save.txt", "old.txt");
    CHECK(named("Halo").enabled && menuSettings.size == 2 && menuSettings.theme == 0 && named("Theme").label() == "Theme: HyperViper");
    pressMod("Menu Size");
    CHECK(exists("save.txt") && menuSettings.size == 0);
    loadMods("save.txt", "old.txt");
    CHECK(menuSettings.size == 0);  // the new file wins from now on
    pressMod("Menu Size");
    turnAllOff();
    loadMods("");
    std::remove("save.txt"); std::remove("old.txt");
}

static void testSavedThings() {
    clean();
    menuSettings = {};
    soundboard::resetForTest();
    sim::lobby = {true, true, "x"};
    std::remove("saved-things.txt");
    std::remove("saved-things.txt.starting");
    loadMods("saved-things.txt");
    frames(2);
    auto act = [](char const* name) {  // press an action and apply its new position, like a frame does
        Frame f{sim::in, sim::in, sim::head, sim::left, sim::right, sim::vel, sim::pos, 0.014f, now};
        press(named(name), f);
        if (length(f.pos - sim::pos) > 0) game::setPosition(f.pos);
    };
    auto fileText = [](char const* path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    };

    // Saved spots live in the settings file and come back after a restart.
    sim::pos = {12.5f, -3.25f, 44.75f};
    act("Save Spot 1");
    CHECK(fileText("saved-things.txt").find("@spot1\tx 12.5 -3.25 44.75") != std::string::npos);
    sim::pos = {0, 0, 0};
    act("Go to Spot 1");
    CHECK(length(sim::pos - Vec3{12.5f, -3.25f, 44.75f}) < 1e-3f);
    loadMods("saved-things.txt");
    sim::pos = {0, 0, 0};
    act("Go to Spot 1");
    CHECK(length(sim::pos - Vec3{12.5f, -3.25f, 44.75f}) < 1e-3f);
    // A spot saved on one map does nothing on another map.
    sim::lobby = {true, true, "canyon;DEFAULT;Casual;;"};
    sim::pos = {7, 8, 9};
    act("Go to Spot 1");
    CHECK(length(sim::pos - Vec3{7, 8, 9}) < 1e-3f);
    sim::lobby = {true, true, "x"};
    act("Go to Spot 1");
    CHECK(length(sim::pos - Vec3{12.5f, -3.25f, 44.75f}) < 1e-3f);

    // The selected soundboard sound survives a restart, even if the launcher list loads later.
    soundboard::setItemsForTest({{"a1", "Alpha", 44100}, {"b2", "Beta", 22050}});
    frames(1);
    CHECK(named("Soundboard Sound").label() == "Soundboard Sound: Alpha");
    pressMod("Soundboard Sound");
    CHECK(named("Soundboard Sound").label() == "Soundboard Sound: Beta");
    soundboard::resetForTest();
    frames(1);
    loadMods("saved-things.txt");
    CHECK(named("Soundboard Sound").label() == "Soundboard Sound: No sounds imported");
    pressMod("Hide FPS");
    pressMod("Hide FPS");  // an unrelated toggle forces a fresh save before the list arrives
    CHECK(fileText("saved-things.txt").find("Soundboard Sound\tBeta") != std::string::npos);
    soundboard::setItemsForTest({{"a1", "Alpha", 44100}, {"b2", "Beta", 22050}});
    frames(1);
    CHECK(named("Soundboard Sound").label() == "Soundboard Sound: Beta");

    // A saved sound that is no longer in the launcher list falls back to the sound the picker shows.
    soundboard::resetForTest();
    frames(1);
    {
        std::ofstream only("saved-things.txt", std::ios::binary);
        only << "Soundboard Sound\tGone Sound\n";
    }
    loadMods("saved-things.txt");
    soundboard::setItemsForTest({{"a1", "Alpha", 44100}, {"b2", "Beta", 22050}});
    frames(1);
    CHECK(named("Soundboard Sound").label() == "Soundboard Sound: Alpha");
    pressMod("Hide FPS");
    pressMod("Hide FPS");
    CHECK(fileText("saved-things.txt").find("Soundboard Sound\tAlpha") != std::string::npos);
    CHECK(fileText("saved-things.txt").find("Gone Sound") == std::string::npos);

    // Restore the saved spot, then check that broken spot lines are ignored.
    sim::pos = {12.5f, -3.25f, 44.75f};
    act("Save Spot 1");
    // Broken spot lines are ignored and leave that spot empty.
    {
        std::ofstream extra("saved-things.txt", std::ios::app);
        extra << "@spot2\tnope\n@spot3\t1 2\n";
    }
    loadMods("saved-things.txt");
    sim::pos = {7, 8, 9};
    act("Go to Spot 2");
    CHECK(length(sim::pos - Vec3{7, 8, 9}) < 1e-3f);
    act("Go to Spot 1");
    CHECK(length(sim::pos - Vec3{12.5f, -3.25f, 44.75f}) < 1e-3f);

    soundboard::resetForTest();
    loadMods("");
    std::remove("saved-things.txt");
    std::remove("saved-things.txt.starting");
    frames(1);
}

// Pico hands: ahead of a swing, and gliding past the stop
static void testPico() {
    sim::lobby = {true, true, "x"};
    frames(2);
    pressMod("Pico 4 Physics");
    float lead = 0, glide = 0;
    for (int i = 0; i < 60; i++) {
        now += 1 / 72.0;
        if (i < 40) sim::hands[1].z += 4 / 72.0f;
        float real = sim::hands[1].z;
        beforeMovement(now);
        if (i == 39) lead = sim::hands[1].z - real;
        if (i == 41) glide = sim::hands[1].z - real;
        if (i == 59) CHECK(sim::hands[1].z - real < 0.01f);
        modFrame(now);
    }
    std::printf("Pico hands: %.3f m ahead, %.3f m past the stop\n", double(lead), double(glide));
    CHECK(lead > 0.12f && lead < 0.16f && glide > 0.07f);
    pressMod("Pico 4 Physics");
}

static void clean() {
    turnAllOff();
    sim::in = {};
    sim::vel = {};
    sim::touching = false;
    sim::lobby = {true, true, "x"};
    frames(2);
}

static void testTagGun() {
    clean();
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::right = {{0.3f, 1.7f, 0.4f}, {}};
    sim::in = {};
    sim::tagged = true;
    int reports = sim::tagReports;
    pressMod("Tag Gun [RG + RT]");
    frames(2);
    CHECK(named("Tag Gun [RG + RT]").running);
    sim::in.rightGrab = true;
    frames(2);
    CHECK(sim::tagReports == reports);  // aiming alone does not tag
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == reports + 1);  // one tag per trigger pull
    frames(5);
    CHECK(sim::tagReports == reports + 1);
    sim::in = {};
    frames(1);
    sim::tagged = false;
    sim::in.rightGrab = true;
    frames(2);
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == reports + 1);  // not It: no tag is reported

    // Tag page footer: hint when not It, probe result as host, normal footer when tagging works
    clean();
    menuSettings.alphabetical = false;
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::in = {};
    sim::tagged = false;
    sim::tagHost = false;
    frames(2);
    sim::in.y = true; frames(16);
    auto footer = [] {
        Vec3 at = (sim::left * Pose{menu::kFooter.pos * menu::kScales[size_t(menuSettings.size)], {}}).pos;
        for (auto* o : live) if (o->isText && o->visible && length(o->pose.pos - at) < 1e-4f) return o->text;
        return std::string("?");
    };
    auto reopen = [] { sim::in = {}; frames(2); sim::in.y = true; frames(16); };
    int tagRow = -1;
    for (int guard = 0; guard < 20 && tagRow < 0; guard++) {
        for (int i = 0; i < menu::kRows; i++) if (rowText(i) == "Tag") tagRow = i;
        if (tagRow < 0) touch(menu::kNext);
    }
    CHECK(tagRow >= 0);
    touch(tagRow);
    CHECK(rowText(0) == "Tag Gun [RG + RT]" && footer() == "Tag: you must be It, or host (master client), to tag");
    sim::tagHost = true; reopen();
    CHECK(footer() == "Tag API: test");  // host without the direct path: show the probe result
    sim::tagged = true; reopen();
    CHECK(footer().rfind("Page 1 of ", 0) == 0);  // tagging works: normal footer
    sim::tagHost = false; sim::tagged = false;
    touch(menu::kBack);
    CHECK(rowText(0).rfind("Enabled", 0) == 0);  // back on the main list
    sim::in = {}; frames(2);

    // Tag Gun stays visible while aiming even when no target is found: a dot plus a dotted line.
    clean();
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::tagged = true;
    sim::tagTargetNone = true;
    sim::in = {};
    pressMod("Tag Gun [RG + RT]");
    frames(2);
    size_t before = live.size();
    sim::in.rightGrab = true;
    frames(2);
    CHECK(live.size() >= before + 13);  // 1 aim dot + 12 beam dots
    int beforeClick = sim::tagReports;
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == beforeClick);  // no target: nothing is reported
    sim::in = {};
    frames(2);
    CHECK(live.size() == before);  // releasing right grip removes the dot and line
    sim::tagTargetNone = false;
    clean();
    sim::tagged = true;
    frames(1);
    CHECK(restored());
}

static void testMoreTagAndSpeed() {
    clean();
    menuSettings.gunLeft = menuSettings.gripless = menuSettings.triggerless = false;
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::in = {};
    sim::right = {{0.3f, 1.7f, 0.4f}, {}};
    sim::tagged = true;
    sim::vel = {};

    // Tag Blast: one blast per trigger pull, and only while It
    int reports = sim::tagReports;
    pressMod("Tag Blast [RT]");
    frames(2);
    CHECK(named("Tag Blast [RT]").running);
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == reports + 1);
    frames(5);
    CHECK(sim::tagReports == reports + 1);  // held: no repeat
    sim::in = {};
    frames(1);
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == reports + 2);
    sim::in = {};
    frames(1);
    sim::tagged = false;
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == reports + 2);  // not It: no tag is reported
    sim::in = {};
    pressMod("Tag Blast [RT]");
    clean();

    // Auto Tag: repeats by itself, but only while It
    sim::tagged = true;
    reports = sim::tagReports;
    pressMod("Auto Tag [Near]");
    frames(2);
    CHECK(named("Auto Tag [Near]").running);
    frames(70);
    CHECK(sim::tagReports > reports);
    int tagged = sim::tagReports;
    sim::tagged = false;
    frames(140);
    CHECK(sim::tagReports == tagged);  // not It: nothing happens
    pressMod("Auto Tag [Near]");
    clean();

    // Tag Self: a one-shot action that works as host only (the game refuses self tags otherwise)
    sim::tagHost = false;
    int selfs = sim::tagSelfs;
    pressMod("Tag Self");
    frames(1);
    CHECK(sim::tagSelfs == selfs);  // not host: nothing happens
    CHECK(!named("Tag Self").enabled && !named("Tag Self").running);  // an action, not a toggle
    sim::tagHost = true;
    pressMod("Tag Self");
    frames(1);
    CHECK(sim::tagSelfs == selfs + 1);
    CHECK(!named("Tag Self").enabled);
    sim::tagHost = false;
    clean();

    // Speed Boost Gun: launches you where your hand points, once per click
    sim::right = {{0.3f, 1.7f, 0.4f}, {}};
    Vec3 aim = pointing(sim::right);
    *named("Boost Strength").value = 1;  // Normal
    pressMod("Speed Boost Gun [RG + RT]");
    frames(2);
    CHECK(named("Speed Boost Gun [RG + RT]").running);
    sim::vel = {};
    sim::in = {.rightGrab = true, .rightTrigger = 1};
    frames(1);
    Vec3 normalBurst = aim * (8.5f * 2.2f) + Vec3{0, 3, 0};
    CHECK(length(sim::vel - normalBurst) < 1e-3f);
    frames(5);
    CHECK(length(sim::vel - normalBurst) < 1e-3f);  // held: no repeat
    sim::in = {};
    frames(1);
    *named("Boost Strength").value = 3;  // Insane
    sim::vel = {};
    sim::in = {.rightGrab = true, .rightTrigger = 1};
    frames(1);
    CHECK(length(sim::vel - (aim * (16.0f * 2.2f) + Vec3{0, 3, 0})) < 1e-3f);  // stronger setting, harder launch
    sim::in = {};
    pressMod("Speed Boost Gun [RG + RT]");
    clean();

    // Momentum Boost: adds half your speed once per press, up to 35 m/s
    *named("Boost Strength").value = 0;
    pressMod("Momentum Boost [A]");
    frames(2);
    CHECK(named("Momentum Boost [A]").running);
    sim::vel = {6, 0, 8};
    sim::in.a = true;
    frames(1);
    CHECK(length(sim::vel - Vec3{9, 0, 12}) < 1e-3f);
    frames(5);
    CHECK(length(sim::vel - Vec3{9, 0, 12}) < 1e-3f);  // held: no repeat
    sim::in = {};
    frames(1);
    sim::vel = {30, 0, 0};
    sim::in.a = true;
    frames(1);
    CHECK(length(sim::vel - Vec3{35, 0, 0}) < 1e-3f);  // capped at 35 m/s
    sim::in = {};
    pressMod("Momentum Boost [A]");
    clean();
    sim::tagged = true;
    frames(1);
    CHECK(restored());
}

// What counts is what the game sees while it moves you
static void testSpeed() {
    clean();
    CHECK(sim::used[0] == 6.5f && sim::used[1] == 1.1f);
    pressMod("Speed Boost");
    while (named("Boost Strength").label() != "Boost Strength: Strong") pressMod("Boost Strength");
    frames(3);
    CHECK(sim::used[0] == 11 && sim::used[1] == 1.6f && restored());
    sim::gameSpeed = 14;  // tagged, and already faster than the boost
    frames(2);
    CHECK(sim::used[0] == 14);
    sim::gameSpeed = 6.5f;
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    frames(1);
    CHECK(sim::used[0] == 6.5f);  // public: off from the very first frame
    clean();
    pressMod("Grip Speed Boost [RG]");
    frames(2);
    CHECK(sim::used[0] == 6.5f);
    sim::in.rightGrab = true;
    frames(2);
    CHECK(sim::used[0] == 11);
    clean();
    pressMod("Uncap Max Velocity"); frames(2);
    CHECK(sim::used[0] == 1000 && sim::used[1] == 1.1f);
    pressMod("Always Max Velocity"); frames(2);
    CHECK(sim::used[0] == 6.5f && sim::used[1] == 99999);  // the two together would throw you out of the map
    pressMod("PBBV Walk"); frames(2);
    CHECK(sim::used[0] == 0 && sim::used[1] == 1.1f);
    clean();
    pressMod("Slippery Hands"); frames(2);
    CHECK(sim::slipped);
    pressMod("Grippy Hands"); frames(2);
    CHECK(!sim::slipped && sim::used[3] == 1 && sim::used[4] == 1);
    pressMod("Slide Control"); frames(2);
    CHECK(sim::used[2] == 1 && restored());
    clean();
    CHECK(sim::used[2] == 0.00425f && sim::used[3] == 0.03f);
}

static void testNewMods() {
    clean();
    auto fresh = [] { sim::pos = {0, 1, 0}; sim::head.pos = {0, 2, 0}; sim::vel = {}; };
    // Noclip only while held, and always undone
    pressMod("Noclip [RT]");
    sim::in.rightTrigger = 1; frames(2);
    CHECK(!sim::collisions);
    sim::in.rightTrigger = 0; frames(1);
    CHECK(sim::collisions);
    sim::in.rightTrigger = 1; frames(2);
    pressMod("Noclip [RT]"); frames(1);
    CHECK(sim::collisions);
    pressMod("Noclip [RT]"); frames(2);
    sim::lobby = {}; frames(1);
    CHECK(sim::collisions);
    clean(); fresh();

    // Airstrike: 30 metres above the spot, already falling. The teleport must not cancel the speed.
    pressMod("Airstrike [RG + RT]");
    sim::right = {{0, 2, 0}, euler(-90, 0, 0)};  // fingers ahead
    sim::in.rightGrab = true; frames(2);
    sim::in.rightTrigger = 1; frames(1);
    CHECK(length(sim::pos - Vec3{0, 31, 10}) < 0.01f && sim::vel.y < -19);
    frames(5);
    CHECK(length(sim::pos - Vec3{0, 31, 10}) < 0.01f);  // once per pull
    clean(); fresh();

    // Portals: step in one, come out of the other at the same speed, and don't bounce back
    pressMod("Portal Gun [RG + RT / LT]");
    sim::in.rightGrab = true; frames(2);
    sim::in.rightTrigger = 1; frames(1); sim::in.rightTrigger = 0;
    sim::right.rot = euler(-90, 90, 0); sim::in.leftTrigger = 1; frames(1);
    sim::in = {}; frames(2);
    CHECK(sim::pos.y == 1);
    sim::head.pos = {0, 3, 9.7f}; sim::vel = {0, 0, 5};
    Vec3 from = sim::pos;
    frames(1);
    CHECK(length(sim::pos - from - (Vec3{9.7f, 3, 0} - sim::head.pos)) < 0.05f && sim::vel.z == 5);
    Vec3 out = sim::pos;
    sim::head.pos = {9.7f, 3, 0}; frames(5);
    CHECK(length(sim::pos - out) < 0.01f);
    clean(); fresh();

    pressMod("Lock Height"); sim::vel = {3, -7, 2}; frames(1);
    CHECK(sim::vel.x == 3 && std::fabs(sim::vel.y) < 0.2f);
    clean(); fresh();
    // Looking straight up used to stop you
    pressMod("Strafe"); sim::head.rot = {-0.70710678f, 0, 0, 0.70710678f}; sim::vel = {3, 0, 0}; frames(1);
    CHECK(std::fabs(length(sim::vel) - 3) < 0.01f);
    sim::head.rot = {};
    clean(); fresh();
    sim::right = {{5, 5, 5}, {}};
}

static void testRig() {
    clean();
    sim::head = {{0, 2, 0}, yaw(0.4f)};
    sim::left = {{-0.3f, 1.7f, 0.4f}, euler(10, 20, 30)};
    sim::right = {{0.3f, 1.6f, 0.4f}, euler(-20, 10, 5)};
    // Turning uses the same order as Unity
    CHECK(length(rotate(euler(90, 0, 0), {0, 0, 1}) - Vec3{0, -1, 0}) < 1e-5f);
    CHECK(length(rotate(euler(30, 90, 0), {1, 0, 0}) - Vec3{0, 0, -1}) < 1e-5f);
    CHECK(length(rotate(euler(0, 0, 90), {1, 0, 0}) - Vec3{0, 1, 0}) < 1e-5f);

    Category* tab = nullptr;
    for (auto& c : categories()) if (c.name == "Rig") tab = &c;
    CHECK(tab && tab->mods.size() > 70);
    auto sane = [] {
        for (auto* p : {&sim::rig.body, &sim::rig.head, &sim::rig.left, &sim::rig.right})
            if (!std::isfinite(length(p->pos)) || std::fabs(dot(p->rot, p->rot) - 1) > 1e-3f) return false;
        return true;
    };
    game::Input const uses[]{{}, {.a = true}, {.b = true}, {.rightGrab = true}, {.rightTrigger = 1}, {.rightGrab = true, .rightTrigger = 1},
                             {.leftStick = {0.9f, 0.5f}}};
    for (int order = 0; order < 6; order++) {  // every order the game could do things in, without and with body tracking
        bool first = order % 2 == 0;
        sim::rigFirst = first;
        sim::bendFirst = order >= 4;
        sim::tracking = order >= 2;
        sim::torso = yaw(0.5f) * euler(12, 0, 5);
        frames(3);
        CHECK(rigOff() < 1e-3f);
        for (auto& m : tab->mods) {
            if (m.kind != Mod::Toggle) continue;
            Vec3 pos = sim::pos, vel = sim::vel;
            float most = 0;
            pressMod(m.name.c_str());
            for (auto const& use : uses) {
                sim::in = use;
                for (int i = 0; i < 40; i++) {
                    frames(1);
                    if (!sane()) { CHECK(!"a broken pose"); std::printf("  %s\n", m.name.c_str()); break; }
                    sim::head.pos.x += 0.01f;  // walking and looking around, so freezing shows
                    sim::head.rot = euler(20 * std::sin(float(i) * 0.3f), 90 * std::sin(float(i) * 0.2f), 0);
                    most = std::max(most, rigOff());
                }
            }
            if (most < 0.05f) { CHECK(!"changes nothing"); std::printf("  %s\n", m.name.c_str()); }
            CHECK(length(sim::pos - pos) == 0 && length(sim::vel - vel) == 0);  // only your looks, never your movement
            sim::in = {};
            frames(1);
            pressMod(m.name.c_str());
            frames(3);
            if (rigOff() > 1e-3f) { CHECK(!"not put back"); std::printf("  %s\n", m.name.c_str()); }
            sim::head = {{0, 2, 0}, yaw(0.4f)};
        }
        // Public lobby: back to normal within one frame, and it stays that way
        pressMod("Lay Down"); pressMod("T Pose [A]"); pressMod("Spin Head Y"); pressMod("Ghost [A]");
        sim::in.a = true;
        frames(5);
        CHECK(rigOff() > 0.5f);
        sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
        frames(1);
        if (first) CHECK(rigOff() < 0.02f);
        frames(2);
        CHECK(rigOff() < 1e-3f);
        clean();
        frames(3);
        CHECK(rigOff() < 1e-3f);
    }
    sim::rigFirst = true;
    sim::bendFirst = false;

    for (auto n : {"Double Rig", "Double Orbit Rig", "Flash Rig"}) {
        pressMod(n); frames(2);
        // Swaps nearly every frame, and what the others get, 10 times a second, still has both halves in it
        int swaps = 0, moved = 0, sent = 0;
        for (int i = 0; i < 720; i++) {
            Vec3 last = sim::rig.body.pos;
            frames(1);
            swaps += length(sim::rig.body.pos - last) > 0.9f;
            if (i % 8 == 0) { sent++; moved += dot(sim::rig.body.pos - sim::head.pos, right(sim::head.rot) + Vec3{0, 1, 0}) > 0.3f || sim::rig.body.pos.y < -9000; }
        }
        CHECK(swaps > 720 * 0.85);
        CHECK(moved > sent * 0.25 && moved < sent * 0.75);
        clean(); frames(2);
    }

    // With body tracking on, your torso has to follow the pose as well
    auto torsoUp = [] { return rotate(sim::seenTorso(), {0, 1, 0}); };
    sim::torso = sim::head.rot * euler(10, 0, 0);
    frames(2);
    CHECK(torsoUp().y > 0.98f && sim::bending);
    pressMod("Lay Down"); frames(3);
    CHECK(sim::bending && angleBetween(sim::seenTorso(), euler(90, 0.4f * 180 / kPi, 0) * euler(10, 0, 0)) < 0.5f);
    for (auto n : {"Upside Down Rig Full", "Upside Down Rig", "Upside Down Body"}) {
        pressMod(n); frames(3);
        CHECK(torsoUp().y < -0.97f);
    }
    clean(); frames(3);
    pressMod("T Pose [A]"); sim::in.a = true; frames(3);
    CHECK(!sim::bending);  // your real elbows would bend the arms
    sim::in.a = false; frames(3);
    CHECK(sim::bending && rigOff() < 1e-3f);
    clean();
    for (auto n : {"Ghost [A]", "Laggy Rig", "Freeze Rig Body"}) {  // a frozen monkey's torso stays still too
        pressMod(n); sim::in.a = true; frames(3);
        Quat still = sim::seenTorso();
        sim::torso = sim::torso * euler(0, 40, 0); frames(5);
        CHECK(angleBetween(sim::seenTorso(), still) < 0.5f);
        clean(); frames(3);
        CHECK(rigOff() < 1e-3f);
    }
    sim::tracking = false;
    frames(3);

    pressMod("Lay Down"); pressMod("Ghost [A]");
    touch(3);
    CHECK(rowText(0) == "Ghost [A]");
    dump("menu-rig.tsv");
    touch(menu::kNext); touch(menu::kNext); touch(menu::kNext);
    dump("menu-rig2.tsv");
    touch(menu::kBack);
    clean();
    sim::head = {{0, 2, 0}, yaw(0.4f)};

    // What a few of them should look like
    auto up = [] { return rotate(sim::rig.body.rot, {0, 1, 0}); };
    pressMod("Lay Down"); frames(2);
    CHECK(std::fabs(up().y) < 0.01f);
    pressMod("Upside Down Body"); frames(2);
    CHECK(up().y < -0.99f && !named("Lay Down").enabled);  // one body pose at a time
    CHECK(length(sim::rig.left.pos - sim::left.pos) < 1e-3f);  // hands stay on your real ones
    pressMod("Upside Down Rig Full"); frames(2);
    CHECK(up().y < -0.99f && length(sim::rig.left.pos - sim::left.pos) > 0.3f);
    clean(); frames(2);
    pressMod("T Pose [A]"); sim::in.a = true; frames(2);
    CHECK(std::fabs(length(sim::rig.left.pos - sim::rig.right.pos) - 2) < 0.01f);
    clean(); frames(2);
    pressMod("Ghost [A]"); sim::in.a = true; frames(2); sim::in.a = false; frames(2);
    Vec3 stood = sim::rig.body.pos;
    sim::head.pos.x += 5; frames(5);
    CHECK(length(sim::rig.body.pos - stood) < 1e-3f);
    sim::in.a = true; frames(2); sim::in.a = false; frames(2);
    CHECK(rigOff() < 1e-3f);
    pressMod("Ghost [A]");
    int jumps = sim::jumps;
    pressMod("Invisible [B]"); sim::in.b = true; frames(3);
    CHECK(sim::rig.body.pos.y < -90000 && sim::jumps == jumps + 1);
    pressMod("Reset Rig"); frames(3);
    CHECK(rigOff() < 1e-3f && !named("Invisible [B]").enabled && sim::jumps == jumps + 2);
    sim::in = {};
    pressMod("Rig Physics [RT]"); sim::in.rightTrigger = 1; sim::vel = {}; frames(36);
    CHECK(sim::rig.body.pos.y < sim::head.pos.y - 0.5f);
    clean();
    sim::head = {{0, 2, 0}, {}}; sim::left = {{-0.3f, 1.7f, 0.4f}, {}}; sim::right = {{5, 5, 5}, {}};

    // Finding the game's own method in a class, at any place, without touching anything else
    uintptr_t code = 0x1000, method = 0x2000, hook = 0x3000;
    std::vector<uintptr_t> memory(80, 7), before;
    for (size_t i : {20u, 51u}) { memory[i] = code; memory[i + 1] = method; }
    memory[30] = code; memory[79] = code;
    before = memory;
    auto ptr = [](uintptr_t v) { return reinterpret_cast<void*>(v); };
    CHECK(replaceTableEntries(memory.data(), memory.data() + memory.size(), ptr(method), ptr(code), ptr(hook)) == ptr(code));
    CHECK(memory[20] == hook && memory[51] == hook);
    memory[20] = memory[51] = code;
    CHECK(memory == before);
    CHECK(!replaceTableEntries(memory.data(), memory.data() + memory.size(), ptr(0x9), ptr(code), ptr(hook)) && memory == before);
}

static void testSound() {
    clean();
    pressMod("Wolf Sound Spam [RG]"); sim::heard.clear();
    frames(72);
    CHECK(sim::heard.empty());  // only while held
    sim::in.rightGrab = true; frames(72);
    CHECK(sim::heard.size() >= 8 && sim::heard.size() <= 11 && sim::heard[0] == std::pair(195, false));
    pressMod("Siren Sound Spam [RG]"); sim::heard.clear(); frames(72);
    CHECK(!named("Wolf Sound Spam [RG]").enabled);
    for (size_t i = 0; i < sim::heard.size(); i++) CHECK(sim::heard[i].first == 48 || sim::heard[i].first == 50);
    CHECK(sim::heard.size() > 5 && sim::heard[0] != sim::heard[1]);
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"}; frames(1); sim::heard.clear(); frames(72);
    CHECK(sim::heard.empty());
    clean();
    while (named("Custom Sound ID").label() != "Custom Sound ID: 0") pressMod("Sound ID -1");
    pressMod("Sound ID -1"); CHECK(named("Custom Sound ID").label() == "Custom Sound ID: 339");
    pressMod("Sound ID +50"); CHECK(named("Custom Sound ID").label() == "Custom Sound ID: 49");
    pressMod("Override Tap Sound"); frames(3); sim::heard.clear();
    sim::touching = true; frames(30);
    CHECK(sim::heard.size() == 2 && sim::heard[0].first == 49 && sim::heard[0].second != sim::heard[1].second);  // once per tap and hand
    clean();
    sim::heard.clear(); pressMod("Piano High F"); CHECK(sim::heard.size() == 1 && sim::heard[0].first == 307);

    // Microphone
    auto see = [] { for (auto* o : live) if (o->isText && o->text.rfind("MIC", 0) == 0) return o->text; return std::string(); };
    pressMod("Mute Microphone"); frames(2);
    CHECK(!sim::recording && see() == "MIC OFF");
    LobbyInfo const publicLobby{true, false, "forest;DEFAULT;Casual;;"};
    sim::lobby = publicLobby; frames(5);
    CHECK(!sim::recording && see() == "MIC OFF");  // a public lobby must not switch it back on
    sim::micThere = false; frames(3); sim::micThere = true; sim::recording = true; frames(1);
    CHECK(!sim::recording);  // nor a new lobby, which starts it again
    sim::lobby = {true, true, "x"}; frames(2);
    int restarts = sim::restarts;
    pressMod("Reload Microphone"); pressMod("Low Quality Microphone"); frames(200);
    CHECK(!sim::recording && sim::restarts == restarts && sim::mic.rate == 8000);  // nor a restart
    pressMod("Low Quality Microphone");
    pressMod("Mute Microphone"); frames(2);
    CHECK(sim::recording && see().empty() && sim::mic.rate == 16000);
    // If the game stopped it, it stays stopped
    sim::recording = false; frames(5);
    CHECK(!sim::recording);
    sim::recording = true;
    pressMod("High Quality Microphone"); restarts = sim::restarts; frames(300);
    CHECK(sim::mic.rate == 24000 && sim::mic.bits == 30000 && sim::restarts == restarts + 1);  // once, not over and over
    pressMod("Low Quality Microphone"); frames(300);
    CHECK(sim::mic.rate == 8000);
    clean();
    CHECK(sim::mic.rate == 16000 && sim::mic.bits == 20000);
    pressMod("VRChat Mic Indicators [B]"); frames(2);
    CHECK(see() == "MIC ON");
    sim::lobby = publicLobby; frames(2);
    sim::in.b = true; frames(10); sim::in.b = false; frames(2);
    CHECK(!sim::recording && see() == "MIC OFF");  // works everywhere
    sim::in.b = true; frames(10); sim::in.b = false; frames(2);
    CHECK(sim::recording && see() == "MIC ON");
    pressMod("VRChat Mic Indicators [B]");
    pressMod("Microphone Feedback"); frames(2); CHECK(sim::echo);
    pressMod("Microphone Feedback"); frames(2); CHECK(!sim::echo && see().empty());
    clean();
}

static void testLook() {
    clean();
    menuSettings = {};
    for (int i = 0; i < menu::kButtonCount; i++) CHECK(menu::lamp(0).y - menu::kDotSize / 2 > -menu::box(0).size.y / 2);
    sim::in.y = true;
    frames(1);
    auto widest = [] { float w = 0; for (auto* o : live) if (!o->isText) w = std::max(w, o->size.y); return w; };
    float first = widest();
    frames(30);
    CHECK(first < widest() - 0.01f);                              // grows as it opens
    CHECK(std::fabs(widest() - menu::kOutline.size.y) < 1e-4f);   // then stays at its full size
    // Every solid part of the menu stays inside the edge around it, and the panel has more than one color at once
    std::set<float> reds;
    int round = 0;
    for (auto* o : live) {
        if (o->isText || !o->visible) continue;
        round += o->shape == game::Shape::Column;
        Vec3 p = rotate(inverse(sim::left.rot), o->pose.pos - sim::left.pos);
        if (std::fabs(p.x - menu::kPanel.pos.x) < 1e-5f) {
            reds.insert(o->color.r);
            CHECK(std::fabs(p.y) + (o->shape == game::Shape::Column ? o->size.x : o->size.y) / 2 <= menu::kPanel.size.y / 2 + 1e-5f);
            CHECK(std::fabs(p.z) + o->size.z / 2 <= menu::kPanel.size.z / 2 + 1e-5f);
        }
    }
    CHECK(round >= 30 && reds.size() > 5);
    // The lamp at the end of a row lights up with its mod
    touch(1);
    auto lamp = [] {
        Vec3 at = (sim::left * Pose{menu::lamp(0), {}}).pos;
        for (auto* o : live) if (!o->isText && o->visible && length(o->pose.pos - at) < 1e-4f) return o->color.g;
        return -1.0f;
    };
    frames(30);
    float off = lamp();
    touch(0); frames(30);
    CHECK(off >= 0 && lamp() > off + 0.3f);
    touch(0); frames(30);
    CHECK(lamp() == off);
    touch(menu::kBack);
    clean();
}

// ---- Search ----
static menu::Spot searchSpot;
static void poke(bool left, Vec3 at) {
    Pose& h = left ? sim::left : sim::right;
    h = {{left ? -5.0f : 5.0f, 5, 5}, {}};
    frames(16);
    h.pos = at - menu::kFingertip;
    frames(2);
    h.pos = {left ? -5.0f : 5.0f, 5, 5};
    frames(1);
}
static float searchSize() { return menu::kScales[size_t(menuSettings.size)]; }
static void key(char id, bool left = false) {
    for (auto k : menu::kKeys)
        if (k.id == id) return poke(left, (menu::floatingKeys(searchSpot, searchSize()) * Pose{menu::box(k).pos * searchSize(), {}}).pos);
    CHECK(!"no such key");
}
static void type(char const* text) { for (bool left = false; *text; text++, left = !left) key(char(std::toupper(*text)), left); }  // both hands
static void pressFloating(int button, bool left = false) {
    poke(left, (menu::floatingMenu(searchSpot) * Pose{menu::box(button).pos * searchSize(), {}}).pos);
}
static std::string floatingRow(int button) {
    Pose at = menu::floatingMenu(searchSpot);
    for (auto* o : live) {
        if (!o->isText || !o->visible) continue;
        Vec3 off = rotate(inverse(at.rot), o->pose.pos - at.pos) - menu::label(button).pos * searchSize();
        if (std::fabs(off.y) < 1e-4f && std::fabs(off.z) < 1e-4f && std::fabs(off.x) < 0.004f) return o->text;
    }
    return "";
}
static void dumpSearch(char const* file) {
    std::ofstream out(file);
    Pose menuAt = menu::floatingMenu(searchSpot), keysAt = menu::floatingKeys(searchSpot, 1);
    for (auto* o : live) {
        if (!o->visible || o->text.find('\n') != o->text.npos) continue;
        for (bool keys : {false, true}) {
            Pose at = keys ? keysAt : menuAt;
            Vec3 p = rotate(inverse(at.rot), o->pose.pos - at.pos);
            if (p.x < 0.04f || p.x > 0.07f || std::fabs(p.y) > 0.26f || std::fabs(p.z) > (keys ? 0.11f : 0.25f)) continue;
            Vec3 face = rotate(inverse(at.rot) * o->pose.rot, {0, 0, 1});  // it belongs to the one it is lined up with
            if (std::min({std::fabs(face.x), std::fabs(face.y), std::fabs(face.z)}) > 0.01f || std::max({std::fabs(face.x), std::fabs(face.y), std::fabs(face.z)}) < 0.7f) continue;
            if (std::max({std::fabs(face.x), std::fabs(face.y), std::fabs(face.z)}) < 0.99f && std::fabs(face.x) > 0.01f) continue;
            Vec3 s = o->size;
            if (o->shape == game::Shape::Column) s = {s.y * 2, s.x, s.z};
            out << (o->isText ? "text" : o->shape == game::Shape::Cube ? "cube" : "round") << '\t' << p.x << '\t' << p.y << '\t'
                << p.z - (keys ? 0.37f : 0) << '\t' << s.x << '\t' << s.y << '\t' << s.z << '\t' << o->color.r << '\t'
                << o->color.g << '\t' << o->color.b << '\t' << o->text << '\n';
            break;
        }
    }
}
static void testSearch() {
    clean();
    menuSettings = {};
    Pose leftBefore = sim::left, rightBefore = sim::right, headBefore = sim::head;
    // Keys are apart, on the panel, and there is one for every letter and digit
    std::set<char> ids;
    for (size_t a = 0; a < menu::kKeys.size(); a++) {
        auto p = menu::kKeys[a];
        ids.insert(p.id);
        CHECK(std::fabs(p.y) + p.width / 2 < menu::kKeyPanel.size.y / 2 && std::fabs(p.z) + menu::kKeyHeight / 2 < menu::kKeyPanel.size.z / 2);
        for (size_t b = 0; b < a; b++) {
            auto q = menu::kKeys[b];
            CHECK(std::fabs(p.y - q.y) > (p.width + q.width) / 2 || std::fabs(p.z - q.z) > menu::kKeyHeight);
        }
    }
    CHECK(ids.size() == 41);
    // Both face you, the right way up, whichever way you look, and don't touch each other
    for (float turn : {0.0f, 1.0f, 3.0f, -2.0f})
        for (float size : menu::kScales) {
            menu::Spot s{{1, 2, 3}, turn};
            Pose m = menu::floatingMenu(s), k = menu::floatingKeys(s, size);
            CHECK(length(rotate(m.rot, {1, 0, 0}) - rotate(yaw(turn), {0, 0, -1})) < 1e-4f);
            CHECK(length(rotate(m.rot, {0, 1, 0}) - rotate(yaw(turn), {-1, 0, 0})) < 1e-4f);
            CHECK(length(rotate(m.rot, {0, 0, 1}) - Vec3{0, 1, 0}) < 1e-4f);
            CHECK(dot(rotate(k.rot, {1, 0, 0}), normalized(s.head - k.pos)) > 0.9f && rotate(k.rot, {0, 0, 1}).y > 0.5f);
            float menuBottom = (m * Pose{Vec3{0.05f, 0, -0.2371f} * size, {}}).pos.y;
            float keysTop = (k * Pose{Vec3{0.06f, 0, menu::kKeyPanel.size.z / 2} * size, {}}).pos.y;
            CHECK(keysTop < menuBottom);
        }

    sim::head = {{0, 2, 0}, yaw(0.5f)};
    searchSpot = {sim::head.pos, 0.5f};
    touch(menu::kSearch);
    sim::in = {};
    frames(30);
    CHECK(menuOpen && !live.empty());  // floats without holding the button
    CHECK(floatingRow(0).rfind("Search", 0) == 0 && floatingRow(1) != "");
    // Every key sounds like the game's computer, on the hand that pressed it; the menu's buttons keep their click
    sim::heard.clear();
    int clicks = sim::clicks;
    key('W', true); key('A'); key(menu::kEnter, true);
    CHECK((sim::heard == std::vector<std::pair<int, bool>>{{66, true}, {66, false}, {66, true}}) && sim::clicks == clicks);
    key(menu::kEnter);  // switches it back
    CHECK(!anyOn());
    int volume = menuSettings.volume;
    menuSettings.volume = 0;
    sim::heard.clear();
    key(menu::kClear);
    CHECK(sim::heard.empty());
    menuSettings.volume = volume;
    pressFloating(menu::kNext);
    CHECK(sim::heard.empty() && sim::clicks == clicks + 1);
    pressFloating(menu::kPrevious);
    menu::Finger typing;
    CHECK(typing.press(1, 10, menu::kKeyCooldown) && !typing.press(1, 10.05, menu::kKeyCooldown));
    CHECK(!typing.press(-1, 10.06) && typing.press(1, 10.12, menu::kKeyCooldown));

    type("wallwalk");
    CHECK(floatingRow(0).rfind("wallwalk", 0) == 0 && floatingRow(1) == "Wall Walk [Grips]" && floatingRow(2) == "Legitimate Wall Walk [Grips]" && floatingRow(3).empty());
    frames(30);
    dumpSearch("menu-search-one.tsv");
    key(menu::kEnter);
    CHECK(named("Wall Walk [Grips]").enabled);
    key(menu::kEnter, true);
    CHECK(!named("Wall Walk [Grips]").enabled);
    key(menu::kErase);
    CHECK(floatingRow(0).rfind("wallwal", 0) == 0 && floatingRow(0)[7] != 'k');
    key(menu::kClear);
    type("FLY");
    CHECK(floatingRow(1) == "Fly [A]");  // names that start with it come first
    pressFloating(1, true);              // the hand that held the menu can press it now
    CHECK(named("Fly [A]").enabled);
    frames(30);
    dumpSearch("menu-search.tsv");
    std::string first = floatingRow(1);
    pressFloating(menu::kNext);
    CHECK(floatingRow(1) != first && floatingRow(0).rfind("fly", 0) == 0);
    pressFloating(menu::kPrevious);
    CHECK(floatingRow(1) == first);
    pressFloating(0);  // the box itself does nothing
    CHECK(floatingRow(1) == first);
    pressFloating(1);
    CHECK(!named("Fly [A]").enabled);
    type("zz");
    CHECK(floatingRow(1) == "No results found");
    key(menu::kEnter);
    pressFloating(1);
    CHECK(!anyOn());
    for (int i = 0; i < 30; i++) key('Q');
    CHECK(floatingRow(0).size() == menu::kMaxQuery + 1);

    // A public lobby locks what you find, but not the menu's own settings
    key(menu::kClear);
    type("SPEEDBOOST");
    CHECK(floatingRow(1) == "Speed Boost");
    for (LobbyInfo locked : {LobbyInfo{true, false, "forest;DEFAULT;Casual;;"}, LobbyInfo{}}) {
        sim::lobby = locked;
        frames(2);
        key(menu::kEnter);
        CHECK(!named("Speed Boost").enabled && !anyOn());
        pressFloating(1);
        CHECK(!named("Speed Boost").enabled && !anyOn());
    }
    key(menu::kClear);
    type("OUTLINEMENU");
    key(menu::kEnter);
    CHECK(menuSettings.outline);
    key(menu::kEnter);
    CHECK(!menuSettings.outline);
    sim::lobby = {true, true, "x"};

    // Works at every size, and comes along when you move away or press the menu button
    key(menu::kClear);
    type("MENUSIZE");
    key(menu::kEnter);
    CHECK(menuSettings.size == 2 && floatingRow(1) == "Menu Size: Big");
    key(menu::kEnter);
    CHECK(menuSettings.size == 0 && floatingRow(1) == "Menu Size: Small");
    key(menu::kEnter);
    CHECK(menuSettings.size == 1);
    sim::head.pos.x = 0.5f;
    frames(5);
    CHECK(floatingRow(0) != "");
    sim::head.pos.x = 3;
    frames(5);
    CHECK(floatingRow(0).empty());
    searchSpot.head = sim::head.pos;
    CHECK(floatingRow(0) != "");
    sim::head.rot = yaw(2);
    sim::in.y = true; frames(2); sim::in = {}; frames(2);
    searchSpot.yaw = 2;
    CHECK(floatingRow(0) != "" && floatingRow(1) == "Menu Size: Normal");
    key(menu::kClose);
    frames(3);
    CHECK(live.empty() && !menuOpen);

    // Closing with the search button or Return puts you back on the page you left
    sim::left = leftBefore; sim::right = rightBefore;
    touch(3);
    std::string row = rowText(0);
    for (int button : {int(menu::kSearch), int(menu::kBack)}) {
        searchSpot = {sim::head.pos, yawOf(sim::head.rot)};
        touch(menu::kSearch);
        frames(30);
        CHECK(floatingRow(0) != "");
        sim::in = {};
        pressFloating(button);
        frames(2);
        CHECK(live.empty());
        sim::left = leftBefore; sim::right = rightBefore;
        sim::in.y = true;
        frames(30);
        CHECK(rowText(0) == row);
    }
    // Buttons that were hidden when the menu opened have the right size later
    touch(menu::kBack);
    menuSettings.size = 0;
    sim::in = {}; frames(2); sim::in.y = true; frames(30);
    touch(1); frames(30);
    Vec3 back = (sim::left * Pose{menu::box(menu::kBack).pos * 0.8f, {}}).pos;
    bool right = false;
    for (auto* o : live)
        if (!o->isText && o->visible && o->shape == game::Shape::Cube && length(o->pose.pos - back) < 1e-4f)
            right = std::fabs(o->size.z - menu::box(menu::kBack).size.z * 0.8f) < 1e-5f;
    CHECK(right);
    touch(menu::kBack);
    menuSettings.size = 1;
    sim::head = headBefore;
    clean();
}

static void ask(int button);  // defined below

static void testLanguages() {
    clean();
    menuSettings = {};
    *named("Fly Speed").value = 1;
    // Every category, mod, option with letters and help text has German and Spanish text, and the help fits the card
    for (auto& c : categories()) {
        CHECK(hasTranslation(c.name));
        for (auto& m : c.mods) {
            CHECK(hasTranslation(m.name));
            auto a = aboutMod(m);
            CHECK(hasTranslation(a.what) && hasTranslation(a.how));
            for (auto const& o : m.options) {
                std::string s = o;
                bool letters = false, native = s == "English" || s == "Deutsch" || s == "Español";
                for (unsigned char ch : s) letters = letters || std::isalpha(ch);
                if (letters && !native) CHECK(hasTranslation(o));
            }
            for (int lang : {1, 2}) {
                menuSettings.language = lang;
                size_t lines = 3;
                for (std::string const* part : {&a.what, &a.how}) lines += wrapped(tr(*part), menu::kAboutWidth / (menu::kAboutLine / 1.15f) * 0.95f, false).size();
                if (lines > static_cast<size_t>(menu::kAboutLines)) std::printf("long %s text: %s (%zu lines)\n", lang == 1 ? "DE" : "ES", m.name.c_str(), lines);
                CHECK(lines <= static_cast<size_t>(menu::kAboutLines));
            }
        }
    }
    menuSettings.language = 0;

    // Picking German with the Language mod translates the rows right away
    CHECK(named("Language").label() == "Language: English");
    pressMod("Language");
    CHECK(menuSettings.language == 1);
    CHECK(named("Language").label() == "Sprache: Deutsch");
    CHECK(named("Fly Speed").label() == "Flugtempo: Normal");
    CHECK(named("Tag Gun [RG + RT]").label() == "Tag-Pistole [RG + RT]");
    CHECK(named("Tag Self").label() == "Tag-Selbst");
    frames(2);
    auto shown = [](char const* s) {  // card text is wrapped and styled, so join it first
        std::string flat;
        for (auto* o : live) if (o->isText && o->visible) {
            for (char ch : o->text) flat += ch == '\n' ? ' ' : ch;
            flat += '\n';
        }
        return flat.find(s) != std::string::npos;
    };
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::in = {}; frames(3); sim::in.y = true; frames(20);
    auto toMainDe = [] {
        for (int guard = 0; guard < 20; guard++) {
            if (rowText(0).rfind("Aktiviert", 0) == 0) return;
            if (rowText(menu::kBack) == "Zurück") touch(menu::kBack);
            else touch(menu::kNext);
        }
    };
    toMainDe();
    CHECK(rowText(0) == "Aktiviert (0)");
    CHECK(rowText(1) == "Fliegen" && rowText(2) == "Tempo");
    CHECK(rowText(menu::kLeave) == "Trennen" && rowText(menu::kSearch).empty() && rowText(menu::kIllegal) == "Illegaler Modus");
    CHECK(shown("Private Lobby"));
    touch(1);
    CHECK(rowText(0) == "Fliegen [A]" && rowText(1) == "Trigger-Fliegen [RT]" && rowText(menu::kBack) == "Zurück");
    ask(0);
    CHECK(shown("Fliegen [A]") && shown("Was er macht") && shown("So benutzt du ihn"));
    CHECK(rowText(menu::kRows - 1) == "Fliegen [A]");
    touch(menu::kBack);
    CHECK(rowText(0) == "Fliegen [A]");
    touch(menu::kBack);
    CHECK(rowText(0).rfind("Aktiviert", 0) == 0);
    // The ban warning speaks German too
    touch(menu::kIllegal);
    CHECK(rowText(menu::kIllegal) == "Illegal bestätigen" && rowText(menu::kRows - 1) == "Trotzdem aktivieren");
    CHECK(shown("Bann-Warnung") && shown("Gorilla Tag kann dein Konto sperren"));
    touch(menu::kBack);
    CHECK(rowText(menu::kIllegal) == "Illegaler Modus");

    // Search finds a mod by its German name only, and setting rows read German
    searchSpot = {sim::head.pos, yawOf(sim::head.rot)};
    touch(menu::kSearch);
    sim::in = {}; frames(30);
    CHECK(floatingRow(0).rfind("Suche", 0) == 0);
    type("TAGPISTOLE");
    CHECK(floatingRow(1) == "Tag-Pistole [RG + RT]" && floatingRow(2).empty());
    key(menu::kEnter);
    CHECK(named("Tag Gun [RG + RT]").enabled);
    key(menu::kEnter, true);
    CHECK(!named("Tag Gun [RG + RT]").enabled);
    key(menu::kClear);
    type("FLUGTEMPO");
    CHECK(floatingRow(1) == "Flugtempo: Normal");
    key(menu::kEnter);
    CHECK(*named("Fly Speed").value == 2 && floatingRow(1) == "Flugtempo: Schnell");
    *named("Fly Speed").value = 1;
    key(menu::kClear);
    type("SPEEDBOOST");
    CHECK(floatingRow(1) == "Speed-Boost");
    key(menu::kClose); frames(3);
    CHECK(live.empty() && !menuOpen);

    // Spanish
    pressMod("Language");
    CHECK(menuSettings.language == 2);
    CHECK(named("Language").label() == "Idioma: Español");
    CHECK(named("Fly Speed").label() == "Velocidad de vuelo: Normal");
    CHECK(named("Tag Gun [RG + RT]").label() == "Pistola Tag [RG + RT]");
    CHECK(named("Tag Self").label() == "Tag a mí mismo");
    frames(2);
    sim::in = {}; frames(3); sim::in.y = true; frames(20);
    auto toMainEs = [] {
        for (int guard = 0; guard < 20; guard++) {
            if (rowText(0).rfind("Activado", 0) == 0) return;
            if (rowText(menu::kBack) == "Volver") touch(menu::kBack);
            else touch(menu::kNext);
        }
    };
    toMainEs();
    CHECK(rowText(0).rfind("Activado", 0) == 0);
    CHECK(rowText(1) == "Volar" && rowText(2) == "Velocidad");
    CHECK(rowText(menu::kLeave) == "Desconectar" && rowText(menu::kSearch).empty() && rowText(menu::kIllegal) == "Modo ilegal");
    touch(1);
    CHECK(rowText(0) == "Volar [A]" && rowText(1) == "Volar con gatillo [RT]" && rowText(menu::kBack) == "Volver");
    touch(menu::kBack);
    touch(menu::kIllegal);
    CHECK(rowText(menu::kIllegal) == "Confirmar ilegal" && rowText(menu::kRows - 1) == "Activar de todos modos");
    CHECK(shown("Advertencia de baneo") && shown("Gorilla Tag puede banear tu cuenta"));
    touch(menu::kBack);
    CHECK(rowText(menu::kIllegal) == "Modo ilegal");
    searchSpot = {sim::head.pos, yawOf(sim::head.rot)};
    touch(menu::kSearch);
    sim::in = {}; frames(30);
    CHECK(floatingRow(0).rfind("Buscar", 0) == 0);
    type("PISTOLATAG");
    CHECK(floatingRow(1) == "Pistola Tag [RG + RT]" && floatingRow(2).empty());
    key(menu::kClear);
    type("FLOTAR");
    CHECK(floatingRow(1) == "Flotar [Mantener B]" && floatingRow(2) == "Flotar [Mantener RT]");
    key(menu::kClear);
    type("SPEEDBOOST");
    CHECK(floatingRow(1) == "Aumento de velocidad");
    key(menu::kClear);
    key(menu::kClose); frames(3);
    CHECK(live.empty() && !menuOpen);

    // Back to English
    pressMod("Language");
    CHECK(menuSettings.language == 0 && named("Language").label() == "Language: English");
    CHECK(named("Fly Speed").label() == "Fly Speed: Normal");

    // The choice is saved, and a fresh start is English again
    std::remove("lang.txt");
    loadMods("lang.txt");
    pressMod("Language");
    CHECK(menuSettings.language == 1 && exists("lang.txt"));
    restart();
    CHECK(menuSettings.language == 0 && named("Language").label() == "Language: English");
    loadMods("lang.txt");
    CHECK(menuSettings.language == 1 && named("Language").label() == "Sprache: Deutsch");
    loadMods("");
    menuSettings.language = 0;
    std::remove("lang.txt"); std::remove("lang.txt.starting");
    clean();
}

static void testExtras() {
    clean();
    // One frame of just this mod: what it makes of a velocity
    auto once = [](char const* n, Vec3 vel, bool touching) {
        sim::vel = vel; sim::touching = touching;
        Frame f{sim::in, sim::in, sim::head, sim::left, sim::right, vel, sim::pos, 0.014f, now};
        named(n).tick(f);
        return f.vel;
    };
    once("Hop Assist", {}, true);
    CHECK(std::fabs(once("Hop Assist", {0, 5, 0}, false).y - 6.5f) < 1e-3f);
    CHECK(once("Hop Assist", {0, 5, 0}, false).y == 5);  // only as you push off
    once("Hop Assist", {}, true);
    CHECK(once("Hop Assist", {0, 20, 0}, false).y == 20);  // never slows you
    once("Soft Bounce", {0, -10, 0}, false);
    CHECK(std::fabs(once("Soft Bounce", {}, true).y - 4) < 1e-3f);
    CHECK(once("Soft Bounce", {}, true).y == 0);
    once("Cruise Assist", {5, 0, 0}, true);
    Vec3 v = once("Cruise Assist", {3, -2, 0}, false);
    CHECK(std::fabs(v.x - 5) < 1e-3f && v.y == -2);
    CHECK(length(once("Cruise Assist", {}, false)) == 0);  // stopping is still possible
    sim::in.leftGrab = true;
    CHECK(length(once("Anchor Movement [LG]", {5, 5, 5}, false)) < 0.2f);
    sim::in = {};
    CHECK(once("Anchor Movement [LG]", {5, 5, 5}, false).x == 5);
    clean();
    pressMod("Cinematic Slow Motion"); frames(2);
    pressMod("Cinematic Fast Motion"); frames(2);
    CHECK(!named("Cinematic Slow Motion").enabled);
    clean();
    CHECK(restored());
    // No leftover copies that do something other than their name says
    for (auto& c : categories()) for (auto& m : c.mods) CHECK(m.name.find("Preset") == std::string::npos);
}

static bool near(Vec3 a, Vec3 b, float off = 1e-3f) { return length(a - b) < off; }

// The pull mod and the 50 added with it
static void testFifty() {
    clean();
    Vec3 const start = sim::pos;
    Pose const headBefore = sim::head, rightBefore = sim::right;
    sim::head = {{0, 2, 0}, {}};
    game::Input was{};
    // One frame of just this mod
    auto once = [&](char const* n, Vec3 vel = {}, bool touching = false) {
        now += 0.014;
        sim::vel = vel; sim::touching = touching;
        Frame f{sim::in, was, sim::head, sim::left, sim::right, vel, start, 0.014f, now};
        named(n).tick(f);
        was = sim::in;
        return f;
    };
    // Lands, then pushes off at `vel`. Returns how far that moved you.
    auto pushOff = [&](Vec3 vel) { frames(1); once("Pull Mod [Grips]", vel, true); auto f = once("Pull Mod [Grips]", vel, false); CHECK(near(f.vel, vel)); return f.pos - start; };
    auto& power = *named("Pull Mod Power").value;
    power = 0;
    CHECK(length(pushOff({6.5f, 3, 0})) == 0);  // no grip
    for (auto [setting, most] : {std::pair{0, 0.25f}, {1, 0.5f}, {2, 1.0f}, {3, 2.0f}}) {
        power = setting;
        for (bool left : {false, true}) {
            sim::in = {.leftGrab = left, .rightGrab = !left};
            CHECK(near(pushOff({6.5f, 3, 0}), {most, 0, 0}));     // along the ground only, the way you go
            CHECK(near(pushOff({0, 3, -3.25f}), {0, 0, -most / 2}));  // slower pulls less
        }
    }
    CHECK(length(pushOff({0, 5, 0})) == 0);
    CHECK(near(once("Pull Mod [Grips]", {6.5f, 0, 0}, false).pos, start));  // only as you let go
    CHECK(near(once("Pull Mod [Grips]", {6.5f, 0, 0}, true).pos, start));
    sim::wallAt = 0.8f;
    CHECK(near(pushOff({6.5f, 0, 0}), {0.5f, 0, 0}));  // stops before a wall
    sim::wallAt = -1;
    power = 0;
    sim::in = {}; frames(1);

    // Flying and dashing
    CHECK(near(once("Dash Fly [A]", {1, 1, 1}).vel, {1, 1, 1}));
    sim::in.a = true;
    CHECK(near(once("Dash Fly [A]").vel, {0, 0, 8}));
    was = {};
    float left = once("Dash Left [A]").vel.x;
    CHECK(left < -1 && once("Dash Left [A]").vel.x == 0);  // once per press
    was = {};
    CHECK(std::fabs(once("Dash Right [A]").vel.x + left) < 1e-3f);
    Vec3 v = once("Zero Gravity Slingshot Fly [A]").vel;
    CHECK(v.z > 0.05f && std::fabs(v.y - 9.81f * 0.014f) < 1e-3f);
    sim::in = {};
    CHECK(length(once("Zero Gravity Slingshot Fly [A]").vel) == 0);
    CHECK(length(once("Slingshot Bark Fly [Sticks]").vel) == 0);
    CHECK(once("Bark Fly [Sticks]").vel.y > 0.1f);  // floats
    sim::in = {.leftStick = {0, 1}, .rightStick = {0, 1}};
    for (auto n : {"Bark Fly [Sticks]", "Slingshot Bark Fly [Sticks]"}) { v = once(n).vel; CHECK(v.z > 0.3f && v.y > 0.3f && std::fabs(v.x) < 1e-3f); }
    sim::in = {};
    pressMod("Noclip Dash [A]"); frames(2);
    CHECK(sim::collisions);
    sim::in.a = true; sim::vel = {}; frames(2);
    CHECK(!sim::collisions && sim::vel.z > 0.2f);
    sim::in = {}; frames(2);
    CHECK(sim::collisions);
    clean();

    // On the ground
    sim::in.leftStick = {0, 1};
    auto f = once("Sticky Drive [LS]", {3, 3, 3});  // the simulated floor is 10 m down
    CHECK(length(f.vel) == 0 && f.pos.z > start.z && std::fabs(f.pos.y - start.y + 9.25f) < 1e-3f);
    sim::wallAt = 0.2f;
    CHECK(near(once("Sticky Drive [LS]").pos, start));  // not through a wall
    sim::wallAt = -1;
    sim::in = {.a = true};
    f = once("Long Jump [A]", {4, 2, 0});
    CHECK(near(f.vel, {4, 2, 0}) && std::fabs(f.pos.x - start.x - 4 * 0.6f * 0.014f) < 1e-4f && f.pos.y == start.y);
    CHECK(near(once("Long Jump [A]", {1, 0, 0}).vel, {4, 2, 0}));  // keeps the speed you jumped with...
    now += 0.6;
    CHECK(near(once("Long Jump [A]", {1, 0, 0}).vel, {1, 0, 0}));  // ...for half a second
    sim::in = {}; once("Long Jump [A]");
    CHECK(once("Ground Helper [RG]", {1, 5, 1}).vel.y == 5);
    sim::in.rightGrab = true;
    CHECK(near(once("Ground Helper [RG]", {1, 5, 1}).vel, {1, 0, 1}) && once("Ground Helper [RG]", {0, -3, 0}).vel.y == -3);

    // Walls. This one faces -x, so it pushes you off towards -x
    sim::wallNormal = {-1, 0, 0}; sim::wallAt = 0.1f;
    frames(1); once("Wall Helper [RG]", {}, true);
    CHECK(near(once("Wall Helper [RG]", {-4, 3, 2}, false).vel, {0, 3, 2}));
    CHECK(near(once("Wall Helper [RG]", {-1, 3, 2}, false).vel, {0, 3, 2}));  // until you touch something or let go
    sim::in.rightTrigger = 1;
    CHECK(near(once("Wall Helper [RG]", {0, 4, 0}, false).vel, {0, 6, 0}));
    CHECK(near(once("Wall Helper [RG]", {0, 4, 0}, false).vel, {0, 4, 0}));  // once per pull
    sim::in = {};
    CHECK(near(once("Wall Helper [RG]", {-4, 3, 2}, false).vel, {-4, 3, 2}));
    CHECK(length(once("Legitimate Wall Walk [Grips]", {}, true).vel) == 0);
    sim::in.rightGrab = true;
    CHECK(once("Legitimate Wall Walk [Grips]", {}, true).vel.x > 0.01f);  // towards the wall
    sim::wallAt = 3;
    CHECK(length(once("Legitimate Wall Walk [Grips]", {}, false).vel) == 0);
    sim::wallAt = -1; sim::wallNormal = {0, 1, 0};
    once("Play Space Drag [Grips]"); once("Play Space Drag [Grips]");
    sim::right.pos.x += 0.1f;
    CHECK(near(once("Play Space Drag [Grips]").vel, {-1, 0, 0}));  // you go the other way than your hand
    sim::in = {};
    sim::right.pos.x += 0.1f;
    CHECK(length(once("Play Space Drag [Grips]").vel) == 0);
    sim::right = rightBefore;
    frames(1);

    // Things you place
    size_t before = live.size();
    sim::right.pos = {3, 2, 1};
    for (auto n : {"Checkpoint [RG / A]", "C4 [RG / A]", "Advanced Checkpoints [RG / LS / A]"}) {
        was = {}; sim::in = {.a = true};
        f = once(n);
        CHECK(near(f.pos, start) && length(f.vel) == 0);  // nothing placed yet
        sim::in = {.rightGrab = true}; once(n);
        CHECK(live.size() > before);
        sim::in = {.a = true}; f = once(n);
        if (named(n).name[1] == '4') CHECK(near(f.vel, normalized(Vec3{0, 1.65f, 0} - sim::right.pos) * 25));
        else CHECK(near(f.pos - start, sim::right.pos - sim::head.pos));
        named(n).off();
        CHECK(live.size() == before);
    }
    was = {};
    char const* many = "Advanced Checkpoints [RG / LS / A]";
    for (float x : {1.0f, 2.0f, 3.0f}) {
        sim::right.pos = {x, 2, 0};
        sim::in = {.rightGrab = true}; once(many); sim::in = {}; once(many);
    }
    auto goesTo = [&] { sim::in = {.a = true}; float x = once(many).pos.x - start.x; sim::in = {}; once(many); return x; };
    CHECK(std::fabs(goesTo() - 3) < 1e-3f);  // the newest
    sim::in.leftStick.x = 1; once(many); once(many); sim::in = {}; once(many);
    CHECK(std::fabs(goesTo() - 1) < 1e-3f);  // one step per flick, and round to the first
    sim::in.leftStick.x = -1; once(many); sim::in = {}; once(many);
    CHECK(std::fabs(goesTo() - 3) < 1e-3f);
    for (int i = 0; i < 30; i++) { sim::in = {.rightGrab = true}; once(many); sim::in = {}; once(many); }
    CHECK(live.size() == before + 12);
    named(many).off();
    CHECK(live.size() == before);
    was = {};
    sim::in = {}; pressMod("Drop Platform [A]"); frames(1);
    before = live.size();  // the on-screen list of what is on may have come up
    for (int i = 0; i < 20; i++) { now += 0.5; sim::in = {.a = true}; frames(2); sim::in = {}; frames(2); }
    CHECK(live.size() == before + 12);
    bool solid = false;
    for (auto* o : live) solid = solid || std::fabs(o->pose.pos.y - 0.95f) < 1e-3f;
    CHECK(solid);
    pressMod("Drop Platform [A]"); frames(1);
    CHECK(live.size() <= before);

    // Time and size
    clean();
    *named("Timer Speed").value = 5;
    pressMod("Timer"); frames(1);
    CHECK(sim::timeScale == 2);
    pressMod("Cinematic Slow Motion"); frames(1);
    CHECK(!named("Timer").enabled);
    clean();
    CHECK(sim::timeScale == 1);
    *named("Timer Speed").value = 3;
    *named("Arm Length").value = 3;
    pressMod("Extenders [RT]"); frames(1);
    CHECK(sim::arm < 1.05f);
    frames(80);
    CHECK(std::fabs(sim::arm - 1.6f) < 1e-3f);
    sim::in.rightTrigger = 1; frames(36);
    CHECK(sim::arm > 1.2f && sim::arm < 1.4f);
    pressMod("Long Arms"); frames(1);
    CHECK(!named("Extenders [RT]").enabled && std::fabs(sim::arm - 1.6f) < 1e-3f);
    clean();
    CHECK(restored());

    // Heads
    auto headIs = [](Quat want) { return angleBetween(sim::rig.head.rot, sim::head.rot * want) < 0.5f; };
    for (auto [n, want] : {std::pair{"Upside Down Head", euler(0, 0, 180)}, {"Backwards Head", euler(0, 180, 0)}, {"Sideways Head", euler(0, 90, 0)}, {"Broken Neck", euler(0, 0, 90)}}) {
        pressMod(n); frames(2);
        CHECK(headIs(want));
        pressMod(n); frames(2);
        CHECK(headIs({}));
    }
    pressMod("Head Bang");
    int nods = 0;
    float last = 0, most = 0, least = 90;
    for (int i = 0; i < 720; i++) {
        frames(1);
        float a = angleBetween(sim::rig.head.rot, sim::head.rot);
        nods += a > last + 20;
        most = std::max(most, a); least = std::min(least, a);
        last = a;
    }
    CHECK(nods >= 26 && nods <= 27 && most > 40 && least < 5);  // 159 a minute
    clean();
    sim::head = headBefore; sim::right = rightBefore; sim::pos = start;
    frames(2);
    CHECK(live.empty() && restored());
}

// Mods that move your hands: what the game sees while it moves you, and that it's put back every frame
static void testHands() {
    clean();
    Pose const headBefore = sim::head, leftBefore = sim::left, rightBefore = sim::right;
    sim::head = {{0, 2, 0}, {}};
    Vec3 const home[2]{sim::hands[0], sim::hands[1]};
    Vec3 seen[2];
    auto step = [&] {
        now += 1 / 72.0;
        Vec3 real[2]{sim::hands[0], sim::hands[1]};
        beforeMovement(now);
        for (int i : {0, 1}) seen[i] = sim::hands[i];
        modFrame(now);
        CHECK(near(sim::hands[0], real[0], 1e-4f) && near(sim::hands[1], real[1], 1e-4f));
    };
    auto steps = [&](int n) { for (int i = 0; i < n; i++) step(); };
    auto unmoved = [&] { return near(seen[0], sim::hands[0], 1e-4f) && near(seen[1], sim::hands[1], 1e-4f); };
    std::vector<char const*> const all{"Auto Walk [LS]", "Auto Funny Run [RG]", "Auto Pinch Climb [RG]", "Auto Elevator Climb [RG]", "Flick Jump [A]",
        "Throw Controllers [X / A]", "Controller Flick [X / A]", "Flip Hands", "Freeze Left Hand", "Freeze Right Hand",
        "Stick Long Arms", "Multiplied Long Arms", "Vertical Long Arms", "Horizontal Long Arms"};
    game::Input const everything{.leftGrab = true, .rightGrab = true, .x = true, .a = true, .leftStick = {0.9f, 0.9f}};
    *named("Arm Length").value = 3;
    for (auto n : all) {
        pressMod(n);
        bool always = std::string(n).back() != ']';
        steps(3);
        if (std::string(n).rfind("Freeze", 0) != 0) CHECK(unmoved() == !always);
        sim::in = everything;
        float most[2]{};
        for (int i = 0; i < 72; i++) {
            sim::hands[0].x += 0.002f; sim::hands[1].x -= 0.002f;
            step();
            for (int h : {0, 1}) { most[h] = std::max(most[h], length(seen[h] - sim::hands[h])); CHECK(std::isfinite(length(seen[h]))); }
        }
        std::string name = n;
        bool rightOnly = name == "Auto Elevator Climb [RG]" || name == "Flick Jump [A]" || name == "Freeze Right Hand";
        if ((most[0] > 0.02f) != (name != "Freeze Left Hand") || (most[1] > 0.02f) != !rightOnly) { CHECK(!"wrong hands"); std::printf("  %s\n", n); }
        sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
        step();
        CHECK(unmoved());  // public: off from the very first frame
        clean();
        sim::hands[0] = home[0]; sim::hands[1] = home[1];
        steps(2);
        CHECK(unmoved());
    }
    Vec3 const head = sim::head.pos;
    auto check = [&](char const* n, Vec3 right, Vec3 left) {
        pressMod(n); steps(3);
        if (!near(seen[0], right) || !near(seen[1], left)) { CHECK(!"wrong place"); std::printf("  %s\n", n); }
        clean(); steps(1);
    };
    auto arm = [&](Vec3 p, float x, float y) { Vec3 d = p - head; return head + Vec3{d.x * x, d.y * y, d.z * x}; };
    check("Flip Hands", home[1], home[0]);
    *named("Arm Length").value = 3;
    check("Multiplied Long Arms", arm(home[0], 1.6f, 1.6f), arm(home[1], 1.6f, 1.6f));
    check("Vertical Long Arms", arm(home[0], 1, 1.6f), arm(home[1], 1, 1.6f));
    check("Horizontal Long Arms", arm(home[0], 1.6f, 1), arm(home[1], 1.6f, 1));
    check("Stick Long Arms", home[0] + Vec3{0, 0, 0.6f}, home[1] + Vec3{0, 0, 0.6f});
    // A frozen hand still comes along with you
    pressMod("Freeze Left Hand"); steps(1);
    sim::head.pos.y += 1; sim::hands[0].y += 1; sim::hands[1].y += 1;
    sim::hands[1].x -= 0.3f;
    step();
    CHECK(near(seen[1], home[1] + Vec3{0, 1, 0}) && near(seen[0], sim::hands[0]));
    clean();
    sim::head.pos = head; sim::hands[0] = home[0]; sim::hands[1] = home[1]; steps(1);
    pressMod("Throw Controllers [X / A]"); steps(1);
    sim::in.a = true; steps(36);  // half a second: falls 1.2 m
    CHECK(seen[0].y < home[0].y - 1.0f && seen[0].y > home[0].y - 1.5f && near(seen[1], home[1]));
    sim::in = {}; step();
    CHECK(unmoved());
    clean(); steps(1);
    pressMod("Controller Flick [X / A]"); steps(1);
    for (int i = 0; i < 30; i++) { sim::hands[1].z += 2 / 72.0f; step(); }
    sim::in.x = true; sim::hands[1].z += 2 / 72.0f; step();
    Vec3 let = sim::hands[1];
    steps(36);  // moved at 2 m/s, so it flies about 1 m further
    CHECK(std::fabs(seen[1].z - let.z - 1) < 0.15f && std::fabs(seen[1].y - let.y) < 0.05f);
    clean();
    sim::hands[1] = home[1];
    sim::head = headBefore; sim::left = leftBefore; sim::right = rightBefore;
    frames(2);
    CHECK(restored());
}

static void testNewSettings() {
    clean();
    auto reopen = [] { sim::in = {}; frames(2); sim::in.y = true; frames(16); };
    // Search and Return can be hidden, and then don't work
    reopen();
    touch(1);
    CHECK(rowText(menu::kBack) == "Return");
    pressMod("Disable Return Button"); pressMod("Disable Search Button"); reopen(); touch(1);
    CHECK(rowText(menu::kBack).empty());
    std::string first = rowText(0);
    touch(menu::kBack); touch(menu::kSearch);
    CHECK(rowText(0) == first);
    reopen();
    CHECK(rowText(0).rfind("Enabled", 0) == 0);  // closing and opening is the way back
    pressMod("Disable Return Button"); pressMod("Disable Search Button"); reopen();

    // A to Z, and every row still opens and presses what it says
    pressMod("Alphabetize Menu"); pressMod("Swap Button Colors"); reopen();
    dump("menu-sorted.tsv");
    pressMod("Swap Button Colors"); reopen();
    CHECK(rowText(0).rfind("Enabled", 0) == 0);
    auto lower = [](std::string t) { for (auto& c : t) c = char(std::tolower((unsigned char)c)); return t; };
    std::string last;
    size_t shown = categories().size();
    for (size_t i = 1; i <= shown; i++) {
        size_t row = i % size_t(menu::kRows);
        if (row == 0) touch(menu::kNext);
        CHECK(lower(rowText(int(row))) > last);
        last = lower(rowText(int(row)));
    }
    touch(menu::kNext);
    CHECK(rowText(0).rfind("Enabled", 0) == 0);
    std::string tab = rowText(1);
    Category* opened = nullptr;
    for (auto& c : categories()) if (c.name == tab) opened = &c;
    CHECK(opened);
    touch(1);
    Mod* second = nullptr;
    for (auto& m : opened->mods) if (m.label() == rowText(1)) second = &m;
    CHECK(second && lower(rowText(0)) < lower(rowText(1)));
    if (second && second->kind == Mod::Toggle) { touch(1); CHECK(second->enabled); touch(1); CHECK(!second->enabled); }
    pressMod("Alphabetize Menu"); reopen();
    touch(menu::kBack);
    while (rowText(0).rfind("Enabled", 0) != 0) touch(menu::kNext);

    // Guns
    sim::in = {}; frames(2);
    Pose const leftBefore = sim::left, rightBefore = sim::right;
    sim::left = {{-1, 1, 0}, {}}; sim::right = {{1, 1, 0}, {}};
    auto gun = [](game::Input in) { Frame f{in, in, sim::head, sim::left, sim::right, {}, {}, 0.014f, now}; return gunHand(f); };
    game::Input const grip{.rightGrab = true}, both{.rightGrab = true, .rightTrigger = 1}, lefts{.leftGrab = true, .leftTrigger = 1};
    CHECK(!gun({}).grip && gun(grip).grip && !gun(grip).trigger && gun(both).trigger && !gun(lefts).grip && gun(grip).hand.pos.x == 1);
    pressMod("Gripless Guns");
    CHECK(gun({}).grip && !gun({}).trigger);
    pressMod("Gripless Guns"); pressMod("Triggerless Guns");
    CHECK(!gun({}).trigger && gun(grip).trigger);
    pressMod("Triggerless Guns"); pressMod("Swap Gun Hand");
    CHECK(gun(lefts).grip && gun(lefts).trigger && !gun(both).grip && gun(lefts).hand.pos.x == -1);
    pressMod("Swap Gun Hand");
    // The dot moves smoothly only when that is on
    pressMod("Teleport Gun [RG + RT]");
    sim::in = grip; frames(3);
    auto dot = [] { for (auto* o : live) if (!o->isText && o->visible) return o->pose.pos; return Vec3{}; };
    CHECK(near(dot(), {1, -9, 0}));  // along the fingers, not the top of the controller
    pressMod("Smooth Gun Pointer"); frames(1);
    sim::right.pos.x = 2; frames(2);
    CHECK(dot().x > 1.1f && dot().x < 1.6f);
    frames(72);
    CHECK(near(dot(), {2, -9, 0}, 0.01f));
    pressMod("Smooth Gun Pointer");
    sim::left = leftBefore; sim::right = rightBefore;
    clean();
    CHECK(live.empty() && restored());
}

// Everything you aim goes the way your hand faces: along the fingers, like the menu's touch ball
static void testPointing() {
    clean();
    Pose const leftBefore = sim::left, rightBefore = sim::right;
    Vec3 const start = sim::pos;
    for (Quat turn : {euler(-90, 0, 0), euler(-90, 70, 0), euler(-60, -120, 30)}) {
        sim::left = {{-1, 3, 0}, turn}; sim::right = {{1, 3, 0}, turn};
        Vec3 const way = normalized(rotate(turn, menu::kFingertip));
        auto somethingAt = [](Vec3 at) { for (auto* o : live) if (!o->isText && o->visible && near(o->pose.pos, at, 0.01f)) return true; return false; };
        for (bool left : {false, true}) {  // Swap Gun Hand too
            if (left) pressMod("Swap Gun Hand");
            Vec3 hit = (left ? sim::left : sim::right).pos + way * 10;
            for (auto n : {"Fly Towards Gun [RG + RT]", "Platform Gun [RG + RT]", "Teleport Gun [RG + RT]", "Airstrike [RG + RT]", "Portal Gun [RG + RT / LT]", "Draw Gun [RG + RT]", "Rig Gun [RG + RT]"}) {
                pressMod(n);
                sim::in = left ? game::Input{.leftGrab = true} : game::Input{.rightGrab = true};
                frames(2);
                if (!somethingAt(hit)) { CHECK(!"aims somewhere else"); std::printf("  %s\n", n); }
                clean();
            }
            if (left) pressMod("Swap Gun Hand");
        }
        pressMod("Hand Fly [RG]"); sim::in.rightGrab = true; frames(1);
        Vec3 from = sim::pos; frames(20);
        CHECK(length(sim::pos - from) > 0.5f && near(normalized(sim::pos - from), way, 0.01f));
        clean();
        pressMod("Laser Pointers"); frames(2);
        CHECK(somethingAt(sim::left.pos + way * 10) && somethingAt(sim::right.pos + way * 10));
        clean();
        for (bool left : {false, true}) {  // both grapples pull you that way
            pressMod(left ? "Left Grapple [LT]" : "Right Grapple [RT]"); sim::vel = {};
            sim::in = left ? game::Input{.leftTrigger = 1} : game::Input{.rightTrigger = 1}; frames(3);
            CHECK(length(sim::vel) > 0.1f && near(normalized(sim::vel), way, 0.02f) && somethingAt((left ? sim::left : sim::right).pos + way * 10));
            clean();
        }
        pressMod("Throw Balls [A]"); sim::in.a = true; frames(1);
        CHECK(somethingAt(sim::right.pos + way * 0.3f));
        clean();
    }
    sim::left = leftBefore; sim::right = rightBefore; sim::pos = start;
    clean();
    CHECK(live.empty() && restored());
}

static void testEnabledTab() {
    clean();
    std::vector<char const*> const names{"Halo", "Crown", "Tail", "Wings", "Low Gravity", "Hand Cubes", "Fireflies", "Speed Boost", "Compass"};
    sim::in.y = true; frames(16);
    CHECK(rowText(0) == "Enabled (0)");
    touch(0);
    CHECK(rowText(0) == "Nothing is on yet");
    touch(0);
    for (auto n : names) pressMod(n);
    touch(menu::kBack);
    CHECK(rowText(0) == "Enabled (9)");
    touch(0);
    CHECK(rowText(0) == "Speed Boost" && named("Speed Boost").running);
    dump("menu-enabled.tsv");
    touch(0);
    CHECK(!named("Speed Boost").enabled && !named("Speed Boost").running && rowText(0) == "Low Gravity");
    pressMod("Speed Boost");
    touch(menu::kBack); touch(0);
    touch(menu::kNext);
    CHECK(rowText(0) == "Compass" && rowText(1).empty());
    touch(0);  // the last one on page 2: back to page 1
    CHECK(!named("Compass").enabled && rowText(7) == "Fireflies");
    // Locked in a public lobby, like everything else
    sim::lobby = {true, false, "forest;DEFAULT;Casual;;"};
    frames(2);
    touch(0);
    CHECK(named("Speed Boost").enabled && !anyOn());
    sim::lobby = {true, true, "x"};
    touch(menu::kBack);
    clean();
}

static void testMenuSettings() {
    clean();
    auto title = [] {
        Vec3 at = (sim::left * Pose{menu::kTitle.pos * menu::kScales[size_t(menuSettings.size)], {}}).pos;
        for (auto* o : live) if (o->isText && o->visible && length(o->pose.pos - at) < 1e-4f) return o->text;
        return std::string("?");
    };
    auto reopen = [] { sim::in = {}; frames(2); sim::in.y = true; frames(16); };
    pressMod("Uppercase Mode"); reopen();
    {  // the page number has the theme's accent color
        Color ink = lerp(menu::kThemes[0].on, menu::kThemes[0].text, 0.3f);
        auto byte = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255); };
        char tag[40];
        std::snprintf(tag, sizeof tag, "<color=#%02X%02X%02X>[1]</color>", byte(ink.r), byte(ink.g), byte(ink.b));
        CHECK(title() == "HYPERVIPER MENU " + std::string(tag) && rowText(1) == "FLY" && rowText(menu::kNext) == ">");
    }
    pressMod("Lowercase Mode"); reopen();
    CHECK(rowText(1) == "fly");
    pressMod("Lowercase Mode"); pressMod("Underline Text"); reopen();
    CHECK(rowText(1) == "<u>Fly</u>");
    pressMod("Underline Text"); pressMod("Disable Page Number"); pressMod("Disable Menu Title"); pressMod("Disable Disconnect Button"); reopen();
    CHECK(title().empty() && rowText(menu::kLeave).empty());
    int leaves = sim::leaves;
    touch(menu::kLeave);
    CHECK(sim::leaves == leaves);
    pressMod("Disable Page Number"); pressMod("Disable Menu Title"); pressMod("Disable Disconnect Button");
    pressMod("Checkbox Buttons"); pressMod("Outline Menu"); pressMod("Halo"); reopen();
    touch(0);
    CHECK(rowText(0) == "[x] Halo");
    touch(menu::kBack);
    pressMod("Checkbox Buttons"); pressMod("Outline Menu"); pressMod("Halo");

    // Right hand: opens with B, faces out of the other palm, and the left hand presses it
    pressMod("Right Hand Menu [B]");
    sim::in = {}; sim::in.y = true; frames(2);
    CHECK(live.empty());
    sim::in = {}; sim::in.b = true;
    sim::left = {{5, 5, 5}, {}}; sim::right = {{0.3f, 1.7f, 0.4f}, {}}; frames(16);
    CHECK(!live.empty());
    Pose menu{sim::right.pos, Quat{0, 0, 1, 0}};
    int clicks = sim::clicks;
    sim::left.pos = (menu * Pose{menu::box(1).pos * menu::kScales[size_t(menuSettings.size)], {}}).pos - menu::kFingertip;
    CHECK(sim::left.pos.x < sim::right.pos.x);
    frames(2);
    CHECK(sim::clicks == clicks + 1);
    sim::left.pos = {5, 5, 5}; frames(16);
    sim::left.pos = (menu * Pose{menu::box(menu::kBack).pos * menu::kScales[size_t(menuSettings.size)], {}}).pos - menu::kFingertip;
    frames(2);
    pressMod("Right Hand Menu [B]");
    sim::left = {{-0.3f, 1.7f, 0.4f}, {}}; sim::right = {{5, 5, 5}, {}};
    clean();
    CHECK(live.empty());
}

// Saved mods wait until your player exists; before that there is nothing for them to change
// ---- Holding A and picking a mod opens its page ----
static std::string aboutText() {
    for (auto* o : live)
        if (o->isText && o->visible && (o->text.find("What it does") != o->text.npos || o->text.find("WHAT IT DOES") != o->text.npos)) return o->text;
    return "";
}
static void ask(int button) {  // like touch(), holding A as your hand comes to the menu
    float scale = menu::kScales[size_t(menuSettings.size)];
    sim::in.y = true;
    Vec3 at = (sim::left * Pose{menu::box(button).pos * scale, {}}).pos - menu::kFingertip;
    sim::right = {at + rotate(sim::left.rot, {0.08f, 0, 0}), {}};
    frames(16);
    sim::in.a = true;
    frames(3);
    sim::right.pos = at;
    frames(2);
    sim::right.pos = at + rotate(sim::left.rot, {0.08f, 0, 0});
    frames(3);
    sim::in.a = false;
    frames(2);
}
static bool mentions(std::string const& text, std::string const& word) {
    auto part = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; };
    for (size_t at = text.find(word); at != text.npos; at = text.find(word, at + 1))
        if ((at == 0 || !part(text[at - 1])) && (at + word.size() >= text.size() || !part(text[at + word.size()]) || text[at + word.size()] == 's')) return true;
    return false;
}
static void testAbout() {
    // Every mod has a text, it fits on the page, and it names the buttons that are in the mod's name
    size_t count = 0;
    for (auto& c : categories())
        for (auto& m : c.mods) {
            count++;
            auto a = aboutMod(m);
            bool bad = a.what.size() < 10 || a.how.size() < 5 || a.what.back() != '.' || a.how.back() != '.';
            for (bool capitals : {false, true}) {
                size_t lines = 3;
                for (auto* part : {&a.what, &a.how}) lines += wrapped(*part, menu::kAboutWidth / (menu::kAboutLine / 1.15f) * 0.95f, capitals).size();
                bad = bad || lines > static_cast<size_t>(menu::kAboutLines);
            }
            std::string how = a.how;
            size_t open = m.name.find('[');
            if (open != m.name.npos) {
                std::string keys = m.name.substr(open);
                std::pair<char const*, char const*> const names[]{{"A", "A"}, {"B", "B"}, {"X", "X"}, {"LT", "left trigger"}, {"RT", "right trigger"},
                    {"LG", "left grip"}, {"RG", "right grip"}, {"LS", "left stick"}, {"RS", "right stick"}, {"Grips", "grip"}, {"Sticks", "stick"}, {"Triggers", "triggers"}};
                for (auto [key, name] : names) {
                    if (!mentions(keys, key)) continue;
                    std::string any = how;
                    if (std::strlen(key) > 1) for (auto& ch : any) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (!mentions(any, name)) { bad = true; std::printf("%s is not in the text of ", name); }
                }
            }
            if (bad) std::printf("bad text: %s\n", m.name.c_str());
            CHECK(!bad);
        }
    CHECK(count == aboutCount());  // none left over from a mod that is gone
    CHECK(wrapped("aa bb", 1, false).size() == 2 && wrapped("aa bb", 9, false).size() == 1 && wrapped("", 9, false).size() == 1);

    clean();
    menuSettings = {};
    Pose leftBefore = sim::left, rightBefore = sim::right, headBefore = sim::head;
    auto title = [] {
        Vec3 at = (sim::left * Pose{menu::kTitle.pos, {}}).pos;
        for (auto* o : live) if (o->isText && o->visible && length(o->pose.pos - at) < 1e-4f) return o->text;
        return std::string();
    };
    sim::in = {}; frames(2);
    touch(1);
    CHECK(rowText(0) == "Fly [A]");
    Vec3 before = sim::pos;
    pressMod("Fly [A]");  // it is on, and A must not fly you while it is for the menu
    ask(1);
    CHECK(title() == "Trigger Fly [RT]" && !named("Trigger Fly [RT]").enabled && length(sim::pos - before) == 0);
    CHECK(aboutText().find("Hold right trigger") != std::string::npos);
    CHECK(rowText(0).empty() && rowText(6).empty() && rowText(7) == "Trigger Fly [RT]" && rowText(menu::kBack) == "Return");
    touch(3); CHECK(title() == "Trigger Fly [RT]");  // the rows under the text can't be pressed
    dump("about-fly.tsv");
    touch(7); CHECK(named("Trigger Fly [RT]").enabled);  // its own button works
    touch(7); CHECK(!named("Trigger Fly [RT]").enabled);
    touch(menu::kNext); CHECK(title() == "Joystick Fly [LS]");
    touch(menu::kPrevious); touch(menu::kPrevious); touch(menu::kPrevious);
    CHECK(title() == "Fly Speed");  // round to the last one
    dump("about-choice.tsv");
    touch(menu::kBack);
    CHECK(aboutText().empty() && rowText(0) == "Fly [A]" && rowText(1) == "Trigger Fly [RT]");
    // A away from the menu still flies
    sim::right = {{5, 5, 5}, {}}; frames(2);
    sim::in.a = true; frames(5); sim::in.a = false; frames(2);
    CHECK(length(sim::pos - before) > 0.1f);
    // One that started away from the menu still opens a page, and closing the menu closes the page
    pressMod("Fly [A]");
    ask(2);
    CHECK(!aboutText().empty());
    sim::in = {}; frames(3); sim::in.y = true; frames(16);
    CHECK(aboutText().empty() && rowText(0) == "Fly [A]");
    // Categories just open
    touch(menu::kBack);
    ask(1);
    CHECK(aboutText().empty() && rowText(0) == "Fly [A]");
    // You can read about locked mods, but not switch them on
    sim::lobby = {true, false, "forest;DEFAULT;Infection;;"};
    frames(3);
    ask(0);
    CHECK(title() == "Fly [A]" && !aboutText().empty());
    touch(7); CHECK(!named("Fly [A]").enabled);
    touch(menu::kBack);
    sim::lobby = {true, true, "x"};
    frames(2);
    // Longest page, in capitals and big
    menuSettings.upper = true;
    menuSettings.hideReturn = true;
    ask(5);
    CHECK(aboutText().find("HOLD A TO SPEED UP") != std::string::npos && rowText(menu::kBack) == "RETURN");
    dump("about-capitals.tsv");
    sim::in = {}; frames(3);  // closing goes back to the categories, because Return is hidden
    menuSettings = {};
    sim::in = {}; frames(3);

    // Flick Jump moves your hand before the menu runs, so A must be kept from it too
    pressMod("Flick Jump [A]");
    sim::in.y = true; frames(16);
    sim::right = {(sim::left * Pose{menu::box(3).pos, {}}).pos - menu::kFingertip + rotate(sim::left.rot, {0.08f, 0, 0}), {}};
    frames(3);
    beforeMovement(now += 0.01);
    float idle = sim::hands[0].y;
    modFrame(now);
    sim::in.a = true;
    beforeMovement(now += 0.01);
    CHECK(std::fabs(sim::hands[0].y - idle) < 0.2f);
    modFrame(now);
    sim::in.a = false; frames(2);
    sim::right = {{5, 5, 5}, {}}; frames(2);
    sim::in.a = true;
    beforeMovement(now += 0.01);
    CHECK(sim::hands[0].y < idle - 1);  // and it does work away from the menu
    modFrame(now);
    pressMod("Flick Jump [A]");
    sim::in = {}; frames(3);

    // From the search results, and typing goes back to them
    sim::head = {{0, 2, 0}, yaw(0.5f)};
    searchSpot = {sim::head.pos, 0.5f};
    touch(menu::kSearch);
    sim::in = {}; frames(30);
    key('H', true); key('A', true); key('L', true); key('O', true);
    Pose at = menu::floatingMenu(searchSpot);
    sim::right = {(at * Pose{menu::box(1).pos + Vec3{0.08f, 0, 0}, {}}).pos - menu::kFingertip, {}};
    frames(3); sim::in.a = true; frames(2);
    sim::right.pos = (at * Pose{menu::box(1).pos, {}}).pos - menu::kFingertip; frames(2);
    sim::right = {{5, 5, 5}, {}}; sim::in = {}; frames(30);
    CHECK(aboutText().find("golden ring") != std::string::npos && !named("Halo").enabled);
    key(menu::kErase, true); frames(3);
    CHECK(aboutText().empty() && floatingRow(1) == "Half Volume");
    key(menu::kClose, true);
    sim::in = {}; frames(5);
    CHECK(!menuOpen);
    sim::left = leftBefore, sim::right = rightBefore, sim::head = headBefore;
    clean();
}

// The ImGui Menu, used the way you would: point, pull the trigger, scroll and grab
static void aim(float x, float y) {
    constexpr float k = 0.70710678f;
    Quat rot = sim::panel.pose.rot;
    Vec3 at{(x / imgui_menu::kWidth - 0.5f) * sim::panel.scale, (imgui_menu::kHeight / 2.0f - y) / imgui_menu::kWidth * sim::panel.scale, -0.4f};
    sim::right = {sim::panel.pose.pos + rotate(rot, at), rot * inverse(Quat{k, 0, 0, k})};
}
static void click(float x, float y) {
    aim(x, y);
    sim::in.rightTrigger = 0; frames(8);
    sim::in.rightTrigger = 1; frames(8);
    sim::in.rightTrigger = 0; frames(8);
}
static void clickTab(int i) { click(140, 95.0f + 42 * static_cast<float>(i)); }
static void clickRow(int i, float top = 102) { click(600, top + 30 + 68 * static_cast<float>(i)); }
static void clickKey(char id) {
    for (auto k : menu::kKeys) if (k.id == id) click(735 - k.y * 2225, 575 + (2 * menu::kKeyStep - k.z) / menu::kKeyStep * 58);
}
static void tapY() { sim::in.y = true; frames(3); sim::in.y = false; frames(3); }
static void dumpWindow(char const* name) {
    frames(40);
    std::ofstream f(name, std::ios::binary);
    auto put = [&f](auto const& v) {
        auto n = static_cast<uint32_t>(v.size());
        f.write(reinterpret_cast<char const*>(&n), 4);
        f.write(reinterpret_cast<char const*>(v.data()), static_cast<std::streamsize>(n * sizeof v[0]));
    };
    put(sim::panel.mesh.at), put(sim::panel.mesh.uv), put(sim::panel.mesh.color), put(sim::panel.mesh.triangles);
}
static void testStreamer() {
    clean();
    stream::resetForTest();
    menuSettings = {};
    sim::players.clear();
    sim::right = {{5, 5, 5}, {}};
    auto visible = [](std::string const& part) {
        for (auto* o : live)
            if (o->isText && o->visible && o->text.find(part) != std::string::npos) return true;
        return false;
    };

    // ---- Player platforms: the small S/M icon above Illegal toggles the labels ----
    sim::in = {}; sim::in.y = true; frames(16);
    CHECK(rowText(menu::kPlatforms) == "S/M");
    touch(menu::kPlatforms);
    CHECK(menuSettings.playerPlatforms && rowText(menu::kPlatforms) == "S/M");
    sim::in = {}; frames(3);  // menu closed, labels remain
    sim::players = {{{0, 2.2f, 1}, "Steam"}, {{0.5f, 2.2f, 1}, "Meta"}, {{-0.5f, 2.2f, 1}, "?"}};
    frames(2);
    CHECK(visible("Steam") && visible("Meta") && visible("?"));
    sim::in = {}; sim::in.y = true; frames(16);
    touch(menu::kPlatforms);
    CHECK(!menuSettings.playerPlatforms);
    sim::in = {}; frames(2);
    CHECK(!visible("Steam") && !visible("Meta"));
    // The same switch is in Menu Settings
    pressMod("Player Platforms");
    CHECK(menuSettings.playerPlatforms);
    frames(2);
    CHECK(visible("Steam"));
    sim::players.clear();
    frames(2);
    pressMod("Player Platforms");
    CHECK(!menuSettings.playerPlatforms);

    // ---- Tag Gun, Tag Blast and Auto Tag work in public lobbies without Illegal Mode ----
    clean();
    stream::resetForTest();
    menuSettings = {};
    sim::lobby = {true, false, "forest;DEFAULT;Infection;;"};
    frames(2);
    // Through the real hand menu: Tag rows are unlocked in a public lobby, other mods stay locked.
    sim::in = {}; sim::in.y = true; frames(16);
    int tagIndex = -1;
    for (size_t i = 0; i < categories().size(); i++)
        if (categories()[i].publicTag) { tagIndex = int(i) + 1; break; }
    CHECK(tagIndex > 0);
    for (int p = 0; p < tagIndex / menu::kRows; p++) touch(menu::kNext);
    CHECK(rowText(tagIndex % menu::kRows) == "Tag" && visible("LOCKED: public lobby"));
    touch(tagIndex % menu::kRows);
    CHECK(rowText(0) == "Tag Gun [RG + RT]" && rowText(1) == "Tag Blast [RT]" && rowText(2) == "Auto Tag [Near]" && rowText(3) == "Tag Self");
    CHECK(visible("Tag mode: public lobby") && !visible("LOCKED: public lobby"));  // status stops saying locked on the Tag page
    touch(0);
    CHECK(named("Tag Gun [RG + RT]").enabled && named("Tag Gun [RG + RT]").running);
    touch(0);
    CHECK(!named("Tag Gun [RG + RT]").enabled && !named("Tag Gun [RG + RT]").running);
    touch(menu::kBack);
    CHECK(visible("LOCKED: public lobby") && !visible("Tag mode: public lobby"));
    sim::in = {}; frames(3);
    sim::right = {{0.3f, 1.7f, 0.4f}, {}};
    sim::tagged = true;
    int reports = sim::tagReports;
    pressMod("Tag Gun [RG + RT]");
    frames(2);
    CHECK(named("Tag Gun [RG + RT]").enabled && named("Tag Gun [RG + RT]").running);
    CHECK(visible("Tag Gun [RG + RT]"));  // enabled-mods list stays visible for Tag mods in public lobbies
    sim::in = {}; sim::in.rightGrab = true;
    frames(2);
    sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports == reports + 1);
    sim::in = {};
    pressMod("Tag Gun [RG + RT]");
    CHECK(!named("Tag Gun [RG + RT]").enabled);
    reports = sim::tagReports;
    pressMod("Tag Blast [RT]");
    frames(1);
    sim::in = {}; sim::in.rightTrigger = 1;
    frames(1);
    CHECK(sim::tagReports > reports);
    sim::in = {};
    pressMod("Tag Blast [RT]");
    CHECK(!named("Tag Blast [RT]").enabled);

    // ---- Streamer Mode: HUD overlays off, launcher link says when the menu is open ----
    clean();  // private lobby so normal mods can run
    sim::in = {};
    pressMod("Speed Boost");
    frames(3);
    CHECK(visible("Speed Boost"));  // enabled mods list shows it
    pressMod("Streamer Mode");
    CHECK(menuSettings.streamerMode);
    frames(3);
    CHECK(!visible("Speed Boost"));
    CHECK(stream::linkSentForTest() && !stream::linkedMenuOpenForTest());
    sim::in = {}; sim::in.y = true; frames(16);  // hand menu open
    CHECK(stream::linkSentForTest() && stream::linkedMenuOpenForTest());
    sim::in = {}; frames(3);
    CHECK(!stream::linkedMenuOpenForTest());
    pressMod("Speed Boost");
    pressMod("Streamer Mode");
    CHECK(!menuSettings.streamerMode);

    // ---- Stream Chat feed parser ----
    std::vector<stream::Message> got;
    long long next = -1;
    CHECK(stream::parseFeed("1\tyoutube\tAlice\thello\n2\ttiktok\tBob\thi\tall\n", 0, &got, &next));
    CHECK(got.size() == 2 && got[0].id == 1 && got[0].platform == "youtube" && got[0].user == "Alice" && got[0].text == "hello" && next == 2);
    CHECK(got[1].platform == "tiktok" && got[1].text == "hi all");
    got.clear(); next = -1;
    CHECK(stream::parseFeed("1\tyoutube\tAlice\thello\n2\ttiktok\tBob\thi\tall\n", 2, &got, &next));
    CHECK(got.empty() && next == 2);
    CHECK(stream::parseFeed("#reset\n", 7, &got, &next) && next == 0);
    CHECK(!stream::parseFeed("<html>not a feed</html>", 0, &got, &next));
    got.clear();
    CHECK(stream::parseFeed("3\tyt\tCy\tx\n", 2, &got, &next) && got.size() == 1 && got[0].platform == "youtube" && next == 3);

    // ---- Stream Chat overlay: only while R3 is held, starts collapsed, pulled open with the hand ----
    clean();
    stream::resetForTest();
    menuSettings = {};
    menuSettings.streamChat = true;
    stream::injectMessage("youtube", "Alice", "hello");
    stream::injectMessage("tiktok", "Bob", "hi there");
    frames(2);
    CHECK(!stream::chatShown() && !visible("Stream Chat"));
    sim::in = {}; sim::in.rightStickClick = true;
    frames(2);
    CHECK(stream::chatShown() && visible("Stream Chat") && visible("Pull up"));
    CHECK(stream::openAmount() < 0.01f);
    CHECK(!visible("Alice: hello"));  // collapsed: only the top bar shows
    Pose base = menu::floating({sim::head.pos, yawOf(sim::head.rot)}, 0.72f, 0.17f, 0);
    Vec3 handle = base.pos + rotate(base.rot, Vec3{0.085f, 0, 0.034f});
    sim::right = {handle, {}};
    sim::in.rightGrab = true;
    frames(2);
    sim::right.pos.y += 0.25f;
    frames(2);
    sim::in.rightGrab = false;
    frames(10);
    CHECK(stream::openAmount() > 0.95f);
    CHECK(visible("Alice: hello") && visible("Bob: hi there"));
    CHECK(visible("YT") && visible("TT") && visible("Pull down"));
    CHECK(!stream::linkedMenuOpenForTest());  // chat overlay is not the menu, so frames keep streaming
    sim::in = {};
    frames(2);
    CHECK(!stream::chatShown() && stream::openAmount() == 0);
    CHECK(!visible("Stream Chat") && !visible("Alice: hello"));
    sim::in = {}; sim::in.rightStickClick = true;
    frames(2);
    CHECK(stream::chatShown() && stream::openAmount() < 0.01f && !visible("Alice: hello"));
    sim::in = {}; sim::in.rightStick = {0, -0.95f};  // fallback when the game reports no stick click
    frames(2);
    CHECK(stream::chatShown());
    // No helper running: offline note after pulling open
    stream::resetForTest();
    menuSettings.streamChat = true;
    sim::in = {}; sim::in.rightStickClick = true;
    stream::setChatOnlineForTest(false);
    frames(2);
    sim::right = {handle, {}};
    sim::in.rightGrab = true;
    frames(2);
    sim::right.pos.y += 0.25f;
    frames(2);
    sim::in.rightGrab = false;
    frames(10);
    CHECK(visible("Chat offline"));
    sim::in = {}; frames(2);
    CHECK(!stream::chatShown());
    menuSettings = {};
    stream::resetForTest();
    sim::in = {};
    sim::right = {{5, 5, 5}, {}};
    frames(2);
    clean();
}

// Info ESP: platform and FPS labels above every other player, drawn over walls
static void testInfoEsp() {
    clean();
    menuSettings = {};
    sim::in = {};
    sim::infos.clear();
    sim::infoPanel = {};
    sim::head = {{0, 2, 0}, {}};
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    frames(2);
    // Without the game's UI panel the mod can't work, so it can't be switched on either
    sim::missing = {game::Need::Panel};
    frames(2);
    pressMod("Info ESP");
    frames(2);
    CHECK(!game::has(game::Need::InfoEsp) && !named("Info ESP").running && !sim::infoPanel.made);
    sim::missing.clear();
    frames(2);
    pressMod("Info ESP");
    frames(2);
    CHECK(named("Info ESP").running);
    CHECK(sim::infoPanel.made && sim::infoPanel.visible);
    // World-space triangles: the panel sits at the origin, unscaled and unturned
    CHECK(sim::infoPanel.pose.pos.x == 0 && sim::infoPanel.pose.pos.y == 0 && sim::infoPanel.pose.pos.z == 0);
    CHECK(sim::infoPanel.pose.rot.x == 0 && sim::infoPanel.pose.rot.y == 0 && sim::infoPanel.pose.rot.z == 0 && sim::infoPanel.pose.rot.w == 1);
    CHECK(sim::infoPanel.scale == 1);
    auto quads = [](game::PanelMesh const& m) { return m.triangles.size() / 6; };
    auto state = [](game::PanelMesh const& m) {
        CHECK(m.at.size() % 4 == 0 && m.triangles.size() == m.at.size() / 4 * 6);
        CHECK(m.uv.size() == m.at.size() && m.color.size() == m.at.size());
        for (int i : m.triangles) if (i < 0 || static_cast<size_t>(i) >= m.at.size()) { CHECK(!"triangle in range"); break; }
        for (auto& v : m.uv) if (v.x < 0 || v.x > 1 || v.y < 0 || v.y > 1) { CHECK(!"uv in atlas"); break; }
    };
    // One test player by default: Steam, 72 FPS -> "Steam  72 FPS" has 10 glyphs that draw pixels
    state(sim::infoPanel.mesh);
    CHECK(quads(sim::infoPanel.mesh) == 10);
    for (auto& v : sim::infoPanel.mesh.at) if (length(v - Vec3{12, 2.22f, 0}) > 0.45f) { CHECK(!"label around the player"); break; }
    // Three players: Steam 72, Meta 45, unknown platform and FPS -> 10 + 9 + 5 glyphs
    sim::infos = {{{1.2f, 1.7f, 2.0f}, "Steam", 72}, {{-1.2f, 1.7f, 2.0f}, "Meta", 45}, {{0.0f, 1.7f, 2.6f}, "?", -1}};
    frames(2);
    state(sim::infoPanel.mesh);
    CHECK(quads(sim::infoPanel.mesh) == 10 + 9 + 5);
    for (auto& p : sim::infos) {
        Vec3 at{p.at.x, p.at.y + 0.12f, p.at.z};
        int near = 0;
        for (auto& v : sim::infoPanel.mesh.at) if (length(v - at) < 0.4f) near++;
        CHECK(near >= 4);  // every player has a label right above them
    }
    {
        std::ofstream f("info.mesh", std::ios::binary);
        auto put = [&f](auto const& v) {
            auto n = static_cast<uint32_t>(v.size());
            f.write(reinterpret_cast<char const*>(&n), 4);
            f.write(reinterpret_cast<char const*>(v.data()), static_cast<std::streamsize>(n * sizeof v[0]));
        };
        put(sim::infoPanel.mesh.at), put(sim::infoPanel.mesh.uv), put(sim::infoPanel.mesh.color), put(sim::infoPanel.mesh.triangles);
    }
    // FPS changes are shown right away, without rebuilding the panel
    sim::infos = {{{0.0f, 1.7f, 2.6f}, "Meta", 120}};
    frames(2);
    CHECK(quads(sim::infoPanel.mesh) == 10);  // M e t a 1 2 0 F P S
    // Switching it off hides the labels; the panel stays for next time
    sim::infos.clear();
    pressMod("Info ESP");
    frames(2);
    CHECK(!named("Info ESP").running && !sim::infoPanel.visible && sim::infoPanel.made);
    sim::infos.clear();
    clean();
}

static void testWindow() {
    clean();
    menuSettings = {};
    Pose leftBefore = sim::left, rightBefore = sim::right, headBefore = sim::head;
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::in = {};
    frames(5);
    CHECK(!sim::panel.made);  // nothing is made while the setting is off
    pressMod("ImGui Menu");
    frames(5);
    CHECK(sim::panel.visible && menuOpen);  // switching it on shows it
    // In front of you, facing you
    Vec3 to = sim::panel.pose.pos - sim::head.pos;
    CHECK(length(to) > 0.7f && length(to) < 1 && dot(normalized(to), forward(sim::panel.pose.rot)) > 0.95f);
    tapY(); CHECK(!sim::panel.visible && !menuOpen);
    tapY(); CHECK(sim::panel.visible);
    size_t objects = live.size();

    // Fly is the first mod of the first category
    clickTab(1);
    int clicks = sim::clicks;
    clickRow(0);
    CHECK(named("Fly [A]").enabled && named("Fly [A]").running && sim::clicks == clicks + 1);
    CHECK(live.size() <= objects + 3);
    dumpWindow("window-mods.mesh");
    clickTab(0);
    dumpWindow("window-enabled.mesh");
    clickRow(0);
    CHECK(!named("Fly [A]").enabled);
    CHECK(sim::panel.mesh.at.size() <= 65535);
    for (int i : sim::panel.mesh.triangles) if (i < 0 || static_cast<size_t>(i) >= sim::panel.mesh.at.size()) { CHECK(!"triangle in range"); break; }
    for (auto& v : sim::panel.mesh.at) if (std::fabs(v.x) > 0.501f || std::fabs(v.y) > 0.36f) { CHECK(!"inside the window"); break; }

    // Every tab opens, and every row on it can be scrolled to without leaving the window
    for (int i = 0; i < static_cast<int>(categories().size()) + 2; i++) {
        clickTab(i);
        aim(600, 400);
        sim::in.rightStick = {0, -1}; frames(200); sim::in.rightStick = {};
        for (auto& v : sim::panel.mesh.at) if (std::fabs(v.x) > 0.501f || std::fabs(v.y) > 0.36f) { CHECK(!"inside the window"); break; }
    }

    // Holding A opens a mod's page instead of switching it on
    clickTab(1);
    dumpWindow("window-mods-hint.mesh");
    auto askRow = [](int i, float top = 102) { sim::in.a = true; frames(2); clickRow(i, top); sim::in.a = false; frames(5); };
    pressMod("Fly [A]");
    Vec3 stood = sim::pos;
    askRow(1);
    CHECK(!named("Trigger Fly [RT]").enabled && length(sim::pos - stood) == 0);
    dumpWindow("window-about.mesh");
    pressMod("Fly [A]");
    clickRow(1); clickRow(8);  // where rows were: nothing but the page is there
    CHECK(!named("Fly [A]").enabled && !anyOn());
    int trigger = -1;  // the page's own button is somewhere under the text
    for (int y = 330; y < 840 && trigger < 0; y += 20) {
        click(600, static_cast<float>(y));
        if (named("Trigger Fly [RT]").enabled) trigger = y;
    }
    CHECK(trigger > 0);
    click(600, static_cast<float>(trigger));
    CHECK(!named("Trigger Fly [RT]").enabled);
    click(350, 126);  // Back
    clickRow(1);
    CHECK(named("Trigger Fly [RT]").enabled);  // the list again
    clickRow(1);
    // The list is where you left it
    aim(600, 400);
    sim::in.rightStick = {0, -1}; frames(200); sim::in.rightStick = {};
    auto listed = [] { frames(40); return sim::panel.mesh.at; };
    aim(600, 97); auto lower = listed();
    askRow(5);
    CHECK(!anyOn());
    click(350, 126);
    aim(600, 97); auto again = listed();
    size_t moved = 0;
    for (size_t i = 0; i < lower.size() && i < again.size(); i++) moved += length(lower[i] - again[i]) > 1e-4f;
    CHECK(lower.size() == again.size() && moved < lower.size() / 50);
    // Letting go of A while the trigger is still down
    clickTab(2); clickRow(0); CHECK(anyOn()); clickRow(0); CHECK(!anyOn());
    aim(600, 132); sim::in.a = true; frames(5); sim::in.rightTrigger = 1; frames(6); sim::in.a = false; frames(6); sim::in.rightTrigger = 0; frames(8);
    CHECK(!anyOn());
    clickTab(2);  // a tab closes the page
    clickRow(0); CHECK(anyOn()); clickRow(0);

    // The trigger and grip belong to the window while you point at it, and to mods when you don't
    pressMod("Platforms [Grips]");
    objects = live.size();
    clickTab(1);
    CHECK(live.size() <= objects + 1);

    // Grip moves it; it stays where you leave it
    aim(1000, 840);
    frames(3);
    Vec3 was = sim::panel.pose.pos;
    sim::in.rightGrab = true; frames(3);
    CHECK(live.size() <= objects + 1);  // no platform
    sim::right.pos.x += 0.3f; frames(3);
    CHECK(std::fabs((sim::panel.pose.pos - was).x - 0.3f) < 0.01f);
    sim::in.rightGrab = false; frames(3);
    sim::right.pos.x -= 0.3f; frames(3);
    CHECK(std::fabs((sim::panel.pose.pos - was).x - 0.3f) < 0.01f);
    pressMod("Platforms [Grips]");
    // It comes along when you move, and back to you when you leave it behind
    sim::pos = sim::pos + Vec3{0, 0, 2}, sim::head.pos.z += 2, sim::left.pos.z += 2, sim::right.pos.z += 2;
    Vec3 there = sim::panel.pose.pos;
    frames(3);
    CHECK(length(sim::panel.pose.pos - there - Vec3{0, 0, 2}) < 0.01f);
    sim::head.pos.x += 5; frames(3);
    CHECK(length(sim::panel.pose.pos - sim::head.pos) < 1);
    sim::head.pos.x -= 5; frames(3);

    // Search
    int search = static_cast<int>(categories().size()) + 1;
    clickTab(search);
    for (char c : {'H', 'A', 'L', 'O'}) clickKey(c);
    dumpWindow("window-search.mesh");
    sim::heard.clear();
    clickKey(menu::kEnter);
    CHECK(named("Halo").enabled && sim::heard.size() == 1);
    clickRow(0, 166);
    CHECK(!named("Halo").enabled);
    clickKey(menu::kErase); clickKey(menu::kClear); clickKey(menu::kClose);

    // A public lobby locks mods here too, but not settings
    sim::lobby = {true, false, "forest;DEFAULT;Infection;;"};
    frames(3);
    clickTab(1);
    clickRow(0);
    CHECK(!named("Fly [A]").enabled && !anyOn());
    // Tag mods are usable in the same public lobby
    int tagTab = -1;
    for (size_t i = 0; i < categories().size(); i++)
        if (categories()[i].publicTag) tagTab = int(i) + 1;
    CHECK(tagTab > 0);
    clickTab(tagTab);
    clickRow(0);  // Tag Gun [RG + RT]
    CHECK(named("Tag Gun [RG + RT]").enabled && named("Tag Gun [RG + RT]").running);
    clickRow(0);
    CHECK(!named("Tag Gun [RG + RT]").enabled && !named("Tag Gun [RG + RT]").running);
    clickTab(1);
    dumpWindow("window-locked.mesh");
    sim::in.a = true; frames(2); clickRow(3); sim::in.a = false;  // reading is always allowed
    dumpWindow("window-about-locked.mesh");
    click(350, 126);
    // Illegal Mode in the window: first press warns, the Enable anyway row or a second press on the button confirms
    clickTab(1);
    click(880, 53); frames(3);  // Illegal Mode button above Disconnect
    clickRow(0);
    CHECK(!named("Fly [A]").enabled && !anyOn());  // the list behind the warning does nothing
    int enableAnyway = -1;
    for (int y = 300; y < 850 && enableAnyway < 0; y += 20) {
        click(600, static_cast<float>(y));
        clickRow(0);  // Fly only switches once Illegal Mode is on and the warning is gone
        if (named("Fly [A]").enabled) enableAnyway = y;
    }
    CHECK(enableAnyway > 0 && named("Fly [A]").running);
    click(880, 53); frames(3);  // one press turns it off; Fly stays selected but stops
    CHECK(named("Fly [A]").enabled && !named("Fly [A]").running && !anyOn());
    click(880, 53); frames(3);  // warning again
    click(880, 53); frames(3);  // Confirm Illegal in the top bar
    CHECK(named("Fly [A]").running);
    click(880, 53); frames(3);
    CHECK(!named("Fly [A]").running);
    pressMod("Fly [A]");  // off the selection again
    CHECK(!named("Fly [A]").enabled);
    int leaves = sim::leaves;
    click(1080, 53);
    CHECK(sim::leaves == leaves + 1);
    int settings = 0, row = -1;
    for (size_t c = 0; c < categories().size(); c++)
        if (categories()[c].name == "Menu Settings")
            for (size_t m = 0; m < categories()[c].mods.size(); m++)
                if (categories()[c].mods[m].name == "ImGui Menu") settings = static_cast<int>(c) + 1, row = static_cast<int>(m);
    clickTab(settings);
    dumpWindow("window-settings.mesh");
    clickRow(row);
    CHECK(!menuSettings.imgui && !sim::panel.visible && !menuOpen);  // and back to the one in your hand
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    sim::in.y = true; frames(16);
    CHECK(rowText(1) == "Fly" || rowText(1) == categories()[0].name);
    sim::in = {}; frames(3);

    // If the game can't show it, the normal menu is used
    sim::missing = {game::Need::Panel};
    menuSettings.imgui = true;
    sim::in.y = true; frames(16);
    CHECK(rowText(1) == categories()[0].name && !sim::panel.visible);
    sim::in = {}; frames(3);
    sim::missing.clear();
    // Switched on again while the normal menu is searching
    menuSettings.imgui = false; frames(3);
    sim::in.y = true; frames(3); 
    menuSettings.imgui = true; frames(3);
    CHECK(sim::panel.visible);
    sim::in = {}; frames(3);
    // Making it fails
    sim::panel.made = sim::panel.works = false;
    frames(3);
    CHECK(!menuOpen);
    sim::in.y = true; frames(16);
    CHECK(rowText(1) == categories()[0].name);
    sim::in = {}; frames(3);
    menuSettings = {};
    named("ImGui Menu").enabled = false;
    sim::left = leftBefore, sim::right = rightBefore, sim::head = headBefore;
    frames(3);
    clean();
}

static void testLateStart() {
    clean();
    std::remove("late.txt"); std::remove("late.txt.starting");
    loadMods("late.txt");
    pressMod("Rain"); pressMod("Fullbright"); pressMod("Low Detail Models"); pressMod("Speed Boost");
    restart();
    loadMods("late.txt");
    sim::loaded = false;
    sim::lobby = {false, {}, {}};
    int changes = sim::changes;
    frames(20);
    CHECK(!anyOn() && sim::changes == changes);
    sim::loaded = true;
    frames(3);
    CHECK(sim::weather && sim::bright && sim::quality[0] == 0.4f && sim::used[0] > 6.5f);
    clean();
    CHECK(restored());
    loadMods("");
    std::remove("late.txt"); std::remove("late.txt.starting");
}

static void testMissing() {
    sim::missing = {game::Need::Move};
    touch(1);
    touch(0);
    CHECK(!anyOn());
    CHECK(rowText(0).find("not in this version") != std::string::npos);
    touch(menu::kBack);
    sim::missing.clear();
    int leaves = sim::leaves;
    touch(menu::kLeave);
    CHECK(sim::leaves == leaves + 1);
}

static bool hasMod(char const* name) {
    for (auto& c : categories()) for (auto& m : c.mods) if (m.name == name) return true;
    return false;
}

static void testBigUpdate() {
    clean();
    menuSettings = {};
    soundboard::resetForTest();
    sim::lobby = {true, true, "forest;DEFAULT;Infection;;"};
    frames(2);

    // ---- Soundboard: launcher list parsing, PCM decoding, sound picker ----
    auto list = soundboard::parseList("a1\tMy Song\t44100\t1000\r\nbad line\nb2\tSecond\t22050\t500\n");
    CHECK(list.size() == 2 && list[0].id == "a1" && list[0].name == "My Song" && list[0].rate == 44100 && list[1].rate == 22050);
    auto samples = soundboard::decodePcm(std::string("\x00\x00\x00\x40", 4));
    CHECK(samples.size() == 2 && samples[0] == 0.0f && std::fabs(samples[1] - 0.5f) < 1e-4f);
    // The picker is always in the Sound tab. It shows hints until the launcher sends sounds.
    CHECK(hasMod("Soundboard Sound"));
    CHECK(named("Soundboard Sound").options.size() == 2 && named("Soundboard Sound").label() == "Soundboard Sound: No sounds imported");
    Mod const* picker = &named("Soundboard Sound");  // must stay the same Mod when the list changes
    soundboard::setItemsForTest({{ "a1", "Alpha", 44100 }, { "b2", "Beta", 22050 }});
    frames(1);
    CHECK(&named("Soundboard Sound") == picker && picker->options.size() == 2 && picker->label() == "Soundboard Sound: Alpha");
    pressMod("Soundboard Sound");
    CHECK(named("Soundboard Sound").label() == "Soundboard Sound: Beta");
    pressMod("Soundboard Volume");
    pressMod("Play Selected Sound");  // queues a download; no launcher runs in this test
    pressMod("Stop All Sounds");
    // A finished download plays through game::playPcm with its samples, rate and volume.
    int plays = sim::pcmPlays;
    soundboard::injectReadyForTest("a1_44100", {0.25f, -0.5f}, 44100);
    frames(1);
    CHECK(sim::pcmPlays == plays + 1 && sim::pcmKey == "a1_44100" && sim::pcmSamples == 2 && sim::pcmRate == 44100 && std::fabs(sim::pcmVolume - 1.0f) < 1e-4f);
    // Stop All Sounds throws away a sound that finished downloading but was not played yet.
    soundboard::injectReadyForTest("b2_22050", {0.1f}, 22050);
    soundboard::stopAll();
    frames(1);
    CHECK(sim::pcmPlays == plays + 1);
    // A cut list name never ends in the middle of a UTF-8 letter.
    std::string many;
    for (int i = 0; i < 20; i++) many += "\xc3\xa4";  // 40 bytes of a two-byte UTF-8 letter
    auto utf = soundboard::parseList("u1\t" + many + "\t44100\t100\n");
    CHECK(utf.size() == 1 && utf[0].name.size() == 27 && utf[0].name.back() == '.');
    size_t c3 = 0, a4 = 0;
    for (unsigned char ch : utf[0].name) { if (ch == 0xC3) c3++; if (ch == 0xA4) a4++; }
    CHECK(c3 == 13 && a4 == 13);
    soundboard::resetForTest();
    frames(1);
    CHECK(hasMod("Soundboard Sound") && picker->options.size() == 2 && picker->label() == "Soundboard Sound: No sounds imported");

    // ---- Graphics presets and FOV undo themselves, and only one graphics preset is on ----
    pressMod("Potato Graphics");
    CHECK(sim::quality[0] == 0.25f && sim::quality[1] == 3 && sim::quality[2] == 0 && sim::view == 45);
    pressMod("Ultra Graphics");
    CHECK(!named("Potato Graphics").enabled && sim::quality[0] == 2.0f && sim::quality[1] == 0 && sim::quality[2] == 2 && sim::view == 500);
    pressMod("Ultra Graphics");
    CHECK(restored());
    pressMod("Wide FOV");
    frames(1);
    CHECK(sim::fov > 100.0f);
    pressMod("Wide FOV");
    CHECK(sim::fov == 90.0f);

    // ---- Bone ESP draws and cleans up; Spider Swing grabs and releases ----
    frames(2);  // let the enabled list settle after the mods above
    size_t before = live.size();
    pressMod("Bone ESP");
    frames(2);
    CHECK(live.size() > before);
    pressMod("Bone ESP");
    frames(2);
    CHECK(live.size() == before);
    clean();
    sim::right = {{0, 1.5f, 0}, {}};
    size_t swingBefore = live.size();
    pressMod("Spider Swing [RT]");
    sim::in = {};
    sim::in.rightTrigger = 1;
    Vec3 velBefore = sim::vel;
    frames(4);
    CHECK(live.size() > swingBefore);  // the web is drawn
    CHECK(length(sim::vel - velBefore) > 0.5f);  // the grab and the swing push change your speed
    sim::in.rightTrigger = 0;
    frames(2);
    pressMod("Spider Swing [RT]");
    frames(2);
    CHECK(live.size() == swingBefore);

    // ---- Built-in menu sounds play PCM without the launcher ----
    int synthBefore = sim::pcmPlays;
    pressMod("Airhorn");
    CHECK(sim::pcmPlays == synthBefore + 1 && sim::pcmRate == 22050 && sim::pcmSamples > 1000);
    pressMod("Sad Trombone");
    CHECK(sim::pcmPlays == synthBefore + 2 && sim::pcmKey == "builtin_5");

    // ---- Menu Design cycles through all five designs and the menu still opens ----
    clean();
    menuSettings = {};
    CHECK(named("Theme").options.size() == 32);
    for (int i = 0; i < 9; i++) pressMod("Theme");  // one of the new themes (Sunset)
    CHECK(menuSettings.theme == 9);
    for (int i = 0; i < 32; i++) pressMod("Theme");  // all themes, back to Sunset
    CHECK(menuSettings.theme == 9);
    pressMod("Theme");
    CHECK(menuSettings.theme == 10);
    for (int i = 0; i < 5; i++) pressMod("Menu Design");
    CHECK(menuSettings.design == 0);
    pressMod("Menu Design");
    menuSettings.design = 2;
    sim::in.y = true;
    frames(16);
    CHECK(menuOpen && live.size() > 5);
    sim::in = {};
    frames(2);
    clean();
    menuSettings = {};
    soundboard::resetForTest();
    sim::in = {};
    frames(2);
}

int main() {
    testLobby();
    testLayout();
    frames(3);
    testEveryMod();
    testLock();
    testIllegal();
    testPredictions();
    testRate();
    testSaving();
    testSavedThings();
    testPico();
    testSpeed();
    testNewMods();
    testTagGun();
    testMoreTagAndSpeed();
    testInfoEsp();
    testRig();
    testSound();
    testExtras();
    testFifty();
    testHands();
    testNewSettings();
    testPointing();
    testLook();
    testSearch();
    testLanguages();
    testEnabledTab();
    testAbout();
    testMenuSettings();
    testBigUpdate();
    testLateStart();
    testMissing();
    CHECK(sim::clicks > 100);
    touch(1);  // open Fly for the pictures
    touch(0);
    touch(3);
    CHECK(rowText(0) == "Fly [A]");
    for (int i = 0; i < 4; i++) { frames(56); dump(("fade-" + std::to_string(i) + ".tsv").c_str()); }
    dump("menu-mods.tsv");
    touch(0);
    touch(3);
    touch(menu::kBack);
    frames(30);
    dump("menu-main.tsv");
    sim::in = {};
    frames(1);
    CHECK(live.empty());  // closing the menu leaves nothing behind
    testStreamer();
    testWindow();  // last, because it ends with a game that can't show it
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
