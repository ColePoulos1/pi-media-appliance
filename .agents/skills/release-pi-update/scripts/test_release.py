"""Run offline with Python 3.11+, OpenSSL, libcurl development headers and g++."""
from pathlib import Path
import contextlib
import io
import json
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


class TestUpdate(unittest.TestCase):
    def test_release_versions(self):
        old = "appliance-1704067200\tlegacy"
        with patch.object(release, "run", return_value=old):
            self.assertEqual(release.next_version("new"), "0.1.0")
        history = f"{old}\n0.1.9\tfirst\n0.1.10\tsecond\n0.1.2\tthird"
        with patch.object(release, "run", return_value=history):
            self.assertEqual(release.next_version("new"), "0.1.11")
            self.assertEqual(release.next_version("second"), "0.1.10")
            with self.assertRaises(SystemExit):
                release.check_version("new", "0.1.10")

    def test_legacy_tag(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(release, "ROOT", Path(tmp)):
            folder = Path(tmp) / "1704067200"
            folder.mkdir()
            (folder / "stable").write_text("sig\nRPi5.aarch64 stable 1704067200 rev 6 sha\n")
            self.assertEqual(release.release_tag(1704067200), "appliance-1704067200")

    def test_distribution(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.work(Path(tmp))

    def work(self, tmp):
        server = release.http.server.ThreadingHTTPServer(("127.0.0.1", 0), release.Handler)
        self.addCleanup(server.server_close)
        url = f"https://127.0.0.1:{server.server_port}" + release.PREFIX
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ed25519", "-nodes", "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", "key.pem", "-out", "cert.pem"], cwd=tmp, check=True)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(tmp / "cert.pem", tmp / "key.pem")
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.shutdown)
        with patch.object(release, "ROOT", tmp / "host"), patch.object(release, "endpoint", return_value=url):
            self.exercise(tmp, url)

    def exercise(self, tmp, url):
        release.initialize()
        release.enroll("fixture", "stable")
        config = release.ROOT / "fixture.conf"
        system = tmp / "system"
        system.mkdir()
        (system / "appliance-update-version").write_text("1704067200")
        device = tmp / "storage/.config/appliance-update.conf"
        device.parent.mkdir(parents=True)
        shutil.copy(config, device)
        shutil.copy(config, tmp / "device.conf")
        revision = "a" * 40
        number = 1704067201
        target = tmp / "LibreELEC/target"
        target.mkdir(parents=True)
        (tmp / "tools").mkdir()
        for path, value in {"tools/update-version": str(number), "revision": revision,
                            "evaluation": "no", "catalog-mode": "online",
                            "provenance": "Test SSH off"}.items():
            (tmp / path).write_text(value)
        sums = ""
        for suffix in (".img.gz", ".tar"):
            artifact = target / ("LibreELEC-RPi5.aarch64-fixture-" + revision[:12] + suffix)
            artifact.write_bytes(b"abcdef")
            sums += f"{release.digest(artifact)}  {artifact.name}\n"
        (target / "SHA256SUMS.appliance").write_text(sums)

        created = []

        def fake_run(*args):
            if str(args[0]).endswith("status.sh"):
                return "Verified artifacts in fixture"
            if args[0] == "git":
                return str(number)
            if args[1] == "api":
                return revision if "commits" in args[2] else ""
            self.assertEqual(args[1:3], ("release", "create"))
            self.assertEqual(args[3], "0.1.0")
            self.assertEqual(args[args.index("--title") + 1], "0.1.0")
            created.append(dict(body=args[-1], targetCommitish=revision, isDraft=False))
            self.assertNotIn("abcdef", args[-1])
            self.assertNotIn(str(target), str(args))
            return "fixture"

        real_run = subprocess.run

        def local_only(args, **kwargs):
            if args[0] == "gh":
                self.assertEqual(args[1:3], ["release", "view"])
                if created:
                    return subprocess.CompletedProcess(args, 0, json.dumps(created[0]))
                return subprocess.CompletedProcess(args, 1)
            return real_run(args, **kwargs)

        with patch.object(release, "run", fake_run), patch.object(subprocess, "run", local_only):
            (tmp / "tools/test-ssh.pub").touch()
            with self.assertRaises(SystemExit):
                release.publish(tmp)
            (tmp / "tools/test-ssh.pub").unlink()
            with self.assertRaises(SystemExit):
                release.publish(tmp, "0.1.1")
            self.assertFalse(created)
            self.assertEqual(release.publish(tmp, "0.1.0"), number)
            with self.assertRaises(SystemExit):
                release.publish(tmp, "0.1.1")
            self.assertEqual(release.publish(tmp, "0.1.0"), number)
            self.assertEqual(len(created), 1)
            for channel in ("stable", "testing"):
                self.assertTrue((release.ROOT / str(number) / channel).read_text().endswith(" 0.1.0\n"))
        release.activate(number, "stable")
        with self.assertRaises(SystemExit):
            release.activate(number - 1, "stable")
        tls = ssl.create_default_context(cafile=str(tmp / "cert.pem"))
        with self.assertRaises(urllib.error.HTTPError) as error:
            urllib.request.urlopen(url + "/v1/latest", context=tls)
        self.assertEqual(error.exception.code, 401)
        token = config.read_text().splitlines()[1]
        headers = {"Authorization": "Bearer " + token}
        req = urllib.request.Request(url + f"/v1/{number}.tar", headers=headers)
        with urllib.request.urlopen(req, context=tls) as response:
            self.assertEqual(response.read(), b"abcdef")
        subprocess.run(["g++", "-std=c++17", "-DTARGET_LINUX", "-I", release.REPO / "xbmc",
                        Path(__file__).with_name("test_client.cpp").resolve(), "-o", tmp / "client",
                        "-lcrypto", "-lcurl", "-pthread"], check=True)
        subprocess.run([tmp / "client"], cwd=tmp, check=True, timeout=30)
        with release.database() as db:
            self.assertEqual(dict(db.execute("SELECT kind,requests FROM events")),
                             {"full": 1, "resumed": 2, "verified": 2, "installed": 1})
            db.execute("UPDATE devices SET digest=NULL")
        with self.assertRaises(SystemExit):
            release.enroll("fixture", "stable")
        with patch.object(release, "active", return_value=False), contextlib.redirect_stdout(io.StringIO()) as lines:
            release.status()
            self.assertIn("stable 0.1.0 " + revision, lines.getvalue())
            self.assertIn("Release 0.1.0:", lines.getvalue())
            self.assertIn("1 distinct recipients, 1 verified devices, 1 running devices", lines.getvalue())
        with self.assertRaises(urllib.error.HTTPError) as error:
            urllib.request.urlopen(req, context=tls)
        self.assertEqual(error.exception.code, 403)


if __name__ == "__main__":
    unittest.main()
