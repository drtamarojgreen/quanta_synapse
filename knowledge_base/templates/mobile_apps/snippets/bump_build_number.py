#!/usr/bin/env python3
"""Increase the build number of a mobile app in every file that declares it.

    python3 bump_build_number.py app/build.gradle.kts ios/App.xcodeproj/project.pbxproj
    python3 bump_build_number.py pubspec.yaml --set 42
    python3 bump_build_number.py app/build.gradle --check     # only report the numbers

Recognised declarations (the first match in each file is used):
    Gradle (Groovy or Kotlin DSL)   versionCode 12 / versionCode = 12
    Flutter pubspec.yaml            version: 1.4.0+12
    Xcode project.pbxproj           CURRENT_PROJECT_VERSION = 12;   (every occurrence)
    Info.plist                      <key>CFBundleVersion</key> <string>12</string>

Stores reject a build number that is not higher than the last uploaded one, and
Android and iOS builds of one release should share it, so all files get the
same new number: one more than the highest number found. Exit status 1 if a
file declares no build number or the numbers differ under --check.
"""

import argparse
import re
import sys

# Each pattern captures the text before the number (pre) and the number (num).
PATTERNS = [
    re.compile(r"(?P<pre>\bversionCode\s*=?\s*)(?P<num>\d+)"),
    re.compile(r"(?P<pre>^version:\s*[^+\s]+\+)(?P<num>\d+)", re.M),
    re.compile(r"(?P<pre>\bCURRENT_PROJECT_VERSION\s*=\s*)(?P<num>\d+)"),
    re.compile(r"(?P<pre><key>CFBundleVersion</key>\s*<string>)(?P<num>\d+)"),
]


def find(text):
    for pattern in PATTERNS:
        matches = list(pattern.finditer(text))
        if matches:
            return pattern, matches
    return None, []


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("files", nargs="+")
    parser.add_argument("--set", type=int, help="use this build number instead of highest + 1")
    parser.add_argument("--check", action="store_true", help="report the numbers; fail if they differ")
    args = parser.parse_args(argv)
    texts, numbers = {}, {}
    for path in args.files:
        with open(path, encoding="utf-8") as f:
            texts[path] = f.read()
        pattern, matches = find(texts[path])
        if not matches:
            print(f"{path}: no build number found", file=sys.stderr)
            return 1
        numbers[path] = max(int(m.group("num")) for m in matches)
        print(f"{path}: {numbers[path]}")
    if args.check:
        return 0 if len(set(numbers.values())) == 1 else 1
    new = args.set if args.set is not None else max(numbers.values()) + 1
    if new <= max(numbers.values()):
        print(f"error: {new} is not higher than {max(numbers.values())}; stores would reject it", file=sys.stderr)
        return 1
    for path, text in texts.items():
        pattern, _ = find(text)
        text = pattern.sub(lambda m: m.group("pre") + str(new), text)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
    print(f"build number is now {new}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
