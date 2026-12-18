"""Run offline with Python 3.11+, OpenSSL, libcurl development headers and g++."""
from pathlib import Path
import contextlib
import io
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

        def fake_run(*args):
            if str(args[0]).endswith("status.sh"):
                return "Verified artifacts in fixture"
            if args[0] == "git":
                return str(number)
            if args[1] == "api":
                return revision if "commits" in args[2] else ""
            self.assertEqual(args[1:3], ("release", "create"))
            self.assertNotIn("abcdef", args[-1])
            self.assertNotIn(str(target), str(args))
            return "fixture"

        real_run = subprocess.run

        def local_only(args, **kwargs):
            if args[0] == "gh":
                self.assertEqual(args[1:3], ["release", "view"])
                return subprocess.CompletedProcess(args, 1)
            return real_run(args, **kwargs)

        with patch.object(release, "run", fake_run), patch.object(subprocess, "run", local_only):
            (tmp / "tools/test-ssh.pub").touch()
            with self.assertRaises(SystemExit):
                release.publish(tmp)
            (tmp / "tools/test-ssh.pub").unlink()
            self.assertEqual(release.publish(tmp), number)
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
            self.assertIn("1 distinct recipients, 1 verified devices, 1 running devices", lines.getvalue())
        with self.assertRaises(urllib.error.HTTPError) as error:
            urllib.request.urlopen(req, context=tls)
        self.assertEqual(error.exception.code, 403)


if __name__ == "__main__":
    unittest.main()
