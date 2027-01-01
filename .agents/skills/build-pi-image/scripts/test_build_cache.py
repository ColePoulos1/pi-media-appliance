"""Offline snapshot tests using GNU tar and zstd, as in the Jammy builder."""
from contextlib import ExitStack, redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import build_cache


class BuildCache(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.cache = self.base / "cache"
        self.cache.mkdir()
        self.job = self.base / "cold"
        self.job.mkdir()
        self.tree = self.job / "build.fixture"
        self.output = StringIO()
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(redirect_stdout(self.output))
        stack.enter_context(redirect_stderr(self.output))

    def seed(self):
        build_cache.cache("restore", self.job, self.cache, "pi5")
        self.assertFalse(self.tree.exists())
        for part in build_cache.PARTS:
            (self.tree / part).mkdir(parents=True)
        for path in (".stamps/linux/build_target", "build/linux-1/kernel",
                     "install_pkg/linux-1/module", "toolchain/bin/gcc",
                     "image/system/secret", ".threads/history", ".ccache/object",
                     "build/kodi-1/source", ".stamps/kodi/build_target",
                     "install_pkg/kodi-1/binary", "toolchain/bin/TexturePacker",
                     "build/TexturePacker-0/tool", ".stamps/JsonSchemaBuilder/build_host",
                     "toolchain/bin/JsonSchemaBuilder"):
            file = self.tree / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("fixture")
        (self.tree / "toolchain/bin/cc").symlink_to("gcc")
        build_cache.cache("save", self.job, self.cache, "pi5")
        self.assertTrue((self.cache / "manifest").exists())

    def restore(self, key="pi5"):
        job = self.base / "next"
        job.mkdir(exist_ok=True)
        build_cache.cache("restore", job, self.cache, key)
        return job / self.tree.name

    def test_cold_then_warm_and_resume(self):
        self.seed()
        tree = self.restore()
        self.assertEqual({str(p.relative_to(tree)) for p in tree.rglob("*") if p.is_file()},
                         {".stamps/linux/build_target", "build/linux-1/kernel",
                          "install_pkg/linux-1/module", "toolchain/bin/gcc", "toolchain/bin/cc"})
        self.assertTrue((tree / "toolchain/bin/cc").is_symlink())
        (tree / "toolchain/bin/gcc").write_text("resumed")
        self.restore()
        self.assertEqual((tree / "toolchain/bin/gcc").read_text(), "resumed")
        with patch.object(build_cache, "save") as save:
            build_cache.cache("save", tree.parent, self.cache, "pi5")
            save.assert_not_called()

    def test_mismatched_identity(self):
        self.seed()
        self.assertFalse(self.restore("pi3").exists())
        self.assertFalse(self.restore("different-builder").exists())
        self.assertTrue(self.restore().exists())

    def test_corrupt_archive_falls_back(self):
        self.seed()
        (self.cache / "dependencies.tar.zst").write_bytes(b"broken")
        self.assertFalse(self.restore().exists())
        self.assertIn("checksum mismatch", self.output.getvalue())

    def test_interrupted_extraction_leaves_no_partial_build(self):
        self.seed()

        def fail_after_one_directory(command, cwd, check):
            (Path(cwd) / self.tree.name).mkdir()
            raise OSError("extraction failed")

        with patch.object(build_cache.subprocess, "run", side_effect=fail_after_one_directory):
            self.assertFalse(self.restore().exists())
        self.assertTrue(self.restore().exists())

    def test_failed_save_preserves_previous_cache(self):
        self.seed()
        self.restore("new-recipe")
        with patch.object(build_cache, "save", side_effect=OSError("full")):
            build_cache.cache("save", self.base / "next", self.cache, "new-recipe")
        self.assertTrue(self.restore().exists())

    def test_no_publication_after_builder_change_on_resume(self):
        build_cache.cache("restore", self.job, self.cache, "original")
        self.tree.mkdir()
        build_cache.cache("restore", self.job, self.cache, "different")
        with patch.object(build_cache, "save") as save:
            build_cache.cache("save", self.job, self.cache, "different")
            save.assert_not_called()


if __name__ == "__main__":
    unittest.main()
