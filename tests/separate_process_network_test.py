import queue
import socket
import subprocess
import sys
import threading
import unittest


ARGUMENT_COUNT = len(sys.argv)
LAB_EXECUTABLE = sys.argv[1] if len(sys.argv) >= 2 else ""
BACKEND = sys.argv[2] if len(sys.argv) >= 3 else "udp"


def read_line(stream, result: queue.Queue[str]) -> None:
    result.put(stream.readline())


def parse_result(output: str) -> dict[str, str]:
    for line in output.splitlines():
        if line.startswith("RESULT "):
            return dict(field.split("=", 1) for field in line[7:].split())
    raise AssertionError(f"missing RESULT line:\n{output}")


def reserve_udp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


class SeparateProcessNetworkTest(unittest.TestCase):
    def test_bidirectional_state_exchange(self) -> None:
        self.assertIn(ARGUMENT_COUNT, (2, 3), "expected coop_lab path and optional backend")
        self.assertTrue(LAB_EXECUTABLE, "expected the coop_lab executable path")
        executable = LAB_EXECUTABLE
        backend = BACKEND
        self.assertIn(backend, ("udp", "gns"))

        host_command = [executable, "process-probe-host"]
        if backend == "gns":
            host_command = [executable, "gns-process-probe-host", str(reserve_udp_port())]

        host = subprocess.Popen(
            host_command,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        client = None
        try:
            ready_lines: queue.Queue[str] = queue.Queue()
            ready_reader = threading.Thread(
                target=read_line, args=(host.stdout, ready_lines), daemon=True
            )
            ready_reader.start()
            try:
                ready_line = ready_lines.get(timeout=3)
            except queue.Empty as exception:
                raise AssertionError("host did not publish its bound port") from exception
            self.assertTrue(ready_line.startswith("READY "), ready_line)
            port = int(ready_line.split()[1])

            join_command = [executable, "process-probe-join", "127.0.0.1", str(port)]
            if backend == "gns":
                join_command = [
                    executable,
                    "gns-process-probe-join",
                    "127.0.0.1",
                    str(port),
                ]
            client = subprocess.Popen(
                join_command,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
            )
            client_output, _ = client.communicate(timeout=12)
            host_remainder, _ = host.communicate(timeout=12)
            host_output = ready_line + host_remainder
        finally:
            for process in (client, host):
                if process is not None and process.poll() is None:
                    process.kill()
                    process.wait(timeout=2)

        self.assertEqual(host.returncode, 0, host_output)
        self.assertEqual(client.returncode, 0, client_output)
        self.assertNotEqual(host.pid, client.pid)

        host_result = parse_result(host_output)
        client_result = parse_result(client_output)
        self.assertEqual(host_result["backend"], backend)
        self.assertEqual(client_result["backend"], backend)
        self.assertNotEqual(int(host_result["session"]), 0)
        self.assertEqual(host_result["session"], client_result["session"])
        self.assertEqual(int(host_result["peer_id"]), 1)
        self.assertEqual(int(client_result["peer_id"]), 2)
        for result in (host_result, client_result):
            self.assertNotEqual(int(result["capabilities"]) & 1, 0)
            self.assertGreaterEqual(int(result["samples"]), 30)
            self.assertGreater(int(result["last_time"]), int(result["first_time"]))
            self.assertNotEqual(float(result["last_x"]), float(result["first_x"]))
            self.assertEqual(int(result["transform_valid"]), 1)
            self.assertEqual(int(result["malformed"]), 0)
            self.assertEqual(int(result["rejected"]), 0)
            self.assertEqual(int(result["stale"]), 0)
            if backend == "gns":
                self.assertEqual(int(result["downgrades"]), 0)
            else:
                self.assertGreater(int(result["downgrades"]), 0)
        self.assertLess(float(host_result["first_x"]), 0.0)
        self.assertGreater(float(client_result["first_x"]), 0.0)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
