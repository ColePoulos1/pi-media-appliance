"""Exercise appliance playback against a running Kodi fork with disposable userdata."""

import argparse
import codecs
import hashlib
import json
import os
import shutil
import signal
import socket
import sqlite3
import subprocess
import struct
import tempfile
from collections import Counter
from email import policy
from email.parser import BytesParser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Event, Thread
from time import monotonic, sleep, time
from urllib.parse import parse_qs, urlsplit
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen
from xml.etree import ElementTree


def write_json(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")


class Provider(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, status, body, content_type, extra_headers=()):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        for name, value in extra_headers:
            self.send_header(name, value)
        self.end_headers()
        if self.command != "HEAD":
            try:
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError):
                pass

    def do_GET(self):
        url = urlsplit(self.path)
        query = parse_qs(url.query)
        if url.path == "/api/v1/search":
            self.server.calls["discover"] += 1
            self.server.discovered_at = monotonic()
            self.server.discovery_started.set()
            assert self.server.release_discovery.wait(5), "Timed out waiting for the test client"
            assert query["query"] == ["Pilot Show"]
            assert query["limit"] == ["50"]
            assert "X-Api-Key" not in self.headers
            releases = [
                {"infoHash": digit * 40, "title": "Pilot.Show.S01.1080p.WEB-DL",
                 "size": pack_bytes}
                for digit, pack_bytes in (("a", 50_000_000_000), ("b", 45_000_000_000),
                                          ("C", 40_000_000_000))
            ]
            self.reply(200, json.dumps(releases).encode(), "application/json")
            self.server.discovery_replied.set()
        elif url.path == "/v1/api/torrents/mylist":
            self.server.calls["list"] += 1
            assert query["limit"] == ["200"]
            assert "Authorization" not in self.headers
            confirmed = {"id": 4, "name": "Pilot.Show.S01E02.Return.1080p.WEB-DL.mkv",
                         "size": len(self.server.media)}
            pack = [
                {"id": 2, "name": "Pilot.Show.S01E02.Wrong.mkv", "size": 1_000_000_000},
                {"id": 3, "name": "Pilot.Show.S01E03.Return.mkv", "size": 1_100_000_000},
                confirmed,
            ]
            ambiguous = [dict(confirmed, size=1_800_000_000),
                         {"id": 5, "name": "other/" + confirmed["name"]}]
            torrents = [
                {"id": torrent_id, "hash": digit * 40, "name": "Pilot.Show.S01.1080p.WEB-DL",
                 "download_finished": True,
                 "download_present": True, "files": files}
                for torrent_id, digit, files in (
                    (20, "a", [dict(confirmed, size=1024)]), (30, "b", ambiguous),
                    (12, "c", [dict(confirmed, id=7)]), (11, "C", pack))
            ]
            if self.server.mode == "capped":
                for torrent in torrents:
                    for member in torrent["files"]:
                        member["size"] = 3_000_000_000
            self.reply(200, json.dumps({"success": True, "data": torrents}).encode(),
                       "application/json")
            self.server.listed_at = monotonic()
        elif url.path == "/v1/api/torrents/requestdl":
            started = monotonic()
            self.server.calls["resolve"] += 1
            assert "token" not in query
            route = (int(query["torrent_id"][0]), int(query["file_id"][0]))
            self.server.resolved_routes.append(route)
            assert route in {(11, 4), (12, 7), (20, 4)}, route
            expires = route == (11, 4) and (
                self.server.mode == "alternate" or
                (self.server.mode == "refresh" and self.server.calls["resolve"] == 1))
            source = "expired.mkv" if expires else "playing.mkv"
            if self.server.mode == "language" and route[0] != 20:
                source = "foreign.mkv"
            if self.server.mode == "break" and route[0] != 20:
                source = "breaking.mp4"
            if self.server.mode == "next-file" and route[0] != 20:
                reply = {"success": False}
            else:
                reply = {"success": True,
                         "data": f"http://127.0.0.1:{self.server.server_port}/{source}"}
            self.reply(200, json.dumps(reply).encode(), "application/json")
            if hasattr(self.server, "resolve_seconds"):
                self.server.resolve_seconds.append((route, monotonic() - started))
        elif url.path == "/expired.mkv":
            self.server.calls["expired"] += 1
            self.reply(403, b"expired", "text/plain")
        elif url.path in ("/playing.mkv", "/breaking.mp4", "/foreign.mkv"):
            self.server.calls["playing"] += 1
            body = self.server.foreign if url.path == "/foreign.mkv" else self.server.media
            byte_range = self.headers.get("Range", "")
            start, end = 0, len(body) - 1
            headers = [("Accept-Ranges", "bytes")]
            if byte_range.startswith("bytes="):
                from_byte, _, through_byte = byte_range[6:].partition("-")
                start = int(from_byte)
                if start >= len(body):
                    self.reply(416, b"", "video/x-matroska")
                    return
                end = min(int(through_byte) if through_byte else len(body) - 1, len(body) - 1)
                extent = f"bytes {start}-{end}/{len(body)}"
                headers.append(("Content-Range", extent))
            status = 206 if byte_range.startswith("bytes=") else 200
            if url.path == "/breaking.mp4":
                self.send_response(status)
                self.send_header("Content-Type", "video/mp4")
                self.send_header("Content-Length", str(end - start + 1))
                for name, value in headers:
                    self.send_header(name, value)
                self.end_headers()
                if self.command == "GET":
                    try:
                        self.wfile.write(body[start : min(end + 1, len(body) * 3 // 5)])
                        self.server.break_read.wait(20)
                    except (BrokenPipeError, ConnectionResetError):
                        pass
            else:
                self.reply(status, body[start : end + 1], "video/x-matroska", headers)
        else:
            self.reply(404, b"", "text/plain")

    do_HEAD = do_GET


class Kodi:
    def __init__(self, connection):
        self.connection = connection
        self.buffer = ""
        self.utf8_decoder = codecs.getincrementaldecoder("utf-8")()
        self.json_decoder = json.JSONDecoder()
        self.request_id = 0

    def request(self, method, **params):
        self.request_id += 1
        message = {"jsonrpc": "2.0", "id": self.request_id, "method": method, "params": params}
        self.connection.sendall(json.dumps(message).encode())
        return self.request_id

    def messages(self, timeout):
        deadline = monotonic() + timeout
        while True:
            self.buffer = self.buffer.lstrip()
            try:
                message, end = self.json_decoder.raw_decode(self.buffer)
            except json.JSONDecodeError:
                remaining = deadline - monotonic()
                if remaining <= 0:
                    raise TimeoutError("Kodi stopped sending JSON-RPC messages")
                self.connection.settimeout(remaining)
                packet = self.connection.recv(4096)
                if not packet:
                    raise ConnectionError("Kodi disconnected")
                self.buffer += self.utf8_decoder.decode(packet)
                continue
            self.buffer = self.buffer[end:]
            yield message

    def call(self, method, **params):
        request_id = self.request(method, **params)
        for message in self.messages(10):
            if "error" in message:
                raise RuntimeError(f"{method}: {message['error']}")
            if message.get("id") == request_id:
                return message["result"]

    def wait_for(self, method, timeout=10):
        for message in self.messages(timeout):
            if "error" in message:
                raise RuntimeError(message["error"])
            if message.get("method") == method:
                return message["params"]["data"]

    def play(self, path, resume=False, timeout=10):
        self.request("Player.Open", item={"file": str(path)}, options={"resume": resume})
        return self.wait_for("Player.OnAVStart", timeout)["player"]["playerid"]

    def stop(self, player_id):
        self.request("Player.Stop", playerid=player_id)
        assert self.wait_for("Player.OnStop")["end"] is False

    def wait_until(self, check, timeout=8):
        end = monotonic() + timeout
        while not check():
            assert monotonic() < end, "Kodi did not reach the expected state"
            sleep(0.05)

    def window(self):
        return self.call("GUI.GetProperties", properties=["currentwindow"])["currentwindow"]["id"]

    def focused(self, control):
        field = f"Control.HasFocus({control})"
        return self.call("XBMC.GetInfoBooleans", booleans=[field])[field]

    def visible(self, control):
        field = f"Control.IsVisible({control})"
        return self.call("XBMC.GetInfoBooleans", booleans=[field])[field]

    def label(self, field="ListItem.Label"):
        return self.call("XBMC.GetInfoLabels", labels=[field])[field]

    def navigate(self, direction, check):
        for _ in range(24):
            if check():
                return
            self.call("Input." + direction)
            sleep(0.1)
        raise AssertionError(f"Could not reach control in window {self.window()}, label={self.label()!r}")

    def rail(self, target=11):
        rail = (11, 58, 54, 55, 57, 14)
        self.navigate("Left", lambda: any(self.focused(button) for button in rail))
        current = next(button for button in rail if self.focused(button))
        direction = "Up" if rail.index(current) > rail.index(target) else "Down"
        self.navigate(direction, lambda: self.focused(target))

    def open_collection(self, button):
        section = {54: "Saved", 55: "Local Media", 57: "Watched"}[button]
        self.rail(button)
        self.call("Input.Select")
        self.wait_until(lambda: self.focused(20) and self.label("Control.GetLabel(15)") == section)

    def sort_collection(self, current, target, direction):
        self.call("Input.Up")
        self.wait_until(lambda: self.focused(44))
        self.call("Input.Select")
        self.wait_until(lambda: self.window() == 12000 and self.label() == current)
        self.navigate(direction, lambda: self.label() == target)
        self.call("Input.Select")
        self.wait_until(lambda: self.window() == 10000 and self.focused(44))
        self.call("Input.Down")
        self.wait_until(lambda: self.focused(20))

    def home_row(self, control):
        if any(self.focused(button) for button in (11, 58, 54, 55, 57, 14)):
            self.call("Input.Right")
        self.call("Input.Back")  # Return to the first visible shelf.
        self.navigate("Down", lambda: self.focused(control))

    def check_keyboard_rows(self, password=False):
        self.wait_until(lambda: self.focused(300))
        actions = (300, 301, 310, 309, 307) if password else (300, 301, 309, 307)
        for row, button in enumerate(actions):
            if row:
                self.call("Input.Down")
            self.wait_until(lambda: self.focused(button))
            self.call("Input.Left")
            keys = range(100 + row * 20, 113 + row * 20) if row < 4 else (8,)
            self.wait_until(lambda: any(self.focused(key) for key in keys))
            self.call("Input.Right")
            self.wait_until(lambda: self.focused(button))
        self.navigate("Up", lambda: self.focused(300))

    def start(self):
        return self.wait_for("Player.OnAVStart")["player"]["playerid"]

    def replacement(self, timeout=10):
        for message in self.messages(timeout):
            event = message.get("method")
            if event == "Player.OnStop":
                raise AssertionError(f"Replacement stopped playback: {message['params']['data']}")
            if event == "Player.OnAVStart":
                return message["params"]["data"]["player"]["playerid"]

    def seek(self, player_id, seconds):
        self.request("Player.Seek", playerid=player_id, value={"time": {"seconds": seconds}})
        self.wait_for("Player.OnSeek")
        self.wait_until(lambda: abs(self.position(player_id) - seconds) <= 1)

    def position(self, player_id):
        value = self.call("Player.GetProperties", playerid=player_id, properties=["time"])["time"]
        return value["minutes"] * 60 + value["seconds"]

    def width(self, player_id):
        return self.call("Player.GetProperties", playerid=player_id,
                         properties=["currentvideostream"])["currentvideostream"]["width"]

    def select_another(self):
        self.call("Input.ExecuteAction", action="osd")
        self.wait_until(lambda: self.window() == 12901)
        focused = "Control.HasFocus(70049)"
        for _ in range(14):
            if self.call("XBMC.GetInfoBooleans", booleans=[focused])[focused]:
                self.call("Input.Select")
                return
            self.call("Input.Right")
            sleep(0.08)
        raise AssertionError("Could not reach Try another source with the arrow keys")

    def try_another(self):
        self.select_another()
        return self.replacement()

    def tracks(self, player_id, audio, width, subtitle=None):
        def selected():
            props = self.call("Player.GetProperties", playerid=player_id,
                              properties=["currentaudiostream", "currentvideostream",
                                          "currentsubtitle", "subtitleenabled"])
            return (props["currentaudiostream"]["language"] == audio
                    and props["currentvideostream"]["width"] == width
                    and (subtitle is None or
                         (props["subtitleenabled"] and props["currentsubtitle"]["language"] == subtitle
                          and props["currentsubtitle"]["isforced"] is False)))
        self.wait_until(selected)


def make_language_media(root):
    root.mkdir()
    subtitle = root / "fixture.srt"
    subtitle.write_text("1\n00:00:00,000 --> 00:00:39,000\nSynthetic dialogue\n",
                        encoding="utf-8")
    # Deliberately mark Japanese as default so English must win on language.
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                    "-i", "color=c=black:s=240x136:r=10", "-f", "lavfi",
                    "-i", "sine=frequency=440", "-f", "lavfi", "-i", "sine=frequency=880",
                    "-i", str(subtitle), "-map", "0:v", "-map", "1:a", "-map", "3:s",
                    "-metadata:s:a:0", "language=eng", "-disposition:a:0", "0",
                    "-metadata:s:s:0", "language=spa", "-disposition:s:0", "forced",
                    "-map", "2:a", "-map", "3:s", "-metadata:s:a:1", "language=jpn",
                    "-disposition:a:1", "default", "-metadata:s:s:1", "language=eng",
                    "-disposition:s:1", "0", "-t", "40", "-c:v", "mpeg4", "-c:a", "aac",
                    "-c:s", "srt", str(root / "dual.mkv")], check=True)


def language_check(userdata, port, phase):
    root = userdata / "appliance"
    library = root / "library"
    episode = library / "episode-tmdb-900000021.s01e01.mkv"
    anime = library / "movie-tmdb-900000023.mkv"
    film = library / "movie-tmdb-900000024.mkv"
    chinese = library / "movie-tmdb-900000025.mkv"
    second = library / "movie-tmdb-900000026.mkv"
    retry = library / "episode-tmdb-900000027.s01e02.mkv"
    fallback = library / "movie-tmdb-900000028.mkv"
    remote = library / "episode-tmdb-900000029.s01e02.mkv"
    dual = root / "fixtures" / "dual.mkv"
    foreign = dual.with_name("foreign.mkv")
    unknown = dual.with_name("unknown.mkv")
    if phase != "restart":
        library.mkdir(parents=True)
        for path in (episode, anime, film, chinese, second, retry, fallback, remote):
            path.touch()
        make_language_media(dual.parent)
        mandarin = dual.with_name("mandarin.mkv")
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", str(dual),
                        "-map", "0", "-c", "copy", "-metadata:s:a:1", "language=chi",
                        str(mandarin)], check=True)
        for path, language in ((foreign, "jpn"), (unknown, "und")):
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", str(dual),
                            "-map", "0:v", "-map", "0:a:1", "-map", "0:s", "-c", "copy",
                            "-metadata:s:a:0", f"language={language}", str(path)], check=True)
        series = {"seriesId": "tmdb:900000025", "originalLanguage": "ja-JP", "local": [str(dual)]}
        write_json(root / "index.json", {
            "episode:tmdb:900000021": dict(series, episode="s01e01"),
            "movie:tmdb:900000023": dict(series, anime=True),
            "movie:tmdb:900000024": dict(series, local=[str(foreign)]),
            "movie:tmdb:900000025": dict(series, anime=True, originalLanguage="zh",
                                         local=[str(mandarin)]),
            "movie:tmdb:900000026": dict(series, anime=True),
            "episode:tmdb:900000027": dict(series, episode="s01e02",
                                           local=[str(foreign), str(dual)]),
            "movie:tmdb:900000028": dict(series, local=[str(foreign),
                                                       str(dual.with_name("missing.mkv"))]),
            "episode:tmdb:900000029": {"title": "Return", "episode": "s01e02",
                                       "query": "Pilot Show", "runtimeSeconds": 40},
        })
        # Legacy per-series choices must be ignored after an upgrade.
        (root / "language").mkdir()
        (root / "language" / "series-tmdb-900000025").write_text("s")

    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)

        def setting(key):
            return kodi.call("Settings.GetSettingValue", setting="appliance." + key)["value"]

        def visible(player):
            return kodi.call("Player.GetProperties", playerid=player,
                             properties=["subtitleenabled"])["subtitleenabled"]

        if phase == "restart":
            assert setting("animelanguage") == "sub" and setting("alwayssubtitles")
            player = kodi.play(dual)
            kodi.tracks(player, "eng", 240, "eng")
            kodi.stop(player)
            print("Global subtitle and anime preferences survived restart")
            return

        if phase == "second-profile":
            profile = kodi.call("Profiles.GetCurrentProfile")
            assert profile["label"] == "Language fixture second profile", profile
        assert setting("animelanguage") == "dub" and not setting("alwayssubtitles")
        player = kodi.play(anime)
        kodi.tracks(player, "eng", 240)
        kodi.wait_until(lambda: not visible(player))
        kodi.stop(player)
        if phase == "second-profile":
            print("Second Kodi profile used independent English defaults")
            return

        assert kodi.call("Settings.SetSettingValue", setting="appliance.animelanguage", value="sub")
        player = kodi.play(episode)
        kodi.tracks(player, "eng", 240)
        kodi.wait_until(lambda: not visible(player))
        kodi.stop(player)
        player = kodi.play(retry)
        kodi.tracks(player, "eng", 240)
        kodi.wait_until(lambda: not visible(player))
        kodi.stop(player)
        player = kodi.play(fallback)
        kodi.tracks(player, "jpn", 240, "eng")
        kodi.stop(player)
        player = kodi.play(film)
        kodi.tracks(player, "jpn", 240, "eng")
        kodi.stop(player)
        player = kodi.play(unknown)
        kodi.wait_until(lambda: not visible(player))
        kodi.stop(player)
        player = kodi.play(foreign)
        kodi.tracks(player, "jpn", 240, "eng")
        kodi.stop(player)
        player = kodi.play(chinese)
        kodi.tracks(player, "chi", 240, "eng")
        kodi.stop(player)
        player = kodi.play(second)
        kodi.tracks(player, "jpn", 240, "eng")
        kodi.stop(player)
        print("English default, anime original audio, foreign-only fallback and unknown audio passed")

        with ThreadingHTTPServer(("127.0.0.1", 0), Provider) as provider:
            provider.calls = Counter()
            provider.resolved_routes = []
            provider.mode = "language"
            provider.media = dual.read_bytes()
            provider.foreign = foreign.read_bytes()
            provider.discovery_started = Event()
            provider.discovery_replied = Event()
            provider.release_discovery = Event()
            provider.release_discovery.set()
            with (root / "providers.json").open("x", encoding="utf-8") as config:
                json.dump({"fixture": f"http://127.0.0.1:{provider.server_port}"}, config)
            Thread(target=provider.serve_forever, daemon=True).start()
            try:
                player = kodi.play(remote, timeout=25)
                kodi.tracks(player, "eng", 240)
                kodi.stop(player)
                assert provider.resolved_routes == [(11, 4), (20, 4)], provider.resolved_routes
                print("Skipped foreign remote audio and all alternate routes to the same file")
            finally:
                provider.shutdown()
                (root / "providers.json").unlink()

        assert kodi.call("Settings.SetSettingValue", setting="appliance.alwayssubtitles", value=True)
        player = kodi.play(dual)
        kodi.tracks(player, "eng", 240, "eng")
        kodi.call("Player.SetSubtitle", playerid=player, subtitle="off")
        kodi.wait_until(lambda: not visible(player))
        assert setting("alwayssubtitles")
        kodi.stop(player)
        player = kodi.play(dual)
        kodi.tracks(player, "eng", 240, "eng")
        kodi.stop(player)
        print("Per-play subtitle toggle left the global setting and next play unchanged")


def video_queue_check(userdata, port):
    root = userdata / "appliance"
    library = root / "library"
    library.mkdir(parents=True)
    make_language_media(root / "fixtures")
    first = root / "fixtures" / "dual.mkv"
    second = library / "movie-tmdb-900000031.mkv"
    second.touch()
    local = first.with_name("copy.mkv")
    shutil.copyfile(first, local)
    write_json(root / "index.json", {"movie:tmdb:900000031": {
        "title": "Queued Movie", "runtimeSeconds": 40, "local": [str(local)]}})

    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)

        def size():
            return kodi.call("Playlist.GetProperties", playlistid=1, properties=["size"])["size"]

        for exit_action in ("back", "stop", "osd"):
            for path in (first, second):
                kodi.call("Playlist.Add", playlistid=1, item={"file": str(path)})
            assert size() == 2
            kodi.request("Player.Open", item={"playlistid": 1, "position": 0})
            assert kodi.start() == 1
            kodi.wait_until(lambda: kodi.window() == 12005)
            if exit_action == "back":
                kodi.seek(1, 37)
                assert kodi.wait_for("Player.OnStop")["end"] is True
                assert kodi.start() == 1
                kodi.wait_until(lambda: kodi.window() == 12005)
                assert kodi.call("Player.GetProperties", playerid=1, properties=["position"])["position"] == 1
                assert size() == 2
                kodi.call("Player.PlayPause", playerid=1, play=False)
                kodi.request("Input.Back")
            elif exit_action == "stop":
                kodi.request("Player.Stop", playerid=1)
            else:
                kodi.call("Input.Up")
                kodi.wait_until(lambda: kodi.window() == 12901 and kodi.focused(602))
                assert not any(kodi.visible(control) for control in (600, 607, 70042))
                kodi.call("Input.Right")
                kodi.wait_until(lambda: kodi.focused(603))
                kodi.request("Input.Select")
            assert kodi.wait_for("Player.OnStop")["end"] is False
            kodi.wait_until(lambda: not kodi.call("Player.GetActivePlayers") and size() == 0)
            kodi.wait_until(lambda: kodi.window() == 10000)
        print("Remote video queue advanced fullscreen and cleared on paused Back, remote and OSD Stop.")


def pi3_playback_check(userdata, port):
    """Use only in a disposable Kodi install with the Pi 3 system identity."""
    root = userdata / "appliance"
    library = root / "library"
    library.mkdir(parents=True)
    (root / "index").mkdir()
    anchor = library / "episode-tmdb-900000021.s01e02.mkv"
    anchor.touch()
    write_json(root / "providers.json", {"accountMode": "local"})

    with tempfile.TemporaryDirectory() as folder:
        def video(name, width, codec="libx264", pixel_format="yuv420p"):
            path = Path(folder) / name
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                            "-i", f"testsrc2=size={width}x90:rate=10", "-t", "40", "-c:v", codec,
                            "-threads", "1", "-pix_fmt", pixel_format, "-g", "10", str(path)],
                           check=True)
            return path

        mislabeled = video("first.1080p.h264.mkv", 160, "mpeg4")
        ten_bit = video("second.1080p.h264.mkv", 180, pixel_format="yuv420p10le")
        first = video("third.mkv", 240)
        second = video("fourth.mkv", 320)
        write_json(root / "index" / "episode-tmdb-900000021.json",
                   {"title": "Return", "episode": "s01e02", "runtimeSeconds": 40,
                    "local": list(map(str, (mislabeled, ten_bit, first, second)))})
        with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
            kodi = Kodi(connection)
            player = kodi.play(mislabeled)
            assert kodi.width(player) == 160
            kodi.stop(player)
            player = kodi.play(anchor, timeout=25)
            assert kodi.width(player) == 240
            assert kodi.label("VideoPlayer.ApplianceSource").endswith("(1st Pick)")
            kodi.seek(player, 14)
            kodi.stop(player)
            kodi.wait_until(lambda: not kodi.call("Player.GetActivePlayers"))
            # Keep the last working path but change its contents under the player.
            shutil.copyfile(mislabeled, first)
            player = kodi.play(anchor, resume=True, timeout=25)
            assert kodi.width(player) == 320
            assert abs(kodi.position(player) - 14) <= 2
            assert kodi.label("VideoPlayer.ApplianceSource").endswith("(1st Pick)")
            kodi.stop(player)
            print("Pi 3 profile skipped mislabeled MPEG-4 and Hi10P, preserved resume on replacement "
                  "and played the explicit ordinary file.")
            kodi.call("Application.Quit")


def recovery_check(userdata, port, phase):
    root = userdata / "appliance"
    library = root / "library"
    episode = library / "episode-tmdb-900000002.s01e02.mkv"
    entry = {"title": "Return", "episode": "s01e02", "query": "Pilot Show", "runtimeSeconds": 40}
    index = {"episode:tmdb:900000002": entry}
    if phase == "first":
        library.mkdir(parents=True)
        episode.touch()
        write_json(root / "index.json", index)
    with tempfile.TemporaryDirectory() as folder, ThreadingHTTPServer(
            ("127.0.0.1", 0), Provider) as provider:
        media = Path(folder) / "test.mp4"
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                        "-i", "testsrc2=size=240x136:rate=10", "-t", "40", "-c:v", "mpeg4",
                        "-g", "10", "-movflags", "+faststart", str(media)], check=True)
        provider.media = media.read_bytes()
        provider.calls = Counter()
        provider.resolved_routes = []
        provider.mode = "break" if phase == "first" else "clean"
        provider.break_read = Event()
        provider.discovery_started = Event()
        provider.discovery_replied = Event()
        provider.release_discovery = Event()
        provider.release_discovery.set()
        write_json(root / "providers.json", {"fixture": f"http://127.0.0.1:{provider.server_port}"})
        Thread(target=provider.serve_forever, daemon=True).start()
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
                kodi = Kodi(connection)
                if phase == "restart":
                    player_id = kodi.play(episode, resume=True)
                    position = kodi.position(player_id)
                    assert 14 <= position <= 26, position
                    database, = (userdata / "Database").glob("MyVideos*.db")
                    with sqlite3.connect(database) as db:
                        saved, = db.execute(
                            "SELECT timeInSeconds FROM bookmark JOIN files USING (idFile) "
                            "WHERE strFilename = ? AND type = 1", (episode.name,)
                        ).fetchone()
                    assert abs(position - saved) <= 1.5, (position, saved)
                    assert provider.resolved_routes == [(20, 4)], provider.resolved_routes
                    kodi.seek(player_id, 38)
                    assert kodi.wait_for("Player.OnStop")["end"] is True
                    assert provider.resolved_routes == [(20, 4)], provider.resolved_routes
                    print(f"Restart preferred the last working file at {position}s. Clean EOF ended.")
                else:
                    player_id = kodi.play(media)
                    check_video_osd(kodi, player_id)
                    player_id = kodi.play(media)
                    kodi.seek(player_id, 38)
                    assert kodi.wait_for("Player.OnStop")["end"] is True
                    assert not provider.calls
                    player_id = kodi.play(episode)
                    kodi.seek(player_id, 15)
                    provider.break_read.set()
                    player_id = kodi.replacement(35)
                    position = kodi.position(player_id)
                    assert 14 <= position <= 26, position
                    assert kodi.label("VideoPlayer.ApplianceSource").endswith("(1st Pick)")
                    assert provider.resolved_routes == [(11, 4), (20, 4)], provider.resolved_routes
                    kodi.request("Input.Back")
                    assert kodi.wait_for("Player.OnStop")["end"] is False
                    kodi.wait_until(lambda: not kodi.call("Player.GetActivePlayers"))
                    print(f"Hard HTTP read failure resumed a distinct file at {position}s.")
                    return

                # Exercise explicit picks and immediate replay on a separate title with its own bookmark.
                provider.mode = "clean"
                provider.resolved_routes.clear()
                alternate = library / "episode-tmdb-900000012.s01e02.mkv"
                alternate.touch()
                local = Path(folder) / "local.mkv"
                subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                                "-i", "color=size=160x90:rate=10", "-t", "40",
                                "-c:v", "mpeg4", "-g", "10", str(local)], check=True)
                index["episode:tmdb:900000012"] = dict(entry, local=[str(local), str(media)])
                write_json(root / "index.json", index)
                player_id = kodi.play(alternate)
                assert kodi.label("VideoPlayer.ApplianceSource") == "Local - local.mkv (<0.01 GB) (1st Pick)"
                assert kodi.width(player_id) == 160
                kodi.seek(player_id, 14)
                player_id = kodi.try_another()
                assert kodi.label("VideoPlayer.ApplianceSource") == "Local - test.mp4 (<0.01 GB) (2nd Pick)"
                assert kodi.width(player_id) == 240
                assert abs(kodi.position(player_id) - 14) <= 2
                assert not provider.resolved_routes
                player_id = kodi.try_another()
                assert kodi.label("VideoPlayer.ApplianceSource") == (
                    "TorBox - Pilot.Show.S01.1080p.WEB-DL (<0.01 GB) (3rd Pick)")
                assert provider.resolved_routes == [(11, 4)], provider.resolved_routes
                player_id = kodi.try_another()
                assert kodi.label("VideoPlayer.ApplianceSource").endswith("(4th Pick)")
                assert provider.resolved_routes == [(11, 4), (20, 4)], provider.resolved_routes
                kodi.wait_until(lambda: kodi.window() == 12005)
                kodi.request("Input.Home")
                assert kodi.wait_for("Player.OnStop")["end"] is False
                kodi.wait_until(lambda: not kodi.call("Player.GetActivePlayers"))
                player_id = kodi.play(alternate, resume=True)
                assert kodi.width(player_id) == 160
                assert abs(kodi.position(player_id) - 14) <= 3
                kodi.stop(player_id)
                player_id = kodi.play(alternate, resume=True)
                assert kodi.width(player_id) == 160
                assert kodi.label("VideoPlayer.ApplianceSource").endswith("(1st Pick)")
                assert abs(kodi.position(player_id) - 14) <= 3
                kodi.stop(player_id)
                print("OSD replaced local and remote sources. Immediate replay kept the stopped file.")

                capped = library / "episode-tmdb-900000013.s01e02.mkv"
                capped.touch()
                missing = [str(Path(folder) / f"missing-{i}.mkv") for i in range(17)]
                index["episode:tmdb:900000013"] = dict(entry, local=missing + [str(local)])
                write_json(root / "index.json", index)
                counts = provider.calls.copy()
                kodi.call("Player.Open", item={"file": str(capped)})
                kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                assert kodi.call("Player.GetActivePlayers") == []
                assert provider.calls == counts
                # Retry is the first row, the final playable local is the third.
                kodi.call("Input.Down")
                sleep(0.1)
                kodi.call("Input.Down")
                sleep(0.1)
                kodi.request("Input.Select")
                player_id = kodi.start()
                assert kodi.width(player_id) == 160
                kodi.stop(player_id)
                assert provider.calls == counts
                print("The attempt cap stopped before discovery, and manual local selection worked.")

                retry = library / "movie-tmdb-900000014.mkv"
                retry.touch()
                repaired = Path(folder) / "repaired.mkv"
                index["movie:tmdb:900000014"] = {"local": [str(repaired)]}
                write_json(root / "index.json", index)
                kodi.call("Player.Open", item={"file": str(retry)})
                kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.window() != 12018)
                assert kodi.call("Player.GetActivePlayers") == []
                kodi.call("Player.Open", item={"file": str(retry)})
                kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                repaired.write_bytes(local.read_bytes())
                kodi.request("Input.Select")
                player_id = kodi.start()
                kodi.wait_until(lambda: kodi.window() == 12005)
                kodi.seek(player_id, 12)
                kodi.select_another()
                kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                assert "skipped" in kodi.label()
                kodi.request("Input.Select")
                kodi.start()
                # Retry can announce AV start with no playlist ID. Query the active video player.
                kodi.wait_until(lambda: kodi.window() == 12005 and kodi.call("Player.GetActivePlayers"))
                active, = kodi.call("Player.GetActivePlayers")
                assert active["type"] == "video"
                player_id = active["playerid"]
                assert abs(kodi.position(player_id) - 12) <= 3
                assert kodi.label("VideoPlayer.ApplianceSource").endswith("(1st Pick)")
                kodi.stop(player_id)
                print("Retry recovered the only skipped local file and kept its bookmark.")

                # Hold the next title in retrieval across the fullscreen transition.
                queued = library / "episode-tmdb-900000015.s01e02.mkv"
                queued.touch()
                index["episode:tmdb:900000015"] = entry
                write_json(root / "index.json", index)
                provider.discovery_started.clear()
                provider.release_discovery.clear()
                for path in (local, queued):
                    kodi.call("Playlist.Add", playlistid=1, item={"file": str(path)})
                kodi.request("Player.Open", item={"playlistid": 1, "position": 0})
                player_id = kodi.start()
                kodi.seek(player_id, 37)
                assert kodi.wait_for("Player.OnStop")["end"] is True
                assert provider.discovery_started.wait(4)
                kodi.wait_until(lambda: kodi.window() == 12018)
                provider.release_discovery.set()
                player_id = kodi.start()
                kodi.wait_until(lambda: kodi.window() == 12005)
                assert kodi.call("Player.GetProperties", playerid=1, properties=["position"])["position"] == 1
                kodi.stop(player_id)
                print("Queue advanced through delayed title retrieval.")
        finally:
            provider.break_read.set()
            provider.shutdown()


def check_video_osd(kodi, player):
    kodi.wait_until(lambda: kodi.window() == 12005)
    kodi.call("Player.PlayPause", playerid=player, play=False)
    kodi.call("Input.ExecuteAction", action="info")
    kodi.call("Input.Up")
    kodi.wait_until(lambda: kodi.window() == 12901 and kodi.focused(602))
    kodi.call("Input.ExecuteAction", action="info")
    assert not kodi.call("XBMC.GetInfoBooleans", booleans=["Player.ShowInfo"])["Player.ShowInfo"]
    assert not kodi.visible(70049)
    kodi.call("Input.Up")
    kodi.wait_until(lambda: kodi.focused(87))
    position = kodi.position(player)
    kodi.call("Input.Right")
    kodi.wait_until(lambda: kodi.position(player) >= position + 5)
    kodi.call("Input.Up")
    kodi.wait_until(lambda: kodi.window() == 12005)

    kodi.call("Input.Down")
    kodi.wait_until(lambda: kodi.focused(602))
    kodi.call("Input.Up")
    kodi.wait_until(lambda: kodi.focused(87))
    kodi.call("Input.Down")
    kodi.wait_until(lambda: kodi.focused(602))
    kodi.call("Input.Down")
    kodi.wait_until(lambda: kodi.window() == 12005)

    kodi.call("Input.Up")
    kodi.navigate("Left", lambda: kodi.focused(70057))
    assert not kodi.visible(70043) and not kodi.visible(70048)
    for window, control in ((10123, 70057), (10124, 70056), (10159, 70046)):
        kodi.navigate("Left", lambda: kodi.focused(control))
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.window() == window)
        assert not kodi.visible(29)  # No standalone Close action in live playback settings.
        kodi.call("Input.Back")
        kodi.wait_until(lambda: kodi.window() == 12901 and kodi.focused(control))
    kodi.call("Input.Down")
    kodi.wait_until(lambda: kodi.window() == 12005)
    kodi.call("Input.Down")
    kodi.wait_until(lambda: kodi.window() == 12901)
    kodi.call("Input.Back")
    kodi.wait_until(lambda: kodi.window() == 12005)
    kodi.request("Input.Back")
    assert kodi.wait_for("Player.OnStop")["end"] is False
    kodi.wait_until(lambda: not kodi.call("Player.GetActivePlayers"))
    print("OSD row exits, settings navigation, paused seek and Back to stop passed.")


def catalog_cleanup_check(userdata, port):
    """Exercise expiry against real Kodi library rows and the remote's JSON-RPC lists."""
    root = userdata / "appliance"
    movies, shows = root / "library/movies", root / "library/shows"
    index, cache, working = (root / name for name in ("index", "catalog", "working"))
    for directory in (movies, shows, index, cache, working):
        directory.mkdir(parents=True)
    anchors = {}

    def old(path, value):
        write_json(path, value)
        os.utime(path, (1_600_000_000, 1_600_000_000))

    def make(title, number, series=0):
        folder = movies
        row = {"title": title, "episode": ""}
        if series:
            folder = shows / f"tv-tmdb-{series}"
            folder.mkdir(exist_ok=True)
            (folder / "tvshow.nfo").write_text(
                f'<tvshow><title>Series {series}</title><uniqueid type="tmdb" default="true">'
                f'{series}</uniqueid></tvshow>')
            old(cache / f"tv-{series}.json", {"id": series})
            old(cache / f"tv-{series}-season-1.json", {"season_number": 1})
            row.update(episode=f"s01e{number:02}", seriesId=f"tmdb:{series}")
        elif title == "Offline":
            row["local"] = [{"path": "smb://offline.example/films/title.mkv"}]
        name = f'{"episode" if series else "movie"}-tmdb-{number}'
        anchor = folder / (name + ("." + row["episode"] if series else "") + ".mkv")
        anchor.touch()
        anchors[title] = anchor
        element = "episodedetails" if series else "movie"
        extra = f"<season>1</season><episode>{number}</episode>" if series else ""
        anchor.with_suffix(".nfo").write_text(
            f'<{element}><title>{title}</title>{extra}<uniqueid type="tmdb" default="true">'
            f'{number}</uniqueid></{element}>')
        (write_json if title == "Recent" else old)(index / (name + ".json"), row)
        (working / name).write_text("a" * 64)

    for number, title in enumerate(("Preview", "Saved", "Watched", "Resume", "Offline",
                                    "Recent", "Queued", "Real"), start=1):
        make(title, number)
    anchors["Real"].write_bytes(b"never delete real media")
    make("Gone", 11, 101)
    make("Started", 12, 102)
    make("Sampled", 13, 102)
    make("Legacy", 14, 103)
    make("SavedSeries", 15, 105)
    old(cache / "tv-104.json", {"id": 104})  # Viewed show, no episode ever opened.
    database, = (userdata / "Database").glob("MyVideos*.db")
    with sqlite3.connect(database) as db:
        db.executemany(
            "INSERT INTO path (strPath, strContent, strScraper, scanRecursive, useFolderNames, "
            "strSettings, noUpdate, exclude, allAudio) VALUES (?, ?, 'metadata.local', 0, 0, '', 0, 0, 0)",
            ((str(movies) + "/", "movies"), (str(shows) + "/", "tvshows")))
    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)
        for folder in (movies, shows):
            kodi.request("VideoLibrary.Scan", directory=str(folder) + "/", showdialogs=False)
            kodi.wait_for("VideoLibrary.OnScanFinished", 20)
        for anchor in anchors.values():
            anchor.with_suffix(".nfo").unlink()
        for nfo in shows.glob("tv-tmdb-*/tvshow.nfo"):
            nfo.unlink()

        def ids(kind):
            rows = kodi.call("VideoLibrary.Get" + kind + "s", properties=["title"])[kind.lower() + "s"]
            return {row["title"]: row[kind.lower() + "id"] for row in rows}

        films, episodes = ids("Movie"), ids("Episode")
        assert len(films) == 8 and len(episodes) == 5, (films, episodes)
        for title in ("Saved", "Legacy"):
            kodi.call("Favourites.AddFavourite", type="media", title=title, path=str(anchors[title]))
        kodi.call("Favourites.AddFavourite", type="window", window="home", title="Saved Series",
                  windowparameter="appliance://catalog/tv:tmdb:105")
        kodi.call("VideoLibrary.SetMovieDetails", movieid=films["Watched"], playcount=1)
        kodi.call("VideoLibrary.SetMovieDetails", movieid=films["Resume"],
                  resume={"position": 10, "total": 100})
        kodi.call("VideoLibrary.SetEpisodeDetails", episodeid=episodes["Started"], playcount=1)
        kodi.call("Playlist.Add", playlistid=1, item={"movieid": films["Queued"]})
        kodi.wait_until(lambda: kodi.focused(10))
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.focused(13))
        kodi.wait_until(lambda: not (cache / "tv-104.json").exists(), timeout=60)
        assert ids("Movie") == {k: v for k, v in films.items() if k != "Preview"}
        assert ids("Episode") == {k: v for k, v in episodes.items() if k not in {"Gone", "Sampled"}}
        assert len(ids("TVShow")) == 3
        for title, anchor in anchors.items():
            retain = title not in {"Preview", "Gone", "Sampled"}
            name = anchor.name.split(".")[0]
            assert anchor.exists() == retain, title
            assert (index / (name + ".json")).exists() == retain, title
            assert (working / name).exists() == retain, title
        assert sorted(p.name for p in cache.iterdir()) == [
            "tv-102-season-1.json", "tv-102.json", "tv-103-season-1.json", "tv-103.json",
            "tv-105-season-1.json", "tv-105.json"]
        print("Catalog expiry removed sampled remote titles and retained local, saved, queued and active titles.")


def library_check(userdata, port, phase):
    root = userdata / "appliance"
    movies = root / "library" / "movies"
    shows = root / "library" / "shows"
    show = shows / "Pilot Show"
    movie = movies / "movie-tmdb-900000001.mkv"
    episode = show / "episode-tmdb-900000002.s01e02.mkv"
    titles = (("movie", "Pilot Movie", movie, 15), ("episode", "Return", episode, 25))
    media = root / "fixtures" / "dual.mkv"
    alternate = media.with_name("alternate.mkv")
    database, = (userdata / "Database").glob("MyVideos*.db")

    if phase == "first":
        root.mkdir()
        movies.mkdir(parents=True)
        show.mkdir(parents=True)
        movie.touch()
        episode.touch()
        movie.with_suffix(".nfo").write_text(
            '<movie><title>Pilot Movie</title><uniqueid type="tmdb" default="true">'
            '900000001</uniqueid></movie>', encoding="utf-8")
        (show / "tvshow.nfo").write_text(
            '<tvshow><title>Pilot Show</title><uniqueid type="tmdb" default="true">'
            '900000003</uniqueid></tvshow>', encoding="utf-8")
        episode.with_suffix(".nfo").write_text(
            '<episodedetails><title>Return</title><season>1</season><episode>2</episode>'
            '<uniqueid type="tmdb" default="true">900000002</uniqueid></episodedetails>',
            encoding="utf-8")
        make_language_media(media.parent)
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", str(media),
                        "-map", "0", "-c", "copy", "-vf", "scale=320:180", "-c:v", "mpeg4",
                        "-g", "10", str(alternate)], check=True)
        entry = {"local": [str(media), str(alternate)], "originalLanguage": "ja"}
        write_json(root / "index.json", {"movie:tmdb:900000001": entry,
                                        "episode:tmdb:900000002": dict(entry, episode="s01e02")})
        # Configure only the source's scraper rows. Kodi scans and creates every title/file row.
        with sqlite3.connect(database) as db:
            db.executemany(
                "INSERT INTO path (strPath, strContent, strScraper, scanRecursive, useFolderNames, "
                "strSettings, noUpdate, exclude, allAudio) "
                "VALUES (?, ?, 'metadata.local', 0, 0, '', 0, 0, 0)",
                ((str(movies) + "/", "movies"), (str(shows) + "/", "tvshows")))

    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)
        if phase == "first":
            for folder in (movies, shows):
                kodi.request("VideoLibrary.Scan", directory=str(folder) + "/", showdialogs=False)
                kodi.wait_for("VideoLibrary.OnScanFinished", 20)
            for setting, value in (("myvideos.selectaction", 2), ("myvideos.playaction", 2),
                                   ("myvideos.extractthumb", False), ("myvideos.extractflags", False)):
                assert kodi.call("Settings.SetSettingValue", setting=setting, value=value)

        def label():
            return kodi.call("XBMC.GetInfoLabels", labels=["ListItem.Label"])["ListItem.Label"]

        def video_title():
            return kodi.call("XBMC.GetInfoLabels", labels=["ListItem.Title"])["ListItem.Title"]

        def focus(condition, direction):
            for _ in range(16):
                if condition():
                    return
                kodi.call("Input." + direction)
                sleep(0.1)
            raise AssertionError(f"Could not focus the requested item, current label={label()!r}")

        def open_videos(path):
            kodi.call("GUI.ActivateWindow", window="videos", parameters=[path])
            kodi.wait_until(lambda: kodi.window() == 10025)

        def open_home_card(route):
            kodi.call("Input.Home")
            kodi.wait_until(lambda: kodi.window() == 10000)
            if kodi.focused(10):
                kodi.call("Input.Select")
                kodi.wait_until(lambda: kodi.visible(11))
            if route == "favorite":
                kodi.open_collection(54)
                control = 20
            else:
                kodi.navigate("Back", lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
                kodi.home_row(13)
                control = 13
            kodi.navigate("Left", lambda: kodi.label(f"Container({control}).CurrentItem") == "1")
            card_title = "Pilot Show" if kind == "episode" else title
            focus(lambda: card_title in (
                kodi.label(f"Container({control}).ListItem.Label"),
                kodi.label(f"Container({control}).ListItem.Title"),
            ), "Right")

        def bookmark(anchor):
            with sqlite3.connect(database) as db:
                row = db.execute(
                    "SELECT timeInSeconds FROM bookmark JOIN files USING (idFile) "
                    "WHERE strFilename = ? AND type = 1", (anchor.name,)
                ).fetchone()
            return row[0] if row else 0

        def check_resume(anchor, expected, seek_to):
            player = kodi.start()
            kodi.tracks(player, "eng", 320)

            def at_bookmark():
                time = kodi.call("Player.GetProperties", playerid=player, properties=["time"])["time"]
                position = 60 * time["minutes"] + time["seconds"] + time["milliseconds"] / 1000
                return abs(position - expected) <= 2

            kodi.wait_until(at_bookmark, timeout=3)
            kodi.seek(player, seek_to)
            # A title switch saves progress for the outgoing title.
            kodi.stop(kodi.play(media))
            kodi.wait_until(lambda: abs(bookmark(anchor) - seek_to) <= 2)

        show_item, = kodi.call("VideoLibrary.GetTVShows")["tvshows"]
        series = f"videodb://tvshows/titles/{show_item['tvshowid']}/"
        for kind, title, anchor, seek_to in titles:
            library_item, = kodi.call("VideoLibrary.GetMovies" if kind == "movie" else
                                      "VideoLibrary.GetEpisodes", properties=["file", "uniqueid"])[kind + "s"]
            assert library_item["file"] == str(anchor), library_item
            assert library_item["uniqueid"]["tmdb"] == anchor.name.split("-")[2].split(".")[0]
            library_id = library_item[kind + "id"]
            browse = "videodb://movies/titles/" if kind == "movie" else series + "-1/"

            def detail():
                open_videos(browse)
                focus(lambda: video_title() == title, "Down")
                kodi.call("Input.ExecuteAction", action="info")
                kodi.wait_until(lambda: kodi.window() == 12003)
                kodi.request("Input.Select")

            if phase == "first":
                detail()
                player = kodi.start()
                kodi.tracks(player, "eng", 240)
                kodi.seek(player, seek_to)
                player = kodi.try_another()
                kodi.tracks(player, "eng", 320)
                kodi.wait_until(lambda: abs(kodi.position(player) - seek_to) <= 1)
                kodi.stop(player)
                kodi.wait_until(lambda: abs(bookmark(anchor) - seek_to) <= 2)
                assert kodi.call("Favourites.AddFavourite", type="media", title=title,
                                 path=str(anchor)) == "OK"
                print(f"{kind}: scanned NFO, detail Play, English audio, OSD switch and title bookmark")
                continue

            saved = bookmark(anchor)
            assert abs(saved - seek_to) <= 2, (kind, saved)
            kodi.request("Player.Open", item={kind + "id": library_id}, options={"resume": True})
            check_resume(anchor, saved, seek_to)
            print(f"{kind}: library ID resumed the saved source, tracks and {saved:.1f}s bookmark")
            for route in ("detail", "favorite", "in-progress"):
                saved = bookmark(anchor)
                if route == "detail":
                    detail()
                else:
                    open_home_card(route)
                    kodi.call("Input.Select")
                    kodi.wait_until(lambda: kodi.window() == 12003)
                    kodi.request("Input.Select")
                check_resume(anchor, saved, seek_to)
                print(f"{kind}: Estuary {route} resumed the saved source, tracks and {saved:.1f}s bookmark")


def cache_art(userdata, image, width, height, source):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                    "-i", source, "-frames:v", "1", "-threads", "1",
                    str(userdata / "Thumbnails" / image)], check=True)
    with sqlite3.connect(next((userdata / "Database").glob("Textures*.db"))) as db:
        url = "https://image.tmdb.org/t/p/w500/" + image
        row = db.execute("INSERT INTO texture(url, cachedurl) VALUES (?, ?)", (url, image))
        db.execute("INSERT INTO sizes(idtexture, size, width, height, usecount) VALUES (?, 1, ?, ?, 0)",
                   (row.lastrowid, width, height))


def home_posters_check(userdata, port):
    root = userdata / "appliance"
    root.mkdir()
    folder = userdata.parent / "Local Films"
    folder.mkdir()
    files = [folder / f"Film {i:02}.mkv" for i in range(1, 42)]
    for path in files:
        path.touch()
    write_json(root / "folders.json", {str(folder) + "/": {"unmatched": {str(p): True for p in files}}})
    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)
        kodi.wait_until(lambda: kodi.focused(10))
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.focused(11))
        assert not any(kodi.visible(control) for control in (112, 126, 153))
        for button, label in ((58, "Home"), (54, "Saved"), (55, "Local"), (57, "Watched"), (14, "Settings")):
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.focused(button))
            assert kodi.label(f"Control.GetLabel({button})").startswith(label)
        kodi.rail(54)
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceSection)") == "Saved")
        assert kodi.focused(54) and kodi.label("Window.Property(ApplianceEmpty)") == "Nothing Saved"
        kodi.call("Input.Back")
        kodi.wait_until(lambda: kodi.focused(11))
        kodi.open_collection(55)
        for index in range(1, 4):
            kodi.navigate("Right", lambda: kodi.label() == files[index].stem)
            kodi.call("Input.ContextMenu")
            kodi.wait_until(lambda: kodi.window() == 10106 and kodi.focused(1001))
            kodi.call("Input.Select")  # Mark watched.
            kodi.wait_until(lambda: kodi.focused(20) and
                            kodi.label("Container(20).ListItem.Property(ApplianceWatched)") == "true")
        kodi.open_collection(57)
        assert kodi.label("Container(20).NumItems") == "3"
        assert kodi.label("Window.Property(ApplianceActivePage)") == "57"
        kodi.sort_collection("Date Watched", "A-Z", "Up")
        assert kodi.label() == files[1].stem
        kodi.open_collection(55)
        assert kodi.label("Window.Property(ApplianceActivePage)") == "55"

        def capture():
            sleep(0.35)
            return subprocess.check_output([
                "ffmpeg", "-v", "error", "-f", "x11grab", "-video_size", "1280x720",
                "-i", os.environ["DISPLAY"], "-frames:v", "1", "-pix_fmt", "gray", "-f", "rawvideo", "-"])

        # All seven slots, including the three watched movies, still have titles.
        frame = capture()
        # The divider tapers across the header. The selected slot has both a
        # white outer edge and a dark keyline, including over a light cover.
        def rule(pixels, y, x):
            return pixels[y * 1280 + x] - pixels[(y - 1) * 1280 + x]

        assert rule(frame, 90, 130) > 30 and rule(frame, 90, 1200) < 10
        assert frame[212 * 1280 + 111] > 235 and frame[212 * 1280 + 115] < 35
        # Check the packaged Sort icon and the ring around Local, clear of its focus disc.
        assert any(max(frame[y * 1280 + 1164:y * 1280 + 1184]) > 200 for y in range(42, 63))
        # The current page outline matches the pane border. Only focus fills the disc.
        def check_ring(pixels):
            edge = pixels[395 * 1280 + 13]
            gap = pixels[395 * 1280 + 15]
            assert 25 < edge - gap < 65, (edge, gap)

        check_ring(frame)
        assert abs(frame[395 * 1280 + 13] - frame[395 * 1280 + 9]) < 20
        assert frame[256 * 1280 + 13] < 55 and frame[395 * 1280 + 20] < 70
        kodi.rail(55)
        focused = capture()
        check_ring(focused)
        assert focused[395 * 1280 + 20] > 240
        kodi.call("Input.Right")
        kodi.wait_until(lambda: kodi.focused(20))
        for index in range(7):
            x = (164 + index * 243) * 2 // 3
            assert any(max(frame[y * 1280 + x + 7:y * 1280 + x + 146]) > 180
                       for y in range(289, 311)), f"Blank Local Media slot {index + 1}"

        assert kodi.label("Window.Property(ApplianceExpandedShelf)") == "false"
        assert kodi.label("Container(20).NumItems") == str(len(files))
        kodi.wait_until(lambda: kodi.visible(49))
        # Compare the second poster's placeholder icon in rows two and three.
        # Row three brightens when scrolling brings it fully into the viewport.
        def icon_peak(frame, row):
            cy = (164 + row * 370 + 155) * 2 // 3
            return max(max(frame[y * 1280 + 320:y * 1280 + 375])
                       for y in range(max(0, cy - 10), cy + 8))

        grid = capture()
        normal, preview = icon_peak(grid, 1), icon_peak(grid, 2)
        assert 0.56 * normal < preview < 0.64 * normal, (normal, preview)
        kodi.navigate("Down", lambda: kodi.label("Container(20).CurrentItem") == "15")
        scrolled = capture()
        # Both ends of the scrollbar track stay 5% of the screen height from the edge.
        for pixels in (grid, scrolled):
            for y in (34, 38, 681, 685):
                contrast = pixels[y * 1280 + 1247] - pixels[y * 1280 + 1257]
                assert (contrast > 15) == (36 <= y < 684), (y, contrast)
        assert abs(rule(scrolled, 90, 130)) < 10
        revealed = icon_peak(scrolled, 1)
        assert abs(revealed - normal) < 10, (normal, preview, revealed)
        # Control.IsVisible reports the control itself, independently of its parents.
        assert not kodi.visible(62)  # Heading, divider and actions scroll off together.
        # The top preview clips the icon but shows the previous row's title.
        assert 135 < max(max(scrolled[y * 1280 + 260:y * 1280 + 385])
                         for y in range(51, 78)) < 165
        kodi.call("Input.Left")
        kodi.wait_until(lambda: kodi.focused(11))
        kodi.call("Input.Right")
        kodi.wait_until(lambda: kodi.focused(20))
        assert kodi.label("Container(20).CurrentItem") == "15"
        kodi.navigate("Up", lambda: kodi.label("Container(20).CurrentItem") == "1")
        kodi.wait_until(lambda: kodi.visible(62) and kodi.visible(15) and
                        kodi.visible(43) and kodi.visible(44))

        # Add five cached discovery shelves before returning Home.
        # Identical opaque artwork lets us compare both edges and their intersection.
        cache_art(userdata, "edge.jpg", 240, 360, "color=0xcccccc:size=240x360")
        cards = [{"id": 900020000 + i, "media_type": "movie", "title": f"Movie {i}",
                  "name": f"Show {i}", "original_language": "en", "release_date": "2000-01-01",
                  "poster_path": "/edge.jpg" if i != 7 else ""} for i in range(1, 12)]
        write_json(root / "home.json", {"feeds": {
            "/discover/movie?sort_by=popularity.desc&with_original_language=en": {"results": cards},
            "/discover/tv?sort_by=popularity.desc&with_original_language=en": {"results": cards},
            "/trending/all/day": {"results": cards},
            "/discover/movie?with_genres=28&with_original_language=en": {"results": cards[:3]},
            "/discover/movie?with_genres=35&with_original_language=en": {"results": cards[:7]},
        }})
        write_json(root / "providers.json", {"accountMode": "online", "catalogFixture": "http://127.0.0.1:1"})
        kodi.rail(58)
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.focused(24) and kodi.visible(47))
        assert kodi.label("Window.Property(ApplianceActivePage)") == "58"
        assert kodi.label("Window.Property(ApplianceExpandedShelf)") == "false"
        assert kodi.label("Window.Property(ApplianceMoreArt24)").endswith("/edge.jpg")
        assert not kodi.label("Window.Property(ApplianceMoreArt34)")
        kodi.call("Input.Left")
        kodi.wait_until(lambda: kodi.focused(11) and not kodi.visible(47))
        kodi.call("Input.Back")
        kodi.wait_until(lambda: kodi.focused(24) and kodi.visible(47))
        kodi.navigate("Right", lambda: kodi.label("Container(24).CurrentItem") == "7")
        frame = capture()
        # At 720p row two starts at y=395 and the third peeks in at y=661.
        # Stay above the grid icon and away from the gutter at x=1229.
        full, right = frame[418 * 1280 + 130], frame[418 * 1280 + 1250]
        bottom, corner = frame[700 * 1280 + 130], frame[700 * 1280 + 1250]
        assert full > 180 and abs(right - full) < 5, (full, right)
        assert 0.57 * full < bottom < 0.63 * full and abs(corner - bottom) < 5, (bottom, corner)

        def check_grid(pixels, cy):
            # Four bright squares on a dark circle, with the center gap still visible.
            assert pixels[cy * 1280 + 1255] < 80
            for x in (1249, 1261):
                for y in (cy - 6, cy + 6):
                    assert pixels[y * 1280 + x] > 240, (x, y)

        assert rule(frame, 83, 130) > 30 and rule(frame, 83, 1200) < 10
        check_grid(frame, 238)
        kodi.call("Input.Right")
        kodi.wait_until(lambda: kodi.focused(824))
        kodi.call("Input.Right")
        flipped = capture()
        assert kodi.focused(824) and flipped[238 * 1280 + 1255] > 240
        assert all(flipped[y * 1280 + x] < 60 for x in (1249, 1261) for y in (232, 244))
        kodi.call("Input.Left")
        kodi.wait_until(lambda: kodi.focused(24))
        assert kodi.label("Container(24).CurrentItem") == "7"
        kodi.call("Input.Right")
        kodi.wait_until(lambda: kodi.focused(824))
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.focused(20))
        kodi.call("Input.Back")
        kodi.wait_until(lambda: kodi.focused(24))
        assert kodi.label("Container(24).CurrentItem") == "7"
        kodi.call("Input.Down")
        kodi.wait_until(lambda: kodi.focused(25))
        assert kodi.label("Container(25).CurrentItem") == "7"
        active = capture()
        check_grid(active, 503)
        assert abs(active[418 * 1280 + 1250] - bottom) < 5
        assert abs(active[216 * 1280 + 1255] - full) < 5
        # Sample inside the circle and just beyond its curved edge.
        assert active[503 * 1280 + 1238] < 65
        assert abs(active[486 * 1280 + 1238] - bottom) < 5
        kodi.call("Input.Right")
        kodi.wait_until(lambda: kodi.focused(825))
        kodi.call("Input.Back")
        kodi.wait_until(lambda: kodi.focused(25))
        kodi.call("Input.Right")
        kodi.wait_until(lambda: kodi.focused(825))
        kodi.call("Input.Up")
        kodi.wait_until(lambda: kodi.focused(24))
        assert kodi.label("Container(24).CurrentItem") == "7"
        kodi.call("Input.Down")
        kodi.wait_until(lambda: kodi.focused(25))
        kodi.call("Input.Left")
        kodi.wait_until(lambda: kodi.label("Container(25).CurrentItem") == "6")
        idle = capture()
        for y in (418, 497, 503):
            assert abs(idle[y * 1280 + 1255] - full) < 5

        kodi.call("Input.Down")
        kodi.wait_until(lambda: kodi.focused(28))
        # Action is shorter. Preserve column six until the viewer moves left.
        kodi.call("Input.Down")
        kodi.wait_until(lambda: kodi.focused(33))
        assert kodi.label("Container(33).CurrentItem") == "3"
        kodi.call("Input.Up")
        kodi.wait_until(lambda: kodi.focused(28))
        assert kodi.label("Container(28).CurrentItem") == "6"
        kodi.call("Input.Down")
        kodi.wait_until(lambda: kodi.focused(33))
        kodi.call("Input.Left")
        kodi.wait_until(lambda: kodi.label("Container(33).CurrentItem") == "2")
        kodi.call("Input.Down")
        kodi.wait_until(lambda: kodi.focused(34))
        assert kodi.label("Container(34).CurrentItem") == "2"
        previous = capture()
        assert not kodi.visible(47)
        assert abs(previous[30 * 1280 + 130] - bottom) < 5
        kodi.navigate("Up", lambda: kodi.focused(24))
        kodi.wait_until(lambda: kodi.visible(47))
        kodi.call("Application.Quit")


def home_check(userdata, port, phase):
    root = userdata / "appliance"
    folder = Path.home() / "M4 Fixture Movies"
    media = folder / "A Fixture Movie.mkv"
    duplicate = folder / "A Fixture Movie (2026) {tmdb-900000004}.mkv"
    unmatched = folder / "Needs a match.mkv"
    title = media.stem
    if phase == "first":
        assert not root.exists(), root
        folder.mkdir()
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                        "-i", "color=red:size=160x90:rate=10", "-t", "40", "-c:v", "mpeg4",
                        "-g", "10", str(media)], check=True)
        media.with_suffix(".nfo").write_text(
            f'<movie><title>{title}</title><uniqueid type="tmdb" default="true">'
            '900000004</uniqueid></movie>', encoding="utf-8")
        shutil.copyfile(media, duplicate)
        shutil.copyfile(media, unmatched)
        # Exercise Local Media sorting across two grid rows.
        for number in range(8):
            (folder / f"Z Extra {number}.mkv").touch()
        series = folder / "Fixture Show"
        series.mkdir()
        (series / "tvshow.nfo").write_text(
            '<tvshow><title>Fixture Show</title><uniqueid type="tmdb" default="true">'
            '900000005</uniqueid></tvshow>', encoding="utf-8")
        for n, name in enumerate(("First", "Second"), start=1):
            episode = series / f"Fixture Show.S01E{n:02}.{name}.mkv"
            shutil.copyfile(media, episode)
            episode.with_suffix(".nfo").write_text(
                f'<episodedetails><title>{name}</title><season>1</season><episode>{n}</episode>'
                f'<uniqueid type="tmdb" default="true">{900000005 + n}</uniqueid></episodedetails>',
                encoding="utf-8")

    with (ThreadingHTTPServer(("127.0.0.1", 0), Provider) as provider,
          socket.create_connection(("127.0.0.1", port), timeout=10) as connection):
        provider.calls = Counter()
        Thread(target=provider.serve_forever, daemon=True).start()
        kodi = Kodi(connection)
        anchor = root / "library" / "movies" / "movie-tmdb-900000004.mkv"
        row = root / "index" / "movie-tmdb-900000004.json"

        def press(control=None, window=None):
            if control is not None:
                kodi.wait_until(lambda: kodi.focused(control))
            kodi.request("Input.Select")
            if window is not None:
                kodi.wait_until(lambda: kodi.window() == window)

        def movies():
            return kodi.call("VideoLibrary.GetMovies", properties=["file", "uniqueid", "resume"]).get(
                "movies", [])

        def episodes():
            return kodi.call("VideoLibrary.GetEpisodes", properties=["file", "uniqueid", "resume"]).get(
                "episodes", [])

        def result_focused():
            return kodi.focused(20) and kodi.label("Container(20).ListItem.Label") == title

        def media_folders():
            kodi.rail(14)
            press(14, 12000)
            assert kodi.label() == "Playback"
            kodi.navigate("Down", lambda: kodi.label() == "Media Folders")
            press()
            kodi.wait_until(lambda: kodi.label() == "Add Folder")

        def add_folder():
            media_folders()
            press(window=10126)
            if phase == "first":
                kodi.navigate("Down", lambda: kodi.label().startswith("Add Network Location"))
                press(window=10128)
                kodi.navigate("Down", lambda: kodi.focused(28))
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.window() == 10126)
                kodi.navigate("Up", lambda: kodi.label() == "Home Folder")
            else:
                kodi.navigate("Down", lambda: kodi.label() == "Home Folder")
            press()
            kodi.navigate("Down", lambda: kodi.label() == folder.name)
            press()
            kodi.wait_until(lambda: str(folder) in kodi.label("Control.GetLabel(412)"))
            assert kodi.label("Control.GetLabel(413)") == "Designate Media Folder"
            kodi.call("Input.Left")
            press(413)
            kodi.wait_for("VideoLibrary.OnScanFinished", 20)
            kodi.wait_until(lambda: len(episodes()) == 2)

        def match_file():
            media_folders()
            kodi.navigate("Down", lambda: folder.name in kodi.label())
            press()
            kodi.navigate("Down", lambda: kodi.label() == "Unmatched Files")
            press()
            kodi.wait_until(lambda: kodi.label() == unmatched.name)
            for expected in ("Unmatched Files", str(folder) + "/", "Media Folders"):
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label() == expected)
            press()
            kodi.wait_until(lambda: kodi.label() == "Add Folder")
            kodi.navigate("Down", lambda: folder.name in kodi.label())
            press()
            kodi.navigate("Down", lambda: kodi.label() == "Unmatched Files")
            press()
            kodi.wait_until(lambda: kodi.label() == unmatched.name)
            press()
            kodi.navigate("Down", lambda: kodi.label() == "Match Title")
            press()
            kodi.navigate("Down", lambda: kodi.label() == title)
            press(window=10000)
            kodi.wait_until(lambda: str(unmatched) in row.read_text(encoding="utf-8"))

        def set_stream_cap(label):
            kodi.rail(14)
            press(14, 12000)
            kodi.navigate("Down", lambda: kodi.label() == "Playback")
            press()
            kodi.wait_until(lambda: kodi.label() == "Source Quality")
            kodi.navigate("Down", lambda: kodi.label() == "File Size Limit")
            press()
            kodi.navigate("Down", lambda: kodi.label() == label)
            press()
            kodi.wait_until(lambda: kodi.label() == "File Size Limit")
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label() == "Playback")
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.focused(14))

        try:
            kodi.wait_until(lambda: kodi.window() == 10000)
            if phase == "first":
                kodi.wait_until(lambda: kodi.label("Control.GetLabel(46)") == "Initial Setup")
                # Removed windows and pointer bindings must also disappear from the remote API.
                def names(type_id):
                    schema = kodi.call("JSONRPC.Introspect", filter={"type": "type", "id": type_id})
                    return set(schema["types"][type_id]["enums"])

                windows = names("GUI.Window")
                assert {"home", "filebrowser", "osdvideosettings", "osdaudiosettings",
                        "osdsubtitlesettings", "contextmenu"} <= windows
                assert not windows.intersection({"settings", "systemsettings", "skinsettings",
                                                 "tvguide", "weather", "filemanager"})
                actions = names("Input.Action")
                assert "contextmenu" in actions and "rightclick" not in actions
                assert kodi.focused(10)  # Local setup is available before the navigation rail.
                assert kodi.visible(61)  # Setup logo stays fixed.
                assert kodi.call("Application.GetProperties", properties=["name"])["name"] == "Coldi"
                press(10, 10000)
                kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
                kodi.wait_until(lambda: kodi.focused(11) and not kodi.visible(15))
                assert all(kodi.visible(button) for button in (54, 55, 57))
                assert kodi.label("Container(13).NumItems") in ("", "0")
                kodi.wait_until(lambda: not kodi.visible(113))
                kodi.rail(14)
                press(14, 12000)
                assert kodi.label() == "Playback"
                press()
                kodi.wait_until(lambda: kodi.label() == "Source Quality")
                press()
                kodi.wait_until(lambda: kodi.label() == "Balanced")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label() == "Source Quality")
                kodi.navigate("Down", lambda: kodi.label() == "Always Enable Subtitles")
                assert kodi.label("ListItem.Property(ApplianceToggle)") == "off"
                press()
                kodi.wait_until(lambda: kodi.label("ListItem.Property(ApplianceToggle)") == "on")
                assert kodi.call("Settings.GetSettingValue", setting="appliance.alwayssubtitles")["value"]
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label() == "Playback")
                kodi.navigate("Down", lambda: kodi.label() == "Recommendations")
                press()
                kodi.wait_until(lambda: kodi.label() == "Ignore Family and Kids History")
                assert kodi.label("ListItem.Property(ApplianceToggle)") == "off"
                press()
                kodi.wait_until(lambda: kodi.label("ListItem.Property(ApplianceToggle)") == "on")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label() == "Recommendations")
                kodi.navigate("Down", lambda: kodi.label() == "Backup")
                press()
                kodi.wait_until(lambda: kodi.label() == "Backup Folder")
                kodi.navigate("Down", lambda: kodi.label() == "Restore")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label() == "Backup")
                kodi.navigate("Down", lambda: kodi.label() == "Power")
                press(window=10111)
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label() == "Power")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.focused(14))
                assert not kodi.visible(19)
            else:
                kodi.wait_until(lambda: kodi.focused(13))
                assert kodi.call("Settings.GetSettingValue", setting="appliance.alwayssubtitles")["value"]
                assert kodi.call("Settings.GetSettingValue", setting="appliance.excludefamily")["value"]
                settings = ElementTree.parse(userdata / "guisettings.xml")
                assert settings.findtext(".//setting[@id='appliance.localsort']") == "watched"
                saved, = movies()

            add_folder()
            movie, = movies()
            assert movie["file"] == str(anchor) and movie["uniqueid"]["tmdb"] == "900000004", movie
            assert anchor.stat().st_size == 0 and anchor.with_suffix(".nfo").is_file()
            entry = json.loads(row.read_text(encoding="utf-8"))
            expected_paths = {str(media), str(duplicate)}
            if phase == "restart":
                expected_paths.add(str(unmatched))
            assert {copy["path"] for copy in entry["local"]} == expected_paths, entry
            assert {item["uniqueid"]["tmdb"] for item in episodes()} == {"900000006", "900000007"}
            # Give discovery a valid route so removing the media tests the local-only gate.
            write_json(root / "providers.json", {"fixture": f"http://127.0.0.1:{provider.server_port}"})
            write_json(row, dict(entry, query="Pilot Show"))

            if phase == "first":
                # Separate the three orderings even on a fast, single-second import.
                folder_index = root / "folders.json"
                sources = json.loads(folder_index.read_text())
                added = sources[str(folder) + "/"]["unmatched"]
                assert isinstance(added[str(unmatched)], str)
                added[str(unmatched)] = "2099-01-01 12:00:00"
                write_json(folder_index, sources)
                recent = episodes()[0]["episodeid"]
                kodi.call("VideoLibrary.SetEpisodeDetails", episodeid=recent,
                          lastplayed="2026-01-01 12:00:00")
                kodi.open_collection(55)
                assert kodi.label("Container(20).NumItems") == "11"
                assert not kodi.visible(47)
                assert kodi.label("Control.GetLabel(15)") == "Local Media"
                assert kodi.label("Container(20).ListItem.Label") == title
                assert kodi.visible(44)
                kodi.call("Input.Up")
                press(44, 12000)
                assert kodi.label() == "A-Z"
                kodi.navigate("Down", lambda: kodi.label() == "Date Added")
                press(window=10000)
                assert kodi.label("Container(20).ListItem.Label") == unmatched.stem
                press(44, 12000)
                assert kodi.label() == "Date Added"
                kodi.navigate("Down", lambda: kodi.label() == "Date Watched")
                press(window=10000)
                kodi.call("Input.Down")
                kodi.wait_until(lambda: kodi.focused(20))
                assert kodi.label("Container(20).NumItems") == "11"
                assert kodi.label("Container(20).ListItem.Label") == "Fixture Show"
                kodi.call("VideoLibrary.SetEpisodeDetails", episodeid=recent, lastplayed="",
                          playcount=0)
                press(20)
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")
                press(20)
                kodi.wait_until(lambda: kodi.label("Container(20).NumItems") == "2")
                assert kodi.label("Container(20).ListItem.Label") == "S01E01  First"
                kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == "S01E02  Second")
                press(20, 12003)
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.focused(20))
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Fixture Show")
                kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == unmatched.stem)
                press(20, 12003)
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.focused(20))
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
                match_file()
                kodi.rail()
                press(11, 10103)
                kodi.check_keyboard_rows()
                kodi.call("Input.Right")
                assert kodi.label("Control.GetLabel(140)").lower() == "a"
                press(140)
                kodi.navigate("Right", lambda: kodi.focused(309))
                kodi.navigate("Up", lambda: kodi.focused(300))
                press(300, 10000)
                kodi.wait_until(result_focused)
                assert kodi.label("Container(20).ListItem.Property(ApplianceDownloaded)") == "true"
                press(20, 12003)
                assert kodi.visible(14) and not kodi.visible(15)
                # Offline refresh can reassign an indexed file to a library title.
                # Cancelling it must leave every copy unchanged.
                before = row.read_bytes()
                kodi.navigate("Right", lambda: kodi.focused(19))
                press(19, 12000)
                kodi.wait_until(lambda: kodi.label().startswith("Match Title"))
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.window() == 10000)
                assert row.read_bytes() == before
                kodi.wait_until(result_focused)
                replacement = folder / "Replacement (2026) {tmdb-900000004}.mkv"
                duplicate.rename(replacement)
                media_folders()
                kodi.navigate("Down", lambda: folder.name in kodi.label())
                press()
                kodi.wait_until(lambda: kodi.label() == "Rescan Folder")
                press(window=10000)
                kodi.wait_until(lambda: str(replacement) in row.read_text() and
                                str(duplicate) not in row.read_text())
                kodi.wait_until(lambda: not kodi.label("Window.Property(ApplianceImport)"))
                assert movies()[0]["movieid"] == movie["movieid"]
                replacement.rename(duplicate)
                kodi.rail()
                kodi.call("Input.Right")
                kodi.wait_until(result_focused)
                press(20, 12003)
                press(8)
                player = kodi.start()
                assert kodi.width(player) == 160
                kodi.seek(player, 15)
                kodi.stop(player)
                kodi.wait_until(lambda: abs(movies()[0]["resume"]["position"] - 15) <= 2)
                assert not provider.calls, provider.calls
            else:
                assert movie["movieid"] == saved["movieid"] and movie["resume"] == saved["resume"]
                kodi.home_row(13)
                assert kodi.visible(113)
                assert kodi.label("Container(13).ListItem.Label") == title
                progress = kodi.label("Container(13).ListItem.PercentPlayed")
                assert int(progress) > 0
                kodi.open_collection(55)
                assert kodi.label("Container(20).ListItem.Label") == title
                assert kodi.label("Container(20).ListItem.PercentPlayed") == progress
                kodi.call("Input.Back")
                press(13, 12003)
                kodi.wait_until(lambda: kodi.visible(5018))
                assert kodi.label("ListItem.PercentPlayed") == progress
                press(8)
                player = kodi.start()
                assert abs(kodi.position(player) - saved["resume"]["position"]) <= 2
                kodi.stop(player)

                missing = folder.with_name(folder.name + " offline")
                folder.rename(missing)
                try:
                    kodi.call("Player.Open", item={"movieid": movie["movieid"]})
                    kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                    assert "Retry" in kodi.label()
                    kodi.call("Input.Select")
                    sleep(0.6)
                    kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                    assert not provider.calls, provider.calls
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.window() != 12018)
                finally:
                    missing.rename(folder)
                kodi.stop(kodi.play(media))
                kodi.call("Input.Home")
                kodi.wait_until(lambda: kodi.window() == 10000)
                set_stream_cap("2 GB")

                episode = next(item for item in episodes() if item["uniqueid"]["tmdb"] == "900000007")
                second_row = root / "index" / "episode-tmdb-900000007.json"
                second = json.loads(second_row.read_text(encoding="utf-8"))
                write_json(second_row, dict(second, title="Return", query="Pilot Show"))
                write_json(root / "providers.json", {
                    "fixture": f"http://127.0.0.1:{provider.server_port}", "accountMode": "online",
                })
                kodi.call("Player.Open", item={"episodeid": episode["episodeid"]})
                player = kodi.start()
                kodi.seek(player, 12)
                kodi.stop(player)
                assert not provider.calls, provider.calls
                first = next(item for item in episodes() if item["uniqueid"]["tmdb"] == "900000006")
                kodi.call("Player.Open", item={"episodeid": first["episodeid"]})
                player = kodi.start()
                kodi.seek(player, 7)
                kodi.stop(player)
                kodi.wait_until(lambda: all(
                    abs(item["resume"]["position"] - expected) <= 2
                    for item, expected in zip(sorted(episodes(), key=lambda item: item["file"]), (7, 12))))

                provider.media = media.read_bytes()
                provider.mode = "capped"
                provider.discovery_started = Event()
                provider.discovery_replied = Event()
                provider.release_discovery = Event()
                provider.release_discovery.set()
                missing_episode = Path(second["local"][0]["path"])
                moved_episode = missing_episode.with_suffix(".missing")
                missing_episode.rename(moved_episode)
                try:
                    kodi.call("Player.Open", item={"episodeid": episode["episodeid"]})
                    kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                    assert provider.calls == {"discover": 1, "list": 1}, provider.calls
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.window() != 12018)
                finally:
                    moved_episode.rename(missing_episode)

                media_folders()
                kodi.navigate("Down", lambda: folder.name in kodi.label())
                press()
                kodi.navigate("Down", lambda: kodi.label() == "Remove Folder")
                press(window=10100)
                kodi.navigate("Right", lambda: kodi.focused(11))
                press(11, 10000)
                kodi.wait_until(lambda: not json.loads(row.read_text(encoding="utf-8"))["local"])
                kodi.rail(55)
                press(55)
                kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceSection)") == "Local Media"
                                and kodi.label("Window.Property(ApplianceEmpty)"))
                assert kodi.label("Container(20).NumItems") in ("", "0")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
                retained, = movies()
                assert retained["movieid"] == saved["movieid"]
                assert abs(retained["resume"]["position"] - saved["resume"]["position"]) <= 2
                assert len(episodes()) == 2
                print("Home restart: stream cap excluded remote candidates and folder removal kept titles")

                set_stream_cap("Unlimited")
                provider.mode = "clean"
                provider.resolved_routes = []
                kodi.call("Player.Open", item={"episodeid": episode["episodeid"]})
                player = kodi.start()
                kodi.seek(player, 24)
                kodi.stop(player)
                kodi.wait_until(lambda: any(
                    item["episodeid"] == episode["episodeid"] and
                    abs(item["resume"]["position"] - 24) <= 2 for item in episodes()))
                assert provider.calls["resolve"] == 1, provider.calls
                assert kodi.call("Favourites.AddFavourite", type="media", title="Second",
                                 path=episode["file"]) == "OK"
                add_folder()
                for setting in ("myvideos.selectaction", "myvideos.playaction"):
                    assert kodi.call("Settings.SetSettingValue", setting=setting, value=2)
                kodi.open_collection(54)
                assert kodi.label("Container(20).ListItem.Label") == "Fixture Show"
                assert kodi.label("Container(20).ListItem.PercentPlayed") in ("", "0")
                press(20, 12003)
                kodi.wait_until(lambda: kodi.visible(5018))
                progress = kodi.label("ListItem.PercentPlayed")
                assert int(progress) > 0
                press(8)
                player = kodi.start()
                assert abs(kodi.position(player) - 24) <= 2
                kodi.stop(player)
                assert provider.calls["resolve"] == 1, provider.calls
                kodi.wait_until(lambda: kodi.window() == 10000)
                kodi.navigate("Back", lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
                kodi.home_row(13)
                kodi.navigate("Left", lambda: kodi.label("Container(13).ListItem.Label") == "Fixture Show")
                assert kodi.label("Container(13).ListItem.PercentPlayed") in ("", "0")
                press(13, 12003)
                assert kodi.label("ListItem.Title") == "Second"
                kodi.navigate("Right", lambda: kodi.focused(18))
                assert kodi.label("Control.GetLabel(18)").startswith("Mark Watched")
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.focused(13))
                kodi.open_collection(55)
                kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == "Fixture Show")
                press(20)
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")
                press(20)
                kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == "S01E02  Second")
                kodi.call("Input.ContextMenu")
                kodi.wait_until(lambda: kodi.window() == 10106)
                kodi.navigate("Down", lambda: kodi.focused(1003))
                assert kodi.label("Control.GetLabel(1003)") == "Set Unwatched"
                kodi.call("Input.Select")
                kodi.wait_until(lambda: kodi.window() == 10000)
                kodi.navigate("Back", lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
                kodi.home_row(13)
                kodi.wait_until(lambda: kodi.label("Container(13).ListItem.Label") == "Fixture Show")
                assert next(item for item in episodes() if item["episodeid"] == episode["episodeid"]
                            )["resume"]["position"] == 0
                kodi.open_collection(54)
                assert kodi.label("Container(20).ListItem.Label") == "Fixture Show"
                assert kodi.label("Container(20).ListItem.PercentPlayed") == "0"
                kodi.open_collection(55)
                kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == "Fixture Show")
                # The offline import has no catalog episode count yet.
                assert kodi.label("Container(20).ListItem.PercentPlayed") == "0"
                assert kodi.label("Container(20).ListItem.Property(ApplianceWatched)") != "true"
                press(20)
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")
                press(20)
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "S01E01  First")
                assert 0 < int(kodi.label("Container(20).ListItem.PercentPlayed")) < int(progress)
                kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == "S01E02  Second")
                assert kodi.label("Container(20).ListItem.PercentPlayed") == "0"
                print("Home restart: episode reset retained Saved and another episode's progress")
                print("Home restart: added a local copy after remote playback and resumed from Saved")
            print(f"Home {phase}: indexed movie and episodes, detail, bookmark and local-first play")
        finally:
            provider.shutdown()


def smb_folder_check(userdata, port):
    source = "smb://127.0.0.1:1445/appliance/"
    with (tempfile.TemporaryDirectory(prefix="appliance-smb-") as directory,
          socket.create_connection(("127.0.0.1", port), timeout=10) as connection):
        root = Path(directory)
        root.chmod(0o755)
        share = root / "share"
        share.mkdir(mode=0o755)
        media = share / "SMB Fixture.mkv"
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                        "-i", "color=red:size=160x90:rate=10", "-t", "40", "-c:v", "mpeg4",
                        str(media)], check=True)
        nested = share / "Season 1"
        nested.mkdir(mode=0o755)
        episode = nested / "Unmatched.S01E01.mkv"
        shutil.copyfile(media, episode)
        config = root / "smb.conf"
        config.write_text(f"""[global]
    interfaces = lo
    bind interfaces only = yes
    smb ports = 1445
    map to guest = Bad User
    pid directory = {root}
    lock directory = {root}
    state directory = {root}
    cache directory = {root}
    private dir = {root}
    log file = {root}/samba.log
[appliance]
    path = {share}
    guest ok = yes
    guest only = yes
    read only = yes
""", encoding="utf-8")
        kodi = Kodi(connection)
        server = None

        def ready():
            try:
                with socket.create_connection(("127.0.0.1", 1445), timeout=0.3):
                    return True
            except OSError:
                return False

        def start_share():
            nonlocal server
            assert not ready(), "SMB fixture port is already in use"
            server = subprocess.Popen(
                ["smbd", "--foreground", "--no-process-group", "--configfile", str(config)],
                start_new_session=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                kodi.wait_until(ready)
            except AssertionError as error:
                log = root / "samba.log"
                raise AssertionError(log.read_text() if log.exists() else server.poll()) from error

        def stop_share():
            nonlocal server
            if server and server.poll() is None:
                os.killpg(server.pid, signal.SIGTERM)
                server.wait(timeout=5)
            server = None

        def select(window=None):
            kodi.request("Input.Select")
            if window:
                kodi.wait_until(lambda: kodi.window() == window)

        def folders():
            kodi.rail(14)
            select(12000)
            kodi.navigate("Down", lambda: kodi.label() == "Media Folders")
            select()
            kodi.wait_until(lambda: kodi.label() == "Add Folder")

        def library_movie():
            movies, = kodi.call("VideoLibrary.GetMovies", properties=["resume"])["movies"]
            return movies

        try:
            start_share()
            kodi.wait_until(lambda: kodi.focused(10))
            select(10000)
            folders()
            select(10126)
            kodi.wait_until(lambda: kodi.label("Control.GetLabel(413)") == "Designate Media Folder")
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.focused(450))
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label() == "Add Folder")
            assert not (userdata / "appliance/folders.json").exists()
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label() == "Media Folders")
            kodi.navigate("Down", lambda: kodi.label() == "Backup")
            select()
            kodi.wait_until(lambda: kodi.label() == "Backup Folder")
            select(10126)
            kodi.wait_until(lambda: kodi.label("Control.GetLabel(413)") == "Designate Backup Folder")
            kodi.navigate("Down", lambda: kodi.label() == source)
            select()
            kodi.wait_until(lambda: source in kodi.label("Control.GetLabel(412)"))
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label() == source)
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label() == "Backup Folder")
            assert not (userdata / "appliance/backup.json").exists()
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label() == "Backup")
            kodi.navigate("Up", lambda: kodi.label() == "Media Folders")
            select()
            kodi.wait_until(lambda: kodi.label() == "Add Folder")
            select(10126)
            kodi.navigate("Down", lambda: kodi.label() == source)
            select()
            kodi.wait_until(lambda: source in kodi.label("Control.GetLabel(412)"))
            kodi.call("Input.Left")
            kodi.wait_until(lambda: kodi.focused(413))
            select()
            # No metadata, history or catalog lookup is needed to browse or play a file.
            kodi.wait_until(lambda: kodi.window() == 10000 and
                            (userdata / "appliance/folders.json").exists())
            kodi.open_collection(55)
            assert kodi.label("Container(20).NumItems") == "2"
            kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == "Unmatched")
            select()
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == episode.stem)
            select(12003)
            select()
            player = kodi.start()
            file = kodi.call("Player.GetItem", playerid=player, properties=["file"])["item"]["file"]
            assert file == source + "Season 1/" + episode.name, file
            kodi.stop(player)
            kodi.call("Input.Home")
            kodi.wait_until(lambda: kodi.window() == 10000)

            media.with_suffix(".nfo").write_text(
                '<movie><title>SMB Fixture</title><uniqueid type="tmdb" default="true">'
                '900000020</uniqueid></movie>', encoding="utf-8")
            folders()
            kodi.navigate("Down", lambda: kodi.label() == source)
            select()
            kodi.wait_until(lambda: kodi.label() == "Rescan Folder")
            select()
            kodi.wait_for("VideoLibrary.OnScanFinished", 20)
            row_path = userdata / "appliance/index/movie-tmdb-900000020.json"
            previous = row_path.read_bytes()
            row = json.loads(previous)
            assert row["local"][0]["path"] == source + media.name, row
            item = {"movieid": library_movie()["movieid"]}
            kodi.call("Player.Open", item=item)
            player = kodi.start()
            kodi.seek(player, 10)
            kodi.stop(kodi.play(media))
            kodi.wait_until(lambda: abs(library_movie()["resume"]["position"] - 10) <= 2)
            saved = library_movie()

            stop_share()
            kodi.call("Input.Home")
            folders()
            kodi.navigate("Down", lambda: kodi.label() == source)
            select()
            kodi.wait_until(lambda: kodi.label() == "Rescan Folder")
            select(10000)
            kodi.wait_until(lambda: "No titles added" in
                            kodi.label("Window.Property(ApplianceImport)"), timeout=20)
            assert row_path.read_bytes() == previous and library_movie() == saved
            start_share()
            kodi.call("Player.Open", item=item, options={"resume": True})
            player = kodi.start()
            assert abs(kodi.position(player) - 10) <= 2
            kodi.stop(player)
            print("SMB folder: read-only import, offline rescan retained the title and resume after recovery")
        finally:
            stop_share()


def account_check(userdata, port, phase):
    class AccountProvider(Provider):
        def answer(self, status, **response):
            self.reply(status, json.dumps(response).encode(), "application/json")

        def do_GET(self):
            path = urlsplit(self.path).path
            if path == "/v1/api/user/auth/device/start":
                self.server.calls["start"] += 1
                self.answer(200, success=True, data={
                    "device_code": "fixture-private-code", "code": "123456",
                    "verification_url": "https://torbox.app/oauth/device?app=PiMediaAppliance",
                    "friendly_verification_url": "https://tor.box/link",
                    "interval": 1, "expires_in": 20,
                })
            elif path == "/v1/api/user/me":
                token = self.headers["Authorization"]
                self.server.calls["me"] += 1
                accepted = token in {"Bearer fixture-token", "Bearer replacement-token"}
                self.answer(200 if accepted else 403, success=accepted)
            else:
                super().do_GET()

        def do_POST(self):
            assert self.path == "/v1/api/user/auth/device/token", self.path
            assert self.headers["Content-Type"] == "application/json"
            assert json.loads(self.rfile.read(int(self.headers["Content-Length"]))) == {
                "device_code": "fixture-private-code",
            }
            self.server.calls["poll"] += 1
            self.server.polled.set()
            assert self.server.release.wait(5)
            status, response = self.server.replies.pop(0)
            self.answer(status, **response)

    path = userdata / "appliance" / "providers.json"
    with (ThreadingHTTPServer(("127.0.0.1", 0), AccountProvider) as provider,
          socket.create_connection(("127.0.0.1", port), timeout=10) as connection):
        provider.calls = Counter()
        provider.polled = Event()
        provider.release = Event()
        provider.release.set()
        Thread(target=provider.serve_forever, daemon=True).start()
        kodi = Kodi(connection)
        initial = {"fixture": f"http://127.0.0.1:{provider.server_port}",
                   "prowlarr": "http://example.invalid", "prowlarrKey": "synthetic"}

        def read_account():
            return json.loads(path.read_text(encoding="utf-8"))

        def select(window):
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.window() == window)

        def open_account(setup=False):
            if setup:
                kodi.navigate("Down", lambda: kodi.focused(16))
                select(12000)
            else:
                kodi.rail(14)
                select(12000)
                kodi.navigate("Down", lambda: kodi.label() == "TorBox Account")
                kodi.request("Input.Select")
                kodi.wait_until(lambda: kodi.label() == "Link by Phone")

        try:
            kodi.wait_until(lambda: kodi.window() == 10000)
            if phase == "local-restart":
                kodi.wait_until(lambda: kodi.focused(11))
                assert read_account()["accountMode"] == "local"
                assert "torboxKey" not in read_account()
                return
            if phase == "online-restart":
                kodi.wait_until(lambda: kodi.focused(11))
                online = read_account()
                write_json(path, dict(online, fixture=initial["fixture"]))
                open_account()
                kodi.navigate("Down", lambda: kodi.label().startswith("Unlink TorBox"))
                select(10000)
                kodi.wait_until(lambda: read_account() == dict(initial, accountMode="local"))
                return

            path.parent.mkdir()
            write_json(path, initial)
            pending = (400, {"success": False, "error": "DEVICE_CODE_NOT_USED"})
            expired = (404, {"success": False, "error": "ITEM_NOT_FOUND"})
            success = (200, {"success": True,
                             "data": {"access_token": "fixture-token", "token_type": "Bearer"}})

            open_account(setup=True)
            provider.replies = [pending, expired]
            select(10101)
            kodi.wait_until(lambda: kodi.window() == 12002)
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.window() == 10000)
            assert read_account() == initial
            assert provider.calls["poll"] == 2

            open_account(setup=True)
            provider.replies = [success]
            provider.release.clear()
            provider.polled.clear()
            select(10101)
            assert provider.polled.wait(5)
            assert kodi.label("Window(progressdialog).Property(ApplianceTorBoxQr)") == "true"
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.window() == 10000)
            provider.release.set()
            kodi.wait_until(lambda: not provider.replies)
            assert read_account() == initial and provider.calls["me"] == 0

            open_account(setup=True)
            provider.replies = [pending, success]
            select(10101)
            kodi.wait_until(lambda: kodi.focused(11))
            assert read_account() == dict(initial, torboxKey="fixture-token", accountMode="online")
            assert path.stat().st_mode & 0o777 == 0o600

            for token in ("invalid-token", "replacement-token"):
                open_account()
                kodi.navigate("Down", lambda: kodi.label() == "Enter API Key")
                select(10103)
                kodi.check_keyboard_rows(password=True)
                kodi.request("Input.SendText", text=token, done=True)
                if token == "invalid-token":
                    kodi.wait_until(lambda: kodi.window() == 12002)
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.label() == "Enter API Key")
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.label() == "TorBox Account")
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.window() == 10000)
                    assert read_account()["torboxKey"] == "fixture-token"
                else:
                    kodi.wait_until(lambda: read_account()["torboxKey"] == token)
            print("Account: pending/expiry, canceled late reply, device link and manual relink")
        finally:
            provider.release.set()
            provider.shutdown()


def gui_resolution_check(port, phase):
    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)
        if phase == "first":
            kodi.wait_until(lambda: kodi.focused(10))
            kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.focused(11))
        kodi.rail(14)
        kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.window() == 12000)
        kodi.navigate("Down", lambda: kodi.label() == "GUI Resolution")
        current = "Limit to 1080p" if phase == "capped" else "Match Display"

        def open_options():
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() == current)

        def change():
            kodi.call("Input.Up" if phase == "capped" else "Input.Down")
            kodi.wait_until(lambda: kodi.label() != current)
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.window() == 10100)

        open_options()
        kodi.call("Input.Select")  # Reselecting the current option never restarts.
        kodi.wait_until(lambda: kodi.label() == "GUI Resolution")
        if phase == "restored":
            return
        open_options()
        change()
        kodi.call("Input.Back")
        kodi.wait_until(lambda: kodi.label() == "GUI Resolution")
        open_options()  # Cancellation must preserve the previous choice.
        change()
        kodi.navigate("Right", lambda: kodi.focused(11))
        kodi.request("Input.Select")  # The harness checks exit code 65 before relaunch.


def screensaver_4k_check(port):
    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)
        kodi.wait_until(lambda: kodi.focused(10))
        kodi.call("Input.Select")
        kodi.wait_until(lambda: kodi.focused(11))
        assert (kodi.label("System.ScreenWidth"), kodi.label("System.ScreenHeight")) == ("3840", "2160")
        kodi.call("GUI.ActivateScreenSaver")
        sleep(3)  # Allow the opening fade to finish under software GL.
        active = "System.ScreenSaverActive"
        assert kodi.call("XBMC.GetInfoBooleans", booleans=[active])[active]
        frame = subprocess.check_output([
            "ffmpeg", "-v", "error", "-f", "x11grab", "-draw_mouse", "0", "-video_size", "3840x2160",
            "-i", os.environ["DISPLAY"], "-frames:v", "1", "-pix_fmt", "rgb24", "-f", "rawvideo", "-"])

        # The gradient must be continuous across both edges of the 1080p skin rectangle.
        def pixel(x, y):
            offset = (3840 * y + x) * 3
            return frame[offset:offset + 3]

        def step(a, b):
            return max(abs(i - j) for i, j in zip(a, b))

        assert all(max(pixel(x, y)) > 8 for x in (1, 3838) for y in (1, 2158))
        vertical = max(step(pixel(1919, y), pixel(1920, y)) for y in range(50, 1050, 10))
        horizontal = max(step(pixel(x, 1079), pixel(x, 1080)) for x in range(50, 1900, 10))
        assert max(vertical, horizontal) <= 5, (vertical, horizontal)
        print(f"4K screensaver gradient passed, largest RGB steps {vertical} and {horizontal}")
        kodi.call("Application.Quit")


def screensaver_check(userdata, port):
    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        kodi = Kodi(connection)

        def active():
            key = "System.ScreenSaverActive"
            return kodi.call("XBMC.GetInfoBooleans", booleans=[key])[key]

        def setting(key):
            return kodi.call("Settings.GetSettingValue", setting=key)["value"]

        kodi.wait_until(lambda: kodi.focused(10))
        kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.focused(11))
        kodi.rail(14)
        kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.window() == 12000)
        kodi.navigate("Down", lambda: kodi.label() == "Screensaver")
        kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.label() == "Enable Slideshow Folder")
        kodi.navigate("Down", lambda: kodi.label() == "On After")
        assert setting("screensaver.time") == 5
        assert kodi.label("ListItem.Property(ApplianceValue)") == "5 minutes"
        for value, label in [(15, "15 minutes"), (0, "Never"), (1, "1 minute"), (5, "5 minutes")]:
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() in ("1 minute", "5 minutes", "15 minutes", "Never"))
            kodi.navigate("Down", lambda: kodi.label() == label)
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() == "On After")
            assert setting("screensaver.time") == value
            assert kodi.label("ListItem.Property(ApplianceValue)") == label
        kodi.navigate("Down", lambda: kodi.label() == "Slide Duration")
        assert setting("appliance.slideduration") == 5
        assert kodi.label("ListItem.Property(ApplianceValue)") == "5 minutes"
        for value, label in [(15, "15 minutes"), (60, "1 hour"), (720, "12 hours"),
                             (1, "1 minute"), (5, "5 minutes")]:
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() != "Slide Duration")
            kodi.navigate("Down", lambda: kodi.label() == label)
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() == "Slide Duration")
            assert setting("appliance.slideduration") == value
            assert setting("screensaver.time") == 5
            assert kodi.label("ListItem.Property(ApplianceValue)") == label
        kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.label() == "5 minutes")
        kodi.navigate("Down", lambda: kodi.label() == "15 minutes")
        kodi.request("Input.Back")
        kodi.wait_until(lambda: kodi.label() == "Slide Duration")
        assert setting("appliance.slideduration") == 5
        kodi.navigate("Down", lambda: kodi.label() == "Preview")
        kodi.request("Input.Select")
        kodi.wait_until(active)
        sleep(1)
        kodi.call("Input.Back")
        kodi.wait_until(lambda: not active() and kodi.label() == "Preview")
        kodi.request("Input.Back")
        kodi.wait_until(lambda: kodi.label() == "Screensaver")
        kodi.request("Input.Back")
        kodi.wait_until(lambda: kodi.window() == 10000)
        print("Screensaver settings and preview passed")

        tracks = []
        for title in ("First", "Second"):
            # The null ALSA sink can consume an hour of audio in under two minutes.
            # Sparse PCM keeps the fixture small and gives the idle timer time to fire.
            path = userdata.parent / (title + ".wav")
            size = 44100 * 4 * 3600
            with path.open("wb") as output:
                output.write(struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + size, b"WAVE",
                                         b"fmt ", 16, 1, 2, 44100, 44100 * 4, 4, 16, b"data", size))
                output.truncate(44 + size)
            tracks.append(str(path))
        kodi.call("Playlist.Clear", playlistid=0)
        for path in tracks:
            kodi.call("Playlist.Add", playlistid=0, item={"file": path})
        kodi.request("Player.Open", item={"playlistid": 0})
        kodi.wait_for("Player.OnAVStart")
        start = monotonic()
        kodi.wait_until(lambda: kodi.window() == 12006)
        kodi.wait_until(active, timeout=19)
        elapsed = monotonic() - start
        assert 13 < elapsed < 19, elapsed
        kodi.call("Application.SetVolume", volume=48)
        kodi.call("Input.ExecuteAction", action="volumeup")
        assert active()
        kodi.request("Input.ExecuteAction", action="skipnext")
        kodi.wait_for("Player.OnAVStart")
        sleep(1)
        assert active()
        assert kodi.call("Player.GetItem", playerid=0, properties=["file"])["item"]["file"] == tracks[1]
        kodi.call("Input.Back")
        kodi.wait_until(lambda: not active())
        kodi.stop(0)
        print(f"Audio screensaver activated in {elapsed:.1f}s and stayed on through volume and skip")


def remote_settings_check(userdata, port, host, phase):
    web_port = 19125
    host = host or socket.gethostbyname(socket.gethostname())
    assert not host.startswith("127."), "Pass the non-loopback IPv4 address with --remote-host"

    def http(method, **params):
        body = {"jsonrpc": "2.0", "method": method, "params": params, "id": 1}
        request = Request(f"http://{host}:{web_port}/jsonrpc", data=json.dumps(body).encode(),
                          headers={"Content-Type": "application/json"})
        with urlopen(request, timeout=3) as response:
            reply = json.load(response)
        assert "result" in reply, reply
        return reply["result"]

    def assert_closed():
        try:
            http("JSONRPC.Ping")
        except HTTPError:
            raise AssertionError("Disabled remote still accepts HTTP")
        except URLError:
            pass
        else:
            raise AssertionError("Disabled remote still accepts HTTP")
        deadline = monotonic() + 3
        while True:
            try:
                with socket.create_connection((host, port), timeout=2):
                    pass
            except ConnectionRefusedError:
                return
            assert monotonic() < deadline, "Disabled remote still accepts LAN TCP"
            sleep(0.05)

    def open_remote(kodi):
        kodi.rail(14)
        kodi.request("Input.Select")
        kodi.wait_until(lambda: kodi.window() == 12000)
        kodi.navigate("Down", lambda: kodi.label() == "iOS Remote")
        kodi.request("Input.Select")

    if phase != "restart":
        with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
            kodi = Kodi(connection)
            kodi.wait_until(lambda: kodi.window() == 10000 and (kodi.focused(10) or kodi.focused(16)))
            first_run_offer = kodi.focused(16)  # Native network settings available and connected.
            assert kodi.call("Settings.SetSettingValue", setting="services.webserverport", value=web_port)
            assert_closed()
            kodi.navigate("Down", lambda: kodi.focused(10))
            kodi.request("Input.Select")
            if first_run_offer:
                kodi.wait_until(lambda: kodi.window() == 12000)
                kodi.navigate("Down", lambda: kodi.label() == "Enable iOS Remote")
            else:
                kodi.wait_until(lambda: kodi.focused(11))
                open_remote(kodi)
                kodi.wait_until(lambda: kodi.label() == "Enable iOS Remote")
            # One explicit enable action rebinds to the LAN and closes this connection.
            kodi.request("Input.Select")

    deadline = monotonic() + 10
    while True:
        try:
            connection = socket.create_connection((host, port), timeout=2)
            break
        except ConnectionRefusedError:
            if monotonic() >= deadline:
                raise
            sleep(0.1)
    with connection:
        kodi = Kodi(connection)
        assert http("JSONRPC.Ping") == "pong"
        if phase != "restart":
            kodi.wait_until(lambda: kodi.window() == 12002)
            settings = ElementTree.parse(userdata / "guisettings.xml")
            assert settings.findtext(".//setting[@id='services.webserverauthentication']") == "false"
            assert settings.findtext(".//setting[@id='services.esallinterfaces']") in (None, "false")
            http("Input.Back")
            if not first_run_offer:
                kodi.wait_until(lambda: kodi.label() == "Connection Details")
                http("Input.Back")
                kodi.wait_until(lambda: kodi.label() == "iOS Remote")
                http("Input.Back")
            kodi.wait_until(lambda: kodi.window() == 10000)
        kodi.rail()

        # The remote receives keyboard announcements on TCP and sends keys over HTTP.
        http("Input.Select")
        assert kodi.wait_for("Input.OnInputRequested")["type"] == "keyboard"
        http("Input.SendText", text="phone fixture", done=True)
        kodi.wait_for("Input.OnInputFinished")
        kodi.wait_until(lambda: kodi.window() == 10000)
        http("Input.Back")
        kodi.wait_until(lambda: kodi.focused(11))
        http("Input.Select")
        assert kodi.wait_for("Input.OnInputRequested")["value"] == ""
        http("Input.Back")
        kodi.wait_for("Input.OnInputFinished")
        kodi.wait_until(lambda: kodi.window() == 10000)
        if phase == "first":
            print("iOS HTTP and TCP keyboard checks passed; remote remains enabled for restart")
            return

        open_remote(kodi)
        kodi.navigate("Down", lambda: kodi.label() == "Disable iOS Remote")
        kodi.request("Input.Select")
        connection.settimeout(8)
        while connection.recv(4096):
            pass
    assert_closed()
    print("iOS remote: password-free HTTP, TCP keyboard submit/cancel, and LAN revocation verified")


def catalog_check(userdata, port):
    # Keep artwork requests on the disposable profile, including when the
    # desktop has no network. Use distinct portrait and landscape test cards.
    for name in ("season", "still1", "still2", "fixture", "series"):
        width, height = (320, 180) if name.startswith("still") else (240, 360)
        cache_art(userdata, name + ".jpg", width, height, f"testsrc2=size={width}x{height}")
    # Unlike trending, TMDb's single-type lists omit media_type.
    feeds = {("/3/discover/movie", ""): 24, ("/3/discover/tv", ""): 25,
             ("/3/discover/movie", "28"): 33, ("/3/discover/movie", "35"): 34,
             ("/3/discover/movie", "878"): 35, ("/3/discover/movie", "99"): 36,
             ("/3/movie/top_rated", ""): 37, ("/3/tv/top_rated", ""): 38,
             ("/3/discover/tv", "18"): 39, ("/3/discover/tv", "9648"): 40,
             ("/3/discover/tv", "16"): 45}
    movie = {"id": 900000010, "media_type": "movie", "title": "Catalog Movie",
             "release_date": "2026-01-01", "runtime": 105, "original_language": "en"}
    show = {"id": 900000011, "media_type": "tv", "name": "Catalog Show",
            "number_of_seasons": 1, "number_of_episodes": 2,
            "seasons": [{"id": 900000012, "name": "Season 1", "season_number": 1,
                         "episode_count": 2, "poster_path": "/season.jpg"}],
            "original_language": "ja", "genres": [{"id": 16}]}
    episodes = [{"id": 900000013 + i, "name": name, "season_number": 1, "episode_number": i,
                 "runtime": 24, "air_date": f"2026-01-0{i}", "still_path": f"/still{i}.jpg"}
                for i, name in enumerate(("Arrival", "Return"), start=1)]

    local_movie = dict(movie, id=900000051, title="Local Movie", poster_path="/fixture.jpg")
    ambiguous_movies = [{"id": 900000060 + i, "title": "Ambiguous", "release_date": date}
                        for i, date in enumerate(("1998-01-01", "2024-01-01"))]
    movie_details = []
    local_show = dict(show, id=900000052, name="Local Show", poster_path="/series.jpg")
    local_episodes = [dict(row, id=900000053 + i) for i, row in enumerate(episodes)]
    lookups = Counter()
    page_requests = Counter()
    movie_attempts = []
    bulk_ids = range(900010000, 900010249)

    class CatalogProvider(Provider):
        def do_GET(self):
            url = urlsplit(self.path)
            params = parse_qs(url.query)
            feed = feeds.get((url.path, params.get("with_genres", [""])[0]))
            if url.path == "/3/tv/900000011/recommendations":
                assert params.get("page") == ["1"]
                return self.reply(429, b"{}", "application/json", [("Retry-After", "7200")])
            if url.path.endswith("/videos"):
                # Synthetic IDs only. This fixture exercises discovery and TV
                # navigation without opening a connection to a video host.
                identifier = int(url.path.split("/")[3])
                response = {"id": identifier, "results": []}
                if url.path in ("/3/movie/900000010/videos", "/3/tv/900000011/season/1/videos"):
                    response["results"].append({
                        "site": "YouTube", "type": "Trailer", "name": "Official Trailer",
                        "official": True, "iso_639_1": "en", "key": "TestVideo01",
                    })
            elif url.path == "/3/trending/all/day":
                self.server.trending_requests += 1
                if self.server.trending_requests == 1:
                    return self.reply(503, b"{}", "application/json")
                response = {"results": [movie, show, dict(movie, id=3, original_language="fr"),
                                        dict(movie, id=4, original_language=""),
                                        {"media_type": "person", "original_language": "en"}]}
            elif feed == 45:
                assert params["with_original_language"] == ["ja"]
                response = {"results": [dict(show, genre_ids=[16]),
                                        dict(show, id=5, genre_ids=[18]),
                                        dict(show, id=6, original_language="en", genre_ids=[16])]}
            elif feed:
                page = int(params.get("page", ["1"])[0])
                field = "name" if feed in (25, 38, 39, 40) else "title"
                card = {"id": 900001000 + 10 * feed + page, field: f"Shelf {feed} page {page}"}
                card["original_language"] = "en"
                cards = [dict(card, id=1, original_language="de"), card]
                if url.path.startswith("/3/discover/"):
                    assert params["with_original_language"] == ["en"]
                if feed == 24:
                    assert params["with_original_language"] == ["en"]
                    assert params["sort_by"] == ["popularity.desc"]
                    cards.extend({"id": 900002000 + i, "title": f"Popular {i}",
                                  "original_language": "en"} for i in range(1, 20))
                if feed == 25:
                    # Two sparse pages with one duplicate make exactly seven real
                    # titles, filling the shelf without a grid cue.
                    if page == 2:
                        cards[1] = dict(card, id=card["id"] - 1)
                    cards.extend(dict(card, id=900003000 + i, name=f"Last show {i}")
                                 for i in range(3 * page - 2, 3 * page + 1))
                if feed == 40:
                    cards.extend(dict(card, id=900004000 + page * 100 + i, name=f"Show {page}.{i}")
                                 for i in range(1, 20))
                    page_requests[page] += 1
                if field == "title":
                    for entry in cards:
                        entry["release_date"] = "2000-01-01"
                    cards.insert(0, dict(card, id=98, release_date="2099-01-01"))
                if feed == 35:
                    cards.clear()
                    self.server.empty_requested.set()
                response = {"page": page, "total_pages": {25: 2, 40: 5}.get(feed, 1),
                            "results": cards}
            elif url.path.startswith("/3/movie/90001"):
                identifier = int(url.path.rsplit("/", 1)[1])
                assert identifier in bulk_ids
                response = {"id": identifier, "title": f"Bulk Movie {identifier}"}
            elif url.path == "/3/search/movie":
                if params["query"] == ["release alias"]:
                    response = {"results": []}
                elif params["query"] == ["local movie"]:
                    assert params["primary_release_year"] == ["2026"], params
                    if params.get("page") == ["2"]:
                        response = {"page": 2, "total_pages": 2, "results": [
                            dict(local_movie, popularity=8.75),
                            dict(local_movie, id=2, popularity=99, release_date="2000-01-01")]}
                        return self.reply(200, json.dumps(response).encode(), "application/json")
                    movie_attempts.append(monotonic())
                    if len(movie_attempts) == 1:
                        return self.reply(429, b"{}", "application/json", [("Retry-After", "2")])
                    if len(movie_attempts) == 2:
                        return self.reply(503, b"{}", "application/json")
                    response = {"page": 1, "total_pages": 2, "results": [
                        dict(local_movie, id=1, popularity=8.25)]}
                else:
                    assert params["query"] == ["ambiguous"], params
                    response = {"results": ambiguous_movies}
            elif url.path in ("/3/movie/900000060", "/3/movie/900000061"):
                movie_details.append(url.path)
                response = ambiguous_movies[int(url.path[-1])]
            elif url.path == "/3/search/tv":
                assert params["query"] == ["local show"], params
                lookups["show"] += 1
                response = {"results": [dict(local_show, id=3, popularity=2),
                                        dict(local_show, popularity=10),
                                        dict(local_show, id=4, popularity=10)]}
            elif url.path == "/3/tv/900000052/season/1":
                lookups["season"] += 1
                response = {"episodes": local_episodes}
            elif url.path == "/3/search/multi":
                query, = params["query"]
                if query.lower() == "ambiguous":
                    response = {"results": []}
                elif query == "stale":
                    self.server.started.set()
                    assert self.server.release.wait(5)
                    response = {"results": [dict(movie, title="Stale Catalog Movie")]}
                else:
                    assert query.lower() == "catalog", query
                    if params.get("page") == ["2"]:
                        response = {"page": 2, "total_pages": 2, "results": [
                            movie, dict(movie, id=900000099, title="Another Catalog Movie")]}
                    else:
                        response = {"page": 1, "total_pages": 2,
                                    "results": [movie, movie, show, {"media_type": "person"}]}
            else:
                # An animated co-production can have English as its original language.
                if url.path in ("/3/movie/900000010", "/3/tv/900000011"):
                    assert params.get("append_to_response") == ["keywords"]
                series_detail = dict(show, original_language="en",
                                     keywords={"results": [{"id": 210024}]})
                response = {"/3/movie/900000010": movie, "/3/tv/900000011": series_detail,
                            "/3/tv/900000011/season/1": {"season_number": 1, "episodes": episodes}}[url.path]
            self.reply(200, json.dumps(response).encode(), "application/json")

    with (ThreadingHTTPServer(("127.0.0.1", 0), CatalogProvider) as provider,
          socket.create_connection(("127.0.0.1", port), timeout=10) as connection):
        provider.release = Event()
        provider.started = Event()
        provider.empty_requested = Event()
        provider.trending_requests = 0
        Thread(target=provider.serve_forever, daemon=True).start()
        root = userdata / "appliance"
        write_json(root / "providers.json", {
            "accountMode": "online", "catalogFixture": f"http://127.0.0.1:{provider.server_port}",
        })
        kodi = Kodi(connection)

        def select(window):
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.window() == window)

        def search(query):
            kodi.wait_until(lambda: kodi.focused(11))
            select(10103)
            assert not kodi.label("Control.GetLabel(312).index(1)")
            kodi.request("Input.SendText", text=query, done=True)
            kodi.wait_until(lambda: kodi.window() == 10000)

        def focus_title(label):
            kodi.navigate("Right", lambda: kodi.label("Container(20).ListItem.Label") == label)

        def expand_shelf(control, last_title):
            assert kodi.label(f"Container({control}).NumItems") == "7"
            assert kodi.label(f"Window.Property(ApplianceMore{control})") == "true"
            kodi.navigate("Right", lambda: kodi.label(f"Container({control}).ListItem.Label") == last_title)
            assert kodi.focused(control)
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.focused(800 + control))
            kodi.call("Input.Select")
            kodi.wait_until(lambda: kodi.focused(20))

        def card_action(label):
            kodi.request("Input.ContextMenu")
            kodi.wait_until(lambda: kodi.window() == 10106)
            assert kodi.label("Control.GetLabel(1001)") == label
            select(10000)

        def records(kind):
            return kodi.call(f"VideoLibrary.Get{kind}", properties=["file", "uniqueid"]).get(
                kind.lower(), [])

        try:
            search("stale")
            assert provider.started.wait(5)
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
            provider.release.set()
            kodi.wait_until(lambda: kodi.visible(29))
            kodi.wait_until(lambda: kodi.label("Container(28).NumItems") == "1", timeout=12)
            assert provider.trending_requests == 2 and not kodi.visible(29)
            kodi.wait_until(lambda: kodi.focused(24))
            assert not kodi.label("Window.Property(ApplianceQuery)")
            assert kodi.label("Control.GetLabel(11)").startswith("Search (")
            assert not kodi.visible(112) and not kodi.visible(113)
            for control in (24, 25):
                kodi.wait_until(lambda: kodi.visible(100 + control))
                if control == 25:
                    kodi.call("Input.Down")
                kodi.wait_until(lambda: kodi.focused(control))
                if control == 24:
                    assert kodi.label("Container(24).ListItem.Label") == "Shelf 24 page 1"
                    expand_shelf(24, "Popular 6")
                    assert kodi.label("Container(20).NumItems") == "20"
                    assert kodi.label("Window.Property(ApplianceParent)") == "Home"
                    # A 20-title catalog spans three rows with two fully visible.
                    assert kodi.label("Container(20).NumPages") == "2"
                    assert not kodi.visible(49)
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.focused(24))
            # Down follows the seventh poster. Move left so Up must override the
            # previous selection in Popular Movies, then change column again.
            assert kodi.label("Container(25).NumItems") == "7"
            assert kodi.label("Container(25).ListItem.Label") == "Last show 6"
            kodi.call("Input.Left")
            kodi.wait_until(lambda: kodi.label("Container(25).ListItem.Label") == "Last show 5")
            kodi.call("Input.Up")
            kodi.wait_until(lambda: kodi.focused(24))
            assert kodi.label("Container(24).ListItem.Label") == "Popular 5"
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.label("Container(24).ListItem.Label") == "Popular 6")
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.focused(25))
            assert kodi.label("Container(25).ListItem.Label") == "Last show 6"
            assert kodi.label("Window.Property(ApplianceMore25)") != "true"
            kodi.call("Input.Right")
            assert kodi.focused(25)
            assert not kodi.visible(126)
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.focused(28))
            assert kodi.label("Container(28).ListItem.Label") == "Catalog Movie"
            assert not kodi.visible(48)

            # Stay in column seven through short rows and an empty genre.
            for control in (33, 34, 36, 37, 38, 39, 40):
                kodi.wait_until(lambda: kodi.visible(100 + control))
                kodi.call("Input.Down")
                kodi.wait_until(lambda: kodi.focused(control))
                expected = "Show 1.6" if control == 40 else f"Shelf {control} page 1"
                assert kodi.label(f"Container({control}).ListItem.Label") == expected
            assert provider.empty_requested.is_set() and not kodi.visible(135)
            expand_shelf(40, "Show 1.6")
            assert kodi.label("Container(20).ListItem.Label") == "Shelf 40 page 1"
            # Fetch beyond the first screen immediately. Two Downs start
            # another page without stealing focus or requiring a paging card.
            kodi.wait_until(lambda: kodi.label("Container(20).NumItems") == "40")
            assert not kodi.visible(49)
            assert page_requests[3] == 0
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Show 1.7")
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.label("Container(20).NumItems") == "60")
            assert kodi.label("Container(20).ListItem.Label") == "Show 1.14"
            # Append two more pages while scrolling down the grid.
            kodi.navigate("Down", lambda: kodi.label("Container(20).ListItem.Label") == "Show 5.18")
            kodi.call("Input.Down")
            assert kodi.label("Container(20).ListItem.Label") == "Show 5.18"
            assert page_requests == Counter(range(1, 6))
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.focused(40))
            assert kodi.label("Container(40).ListItem.Label") == "Show 1.6"
            kodi.call("Input.Up")
            kodi.wait_until(lambda: kodi.focused(39))
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.focused(40))
            assert kodi.label("Container(40).ListItem.Label") == "Show 1.6"
            kodi.wait_until(lambda: kodi.visible(145))
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.focused(45))
            assert kodi.label("Container(45).NumItems") == "1"
            assert kodi.label("Container(45).ListItem.Label") == "Catalog Show"
            card_action("Save")
            kodi.wait_until(lambda: len(kodi.call("Favourites.GetFavourites")["favourites"] or []) == 1)
            assert not kodi.visible(112)
            kodi.open_collection(54)
            assert kodi.label("Container(20).NumItems") == "1"
            assert kodi.label("Container(20).ListItem.Label") == "Catalog Show"
            kodi.rail()
            kodi.wait_until(lambda: not kodi.visible(15))

            search("Catalog")
            kodi.wait_until(lambda: kodi.focused(20))
            assert kodi.label("Control.GetLabel(11)").startswith("Search (")
            assert kodi.label("Control.GetLabel(15)") == "“Catalog”"
            kodi.wait_until(lambda: kodi.label("Container(20).NumItems") == "3")
            assert kodi.label("Container(20).ListItem.Label") == "Catalog Movie"
            assert not kodi.visible(49)
            focus_title("Another Catalog Movie")
            assert kodi.label("Control.GetLabel(11)").startswith("Search (")
            assert kodi.label("Control.GetLabel(15)") == "“Catalog”"
            assert kodi.label("Container(20).NumItems") == "3"
            kodi.navigate("Left", lambda: kodi.label("Container(20).ListItem.Label") == "Catalog Movie")
            card_action("Save")
            select(12003)
            assert kodi.label("Window.Property(ApplianceTitle)") == "true"
            assert kodi.label("Control.GetLabel(151)").endswith("1hr 45min"), kodi.label("Control.GetLabel(151)")
            assert not kodi.visible(14) and not kodi.visible(15)
            # The synopsis and full metadata remain accessible above Play.
            for direction, target in (("Up", 139), ("Up", 151), ("Right", 139), ("Down", 8)):
                kodi.call("Input." + direction)
                kodi.wait_until(lambda: kodi.focused(target))
            kodi.wait_until(lambda: kodi.visible(11))
            assert kodi.label("Control.GetLabel(11)").startswith("Trailer"), kodi.label("Control.GetLabel(11)")
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.focused(11))
            kodi.navigate("Right", lambda: kodi.focused(16))
            assert kodi.label("Control.GetLabel(16)").startswith("Unsave")
            select(12003)
            kodi.wait_until(lambda: kodi.label("Control.GetLabel(16)").startswith("Save"))
            saved, = records("Movies")
            assert saved["uniqueid"]["tmdb"] == "900000010", saved
            movie["overview"] = "Revised catalog description"
            kodi.navigate("Right", lambda: kodi.focused(19))
            select(10000)
            kodi.wait_until(lambda: kodi.call("VideoLibrary.GetMovieDetails", movieid=saved["movieid"],
                                              properties=["plot"])["moviedetails"]["plot"] == movie["overview"])

            focus_title("Catalog Show")
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")
            assert kodi.label("Window.Property(ApplianceActivePage)") == "0"
            assert kodi.label("Control.GetLabel(15)") == "Catalog Show"
            assert kodi.label("Window.Property(ApplianceParent)") == "Search Results"
            assert kodi.label("Window.Property(ApplianceBrowsingShow)") == "true"
            assert kodi.visible(22) and kodi.visible(42)
            kodi.wait_until(lambda: kodi.visible(51))
            assert kodi.label("Control.GetLabel(51)").startswith("Trailer"), kodi.label("Control.GetLabel(51)")
            kodi.call("Input.Up")
            kodi.wait_until(lambda: kodi.focused(51))
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.focused(21))
            kodi.navigate("Right", lambda: kodi.focused(50))
            assert kodi.label("Control.GetLabel(50)").startswith("Unsave Show")
            select(10000)
            kodi.wait_until(lambda: kodi.label("Control.GetLabel(50)").startswith("Save Show"))
            kodi.rail()
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.focused(51))
            kodi.navigate("Down", lambda: kodi.focused(20))
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "1. Arrival")
            assert kodi.label("Control.GetLabel(15)") == "Season 1"
            assert kodi.label("Window.Property(ApplianceParent)") == "Catalog Show"
            kodi.wait_until(lambda: kodi.visible(51))
            kodi.call("Input.Up")
            kodi.wait_until(lambda: kodi.focused(51))
            kodi.navigate("Right", lambda: kodi.focused(50))
            assert kodi.label("Control.GetLabel(50)").startswith("Save Show")
            select(10000)
            kodi.wait_until(lambda: kodi.label("Control.GetLabel(50)").startswith("Unsave Show"))
            kodi.call("Input.Down")
            kodi.wait_until(lambda: kodi.focused(20))
            for index, episode in enumerate(episodes):
                focus_title(f"{index + 1}. {episode['name']}")
                assert kodi.label("Container(20).ListItem.Property(ApplianceEpisodeCard)") == "true"
                assert "season.jpg" in kodi.label("Container(20).ListItem.Art(poster)")
                assert f"still{index + 1}.jpg" in kodi.label("Container(20).ListItem.Art(thumb)")
                select(12003)
                assert kodi.label("Control.GetLabel(151)").endswith("24min"), kodi.label("Control.GetLabel(151)")
                assert not kodi.visible(11)  # No season trailer in episode details.
                kodi.navigate("Right", lambda: kodi.focused(16))
                if index == 0:
                    assert kodi.label("Control.GetLabel(16)").startswith("Unsave Show")
                    select(12003)
                    kodi.wait_until(lambda: kodi.label("Control.GetLabel(16)").startswith("Save Show"))
                    select(12003)
                kodi.wait_until(lambda: kodi.label("Control.GetLabel(16)").startswith("Unsave Show"))
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.window() == 10000)

            second = next(item["episodeid"] for item in records("Episodes")
                          if item["uniqueid"]["tmdb"] == str(episodes[1]["id"]))
            kodi.call("VideoLibrary.SetEpisodeDetails", episodeid=second,
                      resume={"position": 360.0, "total": 1440.0})
            for label in ("Season 1", "Catalog Show"):
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == label)
                assert kodi.label("Container(20).ListItem.PercentPlayed") == "13", label
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
            assert kodi.label("Control.GetLabel(11)").startswith("Search (")
            # One partially watched episode should seed the parent show.
            state = root / "recommendations" / "state.json"
            kodi.wait_until(lambda: state.exists() and json.loads(state.read_text())["next"] > time() + 7100)
            assert json.loads(state.read_text())["selected"] == ["tv:tmdb:900000011"]
            assert not kodi.visible(127)
            kodi.open_collection(54)
            assert kodi.label("Container(20).NumItems") == "1"
            assert kodi.label("Container(20).ListItem.Label") == "Catalog Show"
            assert kodi.label("Container(20).ListItem.PercentPlayed") == "13"
            select(10000)
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")

            select(10000)
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "1. Arrival")
            assert kodi.label("Container(20).ListItem.PercentPlayed") in ("", "0")
            focus_title("2. Return")
            assert kodi.label("Container(20).ListItem.PercentPlayed") == "25"
            kodi.call("VideoLibrary.SetEpisodeDetails", episodeid=second,
                      resume={"position": 0.0, "total": 1440.0})
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label("Container(20).ListItem.Label") == "Season 1")
            assert kodi.label("Container(20).ListItem.PercentPlayed") in ("", "0")
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label("Control.GetLabel(15)") == "Saved")
            assert kodi.label("Container(20).ListItem.Label") == "Catalog Show"

            assert len(records("TVShows")) == 1
            indexed = records("Episodes")
            assert {item["uniqueid"]["tmdb"] for item in indexed} == {
                str(episode["id"]) for episode in episodes
            }, indexed
            for episode in episodes:
                row = json.loads((root / "index" / f"episode-tmdb-{episode['id']}.json").read_text())
                assert row["seriesId"] == "tmdb:900000011" and row["runtimeSeconds"] == 1440
                assert row["airDate"] == episode["air_date"]
                assert row["anime"] is True and row["originalLanguage"] == "en"
            make_language_media(root / "language-fixture")
            assert kodi.call("Settings.GetSettingValue", setting="appliance.animelanguage")["value"] == "dub"
            for index, episode in enumerate(sorted(indexed, key=lambda item: item["file"])):
                local_row = root / "index" / f"episode-tmdb-{episode['uniqueid']['tmdb']}.json"
                entry = json.loads(local_row.read_text(encoding="utf-8"))
                write_json(local_row, dict(entry, local=[str(root / "language-fixture" / "dual.mkv")]))
                kodi.call("Player.Open", item={"episodeid": episode["episodeid"]})
                player = kodi.start()
                if index == 0:
                    kodi.tracks(player, "eng", 240)
                    assert kodi.call("Settings.SetSettingValue", setting="appliance.animelanguage", value="sub")
                else:
                    kodi.tracks(player, "jpn", 240, "eng")
                kodi.stop(player)
            # Import files for titles never opened from the catalog. Mimic an
            # earlier scan which left the movie in the unmatched list.
            folder = userdata.parent / "Catalog Fixture Files"
            season = folder / "Local Show" / "Season 01"
            season.mkdir(parents=True)
            film = folder / "Local Movie (2026)" / "Release.Alias.1080p.mkv"
            film.parent.mkdir()
            ambiguous = folder / "Ambiguous (2001).mkv"
            # 250 matched movies, a conflicting year and two episodes.
            for identifier in bulk_ids:
                (folder / f"Bulk Movie {{tmdb-{identifier}}}.mkv").touch()
            for path in (film, ambiguous, season / "S01E01.mkv", season / "Local.Show.1x02 - Return [Bluray-720p][OPUS 2.0][AV1]-Group.mkv"):
                path.touch()
            folders = root / "folders.json"
            write_json(folders, {str(folder) + "/": {"unmatched": {str(film): True}}})
            kodi.wait_until(lambda: kodi.window() == 10000)
            if kodi.label("Window.Property(ApplianceAtHome)") != "true":
                kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
            kodi.rail(14)
            select(12000)
            kodi.navigate("Down", lambda: kodi.label() == "Media Folders")
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() == "Add Folder")
            kodi.navigate("Down", lambda: folder.name in kodi.label())
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() == "Rescan Folder")
            select(10000)
            kodi.wait_until(lambda: " / 253" in kodi.label("Window.Property(ApplianceImport)"))
            kodi.wait_until(lambda: str(ambiguous) in folders.read_text(), timeout=60)
            kodi.wait_until(lambda: len(records("Episodes")) == 4)
            assert len(movie_attempts) == 3, movie_attempts
            assert all(b - a >= 1.9 for a, b in zip(movie_attempts, movie_attempts[1:])), movie_attempts
            unmatched = json.loads(folders.read_text())[str(folder) + "/"]["unmatched"]
            assert list(unmatched) == [str(ambiguous)] and isinstance(unmatched[str(ambiguous)], str)
            assert lookups == {"show": 1, "season": 1}, lookups
            movies = kodi.call("VideoLibrary.GetMovies", properties=["uniqueid", "art"])["movies"]
            assert {str(i) for i in bulk_ids} <= {item["uniqueid"]["tmdb"] for item in movies}
            imported, = [item for item in movies if item["uniqueid"]["tmdb"] == "900000051"]
            assert imported["label"] == "Local Movie" and "fixture.jpg" in imported["art"]["poster"]
            for row in local_episodes:
                entry = json.loads((root / "index" / f"episode-tmdb-{row['id']}.json").read_text())
                assert entry["seriesId"] == "tmdb:900000052" and len(entry["local"]) == 1
            # Refresh must work without contacting the media folder. A full scan
            # would import this new file and overwrite the other copy records.
            sentinel = folder / "Unrelated (2026) {tmdb-900000062}.mkv"
            sentinel.touch()
            other = root / "index" / "movie-tmdb-900000051.json"
            unchanged = other.stat().st_mtime_ns
            kodi.rail()
            search("Ambiguous")

            def refresh_local():
                kodi.wait_until(lambda: kodi.focused(20) and
                                kodi.label("Container(20).ListItem.Label") in ("Ambiguous", ambiguous.stem))
                select(12003)
                kodi.navigate("Right", lambda: kodi.focused(19))
                select(12000)

            refresh_local()
            kodi.wait_until(lambda: kodi.label() == "Ambiguous (1998)")
            kodi.call("Input.Back")
            kodi.wait_until(lambda: kodi.window() == 10000)
            assert not movie_details and str(ambiguous) in folders.read_text()
            refresh_local()
            kodi.navigate("Down", lambda: kodi.label() == "Ambiguous (2024)")
            select(10000)
            kodi.wait_until(lambda: "movie:tmdb:900000061" in folders.read_text())
            source = json.loads(folders.read_text())[str(folder) + "/"]
            assert str(ambiguous) not in source["unmatched"]
            assert source["manual"][str(ambiguous)] == "movie:tmdb:900000061"
            index = root / "index" / "movie-tmdb-900000061.json"
            copy, = json.loads(index.read_text())["local"]
            assert copy["path"] == str(ambiguous) and copy["added"] == unmatched[str(ambiguous)]
            refresh_local()
            kodi.wait_until(lambda: kodi.label() == "Refresh Current Match")
            select(10000)
            kodi.wait_until(lambda: len(movie_details) == 2 and
                            not kodi.label("Window.Property(ApplianceImport)"))
            assert movie_details == ["/3/movie/900000061"] * 2
            refresh_local()
            kodi.navigate("Down", lambda: kodi.label().startswith("Match Title"))
            kodi.request("Input.Select")
            kodi.wait_until(lambda: kodi.label() == "Ambiguous (1998)")
            select(10000)
            kodi.wait_until(lambda: "movie:tmdb:900000060" in folders.read_text())
            assert not json.loads(index.read_text())["local"]
            reassigned = root / "index" / "movie-tmdb-900000060.json"
            assert json.loads(reassigned.read_text())["local"] == [copy]
            assert other.stat().st_mtime_ns == unchanged
            assert not (root / "index" / "movie-tmdb-900000062.json").exists()
            print("Catalog: shelves, search, saved titles, episode language and local metadata")
        finally:
            provider.release.set()
            provider.shutdown()


def watch_status_check(userdata, port):
    root = userdata / "appliance"
    providers = root / "providers.json"
    movie = {"id": 900000101, "title": "Watch Fixture Movie", "media_type": "movie",
             "original_language": "en", "release_date": "2000-01-01"}
    series = {"id": 900000102, "name": "Watch Fixture Show", "media_type": "tv",
              "original_language": "en",
              "number_of_seasons": 2, "number_of_episodes": 5,
              "seasons": [{"id": 900000103 + n, "name": f"Season {n}", "season_number": n,
                           "episode_count": count} for n, count in ((1, 3), (2, 2))]}
    seasons = {
        n: {"season_number": n, "episodes": [
            {"id": 900000110 + n * 10 + e, "name": f"Chapter {n}.{e}",
             "season_number": n, "episode_number": e, "runtime": 40}
            for e in range(1, count + 1)]}
        for n, count in ((1, 3), (2, 2))
    }

    picks = [dict(movie, id=900000200 + n, title=f"Recommended Film {n}") for n in range(12)]
    shows = [dict(series, id=900000300 + n, name=f"Recommended Show {n}") for n in range(12)]
    recommendation_requests = []

    class WatchProvider(Provider):
        def do_GET(self):
            path = urlsplit(self.path).path
            responses = {
                "/3/discover/movie": {"results": [movie]},
                "/3/discover/tv": {"results": [series]},
                f"/3/movie/{movie['id']}": movie,
                f"/3/tv/{series['id']}": series,
                f"/3/tv/{series['id']}/recommendations": {"results": shows},
                **{f"/3/tv/{series['id']}/season/{n}": season for n, season in seasons.items()},
            }
            if path == f"/3/movie/{movie['id']}/recommendations":
                recommendation_requests.append(parse_qs(urlsplit(self.path).query).get("page"))
                responses[path] = {"page": 1, "total_pages": 2, "results": [
                    movie, *picks, picks[0], dict(movie, id=900000220, release_date="2099-01-01"),
                    dict(movie, id=900000221, original_language="fr")]}
            responses.update({f"/3/movie/{pick['id']}": pick for pick in picks})
            response = responses.get(path, {"results": []})
            if self.server.incomplete == "missing" and path.endswith("/season/2"):
                response = {}
            elif self.server.incomplete and path.endswith("/season/2"):
                response = {"season_number": 2, "episodes": seasons[2]["episodes"][:1]}
            self.reply(200, json.dumps(response).encode(), "application/json")

    with (ThreadingHTTPServer(("127.0.0.1", 0), WatchProvider) as provider,
          socket.create_connection(("127.0.0.1", port), timeout=10) as connection):
        provider.incomplete = False
        Thread(target=provider.serve_forever, daemon=True).start()
        kodi = Kodi(connection)
        online = {"accountMode": "online", "catalogFixture": f"http://127.0.0.1:{provider.server_port}"}
        write_json(providers, online)
        media = userdata.parent / "Watch Fixture.mkv"
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                        "-i", "color=red:size=160x90:rate=10", "-f", "lavfi",
                        "-i", "anullsrc=channel_layout=5.1:sample_rate=48000", "-t", "40",
                        "-c:a", "eac3", "-c:v", "mpeg4",
                        "-g", "10", str(media)], check=True)

        def check_file_details():
            kodi.wait_until(lambda: kodi.label("Window.Property(LocalEncoding)") == "MPEG-4")
            assert kodi.visible(5020) and kodi.focused(8)
            assert kodi.label("Window.Property(LocalSize)") == f"{media.stat().st_size / 1e6:.1f} MB"
            assert kodi.label("Window.Property(LocalQuality)") == "90p"
            assert kodi.label("Window.Property(LocalAudio)") == "Dolby Digital Plus 5.1"
            assert not kodi.label("Window.Property(LocalHDR)")

        def card(control, field="Label"):
            return kodi.label(f"Container({control}).ListItem.{field}")

        def focus(control, direction="Down"):
            kodi.navigate(direction, lambda: kodi.focused(control))

        def select(window=10000):
            kodi.call("Input.Select")
            kodi.wait_until(lambda: kodi.window() == window)

        def back(check):
            kodi.call("Input.Back")
            kodi.wait_until(check)

        def menu_action(index, window=10000):
            kodi.call("Input.ContextMenu")
            kodi.wait_until(lambda: kodi.window() == 10106)
            focus(1001 + index)
            select(window)

        def records(kind):
            props = ["uniqueid", "playcount", "resume", "lastplayed"]
            entries = kodi.call(f"VideoLibrary.Get{kind}", properties=props).get(kind.lower(), [])
            return {int(item["uniqueid"]["tmdb"]): item for item in entries}

        def details(control, label):
            kodi.wait_until(lambda: card(control) == label)
            select(12003)

        def item_action(button, window=10000):
            focus(button, "Right")
            select(window)

        def connect_media(kind, tmdb_id):
            path = root / "index" / f"{kind}-tmdb-{tmdb_id}.json"
            entry = json.loads(path.read_text(encoding="utf-8"))
            copy = {"path": str(media), "folders": [str(media.parent) + "/"]}
            write_json(path, dict(entry, local=[copy]))

        def empty_watched():
            kodi.rail(57)
            select()
            kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceSection)") == "Watched"
                            and kodi.label("Window.Property(ApplianceEmpty)") != "")
            assert kodi.focused(57) and kodi.label("Container(20).NumItems") in ("", "0")
            back(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")

        def recommendation_check():
            assert not kodi.visible(127) and not kodi.visible(152) and not recommendation_requests
            menu_action(1)  # The first completed movie seeds the shelf.
            kodi.wait_until(lambda: kodi.visible(127), timeout=15)
            assert not kodi.visible(152) and not kodi.visible(153)
            assert kodi.focused(24)
            focus(27, "Up")
            assert kodi.label("Window.Property(ApplianceMore27)") == "true"
            kodi.navigate("Right", lambda: kodi.label("Container(27).CurrentItem") == "7")
            selected = card(27)
            kodi.call("Input.Right")
            kodi.wait_until(lambda: kodi.focused(827))
            kodi.call("Input.Select")
            kodi.wait_until(lambda: kodi.focused(20))
            assert kodi.label("Window.Property(ApplianceActivePage)") == "0"
            assert kodi.label("Control.GetLabel(15)") == "Recommended Movies"
            assert kodi.label("Container(20).NumItems") == str(len(picks))
            back(lambda: kodi.focused(27))
            assert card(27) == selected
            pick = next(row for row in picks if row["title"] == selected)
            details(27, selected)
            assert not kodi.visible(5020) and not kodi.label("Window.Property(LocalEncoding)")
            connect_media("movie", pick["id"])
            back(lambda: kodi.focused(27))
            menu_action(0)
            kodi.wait_until(lambda: len(kodi.call("Favourites.GetFavourites")["favourites"]) == 2)
            menu_action(0)
            kodi.wait_until(lambda: len(kodi.call("Favourites.GetFavourites")["favourites"] or []) == 1)
            kodi.wait_until(lambda: card(27, "Property(ApplianceDownloaded)") == "true")
            details(27, selected)
            kodi.request("Input.Select")
            player = kodi.start()
            kodi.seek(player, 12)
            kodi.stop(player)
            kodi.wait_until(lambda: kodi.window() == 10000 and card(13) == selected)
            kodi.wait_until(lambda: card(27) != selected)
            kodi.home_row(27)
            focus(827, "Right")
            select()
            kodi.wait_until(lambda: kodi.focused(20))
            assert kodi.label("Container(20).NumItems") == str(len(picks) - 1)
            back(lambda: kodi.focused(27))
            assert recommendation_requests == [["1"]]
            focus(13, "Up")
            menu_action(2)  # Reset the started recommendation.
            kodi.wait_until(lambda: not kodi.visible(113))
            kodi.home_row(24)
            menu_action(2)  # Reset the last remaining seed.
            kodi.wait_until(lambda: not kodi.visible(127))
            empty_watched()
            kodi.home_row(24)
            assert recommendation_requests == [["1"]]
            print("Recommended: first history, expanded grid, Save, local playback, exclusion and reset")

        def trailer_check():
            # The first candidate is broken. A late callback must not interrupt its replacement.
            media.with_name("Watch Fixture-trailer.mkv").touch()
            trailer = media.with_name("Watch Fixture-trailer.mp4")
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                            "-i", "color=blue:size=240x136:rate=10", "-t", "5", "-c:v", "mpeg4",
                            "-g", "10", str(trailer)], check=True)
            details(24, movie["title"])
            check_file_details()
            before = records("Movies")
            kodi.call("Playlist.Add", playlistid=1, item={"file": str(media)})
            for ended in (False, True):
                kodi.wait_until(lambda: kodi.visible(11))
                focus(11, "Right")
                kodi.request("Input.Select")
                player = kodi.start()
                kodi.wait_until(lambda: kodi.window() == 12005)
                assert player == 1 and kodi.width(player) == 240
                if not ended:
                    kodi.call("Player.PlayPause", playerid=player, play=False)
                    kodi.request("Input.Back")
                assert kodi.wait_for("Player.OnStop")["end"] is ended
                kodi.wait_until(lambda: kodi.window() == 12003)
                assert not kodi.call("Player.GetActivePlayers")
                assert records("Movies") == before
                assert kodi.call("Playlist.GetProperties", playlistid=1, properties=["size"])["size"] == 1
            kodi.call("Playlist.Clear", playlistid=1)
            print("Trailer: failed local fallback, paused Back, completion, details, history and queue")

        def update(kind, tmdb_id, seconds, hour):
            db_id = records(kind + "s")[tmdb_id][kind.lower() + "id"]
            kodi.call(f"VideoLibrary.Set{kind}Details", **{kind.lower() + "id": db_id},
                      lastplayed=f"2000-01-01 {hour:02}:00:00", playcount=0,
                      resume={"position": seconds, "total": 40})

        try:
            # Re-enter Home after installing the synthetic catalog configuration.
            kodi.call("GUI.ActivateWindow", window="videos")
            kodi.wait_until(lambda: kodi.window() == 10025)
            kodi.call("Input.Home")
            kodi.wait_until(lambda: kodi.visible(124) and kodi.visible(125))
            focus(24)
            details(24, movie["title"])
            connect_media("movie", movie["id"])
            back(lambda: kodi.focused(24))
            trailer_check()
            item_action(16, 12003)
            back(lambda: kodi.focused(24))
            recommendation_check()
            focus(25)
            menu_action(0)  # Save the whole show.
            select()
            kodi.wait_until(lambda: kodi.focused(20) and card(20) == "Season 1")
            select()
            kodi.wait_until(lambda: card(20) == "1. Chapter 1.1")

            episode_ids = [ep["id"] for ep in seasons[1]["episodes"]]
            for i, tmdb_id in enumerate(episode_ids[:2], start=1):
                label = f"{i}. Chapter 1.{i}"
                kodi.navigate("Right", lambda: card(20) == label)
                details(20, label)
                connect_media("episode", tmdb_id)
                back(lambda: kodi.focused(20))

            # A small resume point should still show a sliver on a long series.
            update("Episode", episode_ids[0], 1, 12)
            back(lambda: card(20) == "Season 1")
            assert card(20, "PercentPlayed") == "1"
            select()
            kodi.wait_until(lambda: card(20) == "1. Chapter 1.1")
            update("Episode", episode_ids[0], 10, 12)
            update("Episode", episode_ids[1], 30, 10)
            update("Movie", movie["id"], 20, 11)
            back(lambda: card(20) == "Season 1")
            assert card(20, "PercentPlayed") == "33"  # (0.25 + 0.75) / 3
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            back(lambda: kodi.focused(25))
            kodi.wait_until(lambda: kodi.visible(127) and kodi.visible(152), timeout=20)
            focus(52, "Up")
            assert card(52) == shows[0]["name"]
            focus(852, "Right")
            select()
            kodi.wait_until(lambda: kodi.focused(20))
            assert kodi.label("Control.GetLabel(15)") == "Recommended Shows"
            assert kodi.label("Container(20).NumItems") == str(len(shows))
            back(lambda: kodi.focused(52))
            kodi.navigate("Left", lambda: card(52) == shows[0]["name"])
            focus(27, "Up")
            assert card(27).startswith("Recommended Film ")
            focus(25)
            assert card(25, "PercentPlayed") == "20"  # The unindexed season still counts.
            assert card(25, "Property(ApplianceDownloaded)") == "true"
            focus(13, "Up")
            kodi.wait_until(lambda: card(13) == series["name"])
            assert card(13, "PercentPlayed") == "20"
            assert card(13, "Property(ApplianceDownloaded)") == "true"
            assert kodi.label("Container(13).NumItems") == "2"
            kodi.navigate("Right", lambda: card(13) == movie["title"])
            assert card(13, "PercentPlayed") == "50"
            assert card(13, "Property(ApplianceDownloaded)") == "true"
            kodi.navigate("Left", lambda: card(13) == series["name"])
            select(12003)
            kodi.wait_until(lambda: kodi.visible(5018))
            check_file_details()
            kodi.request("Input.Select")
            player = kodi.start()
            assert abs(kodi.position(player) - 10) <= 2
            kodi.seek(player, 38)
            assert kodi.wait_for("Player.OnStop")["end"] is True
            kodi.wait_until(lambda: kodi.window() == 10000)
            kodi.wait_until(lambda: records("Episodes")[episode_ids[0]]["playcount"] == 1)
            assert records("Episodes")[episode_ids[0]]["resume"]["position"] == 0

            kodi.home_row(13)
            kodi.navigate("Left", lambda: card(13) == series["name"])
            assert card(13, "PercentPlayed") == "35"
            select(12003)
            assert kodi.label("Control.GetLabel(18)").startswith("Mark Watched")
            assert not kodi.visible(17)
            back(lambda: kodi.focused(13))
            kodi.open_collection(54)
            kodi.navigate("Right", lambda: card(20) == series["name"])
            select()
            kodi.wait_until(lambda: card(20) == "Season 1")
            select()
            kodi.navigate("Right", lambda: card(20) == "2. Chapter 1.2")
            menu_action(2)  # Reset just the partial episode.
            back(lambda: card(20) == "Season 1")
            back(lambda: card(20) == series["name"])
            back(lambda: kodi.focused(13) or kodi.label("Window.Property(ApplianceAtHome)") == "true")
            kodi.home_row(13)
            kodi.wait_until(lambda: card(13, "PercentPlayed") == "20")
            assert card(13) == series["name"]
            assert records("Episodes")[episode_ids[1]]["resume"]["position"] == 0
            select()
            kodi.wait_until(lambda: card(20) == "1. Chapter 1.1")
            assert card(20, "Property(ApplianceWatched)") == "true"
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            previous_activity = records("Episodes")[episode_ids[0]]["lastplayed"]

            # The season was browsed online, so the full cached inventory can
            # mark a never-indexed episode without a network request.
            write_json(providers, {"accountMode": "local"})
            focus(21, "Up")
            select()
            kodi.wait_until(lambda: len(records("Episodes")) == 3)
            marked = records("Episodes")
            assert set(marked) == set(episode_ids)
            assert all(ep["playcount"] == 1 and ep["resume"]["position"] == 0 for ep in marked.values())
            assert marked[episode_ids[0]]["lastplayed"] == previous_activity
            assert marked[episode_ids[1]]["lastplayed"] == marked[episode_ids[2]]["lastplayed"]
            back(lambda: card(20) == "Season 1")
            assert card(20, "Property(ApplianceWatched)") == "true"
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            back(lambda: kodi.focused(13))
            kodi.wait_until(lambda: card(13) == series["name"])
            assert card(13, "PercentPlayed") == "60"

            # Without season 2 in the cache, an offline whole-show action errors.
            menu_action(1, window=12002)
            assert records("Episodes") == marked
            back(lambda: kodi.window() == 10000)

            # A short online response must also leave the entire scope untouched.
            write_json(providers, online)
            provider.incomplete = True
            menu_action(1, window=12002)
            assert records("Episodes") == marked
            back(lambda: kodi.window() == 10000)
            # A fresh show plus a failed season must not silently use stale cached IDs.
            write_json(root / "catalog" / f"tv-{series['id']}-season-2.json", seasons[2])
            provider.incomplete = "missing"
            menu_action(1, window=12002)
            assert records("Episodes") == marked
            back(lambda: kodi.window() == 10000)
            provider.incomplete = False
            menu_action(1)
            kodi.wait_until(lambda: len(records("Episodes")) == 5)
            assert all(ep["playcount"] == 1 for ep in records("Episodes").values())
            kodi.wait_until(lambda: card(13) == movie["title"])
            assert not kodi.visible(112) and not kodi.visible(153)
            kodi.open_collection(54)
            assert kodi.label("Window.Property(ApplianceActivePage)") == "54"
            kodi.sort_collection("A-Z", "Date Added", "Down")
            assert card(20) == series["name"]
            kodi.sort_collection("Date Added", "A-Z", "Up")
            assert card(20) == movie["title"]
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            kodi.navigate("Right", lambda: card(20) == series["name"])
            assert card(20, "Property(ApplianceWatched)") == "true"
            assert card(20, "Property(ApplianceDownloaded)") == "true"

            kodi.open_collection(57)
            assert card(20) == series["name"]
            assert kodi.label("Container(20).NumItems") == "1"
            select()
            kodi.wait_until(lambda: kodi.focused(20) and card(20) == "Season 1")
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            kodi.navigate("Right", lambda: card(20) == "Season 2")
            assert card(20, "Property(ApplianceDownloaded)") == "false"
            kodi.navigate("Left", lambda: card(20) == "Season 1")
            # A newly announced season makes the show incomplete without
            # marking any new episodes or discarding previous history.
            series["seasons"].append({"id": 900000106, "name": "Season 3", "season_number": 3,
                                      "episode_count": 1})
            series.update(number_of_seasons=3, number_of_episodes=6)
            focus(21, "Up")
            focus(42, "Right")
            select()
            kodi.wait_until(lambda: kodi.label("Container(20).NumItems") == "3")
            back(lambda: kodi.focused(57) and kodi.label("Window.Property(ApplianceEmpty)") != "")
            assert kodi.label("Container(20).NumItems") in ("", "0")
            back(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
            assert len(records("Episodes")) == 5
            kodi.home_row(13)
            kodi.navigate("Left", lambda: card(13) == series["name"])
            assert card(13, "PercentPlayed") == "83"
            kodi.rail()
            select(10103)
            kodi.request("Input.SendText", text="Chapter", done=True)
            kodi.wait_until(lambda: kodi.window() == 10000 and
                            kodi.label("Window.Property(ApplianceAtHome)") == "false")
            kodi.wait_until(lambda: kodi.label("Window.Property(ApplianceEmpty)") != "")
            assert kodi.label("Container(20).NumItems") in ("", "0")
            back(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
            kodi.open_collection(54)
            kodi.navigate("Right", lambda: card(20) == series["name"])

            # Reset a season offline, including a watched episode with a bookmark.
            ep = records("Episodes")[episode_ids[0]]
            kodi.call("VideoLibrary.SetEpisodeDetails", episodeid=ep["episodeid"],
                      resume={"position": 10, "total": 40})
            write_json(providers, {"accountMode": "local"})
            select()
            kodi.wait_until(lambda: kodi.focused(20) and card(20) == "Season 1")
            menu_action(1)
            kodi.wait_until(lambda: records("Episodes")[episode_ids[0]]["playcount"] == 0)
            after_reset = records("Episodes")
            assert all(after_reset[id]["resume"]["position"] == 0 and
                       after_reset[id]["playcount"] == 0 and not after_reset[id]["lastplayed"]
                       for id in episode_ids)
            assert all(ep["playcount"] == 1 for id, ep in after_reset.items() if id not in episode_ids)
            focus(21, "Up")
            focus(22, "Right")
            select()
            kodi.wait_until(lambda: all(ep["playcount"] == 0 for ep in records("Episodes").values()))
            back(lambda: kodi.focused(20) and card(20) == series["name"])
            assert card(20, "Property(ApplianceWatched)") == "false"
            assert all(not ep["lastplayed"] for ep in records("Episodes").values())

            kodi.navigate("Left", lambda: card(20) == movie["title"])
            select(12003)
            assert kodi.label("Control.GetLabel(18)").startswith("Mark Watched")
            assert not kodi.visible(17)
            item_action(18)  # Mark a partial movie watched without losing Saved.
            kodi.wait_until(lambda: card(20, "Property(ApplianceWatched)") == "true")
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            back(lambda: kodi.label("Window.Property(ApplianceAtHome)") == "true")
            assert kodi.label("Container(13).NumItems") in ("", "0")
            kodi.open_collection(57)
            assert card(20) == movie["title"] and kodi.label("Container(20).NumItems") == "1"
            watched_movie = records("Movies")[movie["id"]]
            assert watched_movie["playcount"] == 1 and watched_movie["resume"]["position"] == 0
            kodi.open_collection(54)
            assert card(20) == movie["title"]
            select(12003)
            assert kodi.label("Control.GetLabel(18)").startswith("Set Unwatched")
            item_action(18)
            kodi.wait_until(lambda: card(20, "Property(ApplianceWatched)") == "false")
            empty_watched()
            reset_movie = records("Movies")[movie["id"]]
            assert reset_movie["playcount"] == 0 and not reset_movie["lastplayed"]
            assert len(kodi.call("Favourites.GetFavourites")["favourites"]) == 2

            # Reset a just-stopped title and verify the next play starts at the beginning.
            kodi.open_collection(54)
            select(12003)
            kodi.request("Input.Select")
            player = kodi.start()
            kodi.seek(player, 12)
            kodi.stop(player)
            kodi.wait_until(lambda: records("Movies")[movie["id"]]["resume"]["position"] > 10)
            kodi.wait_until(lambda: kodi.window() == 10000 and card(20) == movie["title"])
            focus(20)
            menu_action(2)
            kodi.wait_until(lambda: records("Movies")[movie["id"]]["resume"]["position"] == 0)
            select(12003)
            kodi.request("Input.Select")
            player = kodi.start()
            assert kodi.position(player) <= 2
            kodi.stop(player)
            # Give the specials names that also match the series search.
            # Bulk indexing must never turn them into individual search cards.
            kodi.wait_until(lambda: kodi.window() == 10000)
            write_json(providers, online)
            series["seasons"].append({"id": 900000103, "name": "Specials", "season_number": 0,
                                      "episode_count": 3})
            for number, count in ((0, 3), (3, 1)):
                seasons[number] = {"season_number": number, "episodes": [
                    {"id": 900000110 + number * 10 + e, "name": f"Watch Fixture Show Bonus {e}",
                     "season_number": number, "episode_number": e} for e in range(1, count + 1)]}
            focus(20)
            kodi.navigate("Right", lambda: card(20) == series["name"])
            menu_action(1)
            kodi.wait_until(lambda: len(records("Episodes")) == 9)
            assert all(ep["playcount"] == 1 for ep in records("Episodes").values())
            kodi.open_collection(57)
            assert card(20) == series["name"] and kodi.label("Container(20).NumItems") == "1"
            write_json(providers, {"accountMode": "local"})
            kodi.rail()
            select(10103)
            kodi.request("Input.SendText", text="Watch Fixture Show", done=True)
            kodi.wait_until(lambda: kodi.focused(20) and card(20) == series["name"])
            assert kodi.label("Container(20).NumItems") == "1"
            assert card(20, "Property(ApplianceDownloaded)") == "true"
            print("Watch status: progress, EOF, bulk actions, new seasons, specials and title-only rows")
        finally:
            provider.shutdown()


def play_to_frame(kodi, path, channel, resume=False):
    # Sample the middle pixel of the Xvfb output, where the synthetic solid video appears.
    from ctypes import CDLL, c_char_p, c_int, c_ulong, c_void_p

    x11 = CDLL("libX11.so.6")
    for name, result, args in (
        ("XOpenDisplay", c_void_p, [c_char_p]),
        ("XDefaultRootWindow", c_ulong, [c_void_p]),
        ("XGetImage", c_void_p, [c_void_p, c_ulong, c_int, c_int, c_int, c_int, c_ulong, c_int]),
        ("XGetPixel", c_ulong, [c_void_p, c_int, c_int]),
        ("XDestroyImage", c_int, [c_void_p]), ("XCloseDisplay", c_int, [c_void_p]),
    ):
        function = getattr(x11, name)
        function.restype, function.argtypes = result, args
    display = x11.XOpenDisplay(None)
    assert display, "Start Kodi and the frame check on the same 1280x720x24 Xvfb display"
    try:
        root = x11.XDefaultRootWindow(display)

        def first_frame():
            image = x11.XGetImage(display, root, 640, 360, 1, 1, ~0, 2)
            assert image
            pixel = x11.XGetPixel(image, 0, 0)
            x11.XDestroyImage(image)
            red, green, blue = ((pixel >> shift) & 255 for shift in (16, 8, 0))
            colors = (red, blue) if channel == "red" else (blue, red)
            return colors[0] > 180 and max(green, colors[1]) < 50

        # OnStop can arrive one render before the previous video disappears.
        kodi.wait_until(lambda: not first_frame(), timeout=3)
        started = monotonic()
        kodi.request("Player.Open", item={"file": str(path)}, options={"resume": resume})
        while not first_frame():
            assert monotonic() - started < 25, f"No {channel} video frame reached Xvfb"
            sleep(0.005)
        elapsed = monotonic() - started
        return kodi.start(), elapsed
    finally:
        x11.XCloseDisplay(display)


def run(userdata, port, measure_frames=False):
    root = userdata / "appliance"
    root.mkdir()  # Fail before touching an existing appliance configuration.
    library = root / "library"
    library.mkdir()
    movie = library / "movie-tmdb-900000001.mkv"
    episode = library / "episode-tmdb-900000002.s01e02.mkv"
    for anchor in (movie, episode):
        anchor.touch()

    with tempfile.TemporaryDirectory(prefix="kodi-appliance-") as folder:
        local, remote = (Path(folder) / name for name in ("local.mkv", "remote.mkv"))
        broken = [Path(folder) / f"broken-{i}.mkv" for i in range(4)]
        for path in broken:
            path.write_bytes(b"synthetic corrupt media")
        for media, color, resolution in ((local, "red", "160x90"), (remote, "blue", "240x136")):
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                            "-i", f"color={color}:size={resolution}:rate=10", "-t", "40",
                            "-c:v", "mpeg4", "-g", "10", str(media)], check=True)

        with ThreadingHTTPServer(("127.0.0.1", 0), Provider) as provider:
            provider.calls = Counter()
            provider.resolved_routes = []
            provider.resolve_seconds = []
            provider.mode = "refresh"
            provider.media = remote.read_bytes()
            provider.discovery_started = Event()
            provider.release_discovery = Event()
            provider.discovery_replied = Event()
            provider.release_discovery.set()
            Thread(target=provider.serve_forever, daemon=True).start()
            try:
                write_json(root / "providers.json", {"fixture": f"http://127.0.0.1:{provider.server_port}"})
                index = {
                    "movie:tmdb:900000001": {"local": [str(path) for path in broken] + [
                        {"path": str(local), "bytes": local.stat().st_size, "format": "WEB-DL"}],
                                              "query": "Pilot Movie"},
                    "episode:tmdb:900000002": {"title": "Return", "episode": "s01e02",
                                               "query": "Pilot Show", "runtimeSeconds": 40,
                                               "local": [str(local)]},
                }
                write_json(root / "index.json", index)

                with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
                    kodi = Kodi(connection)
                    kodi.stop(kodi.play(local))
                    kodi.stop(kodi.play(movie))
                    if measure_frames:
                        player_id, frame_delay = play_to_frame(kodi, episode, "red")
                        print(f"Local Play to first visible Xvfb frame: {frame_delay:.3f}s")
                    else:
                        player_id = kodi.play(episode)
                    assert not provider.calls, provider.calls

                    kodi.request("Player.Seek", playerid=player_id, value={"time": {"seconds": 15}})
                    kodi.wait_for("Player.OnSeek")
                    deadline = monotonic() + 5
                    while True:
                        position = kodi.call("Player.GetProperties", playerid=player_id,
                                             properties=["time"])["time"]
                        if position["seconds"] >= 13:
                            break
                        assert monotonic() < deadline, position
                        sleep(0.1)
                    kodi.stop(player_id)
                    assert not provider.calls, provider.calls
                    print("Ordinary playback, fifth local with zero provider requests, and Stop passed",
                          flush=True)

                    with socket.socket() as disconnected:
                        disconnected.bind(("127.0.0.1", 0))
                        disconnected.listen(4)  # Accept TCP handshakes without answering SMB.
                        smb_port = disconnected.getsockname()[1]
                        index["episode:tmdb:900000002"]["local"] = [
                            f"smb://127.0.0.1:{smb_port}/share/absent.mkv"
                        ]
                        write_json(root / "index.json", index)
                        fallback_start = monotonic()
                        if measure_frames:
                            player_id, frame_delay = play_to_frame(kodi, episode, "blue", resume=True)
                            print(f"Silent SMB and refreshed link to visible Xvfb frame: {frame_delay:.3f}s")
                        else:
                            player_id = kodi.play(episode, resume=True, timeout=25)
                    discovery_delay = provider.discovered_at - fallback_start
                    assert 4 <= discovery_delay < 20, discovery_delay
                    properties = kodi.call("Player.GetProperties", playerid=player_id,
                                           properties=["time", "currentvideostream"])
                    assert properties["time"]["seconds"] >= 13, properties["time"]
                    assert properties["currentvideostream"]["width"] == 240, properties
                    assert provider.calls["discover"] == 1, provider.calls
                    assert provider.calls["list"] == 1, provider.calls
                    assert provider.resolved_routes == [(11, 4), (11, 4)], provider.resolved_routes
                    assert provider.calls["expired"] >= 1, provider.calls
                    assert provider.calls["playing"] >= 1, provider.calls
                    kodi.wait_until(lambda: kodi.position(player_id) >= 14)
                    kodi.stop(player_id)
                    print(f"Silent SMB connection to discovery in {discovery_delay:.3f}s", flush=True)
                    if measure_frames:
                        print(f"Fallback discovery from search through list response: "
                              f"{1000 * (provider.listed_at - provider.discovered_at):.2f}ms")
                        for route, elapsed in provider.resolve_seconds:
                            print(f"Fallback resolver request {route} through response: "
                                  f"{1000 * elapsed:.2f}ms")

                    index["episode:tmdb:900000002"]["local"] = [str(local)]
                    write_json(root / "index.json", index)
                    player_id = kodi.play(episode, resume=True)
                    properties = kodi.call("Player.GetProperties", playerid=player_id,
                                           properties=["time", "currentvideostream"])
                    assert properties["time"]["seconds"] >= 13, properties["time"]
                    assert properties["currentvideostream"]["width"] == 160, properties
                    assert provider.calls["discover"] == 1, provider.calls
                    assert provider.calls["resolve"] == 2, provider.calls
                    kodi.stop(player_id)
                    print(f"Exact file ({len(provider.media)} bytes), expired link and resume passed")

                    index["episode:tmdb:900000002"]["local"] = [str(Path(folder) / "missing.mkv")]
                    write_json(root / "index.json", index)
                    for mode, expected in (("alternate", [(11, 4), (11, 4), (12, 7)]),
                                           ("next-file", [(12, 7), (20, 4)])):
                        provider.mode = mode
                        provider.resolved_routes.clear()
                        discovered = provider.calls["discover"]
                        listed = provider.calls["list"]
                        player_id = kodi.play(episode)
                        if mode == "alternate":
                            kodi.stop(kodi.play(local))
                        else:
                            kodi.stop(player_id)
                        assert provider.calls["discover"] == discovered + 1, provider.calls
                        assert provider.calls["list"] == listed + 1, provider.calls
                        assert provider.resolved_routes == expected, provider.resolved_routes
                    print("Missing local, alternate route, cooldown, and next eligible file passed")

                    index["episode:tmdb:900000002"]["local"] = []
                    write_json(root / "index.json", index)
                    for cancel in ("stop", "back", "replace"):
                        provider.discovery_started.clear()
                        provider.release_discovery.clear()
                        provider.discovery_replied.clear()
                        discovered = provider.calls["discover"]
                        resolved = provider.calls["resolve"]
                        listed = provider.calls["list"]
                        kodi.call("Player.Open", item={"file": str(episode)})
                        assert provider.discovery_started.wait(3)
                        kodi.wait_until(lambda: kodi.window() == 12018 and kodi.visible(20), timeout=1)
                        assert kodi.label("Control.GetLabel(1)") == "Searching for sources"
                        assert "timeout" in kodi.label("Window.Property(Time)")
                        if cancel == "stop":
                            kodi.call("Player.Open", item={"file": str(episode)})
                            kodi.call("Input.ExecuteAction", action="stop")
                            sleep(0.25)
                        elif cancel == "back":
                            kodi.call("Input.Back")
                        else:
                            player_id = kodi.play(local)
                        kodi.wait_until(lambda: kodi.window() != 12018)
                        provider.release_discovery.set()
                        assert provider.discovery_replied.wait(3)
                        sleep(0.25)
                        assert provider.calls["resolve"] == resolved, provider.calls
                        assert provider.calls["list"] == listed, provider.calls
                        assert provider.calls["discover"] == discovered + 1, provider.calls
                        if cancel == "replace":
                            kodi.stop(player_id)
                        else:
                            assert kodi.call("Player.GetActivePlayers") == []
                    print("Retrieval modal, duplicate Play, Stop, Back and ordinary playback passed")
                    if measure_frames:
                        clean = library / "episode-tmdb-900000003.s01e02.mkv"
                        clean.touch()
                        index["episode:tmdb:900000003"] = index["episode:tmdb:900000002"]
                        write_json(root / "index.json", index)
                        provider.mode = "clean"
                        provider.resolve_seconds.clear()
                        player_id, frame_delay = play_to_frame(kodi, clean, "blue")
                        kodi.stop(player_id)
                        print(f"Remote-only Play to first visible Xvfb frame: {frame_delay:.3f}s")
                        print(f"Discovery from search request through list response: "
                              f"{1000 * (provider.listed_at - provider.discovered_at):.2f}ms")
                        for route, elapsed in provider.resolve_seconds:
                            print(f"Resolver request {route} through response: {1000 * elapsed:.2f}ms")
            finally:
                provider.shutdown()


def prowlarr_playback_check(userdata, port):
    root = userdata / "appliance"
    library = root / "library"
    library.mkdir(parents=True)
    scenarios = {
        "metadata": None,
        "redirect": None,
        "search-denied": "Invalid Prowlarr Key",
        "no-hash": "No Usable Releases",
        "account-denied": "Relink TorBox",
        "throttled": "Too Many Requests",
        "uncached": "No Cached Copies",
        "member": "No Matching File",
        "link": "Link Failed",
    }
    entries = {}
    anchors = {}
    for i, scenario in enumerate(scenarios, 900000080):
        anchor = library / f"movie-tmdb-{i}.mkv"
        anchor.touch()
        entries[f"movie:tmdb:{i}"] = {"title": "Index Movie", "query": "Index Movie (2026)"}
        anchors[scenario] = anchor
    write_json(root / "index.json", entries)
    video = root / "synthetic.mkv"
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                    "-i", "color=size=160x90:rate=10", "-t", "40", "-c:v", "mpeg4", str(video)],
                   check=True)
    info = b"d6:lengthi4e4:name5:a.mkv12:piece lengthi4e6:pieces20:ABCDEFGHIJKLMNOPQRSTe"
    release_hash = hashlib.sha1(info).hexdigest()

    class ProwlarrProvider(Provider):
        def json(self, data, status=200):
            self.reply(status, json.dumps(data).encode(), "application/json")

        def do_GET(self):
            mode = self.server.mode
            url = urlsplit(self.path)
            if url.path == "/api/v1/search":
                assert self.headers["X-Api-Key"] == "synthetic-prowlarr"
                if mode == "search-denied":
                    self.json({}, 401)
                    return
                release = {"title": "Index.Movie.2026.1080p", "indexerId": 7, "protocol": "torrent"}
                if mode == "metadata":
                    sleep(5.25)
                    release["description"] = "x" * (2 * 1024 * 1024)
                if mode == "no-hash":
                    release["downloadUrl"] = "http://example.invalid/7/download?ignored=1"
                else:
                    release["magnetUrl"] = base + "/7/download?link=fixture"
                self.json([release])
            elif url.path == "/7/download":
                assert self.headers.get("X-Api-Key") is None
                if mode == "redirect":
                    self.reply(302, b"", "text/plain",
                               [("Location", "magnet:?xt=urn:btih:" + release_hash)])
                else:
                    self.reply(200, b"d4:info" + info + b"e", "application/x-bittorrent")
            elif url.path.endswith("/mylist"):
                if mode in {"account-denied", "throttled"}:
                    self.json({"success": False}, 403 if mode == "account-denied" else 429)
                    return
                listed = {"hash": release_hash, "id": 7, "download_finished": True,
                          "download_present": True, "files": [
                              {"id": 6, "name": "Index.Movie.1996.1080p.mkv" if mode == "member"
                               else "Index.Movie.2026-GROUP.mkv", "size": len(self.server.media)}]}
                self.json({"success": True, "data": [] if mode == "uncached" else [listed]})
            elif url.path.endswith("/requestdl"):
                assert parse_qs(url.query) == {"torrent_id": ["7"], "file_id": ["6"]}
                self.server.calls["link"] += 1
                if mode == "link":
                    self.json({"success": False}, 404)
                else:
                    self.json({"success": True, "data": base + "/playing.mkv"})
            else:
                super().do_GET()

        do_HEAD = do_GET

    with ThreadingHTTPServer(("127.0.0.1", 0), ProwlarrProvider) as server:
        server.media = video.read_bytes()
        server.calls = Counter()
        base = f"http://127.0.0.1:{server.server_port}"
        write_json(root / "providers.json", {"fixture": base, "prowlarrKey": "synthetic-prowlarr"})
        Thread(target=server.serve_forever, daemon=True).start()
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
                kodi = Kodi(connection)
                for mode, reason in scenarios.items():
                    server.mode = mode
                    anchor = anchors[mode]
                    if reason is None:
                        player = kodi.play(anchor, timeout=25)
                        kodi.seek(player, 38)
                        assert kodi.wait_for("Player.OnStop")["end"] is True
                    else:
                        kodi.call("Player.Open", item={"file": str(anchor)})
                        kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                        assert kodi.label("Control.GetLabel(1)") == reason, mode
                        kodi.call("Input.Back")
                        kodi.wait_until(lambda: kodi.window() != 12018)
                assert server.calls["link"] == 3
                print("Delayed and large Prowlarr results, proxy torrent and magnet playback, "
                      "and seven distinct source failures passed.")
                kodi.call("Application.Quit")
        finally:
            server.shutdown()


def cached_discovery_check(userdata, port, public=False):
    from xml.etree import ElementTree

    root = userdata / "appliance"
    library = root / "library"
    library.mkdir(parents=True)
    movie = library / "movie-tmdb-900000051.mkv"
    episode = library / "episode-tmdb-900000052.s01e02.mkv"
    uncached = library / "movie-tmdb-900000053.mkv"
    ambiguous = library / "episode-tmdb-900000054.s01e02.mkv"
    wider = library / "episode-tmdb-900000057.s01e02.mkv"
    empty = library / "episode-tmdb-900000058.s01e02.mkv"
    daily = library / "episode-tmdb-900000061.s12e103.mkv"
    for anchor in (movie, episode, uncached, ambiguous, wider, empty, daily):
        anchor.touch()
    write_json(root / "index.json", {
        "movie:tmdb:900000051": {"query": "Cache Movie (2026)", "title": "Cache Movie"},
        "episode:tmdb:900000052": {"query": "Cache Show", "title": "Return", "episode": "s01e02",
                                  "runtimeSeconds": 2700, "seriesId": "tmdb:900000055"},
        "movie:tmdb:900000053": {"query": "Cold Movie", "title": "Cold Movie"},
        "episode:tmdb:900000054": {"query": "Double Show", "title": "Return", "episode": "s01e02",
                                  "seriesId": "tmdb:900000056"},
        "episode:tmdb:900000057": {"query": "Wider Show", "title": "Return", "episode": "s01e02",
                                  "seriesId": "tmdb:900000059"},
        "episode:tmdb:900000058": {"query": "Empty Show", "title": "Return", "episode": "s01e02",
                                  "seriesId": "tmdb:900000060"},
        "episode:tmdb:900000061": {"query": "Nightly Starring Alex Reed", "title": "Jane Doe, Chris Smith",
                                  "episode": "s12e103", "seriesId": "tmdb:900000062",
                                  "airDate": "2026-01-03", "talkShow": True},
    })
    source = root / "synthetic.mkv"
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                    "-i", "color=size=160x90:rate=10", "-t", "40", "-c:v", "mpeg4",
                    str(source)], check=True)
    media = source.read_bytes()
    releases = {
        "a" * 40: ["Cache.Movie.2026.1080p.WEB-DL.mkv"],
        "b" * 40: ["Cache.Show.S01E02.Wrong.mkv", "Cache.Show.S01E03.Return.mkv",
                   "Cache.Show.S01E02.720p.WEB-DL.mkv"],
        "c" * 40: ["Cold.Movie.1080p.WEB-DL.mkv"],
        "d" * 40: ["Double.Show.S01E02.Return.mkv", "second/Double.Show.S01E02.Return.mkv"],
        "e" * 40: ["Cache.Show.S01E02.Return.1080p.WEB-DL.mkv"],
        "f" * 40: ["Wider.Show.Season.1.Episode.2.Return.mkv"],
        "1" * 40: ["Empty.Show.S1.E2.Return.mkv"],
        "2" * 40: ["Alex.Reed.2026.01.04.Jane.Doe.1080p.mkv",
                   "Alex.Reed.2026.01.03.Jane.Doe.1080p.mkv"],
    }
    cache = {
        hash_: {"hash": hash_, "files": [
            {"name": name, "size": len(media)} for name in names]}
        for hash_, names in releases.items() if hash_ != "c" * 40
    }
    cache["e" * 40]["files"][0]["size"] = 2_000_000_000
    account = {}
    member_lookups = Counter()
    additions = []
    resolutions = []
    queries = []
    optional = []

    class CacheProvider(Provider):
        def json_reply(self, data, status=200):
            self.reply(status, json.dumps({"success": status == 200, "data": data}).encode(),
                       "application/json")

        def do_GET(self):
            url = urlsplit(self.path)
            query = parse_qs(url.query)
            if url.path == "/api/torznab":
                assert public or query.get("tmdbid") == ["900000053"] or query.get("q") == ["Cold Movie"]
                assert "Authorization" not in self.headers and "X-Api-Key" not in self.headers
                assert query["limit"] == ["50"]
                if "q" in query:
                    terms, = query["q"]
                    queries.append(terms)
                    assert query["t"] == (["movie"] if terms == "Cold Movie" else ["tvsearch"])
                    digits = {"Cold Movie": "", "Wider Show s01e02": "d", "Wider Show s01": "",
                              "Wider Show Season 1": "f", "Empty Show s01e02": "",
                              "Empty Show s01": "1", "Empty Show Season 1": "",
                              "Alex Reed 2026.01.03": "2", "Nightly Starring Alex Reed 2026.01.03": "",
                              "Nightly Starring Alex Reed s12e103": "", "Nightly Starring Alex Reed s12": "",
                              "Nightly Starring Alex Reed Season 12": "",
                              "Double Show s01e02": "d", "Double Show s01": "d",
                              "Double Show Season 1": "d"}[terms]
                else:
                    title_id, = query["tmdbid"]
                    episode = query.get("ep", [""])[0]
                    queries.append((title_id, episode))
                    if title_id in ("900000055", "900000056", "900000059", "900000060"):
                        assert query["t"] == ["tvsearch"] and query["season"] == ["1"]
                    elif title_id == "900000062":
                        assert query["t"] == ["tvsearch"] and query["season"] == ["12"]
                    else:
                        assert query["t"] == ["movie"]
                    digits = {"900000051": "a", "900000055": "e" if episode == "2" else "b",
                              "900000053": "c", "900000056": "d", "900000059": "d",
                              "900000060": "", "900000062": ""}[title_id]
                if query.get("tmdbid") == ["900000053"] and "c" * 40 in additions:
                    digits = ""
                rss = ElementTree.Element("rss", {"xmlns:torznab": "http://torznab.com/schemas/2015/feed"})
                channel = ElementTree.SubElement(rss, "channel")
                for digit in digits:
                    item = ElementTree.SubElement(channel, "item")
                    ElementTree.SubElement(item, "title").text = releases[digit * 40][-1]
                    ElementTree.SubElement(item, "size").text = "40000000000"
                    ElementTree.SubElement(item, "torznab:attr", name="infohash", value=digit * 40)
                self.reply(200, ElementTree.tostring(rss), "application/rss+xml")
            elif url.path == "/api/v1/search" and "q" in query:
                terms, = query["q"]
                queries.append(terms)
                assert "Authorization" not in self.headers and "X-Api-Key" not in self.headers
                digits = {"Cache Movie (2026)": "a", "Cache Show s01e02": "e",
                          "Cache Show s01": "be", "Cold Movie": "c",
                          "Double Show s01e02": "d", "Double Show s01": "d",
                          "Double Show Season 1": "d"}[terms]
                if terms == "Cold Movie" and "c" * 40 in additions:
                    digits = ""
                results = [{"infohash": digit * 40, "title": releases[digit * 40][-1], "seeders": 42,
                            "size": 40_000_000_000} for digit in digits]
                body = {"success": True, "results": results}
                self.reply(200, json.dumps(body).encode(), "application/json")
            elif url.path == "/api/v1/search":
                assert self.headers["X-Api-Key"] == "synthetic-prowlarr"
                optional.append(query["query"][0])
                if optional[-1] in ("Double Show", "Double Show s01", "Nightly Starring Alex Reed",
                                    "Alex Reed 2026.01.03"):
                    self.reply(200, b"[]", "application/json")
                elif optional[-1] == "Cache Show":
                    body = [{"infoHash": "b" * 40, "title": "Cache.Show.S01.720p.WEB-DL"}]
                    self.reply(200, json.dumps(body).encode(), "application/json")
                else:
                    self.json_reply(None, 503)
            elif url.path.endswith("/checkcached"):
                assert query["list_files"] == ["true"] and query["format"] == ["object"]
                assert len(query["hash"]) == len(set(query["hash"]))
                if "d" * 40 in query["hash"]:
                    self.server.calls["ambiguous-cache"] += 1
                if public and "b" * 40 in query["hash"]:
                    self.server.calls["episode-cache"] += 1
                    if self.server.calls["episode-cache"] == 1:
                        sleep(6)  # First GET exceeds the provider timeout.
                        return
                self.json_reply({hash_: cache[hash_] for hash_ in query["hash"] if hash_ in cache})
            elif url.path.endswith("/mylist"):
                if "id" in query:
                    torrent_id = int(query["id"][0])
                    member_lookups[torrent_id] += 1
                    assert query["files"] == ["true"]
                    if account[torrent_id]["hash"] == "c" * 40:
                        if complete.is_set():
                            account[torrent_id].update(download_present=True, download_finished=True)
                        self.json_reply(account[torrent_id])
                    elif torrent_id == 1 and member_lookups[torrent_id] == 1:
                        self.json_reply(dict(account[torrent_id], files=None, download_present=False))
                    else:
                        self.json_reply(account[torrent_id])
                else:
                    self.json_reply(list(account.values()))
            elif url.path.endswith("/requestdl"):
                route = (int(query["torrent_id"][0]), int(query["file_id"][0]))
                resolutions.append(route)
                source_name = "expired.mkv" if len(resolutions) == 1 else "playing.mkv"
                self.json_reply(f"http://127.0.0.1:{self.server.server_port}/{source_name}")
            else:
                super().do_GET()

        def do_POST(self):
            assert self.path == "/v1/api/torrents/createtorrent"
            body = self.rfile.read(int(self.headers["Content-Length"]))
            message = BytesParser(policy=policy.default).parsebytes(
                f"Content-Type: {self.headers['Content-Type']}\r\n\r\n".encode() + body)
            fields = {part.get_param("name", header="Content-Disposition"): part.get_content()
                      for part in message.iter_parts()}
            prefix = "magnet:?xt=urn:btih:"
            assert fields["magnet"].startswith(prefix)
            hash_ = fields["magnet"][len(prefix):]
            if hash_ == "c" * 40:
                assert fields["add_only_if_cached"] == "false" and hash_ not in additions
                additions.append(hash_)
                torrent_id = len(additions)
                account[torrent_id] = dict(id=torrent_id, hash=hash_, progress=0.42,
                    download_finished=False, download_present=False, download_state="downloading",
                    files=[dict(id=30, name=releases[hash_][0], size=len(media))])
                self.json_reply({"hash": hash_, "torrent_id": torrent_id})
                return
            assert fields["add_only_if_cached"] == "true", fields
            assert hash_ not in additions and hash_ in cache, hash_
            additions.append(hash_)
            if hash_ == "e" * 40:
                del cache[hash_]
                self.json_reply(None, 409)
                return
            torrent_id = len(additions)
            account[torrent_id] = dict(
                cache[hash_], id=torrent_id, download_finished=True, download_present=True,
                name="Synthetic.Root",
                files=[dict(member, id=i + 20, name="Synthetic.Root/" + member["name"])
                       for i, member in enumerate(cache[hash_]["files"])])
            if hash_ == "a" * 40:
                self.close_connection = True
                return
            self.json_reply({"hash": hash_, "torrent_id": torrent_id})

        do_HEAD = do_GET

    complete = Event()
    with ThreadingHTTPServer(("127.0.0.1", 0), CacheProvider) as provider:
        provider.media = media
        provider.calls = Counter()
        Thread(target=provider.serve_forever, daemon=True).start()
        base = f"http://127.0.0.1:{provider.server_port}"
        mode = "publicDiscoveryFixture" if public else "cacheFixture"
        config = {"fixture": base, mode: True}
        write_json(root / "providers.json", config)
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
                kodi = Kodi(connection)
                player = kodi.play(movie, timeout=20)
                kodi.seek(player, 38)
                assert kodi.wait_for("Player.OnStop")["end"] is True
                assert additions == ["a" * 40] and resolutions == [(1, 20), (1, 20)]
                assert member_lookups[1] >= 3
                assert provider.calls["expired"] > 0 and not optional
                print("Empty account played a movie, recovered a lost add reply and refreshed its expired link.")

                player = kodi.play(episode, timeout=20)
                kodi.seek(player, 38)
                assert kodi.wait_for("Player.OnStop")["end"] is True
                assert additions == [digit * 40 for digit in "aeb"], additions
                assert resolutions == [(1, 20), (1, 20), (3, 22)], resolutions
                if public:
                    assert provider.calls["episode-cache"] == 2
                    assert queries == [("900000051", ""), ("900000055", "2"), ("900000055", "")]
                else:
                    assert queries[:3] == ["Cache Movie (2026)", "Cache Show s01e02", "Cache Show s01"]
                print("With Prowlarr absent, eviction advanced to the exact member of the cached pack.")

                write_json(root / "providers.json",
                           dict(config, prowlarr=base, prowlarrKey="synthetic-prowlarr"))
                for anchor in (movie, episode):
                    player = kodi.play(anchor, timeout=20)
                    kodi.stop(player)
                assert len(additions) == 3 and resolutions[-2:] == [(1, 20), (3, 22)]
                print("Optional discovery failure and a duplicate release preserved the ready routes.")

                for anchor in (uncached, ambiguous):
                    kodi.call("Player.Open", item={"file": str(anchor)})
                    kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                    kodi.call("Input.Back")
                    kodi.wait_until(lambda: kodi.window() != 12018)
                    assert kodi.call("Player.GetActivePlayers") == []
                assert len(additions) == 3 and len(resolutions) == 5
                assert optional == ["Cache Movie (2026)", "Cache Show", "Cold Movie",
                                    "Double Show", "Double Show s01"], optional
                assert provider.calls["ambiguous-cache"] == 1
                print("Uncached and ambiguous releases ended without acquisition or resolution.")
                if public:
                    for anchor in (wider, empty):
                        player = kodi.play(anchor, timeout=20)
                        kodi.stop(player)
                    assert additions[-2:] == ["f" * 40, "1" * 40], additions
                    assert provider.calls["ambiguous-cache"] == 2
                    assert optional[-2:] == ["Wider Show", "Empty Show"], optional
                    assert queries[-10:] == [
                        ("900000059", "2"), ("900000059", ""), "Wider Show s01e02",
                        "Wider Show s01", "Wider Show Season 1", ("900000060", "2"),
                        ("900000060", ""), "Empty Show s01e02", "Empty Show s01",
                        "Empty Show Season 1"], queries
                    print("Empty and unconfirmed ID searches recovered exact episodes by season name.")
                    player = kodi.play(daily, timeout=20)
                    kodi.stop(player)
                    assert additions[-1] == "2" * 40 and resolutions[-1] == (len(additions), 21)
                    assert ("900000062", "103") in queries and "Alex Reed 2026.01.03" in queries
                    assert optional[-1] == "Alex Reed 2026.01.03", optional
                    print("Date-based discovery verified the host, air date and first guest.")
                write_json(root / "providers.json", {"fixture": base, "combinedFixture": True})

                def request_cold(later=False):
                    kodi.call("Player.Open", item={"file": str(uncached)})
                    kodi.wait_until(lambda: kodi.window() == 12018 and kodi.focused(3))
                    if later:
                        assert "42 seeders" in kodi.label("Window.Property(Detail)")
                    else:
                        assert kodi.label("Control.GetLabel(1)") == "Already downloading on TorBox"
                    assert set(queries[-2 if later else -3:]) == {("900000053", ""), "Cold Movie"}
                    kodi.call("Input.Down")
                    if later:
                        kodi.wait_until(lambda: "play when ready" in kodi.label())
                        kodi.call("Input.Down")
                    kodi.wait_until(lambda: ("for later" if later else "play when ready") in kodi.label())
                    kodi.request("Input.Select")

                request_cold(later=True)
                kodi.wait_until(lambda: "c" * 40 in additions and kodi.window() != 12018)
                assert not kodi.call("Player.GetActivePlayers")
                for action in ("Input.Back", "Input.Select"):
                    request_cold()
                    kodi.wait_until(lambda: kodi.focused(7) and kodi.label("Window.Property(Time)") == "42%")
                    assert kodi.visible(20) and kodi.label("Control.GetLabel(1)") == "Caching on TorBox"
                    kodi.call(action)
                    kodi.wait_until(lambda: kodi.window() != 12018)
                    assert not kodi.call("Player.GetActivePlayers")
                # A completed download still needs an exact file. An unrelated
                # member must stop here without ever requesting a playable URL.
                before = len(resolutions)
                pending = account[len(additions)]
                pending["files"][0]["name"] = "Unrelated.Movie.mkv"
                request_cold()
                kodi.wait_until(lambda: kodi.label("Window.Property(Time)") == "42%")
                complete.set()
                kodi.wait_until(lambda: kodi.focused(3) and kodi.label("Control.GetLabel(1)") == "No Matching File")
                assert len(resolutions) == before
                kodi.call("Input.Back")
                kodi.wait_until(lambda: kodi.window() != 12018)
                complete.clear()
                pending.update(download_finished=False, download_present=False)
                pending["files"][0]["name"] = releases["c" * 40][0]
                request_cold()
                kodi.wait_until(lambda: kodi.label("Window.Property(Time)") == "42%")
                complete.set()
                player = kodi.start()
                assert additions.count("c" * 40) == 1 and resolutions[-1] == (len(additions), 30)
                kodi.stop(player)
                print("Combined search, cache for later, Back, Cancel and verified auto-play used one add.")
                kodi.call("Application.Quit")
        finally:
            provider.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("userdata", type=Path, help="userdata folder of an isolated Kodi profile")
    parser.add_argument("--port", type=int, default=19090)
    parser.add_argument("--language-phase", choices=["first", "restart", "second-profile"])
    parser.add_argument("--video-queue", action="store_true")
    parser.add_argument("--pi3-playback", action="store_true")
    parser.add_argument("--recovery-phase", choices=["first", "restart"])
    parser.add_argument("--library-phase", choices=["first", "restart"])
    parser.add_argument("--home-phase", choices=["first", "restart"])
    parser.add_argument("--home-posters", action="store_true",
                        help="verify Local Media and Watched on the same 1280x720x24 Xvfb display as Kodi")
    parser.add_argument("--account-phase", choices=["first", "online-restart", "local-restart"])
    parser.add_argument("--catalog-cleanup", action="store_true")
    parser.add_argument("--catalog", action="store_true")
    parser.add_argument("--watch-status", action="store_true")
    parser.add_argument("--gui-resolution-phase", choices=["first", "capped", "restored"])
    parser.add_argument("--screensaver", action="store_true")
    parser.add_argument("--screensaver-4k", action="store_true",
                        help="check the default gradient on Kodi's 3840x2160x24 Xvfb display")
    parser.add_argument("--smb-folder", action="store_true")
    parser.add_argument("--remote-settings", nargs="?", const="full", choices=["full", "first", "restart"],
                        help="Use first and restart across Kodi launches to verify persistence")
    parser.add_argument("--remote-host",
                        help="IPv4 address to probe for HTTP and LAN TCP during remote settings checks")
    parser.add_argument("--prowlarr-playback", action="store_true")
    parser.add_argument("--cached-discovery", action="store_true")
    parser.add_argument("--public-discovery", action="store_true")
    parser.add_argument("--measure-frames", action="store_true",
                        help="sample first visible frames on a 1280x720x24 Linux Xvfb display")
    args = parser.parse_args()
    userdata = args.userdata.resolve(strict=True)
    if args.language_phase:
        language_check(userdata, args.port, args.language_phase)
    elif args.pi3_playback:
        pi3_playback_check(userdata, args.port)
    elif args.video_queue:
        video_queue_check(userdata, args.port)
    elif args.recovery_phase:
        recovery_check(userdata, args.port, args.recovery_phase)
    elif args.library_phase:
        library_check(userdata, args.port, args.library_phase)
    elif args.home_phase:
        home_check(userdata, args.port, args.home_phase)
    elif args.home_posters:
        home_posters_check(userdata, args.port)
    elif args.account_phase:
        account_check(userdata, args.port, args.account_phase)
    elif args.catalog_cleanup:
        catalog_cleanup_check(userdata, args.port)
    elif args.catalog:
        catalog_check(userdata, args.port)
    elif args.watch_status:
        watch_status_check(userdata, args.port)
    elif args.gui_resolution_phase:
        gui_resolution_check(args.port, args.gui_resolution_phase)
    elif args.screensaver:
        screensaver_check(userdata, args.port)
    elif args.screensaver_4k:
        screensaver_4k_check(args.port)
    elif args.smb_folder:
        smb_folder_check(userdata, args.port)
    elif args.remote_settings:
        remote_settings_check(userdata, args.port, args.remote_host, args.remote_settings)
    elif args.public_discovery:
        cached_discovery_check(userdata, args.port, public=True)
    elif args.prowlarr_playback:
        prowlarr_playback_check(userdata, args.port)
    elif args.cached_discovery:
        cached_discovery_check(userdata, args.port)
    else:
        run(userdata, args.port, args.measure_frames)
