# Build the Pi 5 image

The repository skill builds a matched flash image and LibreELEC update from a committed appliance revision and LibreELEC `6209f5a3b067c45fbf527286dd84ee483294b46a`. It uses the upstream Jammy builder with two CPUs and 6 GiB RAM for the long compilation. Specify a local Linux builder or an SSH account and address. These commands run as the ordinary build user **on the chosen host**. [Build skill](../../.agents/skills/build-pi-image/SKILL.md)

## Before starting

- Verify the checkout contains the intended appliance commit and the current network overlay. The fork’s product branch is `appliance`. A new feature build can select its own committed branch. The launcher archives the checked-out Git revision.
- Check `docker info`, `df -h .`, `docker system df`, `free -h` and connectivity to GitHub and the source mirrors. Use a Linux filesystem for the job directory and allow space in Docker’s store for the builder. The previous Debian build used 24 GiB for LibreELEC’s build tree and 1.7 GiB for sources alone. Allow additional space for the image, update, verification and Docker layers. The VM or host must have room for the 6 GiB container alongside its other workloads.
- A private online image needs a project TMDB v3 API key or API read access token in a plain file readable by the build user. Supply its path on the builder. The launcher verifies that the credential returns real trending titles. Both distributed artifacts contain the credential and must be handled as private. Viewers link their own TorBox account after boot. The source tree uses The RarBg's keyless Torznab API as the default candidate, with optional Prowlarr. Use `--bitsearch-evaluation` to substitute BitSearch for the built-in candidate in a comparison image. Record catalog lookup and playable-source coverage independently. [Provider evaluation](m4-provider-evaluation.md)
- Use `--offline` only for a requested credential-free test build. No credential is needed to build an offline image. The installed application still offers the TorBox and local setup paths.

## Launch, check and resume

From the selected clean checkout, substitute a private job path and an existing credential path. The launcher reserves a new directory, pins and patches LibreELEC, and builds the Docker environment. Keep the launch shell connected until Docker returns its container ID. The multi-hour compilation and verification then continue in the detached container even after logout.

```sh
scripts=.agents/skills/build-pi-image/scripts
job="$HOME/pi-builds/field-test-01"
"$scripts/build.sh" start "$job" --tmdb-file "$HOME/.config/appliance/tmdb-credential"
"$scripts/status.sh" "$job"
```

For SSH, run the commands in a checkout on that host. These examples assume the checkout is at `~/pi-media-appliance`. Substitute the selected SSH destination, revision and job name. An SSH-config alias also works. When the commit exists only on the local machine, transfer that Git revision to the chosen builder before starting.

```sh
ssh "$builder" 'cd ~/pi-media-appliance && git rev-parse HEAD'
ssh "$builder" 'cd ~/pi-media-appliance && .agents/skills/build-pi-image/scripts/build.sh start "$HOME/pi-builds/field-test-01" --tmdb-file "$HOME/.config/appliance/tmdb-credential"'
ssh "$builder" 'cd ~/pi-media-appliance && .agents/skills/build-pi-image/scripts/status.sh "$HOME/pi-builds/field-test-01"'
```

For a local branch that has not reached GitHub, transfer a Git bundle through SSH. In a clone of the public fork on the builder, fetch the bundle and select its commit in a separate worktree. For this field-fix branch, a compact bundle requires the existing `934bef05dc0c80fcf6f41deb4a09d52beabf2b19` appliance base. These commands leave the builder’s current checkout in place.

```sh
branch=codex/pi5-field-fixes
bundle=$(mktemp -d)/pi-field.bundle
git bundle create "$bundle" "$branch" ^934bef05dc0c80fcf6f41deb4a09d52beabf2b19
scp "$bundle" "$builder:pi-field.bundle"
ssh "$builder" 'cd ~/pi-media-appliance && git bundle verify ~/pi-field.bundle && git fetch ~/pi-field.bundle refs/heads/codex/pi5-field-fixes && git worktree add --detach ~/pi-field-worktree FETCH_HEAD'
```

Run the launcher from `~/pi-field-worktree` when using that checkout.

The private job retains the prepared checkout, fork archive, provenance, container setup log and `LibreELEC/image-build.log`. After a failed compilation, address the error and invoke `build.sh resume "$job"`. The launcher retains completed package steps and checks for a running or successful container before retrying. To build changed source, use a new job.

The December Debian run needed identical copies of two upstream archives. The pinned recipes supply their SHA-256 digests. The launcher redirects those two downloads to the mirrors used during recovery and leaves LibreELEC’s checksum enforcement active. [GNU Nano archive](https://ftp.gnu.org/gnu/nano/nano-7.2.tar.xz) · [v4l-utils archive](https://mirror.freedif.org/pub/blfs/conglomeration/v4l-utils/v4l-utils-1.30.1.tar.xz)

## Successful output

`status.sh` reports verified artifacts only after the container exits successfully and has written `LibreELEC/target/SHA256SUMS.appliance`. Verification decompresses the flash image, checks both partition bounds, and compares the FAT partition’s kernel, SYSTEM and Pi 5 device tree byte-for-byte against their matching update members. It checks the AArch64 appliance binary, Home, packed TorBox QR, network overlay, exact revision and requested TMDB and provider modes inside the packaged filesystem. From the target directory, `sha256sum -c SHA256SUMS.appliance` rechecks copies after transfer.

Boot the verified image on the named Pi and record the field retest in the handoff. The package verifier cannot exercise Wi-Fi, CEC, TorBox phone approval or physical reboot and power off. [Current hardware acceptance](handoff.md#pi-5-field-test-and-next-acceptance-run)
