#!/usr/bin/env python3
"""Read-only Sekiro 1.06 local-player transform observer for Windows."""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import time


SUPPORTED_EXE_SHA256 = "23e174f006a79b56bc993f177109f75695be73832694465c04fefe94ececdf90"
WORLD_CHR_MAN_RVA = 0x3D7A1E0
WORLD_CHR_MAN_SIGNATURE_PREFIX = bytes.fromhex("48 8B 35")
WORLD_CHR_MAN_SIGNATURE_SUFFIX = bytes.fromhex("44 0F 28 18")
PROCESS_VM_READ = 0x0010
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
TH32CS_SNAPMODULE = 0x00000008
TH32CS_SNAPMODULE32 = 0x00000010
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
MAX_SECTIONS = 96
MAX_TEXT_SIZE = 128 * 1024 * 1024


class ProbeError(RuntimeError):
    pass


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD),
        ("th32ModuleID", wintypes.DWORD),
        ("th32ProcessID", wintypes.DWORD),
        ("GlblcntUsage", wintypes.DWORD),
        ("ProccntUsage", wintypes.DWORD),
        ("modBaseAddr", ctypes.POINTER(ctypes.c_ubyte)),
        ("modBaseSize", wintypes.DWORD),
        ("hModule", wintypes.HMODULE),
        ("szModule", wintypes.WCHAR * 256),
        ("szExePath", wintypes.WCHAR * 260),
    ]


def find_signature(data: bytes) -> list[int]:
    matches: list[int] = []
    start = 0
    while True:
        offset = data.find(WORLD_CHR_MAN_SIGNATURE_PREFIX, start)
        if offset < 0:
            return matches
        suffix_start = offset + 7
        if data[suffix_start : suffix_start + 4] == WORLD_CHR_MAN_SIGNATURE_SUFFIX:
            matches.append(offset)
        start = offset + 1


def decode_rip_target(instruction_address: int, instruction: bytes) -> int:
    if len(instruction) < 7 or instruction[:3] != WORLD_CHR_MAN_SIGNATURE_PREFIX:
        raise ProbeError("invalid WorldChrMan instruction")
    displacement = struct.unpack_from("<i", instruction, 3)[0]
    return instruction_address + 7 + displacement


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


class ProcessReader:
    def __init__(self, pid: int) -> None:
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self._read_process_memory = kernel32.ReadProcessMemory
        self._read_process_memory.argtypes = [
            wintypes.HANDLE,
            wintypes.LPCVOID,
            wintypes.LPVOID,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
        ]
        self._read_process_memory.restype = wintypes.BOOL
        self._close_handle = kernel32.CloseHandle
        self._close_handle.argtypes = [wintypes.HANDLE]
        self._close_handle.restype = wintypes.BOOL
        kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel32.OpenProcess.restype = wintypes.HANDLE
        self._handle = kernel32.OpenProcess(
            PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, False, pid
        )
        if not self._handle:
            raise ProbeError(f"OpenProcess failed: {ctypes.get_last_error()}")
        self.base, self.size, self.path = self._main_module(kernel32, pid)

    def close(self) -> None:
        if self._handle:
            self._close_handle(self._handle)
            self._handle = None

    def __enter__(self) -> ProcessReader:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    @staticmethod
    def _main_module(kernel32: ctypes.WinDLL, pid: int) -> tuple[int, int, Path]:
        kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
        kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
        kernel32.Module32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
        kernel32.Module32FirstW.restype = wintypes.BOOL
        snapshot = kernel32.CreateToolhelp32Snapshot(
            TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid
        )
        if snapshot == INVALID_HANDLE_VALUE:
            raise ProbeError(f"module snapshot failed: {ctypes.get_last_error()}")
        try:
            entry = MODULEENTRY32W()
            entry.dwSize = ctypes.sizeof(entry)
            if not kernel32.Module32FirstW(snapshot, ctypes.byref(entry)):
                raise ProbeError(f"Module32FirstW failed: {ctypes.get_last_error()}")
            base = ctypes.cast(entry.modBaseAddr, ctypes.c_void_p).value
            if base is None:
                raise ProbeError("main module has a null base")
            return base, int(entry.modBaseSize), Path(entry.szExePath)
        finally:
            kernel32.CloseHandle(snapshot)

    def read(self, address: int, size: int) -> bytes:
        if address <= 0 or size <= 0:
            raise ProbeError("invalid memory read range")
        buffer = ctypes.create_string_buffer(size)
        received = ctypes.c_size_t()
        if not self._read_process_memory(
            self._handle, ctypes.c_void_p(address), buffer, size, ctypes.byref(received)
        ) or received.value != size:
            raise ProbeError(
                f"ReadProcessMemory failed at 0x{address:X}: {ctypes.get_last_error()}"
            )
        return buffer.raw

    def u64(self, address: int) -> int:
        return struct.unpack("<Q", self.read(address, 8))[0]

    def f32(self, address: int) -> float:
        return struct.unpack("<f", self.read(address, 4))[0]

    def text_section(self) -> tuple[int, bytes]:
        dos = self.read(self.base, 64)
        if dos[:2] != b"MZ":
            raise ProbeError("loaded image has no DOS signature")
        pe_offset = struct.unpack_from("<I", dos, 0x3C)[0]
        header = self.read(self.base + pe_offset, 24)
        if header[:4] != b"PE\0\0":
            raise ProbeError("loaded image has no PE signature")
        section_count = struct.unpack_from("<H", header, 6)[0]
        optional_size = struct.unpack_from("<H", header, 20)[0]
        if not 1 <= section_count <= MAX_SECTIONS:
            raise ProbeError("loaded image section count is invalid")
        sections = self.read(
            self.base + pe_offset + 24 + optional_size, section_count * 40
        )
        for index in range(section_count):
            offset = index * 40
            name = sections[offset : offset + 8].split(b"\0", 1)[0]
            if name != b".text":
                continue
            virtual_size, virtual_address = struct.unpack_from("<II", sections, offset + 8)
            if virtual_size == 0 or virtual_size > MAX_TEXT_SIZE:
                raise ProbeError("loaded .text size is invalid")
            return self.base + virtual_address, self.read(
                self.base + virtual_address, virtual_size
            )
        raise ProbeError("loaded image has no .text section")


def plausible(values: list[float]) -> bool:
    return all(math.isfinite(value) and abs(value) <= 1_000_000 for value in values)


def read_candidates(reader: ProcessReader, world_root: int) -> dict[str, object]:
    world = reader.u64(world_root)
    if world == 0:
        return {"world": "0x0", "state": "world-not-loaded", "candidates": {}}

    candidates: dict[str, object] = {}
    try:
        player = reader.u64(world + 0x48)
        transform = reader.u64(reader.u64(player + 0x28)) if player else 0
        values = [reader.f32(transform + offset) for offset in (0x80, 0x88, 0x84)]
        candidates["asl_48_28"] = {
            "address": f"0x{transform:X}",
            "position": {"x": values[0], "y": values[1], "z": values[2]},
            "plausible": plausible(values),
        }
    except ProbeError as error:
        candidates["asl_48_28"] = {"error": str(error), "plausible": False}

    try:
        character = reader.u64(world + 0x88)
        modules = reader.u64(character + 0x1FF8) if character else 0
        physics = reader.u64(modules + 0x68) if modules else 0
        values = [reader.f32(physics + offset) for offset in (0x80, 0x84, 0x88)]
        yaw = reader.f32(physics + 0x74)
        candidates["physics_88_1ff8_68"] = {
            "address": f"0x{physics:X}",
            "raw_xyz": values,
            "yaw": yaw,
            "plausible": plausible([*values, yaw]),
        }
    except ProbeError as error:
        candidates["physics_88_1ff8_68"] = {"error": str(error), "plausible": False}

    return {"world": f"0x{world:X}", "state": "observed", "candidates": candidates}


def main() -> int:
    if sys.platform != "win32":
        print("sekiro_transform_probe: Windows is required", file=sys.stderr)
        return 2
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", required=True, type=int)
    parser.add_argument("--samples", type=int, default=1)
    parser.add_argument("--interval-ms", type=int, default=250)
    args = parser.parse_args()
    if not 1 <= args.samples <= 1_000 or not 0 <= args.interval_ms <= 60_000:
        parser.error("sample count or interval is outside the supported range")

    try:
        with ProcessReader(args.pid) as reader:
            executable_hash = sha256_file(reader.path)
            if executable_hash != SUPPORTED_EXE_SHA256:
                raise ProbeError("running executable is not the supported Sekiro 1.06 build")
            text_address, text = reader.text_section()
            matches = find_signature(text)
            if len(matches) != 1:
                raise ProbeError(f"WorldChrMan signature matched {len(matches)} locations")
            match = matches[0]
            root = decode_rip_target(text_address + match, text[match : match + 7])
            root_rva = root - reader.base
            if root_rva != WORLD_CHR_MAN_RVA:
                raise ProbeError(
                    f"WorldChrMan resolved to unexpected RVA 0x{root_rva:X}"
                )
            samples = []
            for index in range(args.samples):
                samples.append(read_candidates(reader, root))
                if index + 1 < args.samples:
                    time.sleep(args.interval_ms / 1000)
            print(
                json.dumps(
                    {
                        "schema": "sekiro-read-only-transform-probe",
                        "schema_version": 1,
                        "pid": args.pid,
                        "exe_sha256": executable_hash,
                        "module_base": f"0x{reader.base:X}",
                        "world_chr_man_rva": f"0x{root_rva:X}",
                        "samples": samples,
                    },
                    indent=2,
                )
            )
            return 0
    except (OSError, ProbeError) as error:
        print(f"sekiro_transform_probe: {error}", file=sys.stderr)
        return 3


if __name__ == "__main__":
    raise SystemExit(main())
