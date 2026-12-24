---
name: release-pi-update
description: Make a GitHub release and send out a Pi appliance update, enroll or revoke a Pi, report how many devices got an update, resume distribution, or stop the temporary update service (including “that's all” in an active distribution conversation).
---

Use the Linux Funnel host. From the repo root set `ota=.agents/skills/release-pi-update/scripts/release.py`. Read [distribution notes](../../../docs/appliance/updates.md) for bootstrap, access or recovery. Limit actions to the requested operation.

## Count or stop

- “How many got it?” Run `python3 "$ota" status` even after shutdown. Report the current release's full and resumed request counts, distinct recipients, verified devices and devices reporting the installed revision. Never add the device counts together. Server writes can finish before the Pi receives the data. Missing receipts are possible after shutdown.
- “Stop” or “that's all” in the context of this rollout runs `python3 "$ota" stop`. Confirm Stopped and give final counts. Preserve historical data and the shared Funnel. This does not recall files already downloaded.
- To serve the same release again use `python3 "$ota" start`. The default window is 48 hours. Use `--hours 24` for one day. An active service retains its original deadline.

## Make a release and send out the update

Use `runner=.agents/skills/release-pi-update/scripts/pipeline.py` on the builder. Inspect `python3 -B "$runner" status` first. For an authorized new release run `python3 -B "$runner" start --version X.Y.Z` with the requested version. Omit the version for automatic numbering. Use `--channel testing` for a trial. The default publishes to everyone. Report the selected revision, check status again and confirm background preflight passed before reporting a build in progress. No separate wait script is needed.

The runner fetches the pushed appliance tip into an isolated worktree. Preserve local edits. It uses the [build skill](../build-pi-image/SKILL.md) scripts and the builder's existing TMDb file. Never publish offline, evaluation or SSH jobs. Only checksums and metadata go to GitHub. Confirm Serving, channels, release link, deadline and counts with `python3 "$ota" status` after completion. For promotion verify the testing revision then use `python3 "$ota" promote`.

For hourly checks leave idle, healthy and completed jobs alone. For a blocked or interrupted request, follow [recovery](../../../docs/appliance/updates.md#unattended-releases). Inspect the failure privately and correct the cause before `python3 -B "$runner" resume FULL_REVISION`. Never change the requested revision, version or audience, bypass a pin or restart a finished rollout. Report unresolved issues once. If the agent cannot run, the local service continues independently.

For requested device enrollment run `python3 "$ota" enroll LABEL` (add `--channel testing` for a test Pi). Transfer the resulting file privately per the notes. Use `python3 "$ota" revoke LABEL` only for requested revocation.
