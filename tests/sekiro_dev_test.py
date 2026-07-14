#!/usr/bin/env python3
"""Tests for tools/sekiro_dev.ps1 — real PowerShell subprocess, no mocking."""

from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import unittest

REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
SCRIPT = REPOSITORY_ROOT / "tools" / "sekiro_dev.ps1"
POWERSHELL = str(
    Path(os.environ["SystemRoot"])
    / "System32"
    / "WindowsPowerShell"
    / "v1.0"
    / "powershell.exe"
)

EXPECTED_TOOLS = frozenset({
    "reclass", "procdump", "witchybnd", "dsanimstudio", "darkscript3",
    "smithbox", "x64dbg", "me3", "windbg", "renderdoc", "wireshark",
    "cheatengine",
})

BASE_ARGS = [POWERSHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(SCRIPT)]


class SekiroDevTest(unittest.TestCase):
    """Real-process tests for the dev-tools PowerShell wrapper."""

    def test_status_returns_all_tool_entries(self) -> None:
        """status action emits JSON array covering every expected tool."""
        result = subprocess.run(
            [*BASE_ARGS, "-Action", "status"],
            capture_output=True, text=True, check=False,
        )
        # Script exits 1 when any tool is missing; that's expected in CI.
        tools = json.loads(result.stdout)
        self.assertIsInstance(tools, list)
        names = {entry["name"] for entry in tools}
        self.assertEqual(names, EXPECTED_TOOLS)

        for entry in tools:
            self.assertIn("installed", entry)
            self.assertIn("path", entry)
            self.assertIsInstance(entry["installed"], bool)

    def test_open_without_tool_exits_error(self) -> None:
        """open action without -Tool exits non-zero and reports the flag."""
        result = subprocess.run(
            [*BASE_ARGS, "-Action", "open"],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(result.returncode, 0)
        # The error surfaces on stderr for PowerShell throw statements.
        self.assertIn("-Tool", result.stderr)

    def test_crash_watch_rejects_unverified_game_path(self) -> None:
        """crash-watch refuses to attach before it resolves the expected game."""
        result = subprocess.run(
            [*BASE_ARGS, "-Action", "crash-watch", "-GameDirectory", str(REPOSITORY_ROOT)],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("sekiro.exe", result.stderr)


if __name__ == "__main__":
    unittest.main()
