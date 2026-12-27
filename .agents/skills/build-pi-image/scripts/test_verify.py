"""Exercise the image gates with tiny synthetic FAT, SquashFS and update payloads on Linux."""
import gzip
from pathlib import Path
import struct
import subprocess
import tarfile
import tempfile
import unittest

from verify import check_packages, partitions, verify_image


APPLIANCE_FILES = {
    "usr/sbin/smbd", "etc/samba/slideshow.conf", "usr/lib/systemd/system/appliance-slideshow.service",
    "usr/lib/vfs/fruit.so", "usr/lib/vfs/streams_xattr.so",
    "usr/lib/libshairplay.so", "usr/lib/libcec.so", "usr/lib/libnfs.so", "usr/lib/libsmbclient.so",
    "usr/lib/libdbus-1.so", "usr/sbin/connmand", "usr/sbin/seedrng", "usr/bin/kodi-send",
    "usr/share/kodi/media/english/strings.po", "usr/share/kodi/media/english/langinfo.xml",
    "usr/share/kodi/media/ui/language/resource.language.en_gb/strings.po",
    "usr/share/kodi/media/metadata/local.xml", "usr/share/kodi/media/sounds/resources/sounds.xml",
    "usr/share/kodi/media/sounds/resources/click.wav",
    "usr/share/kodi/media/controllers/default/resources/layout.xml",
    "usr/share/kodi/media/controllers/keyboard/resources/layout.xml",
    "usr/share/kodi/media/controllers/mouse/resources/layout.xml",
    "usr/share/kodi/media/controllers/default/resources/language/resource.language.en_gb/strings.po",
    "usr/share/kodi/media/controllers/keyboard/resources/language/resource.language.en_gb/strings.po",
    "usr/share/kodi/media/controllers/mouse/resources/language/resource.language.en_gb/strings.po",
    "usr/lib/systemd/system/avahi-daemon.service", "usr/lib/systemd/system/connman.service",
    "usr/lib/systemd/system/iwd.service", "usr/lib/systemd/system/udevil-mount@.service",
}


class ImageVerification(unittest.TestCase):
    def test_package_selection(self):
        for path in ("usr/lib/libsmbclient.so", "usr/sbin/connmand", "usr/sbin/seedrng",
                     "usr/share/kodi/media/english/strings.po", "usr/share/kodi/media/metadata/local.xml",
                     "usr/share/kodi/media/controllers/keyboard/resources/layout.xml",
                     "usr/share/kodi/media/sounds/resources/click.wav"):
            with self.subTest(path=path), self.assertRaisesRegex(ValueError, "Missing"):
                check_packages(APPLIANCE_FILES - {path}, False)
        for path in ("usr/lib/systemd/system/smbd.service", "usr/sbin/nmbd",
                     "usr/lib/systemd/system/multi-user.target.wants/appliance-slideshow.service",
                     "usr/bin/gdb", "usr/share/kodi/media/ui/xml/Settings.xml",
                     "usr/share/kodi/system/addon-manifest.xml",
                     "usr/share/kodi/system/library/video/addons.xml",
                     "usr/share/kodi/media/ui/media/ApplianceTorBoxQR.png",
                     "usr/share/kodi/addons/webinterface.default/addon.xml",
                     "usr/share/kodi/addons/service.libreelec.settings/service.py",
                     "usr/share/kodi/addons/skin.estuary/xml/Home.xml",
                     "usr/share/kodi/media/ui/language/resource.language.de_de/strings.po",
                     "usr/lib/libreelec/factory-reset", "usr/lib/bluez/test",
                     "usr/lib/kodi/addons/new.plugin/new.so", "usr/bin/python3.11",
                     "usr/lib/libpython3.so", "usr/lib/python3.12/os.pyc", "usr/bin/script.py",
                     "usr/sbin/service-addon-wrapper", "etc/profile.d/00-addons.conf"):
            with self.subTest(path=path), self.assertRaisesRegex(ValueError, "Unexpected"):
                check_packages(APPLIANCE_FILES | {path}, False)

    def test_partitions(self):
        mbr = bytearray(512)
        mbr[510:] = b"\x55\xaa"
        struct.pack_into("<B3xII", mbr, 450, 0x0c, 10, 20)
        struct.pack_into("<B3xII", mbr, 466, 0x83, 30, 5)
        self.assertEqual(partitions(mbr, 35 * 512), 10 * 512)
        with self.assertRaisesRegex(ValueError, "bounds"):
            partitions(mbr, 34 * 512)
        struct.pack_into("<B3xII", mbr, 466, 0x83, 29, 6)
        with self.assertRaisesRegex(ValueError, "bounds"):
            partitions(mbr, 35 * 512)

    def test_release(self):
        self.check_release(False)

    def test_ssh_release(self):
        self.check_release(True)

    def check_release(self, ssh):
        with tempfile.TemporaryDirectory() as tmp:
            job = Path(tmp)
            tree = job / "rootfs"
            revision = "fixture-revision"
            credential = job / "credential"
            credential.write_bytes(b"fixture-only")
            settings = "usr/share/kodi/system/"
            ui = "usr/share/kodi/media/ui/"
            elf = b"\x7fELF\x02\x01" + bytes(12) + b"\xb7\x00"
            seed = b"[Service]\nExecStart=/usr/sbin/seedrng -d /storage/.cache/seedrng\n"
            for path, data in {
                **dict.fromkeys(APPLIANCE_FILES, b"fixture"),
                "usr/lib/systemd/system/sshd.service":
                    b"[Unit]\nConditionKernelCommandLine=|ssh\n[Service]\n"
                    b"ExecStartPre=/usr/bin/ssh-keygen -A\nExecStart=/usr/sbin/sshd -D $SSH_ARGS\n",
                "usr/sbin/sshd": b"daemon",
                "usr/bin/ssh-keygen": b"keygen",
                "usr/bin/kodi-send": elf,
                "usr/lib/systemd/system/add-entropy.service": seed,
                "usr/lib/systemd/system/add-random-at-shutdown.service": seed,
                "usr/share/connman/settings":
                    b"[global]\nTimeservers=time.google.com;time1.google.com;time2.google.com;\n",
                "usr/lib/systemd/system/tz-data.service":
                    b"[Service]\nEnvironment=TIMEZONE=America/Phoenix\n",
                settings + "settings/appliance.xml":
                    b'<settings><setting id="videoscreen.limitguisize"><default>0</default></setting></settings>',
                settings + "appliance-revision": revision.encode(),
                settings + "appliance-update-version": b"1704067200",
                settings + "appliance-tmdb-token": credential.read_bytes(),
                "usr/lib/kodi/kodi.bin": elf + b"/trending/all/day appliance-update.conf "
                                         b"net.connman.Manager GetServices RegisterAgent",
                ui + "xml/Home.xml":
                    b"<window><controls>"
                    b"<visible>Window.Property(ApplianceSetupComplete)</visible>"
                    b"<visible>Window.Property(ApplianceAtHome)</visible>"
                    b"</controls></window>",
                ui + "media/Textures.xbt": b"appliancetorboxqr.png",
                ui + "xml/DialogConfirm.xml": b"ApplianceTorBoxQR.png",
            }.items():
                file = tree / path
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(data)
            public = job / "fixture.pub"
            public.write_bytes(b"ssh-ed25519 fixture-only\n")
            if ssh:
                (tree / "usr/bin/gdb").write_bytes(b"debugger")
                wants = tree / "usr/lib/systemd/system/multi-user.target.wants"
                wants.mkdir()
                (wants / "sshd.service").symlink_to("../sshd.service")
                (tree / "etc/ssh").mkdir(parents=True)
                subprocess.run(["bash", Path(__file__).with_name("stage-test-ssh.sh"), tree, public],
                               check=True)
            subprocess.run(["mksquashfs", tree, job / "SYSTEM", "-noappend", "-quiet"], check=True)
            (job / "kernel.img").write_bytes(b"kernel")
            (job / "bcm2712-rpi-5-b.dtb").write_bytes(b"dtb")
            fat = job / "boot.fat"
            with fat.open("wb") as dest:
                dest.truncate(8192 * 1024)
            subprocess.run(["mformat", "-i", fat, "::"], check=True)
            files = ("SYSTEM", "kernel.img", "bcm2712-rpi-5-b.dtb")
            subprocess.run(["mcopy", "-i", fat, *(job / f for f in files), "::/"], check=True)
            count = fat.stat().st_size // 512
            mbr = bytearray(512)
            mbr[510:] = b"\x55\xaa"
            struct.pack_into("<B3xII", mbr, 450, 0x0c, 1, count)
            struct.pack_into("<B3xII", mbr, 466, 0x83, count + 1, 1)
            name = "LibreELEC-RPi5.aarch64-12.2-fixture"
            with gzip.open(job / (name + ".img.gz"), "wb") as out:
                out.write(mbr + fat.read_bytes() + bytes(512))

            def update():
                with tarfile.open(job / (name + ".tar"), "w") as out:
                    for src, dest in zip(files, ("target/SYSTEM", "target/KERNEL",
                                                 "3rdparty/bootloader/bcm2712-rpi-5-b.dtb")):
                        out.add(job / src, arcname=f"{name}/{dest}")

            update()
            with self.assertRaisesRegex(ValueError, "wrong release number"):
                verify_image(job, revision, "fixture", True, False, credential, b"1704067201")
            with self.assertRaisesRegex(ValueError, "test SSH mode"):
                verify_image(job, revision, "fixture", True, False, credential, b"1704067200", None if ssh else public)
            verify_image(job, revision, "fixture", True, False, credential, b"1704067200", public if ssh else None)
            if ssh:
                public.write_bytes(b"other")
                with self.assertRaisesRegex(ValueError, "public key"):
                    verify_image(job, revision, "fixture", True, False, credential, b"1704067200", public)
                return
            self.assertEqual(len((job / "SHA256SUMS.appliance").read_text().splitlines()), 2)
            with self.assertRaisesRegex(ValueError, "catalog build mode"):
                verify_image(job, revision, "fixture", False, False, credential, b"1704067200")
            credential.write_bytes(b"different-fixture")
            with self.assertRaisesRegex(ValueError, "credential differs"):
                verify_image(job, revision, "fixture", True, False, credential, b"1704067200")
            (job / "kernel.img").write_bytes(b"other kernel")
            update()
            with self.assertRaisesRegex(ValueError, "disagree"):
                verify_image(job, revision, "fixture", True, False, credential, b"1704067200")


if __name__ == "__main__":
    unittest.main()
