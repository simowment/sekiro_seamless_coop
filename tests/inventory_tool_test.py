#!/usr/bin/env python3
"""Tests for the metadata-only input inventory tool."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIRECTORY = REPOSITORY_ROOT / "tools"
sys.path.insert(0, str(TOOLS_DIRECTORY))

import inventory_inputs  # noqa: E402


def _put_c_string(data: bytearray, offset: int, value: str) -> None:
    encoded = value.encode("ascii") + b"\0"
    data[offset : offset + len(encoded)] = encoded


def synthetic_pe32_plus() -> bytes:
    """Build a minimal PE fixture containing one import and one export."""

    data = bytearray(0x800)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\0\0"

    coff_offset = 0x84
    optional_size = 0xF0
    struct.pack_into(
        "<HHIIIHH",
        data,
        coff_offset,
        0x8664,
        2,
        0x12345678,
        0,
        0,
        optional_size,
        0x2022,
    )

    optional_offset = coff_offset + 20
    struct.pack_into("<H", data, optional_offset, 0x20B)
    struct.pack_into("<I", data, optional_offset + 16, 0x1000)
    struct.pack_into("<Q", data, optional_offset + 24, 0x140000000)
    struct.pack_into("<I", data, optional_offset + 32, 0x1000)
    struct.pack_into("<I", data, optional_offset + 36, 0x200)
    struct.pack_into("<I", data, optional_offset + 56, 0x3000)
    struct.pack_into("<I", data, optional_offset + 60, 0x200)
    struct.pack_into("<I", data, optional_offset + 64, 0xAABBCCDD)
    struct.pack_into("<H", data, optional_offset + 68, 3)
    struct.pack_into("<H", data, optional_offset + 70, 0x8160)
    struct.pack_into("<I", data, optional_offset + 108, 16)
    struct.pack_into("<II", data, optional_offset + 112, 0x2000, 0x80)
    struct.pack_into("<II", data, optional_offset + 120, 0x2100, 40)

    section_offset = optional_offset + optional_size
    data[section_offset : section_offset + 8] = b".text\0\0\0"
    struct.pack_into(
        "<IIIIIIHHI",
        data,
        section_offset + 8,
        0x100,
        0x1000,
        0x200,
        0x200,
        0,
        0,
        0,
        0,
        0x60000020,
    )
    second_section = section_offset + 40
    data[second_section : second_section + 8] = b".rdata\0\0"
    struct.pack_into(
        "<IIIIIIHHI",
        data,
        second_section + 8,
        0x400,
        0x2000,
        0x400,
        0x400,
        0,
        0,
        0,
        0,
        0x40000040,
    )

    data[0x200:0x204] = b"TEST"

    # Export directory and tables in .rdata (RVA 0x2000 -> file 0x400).
    struct.pack_into(
        "<IIHHIIIIIII",
        data,
        0x400,
        0,
        0x10203040,
        1,
        2,
        0x2050,
        1,
        1,
        1,
        0x2040,
        0x2044,
        0x2048,
    )
    struct.pack_into("<I", data, 0x440, 0x1000)
    struct.pack_into("<I", data, 0x444, 0x2060)
    struct.pack_into("<H", data, 0x448, 0)
    _put_c_string(data, 0x450, "fixture.dll")
    _put_c_string(data, 0x460, "fixture_export")

    # Import descriptor, module name, thunk table, and import-by-name entry.
    struct.pack_into("<IIIII", data, 0x500, 0x2140, 0, 0, 0x2130, 0x2160)
    _put_c_string(data, 0x530, "KERNEL32.dll")
    struct.pack_into("<Q", data, 0x540, 0x2180)
    struct.pack_into("<Q", data, 0x548, 0)
    struct.pack_into("<Q", data, 0x560, 0x2180)
    struct.pack_into("<Q", data, 0x568, 0)
    struct.pack_into("<H", data, 0x580, 7)
    _put_c_string(data, 0x582, "ExitProcess")

    return bytes(data)


class InventoryToolTest(unittest.TestCase):
    def test_parses_synthetic_pe_metadata_only(self) -> None:
        fixture = synthetic_pe32_plus()
        pe = inventory_inputs.parse_pe(fixture)

        self.assertEqual(pe["format"], "PE32+")
        self.assertEqual(pe["machine"], {"name": "AMD64", "value": 0x8664})
        self.assertEqual(pe["coff_timestamp"], 0x12345678)
        self.assertEqual(pe["image_base"], 0x140000000)
        self.assertEqual(pe["size_of_image"], 0x3000)
        self.assertEqual([section["name"] for section in pe["sections"]], [".text", ".rdata"])
        self.assertEqual(
            pe["sections"][0]["raw_sha256"],
            hashlib.sha256(fixture[0x200:0x400]).hexdigest(),
        )

        self.assertEqual(len(pe["imports"]), 1)
        self.assertEqual(pe["imports"][0]["module"], "KERNEL32.dll")
        self.assertEqual(
            pe["imports"][0]["symbols"],
            [{"hint": 7, "name": "ExitProcess"}],
        )

        self.assertEqual(pe["exports"]["module"], "fixture.dll")
        self.assertEqual(pe["exports"]["version"], {"major": 1, "minor": 2})
        self.assertEqual(
            pe["exports"]["symbols"],
            [{"names": ["fixture_export"], "ordinal": 1, "rva": 0x1000}],
        )

    def test_manifest_is_deterministic_and_uses_relative_paths(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            base = Path(temporary_directory)
            (base / "nested").mkdir()
            (base / "nested" / "z.txt").write_bytes(b"plain input\n")
            (base / "fixture.dll").write_bytes(synthetic_pe32_plus())
            output = base / "inventory.json"

            command = [
                sys.executable,
                str(REPOSITORY_ROOT / "tools" / "inventory_inputs.py"),
                "--base",
                str(base),
                "--output",
                str(output),
                str(base),
            ]
            first = subprocess.run(command, check=False, capture_output=True, text=True)
            self.assertEqual(first.returncode, 0, first.stderr)
            first_bytes = output.read_bytes()

            second = subprocess.run(command, check=False, capture_output=True, text=True)
            self.assertEqual(second.returncode, 0, second.stderr)
            second_bytes = output.read_bytes()
            self.assertEqual(first_bytes, second_bytes)

            manifest = json.loads(first_bytes)
            self.assertEqual(manifest["schema"], "sekiro-coop-input-inventory")
            self.assertEqual(manifest["hash_algorithm"], "SHA-256")
            self.assertEqual(manifest["summary"]["file_count"], 2)
            self.assertEqual(
                [entry["path"] for entry in manifest["files"]],
                ["fixture.dll", "nested/z.txt"],
            )
            self.assertNotIn(str(base), first_bytes.decode("utf-8"))
            self.assertEqual(
                manifest["files"][1]["sha256"],
                hashlib.sha256(b"plain input\n").hexdigest(),
            )

    def test_malformed_mz_file_is_reported_without_crashing(self) -> None:
        with tempfile.TemporaryDirectory() as temporary_directory:
            path = Path(temporary_directory) / "broken.dll"
            path.write_bytes(b"MZ" + b"\0" * 62)
            entry = inventory_inputs.inventory_file(path, "broken.dll")

        self.assertEqual(entry["kind"], "invalid-portable-executable")
        self.assertIn("PE header offset", entry["pe_error"])
        self.assertEqual(entry["sha256"], hashlib.sha256(b"MZ" + b"\0" * 62).hexdigest())

    def test_rejects_section_counts_above_the_bound(self) -> None:
        fixture = bytearray(synthetic_pe32_plus())
        struct.pack_into("<H", fixture, 0x86, inventory_inputs.MAX_SECTIONS + 1)
        with self.assertRaisesRegex(inventory_inputs.PEFormatError, "section count"):
            inventory_inputs.parse_pe(fixture)


if __name__ == "__main__":
    unittest.main()
