# Engineering handoff

The `appliance` branch is in Pi 5 field testing. The owner has exercised multiple revisions on hardware. A complete run against a named image, TV and audio chain is still open. Start with [the next Pi checks](#pi-5-field-test-and-next-acceptance-run) or use the [desktop fixtures](#desktop-checks) for a focused change.

## Source map

| Area | Entry points and invariants |
| --- | --- |
| Setup and Home | [GUIWindowHome.cpp](../../xbmc/windows/GUIWindowHome.cpp) handles setup, focus, catalog requests, folder imports and settings. [Home.xml](../../addons/skin.estuary/xml/Home.xml) presents the controls. Keep feed order and keyboard navigation aligned. Home refreshes completed feeds after six hours, including while idle on Home. Failed requests keep previous rows and schedule a retry after 15 minutes. Search and details run separately. |
| Saved and details | [Video info](../../xbmc/video/dialogs/GUIDialogVideoInfo.cpp) and Home use Kodi's [existing storage](../../xbmc/favourites/FavouritesService.cpp). Preserve movie, episode and whole-show identities. [JSON-RPC](../../xbmc/interfaces/json-rpc/PlayerOperations.cpp) opens the same library items. |
| Watch state | [ApplianceWatch.cpp](../../xbmc/video/ApplianceWatch.cpp) aggregates Kodi title bookmarks and play counts, validates catalog inventories and applies explicit watch actions. Home builds show-level Continue Watching and Watched cards. Estuary displays their aggregate watch state. |
| Library and providers | [AppliancePlayback.cpp](../../xbmc/video/AppliancePlayback.cpp) indexes folders, queries the catalog and ranks and resolves files. [ApplianceTorrent.cpp](../../xbmc/video/ApplianceTorrent.cpp) handles torrent metadata. Keep `special://profile/appliance/` private. Its `library/` anchors identify titles, `index/` maps copies, and `providers.json` can contain credentials. |
| Player | [CApplication::PlayFile](../../xbmc/application/Application.cpp) routes ordinary items to Kodi and appliance titles through local-first selection. [Player callbacks](../../xbmc/application/ApplicationPlayerCallback.cpp) can report both error and stopped for one failure. Check the source token and termination cause before retrying. Save the title bookmark before replacing a source. |
| Pi integration | The [image build](build-image.md) applies the [recipe](libreelec-private-image.patch) and [network overlay](libreelec-settings-network.patch). Keep LibreELEC’s Pi board packages. |

## Upstream pins

- [Kodi 21.3-Omega](https://github.com/xbmc/xbmc/tree/a3a448d26b8d560a65655dab2cd122994dc4e146) at `a3a448d26b8d560a65655dab2cd122994dc4e146`.
- [LibreELEC 12.2.1](https://github.com/LibreELEC/LibreELEC.tv/tree/6209f5a3b067c45fbf527286dd84ee483294b46a) at `6209f5a3b067c45fbf527286dd84ee483294b46a`, target `PROJECT=RPi DEVICE=RPi5 ARCH=aarch64`. Settings add-on at `6ff1cf26381d7a29c95886cdd0b7b222978ebb1d`.
- [Fen Light+ 2.5.4](https://github.com/thejason40/FenLightPlus/tree/89415039efee51fb0718278fac8a9aba3e5f0897) is the local-first behavior reference. No license for copying code or artwork was identified.

## Desktop checks

Use the [Kodi Linux prerequisites](../README.Linux.md). The recorded Ubuntu 24.04 X11 runs used system FFmpeg, software GL and a null ALSA sink. From the repository root, choose a separate build directory.

```sh
build="$HOME/pi-appliance-build"
cmake -S . -B "$build" -G Ninja -DCORE_PLATFORM_NAME=x11 -DAPP_RENDER_SYSTEM=gl \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE='-O0 -DNDEBUG' \
  -DENABLE_LTO=OFF -DENABLE_INTERNAL_FFMPEG=OFF -DENABLE_TESTING=ON
cmake --build "$build" --target kodi-test kodi-x11 -j5
(cd "$build" && ./kodi-test --gtest_filter='TestAppliancePlayback.*:TestFile.Read')
```

When the list of installed add-ons or skin files changes, start with an empty build directory. Incremental builds can leave obsolete resources in place. To check an incremental build with the default Ubuntu install prefix, run `stage=$(mktemp -d)`, `DESTDIR="$stage" cmake --install "$build" --component kodi` and `cp "$build"/system/*.so "$stage/usr/local/share/kodi/system/"`. In the commands below set both `KODI_HOME` and `KODI_BIN_HOME` to `"$stage/usr/local/share/kodi"` and keep launching the executable from `"$build"`.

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
  <setting id="general.addonupdates">2</setting>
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
| `--catalog` | Before launch create `userdata/appliance/providers.json` containing `{"accountMode":"online"}`. The driver supplies the catalog endpoint and checks rows, pagination, search cancellation, saved titles and episode navigation. |
| `--watch-status` | Use the same initial online profile as `--catalog`. The driver starts with five episodes, adds a season and specials, switches the disposable profile offline, and checks watch actions, title-only results, refresh, resume and focus through JSON-RPC remote input. |
| No scenario option | Ordinary files, local priority, SMB timeout, expired links, cancellation and resume. Use a build with SMB enabled. For `--measure-frames` run both processes on the same Xvfb display. |
| `--library-phase`, `--language-phase`, `--recovery-phase` | Run each with `first` then `restart`. For language isolation use `second-profile` in a separate Kodi profile named `Language fixture second profile`. |
| `--account-phase` | Run `first`, `online-restart`, then `local-restart`. |
| `--remote-settings --remote-host "$lan_ipv4"` | Use a non-loopback address on an isolated network. The fixture enables password-free HTTP on port 19125. |
| `--smb-folder` | Install `smbd`. Before launch set `mediasources.xml` to `<mediasources><network><location id="0">smb://127.0.0.1:1445/appliance/</location></network></mediasources>`. |
| `--public-discovery`, `--cached-discovery`, `--prowlarr-playback` | Run separately for built-in discovery, the evaluation adapter and optional Prowlarr. |

For packaging changes, test the unpacked, patched settings add-on and the synthetic image pair.

```sh
python3 -B docs/appliance/test_network_overlay.py "$patched_settings"
python3 -B .agents/skills/build-pi-image/scripts/test_verify.py
```

## Watch state and Continue Watching

- Kodi keeps play count, resume and last played on each movie or episode anchor. A partial replay displays its active resume progress. An accepted appliance source that reaches the end marks that title watched and clears its bookmark. Kodi's configured watched threshold still applies on Stop. Failed and replaced sources continue to preserve the bookmark for recovery.
- Each watched episode contributes one episode to group progress. A partial episode contributes its elapsed fraction, and unwatched episodes, including unindexed episodes in the catalog count, contribute zero. Season progress uses the catalog season count. Show progress sums all catalog seasons, including Specials when listed. Missing or inconsistent counts suppress completion and any percentage that depends on them. A group with known viewing activity can remain in Continue Watching while its total is unknown.
- Home, expanded rows and Search use one card per series. A completed series appears in Watched. A series in progress appears in Continue Watching. Both rows sort by the latest activity across all episodes, then by path. OK on a Continue Watching show goes to the latest partial episode, then the latest unfinished season with remaining episodes, then the show. The card menu acts on the whole show. A single legacy episode favorite retains its shortcut under the series title.
- Refresh data fetches the current movie details or show season list from TMDb when online. Opening a catalog show also requests its season list. TorBox availability is checked when selecting a source. Refresh data also runs the normal folder import for each configured folder in the background. A complete scan drops vanished local copies and reconciles reassigned paths. An unavailable or incomplete listing preserves prior copies. The Local Media show browser stays limited to downloads. After upgrading an existing index, use Refresh data or Rescan folder once to retry older unmatched files.
- For a show or season mark-watched action, Kodi validates the episode inventory before writing watch state. It caches catalog snapshots under `special://profile/appliance/catalog/` and creates ordinary title anchors for verified episodes that were never indexed. Offline marking requires a complete cached inventory for the chosen scope. Without it the action reports an error and preserves existing watch state. Snapshots reflect the last available catalog and bulk marks cover the episodes in that inventory. Episodes added to the catalog later start unwatched. Reset works offline because all existing appliance watch state lives on indexed titles. An indexing failure may leave new, unwatched anchors for retry.
- A mark applies one timestamp to all newly watched or resumed titles it changes. Previously watched titles with no resume retain their timestamps. Reset clears last played with the play count and bookmark, so it never moves a title to the top of Continue Watching. Both actions preserve Saved entries and discard cached quick-replay stops for the affected titles. The next Play uses the updated watch state and the normal local-first selection.

## Pi 5 field test and next acceptance run

Use a spare card and the [private build instructions](build-image.md). Record the exact commit, image digest, OS, Pi/RAM, card, TV and audio chain, network, iOS/app versions and observed results. Publish only redacted evidence.

1. **Initial Setup.** With Ethernet unplugged, spend over 25 seconds entering a Wi-Fi password via CEC. Check cancellation, a wrong password, retry, reboot and reconnection. If the device restarts, distinguish a Kodi crash from an OS reboot using uptime and the journal. Check Phoenix time and sync through diagnostics. Verify Connections is the only network tab, the clock stays hidden and the Home gradient fades in after 15 minutes and wakes cleanly. Repeat with Ethernet.
2. **Fresh household.** Leave folders and Prowlarr unset and the owner's server offline. Link TorBox by phone, verify restart persistence and test manual key entry. Use Search and Home, navigate deep rows and Back, and play a cached movie and exact episode. Record [provider stages](providers.md) separately. On the existing linked profile retest the earlier no-source result after a successful Prowlarr search.
3. **Local and saved titles.** For a previously imported folder, use Settings → Media folders → the folder → Rescan folder with the catalog online. Check posters, grouped shows, ambiguous files, blue import banner and offline episode access. Verify the episode still over its season poster, empty cast layout, fresh Search keyboard and Resume bar. Check watched and downloaded icons together and the overall season and show bars. Use CEC arrows and OK to mark and reset a season from its two header buttons and return to the originating card. Check Watched, the ellipsis and Refresh data with a replaced local file. Finish an episode and verify Continue Watching opens the appropriate season or show when no other resume point remains. Try a large catalog show and record bulk action time. Test USB offline, then disconnect and restore read-only SMB. Check Local Media, Save and Unsave, local priority, fallback time, language, Try another source, Stop, quick replay and resume across files and reboot.
4. **TV and phone.** Check CEC Up and Down at both edges of the OSD, nested settings, Right seek and exit while paused. Verify English and anime defaults, the global subtitle switch and a one-play override. Check HDR to SDR changes, audio fallback and dropped frames. Connect Official Kodi Remote, verify discovery, keyboard, Now Playing and playback, then disable access. Check Back at each Settings level and test reboot and shutdown from the Power button beside Settings.
5. **Upgrade.** Verify saved titles, settings and bookmarks after applying the matching update. Test recovery and rollback. Compare boot, memory and first frame against stock on the same hardware. Measure ranking separately with `--gtest_also_run_disabled_tests --gtest_filter=TestAppliancePlayback.DISABLED_MeasureRankOnly` on a matching native test binary.

## Recorded evidence

- **17 December 2026, private SSH test image.** Built and verified `59bca171986ac69823657d0e251bc6911bf0f59f` with the LibreELEC pin above, online catalog, default discovery and BitSearch evaluation off. `status.sh` reported successful package verification and `sha256sum -c SHA256SUMS.appliance` passed. The flash SHA-256 was `a0a7b57375090ce28d69ab77f05eceb9a35a7ff4dac0c7f4c1725e7f57d401f7` and the update SHA-256 was `635c1a0caecc86248c92dfbdc6c718236361990466e1f6d29c7d9e671f956b40`. Flashed the microSD with `gzip -dc` and `dd conv=fsync`. A direct device read compared with `cmp` matched all 575,668,224 image bytes. Pi boot, SSH login and hardware acceptance remain pending.

- **16 December 2026, smaller appliance build.** Base `6b5c585089b3585c27329b494a2d963fbf8a00c3`, working tree `9956824af4b1aad5f3002f1088dccd4f0a062fd3` before this evidence entry. Removed 33 stock window and dialog registrations, 32 skin XML files and 19 bundled add-on entries. LibreELEC already omitted the version checker. Home no longer schedules Kodi's separate recent music, recent video and totals queries. The appliance still refreshes its shelves on video library changes. Mouse right-click and right-drag are gone. Remote Menu still opens the appliance's Save and watch actions.
- **Desktop measurements.** On Ubuntu 24.04 x86-64, `cmake -S /src -B /build`, `ninja -C /build -j4 kodi-x11 kodi-test` and the [focused test command](#desktop-checks) passed all 28 enabled tests. With the same build options, `strip -o` produced 61,656,144 bytes before and 59,488,752 after. Compared the installed add-ons including packed Estuary, keymaps and manifest with the baseline skin repacked by TexturePacker and the version checker excluded from both. This subset fell from 1,613 to 545 files and from 14,753,792 to 3,911,680 bytes with `mksquashfs "$tree" "$out" -noappend -comp zstd -Xcompression-level 19 -b 1048576`.
- **Desktop behavior.** Used a clean staged install and disposable 1280×720 Xvfb profiles with the loopback driver above. The default scenario, Home, library and recovery first and restart phases, `--catalog`, `--watch-status`, `--remote-settings` and `--smb-folder` passed. XTest button 3 on a Saved movie kept Home focused, `Input.ContextMenu` opened dialog 10106 and button 1 opened details after Back. The network overlay checks and all four synthetic package tests passed.
- **Pi build plan.** The image patch applied to the pinned LibreELEC source. All 24 remaining Kodi patches applied, including the SIGTERM patch with fuzz 2 in `Application.h`. With the Pi target above, `scripts/pkgjson | scripts/genbuildplan.py --show-wants --build image` produced 286 steps before, 258 for the standard image and 260 with test SSH. Matching the removed tasks to `install_pkg` paths in `image/system` and CPU time in `.threads/joblog` from `88915837786f1464b353e10e461629a6148ef15c` accounted for 51.4 MiB of uncompressed files and 4,059 CPU seconds for the standard exclusions, or 42.9 MiB and 1,309 CPU seconds for the test exclusions. These historical costs cannot predict elapsed time or compressed image savings. Measure cold build time, SYSTEM size, boot, idle memory and playback on a new build. Recheck CEC Menu and power, network setup, NAS playback, Bluetooth audio and phone discovery on the Pi.

- **16 December 2026, settings and playback controls.** Tested the working tree based on `29ac8a45b1bb80d88aa3f4fa7bd465d70157379a` with the revised Estuary XML in a disposable copy of the desktop build's add-ons. At 1280×720 under Xvfb, `python3 -B docs/appliance/test_appliance_playback.py "$userdata" --port 19681` passed both `--home-phase first` and `--home-phase restart`. Both `--recovery-phase first` and `--recovery-phase restart` passed on a separate profile. The first phase now opens Audio, Subtitle and Video settings, checks that Close is absent and verifies focus on return. Desktop pointer checks dismissed Playback to Settings, Settings to Home and Audio settings to the OSD menu. Clicking unused space inside Settings kept it open. Back remains the remote dismissal action. A final visual check confirmed that multi-select choices retain a contrasting marker while focused.
- **Network settings.** Applied `patch -p1 --fuzz=0 -d /tmp/ui-net-verify2 < docs/appliance/libreelec-settings-network.patch` to the pinned settings source. `python3 -B docs/appliance/test_network_overlay.py /tmp/ui-net-verify2` passed. The add-on uses Estuary's appliance textures and network row colors. Check Connections, network configuration, focus contrast and CEC Back on a named Pi 5 image and TV. The desktop checks did not render the LibreELEC add-on.

- **16 December 2026, Pi 5 field investigation.** SSH inspection of LibreELEC `12.2.1-field-88915837786f` at `88915837786f1464b353e10e461629a6148ef15c` found unmatched episodes whose release tags were parsed as provider identifiers. The regression tests use synthetic names such as `Series.S01E02.[Bluray-720p].mkv`. No new image was installed. On the next Pi build, run Refresh data once, check grouping and metadata across seasons, then verify CEC Back, focus, icon clarity and lower-screen contrast on the TV.
- **Home, refresh and shutdown.** Product changes at `fbd2d91cb28f66da629ec71917e42644b090d948` and cleanup fixes at `f393937246c323552cc57cba51466add509432f4`. Two earlier desktop runs passed assertions but crashed on exit during remote notification and add-on callback teardown. On Ubuntu 24.04 x86-64 with both changes, `ninja -C /build -j5 kodi-test kodi-x11` and `(cd /build && ./kodi-test --gtest_filter='TestAppliancePlayback.*:TestFile.Read')` passed all 28 enabled tests. Repacked Estuary and reviewed synthetic setup, Home, detail and power previews at 1280×720. The three-button setup preview simulated availability of LibreELEC network settings.
- **Desktop regression runs.** Under Xvfb, `python3 -B docs/appliance/test_appliance_playback.py "$userdata" --port PORT` passed with `--home-phase first` and `--home-phase restart` (19930–19931), `--watch-status` twice (19932–19933), `--remote-settings` (19934), `--smb-folder` (19935), and `--catalog` (19936), all with clean exits. The same driver passed `--account-phase` first, online-restart and local-restart (19937–19939), `--library-phase` first and restart (19940–19941), and baseline playback (19942). Reuse the same disposable profile within each sequence of restart phases.

- **15 December 2026, review and SSH field build.** At `aea6d8cc053301fd71defb382d8b5b38337e9536`, the desktop Ninja targets and focused filter above passed all 25 enabled tests. Xvfb `--watch-status` on port 19852 passed, including rejection of a failed season refresh with a populated cache. Bulk marking now targets only validated IDs. Conflicting indexed and catalog counts suppress affected percentages.
- **Packaging and launch.** At `88915837786f1464b353e10e461629a6148ef15c`, `python3 -B .agents/skills/build-pi-image/scripts/test_verify.py` passed all three tests. In Jammy, LibreELEC’s 4.6.1 host reader also verified the prior `40b3522ab09954824daf52502253d69b4916742b` image and update against the original manifest. Host `sshd -T` with the staged service options and prior Pi configuration confirmed public-key-only authentication. Started private online job `field-8891583-ssh` with the [testing SSH procedure](build-image.md#allow-ssh-for-testing), default discovery and BitSearch evaluation off. Check `.agents/skills/build-pi-image/scripts/status.sh "$HOME/pi-builds/field-8891583-ssh"` for completion and digests. New artifacts and Pi behavior are pending. Verify login after first boot and reboot, running revision, Kodi input and GUI capture, then run the hardware checks above.

- **15 December 2026, watch status and Continue Watching.** Tested base `4dd5dc0859551ab9be23642748f76705aabbd350` with source and fixture tree `d168259f32b2b13fe7169043a024e36436c7d40a` before this handoff entry. On Ubuntu 24.04 x86-64, `ninja -C /build -j5 kodi-test kodi-x11` and `(cd /build && ./kodi-test --gtest_filter='TestAppliancePlayback.*:TestFile.Read')` passed all 24 enabled tests. Under Xvfb at 1280×720, `python3 -B docs/appliance/test_appliance_playback.py "$userdata" --port 19831 --watch-status` passed movie and episode actions, playback after reset inside the quick-replay window, natural EOF, overall progress, all three series card levels, activity ordering, incomplete catalog rejection, offline episode indexing, bulk reset and Saved preservation. The same driver passed `--catalog` on 19832, `--home-phase first` and `--home-phase restart` on 19833, and the baseline without scenario flags on 19834. An earlier Home first phase passed assertions but Kodi aborted during shutdown. Both phases exited cleanly on the fresh-profile rerun.
- **Visual checks at the same revision.** Captured synthetic Xvfb frames in the 19835 watch-status run and inspected both badges on an episode card, the aggregate season bar, the details Resume bar and both watch actions. The fixture exercised arrows, OK, Back and card menus. On Pi 5, verify badge and button readability, TV-remote CEC focus and Back restoration, and the time to validate and mark a large show. No Pi or TV measurement was made in this run.

- **15 December 2026, episode discovery and browsing.** At `145c3f437ab2e451e030bca84a7e2da6f43dbfd7`, `ninja -C /build -j5 kodi-test kodi-x11` and all 21 enabled tests in the desktop filter above passed on Ubuntu 24.04 x86-64. Xvfb catalog on 19711 and Home first/restart on 19713 passed fresh keyboard, Save navigation, season and episode artwork fields, online rescan, ambiguous movie retention, grouped offline episodes, progress and independent reset. Inspected the episode grid and empty-cast details layout with synthetic artwork during development.
- **Playback checks at the same revision.** The baseline on 19712 and `--public-discovery`, `--cached-discovery` and `--prowlarr-playback` on 19714–19716 passed. Synthetic cases recovered exact members after empty ID results and a wrong pack while rejecting ambiguous members. Next check real affected episodes, large folder scan time, image loading and remote focus on the Pi. No Pi image or live account was used.

- **15 December 2026, playback and setup.** At `2b6c6cb1c2a85d91efe68203709f03be4ec252f1`, `ninja -C /build -j5 kodi-test kodi-x11` and all 20 enabled tests in the desktop filter above passed on Ubuntu 24.04 x86-64. Xvfb Home first/restart on 19511 covered the subtitle switch, persistence and merged Playback menu. Catalog on 19540 and language first/restart on 19533 covered English priority, Japanese and Chinese anime, foreign-only and unknown audio, and per-play subtitle changes. Recovery first/restart on 19519 covered OSD boundaries, settings navigation, paused seek, Back and Home exits, replacement, EOF and resume.
- **Upgrade and shutdown.** Library first/restart passed on 19515 and 19517 using `Application.Quit`. The latter profile started with Japanese, Spanish and Ask and saved English, English and Dub. A previous run on 19513 passed playback assertions but aborted during forced teardown. Disable automatic add-on updates in disposable profiles as above to avoid waiting for unrelated downloads at exit.
- **Setup checks.** The pinned LibreELEC network overlay passed `python3 -B docs/appliance/test_network_overlay.py /tmp/oe-check`, including a transient invalid key, a repeated failure and cancellation. Both synthetic image verifier tests passed. With the built-in black mode selected at startup and a one-minute test timeout, Xvfb on 19518 showed the fading Home gradient at idle and returned to Home on input. Check first association and a genuinely wrong password on the Pi, confirm the 15-minute idle delay and test the OSD with CEC. No Pi build or physical network test was performed.

- **14 December 2026, Pi field feedback.** At `15d026118f4d86942943c3dfb612bcee597e745e`, `ninja -C /build -j5 kodi-test kodi-x11` and all 18 enabled tests in the desktop filter above passed on Ubuntu 24.04 x86-64. Xvfb Home first/restart on 19481 passed, including filename IDs, indexed and unmatched files, episode resume and reset while retaining Saved. Catalog on 19482 passed English-original popularity, paging, series Save and numbered episode navigation. Inspected synthetic screens for the gradient, controls, progress and loading indicator.
- **Integration checks during the same change.** The baseline on 19455 and `--public-discovery` on 19454 passed spinner cancellation, exact episode selection and a simulated cache read timeout. `--smb-folder` on 19471 passed nested playback without metadata, offline retention and resume. Both SMB and NFS opened manual entry on empty discovery. The remote fixture on 19462 (stub settings add-on) and 19463 (Settings) passed opt-in, control and revocation. The pinned network overlay and both synthetic image verifier tests above passed.
- **Next checks.** Try a large real share after Rescan folder, a live NFS export and the previously failing episodes on the owner's Pi. Confirm the idle refresh across six hours, CEC navigation and screensaver timing. No Pi image or live TorBox account was used for these desktop runs.

- **13 December 2026, Saved and Local Media.** At `afdf99473e6b3f9feae5a2ea9458a6fcd92029af`, `ninja -C /build -j5 kodi-x11 kodi-test` and all 17 enabled focused tests passed on Ubuntu 24.04 x86-64. The Xvfb Home commands above on port 19433 passed both phases, including Initial Setup, indexed movies and episodes, See more, folder removal and resume from Saved after re-adding a folder. The catalog run on 19432 passed Popular before Trending, Save and Unsave, paging and episode checks. Both synthetic image verifier tests passed. The LibreELEC patch applied to the pin above and a BusyBox check covered fresh and existing NTP settings. Next verify time sync, clock display and navigation on a new Pi image.

- **13 December 2026, desktop.** The changes committed as `5d3cf0f4e2f3d55d50f358167eef270059cbbbe8` passed all 17 enabled focused tests on Ubuntu 24.04 x86-64 under Xvfb. Home first/restart on port 19333, catalog on 19332 and the network overlay passed. With DBussy `691a8a8a1914416b7ea1545fb931d74f2e381f09` under `dbus-run-session`, a synthetic 27-second Connect completed in 27.005 seconds after previously timing out.
- **13 December 2026, private online image.** Built `dbf478e305bc5e1cc94b1163258343bcbda749cc` with the LibreELEC pin above and default discovery. Verification and `sha256sum -c SHA256SUMS.appliance` passed. Flash SHA-256 was `b438d0a33645b3083c9221d463630df5831e4ab4dbc1da8e2a2ddc0c1c6e5397` and update SHA-256 was `7b99727244a248b525dc2df2c2cee8b8904921bd5fc59c57304b5a90a434cfee`. The entire 575,668,224-byte card image matched on readback.
- **12 December 2026, desktop.** The worktree based on `6df46b2a74a84e3da4612a222ec2871c8a29ba69` passed the focused tests and baseline, Home, catalog, library, account, remote and three discovery scenarios. One forced teardown aborted in add-on callback cleanup. The library restart rerun passed.
- **21 November 2026, desktop baseline.** At `15bfac9b152c55d5e0ec5af431ded9a0737fc873` the rank-only p95 for 200 parsed records was 6.94, 4.48 and 3.71 ms across three runs on an Intel Core i7-8565U. Single first-frame observations were 0.570 s local and 0.597 s loopback remote. A silent share took 10.222 s to discovery with a 5 s Samba timeout. Pi timings remain unmeasured.
