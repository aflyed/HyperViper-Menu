// SPDX-License-Identifier: GPL-3.0-or-later
// Everything the mod asks of Unity and Gorilla Tag.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "il2cpp.hpp"
#include "lobby_gate.hpp"
#include "math.hpp"

namespace game {

struct Input {
    bool leftGrab, rightGrab, x, y, a, b;
    float leftTrigger, rightTrigger;
    Vec2 leftStick, rightStick;
    bool rightStickClick;  // R3; if this game build has no field for it, pressing the right stick fully down counts
};

// Finds every class and method up front. False means this game version doesn't match,
// and the mod must not install its hook.
bool init();
MethodInfo const* updateMethod();  // GTPlayer.LateUpdate, called once per frame

// Parts of the game that individual mods rely on. If one is missing in this game version,
// only the mods that need it are unavailable.
enum class Need {
    None, Move, Noclip, Turn, Raycast, Tag, Players, Graphics, Touch, Jump, Slide, Freeze, Arms, Hands, TimeScale, Sky, Weather, Fog,
    Light, View, Lod, Textures, Smoothing, Volume, Physics, Leave, Rig, Sounds, Mic, Panel,
    InfoEsp  // Players + Panel
};
bool has(Need n);

LobbyInfo lobbyInfo();
std::optional<Input> input();
std::optional<Pose> hand(bool left);
std::optional<Pose> head();

// Your own player
Vec3 velocity();
void setVelocity(Vec3 v);
Vec3 position();
void setPosition(Vec3 p);
void turn(float degrees);
bool touching(bool leftHand);
// The game sets some of these again every frame, so they have to be changed just before it moves you.
enum class Tune { MaxJumpSpeed, JumpMultiplier, SlideControl, SlideFactor, IceThreshold };
float tune(Tune t);
void setTune(Tune t, float value);
void slipThisFrame();       // both hands slide on everything until the next frame
void setCollisions(bool on);  // false = you pass through everything
void setFrozen(bool on);
void setArmLength(float multiplier);
// The tracked hand that the game's movement reads. The headset sets it again every frame.
std::optional<Vec3> controller(bool left);
void setController(bool left, Vec3 p);
std::optional<Vec3> raycast(Vec3 from, Vec3 direction, float distance, Vec3* normal = nullptr);
// Tag Gun: finds the other monkey nearest your aim and reports a tag for it.
// reportTag does nothing unless the game says you are tagged (It) and the target is in range.
// As master client (host), the game mode state is changed directly: no It check, 24 m range.
std::optional<Vec3> tagTarget(Vec3 from, Vec3 direction, float maxDistance);
bool tagReady();
float tagRange();  // 6 m normally, 24 m as master client with direct tagging
bool reportTag(Vec3 from, Vec3 direction, float maxDistance);
// What Tag Gun sees along the aim ray, as one line for the headset log (target, nearest rig, wall).
std::string tagAimReport(Vec3 from, Vec3 direction, float maxDistance);
// Tag Blast and Auto Tag: reports a tag for every other monkey within `maxDistance` of `from`.
// Does nothing unless the game says you are tagged (It), or you are master client. Returns how many tags were reported.
int reportTagsNear(Vec3 from, float maxDistance);
// Tag Self: makes you It (or infected) right away. Only the host (master client) can change the
// tag state directly (AddInfectedPlayer / ChangeCurrentIt); the game refuses self tags otherwise.
bool tagSelf();
// Other players and where they play ("Steam" or "Meta"). The platform is read from the NetPlayer
// through whatever platform getter this game build has; if none matches, the label is "?".
struct PlayerLabel { Vec3 at; std::string platform; };
std::vector<PlayerLabel> playerPlatforms();
// Other players with their platform and their frame rate (FPS, -1 if the game does not sync it), for Info ESP.
struct PlayerInfo { Vec3 at; std::string platform; int fps = -1; };
std::vector<PlayerInfo> playerInfos();
// Other players' skeleton points (root, head, hands), for the bone ESP. Uses approximate
// hand positions when this game build has no hand mapping.
struct PlayerBones { Vec3 root, head, left, right; std::string platform; };
std::vector<PlayerBones> playerBones();
// Short technical summary of what the Tag probes found, shown when a piece is missing.
// Starts with host=, mgr= (active game mode is a GorillaTagManager) and it=.
std::string tagDiagnostics();
bool tagHost();  // the local player is master client (host)
void vibrate(bool leftHand, float strength, float seconds);
void leaveLobby();

// How your torso and elbows bend with the game's body tracking, compared to the rest of your monkey
struct Torso {
    // Live: as tracked right now. Held: as below. Straight: as if body tracking was off.
    enum Kind { Live, Held, Straight } kind = Live;
    Quat body;
    Vec3 leftElbow, rightElbow;
};
// Your monkey, as you and others see it. The game sets this from your headset every frame.
// Only the head's turn matters: the game always puts it on top of the body.
struct RigPose {
    Pose body, head, left, right;
    Quat leftTwist, rightTwist;  // how the hands are turned compared to your real ones
    Torso torso = {};
};
std::optional<RigPose> rig();
void setRig(RigPose const& r);
void rigTeleported();  // the next few updates are shown as a jump
Torso torso();         // Held with the current values, or Straight without body tracking
void trackTorso();     // reads body tracking again
void setTorso(Torso const& t);
// Calls the first two around the game's own posing of your monkey, every frame. `bend` runs before the game
// bends its torso and arms, and returns true if it has already read body tracking.
void watchRig(void (*before)(), void (*after)(), bool (*bend)());

// How the world looks and sounds to you
void setTimeScale(float s);
void setTimeOfDay(int index);
void stepTimeOfDay(int change);
void resetTimeOfDay();
void setRain(bool on);
void resetWeather();
void setFog(Color c, float fade, float height, float heightFade);
void resetFog();
void setFullbright(bool on);
float viewDistance();
void setViewDistance(float d);
// Camera field of view in degrees. Returns 0 when this game build has no camera FOV.
float fieldOfView();
void setFieldOfView(float degrees);
enum class Quality { Lod, TextureLimit, AntiAliasing };
float quality(Quality q);
void setQuality(Quality q, float value);
// The headset screen's refresh rate. It ignores rates that aren't in displayRates().
float displayRate();
std::vector<float> displayRates();
void setDisplayRate(float hz);
void setVolume(float v);
void playClick(int sound, float volume);
// Plays your own sound samples (for the soundboard). Only you hear it.
bool playPcm(std::string const& key, std::vector<float> const& samples, int rate, float volume);
void stopPcm();
// One of the game's own sounds, from your hand. Only you hear it.
void playGameSound(int id, bool left, float volume);

// Your microphone. Empty when the game isn't using it.
std::optional<bool> micRecording();
void setMicRecording(bool on);
void restartMic();
void setMicEcho(bool on);  // you hear yourself
struct MicQuality { int rate, bits; };
std::optional<MicQuality> micQuality();
void setMicQuality(MicQuality q);

enum class Shape { Ball = 0, Column = 2, Cube = 3 };  // UnityEngine.PrimitiveType

// A GameObject made by this mod. It exists only on this headset; nothing is networked.
class Object {
public:
    Object() = default;
    static Object shape(Shape s, Vec3 size, Color color, bool solid);
    static Object text(Vec2 size, Color color, bool topLeft = false);

    bool alive() const;
    void destroy();
    void setPose(Pose p);
    void setSize(Vec3 size);
    void setColor(Color c);
    void setVisible(bool on);
    void setText(std::string const& s);
    void addPhysics(Vec3 velocity);

private:
    il2cpp::Ref object_, transform_, material_, label_;
};

// A flat window as triangles. All four lists are sized to be handed to Unity as they are.
struct PanelMesh {
    std::vector<Vec3> at;
    std::vector<Vec2> uv;
    std::vector<Color> color;
    std::vector<int> triangles;
};
// What the ImGui Menu is drawn on.
class Panel {
public:
    // `pixels` is width*height*4 bytes. False if this version of the game can't show it.
    // With `overWalls`, the triangles ignore depth and draw over walls and players.
    bool create(unsigned char const* pixels, int width, int height, bool overWalls = false);
    bool alive() const;
    void setMesh(PanelMesh const& mesh);
    void setPose(Pose p, float scale);
    void setVisible(bool on);

private:
    il2cpp::Ref object_, transform_, mesh_, at_, uv_, color_, triangles_;
};

}  // namespace game
