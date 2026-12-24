import hashlib
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import archives


class Archives(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.path = root / "fixture.tar"
        self.cache = root / "cache"
        self.cache.mkdir()
        self.sha = hashlib.sha256(b"good").hexdigest()
        self.args = self.path, self.sha, "first", "second", self.cache, root / "history"

    def test_recover_and_reuse(self):
        def download(url, path):
            path.write_bytes(b"wrong" if url == "first" else b"good")
            return True

        (self.cache / self.sha).write_bytes(b"corrupt")
        with patch.object(archives, "download", side_effect=download):
            self.assertEqual(archives.fetch(*self.args), "second")
        self.path.write_bytes(b"changed")
        with patch.object(archives, "download", side_effect=AssertionError):
            archives.fetch(*self.args)
        self.assertEqual(self.path.read_bytes(), b"good")

    def test_bounded_backoff(self):
        with patch.object(archives, "download", return_value=False) as get, \
                patch.object(archives.time, "sleep") as delay, self.assertRaises(SystemExit):
            archives.fetch(*self.args)
        self.assertEqual(get.call_count, 6)
        self.assertEqual([call.args[0] for call in delay.call_args_list], [15, 60])
        self.assertFalse(self.path.exists())

    def test_reject_all_mismatches(self):
        def wrong(url, path):
            path.write_bytes(b"wrong")
            return True

        with patch.object(archives, "download", side_effect=wrong) as get, self.assertRaises(SystemExit):
            archives.fetch(*self.args)
        self.assertEqual(get.call_count, 2)
        self.assertFalse((self.cache / self.sha).exists())
        self.assertFalse(self.path.exists())


if __name__ == "__main__":
    unittest.main()
