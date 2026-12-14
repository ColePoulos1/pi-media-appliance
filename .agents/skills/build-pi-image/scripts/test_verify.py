"""Exercise the image gates with tiny synthetic FAT, SquashFS and update payloads on Linux."""
import gzip
from pathlib import Path
import struct
import subprocess
import tarfile
import tempfile
import unittest

from verify import partitions, verify_image


class ImageVerification(unittest.TestCase):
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
        with tempfile.TemporaryDirectory() as tmp:
            job = Path(tmp)
            tree = job / "rootfs"
            revision = "fixture-revision"
            credential = job / "credential"
            credential.write_bytes(b"fixture-only")
            settings = "usr/share/kodi/system/"
            addons = "usr/share/kodi/addons/"
            for path, data in {
                "usr/share/connman/settings":
                    b"[global]\nTimeservers=time.google.com;time1.google.com;time2.google.com;\n",
                "usr/lib/systemd/system/tz-data.service":
                    b"[Service]\nEnvironment=TIMEZONE=America/Phoenix\n",
                settings + "appliance-revision": revision.encode(),
                settings + "appliance-tmdb-token": credential.read_bytes(),
                "usr/lib/kodi/kodi.bin": b"\x7fELF\x02\x01" + bytes(12) + b"\xb7\x00/trending/all/day",
                addons + "skin.estuary/xml/Home.xml": b"ApplianceSection",
                addons + "skin.estuary/media/Textures.xbt": b"appliancetorboxqr.png",
                addons + "skin.estuary/xml/DialogConfirm.xml": b"ApplianceTorBoxQR.png",
                addons + "service.libreelec.settings/service.py": b"openNetworkWindow window_thread.is_alive()",
            }.items():
                file = tree / path
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(data)
            subprocess.run(["mksquashfs", tree, job / "SYSTEM", "-noappend", "-quiet"], check=True)
            (job / "kernel.img").write_bytes(b"kernel")
            (job / "bcm2712-rpi-5-b.dtb").write_bytes(b"dtb")
            fat = job / "boot.fat"
            subprocess.run(["mkfs.fat", "-C", fat, "8192"], check=True, stdout=subprocess.DEVNULL)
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
            verify_image(job, revision, "fixture", True, False, credential)
            self.assertEqual(len((job / "SHA256SUMS.appliance").read_text().splitlines()), 2)
            with self.assertRaisesRegex(ValueError, "catalog build mode"):
                verify_image(job, revision, "fixture", False, False, credential)
            credential.write_bytes(b"different-fixture")
            with self.assertRaisesRegex(ValueError, "credential differs"):
                verify_image(job, revision, "fixture", True, False, credential)
            (job / "kernel.img").write_bytes(b"other kernel")
            update()
            with self.assertRaisesRegex(ValueError, "disagree"):
                verify_image(job, revision, "fixture", True, False, credential)


if __name__ == "__main__":
    unittest.main()
