# Distributing Pi updates

Use the [release skill](../../.agents/skills/release-pi-update/SKILL.md) on the Linux PC. The host needs Python 3.11+, OpenSSL 3, GitHub CLI with release access and a systemd user manager that stays up after logout. Check `loginctl show-user "$USER" -p Linger`. A host reboot stops the listener. Restart it for a requested target to resume service within the saved deadlines.

## One-time setup

The 0.2.0 baseline requires a fresh flash and enrollment on every device. After the final earlier rollout has finished, retire the old user service `pi-appliance-updates.service`. Keep its private `~/.local/share/pi-appliance-updates/` archive separate. Do not import old enrollments, update files or state. Leave historical GitHub releases intact.

Reuse the existing Funnel route. Only if it is absent, reserve loopback port 19754 for this service. As the machine administrator, add just this route on the existing HTTPS listener. Leave the root and other listeners intact.

```sh
sudo tailscale funnel --bg --https=443 --set-path=/media-appliance-updates http://127.0.0.1:19754
ota=.agents/skills/release-pi-update/scripts/release.py
python3 "$ota" enroll lab --target pi3 --channel testing
python3 "$ota" enroll living-room --target pi5
```

Use a distinct label for each Pi. The first enrollment or publication creates the shared Ed25519 signing key. Back up `~/.local/share/pi-appliance-updates-v2/` privately, including the key, SQLite state and release directories. The device database holds token hashes. Each temporary LABEL.conf contains a bearer token, pinned public key, endpoint, channel and target. Never paste it into chat or clone it to another device.

## Finish a fresh flash

For an authorized flash, write the verified job’s image to the selected card and let Linux reread its partition table. On the release host, with both partitions unmounted, run the following as the release user. Use the whole card device for `disk`. The script uses sudo for block and mount operations.

```sh
.agents/skills/release-pi-update/scripts/finish-flash.sh "$job" "$disk"
```

The script checks the image checksum, compares every image byte with the card, extends partition 2 and grows ext4 in place, then installs a private stable enrollment for the job’s target. It prints a generated label. Supply a distinct label as the third argument to choose one, or `--no-ota` to verify only and leave expansion to LibreELEC. The distributable image never contains a device credential. If enrollment fails after expansion, use the manual procedure below. If a label has already been created, use its pending config file.

### Existing cards and storage errors

Check the capacity reported when enabling Slideshow Folder. A total near 32 MiB means STORAGE never expanded. LibreELEC skips its first-boot expansion when `.config` already exists. **Never recreate `.please_resize_me` on a used card** because the stock resize formats STORAGE. Power down, make a verified private backup of the card, and use a Linux partition editor on the unmounted card to extend the existing second partition and its ext4 filesystem into unallocated space. Preserve its start, UUID and contents. Verify the filesystem and capacity before booting. If full capacity was already available, check the client transfer and SMB logs before changing partitions.

### Manual enrollment

For an already expanded [normal online image](build-image.md) with the updater, power down and mount the card's **STORAGE** filesystem on a trusted Linux host. With `mountpoint` set to that mount and `label` set to the enrolled label, run

```sh
config="$HOME/.local/share/pi-appliance-updates-v2/$label.conf"
sudo install -D -m 0600 -o root -g root "$config" "$mountpoint/.config/appliance-update.conf"
sudo umount "$mountpoint"
unlink "$config"
```

An existing trusted administrative session can also install that file as root, mode 0600, at `/storage/.config/appliance-update.conf`. Restart Kodi or reboot. Only provisioned images show Settings → System Updates. To replace a lost device, revoke its label and enroll a fresh label. Revocation blocks subsequent requests. It cannot erase an existing copy of the embedded catalog credential.

## On the Pi

Open Settings → System Updates and select **Check**. The dialog shows the installed version, last check and last successful update in local time. The Settings heading shows the numeric version and target read from SYSTEM immediately after flashing, including on an unenrolled device. The Pi records the installation time on the first boot that matches the staged update, even when the service is offline. A fresh flash has no recorded update time.

**Install Now** appears for an applicable signed update. It finishes any download, verifies the archive and restarts the Pi without waiting for the overnight window. Keep the power on throughout installation. Starting playback cancels immediate installation. Back closes the dialog and returns to Settings. If you leave without choosing Install Now, the Pi keeps downloading and installs overnight when idle.

## Unattended releases

Run these commands from the builder repository. Substitute the requested version or omit `--version` to select the next patch. Add `--channel testing` for a trial or `--hours 24` for a shorter window.

```sh
runner=.agents/skills/release-pi-update/scripts/pipeline.py
python3 -B "$runner" start --target both --version 0.2.0
python3 -B "$runner" status
journalctl --user -u pi-appliance-release.service -n 40
```

Choose `pi3` for either Pi 3B model, `pi5` for Pi 5 or `both` for two sequential jobs, with Pi 5 first. The runner fetches origin's appliance branch, pins an existing version to its recorded commit when requested, records the revision and version and uses a detached worktree in `~/pi-builds`. The background unit inherits the launcher's executable search path and checks GitHub, Funnel, enrollment and tools before building. Keep the repository available through publication. The normal online build uses `~/.config/appliance/tmdb-credential`. The runner waits for Docker, verifies the pair, checks the pinned revision and version again, publishes and verifies OTA startup. Normal pushes can advance the branch during a build. For a new version, the pinned revision must still be on the GitHub appliance branch when published. A single systemd unit prevents concurrent runners. The independent OTA service keeps its own deadline.

The private file `~/pi-builds/release-state-v2.json` records the latest request and the phase of each target. The hourly agent is optional. If quota, subscription or connectivity prevents a check, the runner continues. An unresolved failure stays on disk until a later successful check or manual recovery. Never replay missed checks. For an inactive runner check the journal, [archive history](build-image.md#download-recovery), GitHub release and OTA status before intervening. After resolving the cause use `python3 -B "$runner" resume FULL_REVISION` with the recorded revision. Resume skips completed targets, reattaches to a running build and reuses verified artifacts after publication failures. It checks any existing release against the original artifacts. Stop on conflicting tags, a new version's pinned revision no longer on the branch, verification failures or intentional operator stops. Use the existing start command for an explicitly requested restart of a completed distribution. Run `python3 -B .agents/skills/release-pi-update/scripts/test_pipeline.py` for offline orchestration checks.

## Release and observe

GitHub names and tags begin at `0.2.0-pi3` and `0.2.0-pi5`. Only target-suffixed releases count. Each new source revision takes the next global patch number. Both targets may use the same number only at the exact same revision. A board may skip a number or receive a recorded version later if it has not already advanced past it. Numeric comparison orders versions independently of commit dates.

The GitHub release contains source metadata and checksums. Keep both image files private. The helper rejects test SSH, alternate discovery, offline images and builds that differ from the selected source revision. A testing publish updates only that channel. Promotion selects the same signed payload for stable devices. A normal publish updates both.

Each target has an independent window of up to 48 hours. Publishing a new selection opens a fresh window for that board. Repeating the same active selection keeps its deadline. Use the following commands for one board, substituting `pi5` as needed.

```sh
python3 -B "$ota" status --target pi3
python3 -B "$ota" promote --target pi3
python3 -B "$ota" stop --target pi3
python3 -B "$ota" start --target pi3
```

The shared `pi-appliance-updates-v2.service` exits after the final window closes. The Funnel route stays configured. Omit the target on status to report both. Revoke a device with `python3 -B "$ota" revoke LABEL`.

## Client protocol

A bearer token identifies the device. Its enrollment selects exactly one target and channel. The only paths relative to the route are GET `/v2/latest`, GET `/v2/releases/{version}/update.tar` with optional byte range and POST `/v2/releases/{version}/verified` or `/installed`. The version in these URLs is numeric. The server rejects client-supplied target parameters and retired paths.

The latest response contains a 128-character hex Ed25519 signature, a newline and the exact signed JSON bytes. Verify before parsing. Schema 2 binds `target`, `board`, `channel`, `version`, full Git `revision`, archive `size` and `sha256`. Check the enrollment against the immutable image target and its matching board. A missing or mismatched identity blocks staging. Recheck the signed offer and archive before installation.

During downtime the Pis retry quietly. They check at startup after a minute, then daily with up to five minutes of jitter, retrying unavailable checks after about an hour. Paused or playing media defers work. A failed transfer resumes by byte range. Each Pi independently chooses a random local minute from 03:00 through 04:59 each night. It records the date and minute in `/storage/.cache/appliance-update/install-minute` so a Kodi restart preserves the choice. Once that minute arrives, Kodi waits for at least 30 minutes of inactivity with no playing or paused media. It rechecks the signature and SHA-256, then checks the time, idle state and playback again before moving the verified file into LibreELEC's update directory and requesting reboot. If the window closes at 05:00, automatic installation waits for the next night's draw. Avoid cutting power during installation. A verified cache can install after the server stops.

The host counts completed server writes by release, separates resumed transfers, and counts distinct device labels. The verified and installed columns are authenticated self-reports. A freshly provisioned Pi already on a revision may report it without downloading. A stopped server may miss a receipt. No watch history is sent.

## Recovery and acceptance

Keep the previous matching image, update and a compatible private storage backup. The attempt marker in `/storage/.cache/appliance-update/` blocks an automatic retry of a failed install. Inspect the boot journal and update directory before intervening. For a bootable Pi, use a newer signed build reverting the faulty change or manually install the previous compatible tar. For an unbootable Pi, reflash a spare card and restore compatible data and enrollment. Clear superseded cached update files while Kodi is stopped before a manual rollback and withdraw the bad release from distribution. There is no automatic dual-partition fallback.

Run `python3 -B .agents/skills/release-pi-update/scripts/test_release.py` on Linux with g++, RapidJSON, OpenSSL and libcurl headers. The fixture uses local TLS, simulated publication and disposable device state. Before broad rollout test a real signed upgrade on a spare Pi, including an interrupted download, idle and playback deferral, offline staging, restart, receipt counts, preservation of settings, accounts, library and resume data, and recovery.
