# Distributing Pi updates

Use the [release skill](../../.agents/skills/release-pi-update/SKILL.md) on the Linux PC. The host needs Python 3.11+, OpenSSL 3, GitHub CLI with release access and a systemd user manager that stays up after logout. Check `loginctl show-user "$USER" -p Linger`. A host reboot ends the distribution window.

## One-time setup

Reserve loopback port 19754 for this service. As the machine administrator, add just this route on the existing HTTPS listener. Leave the root and other listeners intact.

```sh
sudo tailscale funnel --bg --https=443 --set-path=/media-appliance-updates http://127.0.0.1:19754
ota=.agents/skills/release-pi-update/scripts/release.py
python3 "$ota" enroll lab --channel testing
python3 "$ota" enroll living-room
```

Use a distinct label for each Pi. The first enrollment creates a signing key. Back up `~/.local/share/pi-appliance-updates/` privately, including the key, SQLite state and release directories. The device database holds token hashes. Each temporary LABEL.conf contains a bearer token, pinned public key, endpoint and channel. Never paste it into chat or clone it to another device.

Install a [normal online image](build-image.md) with the updater. Older installations need one manual upgrade via a matching verified tar in `/storage/.update/` followed by reboot. After initial partition expansion, power down and mount the card's **STORAGE** filesystem on a trusted Linux host. With `mountpoint` set to that mount and `label` set to the enrolled label, run

```sh
config="$HOME/.local/share/pi-appliance-updates/$label.conf"
sudo install -D -m 0600 -o root -g root "$config" "$mountpoint/.config/appliance-update.conf"
sudo umount "$mountpoint"
unlink "$config"
```

An existing trusted administrative session can also install that file as root, mode 0600, at `/storage/.config/appliance-update.conf`. Restart Kodi or reboot. Use Settings → System Updates to see the revision and request a check. Only provisioned images show the entry. To replace a lost device, revoke its label and enroll a fresh label. Revocation blocks subsequent requests. It cannot erase an existing copy of the embedded catalog credential.

## Release and observe

The release number is the commit's Unix committer timestamp. Use a newer commit for each version. The GitHub release contains source metadata and checksums. Keep both image files private. The helper rejects test SSH, alternate discovery, offline images and builds that differ from the pushed branch tip. A testing publish updates only that channel. Promotion selects the same signed payload for stable devices. A normal publish updates both.

The service runs independently for up to 48 hours. A manual stop leaves the route configured with no listener. During downtime the Pis retry quietly. They check at startup after a minute, then daily with up to five minutes of jitter, retrying unavailable checks after about an hour. Paused or playing media defers work. A failed transfer resumes by byte range. At 03:00–05:00 local time, after 30 minutes idle, Kodi rechecks the signature and SHA-256, moves the verified file into LibreELEC's update directory and requests reboot. Avoid cutting power during installation. A verified cache can install after the server stops.

The host counts completed server writes by release, separates resumed transfers, and counts distinct device labels. The verified and running columns are authenticated self-reports. A freshly provisioned Pi already on a revision may report it without downloading. A stopped server may miss a receipt. No watch history is sent.

## Recovery and acceptance

Keep the previous matching image, update and a compatible private storage backup. The attempt marker in `/storage/.cache/appliance-update/` blocks an automatic retry of a failed install. Inspect the boot journal and update directory before intervening. For a bootable Pi, use a newer signed build reverting the faulty change or manually install the previous compatible tar. For an unbootable Pi, reflash a spare card and restore compatible data and enrollment. Clear superseded cached update files while Kodi is stopped before a manual rollback and withdraw the bad release from distribution. There is no automatic dual-partition fallback.

Run `python3 -B .agents/skills/release-pi-update/scripts/test_release.py` on Linux with g++, OpenSSL and libcurl headers. The fixture uses local TLS, fake GitHub calls and disposable device state. Before broad rollout test a real signed upgrade on a spare Pi, including an interrupted download, idle and playback deferral, offline staging, restart, receipt counts, preservation of settings, accounts, library and resume data, and recovery.
