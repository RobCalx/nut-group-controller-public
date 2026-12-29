#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Actual CLI executable, real libupsclient, isolated loopback and files."""
import os
import pathlib
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time

from test_cli import until, cleanup, call
from test_runtime_native import QUERIES

def main():
    flags = sys.argv[2:]
    if (len(sys.argv) < 2 or len(set(flags)) != len(flags) or
            any(flag not in ("--live", "--ignore-off") for flag in flags) or os.getuid() == 0):
        print("Run native CLI fixture as an ordinary user.", file=sys.stderr)
        return 2
    binary = str(pathlib.Path(sys.argv[1]).resolve())
    live = "--live" in flags
    ignore_off = "--ignore-off" in flags
    mode = "LIVE" if live else "TEST"
    base = os.environ.get("NGC_TEST_TMPDIR", str(pathlib.Path.home()))
    with tempfile.TemporaryDirectory(prefix="ngc-cli-native-", dir=base) as tmp:
        root = pathlib.Path(tmp).resolve()
        mode_root = root / "live" if live else root
        if live:
            mode_root.mkdir(mode=0o700)
        state, pub = mode_root / "state", mode_root / "publish"
        state.mkdir(mode=0o700)
        pub.mkdir(mode=0o700)
        pub.chmod(0o2750)
        data = pub / ("control.dev" if live else "control.test.dev")
        data.write_text("device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                        "ups.status: OL\nshutdown.group: 0\n")
        data.chmod(0o640)
        status_dir = root / ("nut-group-controller-live" if live else "nut-group-controller-test")
        status_dir.mkdir(mode=0o700)
        conf = root / "controller.conf"
        log = root / "service.log"
        errors, observed = [], []
        stop = threading.Event()
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server:
            server.bind(("127.0.0.1", 0))
            server.listen(1)
            server.settimeout(0.2)
            port = server.getsockname()[1]
            conf.write_text(f"MODE={mode}\nNUT_TRANSPORT=PLAIN\nNUT_SERVER=127.0.0.1\nNUT_PORT={port}\n"
                            "PHYSICAL_UPS=zinto\nCONTROL_UPS=control\nINTERVAL=1\n"
                            "CONNECT_TIMEOUT=1\nQUERY_TIMEOUT=2\n"
                            f"IGNORE_OFF_STATUS={'YES' if ignore_off else 'NO'}\n"
                            "GROUP 1 60 90\nGROUP 2 300 75\nGROUP 3 600 50\n"
                            "GROUP 4 900 40\nGROUP 5 - 35\nGROUP 6 1800 -\n")
            conf.chmod(0o640)

            def serve():
                try:
                    while not stop.is_set():
                        try:
                            conn, _ = server.accept()
                        except socket.timeout:
                            continue
                        index = len(observed)
                        power, charge, group = (("OL", "100", 0), ("OB", "75", 0),
                                                ("OB", "50", 0), ("OB", "50", 2),
                                                ("OB", "50", 3))[min(index, 4)]
                        if ignore_off:
                            power += " OFF"
                        expected = (0, 0, 2, 2, 3)[min(index, 4)]
                        with conn, conn.makefile("rb") as stream:
                            conn.settimeout(4)
                            first = stream.readline(1024).rstrip(b"\r\n")
                            if not first:
                                continue  # cancelled before first GET
                            if first == b"GET VAR zinto battery.voltage":
                                try:
                                    conn.sendall(b'VAR zinto battery.voltage "27.30"\n')
                                    line = stream.readline(1024).rstrip(b"\r\n")
                                    if line == b"LOGOUT":
                                        conn.sendall(b"OK Goodbye\n")
                                    elif line:
                                        raise ValueError(f"Unexpected diagnostic command {line!r}")
                                except (BrokenPipeError, ConnectionResetError):
                                    pass  # diagnostic cancelled when mandatory query is due
                                continue
                            if f"shutdown.group: {expected}\n" not in data.read_text().splitlines(keepends=True):
                                raise ValueError(f"unexpected fixture file before connection {index}")
                            replies = (f'VAR zinto ups.status "{power}"',
                                       f'VAR zinto battery.charge "{charge}"',
                                       f'VAR control shutdown.group "{group}"')
                            for i, (request, reply) in enumerate(zip(QUERIES, replies)):
                                got = first if i == 0 else stream.readline(1024).rstrip(b"\r\n")
                                if got != request:
                                    raise ValueError("unexpected NUT request")
                                conn.sendall(reply.encode("ascii") + b"\n")
                            line = stream.readline(1024)
                            if line.rstrip(b"\r\n") == b"LOGOUT":
                                conn.sendall(b"OK Goodbye\n")
                            elif line:
                                raise ValueError(f"unexpected command: {line!r}")
                            observed.append(group)
                except (OSError, ValueError) as exc:
                    errors.append(str(exc))

            thread = threading.Thread(target=serve, daemon=True)
            thread.start()
            args = [binary, "--run-live" if live else "--run-test", "--config", str(conf), "--state-dir", str(state),
                    "--publish-dir", str(pub), "--status-dir", str(status_dir)]
            status_args = ("--status", "--config", conf, "--status-dir", status_dir)
            confirmed = clean = resumed = clean_restart = False
            policy_match = True
            status_ok = False
            try:
                with log.open("w", encoding="utf-8") as output:
                    proc = subprocess.Popen([*args, "--initialise"], stdout=output, stderr=output)
                    try:
                        confirmed = until(lambda: "confirmed group=3" in log.read_text(), proc, 12)
                        if confirmed:
                            def group_status():
                                result = call(binary, *status_args)
                                return (result.returncode == 0 and f"[{mode}]" in result.stdout and
                                        "UPS power: battery" in result.stdout and
                                        ("NUT raw status: OB OFF" if ignore_off else "NUT raw status: OB") in result.stdout.splitlines() and
                                        "Battery charge: 50.00%" in result.stdout and
                                        "Battery voltage: 27.30 V" in result.stdout.splitlines() and
                                        "Battery voltage age:" in result.stdout and
                                        any(line.startswith("Event first observed: ") and line.endswith(" UTC")
                                            for line in result.stdout.splitlines()) and
                                        "Event age (elapsed; not battery time): unavailable" not in result.stdout and
                                        "Event age (elapsed; not battery time): " in result.stdout and
                                        "  Group 4: battery time >= 0:15:00.000 OR charge <= 40.00%" in result.stdout.splitlines() and
                                        "  Group 5: charge <= 35.00%" in result.stdout.splitlines() and
                                        "  Group 6: battery time >= 0:30:00.000" in result.stdout.splitlines() and
                                        not any(line.startswith("  Group 3:") for line in result.stdout.splitlines()) and
                                        "Next time criterion (group 4)" in result.stdout and
                                        any(line.startswith("  Estimated time criterion: ") and
                                            "UTC (conditional;" in line for line in result.stdout.splitlines()) and
                                        "Observed NUT group: 3" in result.stdout and
                                        "Last confirmed group: 3" in result.stdout)
                            status_ok = until(group_status, proc, 3)
                        proc.send_signal(signal.SIGTERM)
                        clean = proc.wait(timeout=8) == 0
                    finally:
                        cleanup(proc)
                status_ok = status_ok and call(binary, *status_args).returncode == 1
                print(f"Native {mode} active/stopped read-only status: {'PASS' if status_ok else 'FAIL'}")
                initial_log = log.read_text()
                print(initial_log, end="")
                confirmed = (confirmed and initial_log.count("published group=") == 2 and
                             f"<5>{mode}: published group=2;" in initial_log and
                             f"<5>{mode}: published group=3;" in initial_log and
                             "Init SSL" not in initial_log and
                             ("IGNORE_OFF_STATUS=YES" in initial_log) == ignore_off)
                if confirmed and clean and not errors:
                    record_before = state.joinpath("controller.state").read_bytes()
                    policy_match = record_before[8:10] == (b"\x00\x02" if ignore_off else b"\x00\x01")
                    # Battery time may legitimately be checkpointed by later observations.
                    # At restart the first new sample must reconcile the old group;
                    # no publication is allowed for this unchanged charge.
                    with log.open("w", encoding="utf-8") as output:
                        proc = subprocess.Popen(args, stdout=output, stderr=output)
                        try:
                            resumed = until(lambda: "startup reconciled; group=3" in log.read_text(), proc)
                            def restored_status():
                                result = call(binary, *status_args)
                                return (result.returncode == 0 and
                                        "Event: active" in result.stdout.splitlines() and
                                        "Event first observed: unavailable" in result.stdout.splitlines() and
                                        "Event age (elapsed; not battery time): unavailable" in result.stdout.splitlines())
                            resumed = resumed and until(restored_status, proc, 3)
                            proc.send_signal(signal.SIGINT)
                            clean_restart = proc.wait(timeout=8) == 0
                        finally:
                            cleanup(proc)
                    restart_log = log.read_text()
                    print(restart_log, end="")
                    resumed = (resumed and "published group=" not in restart_log and
                               state.joinpath("controller.state").read_bytes() == record_before)
                    if ignore_off and resumed and clean_restart:
                        # Even --initialise must not bypass an existing record's policy.
                        conf.write_text(conf.read_text().replace("IGNORE_OFF_STATUS=YES", "IGNORE_OFF_STATUS=NO"))
                        published_before = data.read_bytes()
                        denied = subprocess.run([*args, "--initialise"], text=True,
                                                capture_output=True, timeout=8)
                        policy_match = (policy_match and denied.returncode == 1 and
                                        "startup refused" in denied.stderr and
                                        state.joinpath("controller.state").read_bytes() == record_before and
                                        data.read_bytes() == published_before)
            finally:
                stop.set()
                thread.join(6)
        ok = (confirmed and clean and resumed and clean_restart and policy_match and status_ok and not errors
              and not thread.is_alive() and observed[:5] == [0, 0, 0, 2, 3]
              and "shutdown.group: 3\n" in data.read_text().splitlines(keepends=True))
        if not ok:
            print("Diagnostics:", errors, observed, confirmed, clean, resumed, clean_restart, policy_match, status_ok)
        print(f"Native {mode}{' OFF compatibility' if ignore_off else ''} CLI summary: {int(ok)} passed, {int(not ok)} failed")
        return int(not ok)

if __name__ == "__main__":
    sys.exit(main())
