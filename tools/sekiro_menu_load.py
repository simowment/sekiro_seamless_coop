#!/usr/bin/env python3
"""Launch Sekiro (or attach --pid) and tap physical E until the world loads.

Only sends to the verified Sekiro window. No spawn/debug hotkeys. Ctrl+C or
STOP_SEKIRO_LAUNCH stops it. Uses read-only world detection, not a log-size guess.
"""
import argparse
import ctypes
from ctypes import wintypes
from pathlib import Path
import subprocess
import time

from sekiro_transform_probe import ProcessReader, ProbeError, SUPPORTED_EXE_SHA256, sha256_file

STOP_FILE = Path(__file__).resolve().parent.parent / "STOP_SEKIRO_LAUNCH"
# Exact 1.06 fingerprint above; provenance: SEKIRO_1_06_NETPLAY_FACTS.md.
WORLD_RVA = 0x3D7A1E0


class KeyboardInput(ctypes.Structure):
    _fields_ = [("vk", wintypes.WORD), ("scan", wintypes.WORD),
                ("flags", wintypes.DWORD), ("time", wintypes.DWORD),
                ("extra", ctypes.c_size_t)]


class MouseInput(ctypes.Structure):
    _fields_ = [("x", wintypes.LONG), ("y", wintypes.LONG),
                ("data", wintypes.DWORD), ("flags", wintypes.DWORD),
                ("time", wintypes.DWORD), ("extra", ctypes.c_size_t)]


class InputUnion(ctypes.Union):
    _fields_ = [("keyboard", KeyboardInput), ("mouse", MouseInput)]


class Input(ctypes.Structure):
    _fields_ = [("kind", wintypes.DWORD), ("value", InputUnion)]


def loaded(reader: ProcessReader) -> bool:
    try:
        world = reader.u64(reader.base + WORLD_RVA)
        player = reader.u64(world + 0x88) if world else 0
        modules = reader.u64(player + 0x1FF8) if player else 0
        physics = reader.u64(modules + 0x68) if modules else 0
        return bool(physics and reader.read(physics + 0x80, 12))
    except ProbeError:
        return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path(r"C:\Program Files\Sekiro\sekiro.exe"))
    parser.add_argument("--pid", type=int, help="load an already launched instance")
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    if sha256_file(args.exe) != SUPPORTED_EXE_SHA256:
        raise RuntimeError("Unsupported executable fingerprint")
    if not 0 < args.timeout <= 300:
        parser.error("timeout must be 1..300 seconds")
    if STOP_FILE.exists():
        print(f"Stop file exists: {STOP_FILE}; remove it before starting", flush=True)
        return 2
    process = None if args.pid else subprocess.Popen([str(args.exe)], cwd=args.exe.parent)
    pid = args.pid or process.pid
    print(f"Loading Sekiro PID {pid}", flush=True)
    api = ctypes.WinDLL("user32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    api.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    api.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    api.IsWindowVisible.argtypes = [wintypes.HWND]
    api.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
    api.SetForegroundWindow.argtypes = [wintypes.HWND]
    api.GetForegroundWindow.restype = wintypes.HWND
    api.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(Input), ctypes.c_int]
    api.SendInput.restype = wintypes.UINT
    down = Input(1, InputUnion(keyboard=KeyboardInput(0, 0x12, 0x08, 0, 0)))
    up = Input(1, InputUnion(keyboard=KeyboardInput(0, 0x12, 0x0A, 0, 0)))
    deadline = time.monotonic() + args.timeout
    reader = None
    stable = 0
    presses = 0
    try:
        while time.monotonic() < deadline and not STOP_FILE.exists():
            if process and process.poll() is not None:
                raise RuntimeError("Sekiro exited before loading")
            if reader is None:
                try:
                    reader = ProcessReader(pid)
                    if reader.path.resolve() != args.exe.resolve():
                        raise RuntimeError("PID does not belong to the selected executable")
                except ProbeError:
                    time.sleep(0.5)
                    continue
            if loaded(reader):
                stable += 1
                if stable >= 4:
                    print(f"In-world confirmed, PID {pid}; stopped after {presses} E taps", flush=True)
                    return 0
                time.sleep(0.5)
                continue
            stable = 0
            windows = []
            @callback_type
            def collect(hwnd, _):
                owner = wintypes.DWORD()
                api.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
                if owner.value == pid and api.IsWindowVisible(hwnd):
                    windows.append(hwnd)
                return True
            api.EnumWindows(collect, 0)
            if len(windows) == 1:
                hwnd = windows[0]
                api.ShowWindow(hwnd, 9)
                api.SetForegroundWindow(hwnd)
                if api.GetForegroundWindow() == hwnd:
                    if api.SendInput(1, ctypes.byref(down), ctypes.sizeof(Input)) != 1:
                        raise ctypes.WinError(ctypes.get_last_error())
                    try:
                        time.sleep(0.08)
                    finally:
                        api.SendInput(1, ctypes.byref(up), ctypes.sizeof(Input))
                    presses += 1
            time.sleep(0.5)
        print("Stopped or timed out before in-world confirmation", flush=True)
        return 1
    finally:
        if reader:
            reader.close()


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        print("Menu loader interrupted")
