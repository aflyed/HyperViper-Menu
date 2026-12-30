// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "game.hpp"
#include "lang.hpp"
#include "log.hpp"
#include "menu_state.hpp"
#include "rounded.hpp"

#ifdef __ANDROID__
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

using game::Object, game::Shape;

namespace stream {
namespace {

constexpr int kChatPort = 47802;   // PC chat helper, reached with: adb reverse tcp:47802 tcp:47802
constexpr int kLinkPort = 47803;   // launcher StreamService, loopback only
constexpr size_t kKeep = 24, kRows = 5;
constexpr float kCollapsed = 0.07f, kMaxHeight = 0.36f, kPull = 0.24f;

// ---- Chat feed shared with the helper thread ----
std::mutex feedMutex;
std::vector<Message> feed;  // newest last
long long highestId = 0;
std::atomic<bool> onlineFlag{false};

// ---- Helper threads (Android only; on a PC the test hooks fill the feed) ----
std::atomic<bool> chatWanted{false}, linkWanted{false}, linkStop{false};
std::atomic<bool> menuVisibleForLink{false}, chatVisibleForLink{false};
std::mutex threadMutex;
std::thread chatThread, linkThread;
bool linkSentFlag = false;

std::string clean(std::string s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '\t' || c == '\n' || c == '\r') out += ' ';
        else if (c >= 32) out += static_cast<char>(c);
    }
    return out;
}

std::string shorten(std::string const& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) cut--;  // don't split a UTF-8 letter
    return s.substr(0, cut) + "...";
}

void clearFeed() {
    std::lock_guard<std::mutex> lock(feedMutex);
    feed.clear();
    highestId = 0;
}

void appendFeed(std::vector<Message> const& got) {
    std::lock_guard<std::mutex> lock(feedMutex);
    for (auto const& m : got) {
        if (!feed.empty() && m.id <= feed.back().id) continue;
        feed.push_back(m);
        highestId = std::max(highestId, m.id);
    }
    if (feed.size() > kKeep) feed.erase(feed.begin(), feed.end() - static_cast<long>(kKeep));
}

std::vector<Message> latestMessages() {
    std::lock_guard<std::mutex> lock(feedMutex);
    size_t n = std::min(kRows, feed.size());
    return std::vector<Message>(feed.end() - static_cast<long>(n), feed.end());
}

#ifdef __ANDROID__
struct HttpReply { bool ok = false; int status = 0; std::string body; };

HttpReply httpGet(int port, std::string const& path, int timeoutMs) {
    HttpReply out;
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return out;
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return out;
    }
    std::string req = "GET " + path + " HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    size_t sent = 0;
    while (sent < req.size()) {
        ssize_t n = ::send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) { ::close(fd); return out; }
        sent += static_cast<size_t>(n);
    }
    std::string raw;
    char buf[2048];
    for (;;) {
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > (1u << 20)) break;
    }
    ::close(fd);
    if (raw.compare(0, 5, "HTTP/") != 0) return out;
    size_t sp = raw.find(' ');
    if (sp != std::string::npos) out.status = std::atoi(raw.c_str() + sp + 1);
    size_t headEnd = raw.find("\r\n\r\n");
    out.ok = headEnd != std::string::npos && out.status == 200;
    if (headEnd != std::string::npos) out.body = raw.substr(headEnd + 4);
    return out;
}

void chatLoop() {
    long long since = 0;
    while (!linkStop.load()) {
        if (chatWanted.load()) {
            HttpReply r = httpGet(kChatPort, "/chat?since=" + std::to_string(since), 350);
            bool ok = false;
            if (r.ok) {
                std::vector<Message> got;
                long long next = since;
                if (parseFeed(r.body, since, &got, &next)) {
                    ok = true;
                    if (next == 0) {
                        if (since != 0) clearFeed();  // helper restarted: its ids start at 1 again
                        since = 0;
                        appendFeed(got);
                    } else {
                        since = next;
                        appendFeed(got);
                    }
                }
            }
            onlineFlag.store(ok);
        } else {
            onlineFlag.store(false);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(chatWanted.load() ? 350 : 500));
    }
}

void linkLoop() {
    while (!linkStop.load()) {
        if (linkWanted.load()) {
            std::string path = "/menu?open=" + std::to_string(menuVisibleForLink.load() ? 1 : 0) +
                               "&chat=" + std::to_string(chatVisibleForLink.load() ? 1 : 0);
            HttpReply r = httpGet(kLinkPort, path, 120);
            linkSentFlag = r.ok;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(linkWanted.load() ? 80 : 300));
    }
}
#endif

void ensureThreads() {
#ifdef __ANDROID__
    if (linkStop.load()) return;  // stopped (tests never get here on Android)
    std::lock_guard<std::mutex> lock(threadMutex);
    if (!chatThread.joinable()) chatThread = std::thread(chatLoop);
    if (!linkThread.joinable()) linkThread = std::thread(linkLoop);
#endif
}

// ---- Chat overlay UI ----
struct RowView {
    Rounded badge;
    Object logo, logoA, logoB, text;
    bool active = false, tiktok = false;
};

struct ChatOverlay {
    bool built = false, wasVisible = false, noteVisible = false;
    float builtH = -1;
    Rounded bg, header;
    Object title, hint, note;
    RowView rows[kRows];
    std::string contentSig, titleText, hintText, noteText;
    int shownLanguage = -1, titleLang = -1;
} overlay;

float openAmount_ = 0, snapTarget_ = 0, dragStartOpen = 0, dragStartY = 0;
int dragHand = -1;  // 0 = left, 1 = right
bool chatVisibleNow_ = false;

Object makeText() { return Object::text({0.2f, 0.02f}, {1, 1, 1}); }

void buildOverlay() {
    if (overlay.built) return;
    overlay.built = true;
    overlay.bg.build({{0, 0, 0}, {0.012f, 0.60f, kCollapsed}}, 0.024f, 8);
    overlay.header.build({{0, 0, 0}, {0.016f, 0.56f, 0.064f}}, 0.026f);
    overlay.title = makeText();
    overlay.hint = makeText();
    overlay.note = makeText();
    for (auto& r : overlay.rows) {
        r.badge.build({{0, 0.215f, 0}, {0.006f, 0.052f, 0.028f}}, 0.008f);
        r.logo = makeText();
        r.logoA = makeText();
        r.logoB = makeText();
        r.text = makeText();
        r.active = false;
    }
    overlay.builtH = -1;
    overlay.contentSig.clear();
    overlay.shownLanguage = -1;
    overlay.titleLang = -1;
    overlay.titleText.clear();
    overlay.hintText.clear();
    overlay.noteText.clear();
}

void hideOverlay() {
    if (!overlay.built) return;
    overlay.bg.setVisible(false);
    overlay.header.setVisible(false);
    for (auto* o : {&overlay.title, &overlay.hint, &overlay.note}) o->setVisible(false);
    for (auto& r : overlay.rows) {
        r.badge.setVisible(false);
        r.logo.setVisible(false);
        r.logoA.setVisible(false);
        r.logoB.setVisible(false);
        r.text.setVisible(false);
    }
}

void destroyOverlay() {
    if (!overlay.built) return;
    overlay.bg.destroy();
    overlay.header.destroy();
    for (auto* o : {&overlay.title, &overlay.hint, &overlay.note}) o->destroy();
    for (auto& r : overlay.rows) {
        r.badge.destroy();
        r.logo.destroy();
        r.logoA.destroy();
        r.logoB.destroy();
        r.text.destroy();
        r.active = false;
    }
    overlay.built = false;
    overlay.builtH = -1;
    overlay.contentSig.clear();
    overlay.wasVisible = false;
}

void refreshChatContent(bool online) {
    buildOverlay();
    auto shown = latestMessages();
    std::string sig = (online ? "1|" : "0|") + std::to_string(menuSettings.language) + "|";
    for (auto const& m : shown) sig += m.platform + '\x1f' + m.user + '\x1f' + m.text + '\x1e';
    if (sig != overlay.contentSig) {
        overlay.contentSig = sig;
        overlay.noteVisible = shown.empty();
        overlay.note.setText(tr(online ? "Waiting for chat..." : "Chat offline"));
        overlay.note.setColor(online ? Color{0.80f, 0.84f, 0.90f} : Color{1.0f, 0.55f, 0.45f});
        for (size_t i = 0; i < kRows; i++) {
            auto& r = overlay.rows[i];
            r.active = i < shown.size();
            if (!r.active) continue;
            bool tiktok = shown[i].platform == "tiktok";
            r.tiktok = tiktok;
            // YouTube: red badge with white YT. TikTok: dark badge with cyan, pink and white TT (a small note-like glitch logo).
            r.badge.setColor(tiktok ? Color{0.06f, 0.06f, 0.08f} : Color{0.95f, 0.12f, 0.12f});
            r.logo.setText(tiktok ? "TT" : "YT");
            r.logo.setColor({1, 1, 1});
            r.logoA.setText(tiktok ? "TT" : "YT");
            r.logoA.setColor({0.0f, 0.9f, 0.9f});
            r.logoB.setText(tiktok ? "TT" : "YT");
            r.logoB.setColor({1.0f, 0.2f, 0.4f});
            std::string line = shown[i].user.empty() ? shown[i].text : shown[i].user + ": " + shown[i].text;
            r.text.setText(shorten(clean(line), 72));
        }
    }
    overlay.shownLanguage = menuSettings.language;
    if (overlay.titleLang != menuSettings.language) {
        overlay.titleLang = menuSettings.language;
        overlay.titleText = tr("Stream Chat");
        overlay.title.setText(overlay.titleText);
    }
    overlay.title.setColor({1, 1, 1});
}

void placeText(Object& o, Pose const& base, Vec3 at, Vec2 size) {
    o.setSize({size.x, size.y, 0});
    o.setPose(base * Pose{at, menu::kTextRot});
}

void hideChatFrame() {
    if (overlay.wasVisible) {
        hideOverlay();
        overlay.wasVisible = false;
    }
    openAmount_ = snapTarget_ = 0;
    dragHand = -1;
    chatVisibleNow_ = false;
}

void chatFrame(Frame const& f) {
    if (!menuSettings.streamChat) {
        destroyOverlay();
        hideChatFrame();
        return;
    }
    // R3 click, or the right stick pushed fully down if this game build has no click field.
    bool held = f.in.rightStickClick || f.in.rightStick.y < -0.85f;
    if (!held) {
        hideChatFrame();
        return;
    }
    buildOverlay();
    chatVisibleNow_ = true;

    // Floating panel in front of the head, in menu space (+x toward you, +y your left, +z up).
    menu::Spot spot{f.head.pos, yawOf(f.head.rot)};
    Pose base = menu::floating(spot, 0.72f, 0.17f, 0);

    float h = kCollapsed + openAmount_ * (kMaxHeight - kCollapsed);
    float headerZ = h - 0.036f;
    Vec3 handle = base.pos + rotate(base.rot, Vec3{0.085f, 0, headerZ});

    // Grab the header bar with either hand and pull it up (or push it down).
    if (dragHand < 0) {
        for (int hi = 0; hi < 2; hi++) {
            bool left = hi == 0;
            bool grab = left ? f.in.leftGrab : f.in.rightGrab;
            if (!grab) continue;
            Pose hand = left ? f.left : f.right;
            Vec3 tip = hand.pos + rotate(hand.rot, menu::kFingertip);
            if (length(tip - handle) < 0.10f || length(hand.pos - handle) < 0.10f) {
                dragHand = hi;
                dragStartY = hand.pos.y;
                dragStartOpen = openAmount_;
                snapTarget_ = openAmount_;
                break;
            }
        }
    } else {
        bool left = dragHand == 0;
        bool grab = left ? f.in.leftGrab : f.in.rightGrab;
        if (!grab) {
            snapTarget_ = openAmount_ < 0.5f ? 0.0f : 1.0f;  // let go: snaps closed or fully open
            dragHand = -1;
        } else {
            Pose hand = left ? f.left : f.right;
            openAmount_ = std::clamp(dragStartOpen + (hand.pos.y - dragStartY) / kPull, 0.0f, 1.0f);
            snapTarget_ = openAmount_;
        }
    }
    if (dragHand < 0) {
        float speed = std::min(1.0f, f.dt * 14.0f);
        openAmount_ += (snapTarget_ - openAmount_) * speed;
        if (std::fabs(openAmount_ - snapTarget_) < 0.004f) openAmount_ = snapTarget_;
    }

    h = kCollapsed + openAmount_ * (kMaxHeight - kCollapsed);
    headerZ = h - 0.036f;
    if (std::fabs(h - overlay.builtH) > 0.0025f) {
        overlay.bg.build({{0, 0, 0}, {0.012f, 0.60f, h}}, 0.024f, 8);
        overlay.builtH = h;
    }
    bool online = onlineFlag.load();
    refreshChatContent(online);

    std::string hint = openAmount_ < 0.5f ? tr("Pull up") : tr("Pull down");
    if (hint != overlay.hintText) {
        overlay.hintText = hint;
        overlay.hint.setText(hint);
    }
    overlay.hint.setColor({0.82f, 0.86f, 0.95f});

    overlay.bg.setColor({0.07f, 0.09f, 0.14f, 1});
    overlay.header.setColor({0.16f, 0.32f, 0.62f, 1});
    overlay.bg.place(base * Pose{{0, 0, h / 2}, {}}, 1, false);
    overlay.header.place(base * Pose{{0, 0, headerZ}, {}}, 1, false);
    overlay.bg.setVisible(true);
    overlay.header.setVisible(true);
    overlay.title.setVisible(true);
    overlay.hint.setVisible(true);
    placeText(overlay.title, base, {0.075f, 0.085f, headerZ}, {0.30f, 0.030f});
    placeText(overlay.hint, base, {0.075f, -0.155f, headerZ}, {0.22f, 0.026f});

    for (size_t i = 0; i < kRows; i++) {
        auto& r = overlay.rows[i];
        float rowZ = h - 0.098f - 0.046f * static_cast<float>(i);
        bool on = r.active && rowZ > 0.028f;
        r.badge.place(base * Pose{{0, 0, rowZ}, {}}, 1, false);
        r.badge.setVisible(on);
        placeText(r.logo, base, {0.075f, 0.215f, rowZ}, {0.046f, 0.020f});
        placeText(r.logoA, base, {0.078f, 0.217f, rowZ + 0.0012f}, {0.046f, 0.020f});
        placeText(r.logoB, base, {0.078f, 0.213f, rowZ - 0.0012f}, {0.046f, 0.020f});
        r.logo.setVisible(on);
        r.logoA.setVisible(on && r.tiktok);
        r.logoB.setVisible(on && r.tiktok);
        placeText(r.text, base, {0.075f, -0.055f, rowZ}, {0.46f, 0.028f});
        r.text.setVisible(on);
    }
    float noteZ = h - 0.098f;
    placeText(overlay.note, base, {0.075f, 0, noteZ}, {0.50f, 0.028f});
    overlay.note.setVisible(overlay.noteVisible && noteZ > 0.03f);
    overlay.wasVisible = true;
}

// ---- Steam/Meta labels above other players ----
struct PlatformSlot { Object text; std::string shown; };
std::vector<PlatformSlot> platformSlots;

void platformFrame(Frame const& f) {
    if (!menuSettings.playerPlatforms) {
        for (auto& s : platformSlots) s.text.destroy();
        platformSlots.clear();
        return;
    }
    auto players = game::playerPlatforms();
    if (players.size() > 24) players.resize(24);
    for (size_t i = 0; i < players.size(); i++) {
        if (i >= platformSlots.size()) platformSlots.push_back({makeText(), ""});
        auto& slot = platformSlots[i];
        std::string label = players[i].platform.empty() ? "?" : players[i].platform;
        if (label != slot.shown) {
            slot.shown = label;
            slot.text.setText(label);
            if (label == "Steam") slot.text.setColor({0.55f, 0.80f, 1.0f});
            else if (label == "Meta") slot.text.setColor({0.25f, 0.60f, 1.0f});
            else slot.text.setColor({0.85f, 0.85f, 0.85f});
        }
        Vec3 at = players[i].at;
        slot.text.setSize({0.26f, 0.065f, 0});
        slot.text.setPose({at, lookAlong(at - f.head.pos)});
        slot.text.setVisible(true);
    }
    for (size_t i = players.size(); i < platformSlots.size(); i++) platformSlots[i].text.setVisible(false);
}

}  // namespace

bool parseFeed(std::string const& body, long long since, std::vector<Message>* out, long long* next) {
    if (next) *next = since;
    std::string trimmed = body;
    while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r' || trimmed.back() == ' ')) trimmed.pop_back();
    if (trimmed == "#reset") {
        if (next) *next = 0;
        return true;
    }
    size_t pos = 0;
    while (pos <= body.size()) {
        size_t end = body.find('\n', pos);
        std::string line = body.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            std::vector<std::string> f;
            size_t start = 0;
            for (int i = 0; i < 3; i++) {
                size_t t = line.find('\t', start);
                if (t == std::string::npos) break;
                f.push_back(line.substr(start, t - start));
                start = t + 1;
            }
            if (f.size() != 3) return false;  // not a chat feed line
            f.push_back(line.substr(start));
            char* endp = nullptr;
            long long id = std::strtoll(f[0].c_str(), &endp, 10);
            if (!endp || endp == f[0].c_str() || *endp) id = -1;
            if (id > since) {
                Message m;
                m.id = id;
                m.platform = clean(f[1]);
                if (m.platform == "yt") m.platform = "youtube";
                if (m.platform != "youtube" && m.platform != "tiktok") m.platform = "youtube";
                m.user = clean(f[2]);
                m.text = clean(f[3]);
                if (out) out->push_back(m);
                if (next) *next = std::max(*next, id);
            }
        }
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return true;
}

void frame(Frame const& f) {
    chatFrame(f);
    platformFrame(f);
    bool streamer = menuSettings.streamerMode;
    chatWanted.store(menuSettings.streamChat);
    linkWanted.store(streamer);
#ifndef __ANDROID__
    linkSentFlag = streamer;  // no sockets on a PC; this mirrors what the helper thread reports
#endif
    menuVisibleForLink.store(streamer && menuOpen);
    chatVisibleForLink.store(streamer && chatVisibleNow_);
    if (streamer || menuSettings.streamChat) ensureThreads();
}

void stop() {
    linkStop.store(true);
#ifdef __ANDROID__
    std::lock_guard<std::mutex> lock(threadMutex);
    if (chatThread.joinable()) chatThread.join();
    if (linkThread.joinable()) linkThread.join();
#endif
}

void resetForTest() {
    destroyOverlay();
    for (auto& s : platformSlots) s.text.destroy();
    platformSlots.clear();
    openAmount_ = snapTarget_ = 0;
    dragHand = -1;
    chatVisibleNow_ = false;
    overlay.wasVisible = false;
    clearFeed();
    onlineFlag.store(false);
    chatWanted.store(false);
    linkWanted.store(false);
    menuVisibleForLink.store(false);
    chatVisibleForLink.store(false);
    linkSentFlag = false;
}

void injectMessage(std::string const& platform, std::string const& user, std::string const& text) {
    std::lock_guard<std::mutex> lock(feedMutex);
    Message m;
    m.id = ++highestId;
    m.platform = platform == "tiktok" ? "tiktok" : "youtube";
    m.user = clean(user);
    m.text = clean(text);
    feed.push_back(m);
    if (feed.size() > kKeep) feed.erase(feed.begin(), feed.end() - static_cast<long>(kKeep));
    onlineFlag.store(true);
}

void setChatOnlineForTest(bool online) { onlineFlag.store(online); }

std::vector<Message> messagesForTest() {
    std::lock_guard<std::mutex> lock(feedMutex);
    return feed;
}

bool chatShown() { return chatVisibleNow_; }
float openAmount() { return openAmount_; }

void setLinkStateForTest(bool streamerMode, bool menuOpen, bool chatVisible) {
    linkWanted.store(streamerMode);
    menuVisibleForLink.store(streamerMode && menuOpen);
    chatVisibleForLink.store(streamerMode && chatVisible);
    linkSentFlag = streamerMode;
}

bool linkedMenuOpenForTest() { return menuVisibleForLink.load(); }
bool linkSentForTest() { return linkSentFlag; }

}  // namespace stream
