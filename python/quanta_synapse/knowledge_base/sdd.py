"""Set up and track SDD health suites in any repository.

sdd-init writes the SDD files of the testing template (kb_test_artifacts)
into a repository: the card runner, the measuring health cards and one facts
file per card. sdd-record stores the results of a run
(tests/sorrel/sdd/results.json, written by `make run`) with its health scores
in kb_sdd_runs, and sdd-status shows the latest health of every project or
the history of one.
"""

import hashlib
import json
import os
import subprocess
import time
import uuid

from . import schema

ARTIFACTS = "kb_test_artifacts"
RUNS = "kb_sdd_runs"
SDD_DIR = os.path.join("tests", "sorrel", "sdd")

# Shared tooling: identical in every project, replaced by `sdd-init --update`.
HEALTH_CARDS = [  # (artifact key prefix, card source, facts file)
    ("sdd-placeholders", "PlaceholdersCard.cpp", "placeholders.facts"),
    ("sdd-hardcoded-values", "HardcodedValuesCard.cpp", "hardcoded_values.facts"),
    ("sdd-source-length", "SourceLengthCard.cpp", "source_length.facts"),
    ("sdd-weak-assertions", "WeakAssertionsCard.cpp", "weak_assertions.facts"),
    ("sdd-error-handling", "ErrorHandlingCard.cpp", "error_handling.facts"),
    ("sdd-modularity", "ModularityCard.cpp", "modularity.facts"),
    ("sdd-maintainability", "MaintainabilityCard.cpp", "maintainability.facts"),
    ("sdd-legibility", "LegibilityCard.cpp", "legibility.facts"),
    ("sdd-health-selftest", "HealthSelfTestCard.cpp", "health_selftest.facts"),
]
TOOLING = {"sdd-card-runner-source", "sdd-makefile", "sdd-detect-facts", "sdd-gitignore",
           "sdd-health-header"} | {key + "-card" for key, _, _ in HEALTH_CARDS}

# artifact key -> path relative to the repository root. Files that are not
# tooling (restrictions, checkins, checkouts, facts files, local probes) belong
# to the project once written and are never replaced by --update.
INIT_FILES = [
    ("sdd-restrictions", "sdd_restrictions.md"),
    ("sdd-checkins", os.path.join(SDD_DIR, "sorrel_checkins.md")),
    ("sdd-checkouts", os.path.join(SDD_DIR, "sorrel_checkouts.md")),
    ("sdd-card-runner-source", os.path.join(SDD_DIR, "card_runner.cpp")),
    ("sdd-makefile", os.path.join(SDD_DIR, "Makefile")),
    ("sdd-detect-facts", os.path.join(SDD_DIR, "detect_facts.sh")),
    ("sdd-gitignore", os.path.join(SDD_DIR, ".gitignore")),
    ("sdd-health-header", os.path.join(SDD_DIR, "cards", "sdd_health.h")),
] + [(key + "-card", os.path.join(SDD_DIR, "cards", src)) for key, src, _ in HEALTH_CARDS] + [
    (key + "-facts", os.path.join(SDD_DIR, "facts", facts)) for key, _, facts in HEALTH_CARDS]
LOCAL_PROBES = os.path.join(SDD_DIR, "detect_facts.local.sh")
# Hashes of the tooling files as sdd-init wrote them, so --update can tell a
# locally edited file (backed up before replacing) from an untouched one.
MANIFEST = os.path.join(SDD_DIR, ".sdd-tooling.json")


def _sha(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()
LOCAL_PROBES_TEXT = """# Project-specific environment fact probes, sourced by detect_facts.sh (which is shared and
# may be updated from the knowledge base). Use the helpers:
#   fact <name> <value>      e.g.  fact backend_running "$(curl -sf localhost:8000/health >/dev/null && echo true || echo false)"
#   have <command>           prints true or false
"""


class SddError(Exception):
    pass


def init(kb, repo, force=False, dry_run=False, update=False):
    """Write the SDD files into repo. Returns (written, skipped_existing).

    update=True replaces existing shared tooling files with the knowledge
    base's current versions and leaves project-owned files alone.
    """
    if force and update:
        raise SddError("Use either --force (overwrite everything) or --update (tooling only)")
    repo = os.path.abspath(repo)
    if not os.path.isdir(repo):
        raise SddError(f"{repo} is not a directory")
    plan = []
    for artifact, rel in INIT_FILES:
        rows = kb.client.select(ARTIFACTS, {"artifact": artifact})
        if not rows:
            raise SddError(f"Artifact {artifact} is not in the knowledge base; install the testing "
                           "template (scripts/install_kb_template.sh testing_kb)")
        plan.append((rel, rows[0].get("skeleton", ""), artifact in TOOLING))
    plan.append((LOCAL_PROBES, LOCAL_PROBES_TEXT, False))
    manifest_path = os.path.join(repo, MANIFEST)
    try:
        with open(manifest_path, encoding="utf-8") as f:
            manifest = json.load(f)
    except (OSError, json.JSONDecodeError):
        manifest = {}  # older installs have no manifest: back up any difference
    tooling_paths = {rel for rel, _, tooling in plan if tooling}
    manifest = {rel: digest for rel, digest in manifest.items() if rel in tooling_paths}
    written, skipped = [], []
    for rel, content, tooling in plan:
        target = os.path.join(repo, rel)
        if os.path.exists(target) and not (force or (update and tooling)):
            skipped.append(rel)
            continue
        written.append(rel)
        if dry_run:
            continue
        final = content if content.endswith("\n") else content + "\n"
        if update and tooling and os.path.exists(target):
            with open(target, encoding="utf-8") as f:
                previous = f.read()
            edited_locally = _sha(previous) != manifest.get(rel) if rel in manifest else previous != final
            if edited_locally and previous != final:
                # Local changes to shared tooling would be lost: keep them next to it.
                with open(target + ".bak", "w", encoding="utf-8") as f:
                    f.write(previous)
                written[-1] = f"{rel} (local changes saved as {os.path.basename(rel)}.bak)"
        if tooling:
            manifest[rel] = _sha(final)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "w", encoding="utf-8") as f:
            f.write(final)
        if content.startswith("#!"):
            os.chmod(target, 0o755)
    if not dry_run:
        os.makedirs(os.path.join(repo, SDD_DIR, "facts"), exist_ok=True)
        with open(manifest_path, "w", encoding="utf-8") as f:
            json.dump(manifest, f, indent=2, sort_keys=True)
            f.write("\n")
    return written, skipped


def _ensure(kb):
    if RUNS not in kb.client.list_collections():
        kb.client.create_collection(RUNS)


def _git_commit(repo):
    try:
        out = subprocess.run(["git", "-C", repo, "rev-parse", "--short", "HEAD"], capture_output=True,
                             text=True, timeout=10)
        return out.stdout.strip() if out.returncode == 0 else ""
    except (OSError, subprocess.SubprocessError):
        return ""  # git missing or not a repository: the commit is optional


def record(kb, project, results_path, repo=None):
    """Store a card_runner --json result file. Returns the run id."""
    try:
        with open(results_path, encoding="utf-8") as f:
            results = json.load(f)
    except (OSError, json.JSONDecodeError) as e:
        raise SddError(f"Cannot read SDD results {results_path}: {e}") from e
    for key in ("passed", "failed", "skipped", "cards"):
        if key not in results:
            raise SddError(f"{results_path} is not card_runner --json output (no '{key}')")
    _ensure(kb)
    now = schema.utc_now()
    # Unique even for runs recorded within the same second (CI jobs, simulations);
    # recorded_ns orders them.
    run_id = f"sdd-{project}-{now.replace(':', '').replace('-', '')}-{uuid.uuid4().hex[:6]}"
    doc = {
        "project": project, "recorded_at": now, "recorded_ns": time.time_ns(), "passed": results["passed"], "failed": results["failed"],
        "skipped": results["skipped"], "not_runnable": results.get("not_runnable", 0),
        "outcome": "passed" if results["failed"] == 0 and results.get("not_runnable", 0) == 0 else "failed",
        "health": results.get("health"),
        "scores": json.dumps(results.get("scores", {}), sort_keys=True),
        "cards": [f"{c['name']}:{c['status']}" for c in results["cards"]],
        "failures": [f"{c['name']}: {c.get('detail', '')}" for c in results["cards"] if c["status"] != "passed"
                     and c["status"] != "skipped"],
        "commit": _git_commit(repo or os.path.dirname(os.path.abspath(results_path))),
    }
    if doc["health"] is None:
        del doc["health"]  # no card reported a score
    kb.client.put(RUNS, run_id, doc)
    return run_id


def scores(run):
    """The health scores of a recorded run as a dict."""
    try:
        return json.loads(run.get("scores") or "{}")
    except (TypeError, json.JSONDecodeError):
        return {}  # runs recorded before scores existed


def _order(run):
    return run["recorded_at"], run.get("recorded_ns") or 0  # runs recorded before recorded_ns: 0


def history(kb, project):
    """All recorded runs of a project, oldest first."""
    _ensure(kb)
    return sorted(kb.client.select(RUNS, {"project": project}), key=_order)


def status(kb, project=None):
    """Latest recorded run per project (or of one project)."""
    _ensure(kb)
    runs = kb.client.select(RUNS, {"project": project} if project else {})
    latest = {}
    for r in runs:
        if r["project"] not in latest or _order(r) > _order(latest[r["project"]]):
            latest[r["project"]] = r
    return [latest[p] for p in sorted(latest)]
