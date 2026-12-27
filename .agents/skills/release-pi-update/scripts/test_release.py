"""Local TLS and the production client. Requires OpenSSL, RapidJSON, libcurl and g++."""
import contextlib
import io
import json
from pathlib import Path
import shutil
import ssl
import subprocess
import tempfile
import threading
import unittest
from unittest.mock import patch
import urllib.error
import urllib.request

import release

VERSION = "0.2.10"
REVISION = "a" * 40


class TestUpdate(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name)
        self.enterContext(patch.object(release, "ROOT", self.tmp / "host"))
        release.initialize()

    def test_windows(self):
        for target in release.TARGETS:
            release.activate(target, "0.2.9", "stable")
            release.activate(target, VERSION, "testing")
        with patch.object(release.time, "time", return_value=100):
            release.window("pi5", 48)
            release.window("pi3", 1)
        with patch.object(release.time, "time", return_value=3800), release.database() as db:
            self.assertTrue(release.serving(db))
            self.assertEqual(list(db.execute("SELECT target FROM windows WHERE deadline>3800")),
                             [("pi5",)])
            release.window("pi3", 48)
            release.activate("pi3", VERSION, "stable")
            self.assertEqual(dict(db.execute("SELECT target,release FROM channels WHERE name='stable'")),
                             {"pi3": VERSION, "pi5": "0.2.9"})
            with self.assertRaises(SystemExit):
                release.activate("pi3", "0.2.9", "stable")
            with patch.object(release, "active", return_value=True), patch.object(subprocess, "run") as run:
                release.stop("pi3")
                run.assert_not_called()
                self.assertEqual(db.execute("SELECT deadline FROM windows").fetchone()[0], 172900)
                release.stop("pi5")
                run.assert_called_once()
                self.assertFalse(release.serving(db))

    def test_distribution(self):
        tmp = self.tmp
        server = release.http.server.ThreadingHTTPServer(("127.0.0.1", 0), release.Handler)
        self.addCleanup(server.server_close)
        self.url = f"https://127.0.0.1:{server.server_port}" + release.PREFIX
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ed25519", "-nodes", "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", "key.pem", "-out", "cert.pem"], cwd=tmp, check=True)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(tmp / "cert.pem", tmp / "key.pem")
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.shutdown)
        self.tls = ssl.create_default_context(cafile=str(tmp / "cert.pem"))
        self.enterContext(patch.object(release, "endpoint", return_value=self.url))
        subprocess.run(["g++", "-std=c++17", "-DTARGET_LINUX", "-I", release.REPO / "xbmc",
                        Path(__file__).with_name("test_client.cpp").resolve(), "-o", tmp / "client",
                        "-lcrypto", "-lcurl", "-pthread"], check=True)
        for target in release.TARGETS:
            self.publish(target)
        for target in release.TARGETS:
            self.exercise(target)

    def publish(self, target):
        job = self.tmp / target
        artifacts = job / "LibreELEC/target"
        artifacts.mkdir(parents=True)
        (job / "tools").mkdir()
        definition = release.TARGETS[target]
        provenance = (f"Target {target}\nVersion {VERSION}\nKodi {REVISION}\n"
                      f"Board RPi {definition.device} {definition.arch}\n"
                      "Catalog online\nBitSearch evaluation no\nTest SSH off\n")
        for path, value in {"tools/update-version": VERSION, "revision": REVISION,
                            "evaluation": "no", "catalog-mode": "online", "target": target,
                            "provenance": provenance}.items():
            (job / path).write_text(value)
        sums = ""
        for suffix in (".img.gz", ".tar"):
            board = release.TARGETS[target].board
            artifact = artifacts / f"LibreELEC-{board}-fixture-{REVISION[:12]}{suffix}"
            artifact.write_bytes(b"abcdef")
            sums += f"{release.digest(artifact)}  {artifact.name}\n"
        (artifacts / "SHA256SUMS.appliance").write_text(sums)
        with patch.object(release, "run", return_value="Verified artifacts in fixture"), \
                patch.object(release.versions, "check_version", return_value=VERSION), \
                patch.object(release.versions, "publish") as github:
            (job / "tools/test-ssh.pub").touch()
            with self.assertRaises(SystemExit):
                release.publish(job, target, VERSION)
            (job / "tools/test-ssh.pub").unlink()
            for _ in range(2):
                self.assertEqual(release.publish(job, target, VERSION), VERSION)
            github.assert_called_with(REVISION, VERSION, target, sums)
            artifact.write_bytes(b"changed")
            with self.assertRaises(SystemExit):
                release.publish(job, target, VERSION)
        self.assertTrue(release.activate(target, VERSION, "stable"))
        self.assertFalse(release.activate(target, VERSION, "stable"))
        release.window(target, 48)

    def exercise(self, target):
        tmp = self.tmp / target
        release.enroll(target, target, "stable")
        config = release.ROOT / f"{target}.conf"
        system = tmp / "system"
        system.mkdir()
        (system / "appliance-update-version").write_text("0.2.9\n")
        (system / "appliance-revision").write_text("b" * 40 + "\n")
        (system / "appliance-target").write_text(target + "\n")
        device = tmp / "storage/.config/appliance-update.conf"
        device.parent.mkdir(parents=True)
        shutil.copy(config, device)
        shutil.copy(config, tmp / "device.conf")
        shutil.copy(self.tmp / "cert.pem", tmp / "cert.pem")
        headers = {"Authorization": "Bearer " + config.read_text().splitlines()[1]}

        def get(path, auth=headers):
            req = urllib.request.Request(self.url + path, headers=auth)
            with urllib.request.urlopen(req, context=self.tls) as response:
                return response.read()

        for path in ("/v1/latest", "/v2/latest?target=pi5", "/v2/releases/0.2.8/update.tar"):
            with self.assertRaises(urllib.error.HTTPError) as error:
                get(path)
            self.assertEqual(error.exception.code, 404)
        with self.assertRaises(urllib.error.HTTPError) as error:
            get("/v2/latest", {})
        self.assertEqual(error.exception.code, 401)
        payload = json.loads(get("/v2/latest")[129:])
        release.enroll(target + "-tester", target, "testing")
        tester = release.ROOT / f"{target}-tester.conf"
        testing = {"Authorization": "Bearer " + tester.read_text().splitlines()[1]}
        with self.assertRaises(urllib.error.HTTPError) as error:
            get("/v2/latest", testing)
        self.assertEqual(error.exception.code, 403)
        release.activate(target, VERSION, "testing")
        trial = json.loads(get("/v2/latest", testing)[129:])
        self.assertEqual(trial, {**payload, "channel": "testing"})
        self.assertEqual(payload["target"], target)
        self.assertEqual(payload["board"], release.TARGETS[target].board)
        (tmp / "invalid").mkdir()
        for key, value in dict(target="pi4", board="RPi4.arm", channel="testing", schema=1,
                               size=0, revision="short", version="0.2.10x", sha256="bad").items():
            (tmp / "invalid" / key).write_bytes(release.sign({**payload, key: value}))
        (tmp / "invalid/other-board").write_bytes(release.sign(
            {**payload, "target": "pi3" if target == "pi5" else "pi5"}))
        del payload["target"]
        (tmp / "invalid/missing").write_bytes(release.sign(payload))
        self.assertEqual(get(f"/v2/releases/{VERSION}/update.tar"), b"abcdef")
        subprocess.run([self.tmp / "client"], cwd=tmp, check=True, timeout=30)
        with release.database() as db:
            self.assertEqual(dict(db.execute("SELECT kind,requests FROM events WHERE target=?", (target,))),
                             {"full": 1, "resumed": 2, "verified": 2, "installed": 1})
            db.execute("UPDATE devices SET digest=NULL WHERE target=?", (target,))
        with self.assertRaises(SystemExit):
            release.enroll(target, target, "stable")
        with patch.object(release, "active", return_value=False), contextlib.redirect_stdout(io.StringIO()) as lines:
            release.status(target)
            self.assertIn(f"stable {VERSION}-{target} " + REVISION, lines.getvalue())
            self.assertIn("1 distinct recipients, 1 verified devices, 1 installed devices", lines.getvalue())
        with self.assertRaises(urllib.error.HTTPError) as error:
            get("/v2/latest")
        self.assertEqual(error.exception.code, 403)


if __name__ == "__main__":
    unittest.main()
