# Pi 5 release requirements

A viewer should be able to flash a microSD card, connect a Pi 5 to a TV and start a movie or episode using only the TV remote. The appliance supports a personal TorBox account, local media or both. See the [handoff](handoff.md) for what has been verified.

## Viewer experience

- **Initial Setup** detects Ethernet or offers Wi-Fi with an on-screen keyboard. Offer TorBox phone authorization by QR and code, manual key entry and local-only use. Official Kodi Remote setup is optional. Default to Phoenix time and Google time servers. Preserve user overrides. Show Connections only in network settings and omit the clock. Default to a slowly fading Home gradient screensaver after 15 minutes without pause dimming.
- **Home** provides Search and Settings. Show Saved, Continue Watching, Popular movies, Popular TV shows, Local Media, Trending, genre and top-rated rows. Hide empty personal rows. Local Media shows indexed copies and unmatched videos from configured folders. Continue Watching shows individual movie or episode progress with a reset action in details. Limit Popular movies to English originals and refresh catalog rows every six hours on Home. Give Save and Unsave a bookmark icon. Preserve previously saved titles on upgrade.
- **Navigation** uses Estuary with visible focus. Support arrows, OK and Back through setup, search, poster rows, grids, seasons, episodes, details and playback controls. Support inbound HDMI-CEC remote input.
- **Search** works before any folder is configured. Show local matches while TMDb loads and mark indexed copies. Distinguish missing configuration, catalog failure and empty results. Keep local files available offline.
- **Media folders** support local storage, NFS and read-only SMB shares with credentials. Scan asynchronously, persist the index and prefer explicit IDs and NFO metadata over filenames. Merge confident movie and episode matches by provider and ID. Allow correction of unmatched files. Retain entries and history while a NAS sleeps.
- **Play and Resume** use the same [selection rules](stream-selection.md) from Search, Saved, Continue Watching and iOS. Try eligible local copies first. Combine and deduplicate built-in and optional Prowlarr results for remote playback. Resolve only confirmed files with TorBox. Keep saved titles and resume points per viewer across file changes and temporary link expiry.
- **Playback** preserves Kodi hardware decoding, refresh-rate matching, supported HDR and multichannel audio, stereo fallback and track controls. Recheck capabilities when the HDMI chain changes. Leaving fullscreen stops even paused video. Up and Down open the OSD. Up above the progress bar, Down below the controls and Back dismiss it. Nested settings keep their own navigation. Right on the progress bar uses the fullscreen seek step.
- **Settings** includes Power Options for shutdown and reboot, network, account, media folders, Always enable subtitles and a single Playback menu for anime language, source quality, device limits, data limits and Prowlarr. Keep Balanced, High Quality and Data Saver profiles.
- **Official Kodi Remote** uses opt-in, password-free HTTP on a trusted household LAN. Show address and ports. Support discovery, text entry, Now Playing and playback control. Disabling access must revoke LAN control.

## Release checks

- Verify [provider coverage](providers.md) with the owner's server offline and Prowlarr unset. A viewer needs no TMDb developer registration.
- Compare image and installed sizes, cold boot, idle and playback memory, CPU, dropped frames and local and remote startup times with stock LibreELEC on the same Pi and card. The proposed ranking target is p95 below 50 ms for 200 parsed candidates.
- Ship a versioned flash image and matching update through a project-controlled channel. Verify settings and library preservation, failed-update recovery and rollback with compatible data.
- Check branding, [Kodi distribution policy](https://kodi.wiki/view/Official:Distribution_Policy), source obligations, notices and attribution. Use Fen Light+ as a behavior reference only.
