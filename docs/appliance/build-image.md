# Build Coldi images for Raspberry Pi 3 and 5

The repository skill builds a matched flash image and LibreELEC update from a committed appliance revision and LibreELEC `6209f5a3b067c45fbf527286dd84ee483294b46a`. It uses the upstream Jammy builder with a three-CPU quota, 8 GiB RAM and no container swap. Both LibreELEC parallelism settings are 3. The worker uses minimum Docker CPU shares, nice 19, idle I/O priority and an OOM score adjustment of +500 to favor other services under contention. Scheduling weights cannot guarantee service latency. Specify a local Linux builder or an SSH account and address. These commands run as the ordinary build user **on the chosen host**. [Build skill](../../.agents/skills/build-pi-image/SKILL.md)

## Select the target

| Hardware | Build target | LibreELEC board | Kodi binary | GUI default |
| --- | --- | --- | --- | --- |
| Pi 3B or 3B+ | `pi3` | `RPi2.arm` | ELF32 ARM | Limit to 1080p |
| Pi 5 | `pi5` | `RPi5.aarch64` | ELF64 AArch64 | Match Display |

The [target definitions](../../.agents/skills/build-pi-image/scripts/targets.py) drive the launcher, image verifier and release tools. Both boards use the RPi project configuration and their own CPU, kernel, device trees, firmware, display and HDMI audio defaults. The Pi 3B is the performance baseline. The 3B+ needs its own physical validation.

Start with a fresh flash for **0.2.0** on both boards. After writing each card, [verify, expand and enroll it](updates.md#finish-a-fresh-flash) before first boot. The read-only `/usr/share/kodi/system/` directory contains `appliance-target`, `appliance-update-version` (numeric) and `appliance-revision` (full commit). The installed label combines the version and target, for example `0.2.0-pi3`. A standalone build defaults to 0.2.0. Supply the intended version explicitly for later builds. The release runner enforces the single source commit for each numeric version.

## What ships on the Pi

The Pi reads SMB and NFS shares and mounts local drives. It never automatically exports drives. The on-demand `appliance-slideshow.service` runs smbd for at most 15 minutes per activation with a dedicated configuration. Only `/storage/Slideshow` is shared. Use a trusted LAN because any guest can read, write and delete photos during that window. The build keeps CEC input, Bluetooth audio, Wi-Fi, Avahi discovery and the HTTP and TCP remote interfaces.

Setup and Settings use the [native network dialog](../../xbmc/windows/ApplianceNetworkSettings.cpp) and [ConnMan D-Bus client](../../xbmc/network/ApplianceNetwork.cpp). ConnMan manages saved Wi-Fi credentials. Check Ethernet and Wi-Fi discovery, password entry, Back, network switching, disconnect and confirmed forget on a Pi. The image seeds Google time servers and Phoenix time while preserving existing overrides.

The image ships one fixed interface, English text, UI sounds, input layouts and local NFO support under `/usr/share/kodi/media`. It omits the LibreELEC Settings service, Kodi add-ons, add-on SDK and Python runtime. The Linux builder still uses Python for host tools, including Samba configuration, XML merging and image verification. BusyBox `seedrng` maintains a persistent seed at startup and shutdown. The native `kodi-send` accepts a single local action for LIRC and SSH tests. The separate Pi EEPROM updater and its firmware payloads are omitted. The boot files and wireless firmware still come from LibreELEC.

The recipe also omits the stock web interface, DVB tuner firmware, VPN tools and speech synthesis. The fork omits UPnP. The recipe disables optical drive, Blu-ray, AirPlay video and MySQL support. AirPlay audio uses AirTunes and libshairplay with Avahi discovery. The receiver drains timing datagrams so queued timing traffic cannot block the audio socket. The default receiver accepts audio without a password on the LAN. Only `--test-ssh` builds include GDB for crash backtraces.

The Pi 3 uses the RPi project’s 1080p default. The Pi 5 overlay sets Kodi’s `videoscreen.limitguisize` default to `0` (Match Display). The image verifier checks the merged `system/settings/appliance.xml` in SYSTEM. Settings → GUI Resolution → Limit to 1080p saves an explicit `3`. Confirming a change restarts Coldi so the GBM backend enumerates the display modes again. Check the `GUI format` line in the Kodi log for the rendered interface size and HDMI mode.

## From a fresh clone

Use an ordinary Linux account with Bash, Git, Python 3, Docker Engine access, GNU coreutils, gzip, sed, awk, util-linux and procps. The launcher fetches the pinned LibreELEC source and builds its Docker image. No previous job, helper script in `~/pi-builds`, preinstalled cross-compiler or populated cache is required. For a credential-free example, after the preflight below run

```sh
git clone --branch appliance https://github.com/ColePoulos1/pi-media-appliance.git
cd pi-media-appliance
scripts=.agents/skills/build-pi-image/scripts
job="$HOME/pi-builds/pi5-first"
"$scripts/build.sh" start "$job" --target pi5 --version 0.2.0 --offline
"$scripts/status.sh" "$job"
```

Here `--offline` omits the catalog credential. The builder still needs network access. Use a new job name for every start. The launcher creates missing parent directories. A standalone build can use any private job path outside the checkout. Managed releases also keep request state and detached worktrees under `~/pi-builds`. Preserve that directory while a job or release needs it, and back up any artifacts you want to keep. Publishing and device enrollment require separate [private setup](updates.md).

## Before starting

- Verify the checkout contains the intended appliance commit. The fork’s product branch is `appliance`. A new feature build can select its own committed branch. The launcher archives the checked-out Git revision.
- Check `docker info`, `df -h .`, `docker system df`, `free -h` and connectivity to GitHub and the source mirrors. Use a Linux filesystem for the job directory and allow space in Docker’s store for the builder. The previous Debian build used 24 GiB for LibreELEC’s build tree and 1.7 GiB for sources alone. Allow additional space for the image, update, verification and Docker layers. The VM or host must have room for the 8 GiB container alongside its other workloads.
- A private online image needs a project TMDb v3 API key or API read access token in a plain file readable by the build user. Supply its path on the builder. The launcher verifies that the credential returns real trending titles. Both distributed artifacts contain the credential and must be handled as private. Viewers link their own TorBox account after boot. Default discovery combines The RarBg and BitSearch with optional Prowlarr. Use `--bitsearch-evaluation` to isolate BitSearch from The RarBg in a comparison image. Record catalog lookup and playable-source coverage independently. [Provider checks](providers.md)
- Use `--offline` only for a requested credential-free test build. No credential is needed to build an offline image. The installed application still offers the TorBox and local setup paths.

## Launch, check and resume

From the selected clean checkout, substitute a private job path and an existing credential path. The launcher reserves a new directory, pins and patches LibreELEC, and builds the Docker environment. Keep the launch shell connected until Docker returns its container ID. The multi-hour compilation and verification then continue in the detached container even after logout.

```sh
scripts=.agents/skills/build-pi-image/scripts
job="$HOME/pi-builds/pi3-field-test-01"
"$scripts/build.sh" start "$job" --target pi3 --version 0.2.0 --tmdb-file "$HOME/.config/appliance/tmdb-credential"
"$scripts/status.sh" "$job"
```

For Pi 5, change both the job name and `--target`. To build both privately, finish and verify one job before starting the next from the same revision and version. Keep separate compile trees. The two boards share downloads. Each has its own compiler cache and dependency snapshot. For publication use [the release runner](updates.md#unattended-releases).

For SSH, run the commands in a checkout on that host. These examples assume the checkout is at `~/pi-media-appliance`. Substitute the selected SSH destination, revision and job name. An SSH-config alias also works. When the commit exists only on the local machine, transfer that Git revision to the chosen builder before starting.

```sh
ssh "$builder" 'cd ~/pi-media-appliance && git rev-parse HEAD'
ssh "$builder" 'cd ~/pi-media-appliance && .agents/skills/build-pi-image/scripts/build.sh start "$HOME/pi-builds/pi3-field-test-01" --target pi3 --version 0.2.0 --tmdb-file "$HOME/.config/appliance/tmdb-credential"'
ssh "$builder" 'cd ~/pi-media-appliance && .agents/skills/build-pi-image/scripts/status.sh "$HOME/pi-builds/pi3-field-test-01"'
```

The private job retains the prepared checkout, fork archive, provenance, container setup log and `LibreELEC/image-build.log`. After a failed compilation, address the error and invoke `build.sh resume "$job"`. Resume checks the saved target, board, numeric version and source revision against provenance. The launcher retains completed package steps and checks for a running or successful container before retrying. To build changed source, use a new job.

## Reusing compiled dependencies

The first normal build for each board starts cold. After the flash image and update pass verification, the worker saves a compressed snapshot of the toolchain, package build directories, staged dependencies and build stamps. The cache lives under `~/.cache/pi-media-appliance/{pi3,pi5}/`. Allow room for the extracted job, a replacement snapshot alongside the old one and up to 10 GB of compiler cache per board. Keep these directories private. They contain executable tools and should only be shared among trusted builds.

On a matching build, the worker checks the snapshot SHA-256 and extracts it into the new job. LibreELEC still runs `make image` and checks package stamps. Kodi, JsonSchemaBuilder and TexturePacker always use the new source archive. Kodi skips the duplicate install into the compiler sysroot. The board’s persistent `ccache` can reuse unchanged compilations. Each job assembles and verifies its own filesystem, credentials, SSH configuration, revision, version and artifact pair.

The LibreELEC pin, board, recipe, launcher and cache scripts, SSH test mode and Docker image ID determine compatibility. A missing, damaged or mismatched snapshot triggers a cold build. A resumed job keeps its own work. Look for `Dependencies:` in `status.sh` or `LibreELEC/image-build.log`. A failed snapshot save does not invalidate verified artifacts.

Between jobs you can remove the cache directory without losing build inputs. To bypass all three shared caches for a single standalone job without deleting them, prefix its start command with `APPLIANCE_CLEAN_BUILD=1`. The choice persists on resume. Docker may still reuse its builder layers. For offline snapshot tests run `python3 -B .agents/skills/build-pi-image/scripts/test_build_cache.py` with GNU tar and zstd installed.

## Download recovery

New jobs share `~/.cache/pi-media-appliance/archives/`. Each file is named by SHA-256. The downloader checks the actual bytes against the current LibreELEC recipe before reuse. It copies files into the job and writes new cache entries atomically. The cache can be removed between jobs to reclaim space. Local Kodi archives, Git, file URLs and unpinned downloads retain the upstream handler.

For pinned HTTP(S) archives the worker tries a configured mirror when available, then the original URL and the distribution mirror. Unavailable sources get up to three rounds with 15 and 60 second delays. A checksum mismatch excludes that source for the rest of the attempt. Recovery happens in the package download step, so compilation continues without a container restart. Compiler, packaging and verification failures stop the job.

Check `LibreELEC/archive-history.log` for results and the numbered log listed in `LibreELEC/image-build.log` for the failing package. Keep logs private. For a new mirror, download to a private temporary file. Read the expected digest from the pinned package recipe, verify with `sha256sum`, then atomically rename the verified file into the cache under that digest. Resume the same job. Never edit checksum stamps or change a pin to accept different bytes. Jobs prepared before this hook retain their original downloader. Run `python3 -B .agents/skills/build-pi-image/scripts/test_archives.py` for offline recovery tests.

## Successful output

`status.sh` reports verified artifacts only after the container exits successfully and has written `LibreELEC/target/SHA256SUMS.appliance`. Verification decompresses the flash image, checks both partition bounds, and compares the FAT partition’s kernel, SYSTEM, boot configurations, required firmware and device trees byte-for-byte against their matching update members. It validates the ARM zImage or compressed ARM64 Image signature and each required device tree’s model. Pi 3 also requires the pinned bootcode.bin, start.elf and fixup.dat hashes and both 3B device trees. When changing the LibreELEC pin, recheck these hashes against the bootloader recipe’s installed filenames. The verifier checks the selected ELF class and machine for Kodi and kodi-send, target, numeric version, GUI default, Home, packed TorBox QR, native ConnMan support, fixed resources, Phoenix time zone, Google NTP defaults, exact revision and requested TMDb and provider modes inside the packaged filesystem. It rejects Python, add-on trees and obsolete service hooks in both build modes. From the target directory, `sha256sum -c SHA256SUMS.appliance` rechecks copies after transfer.

In the December field build, the bundled `unsquashfs` 4.5 failed to read Zstandard SYSTEM. The recipe now builds `unsquashfs` 4.6.1 alongside LibreELEC’s host `mksquashfs`. The worker uses that reader for verification.

Boot the verified image on the named Pi and record the field retest in the handoff. The package verifier cannot exercise Wi-Fi, CEC, TorBox phone approval or physical reboot and power off. [Current hardware acceptance](handoff.md#hardware-acceptance)

## 32-bit checks

Linux Kodi uses `_FILE_OFFSET_BITS=64`. The POSIX file backend uses `off_t` for seeks and `fstat64` for lengths. Provider file sizes and ranking use 64-bit byte counts. Run `./kodi-test --gtest_filter=TestFile.SparseFileBeyond4GiB` on a Linux test build with a sparse-file-capable temporary directory. Repeat on ARM32 and play, seek and resume a real file over 4 GiB from local storage, SMB and NFS. The build plan must retain FFmpeg, OpenSSL, curl, libnfs, Samba, libcec and libshairplay on both boards. Check linkage and playback on the actual images.

Numeric OTA order is independent of timestamps. Wall-clock display and backup scheduling still use the target C library’s `time_t`. Verify its range with the ARM32 toolchain before claiming operation beyond January 2038. Avoid changing the time ABI for Kodi alone.

## Allow SSH for testing

Use this only when requested. On the machine that will connect to the Pi, create or reuse a dedicated key outside Git. Never replace an existing key or send the private half to a remote builder. For a remote build, copy only the public file to the builder and use its path there.

```sh
key="$HOME/.ssh/pi-appliance-test"
mkdir -p "$HOME/.ssh"
if [ ! -e "$key" ] && [ ! -e "$key.pub" ]; then
  ssh-keygen -q -t ed25519 -N '' -C pi-appliance-test -f "$key"
fi
ssh-keygen -lf "$key.pub"
# On the builder, with scripts and a fresh job path as above
"$scripts/build.sh" start "$job" --target pi3 --version 0.2.0 --tmdb-file "$HOME/.config/appliance/tmdb-credential" --test-ssh "$key.pub"
```

Place `--test-ssh PUBLIC_KEY` last, after any evaluation switch. The launcher saves a comment-free public key in the private job and records its fingerprint. Resume reuses that copy. Both flash and update carry the same read-only SYSTEM. While installed, this test system starts LibreELEC's enabled sshd on port 22 at boot, allows root with only that key, ignores saved SSH arguments and overrides the usual SSH toggle. Host keys are generated on the Pi. A normal build omits the key and restores stock SSH behavior, including any existing user settings. Do not distribute test artifacts. No flash-time edits or static IP configuration are required.

After the first boot and storage resize, use the Pi's actual LAN address. The local testing machine can keep the address and options in a private `~/.ssh/pi-appliance-test.conf` under `Host pi-appliance-test`. With that file use `ssh -F ~/.ssh/pi-appliance-test.conf pi-appliance-test`. Otherwise use the following Bash commands with `PI_HOST` set locally. Confirm the revision matches the job before testing. For a changed host key, verify the device and reflash before removing its old entry from the dedicated known-hosts file.

```bash
pi=(ssh -i "$HOME/.ssh/pi-appliance-test" -o IdentitiesOnly=yes -o BatchMode=yes
    -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile="$HOME/.ssh/pi-appliance-test.known_hosts"
    "root@${PI_HOST:?}")
"${pi[@]}" 'cd /usr/share/kodi/system && cat appliance-target appliance-update-version appliance-revision; uptime; systemctl is-active sshd kodi'
# Use Kodi's loopback event server. Keep screens and logs outside the repository.
capture=$(mktemp -d)
"${pi[@]}" 'set -e
dir=$(mktemp -d)
trap "rm -f $dir/ui.png; rmdir $dir" EXIT
kodi-send --host=127.0.0.1 --action="TakeScreenshot($dir/ui.png,sync)" >/dev/null
for i in 1 2 3 4 5; do sleep 1; [ ! -s "$dir/ui.png" ] || break; done
cat "$dir/ui.png"' > "$capture/ui.png" && file "$capture/ui.png"
```

For input try `kodi-send --host=127.0.0.1 --action=Down` over SSH. If screenshots fail, check that Kodi is running and local event control is enabled. LAN remote control can stay off. A GUI capture may omit hardware video planes. Check actual video, HDMI audio, HDR and CEC with the TV. Review logs privately and redact account material, URLs and viewing history.
