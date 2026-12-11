#!/usr/bin/env python3
"""Dependency checks behind card measure_project_structure (see sdd_restrictions.md).

    python3 static_checks.py <check> [repo-dir]

Checks: stdlib-only, cpp-dependency-free. Each prints one line per violation
and exits 1, or prints a confirmation and exits 0. Silent exception handlers,
placeholders and hard-coded values are measured by the health cards.
"""

import ast
import os
import re
import sys

# Default repository root: this file is <repo>/tests/sorrel/sdd/support/static_checks.py
REPO = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else
                       os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
if not os.path.isdir(os.path.join(REPO, "python", "quanta_synapse")) and len(sys.argv) <= 2:
    sys.exit(f"repository root not found (looked in {REPO})")
SKIP_DIRS = {".git", ".kb", "build", "node_modules", "__pycache__", ".venv", "vendor"}


def files(roots, extensions):
    for root in roots:
        base = os.path.join(REPO, root)
        if os.path.isfile(base):
            yield base
            continue
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
            for name in filenames:
                if extensions is None or os.path.splitext(name)[1] in extensions:
                    yield os.path.join(dirpath, name)


def rel(path):
    return os.path.relpath(path, REPO)


def check_stdlib_only():
    """Every module imported by python/quanta_synapse is in the standard library."""
    stdlib = getattr(sys, "stdlib_module_names", None)
    if stdlib is None:
        print("needs Python 3.10+ (sys.stdlib_module_names)")
        return False
    bad = []
    for path in files(["python/quanta_synapse"], {".py"}):
        tree = ast.parse(open(path, encoding="utf-8").read(), filename=path)
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                names = [a.name for a in node.names]
            elif isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
                names = [node.module]
            else:
                continue
            for name in names:
                top = name.split(".")[0]
                if top != "quanta_synapse" and top not in stdlib:
                    bad.append(f"{rel(path)}:{node.lineno}: import {name}")
    print("\n".join(bad) or "only standard-library imports")
    return not bad


CPP_STANDARD = set("""algorithm any array atomic bitset cassert cctype cerrno cfloat chrono climits cmath
condition_variable cstddef cstdint cstdio cstdlib cstring ctime deque exception filesystem fstream functional
initializer_list iomanip ios iostream istream iterator limits list map memory mutex numeric optional ostream
queue random ratio regex csignal set sstream stack stdexcept string string_view system_error thread tuple type_traits
typeinfo unordered_map unordered_set utility variant vector""".split())
POSIX = {"arpa/inet.h", "netdb.h", "netinet/in.h", "poll.h", "sys/socket.h", "sys/types.h", "sys/wait.h",
         "unistd.h", "fcntl.h", "signal.h", "sys/stat.h", "termios.h", "sys/ioctl.h"}


def check_cpp_dependency_free():
    """C++ code includes only the standard library, POSIX and its own headers."""
    bad = []
    roots = ["cpp/include/knowledge_base", "cpp/src/knowledge_base", "cpp/tools", "cpp/tests",
             "tests/sorrel/sdd"]
    for path in files(roots, {".h", ".hpp", ".cpp"}):
        for lineno, line in enumerate(open(path, encoding="utf-8"), 1):
            m = re.match(r'\s*#\s*include\s*([<"])([^>"]+)[>"]', line)
            if not m:
                continue
            kind, header = m.groups()
            if kind == '"':
                local = os.path.join(os.path.dirname(path), header)
                project_header = os.path.join(REPO, "cpp", "include", header)  # QuantaSynapse.h, Signal.h, ...
                if os.path.exists(local) or os.path.exists(project_header) or header.startswith("knowledge_base/"):
                    continue
            elif header in CPP_STANDARD or header in POSIX:
                continue
            bad.append(f"{rel(path)}:{lineno}: #include {kind}{header}")
    print("\n".join(bad) or "only standard, POSIX and project headers")
    return not bad


CHECKS = {"stdlib-only": check_stdlib_only, "cpp-dependency-free": check_cpp_dependency_free}

if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] not in CHECKS:
        sys.exit(f"usage: static_checks.py <{'|'.join(CHECKS)}> [repo-dir]")
    sys.exit(0 if CHECKS[sys.argv[1]]() else 1)
