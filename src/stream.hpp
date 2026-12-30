// SPDX-License-Identifier: GPL-3.0-or-later
// Streamer Mode helpers that are not mods: the localhost link to the launcher, the Stream Chat
// overlay (right stick click = R3) and the Steam/Meta labels above other players.
#pragma once
#include <string>
#include <vector>

#include "math.hpp"
#include "mods.hpp"

namespace stream {

struct Message {
    long long id = 0;
    std::string platform;  // "youtube" or "tiktok"
    std::string user, text;
};

// Called once per frame before mods tick, so it also works in public lobbies when mods are locked.
void frame(Frame const& f);
void stop();  // joins the helper threads (normal game exit does not need it)

// The chat helper on the PC answers GET /chat?since=N on 127.0.0.1:47802 with
//   id<TAB>platform<TAB>user<TAB>text
// lines, or "#reset" after the helper was restarted. Pure, so it can be tested on a PC.
// Returns false when the reply is not a chat feed. `next` is the highest id seen, or 0 for "#reset".
bool parseFeed(std::string const& body, long long since, std::vector<Message>* out, long long* next);

// State for tests (no sockets on a PC).
void resetForTest();
void injectMessage(std::string const& platform, std::string const& user, std::string const& text);
void setChatOnlineForTest(bool online);
std::vector<Message> messagesForTest();
bool chatShown();       // the chat box is visible (R3 held and Stream Chat on)
float openAmount();     // 0 = collapsed, 1 = pulled open
// What the launcher was last told: menu open, chat overlay open.
void setLinkStateForTest(bool streamerMode, bool menuOpen, bool chatVisible);
bool linkedMenuOpenForTest();
bool linkSentForTest();

}  // namespace stream
