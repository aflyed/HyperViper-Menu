# HyperViper Root Menu

A Gorilla Tag mod menu and launcher for **rooted Meta Quest 2, 3 and 3S** headsets, based on
HyperViper Menu and **ii's Stupid Menu**. It has 16 categories, **554 mods and settings**, saved
settings, an on-screen list of enabled mods, 32 themes and 5 menu designs, a floating ImGui window, a
search with a keyboard, and **three languages: English, Deutsch and Español**.

This build adds:

- **100 new mods** (554 total): Fly 6, Speed 12, Rig 8, Gravity 6, Platforms 5, Teleport 8,
  Tag 3, Build 8, Effects 8, World 8, Movement 10, Sound 8, Microphone 3, Info Display 4 and
  Performance 3. Every new mod has help text in English, Deutsch and Español.
- **Tag Gun**: picks its target like Auto Tag picks nearby players (nearest to the aim line, no
  wall check) and writes what it sees to the headset log: `tag gun aim:` every 2 s while you aim,
  `tag gun click:` on every trigger pull and `tag gun: trigger without grip` when right grip is
  not held. The cause of "Tag Gun does nothing" in the live game is not confirmed yet; the log
  shows where it stops. See "Tag tools" below.
- **Tag Self** in **Tag**: press it to make yourself It (or infected) right away. Works as host
  (master client), like the other direct Tag mods. See "Tag tools" below.
- **Info ESP** in **Effects**: draws the platform (**Steam** or **Meta**) and the current FPS of every
  other player above their head, also through walls. See "Info ESP" below.
- **Tag mods as host**: as **host (master client)**, **Tag Gun [RG + RT]**, **Tag Blast [RT]** and
  **Auto Tag [Near]** tag directly through the game's tag manager (`GorillaTagManager`), without
  being It and up to 24 m. **Tag Self** uses the same direct state change to make you It or
  infected. In every other case they use `GameMode.ReportTag` as before (It only, 6 m, and no self
  tags). See "Tag tools" below.
- **New default menu theme**: a deeper violet-to-indigo gradient, a soft accent glow under the
  title, a clearer edge and a page number in the accent color. All 32 themes and 5 menu designs
  still work.
- **More saving**: **Save Spot 1 / 2 / 3** positions are written to the settings file with their
  map and survive a game restart; **Go to Spot** only works on that map. The **Soundboard Sound**
  picker remembers the selected sound by name, even when the launcher list arrives after the menu
  loaded. Invalid saved choices no longer break saving.
- **New mods**: **Ball Cannon [RG + RT]** and **Fireworks [RT]** shoot bouncy physics balls, and
  **Companion Cube** floats beside you. All three are visual only: other players do not see them.
- **Illegal Mode**, a button above **Disconnect** in the hand menu and in the ImGui top bar, with a
  ban warning that has to be confirmed first. See "Illegal Mode and the ban warning" below.
- **3 languages**: **Menu Settings** > **Language** switches the whole menu, every mod name and
  option, and every help text between **English**, **Deutsch** and **Español**.
- **Streamer Mode**: no menu overlays in the stream; the launcher keeps the last clean game frame
  in the stream while the menu is open. The launcher has a new **Stream** tab for direct RTMP
  streaming to **TikTok**, **YouTube**, or a **PC/localhost relay**. See "Streamer Mode, Stream Chat
  and player platforms" below.
- **Stream Chat [R3]**: a rounded chat box in front of you, visible only while the right stick is
  clicked (**R3**) and pulled open with your hand. Messages show a YouTube or TikTok badge and come
  from the PC helper `streamer/hypervipers_stream_chat.py` over localhost.
- **Player Platforms**: a small **S/M** icon above **Illegal Mode** (and a switch in Menu Settings)
  that shows **Steam** or **Meta** (or **?**) above every other player.
- A **Tag** category with **Tag Gun [RG + RT]**, **Tag Blast [RT]**, **Auto Tag [Near]** and
  **Tag Self**, now available in public lobbies too. As host (master client) they tag directly
  (24 m), otherwise the game still checks whether you are It (6 m).
- Two speed mods in **Speed**: **Speed Boost Gun [RG + RT]** and **Momentum Boost [A]**. The
  existing **Speed Boost** and **Grip Speed Boost [RG]** share **Boost Strength** with the new gun.
- **Info ESP**, **Bone ESP**, **Player Tracers**, **Player Box ESP**, **Rainbow ESP**, **ESP Color** and **ESP Thickness** in **Effects**.
- **Spider Swing [RT]** and **Spider Swing [LT]** with physics rope webs, plus **Spider Swing Power** in **Movement**.
- Better and worse graphics: **Potato Graphics** and **Ultra Graphics** in **Performance**, and **Narrow / Wide / Ultra Wide FOV** in **Effects**.
- **Soundboard**: import MP3 files in the launcher **Sounds** tab, then play them from the **Sound** tab in the game (`Soundboard Sound`, `Play Selected Sound`, `Soundboard Volume`, `Stop All Sounds`, `Refresh Soundboard List`).
- **32 themes** (Sunset, Ice, Gold, Cyberpunk, Mint, Lavender, Mono Light, Crimson, Volcano, Emerald, Aqua, Sky, Candy, Rose Gold, Peach, Amethyst, Galaxy, Matrix, Vaporwave, Coffee, Steel, Snow, Noir and the original nine) and **Menu Design** (Gradient, Flat, Glass, Neon, Mono).
- **More sounds**: 16 built-in menu sounds (Airhorn, Boom, Laser, Ding, Siren, Sad Trombone, Victory, Coin, Level Up, Error, Robot, Bass Drop, Boing, Clap, Chime, Alarm), 7 more game sound spams, and **Play Random Sound**.
- A **Gorilla Tag** card in the launcher that shows whether the game is installed and can install a
  Gorilla Tag APK you provide, then launch the game with the menu loaded.
- Linux build fixes and offline defaults for this self-contained APK.

> **Read this first**
> - **Root is required** (Magisk, KernelSU or another `su` that grants root to the launcher).
> - **Not tested on a real headset.** The C++ menu compiles for arm64-v8a and passes its simulated
>   tests. The launcher builds and signs. Root, Frida injection, installing Gorilla Tag and the tag
>   tools in the live game were not run in the build environment.
> - **The Gorilla Tag APK is not included.** The installer only installs an APK that you already own
>   and choose on the headset.
> - **The tag tools are a best-effort port.** They call the game's own tag API; the server still
>   decides whether a tag counts. See "Tag tools" below.
> - Modding can still get your account banned. Use it only where the rules allow it.

## Tag tools

The **Tag** category holds four tools. As **host (master client)** they change the tag state
directly through the game's tag manager (`GorillaTagManager`): no It check, up to 24 m. In every
other lobby Tag Gun, Tag Blast and Auto Tag only work while you are tagged (**It**) and ask the
game's own tag API to report a tag, up to 6 m; **Tag Self** does nothing there, because the game
refuses self tags. Unlike the other mods, they are available in public lobbies too, without
Illegal Mode.

- **Tag Gun [RG + RT]**: hold **right grip** to aim at another monkey. A dot and a dotted line
  always show your aim point while you hold right grip, even when no monkey is in front of you. If
  the aim line is near another monkey, the dot moves to it. Pull **right trigger** to tag the
  monkey nearest your aim, up to 6 m away (24 m as host). The dot and line are **green** when you
  are It (or host) and the target is in range, **orange** otherwise. The **Gripless Guns**,
  **Triggerless Guns**, **Swap Gun Hand** and **Smooth Gun Pointer** settings apply as for the
  other guns.
- **Tag Blast [RT]**: pull **right trigger** to tag every other monkey within 6 m of you (24 m as
  host) at once. You do not need to aim.
- **Auto Tag [Near]**: tags every other monkey within 6 m (24 m as host) automatically, once every
  0.8 seconds. Switch it off to stop.
- **Tag Self**: press it to make yourself It (or infected) right away. It is a button, not a
  switch: press it again after the next round starts. It works as **host (master client)**, the
  same direct way as the other Tag tools. In other lobbies the game refuses tags from a player
  who is not It (or infected), so nothing happens.

How the tag tools work in this build:

- At startup the menu looks for the two real static methods of `GorillaGameModes.GameMode`:
  `ReportTag(NetPlayer)` (returns void) and `LocalIsTagged(NetPlayer)` (returns bool). It checks
  the class name, the parameter types, the return type and the static flag before it accepts a
  method. If the class moved, it accepts the same exact static signature on another class. It
  does not call other guessed methods and does not call instance methods on guessed game mode
  objects: that could pass the wrong object and crash the game.
- As **host (master client)** the menu changes the tag state directly instead, the same way the
  game's host does: `GorillaTagManager.AddInfectedPlayer(NetPlayer)` (or `ChangeCurrentIt` in
  "It" mode), with the `isCurrentlyTag`, `currentIt` and `currentInfected` fields. Each method is
  accepted only with the right parameter types, void return and instance flag. The game then syncs
  the new state to the other players itself. This needs no It state and reaches 24 m. If direct
  tagging is not available, the host falls back to `ReportTag`.
- `ReportTag` sends the game's own `RPC_ReportTag` through `GameModeSerializer`. The master
  client then runs the normal tag check (It state, 6 m range, cooldown). If the game rejects a
  tag, nothing changes.
- The rig list comes from the rig cache (`GetAllRigs`-style methods or a rig list field). Every
  entry is checked to be a live `VRRig` before use. If the cache is missing or renamed, the menu
  asks Unity for all live `VRRig` objects with `FindObjectsOfType` / `FindObjectsByType` instead.
- The rig owner is read from `VRRig.Creator` (or the `creator` field) and must be a real
  `NetPlayer`. The local player and players who are not in the room are skipped.
- Tag Gun picks the non-local `VRRig` nearest the aim line (chest height, with a small aim
  tolerance), up to 6 m (24 m as host). It does not cast a physics ray to look for walls: a wall
  or prop between you and the player no longer hides the target. (The ray used the player's
  movement layers and only hit map geometry, so it was not the confirmed cause of the live
  problem.) Tag Blast, Auto Tag and Tag Self do not check walls either; the game/server still
  validates every tag. Tag Blast and Auto Tag tag every other valid rig whose root is within 6 m
  of you (24 m as host).
- Tag Gun logs what it sees to the headset log. `tag gun aim: target=... others=... cone=...
  best=(along=... across=... limit=...) nearest=(dist=... along=... across=...) wall=... ready=...
  host=...` appears once every 2 seconds while you hold right grip. `nearest` is the other player
  closest to your hand: `along` is how far that player is along your aim ray (negative means
  behind you) and `across` is the distance from the ray. `best` is the player the gun picked, if
  any. `tag gun click: ready=... found=... report=... reach=... host=... direct=...` appears on
  every trigger pull. `tag gun: trigger without grip ...` means right trigger was pulled without
  holding right grip.
- Tag Self calls `GorillaTagManager.AddInfectedPlayer(localPlayer)` (or `ChangeCurrentIt` in "It"
  mode) as host, with the same checks as the other direct tags. It logs
  `tag self: host=1 mgr=1 direct=1 local=1 -> 1` when it runs.
- Outside the host path they report a tag only within 6 m and only when `LocalIsTagged` says you
  are It. If no `LocalIsTagged` method exists, the mod still tries and the game/server decides.

Limits:

- The tag API was not tested in a live Gorilla Tag build in this environment. If the Tag mods
  show **Not in this version of the game**, the footer of the Tag page reads `Tag API: ...`. It
  starts with `host=1/0` (you are master client), `mgr=1/0` (the active game mode is a
  `GorillaTagManager`) and `it=1/0` (you are It), then what the probe found (`rig`, `cache`,
  `list`, `finder`, `creator`, `report`, `local`, `netplayer`, `master`, `direct`). The footer
  also shows this line as host whenever you cannot tag. `report=0` means
  `GameMode.ReportTag(NetPlayer)` was not found; `direct=0` means the host path
  (`GorillaTagManager`) was not found. The mods stay off instead of risking a crash.
- **The host direct-tag path is new and untested in Gorilla Tag.** It compiles and passes the PC
  tests, but no live game was available here. If tagging as host does nothing, stay host in a
  private lobby and check the Tag page footer: it should show `host=1 mgr=1 ... direct=1`.
- **Tag Self works only as host.** `ReportTag` is refused by the master client for self tags
  (you must be It, or infected, to tag someone), and `AddInfectedPlayer` / `ChangeCurrentIt` only
  do anything on the master client. As host alone in an Infection round, Tag Self infects the last
  player who is not infected, so the game's own rule ends the round and starts a new one. It was
  not run in a live game.
- **The Tag Gun problem is not confirmed fixed.** v1.0.6 removed its wall raycast and the extra
  range check; v1.0.7 adds the `tag gun` log lines. The PC tests cover the mod and its aim/dot
  behavior, but the live target scan cannot be replayed here. If Tag Gun still does nothing, send
  the `tag gun aim:` and `tag gun click:` lines from the headset log.
- A game update can still change how tagging works in a way the exact signature check cannot
  follow.
- They are not instant-tag: they do not teleport your rig onto the target. Out-of-range targets do
  not work.
- They stay available in public lobbies without Illegal Mode. On the Tag page (and in the Enabled
  tab while a Tag mod is on) the status reads **Tag mode: public lobby** instead of LOCKED, and the
  enabled-mods list still shows running Tag mods. **Other** mods are still locked in public and
  unknown lobbies unless **Illegal Mode** is on. Using tag mods in a public lobby is still cheating
  and can get the account banned.
- Tag Blast and Auto Tag can report several tags in one frame. The server can reject any of them.
- The aim tolerance of Tag Gun is deliberately generous but not magic. Check the dot on your target.
- **Not run in Gorilla Tag.** Treat the first try as a test.

## Info ESP

**Info ESP** is in **Effects**, directly under **Player Box ESP**. It shows a label above every
other player with their platform and their frame rate, for example `Steam  72 FPS` or
`Meta  45 FPS`. The labels face you and draw over walls, so you can read them through walls. The
color shows the platform: light blue for **Steam**, blue for **Meta**, grey for **?**.

- **Platform**: read from the player's `NetPlayer`, the same way as **Player Platforms**.
- **FPS**: read from the stats the game syncs for every player,
  `RigContainer.PlayerStats.FPS` (the FPS the player's headset measured). If a player's game
  does not sync it, the label shows `?` instead of a number. `VRRig.fps` is used as a fallback.
- **Through walls**: the labels use the same UI triangles as the ImGui Menu, with depth testing
  turned off (`unity_GUIZTestMode` = Always on the game's `UI/Default` shader). If a game build
  has no `UI/Default` shader, the labels still show, but walls can hide them.
- Like the other ESP mods it needs **Players** and the game's UI panel, and it is locked in public
  lobbies unless **Illegal Mode** is on. Only you see the labels.
- **Not run in Gorilla Tag.** The PC tests check the labels (text, glyphs, positions) and draw
  them; the real shader and the synced FPS values were not checked in a live game. The headset
  log shows what it found: `world labels: shader=UI/Default SetInt=1 -> over walls=1` and
  `player fps: container=1 stats=1 fpsField=1 System.Int16 rigfps=1 -> 72`.

## New speed mods

- **Speed Boost**, **Grip Speed Boost [RG]** and **Boost Strength** are still in **Speed**.
  **Boost Strength** now also sets the power of the Speed Boost Gun.
- **Speed Boost Gun [RG + RT]**: aims like the other guns. Each trigger pull launches you along
  the direction your hand points. **Boost Strength** picks Light, Normal, Strong or Insane
  (about 16.5 to 35 m/s, plus a small lift). You can fire it even when aiming at the sky.
- **Momentum Boost [A]**: each press of **A** adds half of your current speed again, up to 35 m/s.
  Hold **A** does not repeat; release and press again.

## Illegal Mode and the ban warning

**Illegal Mode** is the button directly above **Disconnect** in the hand menu, and the button to the
left of **Disconnect** in the ImGui menu. It lets the selected mods run in **public lobbies**,
where they are normally locked.

This is cheating and can get your account banned. The first press does **not** turn it on: it opens
a **ban warning** page that says so, both in the hand menu and in the ImGui menu. From there you can
confirm in one of these ways:

- Press **Illegal Mode** again (it reads **Confirm Illegal** on the warning page), or
- press **Enable anyway** in the last row of the hand menu (in the ImGui warning page it is the only
  row under the text).

Press **Return** / **Back** or **Disconnect** to cancel; in the ImGui menu another tab also cancels.
Once on, the button reads
**Illegal: ON**, the status turns red (**ILLEGAL MODE: ON - BAN RISK**), and the saved mods that were
paused start again right away. Press it once to turn it off: mods pause at once and the saved
selection stays. **Illegal Mode is never saved**, so every start is locked again by default. It also
never unlocks the menu in a public lobby before you confirm the warning.

## Streamer Mode, Stream Chat and player platforms

All three switches are in **Menu Settings** (search for `stream` or `platform`). They also work in
public lobbies while the other mods are locked.

### Streamer Mode

- Switch **Streamer Mode** on before streaming. The enabled-mods list, the Info Display overlays and
the microphone indicator are hidden, and the menu tells the launcher whether the menu is open.
- The launcher's **Stream** tab runs a foreground screen-capture service. It captures the headset
  screen with MediaProjection, encodes H.264 with MediaCodec and sends it to RTMP or RTMPS. The
  native menu reports its open state to the service on `127.0.0.1:47803`; while the menu is open,
  the service keeps drawing the last clean game frame into the encoder instead of the menu frames.
- The stream stays video-only; the launcher does not capture audio.
- In the launcher **Stream** tab pick **TikTok**, **YouTube** or **PC / Localhost**, paste the RTMP
  URL and stream key from TikTok LIVE Studio / YouTube Studio, then press **Start Stream** and accept
the screen-capture prompt. TikTok ingest URLs differ by region, so the URL field is editable.
- **PC / Localhost** pushes to `rtmp://127.0.0.1:1935/live/hyperviper`. To forward that to YouTube
  from a PC, connect the headset with `adb reverse tcp:1935 tcp:1935` and run on the PC:
  `python streamer/hypervipers_stream_chat.py --relay --youtube-stream-key KEY` (needs `ffmpeg`).
  The helper listens on port 1935 with stream name `hyperviper` and forwards to
  `rtmp://a.rtmp.youtube.com/live2/KEY`.
- **Stream Chat** is not masked: viewers can see the chat box when you hold R3.

### Stream Chat [R3]

- Hold **R3** (click the right stick). If the game build has no stick-click field, pushing the right
  stick fully down counts as R3. The box appears collapsed in front of you; messages are hidden.
- Grab the top bar with either hand (grip) and pull it **up** to open the box; push it down or let
  it snap to close it. Let go of **R3** to hide the box; the next time it starts collapsed again.
- Each message shows a **YT** badge (red) or **TT** badge (dark with cyan/pink glitch letters like
  the TikTok note), then `user: message`. The box shows the latest five messages and scrolls by
  itself as new ones arrive.
- The PC helper serves chat on `127.0.0.1:47802`. Connect it with
  `adb reverse tcp:47802 tcp:47802` and run one of:
  - `python streamer/hypervipers_stream_chat.py --demo` (offline demo messages, no keys)
  - `python streamer/hypervipers_stream_chat.py --youtube-api-key KEY --video-id VIDEO_ID` (YouTube
    Data API v3; needs `liveChatId` or `--video-id`, or `--broadcast-id`)
  - `python streamer/hypervipers_stream_chat.py --tiktok-user NAME` (needs `pip install TikTokLive`;
    this uses the unofficial TikTokLive client and can break when TikTok changes)
- If the helper is not running, the opened box shows **Chat offline**. The helper returns
  `id<TAB>platform<TAB>user<TAB>text` lines and `#reset` after a restart; the parser, reset and
  offline state are covered by the host tests.

### Player Platforms

- Press the small **S/M** icon in the hand menu above **Illegal Mode**, or switch **Player Platforms**
in Menu Settings. The icon and setting toggle the same switch.
- While on, **Steam**, **Meta** or **?** floats above every other player. The labels follow the
  players in your view.
- Detection is best-effort: the mod tries common platform/account getter names on each player's
  `NetPlayer` object, reads string results directly and converts boxed enums with `ToString()`.
  Current Gorilla Tag metadata could not be checked here, so an unknown getter name shows **?**
  instead of guessing wrong.

## Languages

The menu has three languages. **Menu Settings** > **Language** cycles through **English**,
**Deutsch** and **Español**; the rows change immediately, and the choice is saved with the other
settings and reloaded on the next start. The default is English.

The whole menu follows the choice: categories, mod names, choice values (the language names
"English", "Deutsch" and "Español" themselves stay in their own language), the **Enabled** list, the
HUD overlays, compass and microphone indicators, lobby status, the Illegal Mode button and the ban
warning, about pages, the search box, the on-screen keyboard buttons on the search page, and the
Stream Chat box labels (title, pull hint, offline note).

- Search works with both the translated name and the English name, without worrying about capitals
  or accents (ß, umlauts, ñ and so on) — for example `tagpistole`, `pistola tag` and `tag gun` all
  find the Tag Gun.
- Settings and mods are still saved under their English names and IDs, so an existing
  `hyperviper-menu.txt` stays valid and switching languages does not reset anything.
- The translations are in `src/lang_table.inc`. Mod names, categories, options and help texts were
  translated by hand for this build (see "Honest limitations" for the proofreading caveat).
- The launcher itself stays in English; it notes the Illegal Mode and language features on its About
  card.

## HyperViper Launcher

An app for the headset that installs the embedded menu, runs the root commands and starts Gorilla Tag.

- **Launch**: a green light and "Rooted! Ready To Launch" means the button works. With a red light and
  "Not Rooted", turn root on and press Check Again. Launch checks that Gorilla Tag is installed,
  unpacks the embedded menu (first start only), starts Gorilla Tag, waits for it to load, and loads
  the menu with Frida.
- **Gorilla Tag card**: shows whether `com.AnotherAxiom.GorillaTag` is installed. If it is missing,
  **Install Gorilla Tag APK** opens the headset file picker. Pick a Gorilla Tag APK you own; the
  launcher checks the package name and installs it as root with `pm install -r`. If the game is
  already installed, the button is hidden and Launch uses the installed game.
- **Updates**: the installed build, and a button to get the newest one. Update checks are off by
  default in this build because it has no online update address. They still work with the optional
  home-network server.
- **Console**: what the commands printed, including the Gorilla Tag install output. Copy this if
  something goes wrong.
- **Settings**: when to update, whether to always restart the game, the update address, the root
  command.

Install the APK with ADB or a file manager on the headset:

    adb install -r dist/HyperViper-Launcher.apk

The first launch unpacks the menu and Frida injector into the app's private files folder. The app
needs roughly 120 MB of free space for the unpacked files.

Notes:

- A Gorilla Tag installation from the Meta Store is the normal setup. The APK installer is for a
  headset that does not have the game yet. It installs a single APK; if your Gorilla Tag build also
  needs OBB asset files, install the store version or copy the matching OBB yourself.
- Installing a stock Gorilla Tag APK does not change its signature or patch the game. The menu is
  loaded into the running game by Frida from the launcher's private folder.
- The launcher uses `su`, `setsid`, `sh`, `monkey`, `pm` and `frida-inject`. Root popups may appear
  the first time.

### Making and publishing updates

The optional PC update server is unchanged. Run `HyperViper Server.pyw` on the PC: when you save a
change in `src`, it compiles it. Launchers on the same Wi-Fi get that build straight away.
**Publish to everyone** sends the build and its source code to GitHub. Put `owner/name` in
`.hyperviper/github.txt` to enable online updates. The keys are in `.hyperviper` in your user folder.
**Never share that folder.**

## Controls

- Hold **Y** (left controller) to show the menu on your left hand.
- **ImGui Menu**, in Menu Settings, turns the menu into a window that floats in front of you. Press **Y** to open and close
  it, point with your right hand, pull the trigger to click, scroll with the right stick and hold grip to move it.
- Touch buttons with the small ball in front of your right hand. The side bars change page.
- Hold **A** while you press a mod to read what it does and how to use it, without switching it on. The side buttons go to
  the next one. With Right Hand Menu it is **X**, and in the ImGui Menu it works the same way.
- **Enabled**, at the top of the first page, lists what is on. Press one there to switch it off.
- **Rig** changes how your own monkey looks to you and to the others in your lobby.
- **Sound** plays the game's own sounds and 16 sounds made by the menu itself (Airhorn, Boom,
  Laser and more). It also has the **Soundboard** mods: import MP3 files in the launcher **Sounds**
tab first, keep the launcher open, then pick a sound with **Soundboard Sound** and press
**Play Selected Sound**. Only you hear it. The selected sound is saved by name.
- **Microphone** stays muted when you want it to.
- **Return** goes back to the categories. **Disconnect** leaves the lobby.
- **Illegal Mode** sits above **Disconnect**. The first press opens the ban warning; press it again
  or press **Enable anyway** to turn it on. It lets mods run in public lobbies at the risk of a ban,
  and is off again after every restart. The small **S/M** icon above it toggles the player platform
  labels.
- **Stream Chat**: hold **R3** (right stick click) to show the collapsed chat box; grab its top bar
  with a hand and pull it up to open it. Let go of R3 to hide it.
- **Menu Settings** > **Language** switches between English, Deutsch and Español.
- The button a mod uses is in its name: A, B, X, LT/RT (triggers), LG/RG (grips), LS/RS (sticks).

What you switch on, every choice, the **Save Spot 1 / 2 / 3** positions and the selected
**Soundboard Sound** are saved in the game's own folder (`files/hyperviper-menu.txt`). **Illegal
Mode is not saved.** If the game closes within 10 seconds of the mods coming on, they stay off next
time in case one of them crashed it. Menu Settings come back even after such a crash.

Almost all mods change only your own player and what you see. **Tag Gun**, **Tag Blast**, **Auto
Tag** and **Tag Self** are the exceptions: they change who is tagged, under the conditions above.

## Build

This build was made on Linux with:

- JDK 21 (`JAVA_HOME`)
- Android SDK (`ANDROID_HOME`) with platform **android-34** and build-tools **36.1.0** or newer
- Android NDK **r29** (`ANDROID_NDK_HOME`)
- Python 3 with `cryptography`, `cmake` and `ninja`
- `frida-inject` for android-arm64 and `FRIDA-LICENSE.txt` in `extern/frida/`

Then:

    export JAVA_HOME=/path/to/jdk-21
    export ANDROID_HOME=/path/to/android-sdk
    export ANDROID_NDK_HOME=/path/to/android-ndk-r29
    export PATH="$JAVA_HOME/bin:$PATH"
    python launcher/build.py dist/HyperViper-Launcher.apk

`launcher/build.py` compiles the arm64 menu with the NDK, signs a menu build, embeds it with
`frida-inject`, compiles the Java launcher, and signs and verifies the APK. Build-tools 36.1.0 or
newer is needed because the D8 in build-tools 34.0.0 crashes on Java classes compiled by JDK 21.

The GitHub Actions workflow `.github/workflows/build-apk.yml` runs the PC tests, builds the APK
with the saved signing key and can create or update a release (start it manually and give a tag).

The PC menu tests live in `tests/tests.cpp`: they press every button in a simulated game. They check
that every mod has a help page and that no toggle is a no-op. On a host with g++:

    g++ -std=c++20 -O1 -pthread -Itests/stubs -Isrc -Isrc/imgui \
      tests/tests.cpp src/mod.cpp src/mods.cpp src/rig.cpp src/sound.cpp src/soundboard.cpp src/stream.cpp \
      src/imgui_menu.cpp src/about.cpp src/lang.cpp src/imgui/imgui.cpp src/imgui/imgui_draw.cpp \
      src/imgui/imgui_tables.cpp src/imgui/imgui_widgets.cpp logstub.cpp -o hv-tests

`logstub.cpp` is a one-line stub for `__android_log_print`.

`src/lang_table.inc` is generated by `tools/gen_lang.py` from `tools/lang_parts/part*.json`, the
hand-written names in the script, and the key/help dump from `tools/lang_dump.cpp`. The tests check
that every category, mod, option and help text has a German and a Spanish text and that the help
texts still fit on the card.

## Without the launcher

`dev-build.bat` packs `Downloads/HyperViper-Menu.zip`. In the menu's folder on the headset,
`sh update.sh` installs that zip and `sh run.sh` loads the menu.

There is also a version for games patched with scotland2: run `scripts/setup.ps1`,
`scripts/build.ps1 -Ndk <folder>` and `scripts/package.ps1`, then `run-android.sh` from the zip.

## Files

- `src/mods.cpp`: every mod and category, including Bone ESP, Spider Swing, graphics presets and menu designs
- `src/soundboard.cpp`, `src/soundboard.hpp`: Soundboard mods and the loopback client for the launcher sound server
- `launcher/src/com/hyperviper/launcher/SoundLibrary.java`, `SoundServer.java`: MP3 decoding and the 127.0.0.1:47805 sound server
- `tools/publish_github.py`: creates a GitHub repository and pushes this source tree when `GITHUB_TOKEN` is set
- `src/game.cpp`, `src/il2cpp.cpp`: everything that talks to the game, including the tag tools' target search and `GameMode.ReportTag`
- `src/imgui_menu.cpp`: draws the ImGui Menu, with [Dear ImGui](https://github.com/ocornut/imgui) in `src/imgui` (MIT license)
- `src/about.cpp`: what each mod does and how to use it. A new mod needs a line here, or the tests fail
- `src/lang.hpp`, `src/lang.cpp`, `src/lang_table.inc`: the three languages, and the German/Spanish texts
- `src/mod.cpp`: draws the menu and runs the mods, including Illegal Mode and the ban warning, and the S/M platform icon
- `src/stream.cpp`, `src/stream.hpp`: Streamer Mode launcher link, Stream Chat box and platform labels; `src/rounded.hpp`: shared rounded UI boxes
- `streamer/hypervipers_stream_chat.py`: PC helper for chat (demo, YouTube Data API, optional TikTokLive) and the localhost RTMP relay
- `launcher/src/com/hyperviper/launcher/StreamService.java`, `RtmpClient.java`: screen capture service, menu masking and RTMP/RTMPS client
- `tools/gen_lang.py`, `tools/lang_dump.cpp`, `tools/lang_parts/`: how `lang_table.inc` is built
- `src/menu_state.hpp`: menu layout, themes, touch detection
- `src/sounds.hpp`: click sounds, as audio data
- `launcher/`: the headset app (including the Gorilla Tag installer), and its tests
- `pc/hyperviper_server.py`: compiles and signs builds; `pc/publish.py`: puts them on GitHub
- `tests/tests.cpp`: presses every button in a simulated game; `tests/render.py` draws the result
- `extern/frida/`: `frida-inject` and its license, used by `launcher/build.py`

## GitHub

The source is published on GitHub in this repository (public, branch `main`).
`quest-mod` is its own git repository; the APK and test outputs are not committed.

The built APK is attached to the [latest release](../../releases/latest):

    HyperViper-Launcher.apk (37,057,581 bytes, build bb5eb18)
    SHA-256 1d0aa252549f13b37a2ea1d06cbf8876df63ea37def0aa42a7259ec855ddb0b9

Release `v1.0.8` adds 100 new mods (554 total) across the existing 16 categories and fixes
Thunderstorm/Rain ownership, Fast/Slow Day Cycle exclusivity and grouped saved-mod loading.
Release `v1.0.7` added the Tag Gun headset log lines and corrected its notes. Release `v1.0.6`
fixes **Tag Gun** (its wall raycast rejected targets when it hit the other player's own collider),
adds **Tag Self** to the **Tag** category (makes you It or infected right away as host) and
updates the launcher's About credits (authors and the aflyed GitHub repo). Release `v1.0.5`
added **Info ESP** (platform and FPS labels above every other player, also through walls) and the
headset-log lines for the label shader and the FPS probes. Release `v1.0.4` added host (master
client) direct tagging with `GorillaTagManager` up to 24 m, the Tag page footer diagnostics
(`host=`, `mgr=`, `it=`) and the new default menu theme. Release `v1.0.3` added saved spots, the
saved soundboard pick, Ball Cannon, Companion Cube and Fireworks, and kept the Tag fixes from
`v1.0.2`. Releases from `v1.0.3` on are signed with the build key saved in the GitHub Actions
secrets; the older `v1.0.0` APK used a different key, so uninstall it before installing `v1.0.8`.

To push later changes, save a GitHub token with `repo` scope as `GITHUB_TOKEN` (in Freebuff under
Settings -> Project settings -> Secrets, or in your shell) and run from `quest-mod`:

    python3 tools/publish_github.py

The script creates the repository named `HyperViper-Menu` (change it with `GITHUB_REPO`) if it is
missing, commits all staged changes (set `GITHUB_COMMIT_MSG` for a custom message) and pushes to
`main`. It never stores the token in the repository.

## Honest limitations

- **Info ESP is untested in Gorilla Tag.** The labels are drawn as UI triangles with depth testing
  off; the PC tests check the text mesh and the FPS text, but the `UI/Default` shader path and the
  `PlayerStats.FPS` field names were not checked in a live game. A missing field shows `?`.
- **The new soundboard, ESP, swing, graphics and design changes are untested on a Quest.** The C++
  and Java code compiles, the host tests pass, and the sound list/PCM parsing, sound picker, graphics
  restore, FOV, Bone ESP cleanup, swing attach/release and the 16 built-in menu sounds are simulated.
  Real MP3 decoding with Android MediaCodec, the loopback sound server, custom AudioClip playback,
  IL2CPP bone data and swing physics in Gorilla Tag were not run here.
- **The widened Tag search is untested in a live game.** It compiles and the fixed-name fallback
  paths are unchanged, but the class/method scan was not run against a Gorilla Tag build in this
  environment.
- **No headset test.** The launcher and menu were compiled, signed, unpacked and inspected, but
  were not run on a Quest. Root detection, Frida injection, the installer, file picker, APK parsing,
  `pm install` and the in-game menu are untested on hardware.
- **The tag tools are untested in Gorilla Tag.** Their method names match current PC metadata,
  and the simulated tests cover the mods' UI and gating, but the real IL2CPP calls and server
  response are unverified. A game update can break them.
- **No game APK is bundled.** The installer needs a Gorilla Tag APK that you provide. A single APK
  install does not copy OBB files.
- **Frida and root can be detected or blocked.** Gorilla Tag or its anti-cheat can refuse to run or
  ban the account. Public and unknown lobbies lock the mods by default. **Illegal Mode** bypasses
  that after the ban warning; using it in a public lobby is cheating and can get the account banned.
- **Streaming, chat and platform labels are untested on a Quest.** The C++ menu, launcher Java and
  PC helper compile and the host tests pass (feed parsing, R3 gating, pull-to-open drag, launcher
  link state, platform labels, Tag mods in public lobbies), and `RtmpClient` passes a local fake
  RTMP server test. Real MediaProjection/MediaCodec capture, EGL clean-frame masking, foreground
  service rules on Android 14, connections to TikTok/YouTube ingest and the PC chat helper against
  live YouTube/TikTok APIs were not run here. TikTok LIVE ingest URLs vary; the PC relay needs
  `ffmpeg`; YouTube chat needs an API key; TikTok live chat needs the unofficial TikTokLive package.
- **Platform detection may show ?.** The game's NetPlayer platform member name and type were not
  available for this build. The code probes common getter names and shows **?** when none matches,
  rather than showing a wrong platform.
- **Translations are not proofread by a native speaker.** German and Spanish texts were written for
  this build and checked by the simulated tests (complete coverage, help texts fit, search works),
  but they were not read by a native speaker on a headset. Typos or awkward wording are possible.
- **Update checks are optional and offline by default.** This build has no online update address and
  is signed with its own keys. It will not receive official HyperViper updates unless you configure
  your own update server or repository.
- **Build environment differences.** This build uses JDK 21, build-tools 36.1.0 and the Linux
  toolchain; the original project was built on Windows.

## Credits and license

GPL-3.0-or-later. The menu design, click sounds and platform placement are from **ii's Stupid Menu**
by Goldentrophy Software. Based on **HyperViper Menu** by Amogususer227. This version is published
by **aflyed** at [github.com/aflyed/HyperViper-Menu](https://github.com/aflyed/HyperViper-Menu).
This is not an official version of either. The launcher includes [Frida](https://frida.re), under
the wxWindows Library Licence. The launcher's About card in Settings shows the same credits.

If you share the menu or the launcher, keep `LICENSE` and share the source code too. Every update
already carries the menu's source inside it.
