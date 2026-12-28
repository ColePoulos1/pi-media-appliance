---
name: release-pi-update
description: Publish a Coldi release for Raspberry Pi 3B, 3B+, Pi 5 or both, enroll or revoke a Pi, count recipients, resume distribution or stop a target’s rollout.
---

Use the Linux Funnel host and builder. From the repository root set

```sh
ota=.agents/skills/release-pi-update/scripts/release.py
runner=.agents/skills/release-pi-update/scripts/pipeline.py
```

Read [distribution notes](../../../docs/appliance/updates.md) for bootstrap, access and recovery. Limit actions to the request. Pi 3, 3B and 3B+ mean `pi3`. Pi 5 means `pi5`. Ask which target if a release request omits it, even when it names a version. For other operations use a target clearly identified by the request or active conversation. Ask before changing an ambiguous rollout.

## Publish

Inspect `python3 -B "$runner" status` first. For an authorized release use one command, for example

```sh
python3 -B "$runner" start --version 0.2.0 --target pi3
python3 -B "$runner" start --version 0.2.0 --target pi5
python3 -B "$runner" start --version 0.2.0 --target both
```

Omit `--version` for automatic numbering. Add `--channel testing` for a trial. Stable publication selects both channels on the requested target. The first version is 0.2.0. A new source revision gets the next global patch. Existing versions pin their recorded source commit. The GitHub titles and tags include the target, such as `0.2.0-pi3`. Earlier unsuffixed releases have no effect.

The runner uses a detached worktree, the [build skill](../build-pi-image/SKILL.md) scripts and the builder's existing TMDb file. Preserve local edits. Never publish offline, evaluation or SSH jobs. Only source metadata and checksums go to GitHub. Report the selected revision and check status again to confirm background preflight passed before reporting a build in progress. A combined request runs sequentially and records separate progress for each board. Confirm each requested tag, release link, channels, deadline and counts with `python3 -B "$ota" status` and the runner journal. For promotion verify the testing revision then use `python3 -B "$ota" promote --target pi3` or substitute `pi5`.

## Count or stop

- For “How many Pi 3s got the update?” run `python3 -B "$ota" status --target pi3`. Omit the target to report both separately. Report full and resumed request counts, distinct recipients, verified devices and installed devices for each relevant release. Never add the device counts together. Writes can finish before delivery and receipts can be missed after shutdown.
- For “Stop distributing the Pi 3 update” run `python3 -B "$ota" stop --target pi3`. Use the same command with the active target for “that's all” in an unambiguous rollout. Confirm Stopped and give final counts. Leave the other window and shared Funnel alone. Stopping cannot recall downloaded files.
- To serve the same release again use `python3 -B "$ota" start --target pi3` or substitute `pi5`. The default is 48 hours. Use `--hours 24` for one day. An active window retains its deadline on start. For an explicitly requested operation on both distributions, run the corresponding OTA command once per target.

## Recovery and enrollment

For hourly checks leave idle, healthy and completed jobs alone. For a blocked or interrupted request follow [recovery](../../../docs/appliance/updates.md#unattended-releases). Inspect the failure privately and fix the cause before `python3 -B "$runner" resume FULL_REVISION`. This skips completed targets. Never change the revision, version or audience, bypass a pin or restart a finished rollout. Report unresolved issues once. If the agent cannot run, the local service continues independently.

For requested enrollment run `python3 -B "$ota" enroll LABEL --target pi3` or substitute `pi5`. Add `--channel testing` for a test Pi. Transfer the file privately per the notes. Use `python3 -B "$ota" revoke LABEL` only for requested revocation. The 0.2.0 baseline needs a fresh flash and enrollment for each device.

When asked to flash a card, follow [Finish a fresh flash](../../../docs/appliance/updates.md#finish-a-fresh-flash) on the release host. Run `finish-flash.sh JOB_DIR WHOLE_DISK` after writing the verified image. This defaults to stable OTA enrollment with a unique label. Use `--no-ota` for an explicit opt-out. Building or publishing alone never enrolls a card.
