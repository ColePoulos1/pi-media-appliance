import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import pipeline


class Pipeline(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name)
        self.enterContext(patch.multiple(pipeline, BASE=base, STATE=base / "state"))
        self.request = dict(revision="a" * 40, version="0.1.1", channel="testing", hours=24)

    def test_missing_cli_blocks_before_build(self):
        with patch.object(pipeline.shutil, "which", return_value=None), \
                patch.object(pipeline, "build") as build, self.assertRaises(SystemExit):
            pipeline.execute(self.request)
        build.assert_not_called()
        self.assertEqual(pipeline.current()["phase"], "blocked-preflight")

    def test_failed_build_cannot_publish(self):
        with patch.object(pipeline, "preflight"), patch.object(pipeline, "run") as run, \
                patch.object(pipeline, "build", side_effect=SystemExit), self.assertRaises(SystemExit):
            pipeline.execute(self.request)
        run.assert_not_called()
        self.assertEqual(pipeline.current()["phase"], "blocked-building")

    def test_interrupted_runner_reattaches(self):
        job = pipeline.job_path(self.request)
        job.mkdir()
        (job / "container-name").write_text("existing")
        (job / "revision").write_text(self.request["revision"])
        (pipeline.BASE / ("checkout-" + "a" * 12)).mkdir()
        with patch.object(pipeline.release, "run", side_effect=[self.request["revision"], "", "0"]), \
                patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "true")), \
                patch.object(pipeline, "run") as run:
            pipeline.build(self.request)
        self.assertEqual(len(run.call_args_list), 2)
        self.assertEqual(run.call_args_list[0].args[0].name, "status.sh")
        self.assertEqual(run.call_args.args[0], "sha256sum")

    def test_publish_recovery(self):
        with patch.object(pipeline, "preflight"), patch.object(pipeline, "build"), \
                patch.object(pipeline, "run", side_effect=[subprocess.CalledProcessError(1, "publish"),
                                                          None]) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                pipeline.execute(self.request)
            self.assertEqual(pipeline.current()["phase"], "blocked-publishing")
            pipeline.execute(pipeline.current())
            self.assertEqual(run.call_args_list[0], run.call_args_list[1])
            self.assertEqual(pipeline.current()["phase"], "complete")

    def test_launch_preserves_path(self):
        with patch.object(pipeline, "run") as run:
            pipeline.launch(self.request)
        self.assertIn("--setenv=PATH=" + os.environ["PATH"], run.call_args.args)


if __name__ == "__main__":
    unittest.main()
