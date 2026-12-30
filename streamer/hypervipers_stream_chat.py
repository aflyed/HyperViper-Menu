#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PC helper for the HyperViper Stream Chat overlay and YouTube relay.

The Quest mod polls http://127.0.0.1:47802/chat?since=N. Use
    adb reverse tcp:47802 tcp:47802
so the headset reaches this script on the PC.

Protocol:
    GET /chat?since=N -> text/plain, one message per line:
        id<TAB>platform<TAB>user<TAB>text
    platform is "youtube" or "tiktok". Only ids > N are returned.
    If N is higher than any id ever issued (helper restarted), the body is
    exactly "#reset\\n" so the client starts again at 0.
    GET /health -> "ok\\n"

No third-party packages are needed for --demo, YouTube, or --relay.
TikTok uses the optional TikTokLive package (pip install TikTokLive).
"""

import argparse
import json
import os
import random
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HOST = "127.0.0.1"
DEFAULT_PORT = 47802
MAX_STORED = 500


def clean_field(value, limit):
    text = re.sub(r"[\t\r\n]+", " ", str(value if value is not None else "")).strip()
    if len(text) > limit:
        text = text[: limit - 1].rstrip() + "..."
    return text


class MessageStore:
    """Thread-safe ring of chat messages with sequential ids."""

    def __init__(self):
        self._lock = threading.Lock()
        self._messages = deque(maxlen=MAX_STORED)
        self._next_id = 1
        self._max_issued = 0

    def add(self, platform, user, text):
        platform = "youtube" if str(platform).lower() in ("youtube", "yt") else "tiktok"
        user = clean_field(user, 48) or "viewer"
        text = clean_field(text, 300)
        if not text:
            return None
        with self._lock:
            msg_id = self._next_id
            self._next_id += 1
            self._max_issued = msg_id
            self._messages.append((msg_id, platform, user, text))
            return msg_id

    def since(self, since):
        """Returns the response body for /chat?since=since."""
        with self._lock:
            if since > self._max_issued:
                return "#reset\n"
            lines = [
                "%d\t%s\t%s\t%s" % item
                for item in self._messages
                if item[0] > since
            ]
        return "".join(line + "\n" for line in lines)


def make_handler(store):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            pass  # keep the console readable for the chat

        def _send(self, code, body):
            data = body.encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            try:
                self.wfile.write(data)
            except (BrokenPipeError, ConnectionResetError):
                pass

        def do_GET(self):
            parsed = urllib.parse.urlsplit(self.path)
            if parsed.path == "/health":
                self._send(200, "ok\n")
                return
            if parsed.path == "/chat":
                query = urllib.parse.parse_qs(parsed.query)
                raw = (query.get("since") or ["0"])[0]
                try:
                    since = max(0, int(raw))
                except (TypeError, ValueError):
                    since = 0
                self._send(200, store.since(since))
                return
            self._send(404, "not found\n")

        def do_OPTIONS(self):
            self.send_response(204)
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Access-Control-Allow-Methods", "GET, OPTIONS")
            self.send_header("Content-Length", "0")
            self.end_headers()

    return Handler


# ---- Demo source ----

DEMO_USERS = ["Mika", "Luna", "Benji", "Kiki", "Noah", "Aylin", "Tom", "Ritmada", "Sora", "Emi"]
DEMO_LINES = [
    "lets gooo",
    "how do you do that?",
    "nice tag!",
    "stream looks clean",
    "what menu is that?",
    "first time here, hi!",
    "haha got him",
    "lag or skill?",
    "can you show the chat box again?",
    "1v1 me",
]


def demo_worker(store, interval, stop):
    platform = "youtube"
    while not stop.is_set():
        store.add(platform, random.choice(DEMO_USERS), random.choice(DEMO_LINES))
        platform = "tiktok" if platform == "youtube" else "youtube"
        stop.wait(interval)


# ---- YouTube source ----

def _http_json(url, params, timeout=20):
    full = url + "?" + urllib.parse.urlencode(params)
    req = urllib.request.Request(full, headers={"Accept": "application/json", "User-Agent": "HyperViperStreamChat/1.0"})
    with urllib.request.urlopen(req, timeout=timeout) as res:
        return json.loads(res.read().decode("utf-8"))


def _yt_error_text(err):
    if isinstance(err, urllib.error.HTTPError):
        try:
            body = err.read().decode("utf-8", "replace")[:300]
        except Exception:
            body = ""
        # Never echo the request URL: it contains the API key.
        return "HTTP %s %s" % (err.code, body.replace("\n", " ").strip())
    return str(err)


def resolve_live_chat_id(args):
    key = args.youtube_api_key
    if args.live_chat_id:
        return args.live_chat_id
    if args.video_id:
        data = _http_json(
            "https://www.googleapis.com/youtube/v3/videos",
            {"part": "liveStreamingDetails", "id": args.video_id, "key": key},
        )
        items = data.get("items") or []
        if not items:
            raise RuntimeError("video not found or not public: %s" % args.video_id)
        chat_id = (items[0].get("liveStreamingDetails") or {}).get("activeLiveChatId")
        if not chat_id:
            raise RuntimeError("video is not live right now (no activeLiveChatId): %s" % args.video_id)
        return chat_id
    if args.broadcast_id:
        data = _http_json(
            "https://www.googleapis.com/youtube/v3/liveBroadcasts",
            {"part": "snippet", "id": args.broadcast_id, "key": key},
        )
        items = data.get("items") or []
        if not items:
            raise RuntimeError("broadcast not found: %s" % args.broadcast_id)
        chat_id = (items[0].get("snippet") or {}).get("liveChatId")
        if not chat_id:
            raise RuntimeError("broadcast has no liveChatId: %s" % args.broadcast_id)
        return chat_id
    raise RuntimeError("need --live-chat-id, --video-id or --broadcast-id")


def youtube_worker(store, args, stop):
    key = args.youtube_api_key
    chat_id = None
    while not stop.is_set() and chat_id is None:
        try:
            chat_id = resolve_live_chat_id(args)
            print("[youtube] live chat found: %s" % chat_id, flush=True)
        except Exception as err:  # network or API problem: keep trying
            print("[youtube] could not resolve live chat: %s (retrying in 10s)" % _yt_error_text(err), flush=True)
            stop.wait(10)
    if not chat_id:
        return

    page = None
    interval = 2.0
    failures = 0
    while not stop.is_set():
        params = {
            "part": "snippet",
            "liveChatId": chat_id,
            "maxResults": "200",
            "key": key,
        }
        if page:
            params["pageToken"] = page
        try:
            data = _http_json("https://www.googleapis.com/youtube/v3/liveChatMessages", params)
            failures = 0
            for item in data.get("items") or []:
                snip = item.get("snippet") or {}
                author = snip.get("authorDisplayName") or ""
                message = snip.get("displayMessage") or ""
                # Ignore system events without a display message unless they have text.
                if message:
                    store.add("youtube", author, message)
                elif snip.get("type") == "superChatEvent":
                    details = snip.get("superChatDetails") or {}
                    amount = details.get("amountDisplayString") or ""
                    comment = details.get("userComment") or ""
                    if comment or amount:
                        store.add("youtube", author, ("[SuperChat %s] %s" % (amount, comment)).strip())
            page = data.get("nextPageToken") or page
            try:
                interval = max(0.5, float(data.get("pollingIntervalMillis", 2000)) / 1000.0)
            except (TypeError, ValueError):
                interval = 2.0
            stop.wait(interval)
        except Exception as err:
            failures += 1
            wait = min(60, 3 * (2 ** min(failures, 5)))
            print("[youtube] poll failed (%s), retry in %ds" % (_yt_error_text(err), wait), flush=True)
            if isinstance(err, urllib.error.HTTPError) and err.code == 404:
                # Live chat ended or video changed; try to resolve again.
                chat_id = None
                while not stop.is_set() and chat_id is None:
                    stop.wait(10)
                    if stop.is_set():
                        return
                    try:
                        chat_id = resolve_live_chat_id(args)
                        page = None
                    except Exception as again:
                        print("[youtube] resolve failed: %s" % _yt_error_text(again), flush=True)
                if not chat_id:
                    return
            else:
                stop.wait(wait)


# ---- TikTok source (optional third-party package) ----

def tiktok_worker(store, args, stop):
    # Imported here; main() already checked the import so failures exit cleanly.
    from TikTokLive import TikTokLiveClient
    from TikTokLive.events import CommentEvent

    while not stop.is_set():
        client = TikTokLiveClient(unique_id=args.tiktok_user)

        @client.on(CommentEvent)
        async def on_comment(event):
            try:
                user = getattr(event, "user", None)
                nickname = getattr(user, "nickname", None) or getattr(user, "unique_id", None) or "viewer"
                comment = getattr(event, "comment", None)
                if comment is None:
                    comment = str(event)
                if comment:
                    store.add("tiktok", nickname, comment)
            except Exception as err:  # a bad event must never kill the client
                print("[tiktok] bad comment event: %s" % err, flush=True)

        try:
            print("[tiktok] connecting to @%s ..." % args.tiktok_user, flush=True)
            client.run()
        except Exception as err:
            if stop.is_set():
                return
            print("[tiktok] connection ended: %s (retrying in 8s)" % err, flush=True)
        if stop.wait(8):
            return


# ---- Relay: Quest RTMP over adb reverse -> YouTube RTMP ----

def relay_worker(args, stop):
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        print("ffmpeg was not found in PATH. Install ffmpeg to use --relay, or stream directly to YouTube/TikTok from the launcher.", file=sys.stderr, flush=True)
        return
    key = args.youtube_stream_key
    base = args.youtube_rtmp_url.rstrip("/")
    target = base + "/" + key
    listen = "rtmp://%s:%d/live/%s" % (HOST, args.relay_port, args.listen_name)
    cmd = [
        ffmpeg, "-hide_banner", "-loglevel", "warning",
        "-listen", "1", "-i", listen,
        "-c", "copy", "-f", "flv", target,
    ]
    # Never print the target URL; it contains the stream key.
    print("[relay] waiting for the Quest at %s -> YouTube (%s)" % (listen, base), flush=True)
    backoff = 3
    while not stop.is_set():
        try:
            proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL)
        except Exception as err:
            print("[relay] could not start ffmpeg: %s" % err, flush=True)
            if stop.wait(backoff):
                return
            backoff = min(30, backoff * 2)
            continue
        while proc.poll() is None and not stop.is_set():
            stop.wait(0.2)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            print("[relay] stopped", flush=True)
            return
        code = proc.returncode
        if stop.is_set():
            return
        print("[relay] ffmpeg exited with code %s; restarting in %ds" % (code, backoff), flush=True)
        if stop.wait(backoff):
            return
        backoff = min(30, backoff * 2)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Stream chat helper and YouTube RTMP relay for HyperViper Stream Chat.",
    )
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="HTTP port for the Quest mod (default 47802)")
    parser.add_argument("--demo", action="store_true", help="produce demo chat messages (no internet or keys needed)")
    parser.add_argument("--demo-fast", type=float, default=2.5, help="seconds between demo messages (default 2.5)")

    yt = parser.add_argument_group("YouTube chat")
    yt.add_argument("--youtube-api-key", default=os.environ.get("YOUTUBE_API_KEY", ""), help="YouTube Data API v3 key (or env YOUTUBE_API_KEY)")
    yt.add_argument("--live-chat-id", default="", help="liveChatId of the running stream")
    yt.add_argument("--video-id", default="", help="public video id of the live stream (looks up liveChatId)")
    yt.add_argument("--broadcast-id", default="", help="liveBroadcast id (looks up liveChatId)")

    tt = parser.add_argument_group("TikTok chat (unofficial, needs TikTokLive)")
    tt.add_argument("--tiktok-user", default="", help="TikTok unique_id (without @) to read live comments from")

    rl = parser.add_argument_group("YouTube relay via localhost")
    rl.add_argument("--relay", action="store_true", help="accept the Quest RTMP push on 127.0.0.1:<relay-port> and forward it to YouTube with ffmpeg")
    rl.add_argument("--youtube-stream-key", default=os.environ.get("YOUTUBE_STREAM_KEY", ""), help="YouTube stream key (or env YOUTUBE_STREAM_KEY)")
    rl.add_argument("--youtube-rtmp-url", default=os.environ.get("YOUTUBE_RTMP_URL", "rtmp://a.rtmp.youtube.com/live2"), help="YouTube RTMP ingest base URL")
    rl.add_argument("--listen-name", default="hyperviper", help="stream name the Quest pushes to (default hyperviper)")
    rl.add_argument("--relay-port", type=int, default=1935, help="RTMP listen port for the relay (default 1935)")
    args = parser.parse_args(argv)

    youtube = bool(args.youtube_api_key or args.live_chat_id or args.video_id or args.broadcast_id)
    tiktok = bool(args.tiktok_user)
    relay = bool(args.relay)

    if not (args.demo or youtube or tiktok or relay):
        parser.error("pick a chat source (--demo, YouTube options, --tiktok-user) and/or --relay")

    if youtube:
        if not args.youtube_api_key:
            print("YouTube chat needs --youtube-api-key or env YOUTUBE_API_KEY.", file=sys.stderr)
            return 2
        if not (args.live_chat_id or args.video_id or args.broadcast_id):
            print("YouTube chat needs --live-chat-id, --video-id or --broadcast-id.", file=sys.stderr)
            return 2

    if tiktok:
        try:
            import TikTokLive  # noqa: F401
        except ImportError:
            print("TikTok chat needs the optional package TikTokLive. Install it with: pip install TikTokLive", file=sys.stderr)
            print("TikTok live chat is unofficial and can break when TikTok changes its servers.", file=sys.stderr)
            return 2

    if relay:
        if not args.youtube_stream_key:
            print("Relay needs --youtube-stream-key or env YOUTUBE_STREAM_KEY.", file=sys.stderr)
            return 2
        if not shutil.which("ffmpeg"):
            print("ffmpeg was not found in PATH. Install ffmpeg to use --relay, or stream directly from the launcher.", file=sys.stderr)
            return 3

    store = MessageStore()
    stop = threading.Event()
    threads = []

    def start(target, *targs):
        t = threading.Thread(target=target, args=targs, daemon=True)
        t.start()
        threads.append(t)

    if args.demo:
        start(demo_worker, store, max(0.1, args.demo_fast), stop)
    if youtube:
        start(youtube_worker, store, args, stop)
    if tiktok:
        start(tiktok_worker, store, args, stop)
    if relay:
        start(relay_worker, args, stop)

    try:
        server = ThreadingHTTPServer((HOST, args.port), make_handler(store))
        server.daemon_threads = True
    except OSError as err:
        print("Could not listen on %s:%d: %s" % (HOST, args.port, err), file=sys.stderr)
        return 1

    modes = []
    if args.demo:
        modes.append("demo")
    if youtube:
        modes.append("YouTube chat")
    if tiktok:
        modes.append("TikTok chat @%s" % args.tiktok_user)
    if relay:
        modes.append("YouTube relay")
    print("HyperViper Stream Chat helper (%s)" % ", ".join(modes), flush=True)
    print("Chat feed: http://%s:%d/chat?since=0" % (HOST, args.port), flush=True)
    print("On the PC run:", flush=True)
    print("  adb reverse tcp:%d tcp:%d" % (args.port, args.port), flush=True)
    if relay:
        print("  adb reverse tcp:%d tcp:%d" % (args.relay_port, args.relay_port), flush=True)
        print("In the launcher pick 'PC / Localhost' with RTMP URL rtmp://127.0.0.1:%d/live/ and stream name %s" % (args.relay_port, args.listen_name), flush=True)
    print("Press Ctrl+C to stop.", flush=True)

    try:
        server.serve_forever(poll_interval=0.25)
    except KeyboardInterrupt:
        print("\nstopping...", flush=True)
    finally:
        stop.set()
        server.server_close()
        for t in threads:
            t.join(timeout=3)
    return 0


if __name__ == "__main__":
    sys.exit(main())
