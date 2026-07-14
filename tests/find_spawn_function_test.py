#!/usr/bin/env python3
"""Tests for the spawn function validation tool."""

from __future__ import annotations

import importlib.util
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIRECTORY = REPOSITORY_ROOT / "tools"

SPEC = importlib.util.spec_from_file_location(
    "find_spawn_function", TOOLS_DIRECTORY / "find_spawn_function.py"
)
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


def _build_minimal_text_pe(
    text_rva: int = 0x1000,
    text_bytes: bytes = b"",
    rdata_rva: int = 0x2929000,
    rdata_bytes: bytes = b"",
) -> bytes:
    """Build a minimal PE32+ with .text and .rdata sections for RVA mapping tests."""

    header_size = 0x600
    text_raw_off = header_size
    text_raw_size = max(len(text_bytes), 0x200)
    rdata_raw_off = text_raw_off + text_raw_size
    rdata_raw_size = max(len(rdata_bytes), 0x200)
    total_size = rdata_raw_off + rdata_raw_size

    data = bytearray(total_size)
    data[0:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, 0x80)
    data[0x80:0x84] = b"PE\x00\x00"

    coff_off = 0x84
    opt_hdr_size = 0xF0
    struct.pack_into(
        "<HHIIIHH",
        data,
        coff_off,
        0x8664,   # AMD64
        2,        # 2 sections
        0,
        0,
        0,
        opt_hdr_size,
        0x2022,
    )
    optional_offset = coff_off + 20
    struct.pack_into("<H", data, optional_offset, 0x20B)  # PE32+
    struct.pack_into("<I", data, optional_offset + 56, 0x42D2000)  # SizeOfImage
    struct.pack_into("<I", data, optional_offset + 60, header_size)  # SizeOfHeaders

    section_offset = optional_offset + opt_hdr_size
    # .text section
    data[section_offset : section_offset + 8] = b".text\x00\x00\x00"
    struct.pack_into(
        "<IIIIIIHHI",
        data,
        section_offset + 8,
        len(text_bytes) or 0x100,
        text_rva,
        text_raw_size,
        text_raw_off,
        0, 0, 0, 0,
        0x60000020,
    )
    # .rdata section
    sec2 = section_offset + 40
    data[sec2 : sec2 + 8] = b".rdata\x00\x00"
    struct.pack_into(
        "<IIIIIIHHI",
        data,
        sec2 + 8,
        len(rdata_bytes) or 0x100,
        rdata_rva,
        rdata_raw_size,
        rdata_raw_off,
        0, 0, 0, 0,
        0x40000040,
    )

    # Copy section data
    data[text_raw_off : text_raw_off + len(text_bytes)] = text_bytes
    data[rdata_raw_off : rdata_raw_off + len(rdata_bytes)] = rdata_bytes

    return bytes(data)


class PrologueValidationTests(unittest.TestCase):
    """validate_prologue — success and failure paths."""

    def test_valid_prologue_matches(self) -> None:
        rva = 0x1000
        prologue = bytes.fromhex("44 89 44 24 18 89 54 24 10")
        pe = _build_minimal_text_pe(
            text_rva=rva,
            text_bytes=prologue + b"\x00" * 32,
        )
        sections = MODULE._PESections(pe)
        result = MODULE.validate_prologue(pe, sections, "test", rva, prologue)
        self.assertTrue(result["prologue_match"])

    def test_mismatched_prologue_detected(self) -> None:
        rva = 0x1000
        expected = bytes.fromhex("44 89 44 24 18")
        actual = bytes.fromhex("48 89 74 24 18")
        pe = _build_minimal_text_pe(
            text_rva=rva,
            text_bytes=actual + b"\x00" * 32,
        )
        sections = MODULE._PESections(pe)
        result = MODULE.validate_prologue(pe, sections, "test", rva, expected)
        self.assertFalse(result["prologue_match"])
        self.assertNotEqual(result["expected_prologue"], result["actual_prologue"])

    def test_unmapped_rva_raises(self) -> None:
        pe = _build_minimal_text_pe(text_bytes=b"\x00" * 32)
        sections = MODULE._PESections(pe)
        with self.assertRaises(MODULE.ValidationError):
            MODULE.validate_prologue(pe, sections, "test", 0xDEAD_BEEF, b"\x00")


class WorldChrManReferenceTests(unittest.TestCase):
    """validate_world_chr_man_ref — RIP-relative decode."""

    def test_correct_rip_reference(self) -> None:
        # Use close RVAs so the RIP-relative target falls within .text raw data.
        spawn_rva = 0x1000
        wcm_rva = 0x1100  # same section, 0x100 bytes ahead
        disp = wcm_rva - (spawn_rva + MODULE.SPAWN_WCM_INSTR_OFFSET + 7)
        body = bytearray(0x200)
        body[MODULE.SPAWN_WCM_INSTR_OFFSET] = 0x48
        body[MODULE.SPAWN_WCM_INSTR_OFFSET + 1] = 0x8B
        body[MODULE.SPAWN_WCM_INSTR_OFFSET + 2] = 0x0D
        struct.pack_into("<i", body, MODULE.SPAWN_WCM_INSTR_OFFSET + 3, disp)
        pe = _build_minimal_text_pe(
            text_rva=spawn_rva,
            text_bytes=bytes(body),
        )
        sections = MODULE._PESections(pe)
        result = MODULE.validate_world_chr_man_ref(pe, sections, spawn_rva, wcm_rva)
        self.assertTrue(result["wcm_reference_match"])
        self.assertEqual(
            int(result["expected_wcm_rva"], 16),
            int(result["referenced_rva"], 16),
        )

    def test_wrong_reference_detected(self) -> None:
        spawn_rva = 0x1000
        wcm_rva = 0x1100
        wrong_rva = 0x1200  # different from expected wcm_rva
        disp = wrong_rva - (spawn_rva + MODULE.SPAWN_WCM_INSTR_OFFSET + 7)
        body = bytearray(0x200)
        body[MODULE.SPAWN_WCM_INSTR_OFFSET] = 0x48
        body[MODULE.SPAWN_WCM_INSTR_OFFSET + 1] = 0x8B
        body[MODULE.SPAWN_WCM_INSTR_OFFSET + 2] = 0x0D
        struct.pack_into("<i", body, MODULE.SPAWN_WCM_INSTR_OFFSET + 3, disp)
        pe = _build_minimal_text_pe(
            text_rva=spawn_rva,
            text_bytes=bytes(body),
        )
        sections = MODULE._PESections(pe)
        result = MODULE.validate_world_chr_man_ref(pe, sections, spawn_rva, wcm_rva)
        self.assertFalse(result["wcm_reference_match"])


class ConstantTests(unittest.TestCase):
    """Verify the key RVA constants match the Ghidra analysis."""

    def test_world_chr_man_rva(self) -> None:
        self.assertEqual(MODULE.WORLD_CHR_MAN_RVA, 0x3D7A1E0)

    def test_spawn_character_rva(self) -> None:
        self.assertEqual(MODULE.SPAWN_CHARACTER_RVA, 0xA4C910)

    def test_init_character_rva(self) -> None:
        self.assertEqual(MODULE.INIT_CHARACTER_RVA, 0xA2EE70)

    def test_remote_reconcile_rva(self) -> None:
        self.assertEqual(MODULE.REMOTE_RECONCILE_RVA, 0xA7A080)

    def test_player_debug_session_singleton_rva(self) -> None:
        self.assertEqual(MODULE.PLAYER_DEBUG_SESSION_SINGLETON_RVA, 0x3D93618)


class RipRel32DecodeTests(unittest.TestCase):
    """decode_rip_rel32 — instruction parsing."""

    def test_correct_decode(self) -> None:
        disp = 0x1234
        instr = MODULE.SPAWN_WCM_INSTR_BYTES + struct.pack("<i", disp)
        data = b"\x00" * 16 + instr + b"\x00" * 16
        result = MODULE.decode_rip_rel32(data, 16)
        self.assertEqual(result, 16 + 7 + disp)

    def test_rejects_wrong_opcode(self) -> None:
        # Use actual bytes, not a string literal.
        data = b"\x00" * 16 + bytes([0x48, 0x8B, 0xC1]) + b"\x00" * 16
        with self.assertRaises(MODULE.ValidationError):
            MODULE.decode_rip_rel32(data, 16)


if __name__ == "__main__":
    unittest.main()
