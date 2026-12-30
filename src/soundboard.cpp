// SPDX-License-Identifier: GPL-3.0-or-later
#include "soundboard.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "game.hpp"
#include "log.hpp"

#ifdef __ANDROID__
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

using game::Need;

namespace soundboard {
namespace {

constexpr int kPort = 47805;  // launcher SoundServer, loopback only
constexpr float kVolumes[]{0.25f, 0.6f, 1.0f};
constexpr int kVolumeDefault = 1;
constexpr size_t kMaxPcmBytes = 6u * 1024u * 1024u;  // about 60 seconds at 44 kHz mono

int selected = 0, volume = kVolumeDefault;
// The sound picked before the last restart, kept until the launcher list arrives.
std::string pendingName;
// The picker is always in the Sound tab. Until the launcher sends sounds it shows two hints,
// so pressing it still does something (moves to the second hint).
std::vector<std::string> optionStore{"No sounds imported", "No sounds imported (keep launcher open)"};
std::vector<char const*> optionPointers() {
    std::vector<char const*> out;
    for (auto& s : optionStore) out.push_back(s.c_str());
    return out;
}

std::mutex mutex;
std::vector<Item> items;
bool listDirty = false;
std::string requestedId;
std::string readyKey;
std::vector<float> readySamples;
int readyRate = 0;
std::atomic<bool> started{false}, stopWorker{false}, refreshWanted{false};
std::thread worker;

void requestPlay(int index);

void applyItemsLocked() {
    optionStore.clear();
    if (items.empty()) {
        optionStore = {"No sounds imported", "No sounds imported (keep launcher open)"};
        selected = 0;
    } else {
        for (auto& i : items) optionStore.push_back(i.name.empty() ? i.id : i.name);
        if (!pendingName.empty()) {
            for (size_t i = 0; i < items.size(); i++) {
                std::string const& name = items[i].name.empty() ? items[i].id : items[i].name;
                if (name == pendingName) {
                    selected = static_cast<int>(i);
                    break;
                }
            }
            // If the saved sound is gone, keep what the picker shows now, so the file and the
            // picker cannot disagree.
            pendingName.clear();
        }
        selected = std::clamp(selected, 0, static_cast<int>(items.size()) - 1);
    }
    // Update the picker in place. It stays the same Mod object, so open about pages and
    // menu pointers never dangle when the sound list changes.
    for (auto& c : categories())
        for (auto& m : c.mods)
            if (m.name == "Soundboard Sound") {
                m.options = optionPointers();
                *m.value = selected;
            }
    listDirty = false;
}

std::string choiceName() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!pendingName.empty()) return pendingName;
    if (selected < 0 || selected >= static_cast<int>(optionStore.size())) return "";
    return optionStore[static_cast<size_t>(selected)];
}

void restoreChoice(std::string const& name) {
    if (name.empty()) return;
    std::lock_guard<std::mutex> lock(mutex);
    pendingName = name;
    if (!items.empty()) applyItemsLocked();
}

void requestPlay(int index) {
    std::lock_guard<std::mutex> lock(mutex);
    pendingName.clear();
    if (index < 0 || index >= static_cast<int>(items.size())) {
        requestedId.clear();
        return;
    }
    requestedId = items[static_cast<size_t>(index)].id;
    refreshWanted = true;
}

bool sameItems(std::vector<Item> const& a, std::vector<Item> const& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i].id != b[i].id || a[i].name != b[i].name || a[i].rate != b[i].rate) return false;
    return true;
}

#ifdef __ANDROID__
bool httpGet(int port, std::string const& path, int timeoutMs, std::string& body, size_t limit) {
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return false;
    }
    std::string req = "GET " + path + " HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    size_t sent = 0;
    while (sent < req.size()) {
        ssize_t n = ::send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) { ::close(fd); return false; }
        sent += static_cast<size_t>(n);
    }
    std::string raw;
    char buf[4096];
    for (;;) {
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > limit + 4096) break;
    }
    ::close(fd);
    if (raw.compare(0, 5, "HTTP/") != 0) return false;
    size_t sp = raw.find(' ');
    if (sp == std::string::npos || std::atoi(raw.c_str() + sp + 1) != 200) return false;
    size_t headEnd = raw.find("\r\n\r\n");
    if (headEnd == std::string::npos) return false;
    body = raw.substr(headEnd + 4);
    if (body.size() > limit) body.resize(limit);
    return true;
}

void work() {
    int ticks = 0;
    while (!stopWorker) {
        std::string id;
        bool wantList = refreshWanted.exchange(false) || ticks % 20 == 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            id = requestedId;
            if (!id.empty()) requestedId.clear();
        }
        if (wantList) {
            std::string body;
            if (httpGet(kPort, "/list", 400, body, 64 * 1024)) {
                auto got = parseList(body);
                std::lock_guard<std::mutex> lock(mutex);
                if (!sameItems(got, items)) {
                    items = std::move(got);
                    listDirty = true;
                }
            }
        }
        if (!id.empty()) {
            std::string body, name;
            int rate = 44100;
            {
                std::lock_guard<std::mutex> lock(mutex);
                for (auto& i : items)
                    if (i.id == id) { name = i.name; rate = i.rate; break; }
            }
            size_t cap = std::min(kMaxPcmBytes, static_cast<size_t>(std::max(1, rate)) * 2u * 60u);
            if (httpGet(kPort, "/sound/" + id, 2500, body, cap)) {
                auto samples = decodePcm(body);
                if (!samples.empty()) {
                    std::lock_guard<std::mutex> lock(mutex);
                    readyKey = id + "_" + std::to_string(rate);
                    readySamples = std::move(samples);
                    readyRate = rate;
                }
            }
        }
        ticks++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}
#endif

}  // namespace

std::vector<Item> parseList(std::string const& text) {
    std::vector<Item> out;
    size_t at = 0;
    while (at < text.size() && out.size() < 64) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        size_t t3 = t2 == std::string::npos ? std::string::npos : line.find('\t', t2 + 1);
        if (t2 == std::string::npos || t3 == std::string::npos) continue;
        Item item;
        item.id = line.substr(0, t1);
        item.name = line.substr(t1 + 1, t2 - t1 - 1);
        item.rate = std::atoi(line.substr(t2 + 1, t3 - t2 - 1).c_str());
        if (item.id.empty() || item.rate < 4000 || item.rate > 192000) continue;
        if (item.name.empty()) item.name = item.id;
        // Keep names menu-safe: no control characters, no tabs inside menu labels.
        for (auto& ch : item.name)
            if (static_cast<unsigned char>(ch) < 32) ch = ' ';
        if (item.name.size() > 28) {  // cut on a UTF-8 letter boundary, then add a dot
            size_t cut = 27;
            while (cut > 0 && (static_cast<unsigned char>(item.name[cut]) & 0xC0) == 0x80) cut--;
            item.name = item.name.substr(0, cut) + ".";
        }
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<float> decodePcm(std::string const& bytes) {
    size_t count = bytes.size() / 2;
    std::vector<float> out(count);
    for (size_t i = 0; i < count; i++) {
        auto lo = static_cast<unsigned char>(bytes[i * 2]);
        auto hi = static_cast<unsigned char>(bytes[i * 2 + 1]);
        auto v = static_cast<int16_t>(static_cast<uint16_t>(lo) | (static_cast<uint16_t>(hi) << 8));
        out[i] = static_cast<float>(v) / 32768.0f;
    }
    return out;
}

Category soundboardCategory() {
    return {"Soundboard", {
        {"Soundboard Sound", Mod::Choice, Need::Sounds, [](Frame&) { requestPlay(selected); }, nullptr, nullptr, 0, &selected, optionPointers(), false, false, choiceName, restoreChoice},
        {"Play Selected Sound", Mod::Action, Need::Sounds, [](Frame&) { requestPlay(selected); }, nullptr, nullptr, 0, nullptr, {}, false},
        {"Soundboard Volume", Mod::Choice, Need::Sounds, nullptr, nullptr, nullptr, 0, &volume, {"Quiet", "Normal", "Loud"}, false},
        {"Stop All Sounds", Mod::Action, Need::Sounds, [](Frame&) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                requestedId.clear();
                readySamples.clear();
                readyKey.clear();
            }
            game::stopPcm();
        }, nullptr, nullptr, 0, nullptr, {}, false},
        {"Refresh Soundboard List", Mod::Action, Need::Sounds, [](Frame&) { refreshWanted = true; }, nullptr, nullptr, 0, nullptr, {}, false},
    }};
}

void tick(Frame&) {
#ifdef __ANDROID__
    if (!started.exchange(true)) {
        stopWorker = false;
        refreshWanted = true;
        worker = std::thread(work);
    }
#endif
    std::string key;
    std::vector<float> samples;
    int rate = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (listDirty) applyItemsLocked();
        if (!readySamples.empty()) {
            key = readyKey;
            samples = std::move(readySamples);
            rate = readyRate;
            readyKey.clear();
            readySamples.clear();
            readyRate = 0;
        }
    }
    if (!samples.empty() && rate > 0) game::playPcm(key, samples, rate, kVolumes[std::clamp(volume, 0, 2)]);
}

void stopAll() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        requestedId.clear();
        readySamples.clear();
        readyKey.clear();
    }
    game::stopPcm();
}

void resetForTest() {
    std::lock_guard<std::mutex> lock(mutex);
    items.clear();
    requestedId.clear();
    readySamples.clear();
    readyKey.clear();
    listDirty = true;
    selected = 0;
    volume = kVolumeDefault;
    pendingName.clear();
    applyItemsLocked();
}

void setItemsForTest(std::vector<Item> list) {
    std::lock_guard<std::mutex> lock(mutex);
    items = std::move(list);
    listDirty = true;
}

void injectReadyForTest(std::string const& key, std::vector<float> samples, int rate) {
    std::lock_guard<std::mutex> lock(mutex);
    readyKey = key;
    readySamples = std::move(samples);
    readyRate = rate;
}

}  // namespace soundboard
