#!/usr/bin/env bash
set -euo pipefail
cd -- "${1:?Usage: status.sh JOB_DIR}"
if [[ ! -s container-name ]]; then echo "No build job has been initialized here."; exit 1; fi
if [[ -s provenance ]]; then grep -E '^(Target|Version|Kodi|Board) ' provenance; fi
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
docker inspect -f 'Attempt started {{.State.StartedAt}}' "$name"
if [[ -f LibreELEC/image-build.log ]]; then
  end=$(date +%s)
  if [[ $state == exited* ]]; then
    end=$(date -d "$(docker inspect -f '{{.State.FinishedAt}}' "$name")" +%s)
  fi
  echo "Job elapsed: $(( (end - $(stat -c %Y prepared)) / 60 )) minutes"
  grep -F 'Dependencies:' LibreELEC/image-build.log | tail -2 || true
  grep -E '^\[[0-9]+/[0-9]+\] \[(DONE|FAIL|BUILD|INSTALL|START)\]' LibreELEC/image-build.log | tail -2 || true
  for history in LibreELEC/build.*/.threads/history; do
    [[ -f $history && $state == running* ]] || continue
    awk '$5 == "ACTIVE" || $5 == "GETPKG" {jobs[$6,$7]=$5" "$6" "$7}
         $5 == "UNLOCK" {delete jobs[$6,$7]}
         END {for (pid in jobs) print jobs[pid]}' "$history" | tail -5
  done
  tail -8 LibreELEC/image-build.log
fi
if [[ -f LibreELEC/archive-history.log ]]; then
  grep -E 'retry|mismatch|unavailable|exhausted' LibreELEC/archive-history.log | tail -5 || true
fi
case "$state" in
  'exited 0') [[ -s LibreELEC/target/SHA256SUMS.appliance ]] || { echo "Verification manifest missing."; exit 1; }
              cat provenance LibreELEC/target/SHA256SUMS.appliance; echo "Verified artifacts in $(pwd)/LibreELEC/target";;
  running*) echo "Building or verifying. Full log: $(pwd)/LibreELEC/image-build.log";;
  *) echo "Container $state. Inspect image-build.log or docker logs $name."; exit 1;;
esac
