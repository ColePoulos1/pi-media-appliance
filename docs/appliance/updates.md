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

An existing trusted administrative session can also install that file as root, mode 0600, at `/storage/.config/appliance-update.conf`. Restart Kodi or reboot. Only provisioned images show Settings → System Updates. To replace a lost device, revoke its label and enroll a fresh label. Revocation blocks subsequent requests. It cannot erase an existing copy of the embedded catalog credential.

## On the Pi

Open Settings → System Updates and select **Check**. The dialog shows the installed version, last check and last successful update in local time. A short revision identifies builds without a known release number. The Pi records the installation time on the first boot that matches the staged update, even when the service is offline. A fresh flash has no recorded update time.

**Install Now** appears for an applicable signed update. It finishes any download, verifies the archive and restarts the Pi without waiting for the overnight window. Keep the power on throughout installation. Starting playback cancels immediate installation. Back closes the dialog and returns to Settings. If you leave without choosing Install Now, the Pi keeps downloading and installs overnight when idle.

## Unattended releases

Run these commands from the builder repository. Substitute the requested version or omit `--version` to select the next patch. Add `--channel testing` for a trial or `--hours 24` for a shorter window.

```sh
runner=.agents/skills/release-pi-update/scripts/pipeline.py
python3 -B "$runner" start --version X.Y.Z
python3 -B "$runner" status
journalctl --user -u pi-appliance-release.service -n 40
```

The runner fetches origin's appliance branch, records the revision and version and uses a detached worktree in `~/pi-builds`. The background unit inherits the launcher's executable search path and checks GitHub, Funnel, enrollment and tools before building. Keep the repository available through publication. The normal online build uses `~/.config/appliance/tmdb-credential`. The runner waits for Docker, verifies the pair, checks the pushed revision and version again, publishes and verifies OTA startup. A single systemd unit prevents concurrent runners. The independent OTA service keeps its own deadline.

The private file `~/pi-builds/release-state.json` records the latest request and phase. The hourly agent is optional. If quota, subscription or connectivity prevents a check, the runner continues. An unresolved failure stays on disk until a later successful check or manual recovery. Never replay missed checks. For an inactive runner check the journal, [archive history](build-image.md#download-recovery), GitHub release and OTA status before intervening. After resolving the cause use `python3 -B "$runner" resume FULL_REVISION` with the recorded revision. Resume reattaches to an existing build or reuses completed work. It checks any existing release against the original artifacts. Stop on conflicting tags, changed tips, verification failures or intentional operator stops. Use the existing start command for an explicitly requested restart of a completed distribution. Run `python3 -B .agents/skills/release-pi-update/scripts/test_pipeline.py` for offline orchestration checks.

## Release and observe

GitHub release names and tags start at `0.1.0`. Each new publish increments the patch number from the highest numbered GitHub release. A retry of the same revision or promotion from testing keeps its version. Earlier `appliance-…` releases keep their original tags. The signed manifest carries the display version after the checksum. The commit's Unix committer timestamp remains the internal ID for download paths, receipts and downgrade protection on both old and new Pis. Use a newer commit for each version.

The GitHub release contains source metadata and checksums. Keep both image files private. The helper rejects test SSH, alternate discovery, offline images and builds that differ from the pushed branch tip. A testing publish updates only that channel. Promotion selects the same signed payload for stable devices. A normal publish updates both.

The service runs independently for up to 48 hours. A manual stop leaves the route configured with no listener. During downtime the Pis retry quietly. They check at startup after a minute, then daily with up to five minutes of jitter, retrying unavailable checks after about an hour. Paused or playing media defers work. A failed transfer resumes by byte range. At 03:00–05:00 local time, after 30 minutes idle, Kodi rechecks the signature and SHA-256, moves the verified file into LibreELEC's update directory and requests reboot. Avoid cutting power during installation. A verified cache can install after the server stops.

The host counts completed server writes by release, separates resumed transfers, and counts distinct device labels. The verified and running columns are authenticated self-reports. A freshly provisioned Pi already on a revision may report it without downloading. A stopped server may miss a receipt. No watch history is sent.

## Recovery and acceptance

Keep the previous matching image, update and a compatible private storage backup. The attempt marker in `/storage/.cache/appliance-update/` blocks an automatic retry of a failed install. Inspect the boot journal and update directory before intervening. For a bootable Pi, use a newer signed build reverting the faulty change or manually install the previous compatible tar. For an unbootable Pi, reflash a spare card and restore compatible data and enrollment. Clear superseded cached update files while Kodi is stopped before a manual rollback and withdraw the bad release from distribution. There is no automatic dual-partition fallback.

Run `python3 -B .agents/skills/release-pi-update/scripts/test_release.py` on Linux with g++, OpenSSL and libcurl headers. The fixture uses local TLS, fake GitHub calls and disposable device state. Before broad rollout test a real signed upgrade on a spare Pi, including an interrupted download, idle and playback deferral, offline staging, restart, receipt counts, preservation of settings, accounts, library and resume data, and recovery.
