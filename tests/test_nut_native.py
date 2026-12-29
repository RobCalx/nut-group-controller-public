#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Real libupsclient against an isolated loopback fixture; no real UPS."""
import socket
import subprocess
import sys
import threading
import time

QUERIES = (
    b"GET VAR zinto ups.status",
    b"GET VAR zinto battery.charge",
    b"GET VAR control shutdown.group",
)

def scenario(binary, mode, responses, expected, count, ignore_off=False, voltage=False):
    queries = (b"GET VAR zinto battery.voltage",) if voltage else QUERIES
    requests = []
    errors = []
    stop = threading.Event()
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server:
        server.bind(("127.0.0.1", 0))
        server.listen(1)
        server.settimeout(8)
        port = server.getsockname()[1]

        def serve():
            try:
                conn, _ = server.accept()
                with conn:
                    conn.settimeout(6)
                    with conn.makefile("rb") as stream:
                        for index in range(len(queries)):
                            line = stream.readline(1024)
                            if not line:
                                break
                            request = line.rstrip(b"\r\n")
                            if request == b"LOGOUT":
                                conn.sendall(b"OK Goodbye\n")
                                return
                            requests.append(request)
                            if request != queries[index]:
                                errors.append(f"unexpected command: {request!r}")
                                return
                            if mode in ("silent", "silent voltage"):
                                stop.wait(7)
                                return
                            conn.sendall(responses[index] + b"\n")
                        if len(requests) == len(queries):
                            # Some libupsclient versions may send LOGOUT on disconnect.
                            line = stream.readline(1024)
                            if line.rstrip(b"\r\n") == b"LOGOUT":
                                conn.sendall(b"OK Goodbye\n")
                            elif line:
                                errors.append(f"unexpected command: {line!r}")
            except (OSError, ValueError) as exc:
                if not stop.is_set():
                    errors.append(str(exc))

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        start = time.monotonic()
        try:
            result = subprocess.run([binary, str(port)] + (["--voltage"] if voltage else ["--ignore-off"] if ignore_off else []), text=True,
                                    capture_output=True, timeout=9)
            elapsed = time.monotonic() - start
        finally:
            stop.set()
            thread.join(8)
    if not voltage:
        raw = responses[0].decode("ascii").split('"')[1] if expected.startswith("result=1 ") else ""
        expected += " raw=" + raw
    ok = (result.returncode == 0 and result.stdout.strip() == expected
          and requests == list(queries[:count]) and not errors
          and not thread.is_alive())
    if mode in ("silent", "silent voltage"):
        ok = ok and 1.8 <= elapsed < 5
    print(f"{mode}: {'PASS' if ok else 'FAIL'} ({elapsed:.2f}s)")
    if not ok:
        print(result.stdout, result.stderr, requests, errors, sep="\n")
    return ok

def main():
    if len(sys.argv) != 2:
        return 2
    binary = sys.argv[1]
    normal = [b'VAR zinto ups.status "OB LB"',
              b'VAR zinto battery.charge "75.001"',
              b'VAR control shutdown.group "2"']
    cases = [
        ("valid battery", normal, "result=1 power=2 valid=1 charge=7501 group=2 reaped=1", 3),
        ("valid mains", [b'VAR zinto ups.status "OL CHRG"', *normal[1:]],
         "result=1 power=1 valid=1 charge=7501 group=2 reaped=1", 3),
        ("OB OFF default", [b'VAR zinto ups.status "OB OFF"', *normal[1:]],
         "result=1 power=0 valid=1 charge=7501 group=2 reaped=1", 3),
        ("OB OFF explicit opt-in", [b'VAR zinto ups.status "OB OFF"', *normal[1:]],
         "result=1 power=2 valid=1 charge=7501 group=2 reaped=1", 3, True),
        ("OB LB OFF explicit opt-in", [b'VAR zinto ups.status "OB LB OFF"', *normal[1:]],
         "result=1 power=2 valid=1 charge=7501 group=2 reaped=1", 3, True),
        ("OL OFF explicit opt-in", [b'VAR zinto ups.status "OL OFF"', *normal[1:]],
         "result=1 power=1 valid=1 charge=7501 group=2 reaped=1", 3, True),
        ("OL OB OFF remains uncertain", [b'VAR zinto ups.status "OL OB OFF"', *normal[1:]],
         "result=1 power=0 valid=1 charge=7501 group=2 reaped=1", 3, True),
        ("unsupported charge", [normal[0], b"ERR VAR-NOT-SUPPORTED", normal[2]],
         "result=1 power=2 valid=0 charge=0 group=2 reaped=1", 3),
        ("invalid group", [*normal[:2], b'VAR control shutdown.group "256"'],
         "result=2 power=0 valid=0 charge=0 group=0 reaped=1", 3),
        ("data stale", [b"ERR DATA-STALE", *normal[1:]],
         "result=2 power=0 valid=0 charge=0 group=0 reaped=1", 1),
        ("silent", normal, "result=3 power=0 valid=0 charge=0 group=0 reaped=1", 1),
    ]
    voltage_ok = "result=1 security=1 reaped=1 voltage=27.30"
    voltage_error = "result=2 security=0 reaped=1 voltage="
    cases.extend([
        ("exact voltage", [b'VAR zinto battery.voltage "27.30"'], voltage_ok, 1, False, True),
        ("unsupported voltage", [b"ERR VAR-NOT-SUPPORTED"], voltage_error, 1, False, True),
        ("malformed voltage", [b'VAR zinto battery.voltage "27.3V"'], voltage_error, 1, False, True),
        ("wrong device voltage", [b'VAR control battery.voltage "27.30"'], voltage_error, 1, False, True),
        ("silent voltage", [], "result=3 security=0 reaped=1 voltage=", 1, False, True),
    ])
    total = sum(scenario(binary, *case) for case in cases)
    print(f"Native NUT summary: {total} passed, {len(cases)-total} failed")
    return 0 if total == len(cases) else 1

if __name__ == "__main__":
    sys.exit(main())
