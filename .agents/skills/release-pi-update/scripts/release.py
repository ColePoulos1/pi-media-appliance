#!/usr/bin/env python3
"""Local release administration. Only serve() is reachable through Funnel."""
import argparse
import fcntl
import hashlib
import http.server
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

ROOT = Path.home() / ".local/share/pi-appliance-updates"
REPO = Path(__file__).resolve().parents[4]
PROJECT = "ColePoulos1/pi-media-appliance"
PREFIX = "/media-appliance-updates"
UNIT = "pi-appliance-updates.service"
PORT = 19754
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")


def run(*args):
    return subprocess.check_output(args, cwd=REPO, text=True).strip()


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def database():
    return sqlite3.connect(ROOT / "state.sqlite", timeout=15)


def initialize():
    ROOT.mkdir(mode=0o700, parents=True, exist_ok=True)
    with database() as db:
        db.executescript("""
            CREATE TABLE IF NOT EXISTS devices(
                label TEXT PRIMARY KEY, digest TEXT UNIQUE, channel TEXT);
            CREATE TABLE IF NOT EXISTS events(
                release INTEGER, device TEXT, kind TEXT, requests INTEGER,
                PRIMARY KEY(release,device,kind));
            CREATE TABLE IF NOT EXISTS channels(name TEXT PRIMARY KEY, release INTEGER);
        """)


def endpoint():
    web = json.loads(run("tailscale", "funnel", "status", "--json"))
    for host, entry in web.get("Web", {}).items():
        if host.endswith(":443") and web.get("AllowFunnel", {}).get(host):
            for path, handler in entry["Handlers"].items():
                if (path.rstrip("/") == PREFIX and
                        handler.get("Proxy", "").rstrip("/") == f"http://127.0.0.1:{PORT}"):
                    return "https://" + host[:-4] + PREFIX
    raise SystemExit(f"Missing route. Run sudo tailscale funnel --bg --https=443 "
                     f"--set-path={PREFIX} http://127.0.0.1:{PORT}")


def enroll(label, channel):
    require(re.fullmatch(r"[A-Za-z0-9_-]{1,48}", label), "Use a short device label")
    url = endpoint()
    key = ROOT / "signing.pem"
    if not key.exists():
        require(not any(ROOT.glob("*/update.tar")) and not (ROOT / "initialized").exists(),
                "Restore the missing signing key from backup")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ED25519", "-out", key], check=True)
    public = subprocess.check_output(["openssl", "pkey", "-in", key, "-pubout", "-outform", "DER"])
    (ROOT / "initialized").touch()
    token = secrets.token_hex(32)
    config = ROOT / (label + ".conf")
    with database() as db:
        require(not db.execute("SELECT 1 FROM devices WHERE label=?", (label,)).fetchone(),
                "Label already enrolled")
        with config.open("x") as f:
            f.write(f"{url}\n{token}\n{public[-32:].hex()}\n{channel}\n")
        db.execute("INSERT INTO devices VALUES(?,?,?)",
                   (label, hashlib.sha256(token.encode()).hexdigest(), channel))
    print("Transfer privately to /storage/.config/appliance-update.conf then remove", config)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def next_version(revision):
    releases = run("gh", "api", f"repos/{PROJECT}/releases?per_page=100", "--paginate",
                   "--jq", ".[] | [.tag_name, .target_commitish] | @tsv")
    latest = None
    for line in releases.splitlines():
        tag, target = line.split("\t")
        if not VERSION.fullmatch(tag):
            continue
        if target == revision:
            return tag
        latest = max(latest or (0, 0, 0), tuple(map(int, tag.split("."))))
    if latest is None:
        return "0.1.0"
    major, minor, patch = latest
    return f"{major}.{minor}.{patch + 1}"


def release_tag(number):
    # v1 clients read through the hash and ignore the optional signed display version.
    manifest = ROOT / str(number) / "stable"
    if not manifest.exists():
        return str(number)  # Receipt history can outlive the archived payload.
    fields = manifest.read_text().split()
    return fields[7] if len(fields) > 7 else f"appliance-{number}"


def check_version(revision, requested):
    version = next_version(revision)
    require(requested is None or requested == version,
            f"Expected {requested}, GitHub selects {version}")
    return version


def publish(job, requested=None):
    endpoint()
    require((ROOT / "signing.pem").is_file(), "Enroll a device first")
    with database() as db:
        require(db.execute("SELECT count(digest) FROM devices").fetchone()[0], "No enrolled devices")
    job = job.resolve()
    result = run(".agents/skills/build-pi-image/scripts/status.sh", job)
    require("Verified artifacts in " in result and not (job / "tools/test-ssh.pub").exists()
            and (job / "evaluation").read_text().strip() == "no"
            and (job / "catalog-mode").read_text().strip() == "online"
            and "Test SSH off" in (job / "provenance").read_text(), "Need a verified normal build")
    revision = (job / "revision").read_text().strip()
    require(re.fullmatch("[0-9a-f]{40}", revision) and
            run("gh", "api", f"repos/{PROJECT}/commits/appliance", "--jq", ".sha") == revision,
            "Build must match the pushed appliance tip")
    number = int(run("git", "show", "-s", "--format=%ct", revision))
    require((job / "tools/update-version").read_text().strip() == str(number),
            "Build lacks the matching update version")
    target = job / "LibreELEC/target"
    sums = (target / "SHA256SUMS.appliance").read_text()
    files = {}
    for line in sums.splitlines():
        sha, name = line.split()
        require(re.fullmatch(r"LibreELEC-RPi5\.aarch64-[\w.-]+-" + revision[:12] +
                             r"\.(tar|img\.gz)", name) and digest(target / name) == sha,
                "Invalid verified artifact")
        files[Path(name).suffix] = target / name
    require(set(files) == {".tar", ".gz"} and len(sums.splitlines()) == 2, "Missing pair")
    require(0 < files[".tar"].stat().st_size <= 1024**3, "Update outside client size limit")
    folder = ROOT / str(number)
    if not folder.exists():
        version = check_version(revision, requested)
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            stage = Path(tmp) / "release"
            stage.mkdir()
            archive = stage / "update.tar"
            shutil.copyfile(files[".tar"], archive)
            sha = digest(archive)
            require(sha + "  " + files[".tar"].name in sums, "Copy failed")
            (stage / "sums").write_text(sums)
            for channel in ("testing", "stable"):
                body = f"RPi5.aarch64 {channel} {number} {revision} {archive.stat().st_size} {sha} {version}\n"
                data = stage / "body"
                data.write_text(body)
                sig = subprocess.check_output(["openssl", "pkeyutl", "-sign", "-rawin",
                                               "-inkey", ROOT / "signing.pem", "-in", data])
                (stage / channel).write_text(sig.hex() + "\n" + body)
            stage.rename(folder)
    require((folder / "sums").read_text() == sums and digest(folder / "update.tar") ==
            digest(files[".tar"]), "Release number collision or changed artifact")
    with database() as db:
        latest = db.execute("SELECT max(release) FROM channels").fetchone()[0]
        require(not latest or number >= latest, "Release timestamp predates an active channel")
    tag = release_tag(number)
    if requested is not None:
        require(tag == requested, "Staged version differs from request")
        check_version(revision, requested)
    notes = f"Pi 5 · {revision}\n\nPrivate distribution via the appliance updater.\n\n```\n{sums}```"
    existing = subprocess.run(["gh", "release", "view", tag, "-R", PROJECT, "--json",
                               "body,targetCommitish,isDraft"], capture_output=True, text=True)
    if existing.returncode == 0:
        info = json.loads(existing.stdout)
        require(info["targetCommitish"] == revision and info["body"].replace("\r\n", "\n").strip() == notes
                and not info["isDraft"], "Conflicting GitHub release")
    else:
        require(VERSION.fullmatch(tag),
                "Cannot create a legacy release. Build a new revision")
        require(not run("gh", "api", f"repos/{PROJECT}/git/matching-refs/tags/{tag}",
                        "--jq", ".[].ref"), "Tag already exists")
        print(run("gh", "release", "create", tag, "-R", PROJECT, "--target", revision,
                  "--title", tag, "--notes", notes))
    return number


def activate(number, channel):
    with database() as db:
        old = db.execute("SELECT release FROM channels WHERE name=?", (channel,)).fetchone()
        require(not old or number >= old[0], "Refusing channel downgrade")
        db.execute("INSERT OR REPLACE INTO channels VALUES(?,?)", (channel, number))


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # No client addresses, request paths or credentials in the journal.

    def setup(self):
        super().setup()
        self.connection.settimeout(60)

    def do_GET(self):
        try:
            with database() as db:
                self.handle_update(db)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            pass

    do_POST = do_GET

    def handle_update(self, db):
        auth = self.headers.get("Authorization", "")
        if not re.fullmatch("Bearer [0-9a-f]{64}", auth):
            self.send_response(401)
            self.send_header("WWW-Authenticate", 'Bearer realm="pi-appliance-updates"')
            self.end_headers()
            return
        token = hashlib.sha256(auth[7:].encode()).hexdigest()
        row = db.execute("SELECT label,channel,release FROM devices JOIN channels "
                         "ON channel=name WHERE digest=?", (token,)).fetchone()
        if not row:
            return self.send_error(403)
        device, channel, number = row
        path = self.path.removeprefix(PREFIX)
        folder = ROOT / str(number)
        if self.command == "POST":
            if path not in (f"/v1/{number}/verified", f"/v1/{number}/installed"):
                return self.send_error(404)
            kind = path.rsplit("/", 1)[1]
            self.send_response(204)
            self.end_headers()
        elif path == "/v1/latest":
            body = (folder / channel).read_bytes()
            self.send_response(200)
            self.send_header("Cache-Control", "private, no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        elif path == f"/v1/{number}.tar":
            with (folder / "update.tar").open("rb") as stream:
                size = os.fstat(stream.fileno()).st_size
                offset = 0
                if "Range" in self.headers:
                    match = re.fullmatch(r"bytes=(\d{1,12})-", self.headers["Range"])
                    if not match or int(match[1]) >= size:
                        return self.send_error(416)
                    offset = int(match[1])
                    stream.seek(offset)
                    self.send_response(206)
                    self.send_header("Content-Range", f"bytes {offset}-{size-1}/{size}")
                else:
                    self.send_response(200)
                self.send_header("Cache-Control", "private, no-store")
                self.send_header("Content-Length", str(size - offset))
                self.end_headers()
                shutil.copyfileobj(stream, self.wfile, 128 * 1024)
                self.wfile.flush()
            kind = "resumed" if offset else "full"
        else:
            return self.send_error(404)
        db.execute("INSERT INTO events VALUES(?,?,?,1) ON CONFLICT DO UPDATE SET requests=requests+1",
                   (number, device, kind))


def active():
    state = subprocess.run(["systemctl", "--user", "is-active", UNIT], stdout=subprocess.PIPE, text=True)
    require(state.returncode in (0, 3, 4) and state.stdout.strip() in
            ("active", "inactive", "failed", "unknown"), "Cannot confirm update service state")
    return state.returncode == 0


def status():
    if active():
        print("Serving")
        print(run("systemctl", "--user", "show", UNIT, "-p", "ActiveEnterTimestamp", "-p", "RuntimeMaxUSec"))
    else:
        print("Stopped")
    with database() as db:
        for channel, release in db.execute("SELECT * FROM channels"):
            revision = (ROOT / str(release) / channel).read_text().split()[4]
            print(channel, release_tag(release), revision)
        for row in db.execute("""
            SELECT release, sum(requests*(kind='full')), sum(requests*(kind='resumed')),
                   count(distinct case when kind in ('full','resumed') then device end),
                   sum(kind='verified'), sum(kind='installed')
            FROM (SELECT release,device,kind,requests FROM events UNION ALL
                  SELECT DISTINCT release,NULL,'',0 FROM channels)
            GROUP BY release ORDER BY release DESC"""):
            print("Release %s: %d full requests, %d resumed requests, %d distinct recipients, "
                  "%d verified devices, %d running devices" % (release_tag(row[0]), *row[1:]))


def start(hours):
    url = endpoint()
    with database() as db:
        require(db.execute("SELECT 1 FROM channels").fetchone(), "No published release")
    launched = not active()
    if launched:
        subprocess.run(["systemd-run", "--user", "--collect", "--unit", UNIT,
                        "--property=Type=exec", f"--property=RuntimeMaxSec={hours}h",
                        "--property=UMask=0077", "--property=NoNewPrivileges=yes",
                        f"--property=InaccessiblePaths=-{ROOT / 'signing.pem'}",
                        "--property=TasksMax=48", "--property=MemoryMax=256M",
                        sys.executable, str(Path(__file__).resolve()), "serve"], check=True)
    for _ in range(6):
        time.sleep(1)
        try:
            urllib.request.urlopen(url + "/v1/latest", timeout=10).close()
        except urllib.error.HTTPError as error:
            if (error.code == 401 and error.headers.get("WWW-Authenticate") ==
                    'Bearer realm="pi-appliance-updates"' and active()):
                status()
                return
        except (urllib.error.URLError, TimeoutError):
            continue
    if launched and active():
        subprocess.run(["systemctl", "--user", "stop", UNIT], check=True)
    raise SystemExit("Cannot verify the update service through Funnel. Check status before retrying.")


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="action", required=True)
    for name in ("preflight", "enroll", "revoke", "publish", "promote", "start", "stop", "status", "serve"):
        command = commands.add_parser(name)
        if name in ("enroll", "revoke"):
            command.add_argument("label")
        if name in ("enroll", "publish"):
            command.add_argument("--channel", choices=("testing", "stable"), default="stable")
        if name == "publish":
            command.add_argument("job", type=Path)
            command.add_argument("--version")
        if name in ("publish", "promote", "start"):
            command.add_argument("--hours", type=int, choices=range(1, 49), default=48)
    args = parser.parse_args()
    initialize()
    if args.action == "serve":
        http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
    if args.action == "status":
        return status()
    if args.action == "preflight":
        endpoint()
        require((ROOT / "signing.pem").is_file(), "Enroll a device first")
        require(run("gh", "api", f"repos/{PROJECT}", "--jq", ".permissions.push") == "true",
                "Need GitHub release access")
        run("systemctl", "--user", "list-units", "--no-pager", UNIT)
        with database() as db:
            print("Funnel configured. Enrolled devices:", db.execute("SELECT count(digest) FROM devices").fetchone()[0])
        return status()
    lock = (ROOT / "admin.lock").open("a")
    fcntl.flock(lock, fcntl.LOCK_EX)
    if args.action == "enroll":
        enroll(args.label, args.channel)
    elif args.action == "revoke":
        with database() as db:
            require(db.execute("UPDATE devices SET digest=NULL WHERE label=? AND digest IS NOT NULL", (args.label,)).rowcount,
                    "Unknown device")
    elif args.action == "stop":
        if active():
            subprocess.run(["systemctl", "--user", "stop", UNIT], check=True)
        status()
    else:
        if args.action == "publish":
            number = publish(args.job, args.version)
            activate(number, "testing")
            if args.channel == "stable":
                activate(number, "stable")
        elif args.action == "promote":
            with database() as db:
                row = db.execute("SELECT release FROM channels WHERE name='testing'").fetchone()
            require(row, "No testing release")
            activate(row[0], "stable")
        start(args.hours)


if __name__ == "__main__":
    main()
