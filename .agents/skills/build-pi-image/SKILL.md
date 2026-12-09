---
name: build-pi-image
description: Build, resume, or check a private Pi 5 media appliance LibreELEC flash image and matching update on local Linux or a Linux builder over SSH.
---

Use the [image build notes](../../../docs/appliance/build-image.md) and the scripts beside this file. Ask which Linux machine should run the build if the user has not chosen one. Accept a local Linux host, or the SSH user and IP/hostname of their builder. Run the same scripts **on that machine**, in a clean checkout of the requested appliance fork commit. Report that commit before launch.

For a normal private image, obtain the **path on the builder** to the project’s plain TMDB credential file. Keep it outside Git and keep its contents out of chat and logs. The start script verifies catalog access before compiling. Offer the credential-free mode only for an explicitly requested offline image. Clarify BitSearch evaluation only if the build is intended to evaluate that release provider. Never bake a viewer’s TorBox key into either artifact.

Run the documented preflight on the selected host. Use a new private job directory and `scripts/build.sh start`. Reconnect to an existing job using `scripts/status.sh`. The container owns the long-running build and its exit status. If asked only to start it, return the exact SSH/local status command and artifact location. If asked to follow through, use the status script until verification or a failure. For recoverable failures, inspect the durable log, fix the dependency and run `scripts/build.sh resume` in the same job directory.

Report the matching image, update and their verified checksums. Record the build revision, mode, provider evaluation switch and remaining Pi acceptance in the handoff. Flashing a card is a separate operation.
