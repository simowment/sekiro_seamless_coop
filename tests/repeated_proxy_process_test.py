#!/usr/bin/env python3
"""
Repeated proxy process test.

Runs the dinput8 proxy test harness in a fresh subprocess for each cycle,
runs a single missing-runtime test in an isolated temporary directory, or
runs a two-peer host/client session through isolated directories.

Normal usage:
  repeated_proxy_process_test.py --harness HARNESS --proxy PROXY \\
                                 --runtime RUNTIME [--cycles N]

Missing-runtime usage:
  repeated_proxy_process_test.py --missing-runtime --harness HARNESS \\
                                 --proxy PROXY [--runtime RUNTIME]

Two-peer usage:
  repeated_proxy_process_test.py --two-peer --harness HARNESS --proxy PROXY \\
                                 --runtime RUNTIME
"""

import argparse
import hashlib
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time


MANIFEST_HEADER = "sekiro-coop-supported-builds-v1"


def _run(args_list: list[str], *, timeout: int = 15) -> int:
    """Run *args_list*, capture output, print on failure, return exit code."""
    result = subprocess.run(args_list, capture_output=True, text=True, timeout=timeout)
    if result.returncode != 0:
        if result.stdout:
            print(result.stdout)
        if result.stderr:
            print(result.stderr, file=sys.stderr)
    return result.returncode


def _copy_deps(proxy_path: str, dest: str, runtime_path: str | None) -> None:
    """Copy the proxy and all sibling DLLs (except the runtime) to *dest*."""
    proxy_dir = os.path.dirname(os.path.abspath(proxy_path))
    runtime_name = os.path.basename(runtime_path) if runtime_path else None

    for entry in os.listdir(proxy_dir):
        src = os.path.join(proxy_dir, entry)
        if not os.path.isfile(src) or not entry.lower().endswith(".dll"):
            continue
        if runtime_name is not None and entry.lower() == runtime_name.lower():
            continue
        shutil.copy2(src, os.path.join(dest, entry))


def _copy_all(proxy_path: str, runtime_path: str, dest: str) -> None:
    """Copy the proxy, runtime, and every sibling DLL to *dest*."""
    proxy_dir = os.path.dirname(os.path.abspath(proxy_path))
    for entry in os.listdir(proxy_dir):
        src = os.path.join(proxy_dir, entry)
        if os.path.isfile(src) and entry.lower().endswith(".dll"):
            shutil.copy2(src, os.path.join(dest, entry))
    shutil.copy2(runtime_path, os.path.join(dest, "sekiro_coop_prototype.dll"))


def _reserve_udp_port() -> int:
    """Bind a loopback UDP socket on an ephemeral port, close it, return port."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _write_ini(directory: str, **fields: str) -> None:
    """Write a minimal sekiro_coop.ini into *directory*."""
    ini_path = os.path.join(directory, "sekiro_coop.ini")
    with open(ini_path, "w") as f:
        f.write("[network]\n")
        for key, value in fields.items():
            f.write(f"{key}={value}\n")


def _write_manifest(directory: str, executable: str, manifest_case: str) -> None:
    path = os.path.join(directory, "sekiro_coop_supported_builds.txt")
    if manifest_case == "missing":
        return
    if manifest_case == "corrupt":
        with open(path, "w", encoding="ascii") as stream:
            stream.write("not-a-supported-build-manifest\n")
        return
    with open(executable, "rb") as stream:
        digest = hashlib.sha256(stream.read()).hexdigest().upper()
    if manifest_case == "unsupported":
        digest = "0" * 64
    if manifest_case == "lowercase":
        digest = digest.lower()
    with open(path, "w", encoding="ascii") as stream:
        stream.write(f"{MANIFEST_HEADER}\n")
        if manifest_case == "malformed":
            stream.write("missing-hash\n")
        elif manifest_case == "duplicate":
            stream.write(f"test-harness {digest}\n")
            stream.write(f"duplicate-hash {digest}\n")
        else:
            stream.write(f"test-harness {digest}\n")


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Run dinput8 proxy test harness repeatedly or in"
                    " missing-runtime / two-peer mode."
    )
    parser.add_argument(
        "--cycles", type=int, default=1,
        help="number of repetitions (default 1; ignored in --two-peer mode)"
    )
    parser.add_argument(
        "--harness", required=True,
        help="path to dinput8_proxy_test executable"
    )
    parser.add_argument(
        "--proxy", required=True,
        help="path to the proxy DLL (dinput8.dll)"
    )
    parser.add_argument(
        "--runtime",
        help="path to the runtime DLL (sekiro_coop_prototype.dll)"
    )
    parser.add_argument(
        "--missing-runtime", action="store_true",
        help="test that DirectInput succeeds when runtime DLL is absent"
    )
    parser.add_argument(
        "--two-peer", action="store_true",
        help="run a two-peer host/client session through isolated directories"
    )
    parser.add_argument(
        "--gns", action="store_true",
        help="use GameNetworkingSockets transport"
    )
    parser.add_argument(
        "--manifest-case", choices=("valid", "missing", "corrupt", "unsupported",
                                     "malformed", "duplicate", "lowercase"),
        help="run one active-role compatibility-manifest case"
    )
    args = parser.parse_args()

    if args.cycles < 1:
        parser.error("--cycles must be >= 1")

    # Validate mutually exclusive modes
    exclusive_count = sum([args.missing_runtime, args.two_peer,
                           args.manifest_case is not None])
    if exclusive_count > 1:
        parser.error("special test modes are mutually exclusive")
    if args.two_peer and args.runtime is None:
        parser.error("--runtime is required in --two-peer mode")
    if args.manifest_case is not None and args.runtime is None:
        parser.error("--runtime is required with --manifest-case")
    if args.two_peer and args.cycles != 1:
        print("ponytail: --cycles ignored in --two-peer mode, running once",
              file=sys.stderr)
        args.cycles = 1

    # ---- Missing-runtime mode ----
    if args.missing_runtime:
        with tempfile.TemporaryDirectory(prefix="dinput8_proxy_test_") as tmpdir:
            # Copy proxy and its dependency DLLs (excluding the runtime) so the
            # proxy loads successfully even with restricted library search flags.
            _copy_deps(args.proxy, tmpdir, args.runtime)
            proxy_copy = os.path.join(tmpdir, os.path.basename(args.proxy))
            rc = _run([args.harness, proxy_copy, "--missing-runtime"])
            sys.exit(rc)
        return  # unreachable

    # ---- Two-peer mode ----
    if args.two_peer:
        port = _reserve_udp_port()
        proxy_name = os.path.basename(args.proxy)

        with (tempfile.TemporaryDirectory(prefix="dinput8_host_") as host_tmp,
              tempfile.TemporaryDirectory(prefix="dinput8_client_") as client_tmp):
            # Isolate each peer by putting DLLs in a subdirectory so INI files
            # live beside the proxy without clashing.
            host_dir = os.path.join(host_tmp, "peer")
            client_dir = os.path.join(client_tmp, "peer")
            os.makedirs(host_dir)
            os.makedirs(client_dir)

            # Copy all DLLs (proxy, runtime, MinGW deps) into each directory.
            _copy_all(args.proxy, args.runtime, host_dir)
            _copy_all(args.proxy, args.runtime, client_dir)

            # Write explicit INI files (never copied from build output).
            if args.gns:
                _write_ini(host_dir, role="host", local_port=str(port),
                           display_name="Host", transport="gns")
                _write_ini(client_dir, role="client", local_port="0",
                           remote_host="127.0.0.1", remote_port=str(port),
                           display_name="Client", transport="gns")
            else:
                _write_ini(host_dir, role="host", local_port=str(port),
                           display_name="Host")
                _write_ini(client_dir, role="client", local_port="0",
                           remote_host="127.0.0.1", remote_port=str(port),
                           display_name="Client")
            _write_manifest(host_dir, args.harness, "valid")
            _write_manifest(client_dir, args.harness, "valid")

            host_proxy = os.path.join(host_dir, proxy_name)
            host_runtime = os.path.join(host_dir, "sekiro_coop_prototype.dll")
            client_proxy = os.path.join(client_dir, proxy_name)
            client_runtime = os.path.join(client_dir, "sekiro_coop_prototype.dll")

            # Launch host first with --wait-session and --wait-peer-leave; the
            # host will wait until the client has gracefully disconnected.
            host_proc = subprocess.Popen(
                [args.harness, host_proxy, host_runtime,
                 "--wait-session", "--wait-peer-leave"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
            )

            # Brief delay so host can start listening before client connects
            time.sleep(0.5)

            # Client uses --wait-session only: once traffic flows it shuts
            # down, which generates the Goodbye the host is waiting for.
            client_proc = subprocess.Popen(
                [args.harness, client_proxy, client_runtime, "--wait-session"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
            )

            # Bounded communicate timeout — both must finish.
            # Client: up to 10 s for --wait-session polling + slack.
            # Host: up to 10 s for --wait-session + 10 s for --wait-peer-leave + slack.
            host_stdout = host_stderr = ""
            client_stdout = client_stderr = ""
            timed_out = False
            try:
                host_stdout, host_stderr = host_proc.communicate(timeout=40)
                client_stdout, client_stderr = client_proc.communicate(timeout=15)
            except subprocess.TimeoutExpired:
                host_proc.kill()
                client_proc.kill()
                host_proc.wait(timeout=5)
                client_proc.wait(timeout=5)
                timed_out = True

            if timed_out or host_proc.returncode != 0 or client_proc.returncode != 0:
                print("--- HOST stdout ---", file=sys.stderr)
                print(host_stdout, file=sys.stderr)
                print("--- HOST stderr ---", file=sys.stderr)
                print(host_stderr, file=sys.stderr)
                print("--- CLIENT stdout ---", file=sys.stderr)
                print(client_stdout, file=sys.stderr)
                print("--- CLIENT stderr ---", file=sys.stderr)
                print(client_stderr, file=sys.stderr)
                if timed_out:
                    print("TIMEOUT: two-peer session did not complete",
                          file=sys.stderr)
                else:
                    print(f"FAIL: host={host_proc.returncode}"
                          f" client={client_proc.returncode}",
                          file=sys.stderr)
                sys.exit(host_proc.returncode or client_proc.returncode or 1)

        sys.exit(0)

    # ---- Active-role supported-build manifest modes ----
    if args.manifest_case is not None:
        with tempfile.TemporaryDirectory(prefix="dinput8_manifest_") as tmpdir:
            _copy_all(args.proxy, args.runtime, tmpdir)
            _write_ini(tmpdir, role="host", local_port="0", display_name="Host")
            _write_manifest(tmpdir, args.harness, args.manifest_case)
            proxy_copy = os.path.join(tmpdir, os.path.basename(args.proxy))
            runtime_copy = os.path.join(tmpdir, "sekiro_coop_prototype.dll")
            expected_flag = [] if args.manifest_case == "valid" else [
                "--expect-runtime-rejected"
            ]
            sys.exit(_run([args.harness, proxy_copy, runtime_copy, *expected_flag]))

    # ---- Normal mode: repeated cycles ----
    if args.runtime is None:
        parser.error("--runtime is required in normal mode")

    for i in range(args.cycles):
        rc = _run([args.harness, args.proxy, args.runtime])
        if rc != 0:
            print(f"FAIL: cycle {i} returned {rc}", file=sys.stderr)
            sys.exit(rc)


if __name__ == "__main__":
    main()
