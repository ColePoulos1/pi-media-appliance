# Sourced inside LibreELEC scripts/get. Keep unpinned and local packages upstream.
if [[ ${PKG_SHA256:-} =~ ^[0-9a-f]{64}$ && $PKG_URL == http*://* && $PKG_URL != http://127.0.0.1:* ]]; then
  lock_source_dir "$1"
  unset LD_LIBRARY_PATH
  origin=$(python3 /job-tools/archives.py "$PACKAGE" "$PKG_SHA256" "$PKG_URL" \
    "$DISTRO_MIRROR/$PKG_NAME/$PKG_SOURCE_NAME") || exit 1
  echo "$origin" > "$STAMP_URL"
  echo "$PKG_SHA256" > "$STAMP_SHA"
  exit 0
fi
