#!/usr/bin/env bash
set -euo pipefail
exec >>/build/image-build.log 2>&1
export PATH="/usr/lib/go-1.23/bin:$PATH"
mkdir -p "$HOME"
date -u
# Only the public Kodi source archive is served on loopback.
python3 -m http.server 19753 --bind 127.0.0.1 --directory /sources >/dev/null 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null || true' EXIT
nice -n 15 make image
# Use the matching LibreELEC host tools. Jammy unsquashfs 4.5 fails on this builder.
readers=(/build/build.*/toolchain/bin/unsquashfs)
[[ ${#readers[@]} == 1 && -x ${readers[0]} ]]
ln -sf "${readers[0]}" "$HOME/unsquashfs"
export PATH="$HOME:$PATH"
python3 /job-tools/verify.py image
