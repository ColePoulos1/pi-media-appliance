#!/usr/bin/env bash
set -euo pipefail
exec >>/build/image-build.log 2>&1
export PATH="/usr/lib/go-1.23/bin:$PATH"
mkdir -p "$HOME"
date -u
if [[ -n ${BUILDER_ID:-} ]]; then
  python3 /job-tools/build_cache.py restore
fi
# Only the public Kodi source archive is served on loopback.
python3 -m http.server 19753 --bind 127.0.0.1 --directory /sources >/dev/null 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
# A warm build can request Kodi immediately, before Python has bound the port.
for attempt in {1..100}; do
  kill -0 "$server"
  if wget -q --spider --tries=1 --timeout=2 http://127.0.0.1:19753/; then
    break
  fi
  if [[ $attempt == 100 ]]; then
    echo "Local Kodi source server did not become ready." >&2
    exit 1
  fi
  sleep 0.1
done
make image
# Use the matching LibreELEC host tools. Jammy unsquashfs 4.5 fails on this builder.
readers=(/build/build.*/toolchain/bin/unsquashfs)
[[ ${#readers[@]} == 1 && -x ${readers[0]} ]]
ln -sf "${readers[0]}" "$HOME/unsquashfs"
export PATH="$HOME:$PATH"
python3 /job-tools/verify.py image
if [[ -n ${BUILDER_ID:-} ]]; then
  python3 /job-tools/build_cache.py save
fi
