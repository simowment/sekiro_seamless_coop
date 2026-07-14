#!/usr/bin/env python3
"""Read-only validation of Sekiro lifecycle-analysis candidates."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys

from sekiro_transform_probe import (
    ProcessReader,
    ProbeError,
    SUPPORTED_EXE_SHA256,
    WORLD_CHR_MAN_RVA,
    sha256_file,
)


UPDATE_CALLSITE_RVA = 0xA7A275
EXPECTED_UPDATE_TARGET_RVA = 0xA7A9F0
PLAYER_DEBUG_SESSION_VTABLE_RVA = 0x2B86048
PLAYER_DEBUG_SESSION_TYPE_DESCRIPTOR_RVA = 0x3CE96C0
PLAYER_DEBUG_SESSION_SINGLETON_RVA = 0x3D93618
PLAYER_DEBUG_SESSION_TYPE_NAME = ".?AVPlayerDebugSession@NS_SPRJ@@"
PLAYER_DEBUG_SESSION_METHOD_RVAS = (
    0x1061600,
    0x1061810,
    0x1061910,
    0x10618A0,
    0x1061880,
    0x1061870,
    0x1061700,
    0x10617C0,
    0x1061780,
    0x10616F0,
    0x1061800,
    0x1061670,
)
CHARACTER_SLOT_TABLE_OFFSET = 0x48
LOCAL_PLAYER_OFFSET = 0x88
CHARACTER_SLOT_STRIDE = 0x38
CHARACTER_SLOT_SAMPLE_COUNT = 8
RTTI_NAME_OFFSET = 0x10
MAX_RTTI_NAME_BYTES = 128


def decode_rel32_call(instruction_address: int, instruction: bytes) -> int:
    if len(instruction) != 5 or instruction[0] != 0xE8:
        raise ProbeError("update hook site is not a five-byte relative call")
    displacement = struct.unpack_from("<i", instruction, 1)[0]
    return instruction_address + len(instruction) + displacement


def read_u32(reader: ProcessReader, address: int) -> int:
    return struct.unpack("<I", reader.read(address, 4))[0]


def read_ascii_z(reader: ProcessReader, address: int) -> str:
    raw = reader.read(address, MAX_RTTI_NAME_BYTES)
    terminator = raw.find(b"\0")
    if terminator < 0:
        raise ProbeError("PlayerDebugSession RTTI name is not terminated")
    try:
        return raw[:terminator].decode("ascii")
    except UnicodeDecodeError as error:
        raise ProbeError("PlayerDebugSession RTTI name is not ASCII") from error


def validate_update_call(reader: ProcessReader) -> dict[str, object]:
    address = reader.base + UPDATE_CALLSITE_RVA
    target = decode_rel32_call(address, reader.read(address, 5))
    target_rva = target - reader.base
    if target_rva != EXPECTED_UPDATE_TARGET_RVA:
        raise ProbeError(f"update call resolved to unexpected RVA 0x{target_rva:X}")
    return {"callsite_rva": f"0x{UPDATE_CALLSITE_RVA:X}", "target_rva": f"0x{target_rva:X}"}


def validate_player_debug_session_vtable(reader: ProcessReader) -> dict[str, object]:
    vtable = reader.base + PLAYER_DEBUG_SESSION_VTABLE_RVA
    complete_object_locator = reader.u64(vtable - 8)
    locator = struct.unpack("<IIIIII", reader.read(complete_object_locator, 24))
    if locator[:3] != (1, 0, 0):
        raise ProbeError("PlayerDebugSession complete-object locator header is invalid")
    if locator[3] != PLAYER_DEBUG_SESSION_TYPE_DESCRIPTOR_RVA:
        raise ProbeError("PlayerDebugSession type-descriptor RVA changed")
    if reader.base + locator[5] != complete_object_locator:
        raise ProbeError("PlayerDebugSession complete-object locator is not self-consistent")

    type_name = read_ascii_z(
        reader, reader.base + locator[3] + RTTI_NAME_OFFSET
    )
    if type_name != PLAYER_DEBUG_SESSION_TYPE_NAME:
        raise ProbeError(f"unexpected PlayerDebugSession RTTI name: {type_name}")

    method_rvas = tuple(
        reader.u64(vtable + index * 8) - reader.base
        for index in range(len(PLAYER_DEBUG_SESSION_METHOD_RVAS))
    )
    if method_rvas != PLAYER_DEBUG_SESSION_METHOD_RVAS:
        raise ProbeError("PlayerDebugSession vtable methods changed")
    return {
        "vtable_rva": f"0x{PLAYER_DEBUG_SESSION_VTABLE_RVA:X}",
        "type_name": type_name,
        "method_rvas": [f"0x{rva:X}" for rva in method_rvas],
    }


def observe_player_debug_session(reader: ProcessReader) -> dict[str, object]:
    singleton = reader.u64(reader.base + PLAYER_DEBUG_SESSION_SINGLETON_RVA)
    if singleton == 0:
        return {"state": "not-initialized"}
    # Require the first pointer (vtable) to match the verified vtable RVA.
    first_ptr = reader.u64(singleton)
    if first_ptr != reader.base + PLAYER_DEBUG_SESSION_VTABLE_RVA:
        raise ProbeError(
            f"PlayerDebugSession first pointer 0x{first_ptr:X} does not match "
            f"expected vtable at base + 0x{PLAYER_DEBUG_SESSION_VTABLE_RVA:X}"
        )
    capacity = reader.u64(singleton + 0x408)
    current_frame = read_u32(reader, singleton + 0x414)
    retained_frames = read_u32(reader, singleton + 0x418)
    paused = reader.read(singleton + 0x41C, 1)[0]
    registrations = read_u32(reader, singleton + 0x420)
    if capacity != 0x20 or current_frame >= capacity or not 1 <= retained_frames <= capacity:
        raise ProbeError("PlayerDebugSession ring-buffer metadata is invalid")
    if paused not in (0, 1):
        raise ProbeError("PlayerDebugSession pause flag is invalid")
    return {
        "state": "observed",
        "address": f"0x{singleton:X}",
        "first_ptr": f"0x{first_ptr:X}",
        "expected_vtable": f"0x{reader.base + PLAYER_DEBUG_SESSION_VTABLE_RVA:X}",
        "capacity": capacity,
        "current_frame": current_frame,
        "retained_frames": retained_frames,
        "paused": bool(paused),
        "registrations": registrations,
    }


def observe_character_slots(reader: ProcessReader) -> dict[str, object]:
    world = reader.u64(reader.base + WORLD_CHR_MAN_RVA)
    if world == 0:
        return {"state": "world-not-loaded"}
    local_player = reader.u64(world + LOCAL_PLAYER_OFFSET)
    table = reader.u64(world + CHARACTER_SLOT_TABLE_OFFSET)
    if local_player == 0 or table == 0:
        return {
            "state": "character-table-not-ready",
            "world": f"0x{world:X}",
        }
    slots = [
        reader.u64(table + index * CHARACTER_SLOT_STRIDE)
        for index in range(CHARACTER_SLOT_SAMPLE_COUNT)
    ]
    return {
        "state": "observed",
        "world": f"0x{world:X}",
        "local_player": f"0x{local_player:X}",
        "table": f"0x{table:X}",
        "stride": CHARACTER_SLOT_STRIDE,
        "slots": [f"0x{slot:X}" for slot in slots],
        "slot_zero_is_local": slots[0] == local_player,
    }


def main() -> int:
    if sys.platform != "win32":
        print("sekiro_spawn_probe: Windows is required", file=sys.stderr)
        return 2
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", required=True, type=int)
    args = parser.parse_args()

    try:
        with ProcessReader(args.pid) as reader:
            executable_hash = sha256_file(Path(reader.path))
            if executable_hash != SUPPORTED_EXE_SHA256:
                raise ProbeError("running executable is not the supported Sekiro 1.06 build")
            
            update_call_res = "error"
            try:
                update_call_res = validate_update_call(reader)
            except ProbeError as e:
                update_call_res = {"error": str(e)}

            pds_vtable_res = "error"
            try:
                pds_vtable_res = validate_player_debug_session_vtable(reader)
            except ProbeError as e:
                pds_vtable_res = {"error": str(e)}

            pds_res = "error"
            try:
                pds_res = observe_player_debug_session(reader)
            except ProbeError as e:
                pds_res = {"error": str(e)}

            result = {
                "schema": "sekiro-read-only-spawn-probe",
                "schema_version": 1,
                "pid": args.pid,
                "exe_sha256": executable_hash,
                "module_base": f"0x{reader.base:X}",
                "update_call": update_call_res,
                "player_debug_session_vtable": pds_vtable_res,
                "player_debug_session": pds_res,
                "character_slots": observe_character_slots(reader),
            }
            print(json.dumps(result, indent=2))
            return 0
    except (OSError, ProbeError) as error:
        print(f"sekiro_spawn_probe: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
