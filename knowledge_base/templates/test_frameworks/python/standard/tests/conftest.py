"""Shared fixtures. pytest discovers this file automatically."""

import pytest

from {{project}} import Calculator


@pytest.fixture
def calculator():
    """A fresh calculator for every test: tests never share state."""
    return Calculator()


@pytest.fixture(autouse=True)
def _isolated_cwd(tmp_path, monkeypatch):
    """Run every test in its own empty directory so files written by one test
    (or by an earlier run) cannot affect another."""
    monkeypatch.chdir(tmp_path)
