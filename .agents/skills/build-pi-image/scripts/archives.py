"""Fetch only SHA-256 pinned archives under LibreELEC's per-source lock."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

MIRRORS = {
    "commons-lang3-3.14.0.tar.gz":
        "https://mirrors.mit.edu/kodi/build-deps/sources/commons-lang3-3.14.0-bin.tar.gz",
    "libinput-1.25.0.tar.bz2":
        "https://mirrors.xmission.com/gentoo/distfiles/97/libinput-1.25.0.tar.bz2",
    "nano-7.2.tar.xz": "https://ftp.gnu.org/gnu/nano/nano-7.2.tar.xz",
    "v4l-utils-1.30.1.tar.xz":
        "https://mirror.freedif.org/pub/blfs/conglomeration/v4l-utils/v4l-utils-1.30.1.tar.xz",
}


def matches(path, expected):
    if not path.is_file():
        return False
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest() == expected


def download(url, path):
    try:
        return subprocess.run(["wget", "-q", "--timeout=30", "--tries=1", "-O", path, "--", url],
                              timeout=1800).returncode == 0
    except subprocess.TimeoutExpired:
        return False


def fetch(path, expected, primary, mirror, cache, history):
    if not re.fullmatch("[a-f0-9]{64}", expected):
        raise ValueError("Missing archive pin")

    def note(message):
        with history.open("a") as log:
            print(time.strftime("%FT%TZ", time.gmtime()), path.name, message, file=log)

    cached = cache / expected
    with tempfile.TemporaryDirectory(dir=path.parent) as temp:
        partial = Path(temp) / "archive"
        if matches(path, expected):
            origin = primary
            if cached.is_file():
                return origin
        else:
            if cached.is_file():
                shutil.copyfile(cached, partial)
                if matches(partial, expected):
                    partial.replace(path)
                    note("verified cache hit")
                    return primary
                note("discarded corrupt cache copy")
            urls = list(dict.fromkeys(filter(None, [MIRRORS.get(path.name), primary, mirror])))
            rejected = set()
            for attempt, delay in enumerate((0, 15, 60), 1):
                if len(rejected) == len(urls):
                    break
                if delay:
                    note(f"retry {attempt}/3 in {delay}s")
                    time.sleep(delay)
                for index, origin in enumerate(urls, 1):
                    if origin in rejected:
                        continue
                    if not download(origin, partial):
                        note(f"source {index} unavailable")
                    elif matches(partial, expected):
                        partial.replace(path)
                        note(f"verified source {index} on attempt {attempt}")
                        break
                    else:
                        rejected.add(origin)
                        note(f"source {index} checksum mismatch")
                else:
                    continue
                break
            if not matches(path, expected):
                note("sources exhausted, inspect package log and supply matching archive")
                raise SystemExit(f"Cannot get verified archive {path.name}")
        try:
            with tempfile.TemporaryDirectory(dir=cache) as staging:
                copy = Path(staging) / "archive"
                shutil.copyfile(path, copy)
                copy.replace(cached)
        except OSError:
            note("cache write unavailable")
        return origin


if __name__ == "__main__":
    os.umask(0o077)
    print(fetch(Path(sys.argv[1]), *sys.argv[2:], Path("/archive-cache"),
                Path("/build/archive-history.log")))
