"""Line coverage for every Python process started under scripts/coverage.sh.

coverage.sh puts this directory first on PYTHONPATH, so Python imports this
module at startup in the test runner and in every subprocess it starts (the
CLI, scenario scripts). Lines executed in files under QS_COV_ROOT are written
to QS_COV_OUT/<pid>.json when the process exits. Standard library only.
"""

import atexit
import json
import os
import sys
import threading

_ROOT = os.environ.get("QS_COV_ROOT")
_OUT = os.environ.get("QS_COV_OUT")

if _ROOT and _OUT:
    _ROOT = os.path.abspath(_ROOT)
    _CWD = os.getcwd()
    _hits = {}

    def _record(frame):
        _hits.setdefault(frame.f_code.co_filename, set()).add(frame.f_lineno)

    def _local(frame, event, arg):
        if event == "line":
            _record(frame)
        return _local

    def _global(frame, event, arg):
        name = frame.f_code.co_filename
        if not os.path.isabs(name):
            name = os.path.join(_CWD, name)
        if name.startswith(_ROOT):
            return _local
        return None

    @atexit.register
    def _save():
        sys.settrace(None)
        data = {os.path.abspath(os.path.join(_CWD, f)): sorted(lines) for f, lines in _hits.items()}
        os.makedirs(_OUT, exist_ok=True)
        with open(os.path.join(_OUT, f"{os.getpid()}.json"), "w", encoding="utf-8") as fh:
            json.dump(data, fh)

    sys.settrace(_global)
    threading.settrace(_global)
