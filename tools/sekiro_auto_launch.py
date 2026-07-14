#!/usr/bin/env python3
"""Launch Sekiro and press E until the save loads.

Uses PowerShell's AppActivate + SendKeys so focus handling is handled by
Windows. Stops when:
  - the STOP_SEKIRO_LAUNCH file is created, or
  - Ctrl+C is pressed, or
  - 5 minutes elapse.
"""

import os
import subprocess
import sys
import time
from pathlib import Path

SEKIRO_DIR = os.environ.get("SEKIRO_DIR", r"C:\Program Files\Sekiro")
SEKIRO_EXE = os.environ.get("SEKIRO_EXE", os.path.join(SEKIRO_DIR, "sekiro.exe"))
PROJECT_DIR = Path(__file__).resolve().parent.parent
STOP_FILE = PROJECT_DIR / "STOP_SEKIRO_LAUNCH"
DEBUG_LOG = PROJECT_DIR / "sekiro_coop_debug.log"

KEY_INTERVAL = 1.0
START_DELAY = 25.0
MAX_RUNTIME = 90
LOAD_DETECTION_WINDOW = 20

# Returns "OK"/"STUCK"/"NOPROC"/"NOWINDOW"/"USING_MWH" - the last when we
# fell back to MainWindowHandle because EnumWindows found no title match.
# PowerShell hides its own window so it cannot steal foreground from Sekiro;
# window finding uses EnumWindows + PID match + title match for the actual
# Sekiro render window (MainWindowHandle is unreliable for FromSoft games).
PRESS_E_PS = r"""
Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public class W {
    [DllImport("user32.dll")] public static extern void SwitchToThisWindow(IntPtr h, bool fAltTab);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
}
"@

# Pick the sekiro process with the highest PID - usually the actual game exe,
# not the launcher/EAC helpers.
$proc = Get-Process sekiro -ErrorAction SilentlyContinue | Sort-Object Id | Select-Object -Last 1
if (-not $proc) { Write-Output "NOPROC"; exit }
$targetPid = [uint32]$proc.Id

# Find a visible top-level window belonging to the Sekiro process whose
# title contains "Sekiro" or "Shadows Die". Fallback to MainWindowHandle.
$foundHwnd = [IntPtr]::Zero
$cb = [W+EnumWindowsProc]{
    param($h, $l)
    if ([W]::IsWindowVisible($h)) {
        $pid = [uint32]0
        [W]::GetWindowThreadProcessId($h, [ref]$pid) | Out-Null
        if ($pid -eq $targetPid) {
            $sb = New-Object Text.StringBuilder 512
            [W]::GetWindowText($h, $sb, 512) | Out-Null
            $t = $sb.ToString()
            if ($t -match 'Sekiro' -or $t -match 'Shadows Die') {
                $script:foundHwnd = $h
                return $false
            }
        }
    }
    return $true
}
[W]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null

$usedFallback = $false
$hwnd = $foundHwnd
if ($hwnd -eq [IntPtr]::Zero) {
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
        $hwnd = $proc.MainWindowHandle
        $usedFallback = $true
    } else {
        Write-Output "NOWINDOW"
        exit
    }
}
$label = if ($usedFallback) { "USING_MWH" } else { "OK_HWND" }
Write-Output $label

# Foreground lock timeout is ~200ms on Win10/11. SwitchToThisWindow is
# documented to fake an Alt-Tab. We loop with retry.
$FG_MAX_ATTEMPTS = 5
$FG_RETRY_WAIT_MS = 400
$focused = $false
for ($i = 0; $i -lt $FG_MAX_ATTEMPTS; $i++) {
    [W]::SwitchToThisWindow($hwnd, $true)
    Start-Sleep -Milliseconds 250
    if ([W]::GetForegroundWindow() -eq $hwnd) {
        $focused = $true
        break
    }
    Start-Sleep -Milliseconds $FG_RETRY_WAIT_MS
}

if (-not $focused) { Write-Output ("STUCK " + $label); exit }

Start-Sleep -Milliseconds 200
$wsh = New-Object -ComObject WScript.Shell
$wsh.SendKeys("E")
Write-Output ("OK " + $label)
"""


def run_powershell(script: str) -> str:
    """Run a PowerShell script and return its stdout.

    The PowerShell host is launched with ``-WindowStyle Hidden`` so it
    cannot become foreground itself while stealing focus for Sekiro.
    """
    result = subprocess.run(
        ["powershell.exe", "-NoProfile", "-WindowStyle", "Hidden", "-Command", script],
        capture_output=True,
        text=True,
        timeout=15,
    )
    return (result.stdout or "").strip()


def is_sekiro_running() -> bool:
    return bool(run_powershell(
        "Get-Process sekiro -ErrorAction SilentlyContinue | Select-Object -First 1 | Measure-Object | ForEach-Object { $_.Count }"
    ).strip() and run_powershell(
        "Get-Process sekiro -ErrorAction SilentlyContinue | Select-Object -First 1 | ForEach-Object { if ($_) { 'yes' } }"
    ).strip() == "yes")


def debug_log_size() -> int:
    try:
        return DEBUG_LOG.stat().st_size
    except OSError:
        return 0


def main() -> int:
    if not os.path.exists(SEKIRO_EXE):
        print(f"Sekiro executable not found: {SEKIRO_EXE}", file=sys.stderr)
        return 1

    try:
        if STOP_FILE.exists():
            STOP_FILE.unlink()
    except OSError:
        pass

    if is_sekiro_running():
        print("Sekiro is already running.")
    else:
        print(f"Launching Sekiro from {SEKIRO_EXE}...")
        subprocess.run(
            ["powershell.exe", "-Command", f"Start-Process -FilePath '{SEKIRO_EXE}' -WorkingDirectory '{SEKIRO_DIR}'"],
            capture_output=True
        )

    # Wait for the Sekiro window to exist.
    print("Waiting for Sekiro window...")
    for _ in range(60):
        if STOP_FILE.exists():
            print("Stop file created; exiting.")
            return 0
        out = run_powershell(
            "Get-Process sekiro -ErrorAction SilentlyContinue | "
            "Where-Object { $_.MainWindowTitle } | "
            "ForEach-Object { Write-Output $_.Id }"
        )
        if out.strip():
            print(f"Sekiro window is up (PID={out.strip()}).")
            break
        time.sleep(1.0)
    else:
        print("Timed out waiting for Sekiro window.", file=sys.stderr)
        STOP_FILE.touch()
        return 1

    print(f"Sekiro window is up. Waiting {START_DELAY:.0f}s for the game to initialize before pressing E.")
    time.sleep(START_DELAY)

    last_size = debug_log_size()
    last_change = time.time()
    start = time.time()
    presses = 0
    stuck_count = 0

    while time.time() - start < MAX_RUNTIME:
        if STOP_FILE.exists():
            print("Stop file detected; ending automation.")
            break

        result = run_powershell(PRESS_E_PS)
        presses += 1
        # PowerShell emits "<status> <label>" where label is OK_HWND or USING_MWH;
        # parse the first token so exact-string matching still works.
        status_word = result.split()[0] if result else "ERROR"
        marker = "" if status_word == "OK" else f" ({result})"
        print(f"Pressed E ({presses}) result={result}{marker}")
        if status_word == "STUCK":
            stuck_count += 1
            if stuck_count >= 3:
                print("Stuck on foreground swap; aborting. Click the Sekiro window manually, then re-run.")
                break
        else:
            stuck_count = 0

        size = debug_log_size()
        if size != last_size:
            last_size = size
            last_change = time.time()
        if time.time() - last_change > LOAD_DETECTION_WINDOW and presses > 20:
            print("Debug log stable; assuming save is loaded.")
            break

        time.sleep(KEY_INTERVAL)

    print("Pressing F5 to trigger character scan and spawn combinations...")
    # Send F5 key to trigger the hook scan
    press_f5_script = PRESS_E_PS.replace('$wsh.SendKeys("E")', '$wsh.SendKeys("{F5}")')
    run_powershell(press_f5_script)
    time.sleep(2.0)

    STOP_FILE.touch()
    print(f"Done. Pressed E {presses} times and sent F5 trigger.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\nInterrupted.")
        STOP_FILE.touch()
        sys.exit(0)
