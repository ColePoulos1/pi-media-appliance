#!/usr/bin/env bash
set -euo pipefail
cd -- "${1:?Usage: status.sh JOB_DIR}"
if [[ ! -s container-name ]]; then echo "No build job has been initialized here."; exit 1; fi
name=$(cat container-name)
docker info >/dev/null
if ! docker container inspect "$name" >/dev/null 2>&1; then
  if flock -n launch.lock true; then
    echo "No running container. Check container-setup.log and the launcher output."
    exit 1
  fi
  echo "Preparing build environment."
  exit 0
fi
state=$(docker inspect -f '{{.State.Status}} {{.State.ExitCode}}' "$name")
tail -8 LibreELEC/image-build.log 2>/dev/null || true
case "$state" in
  'exited 0') [[ -s LibreELEC/target/SHA256SUMS.appliance ]] || { echo "Verification manifest missing."; exit 1; }
              cat provenance LibreELEC/target/SHA256SUMS.appliance; echo "Verified artifacts in $(pwd)/LibreELEC/target";;
  running*) echo "Building or verifying. Full log: $(pwd)/LibreELEC/image-build.log";;
  *) echo "Container $state. Inspect image-build.log or docker logs $name."; exit 1;;
esac
