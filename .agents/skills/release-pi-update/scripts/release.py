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

ROOT = Path.home() / ".local/share/pi-appliance-updates-v2"
REPO = Path(__file__).resolve().parents[4]
PROJECT = "ColePoulos1/pi-media-appliance"
PREFIX = "/media-appliance-updates"
UNIT = "pi-appliance-updates-v2.service"
PORT = 19754
sys.path.insert(0, str(REPO / ".agents/skills/build-pi-image/scripts"))
from targets import TARGETS
import versions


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
                label TEXT PRIMARY KEY, digest TEXT UNIQUE, target TEXT NOT NULL, channel TEXT);
            CREATE TABLE IF NOT EXISTS events(
                target TEXT, release TEXT, device TEXT, kind TEXT, requests INTEGER,
                PRIMARY KEY(target,release,device,kind));
            CREATE TABLE IF NOT EXISTS channels(
                target TEXT, name TEXT, release TEXT, PRIMARY KEY(target,name));
            CREATE TABLE IF NOT EXISTS windows(target TEXT PRIMARY KEY, deadline REAL);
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


def signing_key():
    key = ROOT / "signing.pem"
    if not key.exists():
        require(not any(ROOT.glob("*/*/update.tar")) and not (ROOT / "initialized").exists(),
                "Restore the missing signing key from backup")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ED25519", "-out", key], check=True)
    (ROOT / "initialized").touch()
    return key


def enroll(label, target, channel):
    require(re.fullmatch(r"[A-Za-z0-9_-]{1,48}", label), "Use a short device label")
    url = endpoint()
    key = signing_key()
    public = subprocess.check_output(["openssl", "pkey", "-in", key, "-pubout", "-outform", "DER"])
    token = secrets.token_hex(32)
    config = ROOT / (label + ".conf")
    with database() as db:
        require(not db.execute("SELECT 1 FROM devices WHERE label=?", (label,)).fetchone(),
                "Label already enrolled")
        with config.open("x") as f:
            f.write(f"{url}\n{token}\n{public[-32:].hex()}\n{channel}\n{target}\n")
        db.execute("INSERT INTO devices VALUES(?,?,?,?)",
                   (label, hashlib.sha256(token.encode()).hexdigest(), target, channel))
    print("Transfer privately to /storage/.config/appliance-update.conf then remove", config)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def sign(payload):
    data = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode()
    # OpenSSL Ed25519 needs a seekable input to determine the message size.
    with tempfile.NamedTemporaryFile(dir=ROOT) as source:
        source.write(data)
        source.flush()
        signature = subprocess.check_output(["openssl", "pkeyutl", "-sign", "-rawin",
                                             "-inkey", signing_key(), "-in", source.name])
    return signature.hex().encode() + b"\n" + data


def publish(job, target, requested):
    endpoint()
    job = job.resolve()
    result = run(".agents/skills/build-pi-image/scripts/status.sh", job)
    require("Verified artifacts in " in result and not (job / "tools/test-ssh.pub").exists()
            and (job / "evaluation").read_text().strip() == "no"
            and (job / "catalog-mode").read_text().strip() == "online", "Need a verified normal build")
    revision = (job / "revision").read_text().strip()
    require(re.fullmatch("[0-9a-f]{40}", revision) and
            (job / "target").read_text().strip() == target, "Wrong job identity")
    version = versions.check_version(revision, requested, target)
    require((job / "tools/update-version").read_text().strip() == version,
            "Build lacks the matching update version")
    definition = TARGETS[target]
    board = definition.board
    provenance = (job / "provenance").read_text().splitlines()
    require({f"Target {target}", f"Version {version}", f"Kodi {revision}",
             f"Board {definition.project} {definition.device} {definition.arch}",
             "Catalog online", "BitSearch evaluation no", "Test SSH off"} <= set(provenance),
            "Job provenance mismatch")
    artifacts = job / "LibreELEC/target"
    sums = (artifacts / "SHA256SUMS.appliance").read_text()
    files = {}
    for line in sums.splitlines():
        sha, name = line.split()
        require(re.fullmatch(r"LibreELEC-" + re.escape(board) + r"-[\w.-]+-" + revision[:12] +
                             r"\.(tar|img\.gz)", name) and digest(artifacts / name) == sha,
                "Invalid verified artifact")
        files[Path(name).suffix] = artifacts / name
    require(set(files) == {".tar", ".gz"} and len(sums.splitlines()) == 2, "Missing pair")
    require(0 < files[".tar"].stat().st_size <= 1024**3, "Update outside client size limit")
    folder = ROOT / target / version
    folder.parent.mkdir(exist_ok=True)
    signing_key()
    sha = digest(files[".tar"])
    manifests = {
        channel: sign(dict(schema=2, target=target, board=board, channel=channel,
                           revision=revision, version=version, size=files[".tar"].stat().st_size,
                           sha256=sha))
        for channel in ("testing", "stable")
    }
    if not folder.exists():
        with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
            stage = Path(tmp) / "release"
            stage.mkdir()
            archive = stage / "update.tar"
            shutil.copyfile(files[".tar"], archive)
            require(digest(archive) == sha, "Copy failed")
            (stage / "sums").write_text(sums)
            for channel, manifest in manifests.items():
                (stage / channel).write_bytes(manifest)
            stage.rename(folder)
    require((folder / "sums").read_text() == sums and digest(folder / "update.tar") == sha and
            all((folder / channel).read_bytes() == body for channel, body in manifests.items()),
            "Release collision or changed artifact")
    with database() as db:
        for old, in db.execute("SELECT release FROM channels WHERE target=?", (target,)):
            require(versions.numeric(version) >= versions.numeric(old), "Refusing target downgrade")
    versions.publish(revision, version, target, sums)
    return version


def activate(target, version, channel):
    with database() as db:
        old = db.execute("SELECT release FROM channels WHERE target=? AND name=?",
                         (target, channel)).fetchone()
        require(not old or versions.numeric(version) >= versions.numeric(old[0]),
                "Refusing channel downgrade")
        if old and old[0] == version:
            return False
        db.execute("INSERT OR REPLACE INTO channels VALUES(?,?,?)", (target, channel, version))
        return True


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
            self.send_header("WWW-Authenticate", 'Bearer realm="pi-appliance-updates-v2"')
            self.end_headers()
            return
        token = hashlib.sha256(auth[7:].encode()).hexdigest()
        row = db.execute("""SELECT label,devices.target,channel,release FROM devices
                            JOIN channels USING(target) JOIN windows USING(target)
                            WHERE channel=name AND digest=? AND deadline>?""",
                         (token, time.time())).fetchone()
        if not row:
            return self.send_error(403)
        device, target, channel, version = row
        path = self.path.removeprefix(PREFIX)
        folder = ROOT / target / version
        base = f"/v2/releases/{version}"
        if self.command == "POST":
            if path not in (base + "/verified", base + "/installed"):
                return self.send_error(404)
            kind = path.rsplit("/", 1)[1]
            self.send_response(204)
            self.end_headers()
        elif path == "/v2/latest":
            body = (folder / channel).read_bytes()
            self.send_response(200)
            self.send_header("Cache-Control", "private, no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        elif path == base + "/update.tar":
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
        db.execute("INSERT INTO events VALUES(?,?,?,?,1) ON CONFLICT DO UPDATE SET requests=requests+1",
                   (target, version, device, kind))


def active():
    state = subprocess.run(["systemctl", "--user", "is-active", UNIT], stdout=subprocess.PIPE, text=True)
    require(state.returncode in (0, 3, 4) and state.stdout.strip() in
            ("active", "inactive", "failed", "unknown"), "Cannot confirm update service state")
    return state.returncode == 0


def serving(db):
    return bool(db.execute("SELECT 1 FROM windows WHERE deadline>?", (time.time(),)).fetchone())


def status(target=None):
    running = active()
    with database() as db:
        for board in [target] if target else TARGETS:
            window = db.execute("SELECT deadline FROM windows WHERE target=?", (board,)).fetchone()
            print(board, "Serving until " + time.ctime(window[0])
                  if running and window and window[0] > time.time() else "Stopped")
            for channel, version in db.execute("SELECT name,release FROM channels WHERE target=?",
                                               (board,)):
                manifest = (ROOT / board / version / channel).read_bytes()
                print(channel, f"{version}-{board}", json.loads(manifest[129:])["revision"])
            for row in db.execute("""
                SELECT release, sum(requests*(kind='full')), sum(requests*(kind='resumed')),
                       count(distinct case when kind in ('full','resumed') then device end),
                       sum(kind='verified'), sum(kind='installed')
                FROM (SELECT release,device,kind,requests FROM events WHERE target=? UNION ALL
                      SELECT DISTINCT release,NULL,'',0 FROM channels WHERE target=?)
                GROUP BY release ORDER BY release DESC""", (board, board)):
                print("Release %s-%s: %d full requests, %d resumed requests, %d distinct recipients, "
                      "%d verified devices, %d installed devices" % (row[0], board, *row[1:]))


def window(target, hours, renew=False):
    with database() as db:
        require(db.execute("SELECT 1 FROM channels WHERE target=?", (target,)).fetchone(),
                "No published release")
        now = time.time()
        db.execute("""INSERT INTO windows VALUES(?,?) ON CONFLICT(target) DO UPDATE
                      SET deadline=excluded.deadline WHERE deadline<=? OR ?""",
                   (target, now + hours * 3600, now, renew))


def stop(target):
    with database() as db:
        db.execute("DELETE FROM windows WHERE target=?", (target,))
        last = not serving(db)
    if last and active():
        subprocess.run(["systemctl", "--user", "stop", UNIT], check=True)


def serve():
    with http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler) as server:
        server.timeout = 2
        with database() as db:
            while serving(db):
                server.handle_request()


def start(target, hours, renew):
    url = endpoint()
    window(target, hours, renew)
    launched = not active()
    if launched:
        subprocess.run(["systemd-run", "--user", "--collect", "--unit", UNIT,
                        "--property=Type=exec",
                        "--property=UMask=0077", "--property=NoNewPrivileges=yes",
                        f"--property=InaccessiblePaths=-{ROOT / 'signing.pem'}",
                        "--property=TasksMax=48", "--property=MemoryMax=256M",
                        sys.executable, str(Path(__file__).resolve()), "serve"], check=True)
    for _ in range(6):
        time.sleep(1)
        try:
            urllib.request.urlopen(url + "/v2/latest", timeout=10).close()
        except urllib.error.HTTPError as error:
            if (error.code == 401 and error.headers.get("WWW-Authenticate") ==
                    'Bearer realm="pi-appliance-updates-v2"' and active()):
                status(target)
                return
        except (urllib.error.URLError, TimeoutError):
            continue
    raise SystemExit("Cannot verify the update service through Funnel. Check status before retrying.")


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="action", required=True)
    for name in ("preflight", "enroll", "revoke", "publish", "promote", "start", "stop", "status", "serve"):
        command = commands.add_parser(name)
        if name not in ("revoke", "serve", "preflight"):
            command.add_argument("--target", choices=TARGETS, required=name != "status")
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
        return serve()
    if args.action == "status":
        return status(args.target)
    if args.action == "preflight":
        endpoint()
        require(run("gh", "api", f"repos/{PROJECT}", "--jq", ".permissions.push") == "true",
                "Need GitHub release access")
        run("systemctl", "--user", "list-units", "--no-pager", UNIT)
        with database() as db:
            print("Funnel configured. Enrolled devices:", db.execute("SELECT count(digest) FROM devices").fetchone()[0])
        return status()
    lock = (ROOT / "admin.lock").open("a")
    fcntl.flock(lock, fcntl.LOCK_EX)
    if args.action == "enroll":
        enroll(args.label, args.target, args.channel)
    elif args.action == "revoke":
        with database() as db:
            require(db.execute("UPDATE devices SET digest=NULL WHERE label=? AND digest IS NOT NULL", (args.label,)).rowcount,
                    "Unknown device")
    elif args.action == "stop":
        stop(args.target)
        status(args.target)
    else:
        target = args.target
        changed = False
        if args.action == "publish":
            version = publish(args.job, target, args.version)
            changed = activate(target, version, "testing")
            if args.channel == "stable":
                changed |= activate(target, version, "stable")
        elif args.action == "promote":
            with database() as db:
                row = db.execute("SELECT release FROM channels WHERE target=? AND name='testing'",
                                 (target,)).fetchone()
            require(row, "No testing release")
            changed = activate(target, row[0], "stable")
        start(target, args.hours, changed)


if __name__ == "__main__":
    main()
