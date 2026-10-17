#!/usr/bin/env python3
"""Read-only observation of Sekiro 1.06's dormant netplay stack.

Reads (never writes) the net module, the NexusRevolution network library
singleton and its Steam SessionManager, so the static findings in
analysis/notes/SEKIRO_1_06_NETPLAY_FACTS.md (sections 2, 3, 3a) can be checked
against a running process. Every value is read through OpenProcess(PROCESS_VM_READ)
only; an unreadable pointer is reported as an error entry, not guessed.

Provenance for each constant is the FACTS note; addresses are RVAs on
sekiro.exe 1.6.0.0 (SHA-256 in sekiro_transform_probe.SUPPORTED_EXE_SHA256).
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys
from typing import Any, Callable

from sekiro_transform_probe import (
    ProbeError,
    ProcessReader,
    SUPPORTED_EXE_SHA256,
    sha256_file,
)

NET_MODULE_GLOBAL_RVA = 0x3D948E8
DISPATCH_MANAGER_GLOBAL_RVA = 0x3D67C90
LIBRARY_GLOBAL_RVA = 0x3F0FB80
LIBRARY_SHUTDOWN_FLAG_RVA = 0x3F0FB88
LIBRARY_INIT_CALLED_RVA = 0x3F0FB78
LIBRARY_CONFIG_GLOBAL_RVA = 0x3F0FD08
ONLINE_SINGLETON_GLOBAL_RVA = 0x3D93DE8

LIBRARY_VTABLE_RVA = 0x2E1FB40
LIBRARY_FACTORY_VTABLE_RVA = 0x2E1FB70
STEAM_SESSION_MANAGER_VTABLE_RVA = 0x2E2D680
STEAM_REPOSITORY_VTABLE_RVA = 0x2E2D838

NET_MODULE_CONNECTION_HOLDER_OFFSET = 0x18
NET_MODULE_ATTEMPT_FLAG_OFFSET = 0x178
NET_MODULE_STATE_OFFSET = 0x184
NET_MODULE_NETWORK_INITIALIZED_OFFSET = 0x189
NET_MODULE_NETWORK_LIBRARY_HANDLE_OFFSET = 0x2B8

LIBRARY_FACTORY_VTABLE_OFFSET = 0x88
LIBRARY_SESSION_MANAGER_OFFSET = 0x98
LIBRARY_PLATFORM_OFFSET = 0xA8
LIBRARY_SESSION_FLAG_OFFSET = 0xB0
LIBRARY_REPOSITORY_OFFSET = 0xB8
LIBRARY_CONFIG_ONLINE_FLAG_OFFSET = 0x170
ONLINE_SINGLETON_FLAG_OFFSET = 0xE8

DISPATCH_MANAGER_MODE_OFFSET = 0xDC
DISPATCH_MANAGER_DUMP_OFFSET = 0x40
DISPATCH_MANAGER_DUMP_QWORDS = 12

NET_MODULE_STATE_NAMES = {
    0: "offline",
    1: "host_starting",
    2: "host_start_failed",
    3: "connected",
    4: "join_in_progress",
    5: "join_failed",
    6: "alternate_ready",
}


def read_u8(reader: ProcessReader, address: int) -> int:
    return reader.read(address, 1)[0]


def read_u32(reader: ProcessReader, address: int) -> int:
    return struct.unpack("<I", reader.read(address, 4))[0]


def read_u64(reader: ProcessReader, address: int) -> int:
    return struct.unpack("<Q", reader.read(address, 8))[0]


def hex_or_null(value: int) -> str | None:
    return f"0x{value:X}" if value else None


def attempt(action: Callable[[], Any]) -> Any:
    """Run one read; an unreadable location becomes an error entry."""
    try:
        return action()
    except ProbeError as error:
        return {"error": str(error)}


def vtable_matches(reader: ProcessReader, object_address: int, expected_rva: int) -> bool:
    return read_u64(reader, object_address) == reader.base + expected_rva


def observe_net_module(reader: ProcessReader) -> dict[str, Any]:
    module = read_u64(reader, reader.base + NET_MODULE_GLOBAL_RVA)
    if not module:
        return {"present": False}
    holder_pointer = read_u64(reader, module + NET_MODULE_CONNECTION_HOLDER_OFFSET)
    state = read_u32(reader, module + NET_MODULE_STATE_OFFSET)
    return {
        "present": True,
        "address": hex_or_null(module),
        "connection_holder_pointer": hex_or_null(holder_pointer),
        "connection_bound": holder_pointer != 0,
        "state": state,
        "state_name": NET_MODULE_STATE_NAMES.get(state, "unknown"),
        "network_initialized": read_u8(reader, module + NET_MODULE_NETWORK_INITIALIZED_OFFSET),
        "attempt_flag_0x178": read_u8(reader, module + NET_MODULE_ATTEMPT_FLAG_OFFSET),
        "network_library_handle": hex_or_null(
            read_u64(reader, module + NET_MODULE_NETWORK_LIBRARY_HANDLE_OFFSET)
        ),
    }


def observe_library(reader: ProcessReader) -> dict[str, Any]:
    library = read_u64(reader, reader.base + LIBRARY_GLOBAL_RVA)
    result: dict[str, Any] = {
        "global_init_called": read_u8(reader, reader.base + LIBRARY_INIT_CALLED_RVA),
        "global_shutdown_flag": read_u8(reader, reader.base + LIBRARY_SHUTDOWN_FLAG_RVA),
        "present": library != 0,
    }
    if not library:
        return result

    session_manager = read_u64(reader, library + LIBRARY_SESSION_MANAGER_OFFSET)
    repository = read_u64(reader, library + LIBRARY_REPOSITORY_OFFSET)
    result.update(
        {
            "address": hex_or_null(library),
            "vtable_matches_nexus_revolution": vtable_matches(reader, library, LIBRARY_VTABLE_RVA),
            "factory_vtable_matches": read_u64(reader, library + LIBRARY_FACTORY_VTABLE_OFFSET)
            == reader.base + LIBRARY_FACTORY_VTABLE_RVA,
            "session_flag_0xb0": read_u8(reader, library + LIBRARY_SESSION_FLAG_OFFSET),
            "session_manager_pointer": hex_or_null(session_manager),
            "repository_pointer": hex_or_null(repository),
            "platform_pointer": hex_or_null(read_u64(reader, library + LIBRARY_PLATFORM_OFFSET)),
        }
    )
    if session_manager:
        result["session_manager_is_steam"] = attempt(
            lambda: vtable_matches(reader, session_manager, STEAM_SESSION_MANAGER_VTABLE_RVA)
        )
    if repository:
        result["repository_is_steam"] = attempt(
            lambda: vtable_matches(reader, repository, STEAM_REPOSITORY_VTABLE_RVA)
        )
    return result


def observe_online_gates(reader: ProcessReader) -> dict[str, Any]:
    config = read_u64(reader, reader.base + LIBRARY_CONFIG_GLOBAL_RVA)
    online_singleton = read_u64(reader, reader.base + ONLINE_SINGLETON_GLOBAL_RVA)
    manager = read_u64(reader, reader.base + DISPATCH_MANAGER_GLOBAL_RVA)
    result: dict[str, Any] = {
        "library_config_pointer": hex_or_null(config),
        "online_singleton_pointer": hex_or_null(online_singleton),
        "dispatch_manager_pointer": hex_or_null(manager),
    }
    if online_singleton:
        result["online_singleton_flag_0xe8"] = read_u8(
            reader, online_singleton + ONLINE_SINGLETON_FLAG_OFFSET
        )
    if config:
        result["library_config_online_flag"] = read_u8(
            reader, config + LIBRARY_CONFIG_ONLINE_FLAG_OFFSET
        )
    if manager:
        mode = read_u32(reader, manager + DISPATCH_MANAGER_MODE_OFFSET)
        result["dispatch_manager_mode_0xdc"] = mode
        result["dispatch_manager_online"] = mode == 5
        raw = reader.read(manager + DISPATCH_MANAGER_DUMP_OFFSET, 8 * DISPATCH_MANAGER_DUMP_QWORDS)
        result["dispatch_manager_dump"] = {
            f"+0x{DISPATCH_MANAGER_DUMP_OFFSET + 8 * index:X}": f"0x{value:X}"
            for index, (value,) in enumerate(struct.iter_unpack("<Q", raw))
        }
    return result


def main() -> int:
    if sys.platform != "win32":
        print("sekiro_netplay_probe: Windows is required", file=sys.stderr)
        return 2
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", required=True, type=int)
    args = parser.parse_args()

    try:
        with ProcessReader(args.pid) as reader:
            executable_hash = sha256_file(Path(reader.path))
            if executable_hash != SUPPORTED_EXE_SHA256:
                raise ProbeError("running executable is not the supported Sekiro 1.06 build")
            result = {
                "schema": "sekiro-read-only-netplay-probe",
                "schema_version": 1,
                "pid": args.pid,
                "exe_sha256": executable_hash,
                "module_base": f"0x{reader.base:X}",
                "net_module": attempt(lambda: observe_net_module(reader)),
                "network_library": attempt(lambda: observe_library(reader)),
                "online_gates": attempt(lambda: observe_online_gates(reader)),
            }
            print(json.dumps(result, indent=2))
            return 0
    except (OSError, ProbeError) as error:
        print(f"sekiro_netplay_probe: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
