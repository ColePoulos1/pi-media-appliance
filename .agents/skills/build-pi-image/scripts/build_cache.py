"""Reuse only verified LibreELEC dependencies, never a job's image or Kodi sources."""
import fcntl
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile


# The two host tools compile from the same source archive as Kodi.
PACKAGES = ("kodi", "JsonSchemaBuilder", "TexturePacker")
PARTS = (".stamps", "build", "install_pkg", "install_init", "toolchain")


def checksum(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def restore(root, archive, digest):
    # Extract away from the build tree. Even a killed restore must be resumable.
    if checksum(archive) != digest:
        raise ValueError("dependency checksum mismatch")
    with tempfile.TemporaryDirectory(dir=root) as staging:
        subprocess.run(["tar", "-xf", archive], cwd=staging, check=True)
        tree, = Path(staging).glob("build.*")
        if not all((tree / part).is_dir() for part in PARTS):
            raise ValueError("incomplete dependency tree")
        tree.rename(root / tree.name)


def save(root, archive, manifest, key):
    tree, = root.glob("build.*")
    excludes = []
    for package in PACKAGES:
        excludes.extend([f"--exclude={tree.name}/.stamps/{package}",
                         f"--exclude={tree.name}/toolchain/bin/{package}"])
        for part in ("build", "install_pkg", "install_init"):
            excludes.append(f"--exclude={tree.name}/{part}/{package}-*")
    with tempfile.TemporaryDirectory(dir=archive.parent) as staging:
        pending = Path(staging) / archive.name
        subprocess.run(["tar", "--format=posix", "-I", "zstd -1 -T1", "-cf", pending, *excludes,
                        *(tree.name + "/" + part for part in PARTS)], cwd=root, check=True)
        metadata = Path(staging) / manifest.name
        metadata.write_text(key + " " + checksum(pending) + "\n")
        # A crash between replacements leaves a checksum mismatch, never a partial hit.
        pending.replace(archive)
        metadata.replace(manifest)


def cache(action, root, directory, key):
    archive = directory / "dependencies.tar.zst"
    manifest = directory / "manifest"
    # Publish only a cold tree from this builder. Never repack a restored tree
    # or publish a partial job resumed with a different builder image.
    seed = root / ".dependency-seed"
    try:
        with (directory / "lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if action == "restore":
                if any(root.glob("build.*")):
                    print("Dependencies: resuming existing job")
                    return
                seed.write_text(key)
                fields = manifest.read_text().split() if manifest.exists() else []
                if len(fields) != 2 or fields[0] != key:
                    print("Dependencies: cold build")
                    return
                restore(root, archive, fields[1])
                seed.unlink()
                print("Dependencies: restored verified build tree")
            elif action == "save" and seed.exists() and seed.read_text() == key:
                save(root, archive, manifest, key)
                seed.unlink()
                print("Dependencies: saved verified build tree")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Dependencies: skipping {action}: {error}", file=sys.stderr)


if __name__ == "__main__":
    identity = Path("/job-tools/cache-key").read_text().strip() + os.environ["BUILDER_ID"]
    cache(sys.argv[1], Path("/build"), Path("/dependencies"), identity)
