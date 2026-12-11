#!/usr/bin/env python3
"""Coverage report for quanta_synapse (written by scripts/coverage.sh).

    python3 scripts/coverage/report.py --python-data DIR --gcov-summary FILE [--json OUT] [--missing PATTERN]

Python: executable lines come from compiling each file under
python/quanta_synapse (docstrings excluded); executed lines from the
<pid>.json files that sitecustomize.py wrote. C++: the summary of
`gcov -n` for each source file. Standard library only.
"""

import argparse
import ast
import glob
import json
import os
import re
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PY_ROOT = os.path.join(REPO, "python", "quanta_synapse")


def executable_lines(path):
    with open(path, encoding="utf-8") as f:
        source = f.read()
    tree = ast.parse(source)
    docstrings = set()
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            body = node.body
            if body and isinstance(body[0], ast.Expr) and isinstance(getattr(body[0], "value", None), ast.Constant) \
                    and isinstance(body[0].value.value, str):
                docstrings.update(range(body[0].lineno, body[0].end_lineno + 1))
    lines, stack = set(), [compile(source, path, "exec")]
    while stack:
        code = stack.pop()
        for _, _, line in code.co_lines():
            if line:
                lines.add(line)
        stack.extend(c for c in code.co_consts if hasattr(c, "co_lines"))
    return lines - docstrings


def ranges(numbers):
    out, start, prev = [], None, None
    for n in sorted(numbers):
        if start is None:
            start = prev = n
        elif n == prev + 1:
            prev = n
        else:
            out.append(f"{start}-{prev}" if prev > start else str(start))
            start = prev = n
    if start is not None:
        out.append(f"{start}-{prev}" if prev > start else str(start))
    return ", ".join(out)


def python_coverage(data_dir):
    hits = {}
    for path in glob.glob(os.path.join(data_dir, "*.json")):
        with open(path, encoding="utf-8") as f:
            for name, lines in json.load(f).items():
                hits.setdefault(os.path.realpath(name), set()).update(lines)
    files = {}
    for path in sorted(glob.glob(os.path.join(PY_ROOT, "**", "*.py"), recursive=True)):
        lines = executable_lines(path)
        run = hits.get(os.path.realpath(path), set()) & lines
        files[os.path.relpath(path, REPO)] = {"lines": len(lines), "covered": len(run),
                                              "missing": sorted(lines - run)}
    return files


def cpp_coverage(summary_file):
    """Parses `gcov -n` output run in cpp/: keeps the project's sources (src/, tools/)."""
    files, current = {}, None
    with open(summary_file, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"File '(.+)'", line)
            if m:
                current = m.group(1)
                continue
            m = re.match(r"Lines executed:([\d.]+)% of (\d+)", line)
            if m and current and current.startswith(("src/", "tools/")):
                total = int(m.group(2))
                covered = round(float(m.group(1)) * total / 100)
                name = os.path.join("cpp", current)
                old = files.get(name)  # a source compiled into several objects: keep the best
                if not old or covered > old["covered"]:
                    files[name] = {"lines": total, "covered": covered}
            if m:
                current = None
    return files


def table(title, files):
    print(f"\n{title}")
    total = covered = 0
    for name, f in sorted(files.items()):
        total += f["lines"]
        covered += f["covered"]
        pct = 100.0 * f["covered"] / f["lines"] if f["lines"] else 100.0
        print(f"  {name:<58} {f['covered']:>5}/{f['lines']:<5} {pct:5.1f}%")
    pct = 100.0 * covered / total if total else 0.0
    print(f"  {'TOTAL':<58} {covered:>5}/{total:<5} {pct:5.1f}%")
    return {"lines": total, "covered": covered, "percent": round(pct, 1)}


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--python-data", required=True)
    p.add_argument("--gcov-summary")
    p.add_argument("--json", help="write the report as JSON")
    p.add_argument("--missing", help="list missing Python lines of files matching this substring")
    args = p.parse_args(argv)
    py = python_coverage(args.python_data)
    report = {"python": {"files": py, "total": table("Python (python/quanta_synapse)", py)}}
    if args.gcov_summary:
        cpp = cpp_coverage(args.gcov_summary)
        report["cpp"] = {"files": cpp, "total": table("C++ (cpp/src, cpp/tools)", cpp)}
    if args.missing:
        for name, f in sorted(py.items()):
            if args.missing in name and f["missing"]:
                print(f"\nmissing in {name}: {ranges(f['missing'])}")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump(report, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
