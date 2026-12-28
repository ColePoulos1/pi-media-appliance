"""One numeric version per source revision, with a separate GitHub release per board."""
import json
import re


def numeric(version):
    return tuple(map(int, version.split(".")))


def history():
    import release
    from targets import FIRST_VERSION, TARGETS, VERSION

    rows = release.run("gh", "api", f"repos/{release.PROJECT}/releases?per_page=100",
                       "--paginate", "--jq", ".[] | [.tag_name, .target_commitish] | @tsv")
    versions = {}
    commits = {}
    tags = set()
    for row in rows.splitlines():
        tag, _, revision = row.partition("\t")
        version, _, target = tag.rpartition("-")
        if target not in TARGETS or not VERSION.fullmatch(version):
            continue
        release.require(re.fullmatch("[a-f0-9]{40}", revision) and
                        numeric(version) >= numeric(FIRST_VERSION),
                        f"Invalid release identity for {tag}")
        release.require(versions.setdefault(version, revision) == revision and
                        commits.setdefault(revision, version) == version and
                        (version, target) not in tags, f"Conflicting release history at {tag}")
        tags.add((version, target))
    return versions, commits, tags


def select(tip, requested, targets):
    """An explicit existing version pins its recorded source, even after the branch advances."""
    import release
    from targets import FIRST_VERSION, TARGETS, VERSION

    versions, commits, tags = history()
    revision = versions.get(requested, tip)
    if revision in commits:
        version = commits[revision]
        for number, board in tags:
            if number == version:
                tag = f"{number}-{board}"
                release.require(release.run("gh", "api", f"repos/{release.PROJECT}/commits/{tag}",
                                            "--jq", ".sha") == revision, f"Tag moved: {tag}")
    else:
        version = FIRST_VERSION
        if versions:
            major, minor, patch = max(map(numeric, versions))
            version = f"{major}.{minor}.{patch + 1}"
        release.require(re.fullmatch("[a-f0-9]{40}", revision), "Invalid release revision")
        comparison = release.run("gh", "api",
                                 f"repos/{release.PROJECT}/compare/{revision}...appliance",
                                 "--jq", ".status")
        release.require(comparison in ("identical", "ahead"),
                        "Release revision is no longer on origin/appliance")
    release.require(requested is None or requested == version,
                    f"Expected {requested}, GitHub selects {version}")
    for target in targets:
        release.require(target in TARGETS and VERSION.fullmatch(version), "Invalid target or version")
        release.require(all(numeric(number) <= numeric(version) for number, board in tags
                            if board == target), f"Refusing {target} downgrade")
    return version, revision, tags


def check_version(revision, requested, target):
    import release

    version, expected, _ = select(revision, requested, [target])
    release.require(revision == expected, f"{version} belongs to {expected}")
    return version


def publish(revision, version, target, sums):
    import release

    number, expected, tags = select(revision, version, [target])
    release.require((version, revision) == (number, expected), "Wrong release source")
    tag = f"{version}-{target}"
    notes = f"Coldi {tag} · {revision}\n\nPrivate distribution via the appliance updater.\n\n```\n{sums}```"
    if (version, target) in tags:
        info = json.loads(release.run("gh", "release", "view", tag, "-R", release.PROJECT, "--json",
                                      "name,body,targetCommitish,isDraft,assets"))
        release.require(info["targetCommitish"] == revision and info["name"] == tag and
                        info["body"].replace("\r\n", "\n").strip() == notes and
                        not info["isDraft"] and not info["assets"], "Conflicting GitHub release")
        return
    refs = release.run("gh", "api", f"repos/{release.PROJECT}/git/matching-refs/tags/{tag}",
                       "--jq", ".[].ref")
    release.require(f"refs/tags/{tag}" not in refs.splitlines(), "Tag already exists")
    print(release.run("gh", "release", "create", tag, "-R", release.PROJECT, "--target", revision,
                      "--title", tag, "--notes", notes))
