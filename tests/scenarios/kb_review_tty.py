#!/usr/bin/env python3
"""Drives the interactive kb_review in a pseudo-terminal, as a person would.

    kb_review_tty.py <kb_review binary> <keep id> <duplicate id>

Checks the help screen, navigation, a merge with confirmation, filtering,
redrawing after the window is resized, and that quitting restores the
terminal. Prints PASS/FAIL lines; exits 1 on any failure.
"""

import fcntl
import os
import pty
import re
import select
import signal
import struct
import sys
import termios
import time

BINARY, KEEP, DUP = sys.argv[1:4]
ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
failures = 0


def resize(fd, rows, cols):
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))


pid, fd = pty.fork()
if pid == 0:
    os.execv(BINARY, [BINARY])
resize(fd, 30, 100)
os.kill(pid, signal.SIGWINCH)
output = b""


def read_for(seconds):
    global output
    end = time.time() + seconds
    while time.time() < end:
        ready, _, _ = select.select([fd], [], [], 0.05)
        if ready:
            try:
                chunk = os.read(fd, 65536)
            except OSError:
                return  # the pty closes (EIO) once kb_review has exited: nothing more to read
            if not chunk:
                return
            output += chunk


def screen():
    """The last drawn frame, without colours, as lines."""
    frame = output.decode("utf-8", "replace").split("\x1b[H")[-1]
    # the pty's output processing turns the application's \r\n into \r\r\n
    return [ANSI.sub("", line).replace("\r", "") for line in frame.split("\n")]


def wait_for(text, seconds=5):
    end = time.time() + seconds
    while time.time() < end:
        read_for(0.1)
        if any(text in line for line in screen()):
            return True
    return False


def send(keys, settle=0.15):
    os.write(fd, keys.encode())
    read_for(settle)


def check(what, ok):
    global failures
    print(f"{'PASS' if ok else 'FAIL'} {what}")
    if not ok:
        failures += 1
        print("    screen:\n      " + "\n      ".join(screen()[:30]))


check("opens on the findings view", wait_for("[1 Findings]") and wait_for("duplicate_entries"))
check("enters the alternate screen", b"\x1b[?1049h" in output)
send("?")
check("help lists the keys", wait_for("Changes ask for confirmation"))
send("x")
for _ in range(10):
    if any(line.startswith("> ") and "duplicate_entries" in line for line in screen()):
        break
    send("j")
check("moves the selection to the duplicate finding",
      any(line.startswith("> ") and "duplicate_entries" in line for line in screen()))
send("\r")
check("details show the merge hint", wait_for(f"Press m to merge into {KEEP}"))
send("m")
check("merge asks for confirmation", wait_for(f"Merge {DUP} into {KEEP}? (y/n)"))
send("y", settle=0.5)
check("merge reports success", wait_for(f"Merged 1 entries into {KEEP}."))
check("the merged finding is gone after the refresh", not any("duplicate_entries" in l for l in screen()))
send("2")
send("/")
send("quote")
send("\r")
check("entries view filters by text", wait_for("filter: quote") and wait_for("deprecated"))
send("M")
check("M opens the main menu", wait_for("Main Menu") and wait_for("Customize Settings"))
send("c")
check("c opens customization settings", wait_for("Customize Settings & Theme"))
send("\x1b")
send("Q")
send("jump\r")
send("4")
send("Q")
check("macro recording saves a macro", wait_for("Saved macro 'jump'"))
resize(fd, 20, 60)
os.kill(pid, signal.SIGWINCH)
read_for(0.6)
lines = [l for l in screen() if l]
check("redraws for a resized window", len(lines) == 20 and all(len(l) <= 60 for l in lines))
send("q", settle=0.3)
_, status = os.waitpid(pid, 0)
read_for(0.2)
check("q exits with status 0", os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0)
check("quitting restores the terminal (cursor shown, main screen back)",
      output.rstrip().endswith(b"\x1b[0m\x1b[?25h\x1b[?1049l"))
sys.exit(1 if failures else 0)
