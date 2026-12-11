#!/usr/bin/env python3
"""Run every test with the standard library only.

    python3 run_tests.py            # all tests
    python3 run_tests.py -k divide  # tests whose name contains "divide"

Exits with status 1 if a test fails or if no test was found (a misnamed test
file must not look like success).
"""

import os
import sys
import unittest

ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(ROOT, "src"))


def main(argv):
    loader = unittest.TestLoader()
    if len(argv) >= 2 and argv[0] == "-k":
        loader.testNamePatterns = [f"*{argv[1]}*"]
    suite = loader.discover(os.path.join(ROOT, "tests"))
    if suite.countTestCases() == 0:
        print("No tests found.", file=sys.stderr)
        return 1
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
