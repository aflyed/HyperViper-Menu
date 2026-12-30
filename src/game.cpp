// SPDX-License-Identifier: GPL-3.0-or-later
#include "game.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "log.hpp"
#include "sounds.hpp"

using il2cpp::invoke;

namespace game {
namespace {

constexpr auto kCore = "UnityEngine.CoreModule";
constexpr auto kGame = "Assembly-CSharp";
constexpr int kAlignCenter = 514, kAlignTopLeft = 257;  // TextAlignmentOptions

using M = MethodInfo const*;
using F = FieldInfo*;
using C = Il2CppClass*;

// Required: the mod won't start without these.
M goCreatePrimitive, goGetTransform, goGetComponent, goSetLayer, objDestroy, trGetPos, trGetRot,
    trSetPos, trSetRot, trSetScale, rendererGetMaterial, materialSetColor, netInRoom, netIsPrivate,
    netGameMode, playerUpdate, componentGetTransform;
F cachedPtr, netInstance, taggerInstance, leftHandField, rightHandField, pollerInstance, leftGrabField,
    rightGrabField, xField, yField, aField, bField, headField;
C goClass, rendererClass, colliderClass, coreObjectClass;
M findObjectsOfType, findObjectsByType;  // fallback player-rig finder when VRRigCache changes

// Optional: only the mods that use them are lost.
M shaderFind, materialSetShader, goCtor, goAddComponent, goSetActive, layerFromName, dontDestroy;
M tmpSetText, tmpSetAlignment, tmpSetColor, tmpSetAutoSize, tmpSetMinSize, tmpSetFontSize, rectSetSize;
M playerInstance, playerController, playerTeleport, playerBody, bodyGetVel, bodySetVel, playerTurn, playerTouching, playerScale,
    physicsRaycast, tagVibrate, netLeave, timeSetScale, skySet, skyStep, skyClear, skyWeather,
    skyClearWeather, fogActive, fogDefaults, fogSet, fogCopy, lightSet, cameraMain, cameraGetFar,
    cameraSetFar, cameraGetFov, cameraSetFov, listenerVolume, rateGet, rateSet, rateList, clipCreate, clipSetData, sourcePlay, sourceStop;
std::array<M, 3> qualityGet, qualitySet;
std::array<F, 5> tuneField;
M playerSlip, bodySetCollisions;
F realTimeField, frozenField, layersField, leftTriggerField, rightTriggerField, leftStickField, rightStickField,
    rightStickClickField, skyInstance, lightInstance, lightField;
M rigPost;
F localRig, rigTeleportField, mapTarget, mapTwist;
std::array<F, 3> rigParts;  // head, left, right
C rigClass, rigCacheClass;
M rigCacheGet, rigCacheAll, netGetLocalPlayer, localRigGet, netActorGetter, netIsLocalGetter, netInRoomGetter;
// Tag API: the real GorillaGameModes.GameMode static methods, verified by signature before use.
F rigCacheInstanceField, offlineRigField;
std::vector<F> rigCreatorFields, rigListFields;
std::vector<M> rigListMethods, rigCreatorGetters;
M tagReportMethod = nullptr, tagLocalTaggedMethod = nullptr;
C netPlayerClass = nullptr;
// Master-client direct tagging (GorillaTagManager), checked by signature before use.
C tagManagerClass = nullptr;
M netMasterGetter = nullptr, netPlayerMasterGetter = nullptr, activeGameModeGet = nullptr;
F activeGameModeField = nullptr, tagIsCurrentlyTagField = nullptr, tagCurrentItField = nullptr, tagInfectedField = nullptr;
M tagAddInfected = nullptr, tagChangeIt = nullptr;
bool tagDirectReady();
bool tagProbed = false;
std::string tagStatus = "not probed";
void probeTagApi();
M handSound, netRecorder, micGetOn, micSetOn, micRestart, micSetEcho, micGetRate, micSetRate, micGetBits, micSetBits;
M bendUpdate, bendTrack, trSetLocalRot;
F bendPlayer, bendCan, bendUsing, bendBody, bendLeft, bendRight, bendShoulders;
enum { kNotYet, kHooked, kFailed } rigHook = kNotYet;
C tmpClass, rigidbodyClass, audioSourceClass;
// For the ImGui Menu
M materialCtor, materialTexture, materialQueue, materialSetInt, rendererSetMaterial, rendererOrder, colorSpace;
M meshCtor, meshAt, meshUv, meshColor, meshColor32, meshTriangles, meshSetTriangles, meshDynamic, meshRecalcBounds, filterMesh;
M textureCtor, texturePixels, texturePixelsLevel, textureColors, textureRaw, textureApply, textureApply2;
C materialClass, meshRendererClass, filterClass, meshClass, textureClass, vec3Class, vec2Class, colorClass, color32Class, intClass, byteClass;
bool panelReady = false;

// Unity objects can be destroyed while their C# half still exists.
bool isAlive(Il2CppObject* o) {
    if (!o) return false;
    void* native = nullptr;
    il2cpp::readField(o, cachedPtr, &native);
    return native != nullptr;
}

// Value types are passed by address, and objects directly.
template <class T>
void* arg(T& v) { return &v; }
inline void* arg(Il2CppObject*& v) { return v; }

template <class... T>
Il2CppObject* call(M m, Il2CppObject* self, T... values) {
    void* args[sizeof...(T) + 1]{arg(values)...};
    return m ? invoke(m, self, args).value : nullptr;
}
template <class R, class... T>
std::optional<R> get(M m, Il2CppObject* self, T... values) {
    auto* boxed = call(m, self, values...);
    if (!boxed) return std::nullopt;
    return *static_cast<R*>(il2cpp::unboxRaw(boxed));
}
template <class T>
T field(Il2CppObject* o, F f, T fallback = {}) {
    if (o && f) il2cpp::readField(o, f, &fallback);
    return fallback;
}

Il2CppObject* singleton(F f) {
    auto* o = il2cpp::readStaticObject(f);
    return isAlive(o) ? o : nullptr;
}
Il2CppObject* player() {
    auto* p = call(playerInstance, nullptr);
    return isAlive(p) ? p : nullptr;
}
Il2CppObject* body() {
    auto* p = player();
    auto* b = p ? call(playerBody, p) : nullptr;
    return isAlive(b) ? b : nullptr;
}
Il2CppObject* camera() {
    auto* c = call(cameraMain, nullptr);
    return isAlive(c) ? c : nullptr;
}

std::optional<Pose> poseOf(Il2CppObject* transform) {
    if (!isAlive(transform)) return std::nullopt;
    auto pos = get<Vec3>(trGetPos, transform);
    auto rot = get<Quat>(trGetRot, transform);
    if (!pos || !rot) return std::nullopt;
    return Pose{*pos, *rot};
}

void destroyObject(Il2CppObject* o) {
    if (isAlive(o)) call(objDestroy, nullptr, o);
}

int platformLayer() {
    // The layer the PC menu uses. The player collides with it.
    int layer = get<int>(layerFromName, nullptr, il2cpp::newString("BuilderProp")).value_or(0);
    return layer < 0 ? 0 : layer;
}

Il2CppObject* findShader(std::initializer_list<char const*> names) {
    for (auto* n : names)
        if (auto* s = call(shaderFind, nullptr, il2cpp::newString(n)); isAlive(s)) return s;
    return nullptr;
}
template <class T>
void fill(Il2CppObject* array, std::vector<T> const& from) { std::memcpy(il2cpp::arrayData(array), from.data(), from.size() * sizeof(T)); }

// Everything the ImGui Menu is drawn with. Without it, only that setting is lost.
bool findPanel() {
    using il2cpp::findClass, il2cpp::findMethod;
    constexpr auto INT = "System.Int32", BOOL = "System.Boolean", STR = "System.String";
    bool ok = shaderFind && goCtor && goAddComponent && goSetActive && dontDestroy;
    auto need = [&ok](auto& slot, auto* found) { slot = found; ok = ok && found; };
    auto unity = [](char const* name) { return findClass(kCore, "UnityEngine", name); };
    need(meshRendererClass, unity("MeshRenderer"));
    need(filterClass, unity("MeshFilter"));
    need(meshClass, unity("Mesh"));
    need(textureClass, unity("Texture2D"));
    need(materialClass, unity("Material"));
    need(vec3Class, unity("Vector3"));
    need(vec2Class, unity("Vector2"));
    need(colorClass, unity("Color"));
    need(color32Class, unity("Color32"));
    need(intClass, findClass("mscorlib", "System", "Int32"));
    byteClass = findClass("mscorlib", "System", "Byte");
    need(materialCtor, findMethod(materialClass, ".ctor", {"UnityEngine.Shader"}));
    need(materialTexture, findMethod(materialClass, "set_mainTexture", {"UnityEngine.Texture"}));
    materialQueue = findMethod(materialClass, "set_renderQueue", {INT});
    materialSetInt = findMethod(materialClass, "SetInt", {STR, INT});
    meshRecalcBounds = findMethod(meshClass, "RecalculateBounds");
    rendererSetMaterial = findMethod(rendererClass, "set_sharedMaterial", {"UnityEngine.Material"});
    if (!rendererSetMaterial) need(rendererSetMaterial, findMethod(rendererClass, "set_material", {"UnityEngine.Material"}));
    rendererOrder = findMethod(rendererClass, "set_sortingOrder", {INT});
    need(meshCtor, findMethod(meshClass, ".ctor"));
    need(meshAt, findMethod(meshClass, "set_vertices", {"UnityEngine.Vector3[]"}));
    need(meshUv, findMethod(meshClass, "set_uv", {"UnityEngine.Vector2[]"}));
    meshColor = findMethod(meshClass, "set_colors", {"UnityEngine.Color[]"});
    meshColor32 = findMethod(meshClass, "set_colors32", {"UnityEngine.Color32[]"});
    meshTriangles = findMethod(meshClass, "set_triangles", {"System.Int32[]"});
    if (!meshTriangles) meshSetTriangles = findMethod(meshClass, "SetTriangles", {"System.Int32[]", INT});
    ok = ok && (meshColor || meshColor32) && (meshTriangles || meshSetTriangles);
    meshDynamic = findMethod(meshClass, "MarkDynamic");
    need(filterMesh, findMethod(filterClass, "set_sharedMesh", {"UnityEngine.Mesh"}));

    need(textureCtor, findMethod(textureClass, ".ctor", {INT, INT, "UnityEngine.TextureFormat", BOOL}));
    texturePixels = findMethod(textureClass, "SetPixels32", {"UnityEngine.Color32[]"});
    if (!texturePixels) texturePixelsLevel = findMethod(textureClass, "SetPixels32", {"UnityEngine.Color32[]", INT});
    if (!texturePixels && !texturePixelsLevel) textureRaw = byteClass ? findMethod(textureClass, "LoadRawTextureData", {"System.Byte[]"}) : nullptr;
    if (!texturePixels && !texturePixelsLevel && !textureRaw) textureColors = findMethod(textureClass, "SetPixels", {"UnityEngine.Color[]"});
    ok = ok && (texturePixels || texturePixelsLevel || textureRaw || textureColors);
    textureApply = findMethod(textureClass, "Apply");
    if (!textureApply) need(textureApply2, findMethod(textureClass, "Apply", {BOOL, BOOL}));
    colorSpace = findMethod(findClass(kCore, "UnityEngine", "QualitySettings"), "get_activeColorSpace");
    return ok;
}

}  // namespace

bool init() {
    using il2cpp::findClass, il2cpp::findField, il2cpp::findMethod;
    constexpr auto V3 = "UnityEngine.Vector3", Q = "UnityEngine.Quaternion", COL = "UnityEngine.Color",
                   OBJ = "UnityEngine.Object", STR = "System.String", TYPE = "System.Type",
                   INT = "System.Int32", FLT = "System.Single", BOOL = "System.Boolean";

    goClass = findClass(kCore, "UnityEngine", "GameObject");
    auto* object = coreObjectClass = findClass(kCore, "UnityEngine", "Object");
    auto* component = findClass(kCore, "UnityEngine", "Component");
    auto* transform = findClass(kCore, "UnityEngine", "Transform");
    auto* rect = findClass(kCore, "UnityEngine", "RectTransform");
    auto* material = findClass(kCore, "UnityEngine", "Material");
    auto* shader = findClass(kCore, "UnityEngine", "Shader");
    auto* layerMask = findClass(kCore, "UnityEngine", "LayerMask");
    auto* cam = findClass(kCore, "UnityEngine", "Camera");
    auto* time = findClass(kCore, "UnityEngine", "Time");
    auto* quality = findClass(kCore, "UnityEngine", "QualitySettings");
    auto* physics = findClass("UnityEngine.PhysicsModule", "UnityEngine", "Physics");
    auto* clip = findClass("UnityEngine.AudioModule", "UnityEngine", "AudioClip");
    auto* listener = findClass("UnityEngine.AudioModule", "UnityEngine", "AudioListener");
    audioSourceClass = findClass("UnityEngine.AudioModule", "UnityEngine", "AudioSource");
    rigidbodyClass = findClass("UnityEngine.PhysicsModule", "UnityEngine", "Rigidbody");
    rendererClass = findClass(kCore, "UnityEngine", "Renderer");
    colliderClass = findClass("UnityEngine.PhysicsModule", "UnityEngine", "Collider");
    tmpClass = findClass("Unity.TextMeshPro", "TMPro", "TextMeshPro");
    auto* net = findClass(kGame, "", "NetworkSystem");
    auto* tagger = findClass(kGame, "", "GorillaTagger");
    auto* poller = findClass(kGame, "", "ControllerInputPoller");
    auto* playerClass = findClass(kGame, "GorillaLocomotion", "GTPlayer");
    auto* sky = findClass(kGame, "", "BetterDayNightManager");
    auto* light = findClass(kGame, "", "GameLightingManager");
    auto* fog = findClass(kGame, "GorillaTag.Rendering", "ZoneShaderSettings");

    bool ok = rendererClass && colliderClass;
    auto need = [&ok](auto& slot, auto* found) { slot = found; ok = ok && found; };

    need(goCreatePrimitive, findMethod(goClass, "CreatePrimitive", {"UnityEngine.PrimitiveType"}));
    need(goGetTransform, findMethod(goClass, "get_transform"));
    need(goGetComponent, findMethod(goClass, "GetComponent", {TYPE}));
    need(goSetLayer, findMethod(goClass, "set_layer", {INT}));
    need(objDestroy, findMethod(object, "Destroy", {OBJ}));
    need(componentGetTransform, findMethod(component, "get_transform"));
    need(trGetPos, findMethod(transform, "get_position"));
    need(trGetRot, findMethod(transform, "get_rotation"));
    need(trSetPos, findMethod(transform, "set_position", {V3}));
    need(trSetRot, findMethod(transform, "set_rotation", {Q}));
    need(trSetScale, findMethod(transform, "set_localScale", {V3}));
    need(rendererGetMaterial, findMethod(rendererClass, "get_material"));
    need(materialSetColor, findMethod(material, "set_color", {COL}));
    need(cachedPtr, findField(object, "m_CachedPtr"));

    need(netInstance, findField(net, "Instance"));
    need(netInRoom, findMethod(net, "get_InRoom"));
    need(netIsPrivate, findMethod(net, "get_SessionIsPrivate"));
    need(netGameMode, findMethod(net, "get_GameModeString"));
    need(taggerInstance, findField(tagger, "_instance"));
    need(leftHandField, findField(tagger, "leftHandTransform"));
    need(rightHandField, findField(tagger, "rightHandTransform"));
    need(headField, findField(tagger, "headCollider"));
    need(pollerInstance, findField(poller, "instance"));
    need(leftGrabField, findField(poller, "leftGrab"));
    need(rightGrabField, findField(poller, "rightGrab"));
    need(xField, findField(poller, "leftControllerPrimaryButton"));
    need(yField, findField(poller, "leftControllerSecondaryButton"));
    need(aField, findField(poller, "rightControllerPrimaryButton"));
    need(bField, findField(poller, "rightControllerSecondaryButton"));
    need(playerUpdate, findMethod(playerClass, "LateUpdate"));

    leftTriggerField = findField(poller, "leftControllerIndexFloat");
    rightTriggerField = findField(poller, "rightControllerIndexFloat");
    leftStickField = findField(poller, "leftControllerPrimary2DAxis");
    rightStickField = findField(poller, "rightControllerPrimary2DAxis");
    // Optional: older or newer builds may not have the stick click field; input() then falls back to pushing the stick down.
    rightStickClickField = findField(poller, "rightControllerPrimary2DAxisClick");

    shaderFind = findMethod(shader, "Find", {STR});
    materialSetShader = findMethod(material, "set_shader", {"UnityEngine.Shader"});
    goCtor = findMethod(goClass, ".ctor");
    goAddComponent = findMethod(goClass, "AddComponent", {TYPE});
    goSetActive = findMethod(goClass, "SetActive", {BOOL});
    dontDestroy = findMethod(object, "DontDestroyOnLoad", {OBJ});
    layerFromName = findMethod(layerMask, "NameToLayer", {STR});

    tmpSetText = findMethod(tmpClass, "set_text", {STR});
    tmpSetAlignment = findMethod(tmpClass, "set_alignment", {"TMPro.TextAlignmentOptions"});
    tmpSetColor = findMethod(tmpClass, "set_color", {COL});
    tmpSetAutoSize = findMethod(tmpClass, "set_enableAutoSizing", {BOOL});
    tmpSetMinSize = findMethod(tmpClass, "set_fontSizeMin", {FLT});
    tmpSetFontSize = findMethod(tmpClass, "set_fontSize", {FLT});
    rectSetSize = findMethod(rect, "set_sizeDelta", {"UnityEngine.Vector2"});

    playerInstance = findMethod(playerClass, "get_Instance");
    playerTeleport = findMethod(playerClass, "TeleportTo", {V3, Q, BOOL, BOOL});
    playerBody = findMethod(playerClass, "get_playerRigidBody");
    playerTurn = findMethod(playerClass, "Turn", {FLT});
    playerTouching = findMethod(playerClass, "IsHandTouching", {BOOL});
    playerController = findMethod(playerClass, "GetControllerTransform", {BOOL});
    playerScale = findMethod(playerClass, "get_NativeScale");
    tuneField = {findField(playerClass, "maxJumpSpeed"), findField(playerClass, "_jumpMultiplier"),
                 findField(playerClass, "slideControl"), findField(playerClass, "defaultSlideFactor"),
                 findField(playerClass, "iceThreshold")};
    playerSlip = findMethod(playerClass, "SetMaximumSlipThisFrame");
    realTimeField = findField(playerClass, "debugMovement");
    bodySetCollisions = findMethod(rigidbodyClass, "set_detectCollisions", {BOOL});
    frozenField = findField(playerClass, "disableMovement");
    layersField = findField(playerClass, "locomotionEnabledLayers");
    bodyGetVel = findMethod(rigidbodyClass, "get_linearVelocity");
    bodySetVel = findMethod(rigidbodyClass, "set_linearVelocity", {V3});
    physicsRaycast = findMethod(physics, "Raycast", {V3, V3, "UnityEngine.RaycastHit&", FLT, INT});
    tagVibrate = findMethod(tagger, "StartVibration", {BOOL, FLT, FLT});
    netLeave = findMethod(net, "ReturnToSinglePlayer");

    rigClass = findClass(kGame, "", "VRRig");
    // VRRigCache, game mode classes and their methods are found (with fallback names) by probeTagApi().
    netGetLocalPlayer = il2cpp::findMethodQuiet(net, "get_LocalPlayer");
    auto* map = findClass(kGame, "", "VRMap");
    rigPost = findMethod(rigClass, "PostTick");
    localRig = findField(rigClass, "gLocalRig");
    rigTeleportField = findField(rigClass, "justTeleportedSendsRemaining");
    handSound = findMethod(rigClass, "PlayHandTapLocal", {INT, BOOL, FLT});
    auto* mic = findClass("PhotonVoice", "Photon.Voice.Unity", "Recorder");
    netRecorder = findMethod(net, "get_LocalRecorder");
    micGetOn = findMethod(mic, "get_IsRecording");
    micSetOn = findMethod(mic, "set_IsRecording", {BOOL});
    micRestart = findMethod(mic, "RestartRecording", {BOOL});
    micSetEcho = findMethod(mic, "set_DebugEchoMode", {BOOL});
    micGetRate = findMethod(mic, "get_SamplingRate");
    micSetRate = findMethod(mic, "set_SamplingRate", {"POpusCodec.Enums.SamplingRate"});
    micGetBits = findMethod(mic, "get_Bitrate");
    micSetBits = findMethod(mic, "set_Bitrate", {INT});
    rigParts = {findField(rigClass, "head"), findField(rigClass, "leftHand"), findField(rigClass, "rightHand")};
    mapTarget = findField(map, "rigTarget");
    mapTwist = findField(map, "trackingRotationOffset");
    // Newer Unity versions renamed FindObjectsOfType; both are optional fallbacks for the rig list.
    for (auto* m : il2cpp::findMethodsQuiet(object, "FindObjectsOfType")) {
        bool known = false;
        auto p = il2cpp::paramTypes(m);
        if (p.size() == 1 && p[0] == TYPE && il2cpp::methodIsStatic(m, &known) && known) { findObjectsOfType = m; break; }
    }
    for (auto* m : il2cpp::findMethodsQuiet(object, "FindObjectsByType")) {
        bool known = false;
        auto p = il2cpp::paramTypes(m);
        if (p.size() == 2 && p[0] == TYPE && il2cpp::methodIsStatic(m, &known) && known) { findObjectsByType = m; break; }
    }
    probeTagApi();  // fills in alternatives for game builds where the names above are missing or changed
    auto* bender = findClass(kGame, "", "GorillaIK");
    auto* benders = findClass(kGame, "", "GorillaIKMgr");
    bendUpdate = findMethod(benders, "LateUpdate");
    bendPlayer = findField(benders, "playerIK");
    bendTrack = findMethod(bender, "SkeletonUpdate");
    bendCan = findField(bender, "canUseUpdatedIK");
    bendUsing = findField(bender, "usingUpdatedIK");
    bendBody = findField(bender, "targetBodyRot");
    bendLeft = findField(bender, "leftElbowDirection");
    bendRight = findField(bender, "rightElbowDirection");
    bendShoulders = findField(bender, "projectedBodyRotation");
    trSetLocalRot = findMethod(transform, "set_localRotation", {Q});

    timeSetScale = findMethod(time, "set_timeScale", {FLT});
    skyInstance = findField(sky, "instance");
    skySet = findMethod(sky, "SetTimeOfDay", {INT, BOOL});
    skyStep = findMethod(sky, "IncrementTimeOfDay", {INT});
    skyClear = findMethod(sky, "ClearTimeOfDay", {BOOL});
    skyWeather = findMethod(sky, "SetFixedWeather", {"BetterDayNightManager.WeatherType", BOOL});
    skyClearWeather = findMethod(sky, "ClearFixedWeather", {BOOL});
    fogActive = findMethod(fog, "get_activeInstance");
    fogDefaults = findMethod(fog, "get_defaultsInstance");
    fogSet = findMethod(fog, "SetGroundFogValue", {COL, FLT, FLT, FLT});
    fogCopy = findMethod(fog, "CopySettings", {"GorillaTag.Rendering.ZoneShaderSettings", BOOL});
    lightInstance = findField(light, "instance");
    lightField = findField(light, "customVertexLightingEnabled");
    lightSet = findMethod(light, "SetCustomDynamicLightingEnabled", {BOOL});
    cameraMain = findMethod(cam, "get_main");
    cameraGetFar = findMethod(cam, "get_farClipPlane");
    cameraSetFar = findMethod(cam, "set_farClipPlane", {FLT});
    cameraGetFov = findMethod(cam, "get_fieldOfView");
    cameraSetFov = findMethod(cam, "set_fieldOfView", {FLT});
    qualityGet = {findMethod(quality, "get_lodBias"), findMethod(quality, "get_globalTextureMipmapLimit"),
                  findMethod(quality, "get_antiAliasing")};
    qualitySet = {findMethod(quality, "set_lodBias", {FLT}),
                  findMethod(quality, "set_globalTextureMipmapLimit", {INT}),
                  findMethod(quality, "set_antiAliasing", {INT})};
    auto* ovr = findClass("Oculus.VR", "", "OVRPlugin");
    rateGet = findMethod(ovr, "get_systemDisplayFrequency");
    rateSet = findMethod(ovr, "set_systemDisplayFrequency", {FLT});
    rateList = findMethod(ovr, "get_systemDisplayFrequenciesAvailable");
    listenerVolume = findMethod(listener, "set_volume", {FLT});
    clipCreate = findMethod(clip, "Create", {STR, INT, INT, INT, BOOL});
    clipSetData = findMethod(clip, "SetData", {"System.Single[]", INT});
    sourcePlay = findMethod(audioSourceClass, "PlayOneShot", {"UnityEngine.AudioClip", FLT});
    sourceStop = il2cpp::findMethodQuiet(audioSourceClass, "Stop");
    panelReady = findPanel();
    if (!panelReady) LOGI("the ImGui Menu isn't available in this version of the game");
    return ok;
}

MethodInfo const* updateMethod() { return playerUpdate; }

bool has(Need n) {
    auto quality = [](Quality q) { auto i = static_cast<size_t>(q); return qualityGet[i] && qualitySet[i]; };
    switch (n) {
        case Need::None: return true;
        case Need::Move: return playerInstance && playerBody && bodyGetVel && bodySetVel;
        case Need::Noclip: return has(Need::Move) && bodySetCollisions && layersField;
        case Need::Turn: return playerInstance && playerTurn;
        case Need::Raycast: return has(Need::Move) && physicsRaycast && layersField;
        case Need::Tag: return has(Need::Players) && (tagReportMethod || tagDirectReady());
        case Need::Players: {
            bool finder = (findObjectsOfType || findObjectsByType) && rigClass;
            bool cache = rigCacheClass && (rigCacheGet || rigCacheInstanceField) && (!rigListMethods.empty() || !rigListFields.empty());
            return tagProbed && rigClass && netPlayerClass && (finder || cache) && !(rigCreatorGetters.empty() && rigCreatorFields.empty());
        }
        case Need::Graphics: return quality(Quality::Lod) && quality(Quality::TextureLimit) && quality(Quality::AntiAliasing) &&
                                     cameraMain && cameraGetFar && cameraSetFar;
        case Need::Touch: return has(Need::Move) && playerTouching;
        case Need::Jump: return playerInstance && tuneField[0] && tuneField[1];
        case Need::Slide: return playerInstance && tuneField[2] && tuneField[3] && tuneField[4] && playerSlip;
        case Need::Freeze: return playerInstance && frozenField;
        case Need::Arms: return playerInstance;
        case Need::Hands: return playerInstance && playerController;
        case Need::TimeScale: return timeSetScale;
        case Need::Sky: return skyInstance && skySet && skyStep && skyClear;
        case Need::Weather: return skyInstance && skyWeather && skyClearWeather;
        case Need::Fog: return fogActive && fogSet && fogDefaults && fogCopy;
        case Need::Light: return lightInstance && lightField && lightSet;
        case Need::View: return cameraMain && cameraGetFar && cameraSetFar;
        case Need::Lod: return quality(Quality::Lod);
        case Need::Textures: return quality(Quality::TextureLimit);
        case Need::Smoothing: return quality(Quality::AntiAliasing);
        case Need::Volume: return listenerVolume;
        case Need::Physics: return goAddComponent && rigidbodyClass && bodySetVel;
        case Need::Leave: return netLeave;
        case Need::Sounds: return localRig && handSound;
        case Need::Panel: return panelReady;
        case Need::InfoEsp: return has(Need::Players) && has(Need::Panel);
        case Need::Mic: return netRecorder && micGetOn && micSetOn && micRestart && micSetEcho && micGetRate && micSetRate && micGetBits && micSetBits;
        case Need::Rig: return rigHook != kFailed && rigPost && localRig && rigParts[0] && rigParts[1] && rigParts[2] && mapTarget && mapTwist;
    }
    return false;
}

LobbyInfo lobbyInfo() {
    LobbyInfo info;
    auto* net = singleton(netInstance);
    if (!net) return info;
    info.inRoom = il2cpp::unbox<bool>(invoke(netInRoom, net, nullptr, true));
    if (!info.inRoom.value_or(false)) return info;
    info.isPrivate = il2cpp::unbox<bool>(invoke(netIsPrivate, net, nullptr, true));
    auto mode = invoke(netGameMode, net, nullptr, true);
    if (mode.ok && mode.value) info.gameMode = il2cpp::toString(mode.value);
    return info;
}

void leaveLobby() {
    if (auto* net = singleton(netInstance)) invoke(netLeave, net, nullptr, true);
}

std::optional<Input> input() {
    auto* p = singleton(pollerInstance);
    if (!p) return std::nullopt;
    Vec2 right = field<Vec2>(p, rightStickField);
    bool click = rightStickClickField ? field<bool>(p, rightStickClickField) : right.y < -0.85f;
    return Input{field<bool>(p, leftGrabField), field<bool>(p, rightGrabField),
                 field<bool>(p, xField), field<bool>(p, yField),
                 field<bool>(p, aField), field<bool>(p, bField),
                 field<float>(p, leftTriggerField), field<float>(p, rightTriggerField),
                 field<Vec2>(p, leftStickField), right, click};
}

std::optional<Pose> hand(bool left) {
    return poseOf(field<Il2CppObject*>(singleton(taggerInstance), left ? leftHandField : rightHandField));
}

std::optional<Pose> head() {
    auto* collider = field<Il2CppObject*>(singleton(taggerInstance), headField);
    return isAlive(collider) ? poseOf(call(componentGetTransform, collider)) : std::nullopt;
}

Vec3 velocity() {
    auto* b = body();
    return b ? get<Vec3>(bodyGetVel, b).value_or(Vec3{}) : Vec3{};
}
void setVelocity(Vec3 v) {
    if (auto* b = body()) call(bodySetVel, b, v);
}
Vec3 position() {
    auto* p = player();
    auto pose = p ? poseOf(call(componentGetTransform, p)) : std::nullopt;
    return pose ? pose->pos : Vec3{};
}
void setPosition(Vec3 v) {
    auto* p = player();
    if (!p) return;
    auto* transform = call(componentGetTransform, p);
    auto now = poseOf(transform);
    // The game's own teleport also resets where it thinks the hands were. Without that, a long
    // jump would drag them through every wall on the way.
    if (now && playerTeleport && length(v - now->pos) > 2) call(playerTeleport, p, v, now->rot, false, false);
    else call(trSetPos, transform, v);
}
void turn(float degrees) {
    if (auto* p = player()) call(playerTurn, p, degrees);
}
bool touching(bool leftHand) {
    auto* p = player();
    return p && get<bool>(playerTouching, p, leftHand).value_or(false);
}
float tune(Tune t) { return field<float>(player(), tuneField[static_cast<size_t>(t)]); }
void setTune(Tune t, float value) {
    if (auto* p = player()) il2cpp::writeField(p, tuneField[static_cast<size_t>(t)], &value);
}
void slipThisFrame() {
    if (auto* p = player()) call(playerSlip, p);
}
void setCollisions(bool on) {
    // Two halves: the body is moved by Unity's physics, and the hands and head by the game's own checks
    static bool changed = false;
    static int layers = 0;
    auto* p = player();
    auto* b = body();
    if (!p || !b || on != changed) return;
    changed = !on;
    if (!on) layers = field<int>(p, layersField);
    int use = on ? layers : 0;
    il2cpp::writeField(p, layersField, &use);
    call(bodySetCollisions, b, on);
}
void setFrozen(bool on) {
    if (auto* p = player()) il2cpp::writeField(p, frozenField, &on);
}
void setArmLength(float multiplier) {
    auto* p = player();
    if (!p) return;
    float s = get<float>(playerScale, p).value_or(1) * multiplier;
    call(trSetScale, call(componentGetTransform, p), Vec3{s, s, s});
}

std::optional<Vec3> controller(bool left) {
    auto* p = player();
    auto pose = p ? poseOf(call(playerController, p, left)) : std::nullopt;
    return pose ? std::optional(pose->pos) : std::nullopt;
}
void setController(bool left, Vec3 v) {
    auto* p = player();
    auto* transform = p ? call(playerController, p, left) : nullptr;
    if (isAlive(transform)) call(trSetPos, transform, v);
}

std::optional<Vec3> raycast(Vec3 from, Vec3 direction, float distance, Vec3* normal) {
    int layers = field<int>(player(), layersField, -1);
    if (layers == 0) return std::nullopt;  // Noclip is on
    alignas(8) float hit[64]{};  // RaycastHit is smaller than this and starts with the point, then the normal
    void* args[]{&from, &direction, hit, &distance, &layers};
    if (!il2cpp::unbox<bool>(invoke(physicsRaycast, nullptr, args)).value_or(false)) return std::nullopt;
    if (normal) *normal = {hit[3], hit[4], hit[5]};
    return Vec3{hit[0], hit[1], hit[2]};
}

namespace {
// ---- Tag API: verified GameMode methods and rig lookup ----
bool netPlayerType(std::string const& type) {
    // Exactly NetPlayer or a class derived from it. Arrays, lists and other types with "NetPlayer"
    // in the name are rejected: passing one where the game expects a NetPlayer could crash it.
    if (type.find('[') != std::string::npos || type.find("List") != std::string::npos) return false;
    return type == "NetPlayer" || (type.size() > 9 && type.compare(type.size() - 9, 9, ".NetPlayer") == 0) ||
           (type.size() > 10 && type.compare(type.size() - 10, 10, "+NetPlayer") == 0);
}

void probeTagApi() {
    if (tagProbed) return;
    tagProbed = true;
    using il2cpp::findClassQuiet;
    if (!rigClass) rigClass = findClassQuiet(kGame, "GorillaTag", "VRRig");
    if (!rigClass) rigClass = findClassQuiet(kGame, "GorillaTag.Cosmetics", "VRRig");
    if (!rigCacheClass) rigCacheClass = findClassQuiet(kGame, "GorillaTag", "VRRigCache");
    if (!rigCacheClass) rigCacheClass = findClassQuiet(kGame, "GorillaTag.Networking", "VRRigCache");
    if (!rigCacheClass) rigCacheClass = findClassQuiet(kGame, "", "RigCache");

    // The game moves classes between namespaces and renames them. Walk every loaded
    // Assembly-CSharp class once and find the rig, rig cache, game mode classes and tag methods by shape.
    auto lower = [](std::string s) {
        for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    auto contains = [](std::string const& s, char const* p) { return s.find(p) != std::string::npos; };
    auto classes = il2cpp::classesInImage(kGame);
    if (classes.empty()) LOGI("tag api: class list export missing, using fixed names only");
    for (auto* c : classes) {
        std::string n = il2cpp::className(c);
        if (!rigClass && n == "VRRig") rigClass = c;
        if (!rigCacheClass && (n == "VRRigCache" || n == "RigCache" || n == "PlayerRigCache")) rigCacheClass = c;
    }
    if (!rigCacheClass)
        for (auto* c : classes)
            if (contains(il2cpp::className(c), "RigCache")) { rigCacheClass = c; break; }
    if (!netPlayerClass) netPlayerClass = findClassQuiet(kGame, "", "NetPlayer");
    if (!netPlayerClass)
        for (auto* c : classes)
            if (il2cpp::className(c) == "NetPlayer") { netPlayerClass = c; break; }
    if (netPlayerClass) {
        netIsLocalGetter = il2cpp::findMethodQuiet(netPlayerClass, "get_IsLocal");
        netActorGetter = il2cpp::findMethodQuiet(netPlayerClass, "get_ActorNumber");
        netInRoomGetter = il2cpp::findMethodQuiet(netPlayerClass, "get_InRoom");
        netPlayerMasterGetter = il2cpp::findMethodQuiet(netPlayerClass, "get_IsMasterClient");
    }
    C netClass = findClassQuiet(kGame, "", "NetworkSystem");
    if (!netClass)
        for (auto* c : classes)
            if (il2cpp::className(c) == "NetworkSystem") { netClass = c; break; }
    if (netClass) netMasterGetter = il2cpp::findMethodQuiet(netClass, "get_IsMasterClient");
    auto addUnique = [](auto& list, auto* value) {
        if (value && std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
    };

    if (rigCacheClass) {
        // Only static getters are invoked with a null self. An unknown static flag is skipped.
        for (auto* name : {"get_Instance", "get_instance"}) {
            if (rigCacheGet) break;
            for (auto* m : il2cpp::findMethodsQuiet(rigCacheClass, name)) {
                bool known = false;
                if (il2cpp::paramTypes(m).empty() && il2cpp::methodIsStatic(m, &known) && known) { rigCacheGet = m; break; }
            }
        }
        if (!rigCacheGet)
            for (auto* name : {"Instance", "instance", "_instance"})
                if (auto* f = il2cpp::findFieldQuiet(rigCacheClass, name)) {
                    bool known = false;
                    if (il2cpp::fieldIsStatic(f, &known) && known) { rigCacheInstanceField = f; break; }
                }
        // Known names first, so the list still works when the return-type export is missing.
        for (auto* name : {"GetAllRigs", "get_AllRigs", "GetRigs", "get_Rigs", "GetAllVRRigs", "get_AllVRRigs", "GetActiveRigs", "get_ActiveRigs", "get_All", "GetAll"})
            for (auto* m : il2cpp::findMethodsQuiet(rigCacheClass, name))
                if (il2cpp::paramTypes(m).empty()) addUnique(rigListMethods, m);
        // Any no-argument method on the cache that returns a list/array of VRRig counts, whatever its name.
        for (auto* m : il2cpp::allMethods(rigCacheClass)) {
            if (!il2cpp::paramTypes(m).empty()) continue;
            std::string rt = il2cpp::returnType(m);
            if (!contains(rt, "VRRig")) continue;
            if (!contains(rt, "[]") && !contains(rt, "List") && !contains(rt, "HashSet") && !contains(rt, "IEnumerable") && !contains(rt, "ICollection")) continue;
            addUnique(rigListMethods, m);
        }
        for (auto* f : il2cpp::allFields(rigCacheClass)) {
            std::string ft = il2cpp::fieldTypeName(f);
            if (contains(ft, "VRRig") && (contains(ft, "[]") || contains(ft, "List") || contains(ft, "HashSet"))) addUnique(rigListFields, f);
        }
        for (auto* name : {"m_activeRigs", "m_allRigs", "activeRigs", "allRigs"})
            if (auto* f = il2cpp::findFieldQuiet(rigCacheClass, name)) addUnique(rigListFields, f);
    }
    if (rigClass) {
        for (auto* name : {"get_Creator", "GetCreator", "get_creator", "get_OwningPlayer", "get_Owner"})
            for (auto* m : il2cpp::findMethodsQuiet(rigClass, name)) {
                if (!il2cpp::paramTypes(m).empty()) continue;
                std::string rt = il2cpp::returnType(m);
                if (!rt.empty() && !netPlayerType(rt)) continue;
                addUnique(rigCreatorGetters, m);
            }
        // Other owner getters on the rig, but only ones that return a single NetPlayer.
        for (auto* m : il2cpp::allMethods(rigClass)) {
            if (!il2cpp::paramTypes(m).empty()) continue;
            std::string rt = il2cpp::returnType(m);
            if (!rt.empty() && !netPlayerType(rt)) continue;
            std::string mn = lower(il2cpp::methodName(m));
            if (contains(mn, "creator") || contains(mn, "owner")) addUnique(rigCreatorGetters, m);
        }
        for (auto* f : il2cpp::allFields(rigClass)) {
            std::string ft = il2cpp::fieldTypeName(f);
            std::string fn = lower(il2cpp::fieldName(f));
            if (!ft.empty() && !netPlayerType(ft)) continue;
            if (fn == "creator" || fn == "owningnetplayer" || fn == "owningplayer" || fn == "owner") addUnique(rigCreatorFields, f);
        }
        if (!localRig) localRig = il2cpp::findFieldQuiet(rigClass, "gLocalRig");
        if (!localRigGet) {
            if (auto* m = il2cpp::findMethodQuiet(rigClass, "get_LocalRig")) {
                bool known = false;
                if (il2cpp::methodIsStatic(m, &known) && known) localRigGet = m;
            }
        }
        if (auto* taggerCls = findClassQuiet(kGame, "", "GorillaTagger")) offlineRigField = il2cpp::findFieldQuiet(taggerCls, "offlineVRRig");
    }

    // Real Gorilla Tag API, checked against decompiled GorillaGameModes.GameMode:
    //   public static void ReportTag(NetPlayer player)
    //   public static bool LocalIsTagged(NetPlayer player)
    // Only these exact static methods are called. Guessing other methods or game mode objects
    // crashed the game (wrong object as self, wrong argument types).
    auto acceptTagMethod = [&](C c, char const* name, bool report) -> M {
        for (auto* m : il2cpp::findMethodsQuiet(c, name)) {
            auto p = il2cpp::paramTypes(m);
            if (p.size() != 1 || !netPlayerType(p[0])) continue;
            bool known = false;
            if (!il2cpp::methodIsStatic(m, &known) || !known) continue;
            std::string rt = il2cpp::returnType(m);
            if (!rt.empty() && rt != (report ? "System.Void" : "System.Boolean")) continue;
            return m;
        }
        return nullptr;
    };
    std::vector<C> modeCandidates;
    auto addMode = [&](C c) {
        if (c && std::find(modeCandidates.begin(), modeCandidates.end(), c) == modeCandidates.end()) modeCandidates.push_back(c);
    };
    addMode(findClassQuiet(kGame, "GorillaGameModes", "GameMode"));
    addMode(findClassQuiet(kGame, "GorillaTag", "GameMode"));
    addMode(findClassQuiet(kGame, "", "GameMode"));
    for (auto* c : classes) if (il2cpp::className(c) == "GameMode") addMode(c);
    for (auto* c : modeCandidates) {
        if (!tagReportMethod) tagReportMethod = acceptTagMethod(c, "ReportTag", true);
        if (!tagLocalTaggedMethod) tagLocalTaggedMethod = acceptTagMethod(c, "LocalIsTagged", false);
    }
    if (!tagReportMethod) {
        // Renamed namespace: accept any class with the same exact static method signature.
        for (auto* c : classes) {
            if (c == rigClass || c == rigCacheClass) continue;
            tagReportMethod = acceptTagMethod(c, "ReportTag", true);
            if (tagReportMethod) break;
        }
    }
    if (!tagLocalTaggedMethod) {
        for (auto* c : classes) {
            if (c == rigClass || c == rigCacheClass) continue;
            tagLocalTaggedMethod = acceptTagMethod(c, "LocalIsTagged", false);
            if (tagLocalTaggedMethod) break;
        }
    }

    // Master client direct tag state (GorillaTagManager fields + AddInfectedPlayer / ChangeCurrentIt).
    // The master owns currentInfected / currentIt and can change them locally; this works without
    // being It and without a distance check, exactly like the game's own host-side tagging.
    for (auto* c : modeCandidates) {
        if (!activeGameModeGet)
            for (auto* m : il2cpp::findMethodsQuiet(c, "get_ActiveGameMode")) {
                bool known = false;
                if (il2cpp::paramTypes(m).empty() && il2cpp::methodIsStatic(m, &known) && known) { activeGameModeGet = m; break; }
            }
        if (!activeGameModeField)
            for (auto* name : {"activeGameMode", "ActiveGameMode"})
                if (auto* f = il2cpp::findFieldQuiet(c, name)) {
                    bool known = false;
                    if (il2cpp::fieldIsStatic(f, &known) && known) { activeGameModeField = f; break; }
                }
    }
    if (auto* mgrCls = findClassQuiet(kGame, "", "GorillaGameManager"); mgrCls && !activeGameModeGet) {
        for (auto* m : il2cpp::findMethodsQuiet(mgrCls, "get_instance")) {
            bool known = false;
            if (il2cpp::paramTypes(m).empty() && il2cpp::methodIsStatic(m, &known) && known) { activeGameModeGet = m; break; }
        }
    }
    tagManagerClass = findClassQuiet(kGame, "", "GorillaTagManager");
    if (!tagManagerClass)
        for (auto* c : classes)
            if (il2cpp::className(c) == "GorillaTagManager") { tagManagerClass = c; break; }
    if (tagManagerClass) {
        tagIsCurrentlyTagField = il2cpp::findFieldQuiet(tagManagerClass, "isCurrentlyTag");
        tagCurrentItField = il2cpp::findFieldQuiet(tagManagerClass, "currentIt");
        tagInfectedField = il2cpp::findFieldQuiet(tagManagerClass, "currentInfected");
        auto acceptInfection = [&](char const* name) -> M {
            for (auto* m : il2cpp::findMethodsQuiet(tagManagerClass, name)) {
                auto p = il2cpp::paramTypes(m);
                if (p.empty() || p.size() > 2 || !netPlayerType(p[0])) continue;
                if (p.size() == 2 && p[1] != "System.Boolean") continue;
                bool known = false;
                bool stat = il2cpp::methodIsStatic(m, &known);
                if (!known || stat) continue;  // instance method only
                std::string rt = il2cpp::returnType(m);
                if (!rt.empty() && rt != "System.Void") continue;
                return m;
            }
            return nullptr;
        };
        tagAddInfected = acceptInfection("AddInfectedPlayer");
        tagChangeIt = acceptInfection("ChangeCurrentIt");
    }

    if (!rigListMethods.empty()) rigCacheAll = rigListMethods[0];
    tagStatus = "rig=" + std::string(rigClass ? "1" : "0") + " cache=" + ((rigCacheGet || rigCacheInstanceField) ? "1" : "0") +
                " list=" + std::to_string(rigListMethods.size()) + "f" + std::to_string(rigListFields.size()) +
                " finder=" + std::string((findObjectsOfType || findObjectsByType) ? "1" : "0") +
                " creator=" + std::to_string(rigCreatorGetters.size() + rigCreatorFields.size()) +
                " report=" + (tagReportMethod ? "1" : "0") + " local=" + (tagLocalTaggedMethod ? "1" : "0") +
                " netplayer=" + (netPlayerClass ? "1" : "0") +
                " master=" + ((netMasterGetter || netPlayerMasterGetter) ? "1" : "0") +
                " direct=" + (tagDirectReady() ? "1" : "0");
    if (tagReportMethod) tagStatus += " [GameMode.ReportTag(NetPlayer)]";
    if (tagLocalTaggedMethod) tagStatus += " [LocalIsTagged(NetPlayer)]";
    LOGI("tag api: %s", tagStatus.c_str());
}

bool isNetPlayerObject(Il2CppObject* o) {
    if (!o || o == reinterpret_cast<Il2CppObject*>(1) || !netPlayerClass) return false;
    return il2cpp::classIsOrDerivesFrom(il2cpp::classOf(o), netPlayerClass);
}

bool isRigObject(Il2CppObject* o) {
    if (!o || o == reinterpret_cast<Il2CppObject*>(1) || !rigClass) return false;
    return il2cpp::classIsOrDerivesFrom(il2cpp::classOf(o), rigClass) && isAlive(o);
}

bool netBool(Il2CppObject* player, M getter) {
    if (!player || !getter) return false;
    auto r = il2cpp::invoke(getter, player, nullptr, true);
    return il2cpp::unbox<bool>(r).value_or(false);
}

int netActor(Il2CppObject* player) {
    if (!player || !netActorGetter) return 0;
    auto r = il2cpp::invoke(netActorGetter, player, nullptr, true);
    return il2cpp::unbox<int>(r).value_or(0);
}

Il2CppObject* tagCache() {
    if (rigCacheGet) {
        auto r = il2cpp::invoke(rigCacheGet, nullptr);
        if (r.ok && isAlive(r.value) && (!rigCacheClass || il2cpp::classIsOrDerivesFrom(il2cpp::classOf(r.value), rigCacheClass)))
            return r.value;
    }
    if (rigCacheInstanceField) {
        auto* o = il2cpp::readStaticObject(rigCacheInstanceField);
        if (isAlive(o) && (!rigCacheClass || il2cpp::classIsOrDerivesFrom(il2cpp::classOf(o), rigCacheClass))) return o;
    }
    return nullptr;
}

std::vector<Il2CppObject*> tagRigs() {
    std::vector<Il2CppObject*> out;
    auto add = [&](Il2CppObject* o) {
        if (isRigObject(o) && std::find(out.begin(), out.end(), o) == out.end()) out.push_back(o);
    };
    auto collect = [&](Il2CppObject* obj) {
        if (!obj || obj == reinterpret_cast<Il2CppObject*>(1)) return;
        auto* cls = il2cpp::classOf(obj);
        std::string cn = il2cpp::className(cls);
        if (cn.find("[]") != std::string::npos) {  // C# array
            auto** items = static_cast<Il2CppObject**>(il2cpp::arrayData(obj));
            size_t n = std::min<size_t>(il2cpp::arrayLength(obj), 256);
            for (size_t i = 0; i < n; i++) add(items[i]);
            return;
        }
        if (il2cpp::classIsOrDerivesFrom(cls, rigClass)) { add(obj); return; }  // a single rig
        // List<VRRig>, IReadOnlyList<VRRig> or another indexable collection
        auto* getCount = il2cpp::findMethodQuiet(cls, "get_Count");
        auto items = il2cpp::findMethodsQuiet(cls, "get_Item");
        M getItem = nullptr;
        for (auto* m : items) {
            auto p = il2cpp::paramTypes(m);
            if (p.size() == 1 && p[0] == "System.Int32") { getItem = m; break; }
        }
        if (!getCount || !getItem) return;
        auto cr = il2cpp::invoke(getCount, obj);
        int n = il2cpp::unbox<int>(cr).value_or(0);
        for (int i = 0; i < std::min(n, 256); i++) {
            void* args[]{&i};
            auto ir = il2cpp::invoke(getItem, obj, args);
            if (ir.ok && ir.value) add(ir.value);
        }
    };
    if (auto* cache = tagCache()) {
        std::vector<M> methods = rigListMethods;
        if (rigCacheAll && std::find(methods.begin(), methods.end(), rigCacheAll) == methods.end()) methods.push_back(rigCacheAll);
        for (auto* m : methods) {
            if (!m) continue;
            bool known = false;
            bool stat = il2cpp::methodIsStatic(m, &known);
            auto r = il2cpp::invoke(m, stat && known ? nullptr : cache);
            if (r.ok && r.value) collect(r.value);
            if (!out.empty()) break;
        }
        if (out.empty())
            for (auto* f : rigListFields) {
                bool known = false;
                bool stat = il2cpp::fieldIsStatic(f, &known) && known;
                auto* obj = stat ? il2cpp::readStaticObject(f) : field<Il2CppObject*>(cache, f);
                collect(obj);
                if (!out.empty()) break;
            }
    }
    // Fallback that does not depend on VRRigCache at all: ask Unity for every live VRRig object.
    if (out.empty() && rigClass && (findObjectsOfType || findObjectsByType)) {
        if (auto* type = il2cpp::typeObject(rigClass)) {
            if (findObjectsOfType) collect(call(findObjectsOfType, nullptr, type));
            if (out.empty() && findObjectsByType) {
                int sortMode = 0;
                void* args[2]{type, &sortMode};
                auto r = il2cpp::invoke(findObjectsByType, nullptr, args);
                if (r.ok && r.value) collect(r.value);
            }
        }
    }
    return out;
}

Il2CppObject* localRigObject() {
    if (auto* r = singleton(localRig); isRigObject(r)) return r;
    if (localRigGet) {
        auto lr = il2cpp::invoke(localRigGet, nullptr);
        if (lr.ok && isRigObject(lr.value)) return lr.value;
    }
    if (offlineRigField) {
        auto* tagger = singleton(taggerInstance);
        auto* off = field<Il2CppObject*>(tagger, offlineRigField);
        if (isRigObject(off)) return off;
    }
    return nullptr;
}

Il2CppObject* rigCreator(Il2CppObject* rig) {
    for (auto* m : rigCreatorGetters) {
        auto r = il2cpp::invoke(m, rig);
        if (r.ok && isNetPlayerObject(r.value)) return r.value;
    }
    for (auto* f : rigCreatorFields) {
        auto* o = field<Il2CppObject*>(rig, f);
        if (o && o != reinterpret_cast<Il2CppObject*>(1) && isNetPlayerObject(o)) return o;
    }
    return nullptr;
}

Il2CppObject* localNetPlayer() {
    if (netGetLocalPlayer) {
        auto* net = singleton(netInstance);
        if (net) {
            auto r = il2cpp::invoke(netGetLocalPlayer, net);
            if (r.ok && isNetPlayerObject(r.value)) return r.value;
        }
    }
    if (auto* mine = localRigObject()) return rigCreator(mine);
    return nullptr;
}

bool isMasterClient() {
    if (auto* net = singleton(netInstance)) {
        if (netMasterGetter) {
            auto r = il2cpp::invoke(netMasterGetter, net, nullptr, true);
            if (auto v = il2cpp::unbox<bool>(r)) return *v;
        }
    }
    if (auto* local = localNetPlayer()) return netBool(local, netPlayerMasterGetter);
    return false;
}

bool tagDirectReady() {
    return tagManagerClass && tagIsCurrentlyTagField && tagCurrentItField && tagInfectedField && tagAddInfected && tagChangeIt &&
           (activeGameModeGet || activeGameModeField);
}

Il2CppObject* activeGameMode() {
    if (activeGameModeGet) {
        auto r = il2cpp::invoke(activeGameModeGet, nullptr);
        if (r.ok && isAlive(r.value)) return r.value;
    }
    if (activeGameModeField) {
        auto* o = il2cpp::readStaticObject(activeGameModeField);
        if (isAlive(o)) return o;
    }
    return nullptr;
}

// The active game mode, if it is the GorillaTagManager (infection mode or "It" mode).
Il2CppObject* activeTagManager() {
    if (!tagManagerClass) return nullptr;
    auto* manager = activeGameMode();
    return manager && il2cpp::classIsOrDerivesFrom(il2cpp::classOf(manager), tagManagerClass) ? manager : nullptr;
}

// Host with the direct tag state available: no It check, 24 m.
bool tagDirectActive() { return tagDirectReady() && isMasterClient() && activeTagManager() != nullptr; }

bool tagInfectedHas(Il2CppObject* manager, Il2CppObject* player) {
    auto* list = field<Il2CppObject*>(manager, tagInfectedField);
    if (!list) return true;  // nothing to check: do not add the player again
    static M contains = nullptr;
    static C listClass = nullptr;
    auto* cls = il2cpp::classOf(list);
    if (cls != listClass) {
        contains = nullptr;
        for (auto* m : il2cpp::findMethodsQuiet(cls, "Contains")) {
            auto p = il2cpp::paramTypes(m);
            if (p.size() == 1 && netPlayerType(p[0])) { contains = m; break; }
        }
        listClass = cls;
    }
    if (!contains) return true;  // unknown list: skip instead of adding duplicates
    void* args[]{player};
    auto r = il2cpp::invoke(contains, list, args);
    return il2cpp::unbox<bool>(r).value_or(true);
}

bool directTagPlayer(Il2CppObject* player) {
    if (!tagDirectReady()) return false;
    auto* manager = activeTagManager();
    if (!manager) return false;
    bool yes = true;
    if (field<bool>(manager, tagIsCurrentlyTagField)) {
        if (tagCurrentItField && field<Il2CppObject*>(manager, tagCurrentItField) == player) return false;
        void* args[]{player, &yes};
        return il2cpp::invoke(tagChangeIt, manager, args, true).ok;
    }
    if (tagInfectedHas(manager, player)) return false;
    void* args[]{player, &yes};
    return il2cpp::invoke(tagAddInfected, manager, args, true).ok;
}

// The NetPlayer of another live rig, or null if the rig is gone, local, or has no valid owner.
Il2CppObject* otherRigOwner(Il2CppObject* rig, Il2CppObject* mine, Il2CppObject* localPlayer) {
    if (!isRigObject(rig) || rig == mine) return nullptr;
    auto* creator = rigCreator(rig);
    if (!creator || creator == localPlayer || netBool(creator, netIsLocalGetter)) return nullptr;
    return creator;
}

// Calls GameMode.ReportTag(NetPlayer). The method itself checks that you are in a room and
// sends RPC_ReportTag through the active GameModeSerializer; the master then validates the tag.
// As master client, a GorillaTagManager target is changed directly instead (no It check, no range).
bool reportTagPlayer(Il2CppObject* player) {
    if (!isNetPlayerObject(player) || netBool(player, netIsLocalGetter)) return false;
    if (netActorGetter && netActor(player) <= 0) return false;
    if (netInRoomGetter && !netBool(player, netInRoomGetter)) return false;
    if (isMasterClient() && tagDirectReady()) {
        if (activeTagManager()) return directTagPlayer(player);  // already infected / already It: nothing to send
    }
    if (!tagReportMethod) return false;
    void* args[]{player};
    auto r = il2cpp::invoke(tagReportMethod, nullptr, args);
    return r.ok;
}

// Calls GameMode.LocalIsTagged(NetPlayer). GameMode itself returns false when no game mode is active.
std::optional<bool> localTaggedState() {
    if (!tagLocalTaggedMethod) return std::nullopt;
    auto* local = localNetPlayer();
    if (!local || !isNetPlayerObject(local)) return std::nullopt;
    void* args[]{local};
    auto r = il2cpp::invoke(tagLocalTaggedMethod, nullptr, args);
    return il2cpp::unbox<bool>(r);
}

struct TagCandidate { Il2CppObject* player; Vec3 at; };

// What one Tag Gun aim scan saw, for the headset log.
struct TagAimInfo {
    int others = 0;                    // other live rigs with a pose
    int inCone = 0;                    // rigs inside the aim cone and reach
    float bestAlong = -1, bestAcross = -1, bestLimit = -1;  // best rig in the cone
    float nearDist = -1, nearAlong = -1, nearAcross = -1;   // rig nearest to the hand
    float wall = -1;                   // first wall on the movement layers along the aim ray
};

// Finds the other rig closest to the aim line. The game still checks whether a tag is allowed.
std::optional<TagCandidate> findTagTarget(Vec3 from, Vec3 direction, float maxDistance, TagAimInfo* info = nullptr) {
    if (!has(Need::Tag) || maxDistance <= 0) return std::nullopt;
    float d = length(direction);
    if (d < 1e-4f) return std::nullopt;
    direction = direction * (1.0f / d);
    auto rigs = tagRigs();
    if (rigs.empty()) return std::nullopt;
    auto* mine = localRigObject();
    auto* localPlayer = localNetPlayer();
    // No wall check for picking the target: Tag Gun picks the other monkey nearest the aim line,
    // like Auto Tag picks everyone near you (the game still validates every tag). The ray only hits
    // map geometry on the player's movement layers; it is measured for the log only.
    if (info) {
        if (auto wall = raycast(from, direction, maxDistance)) info->wall = length(*wall - from);
    }
    std::optional<TagCandidate> best;
    float bestScore = 1e9f;
    for (auto* rig : rigs) {
        auto* creator = otherRigOwner(rig, mine, localPlayer);
        if (!creator) continue;
        auto bodyPose = poseOf(call(componentGetTransform, rig));
        if (!bodyPose) continue;
        Vec3 at = bodyPose->pos;
        if (rigParts[0] && mapTarget) {
            auto* headMap = field<Il2CppObject*>(rig, rigParts[0]);
            auto* headTarget = headMap ? field<Il2CppObject*>(headMap, mapTarget) : nullptr;
            if (auto headPose = poseOf(headTarget)) at = at + (headPose->pos - at) * 0.65f;
            else at = at + Vec3{0, 0.75f, 0};
        } else {
            at = at + Vec3{0, 0.75f, 0};  // no head mapping in this build: aim at chest height
        }
        Vec3 rel = at - from;
        float along = dot(rel, direction);
        float across = length(rel - direction * along);
        if (info) {
            info->others++;
            float dist = length(rel);
            if (info->nearDist < 0 || dist < info->nearDist) info->nearDist = dist, info->nearAlong = along, info->nearAcross = across;
        }
        if (along < 0.25f || along > maxDistance) continue;
        float near = 0.7f + along * 0.05f;  // how far off the aim line can still hit
        if (across > near) continue;
        if (info) info->inCone++;
        float score = across / near + along * 0.002f;
        if (score < bestScore) {
            bestScore = score;
            best = TagCandidate{creator, at};
            if (info) info->bestAlong = along, info->bestAcross = across, info->bestLimit = near;
        }
    }
    return best;
}
}  // namespace

bool tagReady() {
    if (!has(Need::Tag)) return false;
    if (tagDirectActive()) return true;  // host changes the game state directly
    if (!tagLocalTaggedMethod) return true;  // no local check in this build: let the game/server decide
    return localTaggedState().value_or(false);  // a failed call must not turn the dot green or send RPCs
}

float tagRange() { return tagDirectActive() ? 24.0f : 6.0f; }

std::optional<Vec3> tagTarget(Vec3 from, Vec3 direction, float maxDistance) {
    auto target = findTagTarget(from, direction, maxDistance);
    return target ? std::optional<Vec3>(target->at) : std::nullopt;
}

// One log line about what Tag Gun sees along the aim ray: the target in the cone, the rig nearest
// to the hand (also when it is behind you) and the first wall on the movement layers.
std::string tagAimReport(Vec3 from, Vec3 direction, float maxDistance) {
    TagAimInfo info;
    auto target = findTagTarget(from, direction, maxDistance, &info);
    char b[220];
    std::snprintf(b, sizeof b,
                  "target=%d others=%d cone=%d best=(along=%.2f across=%.2f limit=%.2f) nearest=(dist=%.2f along=%.2f across=%.2f) wall=%.2f",
                  target ? 1 : 0, info.others, info.inCone, info.bestAlong, info.bestAcross, info.bestLimit, info.nearDist, info.nearAlong,
                  info.nearAcross, info.wall);
    return b;
}

bool reportTag(Vec3 from, Vec3 direction, float maxDistance) {
    bool ready = tagReady();
    std::string aim = tagAimReport(from, direction, maxDistance);
    auto target = findTagTarget(from, direction, maxDistance);
    bool ok = ready && target && reportTagPlayer(target->player);
    LOGI("tag gun click: ready=%d found=%d report=%d reach=%.1f host=%d direct=%d %s", ready ? 1 : 0, target ? 1 : 0, ok ? 1 : 0,
         maxDistance, isMasterClient() ? 1 : 0, tagDirectReady() ? 1 : 0, aim.c_str());
    return ok;
}

int reportTagsNear(Vec3 from, float maxDistance) {
    if (!has(Need::Tag) || !tagReady() || maxDistance <= 0) return 0;
    auto rigs = tagRigs();
    auto* mine = localRigObject();
    auto* localPlayer = localNetPlayer();
    int tagged = 0;
    for (auto* rig : rigs) {
        auto* creator = otherRigOwner(rig, mine, localPlayer);
        if (!creator) continue;
        auto bodyPose = poseOf(call(componentGetTransform, rig));
        if (!bodyPose || length(bodyPose->pos - from) > maxDistance) continue;
        // The game's own server check compares rig roots, so the same distance is used here.
        if (reportTagPlayer(creator)) tagged++;
    }
    return tagged;
}

// Tag Self: changes the active tag manager directly, as host (master client). The game refuses
// self tags through ReportTag (the sender must be It, or infected and not the target).
bool tagSelf() {
    if (!has(Need::Tag)) return false;
    auto* local = localNetPlayer();
    bool localOk = local && isNetPlayerObject(local);
    bool active = tagDirectActive();
    bool ok = localOk && active && directTagPlayer(local);
    LOGI("tag self: host=%d mgr=%d direct=%d local=%d -> %d", isMasterClient() ? 1 : 0, activeTagManager() ? 1 : 0,
         tagDirectReady() ? 1 : 0, localOk ? 1 : 0, ok ? 1 : 0);
    return ok;
}

std::string tagDiagnostics() {
    std::string s = "host=" + std::string(isMasterClient() ? "1" : "0");
    s += " mgr=" + std::string(activeTagManager() ? "1" : "0");
    auto it = localTaggedState();
    s += " it=" + std::string(it ? (*it ? "1" : "0") : "?");
    return s + "  " + tagStatus;
}

bool tagHost() { return isMasterClient(); }

// ---- Player platforms (Steam / Meta) ----
namespace {
std::string lowered(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string platformKind(std::string const& value) {
    std::string v = lowered(value);
    if (v.find("steam") != std::string::npos) return "Steam";
    if (v.find("oculus") != std::string::npos || v.find("meta") != std::string::npos || v.find("quest") != std::string::npos) return "Meta";
    return "";
}

// NetPlayer's platform member has changed name and type between game builds, so try every likely
// getter on the object's own class. String results are read directly; boxed enums go through ToString().
struct PlatformProbe {
    bool probed = false;
    std::vector<M> getters;
    M toString = nullptr;

    std::string read(Il2CppObject* creator) {
        if (!probed) {
            probed = true;
            auto* cls = il2cpp::classOf(creator);
            for (auto* name : {"get_Platform", "get_PlayerPlatform", "get_PlatformType", "get_PlayerPlatformType",
                               "get_AccountType", "get_PlayerAccountType", "get_DeviceType", "get_DevicePlatform",
                               "get_PlatformName", "get_AccountPlatform"})
                if (auto* m = il2cpp::findMethodQuiet(cls, name)) getters.push_back(m);
            if (auto* objectClass = il2cpp::findClass("mscorlib", "System", "Object"))
                toString = il2cpp::findMethodQuiet(objectClass, "ToString");
            LOGI("player platform probes on %s: %zu getters", il2cpp::className(cls).c_str(), getters.size());
        }
        for (auto* m : getters) {
            auto r = il2cpp::invoke(m, creator);
            if (!r.ok || !r.value) continue;
            std::string text;
            std::string cn = il2cpp::className(il2cpp::classOf(r.value));
            if (cn == "String" || cn == "System.String") {
                text = il2cpp::toString(r.value);
            } else if (toString) {
                auto s = il2cpp::invoke(toString, r.value, nullptr, true);  // boxed enum: Enum.ToString() gives the member name
                if (s.ok && s.value) text = il2cpp::toString(s.value);
            }
            std::string kind = platformKind(text);
            if (!kind.empty()) return kind;
        }
        return "?";
    }
} platformProbe;

// Reads a number field of any simple type (short, int, byte, float...) into an int.
bool readNumber(Il2CppObject* obj, FieldInfo* f, std::string const& type, int& out) {
    if (type == "System.Int16") { int16_t v{}; il2cpp::readField(obj, f, &v); out = v; return true; }
    if (type == "System.Int32") { int32_t v{}; il2cpp::readField(obj, f, &v); out = v; return true; }
    if (type == "System.Byte") { uint8_t v{}; il2cpp::readField(obj, f, &v); out = v; return true; }
    if (type == "System.SByte") { int8_t v{}; il2cpp::readField(obj, f, &v); out = v; return true; }
    if (type == "System.UInt16") { uint16_t v{}; il2cpp::readField(obj, f, &v); out = v; return true; }
    if (type == "System.Single") { float v{}; il2cpp::readField(obj, f, &v); out = static_cast<int>(std::lround(v)); return true; }
    return false;
}

// Other players' FPS. The game syncs every player's stats (ping, FPS, target FPS) into
// RigContainer.PlayerStats (PlayerStatsReadonly.FPS, a short). Older rigs also keep VRRig.fps (an
// int). Anything else stays unknown (-1): the label shows ?, never a made-up number.
struct FpsProbe {
    bool probed = false, reported = false;
    FieldInfo* containerField = nullptr;  // VRRig.rigContainer
    FieldInfo* rigFpsField = nullptr;     // VRRig.fps
    C statsClass = nullptr;               // class of rigContainer, e.g. RigContainer
    M statsGet = nullptr;                 // get_PlayerStats, returns a boxed PlayerStatsReadonly
    C readonlyClass = nullptr;
    FieldInfo* readonlyFps = nullptr;     // PlayerStatsReadonly.FPS
    std::string readonlyType;

    int read(Il2CppObject* rig) {
        if (!probed) {
            probed = true;
            auto* rc = il2cpp::classOf(rig);
            for (auto* name : {"rigContainer", "RigContainer"})
                if (auto* f = il2cpp::findFieldQuiet(rc, name)) { containerField = f; break; }
            for (auto* name : {"fps", "FPS"})
                if (auto* f = il2cpp::findFieldQuiet(rc, name)) { rigFpsField = f; break; }
        }
        int fps = -1;
        if (containerField) {
            auto* container = field<Il2CppObject*>(rig, containerField);
            if (isAlive(container)) {
                auto* cc = il2cpp::classOf(container);
                if (cc != statsClass) {
                    statsClass = cc;
                    statsGet = nullptr;
                    for (auto* m : il2cpp::findMethodsQuiet(cc, "get_PlayerStats"))
                        if (il2cpp::paramTypes(m).empty()) { statsGet = m; break; }
                }
                if (statsGet) {
                    auto r = il2cpp::invoke(statsGet, container);
                    if (r.ok && r.value) {
                        auto* sc = il2cpp::classOf(r.value);
                        if (sc != readonlyClass) {
                            readonlyClass = sc;
                            readonlyFps = il2cpp::findFieldQuiet(sc, "FPS");
                            readonlyType = readonlyFps ? il2cpp::fieldTypeName(readonlyFps) : "";
                        }
                        int v = -1;
                        if (readonlyFps && readNumber(r.value, readonlyFps, readonlyType, v) && v > 0) fps = v;
                    }
                }
            }
        }
        if (fps <= 0 && rigFpsField) {
            int v = -1;
            if (readNumber(rig, rigFpsField, il2cpp::fieldTypeName(rigFpsField), v) && v > 0) fps = v;
        }
        if (!reported) {  // once, on the first other player: what the headset log should show
            reported = true;
            LOGI("player fps: container=%d stats=%d fpsField=%d%s%s rigfps=%d -> %d", containerField ? 1 : 0, statsGet ? 1 : 0,
                 readonlyFps ? 1 : 0, readonlyType.empty() ? "" : " ", readonlyType.c_str(), rigFpsField ? 1 : 0,
                 fps > 0 ? std::min(fps, 360) : -1);
        }
        return fps > 0 ? std::min(fps, 360) : -1;
    }
} fpsProbe;
}  // namespace

std::vector<PlayerInfo> playerInfos() {
    std::vector<PlayerInfo> out;
    auto rigs = tagRigs();
    if (rigs.empty()) return out;
    auto* mine = localRigObject();
    auto* localPlayer = localNetPlayer();
    for (auto* rig : rigs) {
        if (out.size() >= 24) break;
        auto* creator = otherRigOwner(rig, mine, localPlayer);
        if (!creator) continue;
        auto bodyPose = poseOf(call(componentGetTransform, rig));
        if (!bodyPose) continue;
        Vec3 at = bodyPose->pos + Vec3{0, 1.15f, 0};
        if (rigParts[0] && mapTarget) {
            auto* headMap = field<Il2CppObject*>(rig, rigParts[0]);
            auto* headTarget = headMap ? field<Il2CppObject*>(headMap, mapTarget) : nullptr;
            if (auto headPose = poseOf(headTarget)) at = headPose->pos + Vec3{0, 0.34f, 0};
        }
        out.push_back({at, platformProbe.read(creator), fpsProbe.read(rig)});
    }
    return out;
}

std::vector<PlayerLabel> playerPlatforms() {
    std::vector<PlayerLabel> out;
    for (auto& p : playerInfos()) out.push_back({p.at, p.platform});
    return out;
}

std::vector<PlayerBones> playerBones() {
    std::vector<PlayerBones> out;
    auto rigs = tagRigs();
    if (rigs.empty()) return out;
    auto* mine = localRigObject();
    auto* localPlayer = localNetPlayer();
    auto mapPoint = [](Il2CppObject* rig, FieldInfo* part) {
        if (!part || !mapTarget) return std::optional<Vec3>{};
        auto* map = field<Il2CppObject*>(rig, part);
        auto* target = map ? field<Il2CppObject*>(map, mapTarget) : nullptr;
        return poseOf(target) ? std::optional<Vec3>{poseOf(target)->pos} : std::nullopt;
    };
    for (auto* rig : rigs) {
        if (out.size() >= 24) break;
        auto* creator = otherRigOwner(rig, mine, localPlayer);
        if (!creator) continue;
        auto bodyPose = poseOf(call(componentGetTransform, rig));
        if (!bodyPose) continue;
        PlayerBones b;
        b.root = bodyPose->pos;
        b.head = mapPoint(rig, rigParts[0]).value_or(b.root + Vec3{0, 1.05f, 0});
        b.left = mapPoint(rig, rigParts[1]).value_or(b.root + rotate(bodyPose->rot, {-0.42f, 0.9f, 0.15f}));
        b.right = mapPoint(rig, rigParts[2]).value_or(b.root + rotate(bodyPose->rot, {0.42f, 0.9f, 0.15f}));
        b.platform = platformProbe.read(creator);
        out.push_back(b);
    }
    return out;
}

void vibrate(bool leftHand, float strength, float seconds) {
    if (auto* t = singleton(taggerInstance)) call(tagVibrate, t, leftHand, strength, seconds);
}

// ---- Your monkey ----
namespace {
struct RigParts { Il2CppObject *body, *head, *left, *right; };
std::optional<RigParts> rigTransforms() {
    auto* r = singleton(localRig);
    if (!r || !has(Need::Rig)) return std::nullopt;
    auto target = [r](size_t i) { return field<Il2CppObject*>(field<Il2CppObject*>(r, rigParts[i]), mapTarget); };
    RigParts p{call(componentGetTransform, r), target(0), target(1), target(2)};
    if (!isAlive(p.body) || !isAlive(p.head) || !isAlive(p.left) || !isAlive(p.right)) return std::nullopt;
    return p;
}
using PostTick = void (*)(Il2CppObject*, MethodInfo const*);
PostTick originalPostTick;
void (*beforeRig)();
void (*afterRig)();
bool (*bendRig)();
void postTickHook(Il2CppObject* self, MethodInfo const* m) {  // runs for everyone's monkey
    bool mine = self && self == il2cpp::readStaticObject(localRig);
    if (mine) beforeRig();
    originalPostTick(self, m);
    if (mine) afterRig();
}

bool canBend() {
    return bendUpdate && bendPlayer && bendTrack && bendCan && bendUsing && bendBody && bendLeft && bendRight && bendShoulders && trSetLocalRot;
}
using LateUpdate = void (*)(Il2CppObject*, MethodInfo const*);
LateUpdate originalBend;
// The game reads body tracking and bends everyone's torso and arms in one go. To get in between, it is told
// that body tracking can't be used, after it has been read here.
void bendHook(Il2CppObject* self, MethodInfo const* m) {
    auto* p = singleton(bendPlayer);
    bool ready = p && field<bool>(p, bendCan) && bendRig(), no = false, yes = true;
    if (ready) il2cpp::writeField(p, bendCan, &no);
    originalBend(self, m);
    if (ready) il2cpp::writeField(p, bendCan, &yes);
}
}  // namespace

std::optional<RigPose> rig() {
    auto p = rigTransforms();
    if (!p) return std::nullopt;
    auto body = poseOf(p->body), head = poseOf(p->head), left = poseOf(p->left), right = poseOf(p->right);
    if (!body || !head || !left || !right) return std::nullopt;
    auto twist = [](size_t i) {
        auto d = field<Vec3>(field<Il2CppObject*>(singleton(localRig), rigParts[i]), mapTwist);
        return euler(d.x, d.y, d.z);
    };
    return RigPose{*body, *head, *left, *right, twist(1), twist(2), {}};
}
void setRig(RigPose const& r) {
    auto p = rigTransforms();
    if (!p) return;
    // The body first, because the others are attached to it
    for (auto [t, pose] : {std::pair{p->body, r.body}, {p->head, r.head}, {p->left, r.left}, {p->right, r.right}}) {
        call(trSetPos, t, pose.pos);
        call(trSetRot, t, pose.rot);
    }
}
Torso torso() {
    auto* p = canBend() ? singleton(bendPlayer) : nullptr;
    if (!p || !field<bool>(p, bendUsing)) return {Torso::Straight, {}, {}, {}};
    return {Torso::Held, field<Quat>(p, bendBody), field<Vec3>(p, bendLeft), field<Vec3>(p, bendRight)};
}
void trackTorso() {
    if (auto* p = singleton(bendPlayer)) call(bendTrack, p);
}
void setTorso(Torso const& t) {
    auto* p = singleton(bendPlayer);
    if (!p || t.kind == Torso::Live) return;
    bool use = t.kind == Torso::Held && field<bool>(p, bendUsing);  // never on when the game has it off
    il2cpp::writeField(p, bendUsing, &use);
    if (!use) return;
    Torso copy = t;
    il2cpp::writeField(p, bendBody, &copy.body);
    il2cpp::writeField(p, bendLeft, &copy.leftElbow);
    il2cpp::writeField(p, bendRight, &copy.rightElbow);
    if (auto* s = field<Il2CppObject*>(p, bendShoulders); isAlive(s)) call(trSetLocalRot, s, t.body);
}
void rigTeleported() {
    int sends = 3;
    if (auto* r = singleton(localRig); r && rigTeleportField) il2cpp::writeField(r, rigTeleportField, &sends);
}
void watchRig(void (*before)(), void (*after)(), bool (*bend)()) {
    if (rigHook != kNotYet || !has(Need::Rig) || !singleton(localRig)) return;
    beforeRig = before;
    afterRig = after;
    bendRig = bend;
    originalPostTick = reinterpret_cast<PostTick>(rigPost->methodPointer);
    rigHook = il2cpp::replaceVirtual(rigClass, rigPost, reinterpret_cast<void*>(postTickHook)) ? kHooked : kFailed;
    if (rigHook == kFailed) LOGE("couldn't follow your monkey's pose, so the Rig tab stays off");
    else LOGI("rig ready");
    if (rigHook != kHooked) return;
    if (canBend()) il2cpp::replaceMessage(bendUpdate, reinterpret_cast<void*>(bendHook), reinterpret_cast<void**>(&originalBend));
    else LOGE("couldn't follow body tracking, so some rig mods look wrong while it's on");
}

void setTimeScale(float s) {
    call(timeSetScale, nullptr, s);
    // Otherwise your hands keep moving you in real time while everything else speeds up or slows down
    bool scaled = s != 1;
    if (auto* p = player(); p && realTimeField) il2cpp::writeField(p, realTimeField, &scaled);
}
void setTimeOfDay(int index) {
    if (auto* s = singleton(skyInstance)) call(skySet, s, index, true);
}
void stepTimeOfDay(int change) {
    if (auto* s = singleton(skyInstance)) call(skyStep, s, change);
}
void resetTimeOfDay() {
    if (auto* s = singleton(skyInstance)) call(skyClear, s, true);
}
void setRain(bool on) {
    int weather = on;  // WeatherType: None, Raining
    if (auto* s = singleton(skyInstance)) call(skyWeather, s, weather, true);
}
void resetWeather() {
    if (auto* s = singleton(skyInstance)) call(skyClearWeather, s, true);
}
void setFog(Color c, float fade, float height, float heightFade) {
    auto* f = call(fogActive, nullptr);
    if (isAlive(f)) call(fogSet, f, c, fade, height, heightFade);
}
void resetFog() {
    auto *f = call(fogActive, nullptr), *defaults = call(fogDefaults, nullptr);
    if (isAlive(f) && isAlive(defaults)) call(fogCopy, f, defaults, false);
}
void setFullbright(bool on) {
    static bool wasLit = false;
    auto* l = singleton(lightInstance);
    if (!l) return;
    bool lit = field<bool>(l, lightField);
    if (on ? lit : wasLit) call(lightSet, l, !on);
    wasLit = on && (wasLit || lit);
}
float viewDistance() {
    auto* c = camera();
    return c ? get<float>(cameraGetFar, c).value_or(500) : 500;
}
void setViewDistance(float d) {
    if (auto* c = camera()) call(cameraSetFar, c, d);
}
float fieldOfView() {
    auto* c = camera();
    return c && cameraGetFov ? get<float>(cameraGetFov, c).value_or(0) : 0;
}
void setFieldOfView(float degrees) {
    if (!cameraSetFov) return;
    if (auto* c = camera()) call(cameraSetFov, c, degrees);
}
float quality(Quality q) {
    auto* m = qualityGet[static_cast<size_t>(q)];
    if (q == Quality::Lod) return get<float>(m, nullptr).value_or(1);
    return static_cast<float>(get<int>(m, nullptr).value_or(0));
}
void setQuality(Quality q, float value) {
    auto* m = qualitySet[static_cast<size_t>(q)];
    if (q == Quality::Lod) call(m, nullptr, value);
    else call(m, nullptr, static_cast<int>(value));
}
float displayRate() { return get<float>(rateGet, nullptr).value_or(0); }
std::vector<float> displayRates() { return il2cpp::readFloatArray(call(rateList, nullptr)); }
void setDisplayRate(float hz) { call(rateSet, nullptr, hz); }
void setVolume(float v) { call(listenerVolume, nullptr, v); }

void playClick(int sound, float volume) {
    if (!goCtor || !goAddComponent || !clipCreate || !clipSetData || !sourcePlay) return;
    static il2cpp::Ref source;
    static std::array<il2cpp::Ref, std::size(kSounds)> clips;
    if (!isAlive(source.get())) {
        auto* go = il2cpp::newObject(goClass);
        if (!invoke(goCtor, go).ok) return;
        call(dontDestroy, nullptr, go);
        source = il2cpp::Ref(call(goAddComponent, go, il2cpp::typeObject(audioSourceClass)));
    }
    auto& clip = clips[static_cast<size_t>(sound)];
    if (!isAlive(clip.get())) {
        auto const& s = kSounds[sound];
        int count = static_cast<int>(s.samples.size());
        auto* made = call(clipCreate, nullptr, il2cpp::newString(s.name), count, 1, s.rate, false);
        auto* data = il2cpp::newFloatArray(s.samples.data(), s.samples.size());
        if (!isAlive(made) || !data) return;
        clip = il2cpp::Ref(made);
        call(clipSetData, made, data, 0);
    }
    if (auto* s = source.get(); isAlive(s)) call(sourcePlay, s, clip.get(), volume);
}

il2cpp::Ref pcmSource;
Il2CppObject* pcmSound() {
    if (isAlive(pcmSource.get())) return pcmSource.get();
    if (!goCtor || !goAddComponent) return nullptr;
    auto* go = il2cpp::newObject(goClass);
    if (!invoke(goCtor, go).ok) return nullptr;
    call(dontDestroy, nullptr, go);
    pcmSource = il2cpp::Ref(call(goAddComponent, go, il2cpp::typeObject(audioSourceClass)));
    return pcmSource.get();
}

bool playPcm(std::string const& key, std::vector<float> const& samples, int rate, float volume) {
    if (!goCtor || !goAddComponent || !clipCreate || !clipSetData || !sourcePlay || samples.empty() || rate <= 0) return false;
    static std::unordered_map<std::string, il2cpp::Ref> clips;
    auto* source = pcmSound();
    if (!isAlive(source)) return false;
    if (clips.size() > 48) clips.clear();  // forget old sounds so memory does not grow
    auto& clip = clips[key];
    if (!isAlive(clip.get())) {
        int count = static_cast<int>(samples.size());
        auto* made = call(clipCreate, nullptr, il2cpp::newString(key), count, 1, rate, false);
        auto* data = il2cpp::newFloatSamples(samples.data(), samples.size());
        if (!isAlive(made) || !data) return false;
        clip = il2cpp::Ref(made);
        call(clipSetData, made, data, 0);
    }
    call(sourcePlay, source, clip.get(), volume);
    return true;
}
void stopPcm() {
    if (sourceStop && isAlive(pcmSource.get())) call(sourceStop, pcmSource.get());
}

void playGameSound(int id, bool left, float volume) {
    if (auto* r = singleton(localRig)) call(handSound, r, id, left, volume);
}

namespace {
Il2CppObject* recorder() {
    auto* net = has(Need::Mic) ? singleton(netInstance) : nullptr;
    auto* r = net ? call(netRecorder, net) : nullptr;
    return isAlive(r) ? r : nullptr;
}
}  // namespace
std::optional<bool> micRecording() {
    auto* r = recorder();
    return r ? get<bool>(micGetOn, r) : std::nullopt;
}
void setMicRecording(bool on) { if (auto* r = recorder()) call(micSetOn, r, on); }
void restartMic() { if (auto* r = recorder()) call(micRestart, r, true); }
void setMicEcho(bool on) { if (auto* r = recorder()) call(micSetEcho, r, on); }
std::optional<MicQuality> micQuality() {
    auto* r = recorder();
    auto rate = r ? get<int>(micGetRate, r) : std::nullopt, bits = r ? get<int>(micGetBits, r) : std::nullopt;
    if (!rate || !bits) return std::nullopt;
    return MicQuality{*rate, *bits};
}
void setMicQuality(MicQuality q) {
    auto* r = recorder();
    if (!r) return;
    call(micSetRate, r, q.rate);
    call(micSetBits, r, q.bits);
}

Object Object::shape(Shape s, Vec3 size, Color color, bool solid) {
    Object o;
    auto* go = call(goCreatePrimitive, nullptr, static_cast<int>(s));
    if (!go) return o;
    o.object_ = il2cpp::Ref(go);
    o.transform_ = il2cpp::Ref(call(goGetTransform, go));
    o.setSize(size);
    if (solid) call(goSetLayer, go, platformLayer());
    else destroyObject(call(goGetComponent, go, il2cpp::typeObject(colliderClass)));

    if (auto* renderer = call(goGetComponent, go, il2cpp::typeObject(rendererClass))) {
        auto* mat = call(rendererGetMaterial, renderer);
        o.material_ = il2cpp::Ref(mat);
        auto* shader = call(shaderFind, nullptr, il2cpp::newString("Universal Render Pipeline/Unlit"));
        if (mat && isAlive(shader)) call(materialSetShader, mat, shader);
        o.setColor(color);
    }
    return o;
}

Object Object::text(Vec2 size, Color color, bool topLeft) {
    Object o;
    if (!goCtor || !goAddComponent || !tmpClass || !tmpSetText) return o;
    auto* go = il2cpp::newObject(goClass);
    if (!invoke(goCtor, go).ok) return o;
    o.object_ = il2cpp::Ref(go);
    auto* label = call(goAddComponent, go, il2cpp::typeObject(tmpClass));
    if (!label) return o;
    o.label_ = il2cpp::Ref(label);
    // Read after AddComponent: TextMeshPro swaps the Transform for a RectTransform.
    auto* rect = call(goGetTransform, go);
    o.transform_ = il2cpp::Ref(rect);
    call(rectSetSize, rect, size);
    call(tmpSetAlignment, label, topLeft ? kAlignTopLeft : kAlignCenter);
    call(tmpSetColor, label, color);
    if (tmpSetAutoSize && tmpSetMinSize && rectSetSize) {
        call(tmpSetFontSize, label, 1.0f);
        call(tmpSetMinSize, label, 0.0f);
        call(tmpSetAutoSize, label, true);
    } else {
        call(tmpSetFontSize, label, size.y * 6);
    }
    return o;
}

bool Object::alive() const { return isAlive(object_.get()); }

void Object::destroy() {
    destroyObject(material_.get());  // Renderer.material makes a copy that we own
    destroyObject(object_.get());
    *this = Object();
}

void Object::setPose(Pose p) {
    auto* t = transform_.get();
    if (!isAlive(t)) return;
    call(trSetPos, t, p.pos);
    call(trSetRot, t, p.rot);
}

void Object::setSize(Vec3 size) {
    if (auto* t = transform_.get(); isAlive(t)) call(trSetScale, t, size);
}

void Object::setColor(Color c) {
    if (auto* m = material_.get(); isAlive(m)) call(materialSetColor, m, c);
    if (auto* l = label_.get(); isAlive(l)) call(tmpSetColor, l, c);
}

void Object::setVisible(bool on) {
    if (auto* o = object_.get(); isAlive(o)) call(goSetActive, o, on);
}

void Object::setText(std::string const& s) {
    if (auto* l = label_.get(); isAlive(l)) call(tmpSetText, l, il2cpp::newString(s));
}

void Object::addPhysics(Vec3 velocity) {
    auto* o = object_.get();
    if (!isAlive(o)) return;
    auto* rb = call(goAddComponent, o, il2cpp::typeObject(rigidbodyClass));
    if (isAlive(rb)) call(bodySetVel, rb, velocity);
}

bool Panel::create(unsigned char const* pixels, int width, int height, bool overWalls) {
    // UI/Default has ZTest [unity_GUIZTestMode]; set it to Always below to draw over walls.
    auto* ui = overWalls ? call(shaderFind, nullptr, il2cpp::newString("UI/Default")) : nullptr;
    bool uiShader = isAlive(ui);
    auto* shader = uiShader ? ui : findShader({"Sprites/Default", "UI/Default"});
    if (!shader) { LOGE("no shader to draw the menu with"); return false; }
    bool throughWalls = overWalls && uiShader && materialSetInt;
    if (overWalls) LOGI("world labels: shader=%s SetInt=%d -> over walls=%d", uiShader ? "UI/Default" : "fallback", materialSetInt ? 1 : 0, throughWalls ? 1 : 0);
    auto count = static_cast<size_t>(width) * static_cast<size_t>(height);
    il2cpp::Ref texture(il2cpp::newObject(textureClass));
    if (constexpr int kRgba32 = 4; true) call(textureCtor, texture.get(), width, height, kRgba32, false);
    if (!isAlive(texture.get())) { LOGE("couldn't make the menu's picture"); return false; }
    if (textureColors) {
        il2cpp::Ref colors(il2cpp::newArray(colorClass, count));
        auto* to = static_cast<Color*>(il2cpp::arrayData(colors.get()));
        for (size_t i = 0; i < count; i++) to[i] = {pixels[i * 4] / 255.0f, pixels[i * 4 + 1] / 255.0f, pixels[i * 4 + 2] / 255.0f, pixels[i * 4 + 3] / 255.0f};
        call(textureColors, texture.get(), colors.get());
    } else {
        il2cpp::Ref data(textureRaw ? il2cpp::newArray(byteClass, count * 4) : il2cpp::newArray(color32Class, count));
        std::memcpy(il2cpp::arrayData(data.get()), pixels, count * 4);
        if (texturePixels) call(texturePixels, texture.get(), data.get());
        else if (texturePixelsLevel) call(texturePixelsLevel, texture.get(), data.get(), 0);
        else call(textureRaw, texture.get(), data.get());
    }
    if (textureApply) call(textureApply, texture.get());
    else call(textureApply2, texture.get(), false, false);

    il2cpp::Ref material(il2cpp::newObject(materialClass));
    call(materialCtor, material.get(), shader);
    call(materialTexture, material.get(), texture.get());
    call(materialQueue, material.get(), 4000);  // after everything else
    // CompareFunction.Always: no depth test, so the triangles show through walls. Does nothing for
    // shaders without that property (then the labels are only hidden by walls, not broken).
    if (throughWalls) call(materialSetInt, material.get(), il2cpp::newString("unity_GUIZTestMode"), 8);
    mesh_ = il2cpp::Ref(il2cpp::newObject(meshClass));
    call(meshCtor, mesh_.get());
    call(meshDynamic, mesh_.get());

    object_ = il2cpp::Ref(il2cpp::newObject(goClass));
    call(goCtor, object_.get());
    if (!isAlive(object_.get()) || !isAlive(mesh_.get()) || !isAlive(material.get())) { LOGE("couldn't make the menu"); return false; }
    call(dontDestroy, nullptr, object_.get());
    auto* filter = call(goAddComponent, object_.get(), il2cpp::typeObject(filterClass));
    auto* renderer = call(goAddComponent, object_.get(), il2cpp::typeObject(meshRendererClass));
    if (!isAlive(filter) || !isAlive(renderer)) { LOGE("couldn't show the menu"); return false; }
    call(filterMesh, filter, mesh_.get());
    call(rendererSetMaterial, renderer, material.get());
    call(rendererOrder, renderer, 32000);
    transform_ = il2cpp::Ref(call(goGetTransform, object_.get()));
    return true;
}
bool Panel::alive() const { return isAlive(object_.get()) && isAlive(mesh_.get()); }

void Panel::setMesh(PanelMesh const& m) {
    auto* mesh = mesh_.get();
    if (!isAlive(mesh)) return;
    // Vertex colours are used as they are, so a game that lights in linear colour needs them converted.
    static bool const linear = get<int>(colorSpace, nullptr).value_or(1) == 1;
    static std::array<float, 256> const curve = [] {
        std::array<float, 256> t{};
        for (size_t i = 0; i < 256; i++) {
            float v = static_cast<float>(i) / 255;
            t[i] = !linear ? v : v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    auto fix = [](float v) { return curve[static_cast<size_t>(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f)]; };
    // The lists only change size when the menu grows, so nothing new is made for the garbage collector.
    auto ensure = [](il2cpp::Ref& r, C c, size_t n) {
        if (il2cpp::arrayLength(r.get()) != n) r = il2cpp::Ref(il2cpp::newArray(c, n));
        return r.get();
    };
    ensure(at_, vec3Class, m.at.size());
    ensure(uv_, vec2Class, m.uv.size());
    ensure(color_, meshColor ? colorClass : color32Class, m.color.size());
    ensure(triangles_, intClass, m.triangles.size());
    if (!at_.get() || !uv_.get() || !color_.get() || !triangles_.get()) return;
    fill(at_.get(), m.at);
    fill(uv_.get(), m.uv);
    fill(triangles_.get(), m.triangles);
    void* colors = il2cpp::arrayData(color_.get());
    for (size_t i = 0; i < m.color.size(); i++) {
        Color c{fix(m.color[i].r), fix(m.color[i].g), fix(m.color[i].b), m.color[i].a};
        if (meshColor) static_cast<Color*>(colors)[i] = c;
        else {
            auto* to = static_cast<unsigned char*>(colors) + i * 4;
            to[0] = static_cast<unsigned char>(c.r * 255 + 0.5f), to[1] = static_cast<unsigned char>(c.g * 255 + 0.5f);
            to[2] = static_cast<unsigned char>(c.b * 255 + 0.5f), to[3] = static_cast<unsigned char>(c.a * 255 + 0.5f);
        }
    }
    call(meshAt, mesh, at_.get());
    call(meshUv, mesh, uv_.get());
    call(meshColor ? meshColor : meshColor32, mesh, color_.get());
    if (meshTriangles) call(meshTriangles, mesh, triangles_.get());
    else call(meshSetTriangles, mesh, triangles_.get(), 0);
    // World-space triangles need their own bounds, or Unity can cull the whole panel
    if (meshRecalcBounds) call(meshRecalcBounds, mesh);
}
void Panel::setPose(Pose p, float scale) {
    auto* t = transform_.get();
    if (!isAlive(t)) return;
    call(trSetPos, t, p.pos);
    call(trSetRot, t, p.rot);
    call(trSetScale, t, Vec3{scale, scale, scale});
}
void Panel::setVisible(bool on) {
    if (auto* o = object_.get(); isAlive(o)) call(goSetActive, o, on);
}

}  // namespace game
