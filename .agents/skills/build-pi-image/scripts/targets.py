"""Coldi build identities for the pinned LibreELEC tree."""
from dataclasses import dataclass
import re
import sys


FIRST_VERSION = "0.2.0"
_FIELD = r"(?:0|[1-9][0-9]{0,8})"
VERSION = re.compile(rf"{_FIELD}\.{_FIELD}\.{_FIELD}")


@dataclass(frozen=True)
class Target:
    device: str
    arch: str
    elf_class: int
    elf_machine: int
    gui_limit: str
    trees: dict
    firmware: dict
    project: str = "RPi"

    @property
    def board(self):
        return f"{self.device}.{self.arch}"


TARGETS = {
    "pi3": Target("RPi2", "arm", 1, 40, "3", {
        "bcm2710-rpi-3-b.dtb": b"raspberrypi,3-model-b",
        "bcm2710-rpi-3-b-plus.dtb": b"raspberrypi,3-model-b-plus",
    }, {
        # bcm2835-bootloader 511dd35b installs start_x.elf and fixup_x.dat under these names.
        "bootcode.bin": "4948532b1c5b60935388301715154ad8d3ed394727568d830ea883468a3f5ef9",
        "start.elf": "019cef4b1142223c61b5c72e62f80279e217dea015913b4f5c53fc1acf3566b5",
        "fixup.dat": "5e41fb29415e9b7e9a0696e4b1838f51d65a7f2bdb29244a454b0ee8b142c225",
    }),
    "pi5": Target("RPi5", "aarch64", 2, 183, "0", {
        "bcm2712-rpi-5-b.dtb": b"raspberrypi,5-model-b",
    }, {}),
}


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in TARGETS:
        sys.exit("Specify --target pi3 or --target pi5")
    target = TARGETS[sys.argv[1]]
    version = sys.argv[2]
    if (not VERSION.fullmatch(version) or
            tuple(map(int, version.split("."))) < tuple(map(int, FIRST_VERSION.split(".")))):
        sys.exit(f"Expected a numeric release version starting at {FIRST_VERSION}")
    print(target.project, target.device, target.arch)
