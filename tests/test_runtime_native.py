#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Real libupsclient, isolated loopback server and real TEST publication."""
import pathlib
import socket
import subprocess
import sys
import tempfile
import threading

QUERIES = (b"GET VAR zinto ups.status", b"GET VAR zinto battery.charge",
           b"GET VAR control shutdown.group")
SEQUENCE = (("OL", "100", 0), ("OB", "75", 0), ("OB", "50", 0),
            ("OB", "50", 2), ("OB", "50", 3))

def main():
    if len(sys.argv) != 2:
        return 2
    with tempfile.TemporaryDirectory(prefix="ngc-runtime-", dir="build") as root:
        state = pathlib.Path(root) / "state"
        pub = pathlib.Path(root) / "publish"
        state.mkdir(mode=0o700)
        pub.mkdir(mode=0o700)
        pub.chmod(0o2750)
        path = pub / "control.test.dev"
        path.write_text("device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                        "ups.status: OL\nshutdown.group: 0\n")
        path.chmod(0o640)
        errors = []
        completed = []
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server:
            server.bind(("127.0.0.1", 0))
            server.listen(1)
            server.settimeout(8)
            port = server.getsockname()[1]

            def serve():
                try:
                    for index, (power, charge, group) in enumerate(SEQUENCE):
                        conn, _ = server.accept()
                        with conn, conn.makefile("rb") as stream:
                            conn.settimeout(4)
                            expected_file = (0, 0, 2, 2, 3)[index]
                            if f"shutdown.group: {expected_file}\n" not in path.read_text().splitlines(keepends=True):
                                raise ValueError(f"unexpected TEST file before query {index}")
                            replies = (f'VAR zinto ups.status "{power}"',
                                       f'VAR zinto battery.charge "{charge}"',
                                       f'VAR control shutdown.group "{group}"')
                            for request, reply in zip(QUERIES, replies):
                                if stream.readline(1024).rstrip(b"\r\n") != request:
                                    raise ValueError("unexpected NUT request")
                                conn.sendall(reply.encode("ascii") + b"\n")
                            line = stream.readline(1024)
                            if line.rstrip(b"\r\n") == b"LOGOUT":
                                conn.sendall(b"OK Goodbye\n")
                            elif line:
                                raise ValueError(f"unexpected command: {line!r}")
                            completed.append(index)
                except (OSError, ValueError) as exc:
                    errors.append(str(exc))

            thread = threading.Thread(target=serve, daemon=True)
            thread.start()
            result = subprocess.run([sys.argv[1], str(port), str(state), str(pub)],
                                    text=True, capture_output=True, timeout=22)
            thread.join(10)
        print(result.stdout, end="")
        ok = (result.returncode == 0 and not errors and not thread.is_alive()
              and completed == list(range(len(SEQUENCE)))
              and "shutdown.group: 3\n" in path.read_text().splitlines(keepends=True))
        if not ok:
            print(result.stderr, errors, completed, sep="\n")
        print(f"Native runtime summary: {int(ok)} passed, {int(not ok)} failed")
        return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
