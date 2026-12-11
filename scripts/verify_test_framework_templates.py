#!/usr/bin/env python3
"""End-to-end check of the test framework templates.

For every stack (language/variant) it:
  1. installs the templates into a throwaway TissDB,
  2. scaffolds the stack from the knowledge base into a temporary project,
  3. runs the stack's install_cmd and test_cmd, then its documented bdd_cmd
     and coverage_cmd (when their tools are installed), which must succeed,
  4. breaks the project on purpose (a failing test or an undefined BDD step,
     as described in the template sources) and runs test_cmd again, which must
     fail.

Stacks whose tools are not installed are reported as SKIPPED, not passed.

    scripts/verify_test_framework_templates.py [--language go ...] [--keep] [--require-all]
"""

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEMPLATES = os.path.join(REPO, "knowledge_base", "templates", "test_frameworks")
sys.path.insert(0, os.path.join(REPO, "python"))

from quanta_synapse.knowledge_base import KBConfig, KnowledgeBase  # noqa: E402
from quanta_synapse.knowledge_base.scaffold import render, scaffold  # noqa: E402
from quanta_synapse.knowledge_base.sql_script import load_script_file, run_script  # noqa: E402

INSTALL_TIMEOUT = 900
TEST_TIMEOUT = 900


def find_tissdb():
    for candidate in (os.environ.get("QS_KB_TISSDB_BIN", ""),
                      os.path.join(REPO, ".kb", "bin", "tissdb"),
                      os.path.join(REPO, "..", "quanta_tissu", "tissdb", "build", "tissdb")):
        if candidate and os.access(candidate, os.X_OK):
            return os.path.abspath(candidate)
    sys.exit("TissDB binary not found; run scripts/install_knowledge_base.sh or set QS_KB_TISSDB_BIN")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def start_tissdb(binary, workdir):
    port = free_port()
    log = open(os.path.join(workdir, "tissdb.log"), "w")
    proc = subprocess.Popen([binary, "--port", str(port), "--data-dir", os.path.join(workdir, "data")],
                            cwd=workdir, stdout=log, stderr=subprocess.STDOUT)
    deadline = time.time() + 15
    while time.time() < deadline:
        try:
            urllib.request.urlopen(f"http://127.0.0.1:{port}/_health", timeout=1)
            return proc, port
        except OSError:
            if proc.poll() is not None:
                break
            time.sleep(0.2)
    proc.kill()
    sys.exit("TissDB did not start")


def stack_specs(languages):
    specs = []
    for lang in sorted(os.listdir(TEMPLATES)):
        path = os.path.join(TEMPLATES, lang, "template.json")
        if lang == "base" or not os.path.isfile(path):
            continue
        if languages and lang not in languages:
            continue
        with open(path, encoding="utf-8") as f:
            spec = json.load(f)
        for variant in spec["variants"]:
            specs.append((spec["language"], variant["variant"], variant["verify"]))
    return specs


def run(cmd, cwd, log_path, timeout):
    with open(log_path, "a", encoding="utf-8") as log:
        log.write(f"\n$ {cmd}\n")
        log.flush()
        try:
            return subprocess.run(cmd, shell=True, cwd=cwd, stdout=log, stderr=subprocess.STDOUT,
                                  timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            log.write(f"TIMEOUT after {timeout}s\n")
            return 124


def tail(path, lines=25):
    with open(path, encoding="utf-8", errors="replace") as f:
        return "".join(f.readlines()[-lines:])


def break_project(project_dir, breaker):
    path = os.path.join(project_dir, breaker["file"])
    with open(path, encoding="utf-8") as f:
        text = f.read()
    if "append" in breaker:
        text += breaker["append"]
    else:
        old, new = breaker["replace"]
        if old not in text:
            raise RuntimeError(f"cannot break {breaker['file']}: {old!r} not found")
        text = text.replace(old, new, 1)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def main():
    parser = argparse.ArgumentParser(description="Verify the test framework templates end to end.")
    parser.add_argument("--language", action="append", help="only this language (repeatable)")
    parser.add_argument("--keep", action="store_true", help="keep the temporary projects")
    parser.add_argument("--require-all", action="store_true", help="fail when a stack is skipped")
    args = parser.parse_args()

    workdir = tempfile.mkdtemp(prefix="tf_verify_")
    proc, port = start_tissdb(find_tissdb(), workdir)
    results = []
    try:
        kb = KnowledgeBase(KBConfig(port=port, database="tf_verify"))
        kb.ensure_schema()
        for name in sorted(os.listdir(TEMPLATES)):
            if name.endswith(".tissql"):
                run_script(kb, load_script_file(os.path.join(TEMPLATES, name)), log=lambda *_: None)

        for language, variant, verify in stack_specs(args.language):
            label = f"{language}/{variant}"
            missing = [tool for tool in verify["requires"] if shutil.which(tool) is None]
            if missing:
                results.append((label, "SKIPPED", "not installed: " + ", ".join(missing)))
                print(f"SKIPPED {label}: not installed: {', '.join(missing)}", flush=True)
                continue
            print(f"--- {label}", flush=True)
            project = os.path.join(workdir, f"{language}-{variant}", f"demo_{language}")
            result = scaffold(kb, language, project, variant=variant)
            stack, names = result["stack"], result["names"]
            log_path = os.path.join(workdir, f"{language}-{variant}.log")

            install = render(stack.get("install_cmd") or "", names)
            if install and run(install, project, log_path, INSTALL_TIMEOUT) != 0:
                results.append((label, "FAILED", "install_cmd failed"))
                print(f"FAILED {label}: install_cmd failed\n{tail(log_path)}", flush=True)
                continue
            test_cmd = render(stack["test_cmd"], names)
            if run(test_cmd, project, log_path, TEST_TIMEOUT) != 0:
                results.append((label, "FAILED", "test_cmd failed on the untouched skeleton"))
                print(f"FAILED {label}: test_cmd failed\n{tail(log_path)}", flush=True)
                continue
            # The other documented commands (bdd_cmd, coverage_cmd) must work too.
            check_failed = None
            for field in verify.get("checks", []):
                cmd = render(stack.get(field) or "", names)
                if not cmd:
                    continue
                needs = [t for t in verify.get("check_requires", {}).get(field, []) if shutil.which(t) is None]
                if needs:
                    print(f"  ({field} not run: missing {', '.join(needs)})", flush=True)
                    continue
                if run(cmd, project, log_path, TEST_TIMEOUT) != 0:
                    check_failed = field
                    break
            if check_failed:
                results.append((label, "FAILED", f"{check_failed} failed"))
                print(f"FAILED {label}: {check_failed} failed\n{tail(log_path)}", flush=True)
                continue
            break_project(project, verify["break"])
            if run(test_cmd, project, log_path, TEST_TIMEOUT) == 0:
                results.append((label, "FAILED", "test_cmd still passed after breaking the project"))
                print(f"FAILED {label}: suite cannot fail\n{tail(log_path)}", flush=True)
                continue
            results.append((label, "PASSED", f"{len(result['files'])} files; green, and red when broken"))
            print(f"PASSED {label}", flush=True)
    finally:
        proc.terminate()
        proc.wait(timeout=15)
        if args.keep:
            print(f"\nProjects and logs kept in {workdir}")
        else:
            shutil.rmtree(workdir, ignore_errors=True)

    print("\n--- Summary ---")
    for label, status, detail in results:
        print(f"{status:<8} {label:<22} {detail}")
    failed = any(s == "FAILED" for _, s, _ in results)
    skipped = any(s == "SKIPPED" for _, s, _ in results)
    return 1 if failed or (skipped and args.require_all) else 0


if __name__ == "__main__":
    sys.exit(main())
