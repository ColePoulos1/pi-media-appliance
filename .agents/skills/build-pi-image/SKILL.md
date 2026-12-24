---
name: build-pi-image
description: Build, resume, or check a private Pi 5 media appliance LibreELEC flash image and matching update on local Linux or a Linux builder over SSH. Optionally enable key-only SSH on the Pi for testing.
---

Use the [image build notes](../../../docs/appliance/build-image.md) and the scripts beside this file. Use the established local Linux builder when available. Ask which machine to use if there is no established builder or the choice is ambiguous. Accept a local Linux host, or the SSH user and IP/hostname of their builder. Run the same scripts **on that machine**, in a clean checkout of the requested appliance fork commit. Report that commit before launch.

For a normal private image, obtain the **path on the builder** to the project’s plain TMDB credential file. Keep it outside Git and keep its contents out of chat and logs. The start script verifies catalog access before compiling. Offer the credential-free mode only for an explicitly requested offline image. Clarify BitSearch evaluation only if the build is intended to evaluate that release provider. Never bake a viewer’s TorBox key into either artifact.

For “allow SSH for testing” or equivalent, follow [Allow SSH for testing](../../../docs/appliance/build-image.md#allow-ssh-for-testing). Generate or reuse the testing machine’s dedicated Ed25519 key and append `--test-ssh PUBLIC_KEY` to start. Keep the private key and Pi address on the testing machine. Confirm the job fingerprint matches. This enables root SSH in both artifacts without flash-time edits. Omit the flag by default. After the user confirms boot, verify the running revision before testing or capturing private screenshots.

Run the documented preflight on the selected host. Use a new private job directory and `scripts/build.sh start`. Reconnect to an existing job using `scripts/status.sh`. The container owns the long-running build and its exit status. If asked only to start it, return the exact SSH/local status command and artifact location. If asked to follow through, use the status script until verification or a failure. For an archive failure inspect `LibreELEC/archive-history.log` and the matching package log privately. See [download recovery](../../../docs/appliance/build-image.md#download-recovery). Allow bounded retries to finish. Only supply replacements with the original pinned SHA-256. Resume standalone jobs with `scripts/build.sh resume JOB_DIR`. For a managed release use the [release runner](../release-pi-update/SKILL.md) so publication remains attached.

Report the matching image, update and their verified checksums. Record the build revision, mode, provider evaluation switch and remaining Pi acceptance in the handoff. Flashing a card is a separate operation.
