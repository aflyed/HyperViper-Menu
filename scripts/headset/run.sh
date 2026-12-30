#!/system/bin/sh
# Loads the mod into the game. Run on the headset as root.
# The game is only restarted if an older version of the mod is loaded, because a loaded mod
# can't be swapped. "run.sh restart" restarts it anyway, which stops any other menu too.
game=com.AnotherAxiom.GorillaTag
lib=libhyperviper-menu.so
here=$(cd "$(dirname "$0")" && pwd)
work=/data/local/tmp/hyperviper-menu  # programs can't run from /sdcard
fail() { echo "STOP: $*"; exit 1; }

[ "$(id -u)" = 0 ] || fail "this needs root"
for f in frida-inject load.js $lib; do
    [ -f "$here/$f" ] || fail "$f is missing, extract the whole zip"
done
# Also finds this menu under the name it had before.
old=libprivate-platforms-standalone.so
loaded() { for p in $(pidof $game); do grep -qE "${1:-$lib|$old}" "/proc/$p/maps" && return 0; done; return 1; }

if loaded "$lib" && [ "$1" != restart ] && cmp -s "$here/$lib" "$work/$lib"; then
    echo "This menu is already loaded. Hold Y in the game to open it. Mod log:"
    logcat -d --pid="$(pidof $game)" -s HyperViper
    exit 0
fi
if loaded || [ "$1" = restart ]; then
    echo "Stopping the current menu (this closes the game)..."
    am force-stop $game
    n=0
    while pidof $game >/dev/null; do
        n=$((n + 1)); [ $n -le 10 ] || fail "couldn't close the game. Close it yourself, then run this again"
        sleep 1
    done
fi
if ! pidof $game >/dev/null; then
    echo "Opening Gorilla Tag..."
    monkey -p $game -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
    n=0
    until pidof $game >/dev/null; do
        n=$((n + 1)); [ $n -le 30 ] || fail "the game didn't open"
        sleep 1
    done
    echo "Waiting 30 seconds for the game to load..."
    sleep 30
fi
pid=$(pidof $game) || fail "the game closed while loading"
case "$pid" in *" "*) fail "found more than one Gorilla Tag process: $pid" ;; esac

rm -rf /data/local/tmp/private-platforms "$here/$old"  # files from before the rename
mkdir -p $work && cp "$here/frida-inject" "$here/load.js" "$here/$lib" $work/ || fail "couldn't copy the files"
chmod 755 $work $work/frida-inject $work/$lib

echo "Loading into Gorilla Tag ($pid)..."
TMPDIR=/data/local/tmp timeout 60 $work/frida-inject -p "$pid" -s $work/load.js -e
echo "frida-inject finished with code $?"
[ -d "/proc/$pid" ] || fail "the game closed or crashed"
grep -q $lib "/proc/$pid/maps" || fail "the mod didn't load"

echo "Loaded. Waiting 15 seconds for it to start..."
sleep 15
[ -d "/proc/$pid" ] || fail "the game closed or crashed"
echo "Mod log:"
logcat -d --pid="$pid" -s HyperViper
