#!/usr/bin/env python3
"""One durable release request per builder. Only an explicit start selects a revision."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

import release

BASE = Path.home() / "pi-builds"
STATE = BASE / "release-state.json"
UNIT = "pi-appliance-release.service"
BUILD = Path(".agents/skills/build-pi-image/scripts")
OTA = Path(__file__).with_name("release.py").resolve()


def save(request, phase):
    request.update(phase=phase, updated=int(time.time()))
    temp = STATE.with_suffix(".tmp")
    temp.write_text(json.dumps(request) + "\n")
    temp.replace(STATE)
    print(phase, request["version"], request["revision"], flush=True)


def current():
    return json.loads(STATE.read_text()) if STATE.exists() else None


def job_path(request):
    return BASE / ("release-" + request["revision"][:12])


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def preflight(request):
    for name in ("gh", "docker", "git", "openssl", "systemd-run", "tailscale"):
        release.require(shutil.which(name), f"Missing {name} in service PATH")
    run(sys.executable, OTA, "preflight")
    with release.database() as db:
        release.require(db.execute("SELECT count(digest) FROM devices").fetchone()[0],
                        "No enrolled devices")
    rev = request["revision"]
    release.require(release.run("gh", "api", f"repos/{release.PROJECT}/commits/appliance",
                                "--jq", ".sha") == rev, "Pushed tip changed")
    release.check_version(rev, request["version"])


def build(request):
    job = job_path(request)
    rev = request["revision"]
    checkout = BASE / ("checkout-" + rev[:12])
    if not checkout.exists():
        run("git", "-C", release.REPO, "worktree", "add", "--detach", checkout, rev)
    release.require(release.run("git", "-C", checkout, "rev-parse", "HEAD") == rev and
                    not release.run("git", "-C", checkout, "status", "--porcelain"),
                    "Checkout changed, inspect before resuming")
    script = release.REPO / BUILD / "build.sh"
    if job.exists():
        release.require((job / "revision").read_text().strip() == rev, "Different job revision")
        name = (job / "container-name").read_text().strip()
        running = subprocess.run(["docker", "inspect", "-f", "{{.State.Running}}", name],
                                 text=True, capture_output=True)
        if running.stdout.strip() != "true":
            run(script, "resume", job)
    else:
        run(script, "start", job, "--tmdb-file", Path.home() / ".config/appliance/tmdb-credential",
            env=dict(os.environ, APPLIANCE_SOURCE_CHECKOUT=str(checkout)))
    name = (job / "container-name").read_text().strip()
    result = release.run("docker", "wait", name)
    run(release.REPO / BUILD / "status.sh", job)
    release.require(result == "0", f"Build exited {result}")
    run("sha256sum", "-c", "SHA256SUMS.appliance", cwd=job / "LibreELEC/target")


def execute(request):
    phase = "preflight"
    try:
        save(request, phase)
        preflight(request)
        phase = "building"
        save(request, phase)
        build(request)
        phase = "publishing"
        save(request, phase)
        run(sys.executable, OTA, "publish", job_path(request), "--version", request["version"],
            "--channel", request["channel"], "--hours", str(request["hours"]))
        save(request, "complete")
    except (Exception, SystemExit):
        save(request, "blocked-" + phase)
        raise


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
        if previous["phase"] != "complete":
            subprocess.run(["systemctl", "--user", "is-active", UNIT])
            job = job_path(previous)
            if (job / "container-name").exists():
                subprocess.run([release.REPO / BUILD / "status.sh", job])
            print("Inspect with journalctl --user -u", UNIT, "-n 40")
        return
    if args.action == "resume":
        release.require(previous and previous["revision"] == args.revision and
                        previous["phase"] != "complete", "No matching unfinished request")
        return launch(previous)
    BASE.mkdir(mode=0o700, exist_ok=True)
    release.require(not previous or previous["phase"] == "complete" or
                    previous["phase"].startswith("blocked-"), "Resume the unfinished request")
    release.run("git", "fetch", "origin", "refs/heads/appliance")
    revision = release.run("git", "rev-parse", "FETCH_HEAD")
    version = release.check_version(revision, args.version)
    print("Selected", revision, version, args.channel, flush=True)
    launch(dict(revision=revision, version=version, channel=args.channel,
                hours=args.hours, started=int(time.time())))


if __name__ == "__main__":
    main()
