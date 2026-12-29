#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Isolated real dummy-ups/upsd read-back on loopback. Never uses system NUT config."""
import os
import grp
from pathlib import Path
import pwd
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time

def locate(command, alternatives):
    found = shutil.which(command)
    if found:
        return found
    for candidate in alternatives:
        if os.access(candidate, os.X_OK):
            return candidate
    raise RuntimeError(f"Missing NUT binary: {command}")

def locate_server():
    # Debian installs a MODE-checking wrapper in /usr/sbin/upsd that
    # reads /etc/nut/nut.conf rather than the private NUT_CONFPATH.
    # Run the actual daemon, never source system configuration.
    candidates = ["/usr/lib/nut/upsd", "/lib/nut/upsd", shutil.which("upsd")]
    for candidate in candidates:
        if not candidate or not os.access(candidate, os.X_OK):
            continue
        try:
            with open(candidate, "rb") as stream:
                if stream.read(4) == b"\x7fELF":
                    return candidate
        except OSError:
            continue
    raise RuntimeError("Missing real upsd ELF daemon (not the system MODE wrapper)")

def main(helper):
    if os.geteuid() == 0:
        raise RuntimeError("Run as an ordinary development user, never root")
    helper = str(Path(helper).resolve(strict=True))
    driver = locate("dummy-ups", ["/lib/nut/dummy-ups", "/usr/lib/nut/dummy-ups"])
    upsd = locate_server()
    upsc = locate("upsc", ["/usr/bin/upsc"])
    username = pwd.getpwuid(os.geteuid()).pw_name
    groupname = grp.getgrgid(os.getegid()).gr_name
    # Keep Unix-domain socket paths short even with a long TMPDIR.
    with tempfile.TemporaryDirectory(prefix="ngc-dummy-", dir="/tmp") as directory:
        root = Path(directory)
        conf = root / "conf"
        state = root / "state"
        publish = root / "publish"
        for path in (conf, state, publish):
            path.mkdir(mode=0o700)
        publish.chmod(0o2750)
        target = publish / "control.test.dev"
        target.write_text("device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                          "ups.status: OL\nshutdown.group: 0\n", encoding="ascii")
        target.chmod(0o640)
        device = "ngcfixture_" + root.name.rsplit("-", 1)[-1].replace("-", "_")
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        (conf / "nut.conf").write_text("MODE=standalone\n", encoding="ascii")
        (conf / "ups.conf").write_text(
            f"[{device}]\n"
            f'    driver = dummy-ups\n    port = "{target}"\n'
            "    mode = dummy-once\n    pollinterval = 1\n", encoding="ascii")
        (conf / "upsd.conf").write_text(
            f'STATEPATH "{state}"\nLISTEN 127.0.0.1 {port}\n', encoding="ascii")
        (conf / "upsd.users").write_text("", encoding="ascii")
        for path in conf.iterdir():
            path.chmod(0o600)
        env = os.environ.copy()
        env.update(NUT_CONFPATH=str(conf), NUT_STATEPATH=str(state),
                   NUT_ALTPIDPATH=str(state), NUT_PIDPATH=str(state),
                   NUT_DEBUG_LEVEL="2")
        print(f"Native fixture: user={username}, device={device}, "
              f"endpoint=127.0.0.1:{port}", flush=True)
        print(f"Driver: {driver}; server: {upsd}; client: {upsc}", flush=True)
        # Never use upsdrvctl/systemctl or system configuration.
        processes = []
        logfiles = []
        last_query = "No client query was attempted"

        def start(args, logname):
            logpath = root / logname
            logfiles.append(logpath)
            with logpath.open("wb") as log:
                proc = subprocess.Popen(args, env=env, cwd=root,
                                        stdin=subprocess.DEVNULL,
                                        stdout=log, stderr=subprocess.STDOUT)
            processes.append((logname, proc))
            return proc

        def alive():
            for name, proc in processes:
                code = proc.poll()
                if code is not None:
                    raise RuntimeError(f"{name} exited during fixture with status {code}")

        def wait_driver_socket():
            # Start upsd only once the driver is actually listening.
            expected = state / f"dummy-ups-{device}"
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                alive()
                try:
                    if stat.S_ISSOCK(expected.stat().st_mode):
                        print(f"Driver socket ready: {expected}", flush=True)
                        return
                except FileNotFoundError:
                    pass
                time.sleep(0.1)
            raise RuntimeError(f"Driver socket not created: {expected}")

        def observed(expected, limit=30):
            nonlocal last_query
            deadline = time.monotonic() + limit
            while time.monotonic() < deadline:
                alive()
                try:
                    r = subprocess.run([upsc, f"{device}@127.0.0.1:{port}",
                                        "shutdown.group"], env=env, cwd=root,
                                       capture_output=True, text=True, timeout=2)
                    last_query = (f"upsc exit={r.returncode}; "
                                  f"stdout={r.stdout.strip()!r}; "
                                  f"stderr={r.stderr.strip()!r}")
                    if r.returncode == 0 and r.stdout.strip() == str(expected):
                        return True
                except subprocess.TimeoutExpired:
                    last_query = "upsc timed out after 2 seconds"
                time.sleep(0.2)
            return False

        def diagnose():
            print("=== Native fixture diagnostics ===", file=sys.stderr)
            print(f"Last query: {last_query}", file=sys.stderr)
            print(f"State directory: {[p.name for p in state.iterdir()]}",
                  file=sys.stderr)
            for name, proc in processes:
                print(f"{name}: PID={proc.pid}, exit={proc.poll()}",
                      file=sys.stderr)
            if len(processes) == 2 and all(p.poll() is None for _, p in processes):
                for args in ([upsc, "-l", f"127.0.0.1:{port}"],
                             [upsc, f"{device}@127.0.0.1:{port}"]):
                    try:
                        r = subprocess.run(args, env=env, cwd=root,
                                           capture_output=True, text=True, timeout=2)
                        print(f"{' '.join(args)}: exit={r.returncode}\n"
                              f"{r.stdout}{r.stderr}", file=sys.stderr)
                    except (OSError, subprocess.TimeoutExpired) as exc:
                        print(f"Diagnostic query failed: {exc}", file=sys.stderr)

        passed = 0
        try:
            start([driver, "-D", "-D", "-F", "-u", username,
                   "-g", groupname, "-a", device], "driver.log")
            wait_driver_socket()
            start([upsd, "-D", "-D", "-F", "-u", username], "upsd.log")
            if not observed(0):
                raise RuntimeError("isolated NUT fixture did not expose group 0")
            print("Isolated dummy-once exposes initial group 0: PASS", flush=True)
            passed += 1
            for old, new in ((0, 2), (2, 5), (5, 255), (255, 0)):
                before = target.stat()
                subprocess.run([helper, str(publish), str(old), str(new)],
                               check=True, timeout=5)
                after = target.stat()
                if before.st_ino == after.st_ino or after.st_mtime_ns <= before.st_mtime_ns:
                    raise RuntimeError("atomic replacement or timestamp check failed")
                if not observed(new):
                    raise RuntimeError(f"dummy-once did not expose group {new}")
                print(f"Atomic replacement {old} -> {new} visible through upsd: PASS",
                      flush=True)
                passed += 1
        finally:
            if passed != 5:
                try:
                    diagnose()
                except OSError as exc:
                    print(f"Diagnostics unavailable: {exc}", file=sys.stderr)
            # Only stop processes created by this fixture.
            for _, proc in reversed(processes):
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=3)
            if passed != 5:
                for logpath in logfiles:
                    content = logpath.read_text(errors="replace")
                    print(f"=== {logpath.name} ===\n{content[-16000:] or '(no output)'}",
                          file=sys.stderr)
        print(f"Native publisher summary: {passed} passed, {5-passed} failed")
        return 0 if passed == 5 else 1

if __name__ == "__main__":
    try:
        if len(sys.argv) != 2:
            sys.exit(2)
        sys.exit(main(sys.argv[1]))
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Native publisher fixture failed: {exc}", file=sys.stderr)
        sys.exit(1)
