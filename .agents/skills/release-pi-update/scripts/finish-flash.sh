#!/usr/bin/env bash
# Finish a freshly written, unbooted Coldi card on the Linux release host.
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
umask 077
fail() { echo "$*" >&2; exit 1; }
[[ $# -ge 2 && $# -le 3 ]] || fail "Usage: finish-flash.sh JOB_DIR WHOLE_DISK [LABEL|--no-ota]"
job=$(realpath -e -- "$1")
disk=$(realpath -e -- "$2")
scripts=$(dirname "$(realpath "$0")")
target=$(cat "$job/target")
case "$target" in
  pi3) board=RPi2.arm ;;
  pi5) board=RPi5.aarch64 ;;
  *) fail "Unknown release target" ;;
esac
label=${3:-"$target-$(date -u +%Y%m%d)-$(openssl rand -hex 4)"}
[[ $label == --no-ota || $label =~ ^[a-zA-Z0-9_][a-zA-Z0-9_-]{0,47}$ ]] || fail "Invalid device label"
cd "$job/LibreELEC/target"
images=(LibreELEC-"$board"-*.img.gz)
[[ ${#images[@]} == 1 && -f ${images[0]} ]] || fail "Expected one matching image"
image=${images[0]}
grep -Fxq "$(sha256sum "$image")" SHA256SUMS.appliance || fail "Image checksum mismatch"
[[ -b $disk && $(lsblk -dnro TYPE "$disk") == disk ]] || fail "Select the whole card"
[[ -z $(lsblk -nrpo MOUNTPOINTS "$disk" | tr -d '[:space:]') ]] || fail "Unmount the card first"
mapfile -t nodes < <(lsblk -nrpo NAME "$disk")
[[ ${#nodes[@]} == 3 ]] || fail "Expected two partitions"
storage=${nodes[2]}
[[ $(lsblk -dnro PARTN "$storage") == 2 ]] || fail "Missing STORAGE partition"
sudo blockdev --flushbufs "$disk"
bytes=$(gzip -dc "$image" | wc -c)
gzip -dc "$image" | sudo cmp -n "$bytes" - "$disk" || fail "Card readback mismatch"
echo "Verified $bytes image bytes on $disk"
if [[ $label == --no-ota ]]; then
  echo "Skipped enrollment. LibreELEC will expand STORAGE at first boot."
  exit 0
fi

# LibreELEC skips expansion if .config exists, and its normal resize reformats
# STORAGE. Grow the verified fresh ext4 partition in place before provisioning.
printf ',+\n' | sudo sfdisk --wipe never --wipe-partitions never -N 2 "$disk"
sudo udevadm settle
sudo e2fsck -fp "$storage" || [[ $? == 1 ]]
sudo resize2fs "$storage"
mountpoint=$(mktemp -d)
trap 'if mountpoint -q "$mountpoint"; then sudo umount "$mountpoint"; fi; rmdir "$mountpoint"' EXIT
sudo mount -t ext4 -o nodev,nosuid,noexec "$storage" "$mountpoint"
sudo test -f "$mountpoint/.please_resize_me" || fail "Expected pristine STORAGE"
[[ $(df -B1 --output=size "$mountpoint" | tail -1) -gt $(( $(sudo blockdev --getsize64 "$disk") / 2 )) ]] ||
  fail "STORAGE did not expand"
sudo unlink "$mountpoint/.please_resize_me"
python3 -B "$scripts/release.py" enroll "$label" --target "$target"
config="$HOME/.local/share/pi-appliance-updates-v2/$label.conf"
destination="$mountpoint/.config/appliance-update.conf"
sudo install -D -m 0600 -o root -g root "$config" "$destination"
sudo cmp -s "$config" "$destination"
sudo umount "$mountpoint"
unlink "$config"
echo "Enrolled $label for stable $target updates"
