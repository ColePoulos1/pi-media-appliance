import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import pipeline
import release
import versions


class Pipeline(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name)
        self.enterContext(patch.multiple(pipeline, BASE=base, STATE=base / "state"))
        self.request = dict(revision="a" * 40, version="0.2.0", channel="testing", hours=24,
                            target="pi3", targets={"pi3": {"phase": "pending"}})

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
        (job / "prepared").touch()
        (job / "tools").mkdir()
        (job / "tools/update-version").write_text(self.request["version"])
        (job / "target").write_text("pi3")
        (job / "container-name").write_text("existing")
        (job / "revision").write_text(self.request["revision"])
        (pipeline.BASE / ("checkout-" + "a" * 12)).mkdir()
        for state in ("running 0", "exited 0"):
            with self.subTest(state=state), \
                    patch.object(release, "run", side_effect=[self.request["revision"], "", "0"]), \
                    patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0, state)), \
                    patch.object(pipeline, "run") as run:
                pipeline.build(self.request)
            self.assertEqual(len(run.call_args_list), 2)
            self.assertEqual(run.call_args_list[0].args[0].name, "status.sh")
            self.assertEqual(run.call_args.args[0], "sha256sum")

    def test_interrupted_preparation_keeps_partial_job(self):
        job = pipeline.job_path(self.request)
        job.mkdir()
        (job / "target").write_text("pi3")
        (pipeline.BASE / ("checkout-" + "a" * 12)).mkdir()

        def start(script, *args, **kwargs):
            if isinstance(script, Path) and script.name == "build.sh":
                self.assertEqual(args[:6], ("start", job, "--target", "pi3", "--version", "0.2.0"))
                job.mkdir()
                (job / "container-name").write_text("new")

        with patch.object(release, "run", side_effect=[self.request["revision"], "", "0"]), \
                patch.object(pipeline, "run", start):
            pipeline.build(self.request)
        self.assertEqual(next(job.parent.glob(job.name + "-incomplete-*/target")).read_text(), "pi3")

    def test_publish_recovery(self):
        with patch.object(pipeline, "preflight"), patch.object(pipeline, "build") as build, \
                patch.object(pipeline, "run", side_effect=[subprocess.CalledProcessError(1, "publish"),
                                                          None]) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                pipeline.execute(self.request)
            self.assertEqual(pipeline.current()["phase"], "blocked-publishing")
            pipeline.execute(pipeline.current())
            build.assert_called_once()
            self.assertEqual(run.call_args_list[0], run.call_args_list[1])
            self.assertEqual(pipeline.current()["phase"], "complete")

    def test_launch_preserves_path(self):
        with patch.object(pipeline, "run") as run:
            pipeline.launch(self.request)
        self.assertIn("--setenv=PATH=" + os.environ["PATH"], run.call_args.args)

    def test_combined_recovery(self):
        self.request["targets"]["pi5"] = {"phase": "pending"}
        built = []

        def build(request):
            built.append(pipeline.job_path(request).name)
            if len(built) == 2:
                raise SystemExit("interrupted")

        with patch.object(pipeline, "preflight"), patch.object(pipeline, "build", build), \
                patch.object(pipeline, "run") as publish:
            with self.assertRaises(SystemExit):
                pipeline.execute(self.request)
            saved = pipeline.current()
            self.assertEqual(saved["targets"]["pi3"]["phase"], "complete")
            self.assertEqual(saved["targets"]["pi5"]["phase"], "blocked-building")
            pipeline.execute(saved)
            self.assertEqual(built, ["release-" + board + "-" + "a" * 12
                                     for board in ("pi3", "pi5", "pi5")])
            self.assertEqual([call.args[call.args.index("--target") + 1]
                              for call in publish.call_args_list], ["pi3", "pi5"])
            self.assertTrue(pipeline.complete(pipeline.current()))

    def test_wrong_job(self):
        job = pipeline.job_path(self.request)
        job.mkdir()
        (job / "revision").write_text(self.request["revision"])
        (job / "target").write_text("pi5")
        (pipeline.BASE / ("checkout-" + "a" * 12)).mkdir()
        with patch.object(release, "run", side_effect=[self.request["revision"], ""]), \
                self.assertRaisesRegex(SystemExit, "Different job target"):
            pipeline.build(self.request)


class GitHub(unittest.TestCase):
    """In-memory GitHub API, no credentials, network, or systemd."""

    def setUp(self):
        self.tip = "a" * 40
        self.tags = {"0.1.2": "legacy", "appliance-123": "legacy", "9.9.9": "legacy"}
        self.releases = {}
        self.ancestors = set()
        self.enterContext(patch.object(release, "run", self.github))

    def github(self, tool, *args):
        if tool == "git":
            if args[0] == "fetch":
                return ""
            self.assertEqual(args, ("rev-parse", "FETCH_HEAD"))
            return self.tip
        self.assertEqual(tool, "gh")
        if args[0] == "api":
            path = args[1]
            if "/releases?" in path:
                self.assertIn("--paginate", args)
                return "\n".join(f"{tag}\t{rev}" for tag, rev in self.tags.items())
            if "/git/matching-refs/" in path:
                return ""
            if "/compare/" in path:
                revision, branch = path.split("/")[-1].split("...")
                self.assertEqual(branch, "appliance")
                self.assertEqual(args[2:], ("--jq", ".status"))
                if revision == self.tip:
                    return "identical"
                return "ahead" if revision in self.ancestors else "diverged"
            self.assertIn("/commits/", path)
            return self.tip if path.endswith("/appliance") else self.tags[path.split("/")[-1]]
        self.assertEqual(args[0], "release")
        tag = args[2]
        if args[1] == "view":
            return json.dumps(self.releases[tag])
        self.assertEqual(args[1], "create")
        self.assertNotIn(tag, self.tags)
        self.assertEqual(args[args.index("--title") + 1], tag)
        self.tags[tag] = args[args.index("--target") + 1]
        self.releases[tag] = dict(name=tag, targetCommitish=self.tags[tag], isDraft=False,
                                  assets=[], body=args[args.index("--notes") + 1])
        return "created"

    def test_automatic_skips_and_backfill(self):
        self.assertEqual(versions.check_version(self.tip, None, "pi3"), "0.2.0")
        versions.publish(self.tip, "0.2.0", "pi3", "sums\n")
        self.tip = "b" * 40
        versions.publish(self.tip, "0.2.1", "pi3", "new\n")
        self.assertEqual(versions.select(self.tip, "0.2.0", ["pi5"])[1], "a" * 40)
        with self.assertRaises(SystemExit):
            versions.publish(self.tip, "0.2.0", "pi5", "sums\n")
        versions.publish("a" * 40, "0.2.0", "pi5", "different\n")
        self.assertEqual(self.tags["0.2.0-pi5"], self.tags["0.2.0-pi3"])
        with self.assertRaisesRegex(SystemExit, "downgrade"):
            versions.check_version("a" * 40, "0.2.0", "pi3")
        self.tip = "c" * 40
        self.assertEqual(versions.check_version(self.tip, None, "pi5"), "0.2.2")
        versions.publish(self.tip, "0.2.2", "pi5", "newer\n")
        self.assertNotIn("0.2.1-pi5", self.tags)
        with self.assertRaises(SystemExit):
            versions.check_version("b" * 40, "0.2.1", "pi5")

    def test_numeric_order_and_conflicts(self):
        self.tags.update({"0.2.10-pi3": "c" * 40, "0.2.9-pi5": "b" * 40})
        self.assertEqual(versions.check_version(self.tip, None, "pi5"), "0.2.11")
        with self.assertRaises(SystemExit):
            versions.check_version(self.tip, "0.2.12", "pi5")
        with self.assertRaises(SystemExit):
            versions.check_version("f" * 40, None, "pi5")
        self.tags["0.2.10-pi5"] = "b" * 40
        with self.assertRaisesRegex(SystemExit, "Conflicting"):
            versions.check_version(self.tip, None, "pi5")

    def test_publishing_pinned_revision_after_branch_advances(self):
        version, revision, _ = versions.select(self.tip, None, ["pi5"])
        self.ancestors.add(revision)
        self.tip = "b" * 40
        self.assertEqual(versions.check_version(revision, version, "pi5"), version)
        self.ancestors.clear()
        with self.assertRaisesRegex(SystemExit, "no longer on origin/appliance"):
            versions.publish(revision, version, "pi5", "sums\n")
        self.assertNotIn(f"{version}-pi5", self.tags)
        self.ancestors.add(revision)
        versions.publish(revision, version, "pi5", "sums\n")
        self.assertEqual(self.tags[f"{version}-pi5"], revision)

    def test_retries_and_artifact_identity(self):
        for board in ("pi3", "pi5"):
            for _ in range(2):
                versions.publish(self.tip, "0.2.0", board, "sums\n")
            with self.assertRaisesRegex(SystemExit, "Conflicting"):
                versions.publish(self.tip, "0.2.0", board, "changed\n")
        self.assertEqual(len(self.releases), 2)

    def test_start_both_and_backfill(self):
        with tempfile.TemporaryDirectory() as tmp, \
                patch.multiple(pipeline, BASE=Path(tmp), STATE=Path(tmp) / "state"), \
                patch.object(pipeline, "launch") as launch:
            with patch("sys.argv", ["pipeline.py", "start", "--target", "both"]):
                pipeline.main()
            request = launch.call_args.args[0]
            self.assertEqual(list(request["targets"]), ["pi5", "pi3"])
            self.assertEqual(request["version"], "0.2.0")
            self.tags["0.2.0-pi3"] = "b" * 40
            with patch("sys.argv", ["pipeline.py", "start", "--version", "0.2.0",
                                    "--target", "pi5"]):
                pipeline.main()
            self.assertEqual(launch.call_args.args[0]["revision"], "b" * 40)


if __name__ == "__main__":
    unittest.main()
