# Working on Coldi

Start with the [engineering handoff](docs/appliance/handoff.md) for source paths, pins, tests and current evidence. Check the relevant [product requirements](docs/appliance/requirements.md) and [playback contract](docs/appliance/stream-selection.md) before editing.

- Share one native C++ application and fixed Kodi GUI across the LibreELEC Pi 3B/3B+ and Pi 5 images. Reuse LibreELEC board packages and Kodi input, playback, rendering, audio, library and remote interfaces. CEC support covers TV remote input.
- Trace callers before editing. Only remove an internal dependency after identifying its callers and measuring the benefit. Keep ordinary Kodi file playback working. Apply automatic selection only to appliance titles, consistently across TV, Saved, Continue Watching, episode and iOS entry points.
- Kodi posts a stopped event after an error. Distinguish Stop, completion, cancellation and failure. Reject stale callbacks. Keep bookmarks on titles and treat signed URLs as transient.
- Preserve selection rules when tuning. Use deterministic movie and episode fixtures and the smallest relevant test target. Measure Pi behavior on a named OS build, TV and board.
- Keep credentials, private endpoints, signed URLs, magnets, source captures, watch history, personal screenshots and Kodi userdata out of Git. Store viewer accounts on their Pi. Commit only publishable synthetic fixtures. Preserve Kodi licensing and notices. Verify reuse rights for third-party code and artwork.
- For images use the [build skill](.agents/skills/build-pi-image/SKILL.md) and [build notes](docs/appliance/build-image.md). For card writes follow the [flash procedure](docs/appliance/updates.md#finish-a-fresh-flash) through verification, expansion and stable enrollment unless the user opts out of enrollment. Never pre-create `/storage/.config` on unexpanded media.
- For releases, delivery counts and ending rollouts use the [release skill](.agents/skills/release-pi-update/SKILL.md).
- At milestones, update the handoff with the exact revision, commands or hardware run, result and next open question. Label proposed budgets and unmeasured behavior. Keep agent instructions here or next to the code they govern.
- When finishing a requested commit and push, stop the `pi-field-desktop` container if running.
