#!/usr/bin/env python3
"""Validate Sekiro 1.06 character-spawn function RVAs against the on-disk binary.

This tool independently confirms the spawn function chain identified by the
local Ghidra project by checking that:

1. Each RVA maps to a valid section of the executable.
2. The prologue bytes at each RVA match the expected pattern extracted from
   the Ghidra decompilation.
3. The WorldChrMan global at RVA 0x3D7A1E0 is referenced via RIP-relative
   addressing from within the spawn function's body.

The tool operates purely on the file bytes — it does not launch the game or
attach to a process. It is the static cross-validation counterpart to the
Ghidra-derived analysis.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any


SUPPORTED_EXE_SHA256 = (
    "23e174f006a79b56bc993f177109f75695be73832694465c04fefe94ececdf90"
)
EXPECTED_FILE_SIZE = 68_005_448
EXPECTED_SIZE_OF_IMAGE = 70_066_176

# PE section count observed in the supported build.
EXPECTED_SECTION_COUNT = 10

# ---- Spawn function chain RVAs (from Ghidra analysis) ---------------------
#
# These RVAs are module-relative for sekiro.exe 1.6.0.0 with SHA-256
# 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90.
# Provenance: analysis/ghidra/23E174.../spawn-dispatch/ and
#   analysis/ghidra/23E174.../remote-reconcile-hook-target/

WORLD_CHR_MAN_RVA = 0x3D7A1E0
SPAWN_CHARACTER_RVA = 0xA4C910
INIT_CHARACTER_RVA = 0xA2EE70
REMOTE_RECONCILE_RVA = 0xA7A080
RECONCILE_ORIGINAL_RVA = 0xA7A9F0
DISPATCH_NEXT_RVA = 0x8E6D20
DISPATCH_SINGLETON_RVA = 0x8E4010
DISPATCH_EVENT_RVA = 0x8E6B50

# PlayerDebugSession singleton (already live-verified by sekiro_spawn_probe.py)
PLAYER_DEBUG_SESSION_SINGLETON_RVA = 0x3D93618
PLAYER_DEBUG_SESSION_VTABLE_RVA = 0x2B86048

# Expected prologue bytes (first N bytes) for each function.
# Extracted from the on-disk binary and cross-checked with Ghidra.
EXPECTED_PROLOGUES: dict[str, tuple[int, bytes]] = {
    "spawn_character": (
        SPAWN_CHARACTER_RVA,
        bytes.fromhex("44 89 44 24 18 89 54 24 10 56 48 83 EC 40 48 8B 0D"),
    ),
    "init_character": (
        INIT_CHARACTER_RVA,
        bytes.fromhex("48 89 74 24 18 57 48 83 EC 20 48 8B 01 48 8B F9"),
    ),
    "remote_reconcile": (
        REMOTE_RECONCILE_RVA,
        bytes.fromhex("48 8B C4 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 B0"),
    ),
    "reconcile_original": (
        RECONCILE_ORIGINAL_RVA,
        bytes.fromhex("48 8B C4 57 48 81 EC 90 00 00 00 48 C7 40 88 FE FF FF FF"),
    ),
    "dispatch_next": (
        DISPATCH_NEXT_RVA,
        bytes.fromhex("48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 30"),
    ),
    "dispatch_singleton": (
        DISPATCH_SINGLETON_RVA,
        bytes.fromhex("48 83 EC 28 48 8B 05"),
    ),
    "dispatch_event": (
        DISPATCH_EVENT_RVA,
        bytes.fromhex("48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20"),
    ),
}

# The spawn function references WorldChrMan via a MOV RCX, [rip+disp32]
# instruction at offset +0xE from its entry point.
#   48 8B 0D <disp32>   =>  MOV RCX, [rip + disp32]
SPAWN_WCM_INSTR_OFFSET = 0x0E
SPAWN_WCM_INSTR_BYTES = bytes.fromhex("48 8B 0D")

MAX_SECTIONS = 96


class ValidationError(RuntimeError):
    """Raised when a binary check fails."""


class _PESections:
    """Minimal PE section table parser for RVA-to-file-offset mapping."""

    def __init__(self, data: bytes) -> None:
        if len(data) < 64 or data[:2] != b"MZ":
            raise ValidationError("missing DOS header")
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
            raise ValidationError("missing PE signature")
        num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
        opt_hdr_size = struct.unpack_from("<H", data, pe_off + 20)[0]
        if num_sections == 0 or num_sections > MAX_SECTIONS:
            raise ValidationError(f"section count {num_sections} is out of range")
        table_off = pe_off + 24 + opt_hdr_size
        self.sections: list[tuple[str, int, int, int, int]] = []
        for i in range(num_sections):
            off = table_off + i * 40
            if off + 40 > len(data):
                raise ValidationError("section table is truncated")
            raw_name = data[off : off + 8].split(b"\x00", 1)[0]
            name = raw_name.decode("ascii", errors="replace")
            vsize, vaddr, raw_size, raw_off = struct.unpack_from("<IIII", data, off + 8)
            self.sections.append((name, vaddr, vsize, raw_off, raw_size))

    def rva_to_offset(self, rva: int) -> int | None:
        for _name, vaddr, vsize, raw_off, raw_size in self.sections:
            span = max(vsize, raw_size)
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta >= raw_size:
                    return None
                return raw_off + delta
        return None

    def rva_in_section(self, rva: int, section_name: str) -> bool:
        for name, vaddr, vsize, _raw_off, raw_size in self.sections:
            if name == section_name:
                return vaddr <= rva < vaddr + max(vsize, raw_size)
        return False


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def decode_rip_rel32(data: bytes, instr_file_offset: int) -> int:
    """Decode a `MOV RCX, [rip+disp32]` instruction and return the target RVA.

    Returns the file offset of the referenced data, not the RVA.
    """
    if data[instr_file_offset : instr_file_offset + 3] != SPAWN_WCM_INSTR_BYTES:
        raise ValidationError(
            f"expected MOV RCX,[rip+...] at offset 0x{instr_file_offset:X}, "
            f"got {data[instr_file_offset:instr_file_offset+3].hex()}"
        )
    disp = struct.unpack_from("<i", data, instr_file_offset + 3)[0]
    # RIP points to the next instruction (offset + 7).
    return instr_file_offset + 7 + disp


def validate_prologue(
    data: bytes,
    sections: _PESections,
    name: str,
    rva: int,
    expected: bytes,
) -> dict[str, Any]:
    file_off = sections.rva_to_offset(rva)
    if file_off is None:
        raise ValidationError(f"{name}: RVA 0x{rva:X} does not map to a file section")
    actual = data[file_off : file_off + len(expected)]
    if len(actual) < len(expected):
        raise ValidationError(f"{name}: prologue is truncated at file offset 0x{file_off:X}")
    match = actual == expected
    return {
        "name": name,
        "rva": f"0x{rva:X}",
        "file_offset": f"0x{file_off:X}",
        "expected_prologue": expected.hex(" "),
        "actual_prologue": actual.hex(" "),
        "prologue_match": match,
    }


def validate_world_chr_man_ref(
    data: bytes,
    sections: _PESections,
    spawn_rva: int,
    wcm_rva: int,
) -> dict[str, Any]:
    """Confirm the spawn function references WorldChrMan via RIP-relative addressing."""
    spawn_off = sections.rva_to_offset(spawn_rva)
    if spawn_off is None:
        raise ValidationError("spawn function RVA is not mapped")
    instr_off = spawn_off + SPAWN_WCM_INSTR_OFFSET
    if instr_off + 7 > len(data):
        raise ValidationError("spawn function body is too short for WCM reference")
    target_file_off = decode_rip_rel32(data, instr_off)
    # Convert file offset back to RVA for comparison.
    for _name, vaddr, _vsize, raw_off, raw_size in sections.sections:
        if raw_off <= target_file_off < raw_off + raw_size:
            target_rva = vaddr + (target_file_off - raw_off)
            return {
                "spawn_rva": f"0x{spawn_rva:X}",
                "wcm_reference_at_function_offset": f"0x{SPAWN_WCM_INSTR_OFFSET:X}",
                "referenced_file_offset": f"0x{target_file_off:X}",
                "referenced_rva": f"0x{target_rva:X}",
                "expected_wcm_rva": f"0x{wcm_rva:X}",
                "wcm_reference_match": target_rva == wcm_rva,
            }
    raise ValidationError(
        f"WCM reference target file offset 0x{target_file_off:X} is not in any section"
    )


def validate_binary(path: Path) -> dict[str, Any]:
    exe_hash = sha256_file(path)
    if exe_hash != SUPPORTED_EXE_SHA256:
        raise ValidationError(
            f"executable SHA-256 {exe_hash} does not match the supported build"
        )

    file_size = path.stat().st_size
    if file_size != EXPECTED_FILE_SIZE:
        raise ValidationError(
            f"file size {file_size} does not match expected {EXPECTED_FILE_SIZE}"
        )

    data = path.read_bytes()
    sections = _PESections(data)
    if len(sections.sections) != EXPECTED_SECTION_COUNT:
        raise ValidationError(
            f"section count {len(sections.sections)} does not match "
            f"expected {EXPECTED_SECTION_COUNT}"
        )

    prologue_results = []
    for name, (rva, expected) in EXPECTED_PROLOGUES.items():
        prologue_results.append(
            validate_prologue(data, sections, name, rva, expected)
        )

    wcm_ref = validate_world_chr_man_ref(
        data, sections, SPAWN_CHARACTER_RVA, WORLD_CHR_MAN_RVA
    )

    # Validate that key RVAs are in .text or .rdata as expected.
    text_check = sections.rva_in_section(SPAWN_CHARACTER_RVA, ".text")
    wcm_data_check = sections.rva_in_section(WORLD_CHR_MAN_RVA, ".rdata")

    all_match = all(r["prologue_match"] for r in prologue_results) and wcm_ref[
        "wcm_reference_match"
    ]

    return {
        "schema": "sekiro-spawn-function-validation",
        "schema_version": 1,
        "exe_path": str(path),
        "exe_sha256": exe_hash,
        "file_size": file_size,
        "section_count": len(sections.sections),
        "spawn_character_in_text": text_check,
        "world_chr_man_in_rdata": wcm_data_check,
        "prologue_checks": prologue_results,
        "world_chr_man_reference": wcm_ref,
        "all_checks_passed": all_match,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "exe",
        type=Path,
        help="path to sekiro.exe (the supported 1.06 build)",
    )
    parser.add_argument(
        "-o",
        "--output",
        default="-",
        help="JSON output file, or - for stdout (default: -)",
    )
    args = parser.parse_args(argv)

    try:
        result = validate_binary(args.exe)
        content = json.dumps(result, indent=2) + "\n"
        if args.output == "-":
            sys.stdout.write(content)
        else:
            Path(args.output).write_text(content, encoding="utf-8")
        return 0 if result["all_checks_passed"] else 1
    except (ValidationError, OSError) as error:
        print(f"find_spawn_function: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
