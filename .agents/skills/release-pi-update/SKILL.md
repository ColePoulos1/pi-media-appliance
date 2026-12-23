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

1. Check `python3 "$ota" preflight`, the clean appliance branch and `git pull --ff-only origin appliance`. Use the pushed tip. If no devices are enrolled, explain one-time provisioning before distribution. Never print credentials or private URLs.
2. Follow the [build-pi-image skill](../build-pi-image/SKILL.md) through successful verification. Use a normal online job at `$HOME/pi-builds/release-$(git rev-parse --short=12 HEAD)` and the existing `$HOME/.config/appliance/tmdb-credential` when present. Reuse a matching verified job or resume an interrupted one. Never publish test SSH, evaluation or offline jobs.
3. Run `python3 "$ota" publish "$job"` for an explicit send to everyone. Use `--channel testing` for a requested trial. To roll that tested release out to everyone run `python3 "$ota" promote`. Check status first and confirm the testing release matches the requested revision. Publishing creates a public GitHub tag and release with checksums only. The helper starts at `0.1.0` and increments the patch number for new releases. Retries and promotion keep the same version. Never upload image files or private build evidence to GitHub.
4. Confirm the helper reports Serving and the intended channel and release. Return the release link, version, service deadline and counts, then end the agent turn. The transient user service stays up independently. Do not monitor the distribution window unless asked.
5. On failure inspect status and the GitHub release before retrying. Resolve any conflicting tag or checksum mismatch without overwriting an existing release. If publication succeeded and only startup failed, fix the route or user service and use `start`.

For requested device enrollment run `python3 "$ota" enroll LABEL` (add `--channel testing` for a test Pi). Transfer the resulting file privately per the notes. Use `python3 "$ota" revoke LABEL` only for requested revocation.
