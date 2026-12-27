#!/usr/bin/env python3
"""Preflight the private catalog credential and verify the actual released Pi payloads."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
from urllib.error import URLError
from urllib.parse import urlencode
from urllib.request import Request, urlopen
from xml.etree import ElementTree

from targets import TARGETS


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_credential(path):
    token = path.read_text().strip()
    require(token and not any(c.isspace() for c in token), "Expected a plain TMDB credential file")
    url = "https://api.themoviedb.org/3/trending/all/day"
    if re.fullmatch(r"[0-9a-fA-F]{32}", token):
        request = Request(url + "?" + urlencode({"api_key": token}))
    else:
        request = Request(url, headers={"Authorization": "Bearer " + token})
    try:
        with urlopen(request, timeout=20) as reply:
            rows = json.load(reply)["results"]
        require(any(row.get("media_type") in ("movie", "tv") for row in rows),
                "TMDB did not return a trending movie or show")
    except (URLError, ValueError, KeyError, OSError):
        raise ValueError("TMDB catalog preflight failed. Check the project credential and network.") from None


def digest(stream):
    sha = hashlib.sha256()
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        sha.update(block)
    return sha.hexdigest()


def partitions(mbr, length):
    require(mbr[510:] == b"\x55\xaa", "Invalid flash-image partition table")
    boot, storage = [struct.unpack_from("<B3xII", mbr, 450 + n * 16) for n in range(2)]
    require(boot[0] in (0x0b, 0x0c, 0x0e) and storage[0] == 0x83 and
            0 < boot[1] < boot[1] + boot[2] <= storage[1] < storage[1] + storage[2] <= length // 512,
            "Invalid FAT boot or Linux storage partition bounds")
    return boot[1] * 512


def check_packages(paths, test_ssh):
    units = "usr/lib/systemd/system/"
    media = "usr/share/kodi/media/"
    required = {"usr/lib/libshairplay.so", "usr/lib/libcec.so", "usr/lib/libnfs.so", "usr/lib/libsmbclient.so",
                "usr/lib/libdbus-1.so", "usr/sbin/connmand", "usr/sbin/seedrng", "usr/bin/kodi-send",
                media + "english/strings.po", media + "english/langinfo.xml",
                media + "ui/language/resource.language.en_gb/strings.po",
                media + "metadata/local.xml", media + "sounds/resources/sounds.xml",
                media + "sounds/resources/click.wav",
                units + "avahi-daemon.service", units + "connman.service", units + "iwd.service",
                units + "udevil-mount@.service", "usr/sbin/smbd", "etc/samba/slideshow.conf",
                "usr/lib/vfs/fruit.so", "usr/lib/vfs/streams_xattr.so",
                units + "appliance-slideshow.service"}
    required.update(media + f"controllers/{device}/resources/{name}"
                    for device in ("default", "keyboard", "mouse")
                    for name in ("layout.xml", "language/resource.language.en_gb/strings.po"))
    excluded = {units + "smbd.service", units + "nmbd.service",
                units + "multi-user.target.wants/appliance-slideshow.service",
                "usr/sbin/nmbd", "usr/sbin/wsdd2", "usr/sbin/openvpn",
                "usr/bin/wg", "usr/bin/espeak-ng", "usr/bin/texturecache.py",
                units + "samba-config.service", "usr/lib/samba/samba-autoshare",
                "usr/lib/libbluray.so", "usr/lib/libplist-2.0.so",
                media + "ui/xml/Settings.xml", media + "ui/xml/SettingsCategory.xml",
                "etc/profile.d/00-addons.conf", "etc/profile.d/99-kodi.conf",
                "usr/share/kodi/system/addon-manifest.xml", "usr/share/kodi/addons", "usr/lib/kodi/addons",
                "usr/sbin/service-addon-wrapper", "usr/lib/systemd/system-sleep.serial/10-addon-sleep.sh",
                "usr/lib/entropy/add-entropy", "usr/bin/kodi-ps3remote", "usr/bin/bcmstat.sh",
                "usr/sbin/samba-gpupdate", "usr/bin/rpi-eeprom-config", "usr/bin/ukify",
                "usr/lib/libinput", "usr/lib/bluez/test", "usr/bin/lirc-make-devinput",
                "usr/lib/libreelec/backup-restore", "usr/lib/libreelec/factory-reset",
                units + "kodi-waitonnetwork.service", units + "kodi-cleanlogs.service"}
    excluded.update(path for path in paths if
                    path.startswith(("usr/bin/python", "usr/lib/python", "usr/lib/libpython",
                                     "usr/share/kodi/addons/", "usr/lib/kodi/addons/")) or
                    (path.startswith(media + "ui/media/") and path != media + "ui/media/Textures.xbt") or
                    path.endswith((".py", ".pyc", ".pyo", "/addon.xml", "/addons.xml")) or
                    (path.startswith(media) and "/language/resource.language." in path and
                     "resource.language.en_gb" not in path.split("/")))
    (required if test_ssh else excluded).add("usr/bin/gdb")
    require(not required - paths, f"Missing appliance files: {sorted(required - paths)}")
    require(not excluded & paths, f"Unexpected appliance files: {sorted(excluded & paths)}")


def check_boot(directory, board):
    kernel = directory / "kernel.img"
    if board.arch == "arm":
        with kernel.open("rb") as source:
            require(source.read(40)[36:] == b"\x18\x28\x6f\x01", "Wrong ARM zImage")
    else:
        with gzip.open(kernel, "rb") as source:
            require(source.read(60)[56:] == b"ARM\x64", "Wrong ARM64 Image")
    for name, model in board.trees.items():
        tree = (directory / name).read_bytes()
        require(tree.startswith(b"\xd0\x0d\xfe\xed") and model + b"\0" in tree,
                f"Wrong device tree: {name}")
    for name, expected in board.firmware.items():
        with (directory / name).open("rb") as source:
            require(digest(source) == expected, f"Wrong boot firmware: {name}")


def verify_image(target, revision, version, online, evaluation, credential, release, profile, public=None):
    board = TARGETS[profile]
    images = list(target.glob(f"LibreELEC-{board.board}-*-{version}.img.gz"))
    require(len(images) == 1, "Missing or ambiguous flash image for this build")
    image, = images
    name = image.name[:-len(".img.gz")]
    update = target / (name + ".tar")
    require(update.is_file(), "Matching update archive is missing")
    with tempfile.TemporaryDirectory(dir=target) as temp:
        temp = Path(temp)
        raw = temp / "flash.img"
        with gzip.open(image, "rb") as source, raw.open("wb") as dest:
            shutil.copyfileobj(source, dest)
        with raw.open("rb") as source:
            offset = partitions(source.read(512), raw.stat().st_size)
        fat = f"{raw}@@{offset}"
        system = temp / "SYSTEM"
        with tarfile.open(update) as bundle:
            files = {"SYSTEM": "target/SYSTEM", "kernel.img": "target/KERNEL"}
            for boot_file in ("config.txt", "distroconfig.txt", *board.trees, *board.firmware):
                files[boot_file] = f"3rdparty/bootloader/{boot_file}"
            for boot_file, member in files.items():
                dest = temp / boot_file
                subprocess.run(["mcopy", "-i", fat, "::/" + boot_file, dest], check=True)
                with bundle.extractfile(f"{name}/{member}") as archived, dest.open("rb") as actual:
                    require(dest.stat().st_size and digest(archived) == digest(actual),
                            f"Flash and update disagree on {boot_file}")

        check_boot(temp, board)

        def content(path):
            return subprocess.check_output(["unsquashfs", "-cat", system, path])

        kodi = content("usr/lib/kodi/kodi.bin")
        require(kodi[:6] == b"\x7fELF" + bytes((board.elf_class, 1)) and
                int.from_bytes(kodi[18:20], "little") == board.elf_machine and
                b"/trending/all/day" in kodi, f"Missing {board.board} appliance Kodi")
        require(all(marker in kodi for marker in (b"net.connman.Manager", b"GetServices", b"RegisterAgent")),
                "Missing native ConnMan support")
        require(b"libpython" not in kodi, "Kodi still references libpython")
        sender = content("usr/bin/kodi-send")
        require(sender[:6] == kodi[:6] and sender[18:20] == kodi[18:20], "Missing native Kodi control tool")
        ui = "usr/share/kodi/media/ui/"
        home = content(ui + "xml/Home.xml")
        require(b"Window.Property(ApplianceSetupComplete)" in home and
                b"Window.Property(ApplianceAtHome)" in home, "Missing appliance Home")
        textures = content(ui + "media/Textures.xbt")
        require(b"appliancetorboxqr.png" in textures.lower() and
                b"ApplianceTorBoxQR.png" in content(ui + "xml/DialogConfirm.xml"),
                "Missing packaged TorBox phone-link QR")
        for unit in ("add-entropy", "add-random-at-shutdown"):
            require(b"ExecStart=/usr/sbin/seedrng -d /storage/.cache/seedrng" in
                    content(f"usr/lib/systemd/system/{unit}.service").splitlines(),
                    "Missing persistent BusyBox random seed handling")
        require(b"Timeservers=time.google.com;time1.google.com;time2.google.com;" in
                content("usr/share/connman/settings").splitlines(), "Missing default NTP servers")
        require(b"Environment=TIMEZONE=America/Phoenix" in
                content("usr/lib/systemd/system/tz-data.service").splitlines(),
                "Missing default Phoenix time zone")
        settings = "usr/share/kodi/system/"
        overlay = ElementTree.fromstring(content(settings + "settings/appliance.xml"))
        require(overlay.findtext(".//setting[@id='videoscreen.limitguisize']/default") == board.gui_limit,
                "Wrong GUI resolution default")
        require(content(settings + "appliance-target") == (profile + "\n").encode(),
                "Wrong appliance target in SYSTEM")
        require(content(settings + "appliance-revision").decode().strip() == revision,
                "Wrong appliance revision in SYSTEM")
        require(b"appliance-update.conf" in kodi and
                content(settings + "appliance-update-version").strip() == release.encode(),
                "Missing appliance updater or wrong release number")
        with subprocess.Popen(["unsquashfs", "-ls", system], stdout=subprocess.PIPE, text=True) as proc:
            paths = {line.strip().removeprefix("squashfs-root/") for line in proc.stdout}
            require(proc.wait() == 0, "Cannot list SYSTEM")
        key_path = "etc/ssh/appliance-test.pub"
        units = "usr/lib/systemd/system/"
        unit = content(units + "sshd.service")
        require((key_path in paths) == (public is not None) and
                (key_path.encode() in unit) == (public is not None), "Wrong test SSH mode")
        check_packages(paths, public is not None)
        if public is not None:
            require(content(key_path) == public.read_bytes(), "Wrong test SSH public key")
            require({units + "multi-user.target.wants/sshd.service", "usr/sbin/sshd",
                     "usr/bin/ssh-keygen", "usr/bin/kodi-send"} <= paths and
                    b"ConditionPathExists=|/etc/ssh/appliance-test.pub" in unit.splitlines() and
                    b"ExecStartPre=/usr/bin/ssh-keygen -A" in unit.splitlines() and
                    b"ExecStart=/usr/sbin/sshd -D -o AuthenticationMethods=publickey "
                    b"-o PasswordAuthentication=no -o KbdInteractiveAuthentication=no "
                    b"-o AuthorizedKeysFile=/etc/ssh/appliance-test.pub" in unit.splitlines(),
                    "Missing key-only SSH startup or Kodi control tools")
        require((settings + "appliance-tmdb-token" in paths) == online, "Wrong catalog build mode")
        if online:
            require(content(settings + "appliance-tmdb-token") == credential.read_bytes(),
                    "Packaged TMDB credential differs from the verified file")
        dropin = "usr/lib/systemd/system/kodi.service.d/appliance-evaluation.conf"
        require((dropin in paths) == evaluation, "Wrong discovery evaluation mode")
        if evaluation:
            require(b"Environment=APPLIANCE_BITSEARCH_EVALUATION=1" in content(dropin),
                    "Missing evaluation switch")
    lines = []
    for artifact in (image, update):
        with artifact.open("rb") as f:
            lines.append(f"{digest(f)}  {artifact.name}\n")
    manifest = target / "SHA256SUMS.appliance"
    pending = manifest.with_suffix(".tmp")
    pending.write_text("".join(lines))
    pending.replace(manifest)
    print("Verified flash and update payloads, board, appliance revision, native networking and catalog mode.")


if __name__ == "__main__":
    try:
        if sys.argv[1:] == ["image"]:
            public = Path("/job-tools/test-ssh.pub")
            verify_image(Path("/build/target"), os.environ["APPLIANCE_REVISION"],
                         os.environ["CUSTOM_VERSION"], os.environ["APPLIANCE_CATALOG"] == "online",
                         os.environ["APPLIANCE_EVALUATION"] == "yes", Path("/run/secrets/appliance-tmdb"),
                         os.environ["APPLIANCE_VERSION"], os.environ["APPLIANCE_TARGET"],
                         public if public.is_file() else None)
        elif len(sys.argv) == 3 and sys.argv[1] == "credential":
            check_credential(Path(sys.argv[2]))
        else:
            sys.exit("Usage: verify.py credential FILE | image")
    except (ValueError, OSError, subprocess.CalledProcessError, tarfile.TarError, KeyError) as exc:
        sys.exit(str(exc))
