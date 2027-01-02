# Engineering handoff

Coldi ships one fixed Kodi interface for [two LibreELEC targets](build-image.md#select-the-target). The [requirements](requirements.md) describe viewer behavior. Use [source selection](stream-selection.md) for playback decisions and [providers](providers.md) to diagnose a failing lookup. For image builds, card preparation and releases, follow the [build notes](build-image.md) and [update procedure](updates.md).

## Verification status
- Recommendation filtering, scrolling headers and navigation rings based on `5fae1131744ebd0995ef62c1be05c947ebd656ae`, Git tree `6d86e2ec1835912d60124858a8d8e68d92fe9ff9` before this note. On Ubuntu X11 ran `cmake -S /src -B /build`, `ninja -C /build -j5 kodi-x11 kodi-test` and `DESTDIR=/tmp/browse-stage cmake --install /build --component kodi` with the system libraries below. All 76 enabled tests passed with `./kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'`. One was disabled.
- Ran the [desktop driver](#desktop-checks) under `xvfb-run -a -s "-screen 0 1280x720x24"` with `--home-posters`, `--catalog`, `--watch-status` and `--home-phase first` followed by `--home-phase restart`. All passed, including toggle persistence and ring contrast with and without focus. Sampled the returning divider at y=19, 41, 63, 85 and 90 in Local Media and y=37, 56, 76, 81 and 83 on Home. No Pi hardware run. Check CEC reversals and ring visibility on named TVs and Pi builds, and measure the cost of reading watched movie genres on large profiles with the filter enabled.

- Poster progress and focus corners based on `8a513aa9eb16b805bd58f335f432df0d3960bf99`, Git tree `8c8aa63bf220ad34db1a9d91812fc3056f4bbc22` before this note. On Ubuntu X11, copied Includes_Home.xml into a disposable stage and ran `/build/build/texturepacker/TexturePacker -input /src/media/ui/media -output /tmp/edge-stage/usr/local/share/kodi/media/ui/media/Textures.xbt -dupecheck`. Both `xvfb-run -a -s "-screen 0 1280x720x24" bash /tmp/edge-run.sh watchEdge$RANDOM --watch-status` and the same runner with `postersEdge$RANDOM --home-posters` passed using the existing desktop binary. Synthetic captures showed a visible 1% start inside the focused season ring and curved 20% and 50% bars on unfocused Home cards. Check corner alignment and contrast with bright artwork at TV viewing distance on named Pi 3 and Pi 5 builds. No hardware run.

- Local file badges based on `c434e94051e1976bce5f27e87e0415e1d2774eb5`, Git tree `ad2bb6f460da511fbcc8187c2d94bd3f47b43e8a` before this note. On Ubuntu X11, built with `ninja -C /build -j5 kodi-test kodi-x11` and staged with `DESTDIR=/tmp/local-stage cmake --install /build --component kodi` plus the system libraries below. All 73 enabled tests passed with `./kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'`. One was disabled.
- Ran `xvfb-run -a -s "-screen 0 1280x720x24" bash /tmp/local-run.sh watchFile$RANDOM --watch-status` with disposable profiles and screenshot capture. Movie and episode size, quality, codec, audio, unknown HDR, Play/Resume focus and clearing on a remote title passed. A separate synthetic 3840×2160 HEVC Main 10 clip with SMPTE 2084 and E-AC-3 displayed 4K UHD, HEVC, HDR10 and Dolby Digital Plus 5.1. The one-second clip passed a dedicated details check after a broader run timed out trying to resume it at 12 seconds. Kodi’s probe reports the base formats for HDR10+ and Atmos. Check slow shares, repeated opens, overscan and CEC focus on named Pi 3 and Pi 5 builds and TVs. No hardware run.

- Build caching based on `98dda62c5f93d4417c536ffadbbc22fdf36950db`, Git tree `1b59f8e6ef19b340896bdc6af6955354fb2886bf` before this note. Ran `python3 -B -m unittest discover -s .agents/skills/build-pi-image/scripts` in Jammy with the LibreELEC SquashFS reader (17 passed) and the same command with `release-pi-update/scripts` in the Ubuntu desktop container (15 passed). The host lacks the packaging tools and C++ compiler. Jammy’s stock reader still fails the image fixtures.
- In a disposable clean checkout with an empty home, ran `build.sh start JOB --target pi5 --offline` and `APPLIANCE_CLEAN_BUILD=1 build.sh start JOB --target pi3 --offline` through actual source preparation and Docker launch, substituting a mount and resource probe for compilation. Verified Pi 3 clean resume, 3 CPUs, CPU weight 1, nice 19, idle I/O, 8 GiB and no swap. Docker reused builder layers.
- Used a verified Pi 5 dependency tree from `650e25727d8b` as a read-only test fixture. In isolated Jammy containers, saved and restored a 5.4 GiB snapshot. Running `scripts/build` for linux:target, gcc:bootstrap, ffmpeg:target, mesa:target and samba:target preserved each stamp. A repeated AArch64 GCC compile produced identical objects and direct ccache hits. The first host-tool probe raced the loopback source server. After waiting for readiness, `scripts/build JsonSchemaBuilder:host` and `scripts/build TexturePacker:host` rebuilt both tools. Tested the final worker’s readiness check with a substitute make command that requested the archive and stopped before compilation. No new release or Pi hardware run. Measure the first cold and subsequent warm verified image pairs, peak memory and other service latency on this host.

- Thumbnail badge visibility change based on `e4f6b79543062bad256f980c427d257cea458ce2`: parsed `media/ui/xml/Includes_Home.xml` with Python ElementTree and verified the card conditions for Local Media and Watched and the shared badge defaults. Desktop visual and Pi hardware checks remain open.
- README captures at source revision `f7a0b31a073afb336928a6f7494c3d15b2d24f10` used the staged Ubuntu X11 build and a disposable profile. Ran `xvfb-run -a -s "-screen 0 1280x720x24" bash /tmp/readme.sh watchRead$RANDOM --watch-status` with a temporary desktop driver adapted for a curated TMDB catalog. Checked Home and Annihilation details visually. The rows do not represent live rankings. TV overscan remains unverified.

- Final Quiet Glass changes on `ffe88e143a116664f5d7c07fe0637fea640e0e39`, Git tree `f83b4610cda3fcf7a748fbe1149c5476806b802d` before this note. Built Ubuntu X11 with `ninja -C /build -j4 kodi-test kodi-x11` and staged with `DESTDIR=/tmp/q-final-stage cmake --install /build --component kodi`. All 73 enabled tests passed with `kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'` and one was disabled. Under Xvfb the desktop driver passed `--home-posters`, `--watch-status` and `--home-phase first` followed by `--home-phase restart` at 1280×720 and `--catalog` at 1920×1080. Checked grid button color inversion, repeated Right, Left, Back, vertical movement and Select. Synthetic local movie captures showed the title divider and three secondary actions fitting in both watch states. Partial titles can still be reset through the card menu. Verify CEC key repeats, divider contrast and overscan on named LibreELEC builds, boards and TVs.

- Quiet Glass on `ffe88e143a116664f5d7c07fe0637fea640e0e39` with uncommitted changes (tested Git tree `f183446945ad0d243ee7bdfbb8f036d7a8b694fb` before this note). On Ubuntu X11, ran `cmake -S /src -B /build`, `ninja -C /build -j4 kodi-test kodi-x11`, `DESTDIR=/tmp/q-final-stage cmake --install /build --component kodi` and copied `/build/system/*.so` into the staged `usr/local/share/kodi/system/`. All 73 enabled tests passed with `kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'`. One test was disabled.
- Under Xvfb the [desktop driver](#desktop-checks) passed `--home-posters`, `--recovery-phase first` and `--recovery-phase restart` at 1280×720, `--catalog` at 1920×1080 and `--watch-status` at 1280×720 and in a 1920×1080 capture run. Compared synthetic captures at 1280×720, 1920×1080 and 3840×2160. Checked rail focus, Back, posters, show and season levels, details, long titles, empty search and Settings. The divider brightened the background by 47–48 grayscale levels at the left, 27 near the middle and 2 at the right across all five destinations. Captures and reference artwork stay outside Git. Verify repeated CEC input during transitions, overscan, shadow and focus contrast, frame pacing and memory during refresh and playback on named LibreELEC builds and TVs with Pi 3B, 3B+ and 5. Pi performance and 4K HDR playback remain unmeasured for these changes.

- At `1e1d026c3a851cc4075256da3f26388c2a934bc0`, Ubuntu X11 passed all 73 enabled tests with `kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'`. Ran `cmake -S /src -B /build`, `ninja -C /build -j4 kodi-test kodi-x11` and `DESTDIR=/tmp/ui-stage cmake --install /build --component kodi`. Reconfigure when adding artwork so the texture bundle includes the Sort icon. Under Xvfb, the staged driver passed `--home-posters` and `--watch-status` at 1280×720 and `--catalog` at 1920×1080. Checked Saved and Watched sorting, Home navigation, active indicators, preview and scrollbar pixels, show and season actions, and movie and episode lengths. A separate 3840×2160 Local Media capture showed seven columns and two full rows with a partial third. Check scrolling speed, overscan and CEC navigation on a physical TV with both Pi targets.

- At `196bb24b3a89aded5a6ab382ad32649fb94c1b09`, built Ubuntu X11 with `ninja -C /build -j5 kodi-test kodi-x11`. All 73 enabled tests passed with `kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'`. The staged desktop driver passed `--watch-status` and `--catalog` under 1280×720 Xvfb. Checked movie-only and mixed history, both expanded recommendation grids and return focus. Unit tests cover show-only history, partial resets and late responses. Verify navigation between both rows with CEC on Pi 3 and Pi 5.

- At `93bab8c4fefefcb41a7a7a2532916bb550293a92`, built Ubuntu X11 with `ninja -C /build -j5 kodi-test kodi-x11` and staged with `DESTDIR=/tmp/rail-stage cmake --install /build --component kodi`. All 70 enabled tests passed with `kodi-test --gtest_filter='TestAppliance*.*:TestRecommendation*.*'`. The [desktop driver](#desktop-checks) passed `--home-posters`, `--catalog`, `--watch-status`, `--catalog-cleanup` and `--library-phase restart` under 1280×720 Xvfb. Cleanup passed on a fresh run after one scan notification timeout. Both `--home-phase` runs and `--library-phase first` passed before the final fix for season focus when opening a saved show. At 1920×1080, checked the five-button pane, Home row order, clipped previews, show and season actions, and return to the same action or scrolled episode. Captures use disposable profiles and stay outside Git. Check overscan, CEC focus and scrolling performance on both Pi targets.

- At `4dd2a16cc774246e7137e6f94e4003d94a7eecf5`, Ubuntu X11 passed `kodi-test --gtest_filter=TestAppliancePlayback.ResponsivePosterRows` and the staged driver with `--home-posters` and `--catalog` at 1280×720 under Xvfb. Pixel checks covered the 60% bottom and active right edges, single corner tint, circle, four tiles and clearing the cue on Left or a row change. At 1920×1080, captured posters nine and ten focused, then verified Right opened the grid and Back restored poster ten. Check the circle and right margin on Pi hardware with TV overscan.

- At `2b8a6c06ccca4efccef25bba7106c13e4be60339`, Ubuntu X11 passed `kodi-test --gtest_filter=TestAppliancePlayback.ResponsivePosterRows` and the staged playback driver with `--home-posters`, `--catalog` and `--watch-status`. The final skin also passed `--home-posters` at 1280×720 under Xvfb. A 1920×1080 Xvfb capture showed ten full posters and a clipped eleventh. The same art at the right and bottom-right matched pixel for pixel over 89×56 pixels. Right opened the grid and Back restored poster ten. Verify contrast and overscan on both Pi targets. Separately, check vertical navigation after the previous Home reorder. `CGUIWindowHome::OnAction` walks the numeric shelf IDs, which can differ from the displayed XML order.

- Home row ordering change based on `87758ac6c530b8d2473eebeabf39f9e81bea4ed5`: parsed `media/ui/xml/Home.xml` with Python ElementTree and checked the full shelf ID sequence; passed. On-device navigation for this change remains unmeasured.

- At `7266a8447f01e8853ce640122f36b39670e00f3f`, Ubuntu X11 passed 155 enabled tests using the [desktop filter](#desktop-checks) plus the URI, file, media source, keyboard, scanner, language, controller topology and add-on version suites. A clean staged install passed the default playback driver, `--video-queue` and `--home-posters` at 1280×720 under Xvfb. The private D-Bus test and 26 packaging and update tests passed.
- The [200-candidate benchmark](#hardware-acceptance) measured a median p95 of 1.53 ms versus 1.67 ms before cleanup in five alternating desktop runs of 120 samples each at `-O0`. This measures ranking alone. Pi latency remains unmeasured.
- The pinned image recipe applied and all 31 Kodi patches replayed. Both GBM/GLES configurations generated with the LibreELEC toolchains. GCC 13.2 cross-compiled 16 selected production files per target with `-O0 -fno-lto`. No complete image or hardware run was performed. A prior ARM32 QEMU probe at `37f259543cc61ab0813e09f15fcd3b9bb798b240` read a sparse file beyond 4 GiB. Verify the time ABI and large-file playback on Pi 3.
- [Hardware acceptance](#hardware-acceptance) remains open for current sources. Check both image pairs from one revision, then measure browsing during refresh, playback and overnight updates on each board. Earlier build and test logs remain in Git history.

## Source map

Paths below are relative to `xbmc/` unless otherwise specified.

| Area | Entry points |
| --- | --- |
| Setup, Home and settings | [GUIWindowHome.cpp](../../xbmc/windows/GUIWindowHome.cpp), [poster layout](../../xbmc/windows/AppliancePosterLayout.h) and [Home.xml](../../media/ui/xml/Home.xml) handle navigation, rows, settings and imports. |
| Movie and episode details | [GUIDialogVideoInfo.cpp](../../xbmc/video/dialogs/GUIDialogVideoInfo.cpp) selects [DialogApplianceInfo.xml](../../media/ui/xml/DialogApplianceInfo.xml) for appliance titles. Move up from the primary actions to the synopsis and up again to browse the shared Kodi metadata rows. |
| Discovery | [RecommendationService.cpp](../../xbmc/video/RecommendationService.cpp) schedules requests and persists private associations. [RecommendationRanking.cpp](../../xbmc/video/RecommendationRanking.cpp) combines results. [CatalogCache](../../xbmc/video/ApplianceCatalogCache.cpp) restores discovery rows and schedules refreshes. |
| Saved and watch history | [Home](../../xbmc/windows/GUIWindowHome.cpp) and [video details](../../xbmc/video/dialogs/GUIDialogVideoInfo.cpp) share [favorites](../../xbmc/favourites/FavouritesService.cpp). [ApplianceWatch.cpp](../../xbmc/video/ApplianceWatch.cpp) validates inventories and aggregates episode bookmarks and play counts. |
| Library and providers | [AppliancePlayback.cpp](../../xbmc/video/AppliancePlayback.cpp) indexes folders, queries and prunes the catalog and selects files. [ApplianceTorrent.cpp](../../xbmc/video/ApplianceTorrent.cpp) handles torrent metadata. [ApplianceHardware.h](../../xbmc/video/ApplianceHardware.h) reads the immutable image target. |
| Playback | [JSON-RPC](../../xbmc/interfaces/json-rpc/PlayerOperations.cpp) opens the same items as the TV. [CApplication::PlayFile](../../xbmc/application/Application.cpp) routes appliance titles through selection. [Callbacks](../../xbmc/application/ApplicationPlayerCallback.cpp) can report error and stopped for one failure. Check the source token and termination cause before retrying. |
| Storage | [ReadOnlyMedia.cpp](../../xbmc/filesystem/ReadOnlyMedia.cpp) protects configured media across profiles. [Backup scheduling](../../xbmc/video/ApplianceBackup.cpp) runs in the application loop. [Backup storage](../../xbmc/video/ApplianceBackupStorage.cpp) snapshots SQLite databases and stages restore before profile load. |
| Pi integration | The [image recipe](libreelec-private-image.patch) configures LibreELEC. Setup and Settings share the [Connections dialog](../../xbmc/windows/ApplianceNetworkSettings.cpp) and [ConnMan client](../../xbmc/network/ApplianceNetwork.cpp). The [update client](../../xbmc/application/ApplianceUpdate.cpp) runs on provisioned devices. |

### Profile data

Keep `special://profile/appliance/` private. The `library/` anchors identify titles, `index/` maps copies and `providers.json` can contain credentials. `home.json` caches discovery rows and `recommendations/` holds personalized state. See [requirements](requirements.md#viewer-experience) for refresh intervals.

- **Local media.** Refresh Data targets a single title. Rescan Folder reconciles missing copies only after a complete listing. Rescans preserve manual matches and import dates. Older matched copies fall back to the Kodi library date. Older unmatched copies sort after known dates. Use read-only NAS permissions to cover aliases and access outside Kodi.
- **Watch state.** Group progress uses episode fractions over catalog totals, including listed specials. Inconsistent counts suppress dependent percentages. Bulk marking requires a complete inventory in `catalog/` or a successful fetch. Reset works offline on existing anchors. Keep Saved entries intact. After atomic catalog writes invalidate cached directory listings so new episodes count immediately.
- **Restore.** Backups are **unencrypted** and include credentials, history and Slideshow files. The checksum detects corruption but cannot authenticate the author. Use a dedicated private folder per device. On a replacement card, finish local-only setup, connect to the network if needed, select the folder under Settings → Backup and restore a trusted UTC snapshot. Allow space for both archive and extracted data. Restore replaces profile data on restart and replaces Slideshow only when present in the snapshot. Media files, OS networking and device enrollment stay intact.

## Upstream pins

- [Kodi 21.3-Omega](https://github.com/xbmc/xbmc/tree/a3a448d26b8d560a65655dab2cd122994dc4e146) at `a3a448d26b8d560a65655dab2cd122994dc4e146`.
- [LibreELEC 12.2.1](https://github.com/LibreELEC/LibreELEC.tv/tree/6209f5a3b067c45fbf527286dd84ee483294b46a) at `6209f5a3b067c45fbf527286dd84ee483294b46a`, targets `PROJECT=RPi DEVICE=RPi2 ARCH=arm` and `PROJECT=RPi DEVICE=RPi5 ARCH=aarch64`.
- [Fen Light+ 2.5.4](https://github.com/thejason40/FenLightPlus/tree/89415039efee51fb0718278fac8a9aba3e5f0897) is the local-first behavior reference. No license for copying code or artwork was identified.

## Desktop checks

Use the [Kodi Linux prerequisites](../README.Linux.md). The recorded Ubuntu 24.04 X11 runs used system FFmpeg, software GL and a null ALSA sink. From the repository root, choose a separate build directory.

```sh
build="$HOME/pi-appliance-build"
cmake -S . -B "$build" -G Ninja -DCORE_PLATFORM_NAME=x11 -DAPP_RENDER_SYSTEM=gl \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE='-O0 -DNDEBUG' \
  -DENABLE_LTO=OFF -DENABLE_INTERNAL_FFMPEG=OFF -DENABLE_TESTING=ON
cmake --build "$build" --target kodi-test kodi-x11 kodi-send -j5
(cd "$build" && ./kodi-test --gtest_filter='TestAddonBuilder.*:TestFileFactory.*:TestAirTunesIdentity.*:TestAppliance*.*:TestRecommendation*.*:TestFile.Read:TestFile.PipeBuffersOnceAndDrainsShortStreams:TestFile.SparseFileBeyond4GiB')
```

Use an empty build directory when installed resources change to avoid stale files. To check an incremental build with the default Ubuntu install prefix, run `stage=$(mktemp -d)`, `DESTDIR="$stage" cmake --install "$build" --component kodi` and `cp "$build"/system/*.so "$stage/usr/local/share/kodi/system/"`. In the commands below set both `KODI_HOME` and `KODI_BIN_HOME` to `"$stage/usr/local/share/kodi"` and keep launching the executable from `"$build"`.

The [loopback driver](test_appliance_playback.py) writes synthetic media and account data. Use FFmpeg on PATH, local application control and a **fresh disposable profile per scenario**. Reuse the same profile only for its restart phases. In the same shell, prepare a disposable Home profile. The following commands change HOME for that shell.

```sh
export HOME="$(mktemp -d)"
export KODI_HOME="$build" KODI_BIN_HOME="$build" KODI_DATA="$HOME/.kodi"
export AE_SINK=ALSA LIBGL_ALWAYS_SOFTWARE=1
printf 'pcm.!default { type null }\n' > "$HOME/.asoundrc"
userdata="$KODI_DATA/userdata"
mkdir -p "$userdata"
cat > "$userdata/guisettings.xml" <<'XML'
<settings version="2">
  <setting id="services.esenabled">true</setting>
  <setting id="services.esallinterfaces">false</setting>
  <setting id="services.webserver">false</setting>
  <setting id="audiooutput.audiodevice">ALSA:default</setting>
</settings>
XML
cat > "$userdata/advancedsettings.xml" <<'XML'
<advancedsettings>
  <jsonrpc><tcpport>19333</tcpport></jsonrpc>
  <video><ignoresecondsatstart>1</ignoresecondsatstart></video>
  <samba><clienttimeout>5</clienttimeout></samba>
  <loglevel>1</loglevel>
</advancedsettings>
XML
echo "$userdata"
xvfb-run -a -s '-screen 0 1280x720x24' "$build/kodi-x11" --windowing=x11
```

In another terminal set `userdata` to the printed path. Run the first command, relaunch Kodi with the same environment and profile, then run the second command.

```sh
python3 -B docs/appliance/test_appliance_playback.py "$userdata" --port 19333 --home-phase first
python3 -B docs/appliance/test_appliance_playback.py "$userdata" --port 19333 --home-phase restart
```

For other scenarios replace `--home-phase first` with one of these options. Match `--port` to the profile's JSON-RPC TCP port.

| Option | Setup and coverage |
| --- | --- |
| `--home-posters` | Run Kodi and the driver on the same 1280×720×24 Xvfb display with a fresh profile. Checks rail order, empty Saved, Local Media with 41 titles, Watched, and focus after closing the pane. Samples the 10–90% scrollbar track, clipped top and bottom rows, right preview, corner brightness and grid cue. Checks column recovery across short Home rows. |
| `--catalog` | Before launch create `userdata/appliance/providers.json` containing `{"accountMode":"online"}`. The driver supplies the catalog endpoint and checks rows, pagination, search cancellation, saved titles and episode navigation. |
| `--catalog-cleanup` | Use a fresh profile at Initial Setup. Allow a minute for the idle scan. Verify movie, show and episode retention through JSON-RPC, including offline local copies, Saved, queue, history and resume. |
| `--watch-status` | Seed a new online profile as for `--catalog`. The driver starts with five episodes, adds a season and specials, switches the disposable profile offline, and checks watch actions, title-only results, refresh, resume and focus through JSON-RPC remote input. |
| No scenario option | Ordinary files, local priority, SMB timeout, expired links, cancellation and resume. Use a build with SMB enabled. For `--measure-frames` run both processes on the same Xvfb display. |
| `--library-phase`, `--language-phase`, `--recovery-phase` | Run each with `first` then `restart`. For language isolation use `second-profile` in a separate Kodi profile named `Language fixture second profile`. |
| `--account-phase` | Run `first`, `online-restart`, then `local-restart`. |
| `--remote-settings --remote-host "$lan_ipv4"` | Use a non-loopback address on an isolated network. The fixture enables password-free HTTP on port 19125. |
| `--pi3-playback` | In a disposable container only, put `pi3` on one line in `/usr/share/kodi/system/appliance-target` before launch. Checks ordinary playback, hardware exclusions, replacement and resume. Remove the marker before other tests. |
| `--video-queue` | Fresh profile. Verify JSON-RPC playlist advance from an ordinary video to an appliance movie, fullscreen, paused Back, remote Stop and OSD Stop. |
| `--gui-resolution-phase` | Stage the merged Pi settings overlay as `system/settings/appliance.xml` in the disposable Kodi install. Seed the fresh profile with `<setting id="videoscreen.limitguisize" default="true">3</setting>`. Run `first`, `capped`, then `restored` on the same profile. Expect Kodi exit 65 after each of the first two phases and relaunch manually on desktop. |
| `--screensaver-4k` | Use a fresh profile without photos. Run both processes on the same 3840×2160×24 Xvfb display. The driver samples both edges of the 1080p rectangle and quits Kodi. |
| `--screensaver` | Fresh disposable profile. Tests On After, Slide Duration, Preview, Back, full-screen music, the audio idle delay, volume and next track using two sparse WAV files. |
| `--smb-folder` | Install `smbd`. Before launch set `mediasources.xml` to `<mediasources><network><location id="0">smb://127.0.0.1:1445/appliance/</location></network></mediasources>`. |
| `--public-discovery`, `--cached-discovery`, `--prowlarr-playback` | Run separately for The RarBg, BitSearch and optional Prowlarr. The first two also exercise combined discovery and simulated uncached requests. |

### Network, packaging and updates

The private D-Bus test needs GLib and D-Bus development packages and dbus-daemon. The packaging checks use Linux SquashFS tools and synthetic images. The update tests use disposable keys, local TLS and a compiled client with OpenSSL, RapidJSON and libcurl development files.

```sh
g++ -std=c++17 -Wall -Wextra -Werror -Ixbmc xbmc/network/ApplianceNetwork.cpp \
  xbmc/network/test/TestApplianceNetwork.cpp $(pkg-config --cflags --libs dbus-1 gio-2.0) \
  -pthread -o "$build/test-network"
timeout 20 "$build/test-network"
python3 -B .agents/skills/build-pi-image/scripts/test_verify.py
python3 -B .agents/skills/build-pi-image/scripts/test_archives.py
python3 -B .agents/skills/release-pi-update/scripts/test_pipeline.py
python3 -B .agents/skills/release-pi-update/scripts/test_release.py
```

## Hardware acceptance

Use a spare card and [verify, expand and enroll it](updates.md#finish-a-fresh-flash). Record the commit, image digest, OS, board and RAM, card, TV, audio chain, network and iOS/app versions. Publish only redacted results. Compare with stock LibreELEC on the same hardware using the [release checks](requirements.md#release-checks).

1. **Boot and setup.** Check storage capacity and installed version offline. Test Ethernet and Wi-Fi, including slow CEC password entry, cancellation, bad credentials, switching networks, forget and reconnect after reboot. Verify clock sync, restart and shutdown.
2. **Playback.** On the 1 GB Pi 3B test H.264 at 720p and 1080p30. Qualify 3B+ separately. On Pi 5 repeat with 4K HEVC and HDR. Measure decode acceleration, dropped frames, temperature, memory, CPU and audio sync. For ranking alone use a native test binary with `--gtest_also_run_disabled_tests --gtest_filter=TestAppliancePlayback.DISABLED_MeasureRankOnly`.
3. **Sources.** Run the [provider coverage check](providers.md#coverage-check) with Prowlarr unset. Test TorBox phone authorization, USB offline, SMB and NFS disconnects, local priority, exact episodes, fallback latency, pick numbers, Retry and resume across sources and reboot.
4. **Navigation.** Check CEC focus, overscan, scrolling and artwork during refresh. Verify episode progress after catalog cleanup, bulk watch actions and offline browsing. Exercise OSD settings, long filenames, paused Back and queue exits. Test Official Kodi Remote discovery, keyboard, playback and revocation.
5. **Slideshow and AirPlay.** From iOS Files verify only Slideshow is shared, upload a batch and confirm active sessions end at 15 minutes. Check photo transitions, gradient fallback and logo movement. Test audio across network changes, HDMI output and the 15-second idle delay through volume and skip.
6. **Recovery.** On a disposable profile check five-file backup retention, an unavailable NAS, corrupt archives and restore after account and library changes. Check the 02:30 backup after an active day and an idle day. Verify [signed upgrades and recovery](updates.md#recovery-and-acceptance) across a real overnight window, including receipts, retained settings and bookmarks.
