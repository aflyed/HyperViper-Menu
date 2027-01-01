// SPDX-License-Identifier: GPL-3.0-or-later
#include "sound.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "lang.hpp"

using game::Need, game::Object;

namespace {

// ---- The game's own sounds, by their number in its list of surfaces ----
constexpr int kSounds = 340;
constexpr float kVolumes[]{0.1f, 0.3f, 0.6f};
int volume = 1, custom = 0;
void play(int id, bool left = false) { game::playGameSound(id, left, kVolumes[volume]); }
int between(int first, int last) { return first + std::rand() / 7 % (last - first + 1); }

enum Group { kSpam = 200, kQuality };

using Pick = int (*)();
template <Pick Next>
void spam(Frame& f) {
    static double last = -1;
    if (!f.in.rightGrab || f.time - last < 0.1) return;
    last = f.time;
    play(Next());
}
template <Pick Next>
Mod spamMod(char const* name) { return {name, Mod::Toggle, Need::Sounds, spam<Next>, nullptr, nullptr, kSpam, nullptr, {}, false}; }
template <int First, int Second>
int alternate() { static bool second = false; second = !second; return second ? Second : First; }

template <int Step>
void changeCustom(Frame&) { custom = (custom + Step + kSounds) % kSounds; play(custom); }
template <int Id>
Mod note(char const* name) { return {name, Mod::Action, Need::Sounds, [](Frame&) { play(Id); }, nullptr, nullptr, 0, nullptr, {}, false}; }

std::vector<char const*> numbers() {
    static std::array<std::string, kSounds> const names = [] {
        std::array<std::string, kSounds> n;
        for (size_t i = 0; i < n.size(); i++) n[i] = std::to_string(i);
        return n;
    }();
    std::vector<char const*> list;
    for (auto& n : names) list.push_back(n.c_str());
    return list;
}

// ---- Built-in sounds made by the menu itself (no launcher or MP3 needed) ----
constexpr int kSynthRate = 22050;
constexpr float kPi = 3.14159265f;
enum SynthKind { kAirhorn, kBoom, kLaser, kDing, kSiren, kSadTrombone, kVictory, kCoin, kLevelUp, kError, kRobot, kBassDrop, kBoing, kClap, kChime, kAlarm,
                 kSciFi, kSparkle, kPop };

void addTone(std::vector<float>& out, float freq, float seconds, float gain, int wave, float decay, float freqEnd = -1) {
    int n = std::max(1, static_cast<int>(seconds * kSynthRate));
    float phase = 0;
    for (int i = 0; i < n; i++) {
        float t = static_cast<float>(i) / static_cast<float>(n);
        float f = freqEnd > 0 ? freq + (freqEnd - freq) * t : freq;
        phase += 2 * kPi * f / kSynthRate;
        float s;
        if (wave == 1) s = std::sin(phase) >= 0 ? 1.0f : -1.0f;          // square
        else if (wave == 2) s = 2 * std::fmod(phase / (2 * kPi), 1.0f) - 1;  // saw
        else s = std::sin(phase);
        float attack = std::min(1.0f, static_cast<float>(i) / std::max(1.0f, kSynthRate * 0.003f));
        float fadeOut = std::min(1.0f, static_cast<float>(n - 1 - i) / std::max(1.0f, kSynthRate * 0.006f));
        float env = std::exp(-decay * t) * attack * fadeOut;
        out.push_back(std::clamp(s * gain * env, -1.0f, 1.0f));
    }
}
void addNoise(std::vector<float>& out, float seconds, float gain, float decay) {
    int n = std::max(1, static_cast<int>(seconds * kSynthRate));
    uint32_t seed = 0x1234567u;
    for (int i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        float t = static_cast<float>(i) / static_cast<float>(n);
        float noise = static_cast<float>(static_cast<int>(seed >> 8)) / 8388608.0f - 1.0f;
        float attack = std::min(1.0f, static_cast<float>(i) / std::max(1.0f, kSynthRate * 0.002f));
        float fadeOut = std::min(1.0f, static_cast<float>(n - 1 - i) / std::max(1.0f, kSynthRate * 0.005f));
        out.push_back(std::clamp(noise * gain * std::exp(-decay * t) * attack * fadeOut, -1.0f, 1.0f));
    }
}
void addSilence(std::vector<float>& out, float seconds) {
    out.insert(out.end(), static_cast<size_t>(seconds * kSynthRate), 0.0f);
}

std::vector<float> makeSynth(int kind) {
    std::vector<float> out;
    switch (kind) {
        case kAirhorn:
            addTone(out, 440, 0.16f, 0.35f, 2, 0.5f); addTone(out, 554.37f, 0.16f, 0.35f, 2, 0.5f);
            addTone(out, 659.25f, 0.32f, 0.35f, 2, 1.8f); break;
        case kBoom:
            addTone(out, 85, 0.7f, 0.8f, 0, 3.0f, 35); addNoise(out, 0.25f, 0.25f, 8.0f); break;
        case kLaser:
            addTone(out, 1800, 0.28f, 0.5f, 2, 1.5f, 220); break;
        case kDing:
            addTone(out, 1320, 0.55f, 0.45f, 0, 5.0f); addTone(out, 2640, 0.55f, 0.16f, 0, 8.0f); break;
        case kSiren:
            addTone(out, 650, 0.45f, 0.35f, 1, 0.6f, 1200); addTone(out, 1200, 0.45f, 0.35f, 1, 0.6f, 650); break;
        case kSadTrombone:
            for (float f : {392.0f, 369.99f, 349.23f, 329.63f}) addTone(out, f, 0.2f, 0.35f, 2, 1.2f);
            addTone(out, 293.66f, 0.45f, 0.35f, 2, 1.8f, 277.18f); break;
        case kVictory:
            for (float f : {523.25f, 659.25f, 783.99f}) addTone(out, f, 0.13f, 0.35f, 0, 1.2f);
            addTone(out, 1046.5f, 0.4f, 0.35f, 0, 2.5f); break;
        case kCoin:
            addTone(out, 987.77f, 0.09f, 0.4f, 1, 1.5f); addSilence(out, 0.02f); addTone(out, 1318.5f, 0.3f, 0.4f, 1, 3.0f); break;
        case kLevelUp:
            for (float f : {523.25f, 587.33f, 659.25f, 783.99f, 1046.5f}) addTone(out, f, 0.11f, 0.35f, 1, 1.2f); break;
        case kError:
            addTone(out, 220, 0.16f, 0.4f, 1, 0.4f); addTone(out, 164.81f, 0.26f, 0.4f, 1, 0.8f); break;
        case kRobot:
            addTone(out, 330, 0.22f, 0.3f, 1, 0.5f); addTone(out, 440, 0.22f, 0.3f, 1, 0.5f); addTone(out, 330, 0.22f, 0.3f, 1, 0.5f); break;
        case kBassDrop:
            addTone(out, 130, 0.8f, 0.7f, 0, 2.5f, 35); break;
        case kBoing:
            addTone(out, 500, 0.5f, 0.5f, 0, 4.0f, 180); break;
        case kClap:
            for (int i = 0; i < 3; i++) { addNoise(out, 0.045f, 0.5f, 2.0f); addSilence(out, 0.025f); }
            addNoise(out, 0.22f, 0.45f, 8.0f); break;
        case kChime:
            addTone(out, 880, 0.6f, 0.35f, 0, 3.5f); addTone(out, 1318.5f, 0.6f, 0.18f, 0, 5.0f); break;
        case kAlarm:
            for (int i = 0; i < 2; i++) { addTone(out, 880, 0.2f, 0.3f, 1, 0.3f); addTone(out, 660, 0.2f, 0.3f, 1, 0.3f); }
            break;
        case kSciFi:
            addTone(out, 900, 0.12f, 0.35f, 2, 1.0f, 300); addTone(out, 300, 0.25f, 0.3f, 1, 2.0f, 120); break;
        case kSparkle:
            for (float f : {1320.0f, 1661.2f, 1975.5f, 2637.0f}) addTone(out, f, 0.09f, 0.28f, 0, 3.0f); break;
        case kPop:
            addTone(out, 320, 0.11f, 0.6f, 0, 2.0f, 720); addNoise(out, 0.025f, 0.25f, 6.0f); break;
    }
    return out;
}

template <int Kind>
void synthSound(Frame&) {
    static std::vector<float> const samples = makeSynth(Kind);
    game::playPcm("builtin_" + std::to_string(Kind), samples, kSynthRate, kVolumes[volume]);
}
template <int Kind>
Mod synthMod(char const* name) { return {name, Mod::Action, Need::None, synthSound<Kind>, nullptr, nullptr, 0, nullptr, {}, false}; }

void tapSound(Frame& f) {
    static bool touched[2]{};
    static double last[2]{};
    for (bool left : {false, true}) {
        bool now = game::touching(left);
        if (now && !touched[left] && f.time - last[left] > 0.05) { play(custom, left); last[left] = f.time; }
        touched[left] = now;
    }
}
void jumpSound(Frame& f) { if (f.pressed(&game::Input::a)) play(244); }
void gripSound(Frame& f) { if (f.pressed(&game::Input::rightGrab)) play(148); }

// ---- Microphone ----
bool muted = false, stopped = false, showMic = false, hearSelf = false, echoing = false;
Object icon;

// Restarting also starts a stopped microphone, so never do it while muted
void restartMic() { if (game::micRecording().value_or(false)) game::restartMic(); }

std::optional<game::MicQuality> usual;
template <int Rate, int Bits>
void quality(Frame& f) {
    static double last = -10;
    auto now = game::micQuality();
    if (!now || (now->rate == Rate && now->bits == Bits) || (f.time >= last && f.time - last < 2)) return;
    last = f.time;
    if (!usual) usual = now;
    game::setMicQuality({Rate, Bits});
    restartMic();
}
void usualQuality() {
    if (!usual || !game::micQuality()) return;
    game::setMicQuality(*usual);
    restartMic();
    usual.reset();
}

template <bool* Flag>
Mod micFlag(char const* name) {
    return {name, Mod::Toggle, Need::Mic, nullptr, [] { *Flag = true; }, [] { *Flag = false; }, 0, nullptr, {}, false};
}

}  // namespace

Category soundCategory() {
    return {"Sound", {
        spamMod<[] { return 68; }>("Bass Sound Spam [RG]"),
        spamMod<[] { return 18; }>("Metal Sound Spam [RG]"),
        spamMod<[] { return 195; }>("Wolf Sound Spam [RG]"),
        spamMod<[] { return 236; }>("Cat Sound Spam [RG]"),
        spamMod<[] { return 83; }>("Turkey Sound Spam [RG]"),
        spamMod<[] { return 91; }>("Frog Sound Spam [RG]"),
        spamMod<[] { return 191; }>("Bee Sound Spam [RG]"),
        spamMod<alternate<75, 76>>("Squeak Sound Spam [RG]"),
        spamMod<[] { return 336; }>("Okay Sound Spam [RG]"),
        spamMod<[] { return 337; }>("Scream Sound Spam [RG]"),
        spamMod<[] { return 338; }>("Slap Sound Spam [RG]"),
        spamMod<[] { return between(336, 337); }>("Jmancurly Sound Spam [RG]"),
        spamMod<[] { return between(0, kSounds - 1); }>("Random Sound Spam [RG]"),
        spamMod<[] { return 215; }>("High Pitch Sound Spam [RG]"),
        spamMod<[] { return 244; }>("Ding Sound Spam [RG]"),
        spamMod<[] { return std::rand() / 7 % 2 ? between(40, 53) : between(214, 220); }>("Crystal Sound Spam [RG]"),
        spamMod<[] { return between(295, 306); }>("Piano Sound Spam [RG]"),
        spamMod<[] { return 213; }>("Big Crystal Sound Spam [RG]"),
        spamMod<[] { return 248; }>("Pan Sound Spam [RG]"),
        spamMod<[] { return 203; }>("AK-47 Sound Spam [RG]"),
        spamMod<alternate<48, 50>>("Siren Sound Spam [RG]"),
        spamMod<[] { return 148; }>("Tick Sound Spam [RG]"),
        spamMod<[] { return custom; }>("Custom Sound Spam [RG]"),
        spamMod<[] { return between(295, 301); }>("Piano Low Spam [RG]"),
        spamMod<[] { return between(302, 307); }>("Piano High Spam [RG]"),
        spamMod<[] { return between(40, 53); }>("Crystal Melody Spam [RG]"),
        spamMod<[] { return between(214, 220); }>("High Crystal Spam [RG]"),
        spamMod<[] { static int i = 0; constexpr int ids[]{195, 236, 83, 91, 191}; return ids[(i++) % 5]; }>("Animal Sound Spam [RG]"),
        spamMod<[] { static int i = 0; constexpr int ids[]{148, 244, 338, 337}; return ids[(i++) % 4]; }>("Percussion Sound Spam [RG]"),
        spamMod<[] { static int i = 0; constexpr int ids[]{48, 50, 215, 244}; return ids[(i++) % 4]; }>("Tone Sound Spam [RG]"),
        {"Play Random Sound", Mod::Action, Need::Sounds, [](Frame&) { play(between(0, kSounds - 1)); }, nullptr, nullptr, 0, nullptr, {}, false},
        synthMod<kAirhorn>("Airhorn"), synthMod<kBoom>("Boom"), synthMod<kLaser>("Laser"), synthMod<kDing>("Ding"),
        synthMod<kSiren>("Siren"), synthMod<kSadTrombone>("Sad Trombone"), synthMod<kVictory>("Victory"), synthMod<kCoin>("Coin"),
        synthMod<kLevelUp>("Level Up"), synthMod<kError>("Error"), synthMod<kRobot>("Robot"), synthMod<kBassDrop>("Bass Drop"),
        synthMod<kBoing>("Boing"), synthMod<kClap>("Clap"), synthMod<kChime>("Chime"), synthMod<kAlarm>("Alarm"),
        {"Override Tap Sound", Mod::Toggle, Need::Sounds, tapSound, nullptr, nullptr, 0, nullptr, {}, false},
        {"Custom Sound ID", Mod::Choice, Need::Sounds, [](Frame&) { play(custom); }, nullptr, nullptr, 0, &custom, numbers(), false},
        {"Sound ID +10", Mod::Action, Need::Sounds, changeCustom<10>, nullptr, nullptr, 0, nullptr, {}, false},
        {"Sound ID +50", Mod::Action, Need::Sounds, changeCustom<50>, nullptr, nullptr, 0, nullptr, {}, false},
        {"Sound ID -1", Mod::Action, Need::Sounds, changeCustom<-1>, nullptr, nullptr, 0, nullptr, {}, false},
        {"Sound Volume", Mod::Choice, Need::Sounds, nullptr, nullptr, nullptr, 0, &volume, {"Quiet", "Normal", "Loud"}, false},
        {"Low Quality Microphone", Mod::Toggle, Need::Mic, quality<8000, 6000>, nullptr, usualQuality, kQuality, nullptr, {}, false},
        {"High Quality Microphone", Mod::Toggle, Need::Mic, quality<24000, 30000>, nullptr, usualQuality, kQuality, nullptr, {}, false},
        note<295>("Piano F"), note<296>("Piano F#"), note<297>("Piano G"), note<298>("Piano G#"), note<299>("Piano A"),
        note<300>("Piano A#"), note<301>("Piano B"), note<302>("Piano C"), note<303>("Piano C#"), note<304>("Piano D"),
        note<305>("Piano D#"), note<306>("Piano E"), note<307>("Piano High F"),
        spamMod<[] { static int i = 0; constexpr int ids[]{295, 297, 299, 301, 302, 304, 306, 307}; return ids[(i++) % 8]; }>("Piano Scale Spam [RG]"),
        spamMod<[] { static int i = 0; constexpr int ids[]{40, 44, 47, 52, 44, 49}; return ids[(i++) % 6]; }>("Crystal Chord Spam [RG]"),
        spamMod<alternate<244, 148>>("Ding Tick Spam [RG]"),
        {"Jump Sound [A]", Mod::Toggle, Need::Sounds, jumpSound, nullptr, nullptr, 0, nullptr, {}, false},
        {"Grip Sound [RG]", Mod::Toggle, Need::Sounds, gripSound, nullptr, nullptr, 0, nullptr, {}, false},
        synthMod<kSciFi>("Sci-Fi"), synthMod<kSparkle>("Sparkle"), synthMod<kPop>("Pop"),
    }};
}

Category micCategory() {
    return {"Microphone", {
        micFlag<&muted>("Mute Microphone"),
        micFlag<&showMic>("VRChat Mic Indicators [B]"),
        micFlag<&hearSelf>("Microphone Feedback"),
        {"Reload Microphone", Mod::Action, Need::Mic, [](Frame&) { restartMic(); }, nullptr, nullptr, 0, nullptr, {}, false},
        {"Studio Microphone", Mod::Toggle, Need::Mic, quality<48000, 32000>, nullptr, usualQuality, kQuality, nullptr, {}, false},
        {"Podcast Microphone", Mod::Toggle, Need::Mic, quality<44100, 48000>, nullptr, usualQuality, kQuality, nullptr, {}, false},
        {"Unmute Microphone", Mod::Action, Need::Mic, [](Frame&) {
            muted = false;
            stopped = false;
            if (auto rec = game::micRecording(); rec && !*rec) game::setMicRecording(true);
            for (auto& c : categories())
                for (auto& m : c.mods)
                    if (m.name == "Mute Microphone") {
                        if (m.running && m.off) m.off();
                        m.running = m.enabled = false;
                    }
        }, nullptr, nullptr, 0, nullptr, {}, false},
    }, true};
}

void micFrame(Frame& f) {
    if (showMic && f.pressed(&game::Input::b))
        for (auto& c : categories())
            for (auto& m : c.mods)
                if (m.name == "Mute Microphone") { press(m, f); game::playClick(menuSettings.sound, 0.6f); }

    // Only recording is stopped and started. The game's own mute is separate, and must keep working.
    if (auto recording = game::micRecording()) {
        if (muted && *recording) { game::setMicRecording(false); stopped = true; }
        if (!muted && stopped) { game::setMicRecording(true); stopped = false; }
        if (hearSelf || echoing) game::setMicEcho(hearSelf);
        echoing = hearSelf;
    }

    // Always shown while muted, so you can't forget - unless Streamer Mode keeps overlays out of the stream
    if (menuSettings.streamerMode || (!muted && !showMic)) { icon.destroy(); return; }
    static bool shown = false;
    static int shownLanguage = -1;
    if (!icon.alive() || shown != muted || shownLanguage != menuSettings.language) {
        icon.destroy();
        icon = Object::text({0.12f, 0.03f}, muted ? Color{0.95f, 0.15f, 0.15f} : Color{1, 0.5f, 0});
        icon.setText(tr(muted ? "MIC OFF" : "MIC ON"));
        shown = muted;
        shownLanguage = menuSettings.language;
    }
    icon.setPose(f.head * Pose{{0.18f, -0.22f, 0.7f}, {}});
}
