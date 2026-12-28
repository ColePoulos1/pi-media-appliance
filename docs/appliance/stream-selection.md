# Automatic media source selection

When the viewer presses **Play** on a movie or episode, the player chooses a suitable file and starts playback. A playable copy already downloaded to a configured media directory comes first. Otherwise, the player ranks candidates from the configured scrapers and providers, tries the best one, and advances through the list when a candidate fails. The viewer can also request another source without choosing from a list of release names.

## Candidate sources and priority

| Priority | Candidate source | Required behavior |
| --- | --- | --- |
| 1 | Downloaded media in a configured directory or library, including a mounted share | Try every eligible, distinct downloaded copy before remote candidates. A matching and playable downloaded file wins even when a remote release scores higher or is marked as a preferred provider. A confirmed audio mismatch can trigger a search for a preferred track as described below. Start it without waiting for remote search or resolution. |
| 2 | Remote sources from configured integrations | Combine results from The RarBg, BitSearch and optional Prowlarr. Use TorBox to check availability and resolve a confirmed file to a playable URL. A remote cloud copy still belongs in this tier. |

**Local-first is an ordering rule, independent of the ranker's weights.** Match the exact movie or episode. A missing, unreadable, corrupt, incompatible, or explicitly skipped local file leaves the next eligible local copy at the head of the queue. If the local tier is exhausted, continue with remote sources. Device exclusions still apply to local files. Track preferences guide ranking without excluding a playable fallback. Streaming size and internet bandwidth limits are for remote playback. When several local files qualify, use the viewer's format and track preferences to order them.

## Candidate data and eligibility

Adapters should supply only what they can establish. Keep unknown values explicit and preserve where the data came from.

| Field | What to capture |
| --- | --- |
| Media match | Movie or series ID, season and episode as appropriate, and runtime with known units. Evidence of a wrong episode excludes the candidate. |
| File identity | Stable local library ID or canonical path. For a torrent, prefer its hash plus the selected file path or a file ID scoped to the torrent. Keep separate resolver routes associated with that identity. A signed playback URL is temporary. |
| Size | Exact selected-file bytes when available. Otherwise identify the size as a provider estimate, an aggregate pack total, or unknown. Keep source units at ingestion and convert once. |
| Quality | Resolution, codec, source such as WEB-DL, Blu-ray encode or remux, HDR format, and relevant flags such as 3D. |
| Tracks | Audio and subtitle languages, including whether they are filename hints or verified tracks. Distinguish forced-only subtitles from full dialogue. |
| Availability | Local readability or known remote availability, plus the provider and any known reason it cannot play. |

Apply explicit exclusions before ranking. Default to excluding known 3D releases. Honor device and display capabilities, viewer-set resolution or codec exclusions, applicable size or bandwidth caps, and files already rejected in this playback attempt. Use a viewer override when capability detection is inconclusive. User preferences for resolution, source, provider, or format can guide sorting within the eligible tier. A score or automatic rescrape cannot override eligibility rules.

## Hardware limits from 0.2.0

The read-only system file `/usr/share/kodi/system/appliance-target` selects the board profile. Pi 5 keeps display-aware 4K and HDR selection. Desktop development without a board identity has no Pi restrictions. A viewer can narrow the selection on a Pi 3B or 3B+ but restoring a Pi 5 profile cannot enable a format outside these limits.

| Pi 3 evidence | Automatic behavior |
| --- | --- |
| H.264 / AVC, 8-bit SDR | Prefer 1080p up to 30 fps, then 720p and SD when otherwise comparable. Keep the three quality profiles and track preferences. |
| Width over 1920, height over 1080, or more than 30 fps above the 1280×720 class | Skip. Check both dimensions so a cropped film still counts. |
| HEVC, AV1, VP9, another known non-AVC codec, Hi10P, greater than eight bits, HDR including HDR10+, Dolby Vision or HLG | Skip regardless of saved settings. |
| Unknown codec or resolution | Try after known formats in the same tier. Check the actual stream when it opens. |

Apply the same exclusions to local files, confirmed torrent members, previous successes and cache proposals. Prefer the selected member's tags over pack hints. Local copies still precede remote files. Do not add a fixed bandwidth cap. Online trailers on Pi 3 require AVC and use the same video limits.

At AV start compare the selected demux stream with the board limits before accepting it, recording a working file or writing watch state. A confirmed mismatch uses the existing retry budget and proceeds to the next distinct file without refreshing a link to the same member. Preserve the title bookmark and pick number. If the board limits leave no compatible source, explain the Pi 3 format requirement. Ordinary Kodi items and a viewer's explicit file choice remain outside automatic board filtering.

The desktop `--pi3-playback` scenario in [the loopback driver](test_appliance_playback.py) requires a disposable install with the system target file containing `pi3`, a fresh profile and FFmpeg with 8-bit and 10-bit libx264. Check a mislabeled MPEG-4 video, a Hi10P video, two AVC fallbacks and a changed file at the last working path. The desktop scenario tests routing, retry and resume. Verify hardware decoding and sustained playback on the original Pi 3B separately.

## Rank eligible remote candidates

**Selected-file size per minute is the primary quality signal among comparable remote releases.** Compute decimal MB/min as file bytes divided by 1,000,000 and by runtime in minutes. Use format and content context to interpret the number. A season pack's total size is never the episode's file size. Use exact episode bytes if the provider has them, a labeled estimate with reduced weight if justified, or an unknown size if neither is available. Missing size alone need not exclude a candidate unless the viewer sets that rule.

| Profile | Expected behavior |
| --- | --- |
| **Balanced** | Default. Favor a sensible size range for the title, with diminishing returns once a file is large enough. |
| **High Quality** | Penalize implausibly small encodes more strongly. Favor larger files when the expected quality benefit is meaningful and the device and connection support playback. |
| **Data Saver** | Favor the smallest credible encode that clears a quality floor. Penalize excess size more strongly. |

Adjust the preferred size range for runtime, resolution, source, codec, and content. A short, low-motion animated episode often needs less data. An older film may still warrant a large encode, particularly if the restoration preserves grain or fine detail. Age and animation are context signals. Prefer Blu-ray over a comparable WEB-DL and favor HDR when the display and player support the format. A good WEB-DL can beat a severely undersized Blu-ray encode. File size includes audio tracks and other overhead, so cap the scoring benefit of larger files.

Start with deterministic, hand-tuned weights over a few bounded features. Score all candidates locally with lightweight arithmetic, parse each candidate once, and resolve URLs only as they are tried. Use saved sort preferences and stable file identity to break ties. Profiles supply the initial defaults and preserve explicit user filters. Exact numeric bands will be calibrated with real candidates. The TRaSH Guides' source- and resolution-specific size definitions and profiles are useful starting references for that calibration. [Radarr size definitions](https://trash-guides.info/Radarr/Radarr-Quality-Settings-File-Size/) · [Sonarr size definitions](https://trash-guides.info/Sonarr/Sonarr-Quality-Settings-File-Size/) · [Radarr profiles](https://trash-guides.info/Radarr/radarr-setup-quality-profiles/) · [Sonarr profiles](https://trash-guides.info/Sonarr/sonarr-setup-quality-profiles/)

## Language and subtitle preferences

- Prefer English audio and English subtitles for movies and episodes. Do not prompt for a language or use old per-title answers. Prefer verified track matches and keep playable fallbacks when preferred tracks are missing.
- Before accepting an automatic source, check the actual selected audio. If it has a confirmed language other than the preferred one, try the next distinct file, local copies first. Keep a playable fallback, favoring full English subtitles. Reserve one opening and ten seconds of the existing retry budget for that fallback. Do not treat untagged audio as a mismatch, save a bookmark for a rejected preview, or override an explicit manual file choice.
- Treat animated films and series as anime when their original language is Japanese or Chinese or they have TMDb’s explicit anime keyword. Identified anime, including films, defaults to **Prefer Dub** for English audio. **Prefer Sub** favors original Japanese or Chinese audio with English subtitles.
- **Always Enable Subtitles** in Settings starts off. When off, enable subtitles automatically only when the selected audio stream has a confirmed non-English language. Neither an unknown language nor the catalog's original language is sufficient. Prefer full English dialogue over forced-only subtitles.
- The OSD subtitle switch changes only the current play. Reapply the main preference on the next play.

## Playback, retry, and resume

| Event | Expected behavior |
| --- | --- |
| First Play | Check the local tier first. If no eligible local file starts, discover or reuse remote candidates, rank them, and resolve one at a time. |
| File open, link resolution, or playback startup fails | Advance automatically. A temporary provider failure applies to the affected route or provider. A dead route can still have a working alternate for the same file. |
| Playback fails midstream | Retain the bookmark and try the next eligible source. Cap attempts and time spent retrying, including any fresh search. |
| Viewer selects **Try Another Source** | Keep the bookmark, skip all known routes to the current file for this attempt, and play the next distinct file. Local alternatives still precede remote ones. Advance the displayed pick once per request, regardless of automatic failures. |
| Viewer presses **Stop** or leaves the player | Stop immediately. Preserve normal title bookmarks and never skip a file because playback stopped. |
| Viewer plays the same title again, even immediately | Start at 1st Pick. Honor the requested start or resume position. Use the last working eligible file first within its tier, subject to any changed settings. An eligible downloaded copy still precedes a previously used remote source. |
| Candidates exhausted | Show a concise reason and offer an intentional retry or manual source choice. End automatic retries. Show skipped files again for manual selection and reset skips and the pick number on explicit Retry, retaining the title bookmark, eligibility filters and route cooldowns. Offer [explicit TorBox caching](providers.md#retrieval-and-caching) for eligible misses. Verify and rank the completed file before playing it. |

Keep attempt state per viewer and title or episode. Tie player callbacks to the attempt that started them so a stale error or repeated click cannot advance a newer queue. Keep transient failures on a short cooldown and scope viewer skips to the current playback attempt.

## Acceptance examples

| Scenario | Expected result |
| --- | --- |
| Working downloaded copy and a higher-scoring remote HDR release | The downloaded copy starts immediately. |
| The downloaded copy is missing or fails to play | The next eligible downloaded copy is tried. With none left, the best eligible remote source is tried. |
| A 120-minute feature has a 1.2 GB Blu-ray encode and a 7.2 GB WEB-DL with equivalent codec, resolution, and tracks | Balanced and High Quality choose the more credible 60 MB/min WEB-DL over the 10 MB/min Blu-ray encode. At comparable sizes, favor Blu-ray. |
| A 22-minute low-motion animated episode has competent 0.55 GB and 2.2 GB encodes | Data Saver chooses 0.55 GB. Balanced gives little benefit to the extra size when other quality signals are comparable. |
| A 45-minute episode is 1.8 GB inside a 40 GB pack | Score 40 MB/min using the individual file. If only the pack total is known, mark the episode size uncertain. |
| Dual-audio anime with Prefer Sub and Always Enable Subtitles off | Start with original Japanese or Chinese audio and full English subtitles. Switching subtitles off in the OSD does not change the next episode. |
| A file is listed by two scrapers and the viewer skips it | Both entries are treated as the same file. The next distinct eligible file plays. |
| The viewer stops, clicks the same title shortly afterward, and later comes back to continue | Stop leaves playback stopped. Both plays use normal local-first priority and honor the requested start or resume position. |

See the [engineering handoff](handoff.md) for test commands and hardware checks.
