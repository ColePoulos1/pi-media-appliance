#!/usr/bin/env python3
"""One durable release request per builder. Only an explicit start selects a revision."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

import release
import versions

BASE = Path.home() / "pi-builds"
STATE = BASE / "release-state-v2.json"
UNIT = "pi-appliance-release.service"
BUILD = Path(".agents/skills/build-pi-image/scripts")
OTA = Path(__file__).with_name("release.py").resolve()


def save(request, phase):
    target = request["target"]
    request["targets"][target]["phase"] = phase
    overall = "pending" if phase == "complete" and not complete(request) else phase
    request.update(phase=overall, updated=int(time.time()))
    temp = STATE.with_suffix(".tmp")
    temp.write_text(json.dumps(request) + "\n")
    temp.replace(STATE)
    print(phase, target, request["version"], request["revision"], flush=True)


def current():
    return json.loads(STATE.read_text()) if STATE.exists() else None


def job_path(request):
    return BASE / f"release-{request['target']}-{request['revision'][:12]}"


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def preflight(request):
    for name in ("gh", "docker", "git", "openssl", "systemd-run", "tailscale"):
        release.require(shutil.which(name), f"Missing {name} in service PATH")
    run(sys.executable, "-B", OTA, "preflight")
    versions.check_version(request["revision"], request["version"], request["target"])


def build(request):
    job = job_path(request)
    rev = request["revision"]
    checkout = BASE / ("checkout-" + rev[:12])
    if not checkout.exists():
        run("git", "-C", release.REPO, "worktree", "add", "--detach", checkout, rev)
    release.require(release.run("git", "-C", checkout, "rev-parse", "HEAD") == rev and
                    not release.run("git", "-C", checkout, "status", "--porcelain"),
                    "Checkout changed, inspect before resuming")
    script = checkout / BUILD / "build.sh"
    if job.exists():
        for path, field in (("revision", "revision"), ("target", "target"),
                            ("tools/update-version", "version")):
            if not (job / path).exists() and not (job / "prepared").exists():
                continue
            release.require((job / path).read_text().strip() == request[field],
                            f"Different job {field}")
        # An interrupted fetch or patch has no resumable build yet. Preserve the
        # partial checkout, and never displace a launcher still preparing it.
        if not (job / "prepared").exists():
            with (job / "launch.lock").open("a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                if not (job / "prepared").exists():
                    job.rename(job.with_name(f"{job.name}-incomplete-{time.time_ns()}"))
    if job.exists():
        name = (job / "container-name").read_text().strip()
        state = subprocess.run(["docker", "inspect", "-f",
                                "{{.State.Status}} {{.State.ExitCode}}", name],
                               text=True, capture_output=True)
        if state.stdout.strip() not in ("running 0", "exited 0"):
            run(script, "resume", job)
    else:
        run(script, "start", job, "--target", request["target"], "--version", request["version"],
            "--tmdb-file", Path.home() / ".config/appliance/tmdb-credential",
            env=dict(os.environ, APPLIANCE_SOURCE_CHECKOUT=str(checkout)))
    name = (job / "container-name").read_text().strip()
    result = release.run("docker", "wait", name)
    run(release.REPO / BUILD / "status.sh", job)
    release.require(result == "0", f"Build exited {result}")
    run("sha256sum", "-c", "SHA256SUMS.appliance", cwd=job / "LibreELEC/target")


def execute(request):
    for target, progress in request["targets"].items():
        if progress["phase"] == "complete":
            continue
        request["target"] = target
        phase = "preflight"
        try:
            save(request, phase)
            preflight(request)
            if not progress.get("built"):
                phase = "building"
                save(request, phase)
                build(request)
                progress["built"] = True
            phase = "publishing"
            save(request, phase)
            run(sys.executable, "-B", OTA, "publish", job_path(request), "--target", target,
                "--version", request["version"], "--channel", request["channel"],
                "--hours", str(request["hours"]))
            save(request, "complete")
        except (Exception, SystemExit):
            save(request, "blocked-" + phase)
            raise


def complete(request):
    return all(progress["phase"] == "complete" for progress in request["targets"].values())


def launch(request):
    # Pass only executable lookup paths. gh uses the builder's existing login.
    run("systemd-run", "--user", "--collect", "--unit", UNIT, "--property=Type=exec",
        "--property=UMask=0077", "--setenv=PATH=" + os.environ["PATH"],
        sys.executable, "-B", Path(__file__).resolve(), "_run", json.dumps(request))


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="action", required=True)
    start = commands.add_parser("start")
    start.add_argument("--target", choices=(*release.TARGETS, "both"), required=True)
    start.add_argument("--version")
    start.add_argument("--channel", choices=("stable", "testing"), default="stable")
    start.add_argument("--hours", type=int, choices=range(1, 49), default=48)
    commands.add_parser("status")
    commands.add_parser("resume").add_argument("revision")
    commands.add_parser("_run").add_argument("request")
    args = parser.parse_args()
    if args.action == "_run":
        return execute(json.loads(args.request))
    previous = current()
    if args.action == "status":
        if not previous:
            print("No managed release")
            return
        print(json.dumps(previous))
        if not complete(previous):
            subprocess.run(["systemctl", "--user", "is-active", UNIT])
            job = job_path(previous)
            if (job / "container-name").exists():
                subprocess.run([release.REPO / BUILD / "status.sh", job])
            print("Inspect with journalctl --user -u", UNIT, "-n 40")
        return
    if args.action == "resume":
        release.require(previous and previous["revision"] == args.revision and
                        not complete(previous), "No matching unfinished request")
        return launch(previous)
    BASE.mkdir(mode=0o700, exist_ok=True)
    release.require(not previous or complete(previous) or
                    previous["phase"].startswith("blocked-"), "Resume the unfinished request")
    release.run("git", "fetch", "origin", "refs/heads/appliance")
    tip = release.run("git", "rev-parse", "FETCH_HEAD")
    targets = list(release.TARGETS) if args.target == "both" else [args.target]
    version, revision, _ = versions.select(tip, args.version, targets)
    if revision != tip:
        release.run("git", "fetch", "origin", revision)
    print("Selected", revision, version, targets, args.channel, flush=True)
    launch(dict(revision=revision, version=version, channel=args.channel,
                targets={target: {"phase": "pending"} for target in targets},
                hours=args.hours, started=int(time.time())))


if __name__ == "__main__":
    main()
