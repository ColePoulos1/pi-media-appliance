#!/usr/bin/env bash
# Run on the selected Linux builder. The persistent job directory belongs to one revision.
set -euo pipefail
umask 077
usage() {
  echo "Usage: build.sh start JOB_DIR --target pi3|pi5 [--version VERSION] (--tmdb-file FILE | --offline) [--bitsearch-evaluation] [--test-ssh PUBLIC_KEY]" >&2
  echo "       build.sh resume JOB_DIR" >&2
  exit 2
}
[[ $# -ge 2 ]] || usage
action=$1
job=$(realpath -m -- "$2")
shift 2
[[ $(uname -s) == Linux && $(id -u) != 0 ]] || { echo "Use an ordinary Linux build account." >&2; exit 1; }
for tool in docker flock git python3 sha256sum; do command -v "$tool" >/dev/null; done
docker info >/dev/null
scripts=$(cd -- "$(dirname -- "$0")" && pwd)
repo=$(git -C "${APPLIANCE_SOURCE_CHECKOUT:-$scripts}" rev-parse --show-toplevel)
le_pin=6209f5a3b067c45fbf527286dd84ee483294b46a
case "$job/" in "$repo/"*) echo "Use a private job directory outside the source checkout." >&2; exit 1;; esac
case "$action" in
  start)
    [[ $# -ge 3 && $1 == --target ]] || usage
    target=$2
    shift 2
    version=0.2.0
    if [[ ${1:-} == --version ]]; then
      [[ $# -ge 3 ]] || usage
      version=$2
      shift 2
    fi
    board=$(python3 -B "$scripts/targets.py" "$target" "$version")
    case "${1:-}" in
      --tmdb-file) [[ $# -ge 2 ]] || usage; key=$(realpath -e -- "$2"); shift 2;;
      --offline) key=""; shift;;
      *) usage;;
    esac
    evaluation=no
    if [[ ${1:-} == --bitsearch-evaluation && -n "$key" ]]; then evaluation=yes; shift; fi
    public=""
    if [[ ${1:-} == --test-ssh ]]; then
      [[ $# -eq 2 ]] || usage
      public=$(realpath -e -- "$2")
      # Accept only one bare Ed25519 public key, never options or private material.
      awk 'NR != 1 || $1 != "ssh-ed25519" || NF < 2 {exit 1}' "$public"
      ssh-keygen -lf "$public" >/dev/null
      shift 2
    fi
    [[ $# == 0 ]] || usage
    if [[ -n "$key" ]]; then
      case "$key/" in "$repo/"*) echo "Keep the plain credential file outside the repository." >&2; exit 1;; esac
      python3 "$scripts/verify.py" credential "$key"
    fi
    revision=$(git -C "$repo" rev-parse --verify HEAD)
    if [[ -n $(git -C "$repo" status --porcelain --untracked-files=normal) ]]; then
      echo "The archive uses committed source. Choose a clean checkout of the intended revision." >&2
      exit 1
    fi
    mkdir -p -- "$(dirname "$job")"
    df -h -- "$(dirname "$job")"
    free -h
    docker system df
    mkdir -- "$job" # A new job never overwrites another build.
    ;;
  resume)
    [[ $# == 0 && -f "$job/prepared" ]] || usage
    ;;
  *) usage;;
esac
exec 9>"$job/launch.lock"
flock -n 9 || { echo "Another launcher is preparing this job." >&2; exit 1; }
cd "$job"
name=pi-media-$(printf '%s' "$job" | sha256sum | cut -c1-16)
printf '%s\n' "$name" > container-name
if [[ $action == start ]]; then
  mkdir sources tools
  cp "$scripts"/{worker.sh,build_cache.py,verify.py,targets.py,stage-test-ssh.sh,archives.py} tools/
  if [[ -n "$public" ]]; then
    awk '{print $1, $2}' "$public" > tools/test-ssh.pub
    ssh-keygen -lf tools/test-ssh.pub >/dev/null
  fi
  printf '%s\n' "$version" > tools/update-version
  printf '%s\n' "$target" > target
  printf '%s\n' "$revision" > revision
  printf '%s\n' "$key" > credential-path
  printf '%s\n' "$evaluation" > evaluation
  archive="kodi-21.3-Omega-$revision.tar.gz"
  git -C "$repo" archive --prefix=xbmc-21.3-Omega/ "$revision" | gzip -n > "sources/$archive"
  git init -q LibreELEC
  git -C LibreELEC fetch -q --depth 1 https://github.com/LibreELEC/LibreELEC.tv.git "$le_pin"
  git -C LibreELEC checkout -q --detach "$le_pin"
  recipe=LibreELEC/packages/mediacenter/kodi/package.mk
  # Apply the recipe before replacing its source URL and hash.
  git -C LibreELEC apply "$repo/docs/appliance/libreelec-private-image.patch"
  # The fork owns the UI and has no script, repository, service or binary add-ons.
  kodi_patches=LibreELEC/packages/mediacenter/kodi/patches
  rm "$kodi_patches/kodi-100.02-add-libreelec.tv-RSS-news.patch" \
     "$kodi_patches/kodi-100.05-make-binary-addons-executable.patch" \
     "$kodi_patches/kodi-100.09-use-a-wrapper-to-setup-service-addons.patch" \
     "$kodi_patches/kodi-100.16-remove-sysinfo-battery.patch" \
     "$kodi_patches/kodi-100.30-addons-refresh-etc-environment.patch" \
     "$kodi_patches/kodi-999.20-headers-only.patch" \
     "$kodi_patches/kodi-100.32.add-le-repository-to-officials.patch" \
     "$kodi_patches/kodi-100.40-estuary-settings-icon.patch" \
     "$kodi_patches/kodi-100.41-keymaps-change-remote-poweroff-action-to-show-shutdo.patch"
  # Only the last hunk targets the deleted window. Preserve the online-check changes.
  sed -i '\|^--- a/xbmc/windows/GUIWindowSystemInfo.cpp$|,$d' \
    "$kodi_patches/kodi-100.03-disable-online-check.patch"
  # Retarget the audio and Pi hardware deinterlacing labels to the fixed English catalog.
  sed -i 's|addons/resource.language.en_gb/resources/strings.po|media/english/strings.po|g' \
    "$kodi_patches/kodi-999.30-PR25679-backport-LFE-mixing.patch" \
    LibreELEC/projects/RPi/patches/kodi/0012-DVDVideoCodecDRMPRIME-Add-setting-to-enable-hw-deint.patch
  # Include every OS recipe input, but not the changing Kodi URL and digest.
  # SSH test images also build GDB. Other private settings enter at packaging only.
  case ${APPLIANCE_CLEAN_BUILD:-0} in
    0)
      {
        printf '%s\n' "$le_pin" "$board" "test-ssh=${public:+yes}"
        cat "$repo/docs/appliance/libreelec-private-image.patch"
        cat "$scripts"/{build.sh,archive-hook.sh,archives.py,worker.sh,build_cache.py}
      } | sha256sum | cut -d' ' -f1 > tools/cache-key
      ;;
    1) echo clean > tools/cache-key;;
    *) echo "APPLIANCE_CLEAN_BUILD must be 0 or 1" >&2; exit 2;;
  esac
  digest=$(sha256sum "sources/$archive" | cut -d' ' -f1)
  sed -i -e "s|^PKG_SHA256=.*|PKG_SHA256=\"$digest\"|" \
         -e "s|^PKG_URL=.*|PKG_URL=\"http://127.0.0.1:19753/$archive\"|" "$recipe"
  # Intercept pinned downloads before the upstream stamp-only fast path.
  sed -i "2r $scripts/archive-hook.sh" LibreELEC/scripts/get_archive
  grep -q /job-tools/archives.py LibreELEC/scripts/get_archive
  # scripts/install copies these hooks independently of the Kodi package recipe.
  kodi_package=LibreELEC/packages/mediacenter/kodi
  rm "$kodi_package"/profile.d/{00-addons,99-kodi}.conf \
     "$kodi_package"/sleep.d.serial/10-addon-sleep.sh \
     "$kodi_package"/system.d/kodi-{waitonnetwork,cleanlogs}.service
  rmdir "$kodi_package/profile.d"
  mode=offline
  [[ -z "$key" ]] || mode=online
  printf '%s\n' "$mode" > catalog-mode
  printf 'Kodi %s\nLibreELEC %s\nKodi archive SHA256 %s\nCatalog %s\nBitSearch evaluation %s\n' "$revision" "$le_pin" "$digest" "$mode" "$evaluation" > provenance
  printf 'Target %s\nVersion %s\nBoard %s\n' "$target" "$version" "$board" >> provenance
  if [[ -n "$public" ]]; then
    echo "Test SSH $(ssh-keygen -lf tools/test-ssh.pub | cut -d' ' -f2)" >> provenance
  else
    echo "Test SSH off" >> provenance
  fi
  touch prepared
else
  key=$(cat credential-path)
  revision=$(cat revision)
  target=$(cat target)
  version=$(cat tools/update-version)
  board=$(python3 -B tools/targets.py "$target" "$version")
  for field in "Kodi $revision" "Target $target" "Version $version" "Board $board"; do
    grep -Fxq "$field" provenance || { echo "Job identity changed." >&2; exit 1; }
  done
  if docker container inspect "$name" >/dev/null 2>&1; then
    state=$(docker inspect -f '{{.State.Status}} {{.State.ExitCode}}' "$name")
    case "$state" in
      'exited 0') echo "Job already completed. See status.sh."; exit 0;;
      exited*|dead*) docker rm "$name" >/dev/null;;
      *) echo "Existing container is $state. See status.sh." >&2; exit 1;;
    esac
  fi
  [[ -z "$key" ]] || python3 tools/verify.py credential "$key"
fi
# Install verification tools in the pinned build environment.
{ cat LibreELEC/tools/docker/jammy/Dockerfile
  printf '\nUSER root\nRUN apt-get update && apt-get install -y --no-install-recommends mtools squashfs-tools && rm -rf /var/lib/apt/lists/*\nUSER docker\n'
} | docker build --iidfile builder-id -t "pi-media-builder:$le_pin" -f - LibreELEC/tools/docker/jammy > container-setup.log 2>&1
mounts=()
cache="$HOME/.cache/pi-media-appliance"
builder=$(cat builder-id)
cache_key=$(cat tools/cache-key 2>/dev/null || true)
if [[ $cache_key == clean ]]; then
  cache="$job/cache"
fi
mkdir -p "$cache/archives"
mounts+=(--volume "$cache/archives:/archive-cache")
# Jobs prepared by older launchers retain their original worker and local ccache.
if [[ -n $cache_key && $cache_key != clean ]]; then
  mkdir -p "$cache/$target"/{ccache,dependencies}
  mounts+=(--volume "$cache/$target/ccache:/compiler-cache" -e CCACHE_DIR=/compiler-cache
           --volume "$cache/$target/dependencies:/dependencies" -e "BUILDER_ID=$builder")
fi
if [[ -n "$key" ]]; then mounts+=(--volume "$key:/run/secrets/appliance-tmdb:ro"); fi
read -r project device arch <<< "$board"
docker run -d --name "$name" --cpus=3 --cpu-shares=2 --memory=8g --memory-swap=8g --oom-score-adj=500 \
  --pids-limit=2048 --security-opt=no-new-privileges --cap-drop=ALL --log-driver=local \
  --user "$(id -u):$(id -g)" -e HOME=/build/.builder-home -e "PROJECT=$project" -e "DEVICE=$device" -e "ARCH=$arch" \
  -e "APPLIANCE_TARGET=$target" -e "APPLIANCE_VERSION=$version" \
  -e THREADCOUNT=3 -e CONCURRENCY_MAKE_LEVEL=3 -e BUILDER_NAME=pi-media-appliance \
  -e "APPLIANCE_REVISION=$revision" -e "APPLIANCE_EVALUATION=$(cat evaluation)" \
  -e "CUSTOM_VERSION=12.2.1-field-${revision:0:12}" -e "APPLIANCE_CATALOG=$(cat catalog-mode)" \
  -v "$job/LibreELEC:/build" -v "$job/sources:/sources:ro" -v "$job/tools:/job-tools:ro" \
  "${mounts[@]}" -w /build "$builder" nice -n 19 ionice -c 3 bash /job-tools/worker.sh
echo "Check with: $scripts/status.sh '$job'"
