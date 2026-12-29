#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""ngc-test-vm only: actual package upgrade/remove/reinstall, isolated TEST/LIVE events."""
import hashlib
import os
from pathlib import Path
import pwd
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time

NAME = "nut-group-controller"
UNIT = NAME + ".service"
BIN = "/usr/sbin/" + NAME
BASE = Path("/var/lib") / NAME
CONF = Path("/etc/nut") / (NAME + ".conf")
DROP = Path("/run/systemd/system") / (UNIT + ".d")
VERSION = "1.0~dev2"
passed = 0


def call(*args, required=True, timeout=30):
    r = subprocess.run(list(map(str, args)), text=True, capture_output=True, timeout=timeout)
    if required and r.returncode:
        raise RuntimeError(f"{args[0]} exit={r.returncode}: {r.stdout}{r.stderr}")
    return r


def check(label, result):
    global passed
    print(f"{label}: {'PASS' if result else 'FAIL'}", flush=True)
    if not result:
        raise RuntimeError(label)
    passed += 1


def show(key):
    return call("systemctl", "show", UNIT, "-p", key, "--value").stdout.strip()


def inactive():
    return call("systemctl", "is-active", UNIT, required=False).stdout.strip() == "inactive"


def disabled():
    return call("systemctl", "is-enabled", UNIT, required=False).stdout.strip() == "disabled"


def pkg_status():
    return call("dpkg-query", "-W", "-f=${db:Status-Abbrev} ${Version}", NAME).stdout.split()


def directory(path, uid, gid, mode, empty=False):
    st = path.lstat()
    return (stat.S_ISDIR(st.st_mode) and st.st_uid == uid and st.st_gid == gid and
            stat.S_IMODE(st.st_mode) == mode and (not empty or not list(path.iterdir())))


def record(path):
    st = path.lstat()
    if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1:
        raise RuntimeError(f"Unexpected file: {path}")
    return (st.st_uid, st.st_gid, stat.S_IMODE(st.st_mode), st.st_ino,
            st.st_mtime_ns, hashlib.sha256(path.read_bytes()).hexdigest())


def config_identity():
    info = record(CONF)
    return info[:3] + (info[-1],)


def provision(path, content, uid, gid):
    with path.open("x") as stream:
        stream.write(content)
    os.chown(path, uid, gid)
    path.chmod(0o640)


def interrupt(sig, frame):
    del sig, frame
    raise InterruptedError("Package fixture interrupted")


def main():
    if len(sys.argv) != 3 or os.getuid() != 0 or os.geteuid() != 0:
        print("Usage as root on ngc-test-vm: test_package_lifecycle.py ROOT_OWNED_DEB SHA256", file=sys.stderr)
        return 2
    if call("hostname", "-s").stdout.strip() != "ngc-test-vm":
        raise RuntimeError("Only ngc-test-vm is authorised for this package fixture")
    package = Path(sys.argv[1])
    if not package.is_absolute() or package != package.resolve(strict=True):
        raise RuntimeError("Expected canonical package path")
    for path in package.parents:
        info = path.lstat()
        if info.st_uid != 0 or info.st_mode & 0o022 or not stat.S_ISDIR(info.st_mode):
            raise RuntimeError(f"Unsafe package parent {path}")
    if record(package)[:3] != (0, 0, 0o640) or record(package)[-1] != sys.argv[2]:
        raise RuntimeError("Package ownership, permissions or SHA256 mismatch")
    if (call("dpkg-deb", "-f", package, "Package").stdout.strip() != NAME or
            call("dpkg-deb", "-f", package, "Version").stdout.strip() != VERSION or
            call("dpkg-deb", "-f", package, "Architecture").stdout.strip() !=
            call("dpkg", "--print-architecture").stdout.strip()):
        raise RuntimeError("Wrong package")
    if (pkg_status() != ["ii", "1.0~dev1"] or not inactive() or not disabled() or
            show("DropInPaths") or DROP.exists() or DROP.is_symlink() or
            not directory(DROP.parent, 0, 0, 0o755) or
            call("systemctl", "is-active", "nut-group-monitor.service",
                 required=False).stdout.strip() != "inactive"):
        raise RuntimeError("Expected dev1, disabled and inactive units, no drop-ins")
    ngc, nut = pwd.getpwnam("ngc"), pwd.getpwnam("nut")
    if (ngc.pw_uid in (0, nut.pw_uid) or ngc.pw_gid in (0, nut.pw_gid) or
            set(os.getgrouplist("ngc", ngc.pw_gid)) != {ngc.pw_gid}):
        raise RuntimeError("Invalid service identity")
    if ("MODE=TEST" not in CONF.read_text().splitlines() or
            record(CONF)[:3] != (0, ngc.pw_gid, 0o640) or
            not directory(BASE, 0, 0, 0o755) or
            not directory(BASE / "test", 0, 0, 0o755) or
            not directory(BASE / "test/state", ngc.pw_uid, ngc.pw_gid, 0o700, True) or
            not directory(BASE / "test/publish", ngc.pw_uid, nut.pw_gid, 0o2750, True) or
            (BASE / "live").exists() or (BASE / "live").is_symlink()):
        raise RuntimeError("Fixture requires pristine empty dev1 TEST state and no LIVE tree")

    baseline_config = config_identity()
    signal.signal(signal.SIGTERM, interrupt)
    signal.signal(signal.SIGINT, interrupt)
    root = Path(tempfile.mkdtemp(prefix="ngc-pkg-life-", dir="/var/lib"))
    root.chmod(0o755)
    print(f"Fixture: {root}", flush=True)
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.bind(("127.0.0.1", 0))
    server.listen(4)
    server.settimeout(0.2)
    port = server.getsockname()[1]
    modes = ("test", "live")
    data = {m: BASE / m / "publish" / ("control.test.dev" if m == "test" else "control.dev")
            for m in modes}
    cfg = {m: root / (m + ".conf") for m in modes}
    power = "OL"
    stop = threading.Event()
    errors = []
    processes = []
    logs = []
    drop_created = False
    ok = False
    safe = True

    def serve():
        try:
            while not stop.is_set():
                try:
                    conn, _ = server.accept()
                except socket.timeout:
                    continue
                try:
                    with conn, conn.makefile("rb") as stream:
                        conn.settimeout(3)
                        observed = power
                        charge = "75" if observed == "OB" else "100"
                        first = stream.readline(1024).rstrip(b"\r\n")
                        if first == b"GET VAR zinto battery.voltage":
                            conn.sendall(b'VAR zinto battery.voltage "27.30"\n')
                            q = stream.readline(1024).rstrip(b"\r\n")
                            if q == b"LOGOUT":
                                conn.sendall(b"OK Goodbye\n")
                            elif q:
                                raise RuntimeError(f"Unexpected diagnostic command {q!r}")
                            continue
                        for i, (var, value) in enumerate((("ups.status", observed), ("battery.charge", charge))):
                            q = first if i == 0 else stream.readline(1024).rstrip(b"\r\n")
                            if not q:
                                break
                            if q != f"GET VAR zinto {var}".encode():
                                raise RuntimeError(f"Unexpected NUT query {q!r}")
                            conn.sendall(f'VAR zinto {var} "{value}"\n'.encode())
                        else:
                            q = stream.readline(1024).rstrip(b"\r\n")
                            if not q:
                                continue
                            m = next((m for m in modes if q ==
                                      f"GET VAR control-{m} shutdown.group".encode()), None)
                            if m is None:
                                raise RuntimeError(f"Unexpected NUT query {q!r}")
                            group = data[m].read_text().split("shutdown.group: ")[1].strip()
                            conn.sendall(f'VAR control-{m} shutdown.group "{group}"\n'.encode())
                            q = stream.readline(1024).rstrip(b"\r\n")
                            if q == b"LOGOUT":
                                conn.sendall(b"OK Goodbye\n")
                            elif q:
                                raise RuntimeError(f"Unexpected NUT command {q!r}")
                except (BrokenPipeError, ConnectionResetError):
                    continue
        except (OSError, RuntimeError, IndexError) as exc:
            if not stop.is_set():
                errors.append(str(exc))

    thread = threading.Thread(target=serve, daemon=True)

    def wait(predicate, proc=None, seconds=20):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if errors:
                raise RuntimeError(errors[0])
            if proc is not None and proc.poll() is not None:
                raise RuntimeError(f"Foreground exited: {proc.returncode}")
            if predicate():
                return True
            time.sleep(0.15)
        return False

    def args(m):
        return [BIN, "--run-" + m, "--config", str(cfg[m]), "--state-dir",
                str(BASE / m / "state"), "--publish-dir", str(BASE / m / "publish")]

    def start(m, label, initialise=False):
        log = root / (label + ".log")
        logs.append(log)
        with log.open("wb") as stream:
            proc = subprocess.Popen(args(m) + (["--initialise"] if initialise else []),
                                    user=ngc.pw_uid, group=ngc.pw_gid, extra_groups=[],
                                    stdout=stream, stderr=subprocess.STDOUT,
                                    stdin=subprocess.DEVNULL, cwd=root)
        processes.append(proc)
        return proc, log

    def end(proc):
        proc.terminate()
        return proc.wait(timeout=12) == 0

    def group(m, n):
        return data[m].read_text().endswith(f"shutdown.group: {n}\n")

    def snapshot(*selected):
        result = {"config": config_identity()}
        for m in selected:
            for leaf in ("state", "publish"):
                paths = sorted((BASE / m / leaf).iterdir())
                result.update({str(p): record(p) for p in paths})
        return result

    def bootstrap(m):
        nonlocal power
        provision(cfg[m], f"MODE={m.upper()}\nNUT_TRANSPORT=PLAIN\n"
                  f"NUT_SERVER=127.0.0.1\nNUT_PORT={port}\n"
                  f"PHYSICAL_UPS=zinto\nCONTROL_UPS=control-{m}\n"
                  "INTERVAL=1\nCONNECT_TIMEOUT=1\nQUERY_TIMEOUT=2\n"
                  "RESET_DELAY=12\nGROUP 2 300 75\n", 0, ngc.pw_gid)
        provision(data[m], "device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                  "ups.status: OL\nshutdown.group: 0\n", ngc.pw_uid, nut.pw_gid)
        power = "OL"
        proc, log = start(m, m + "-bootstrap", True)
        check(f"{m.upper()} bootstrap confirms group zero",
              wait(lambda: "startup reconciled; group=0" in log.read_text(), proc))
        power = "OB"
        check(f"{m.upper()} durable event publishes and confirms group two",
              wait(lambda: group(m, 2) and "confirmed group=2" in log.read_text(), proc))
        power = "WAIT"
        check(f"{m.upper()} freezes active event before package operation",
              wait(lambda: "UPS power status uncertain" in log.read_text(), proc))
        check(f"{m.upper()} bootstrap stops cleanly", end(proc))

    def service_log():
        invocation = show("InvocationID")
        if not invocation or set(invocation) == {"0"}:
            return ""
        return call("journalctl", "-b", "--no-pager", "-o", "cat",
                    "_SYSTEMD_INVOCATION_ID=" + invocation, required=False).stdout

    def service_start():
        call("systemctl", "start", UNIT)
        return wait(lambda: show("ActiveState") == "active" and
                    "startup reconciled; group=2" in service_log())

    def upgrade():
        result = call("dpkg", "-i", package, timeout=90)
        print(result.stdout, end="", flush=True)
        if result.stderr:
            print(result.stderr, end="", file=sys.stderr, flush=True)

    try:
        if port == 3493 or port <= 1024:
            raise RuntimeError("Non-isolated port")
        thread.start()
        bootstrap("test")
        DROP.mkdir(mode=0o755)
        drop_created = True
        override = DROP / "10-ngc-package-fixture.conf"
        override.write_text("[Service]\nExecStartPre=\nExecStartPre=" + BIN +
                            " --check-config --config " + str(cfg["test"]) +
                            "\nExecStart=\nExecStart=" + " ".join(args("test")) + "\n")
        override.chmod(0o644)
        call("systemctl", "daemon-reload")
        check("Installed dev1 unit restores group two without initialisation", service_start())
        before = snapshot("test")
        upgrade()
        check("Upgrade installs dev2 and stops running TEST service", pkg_status() == ["ii", VERSION] and
              inactive() and disabled() and show("MainPID") == "0")
        check("Upgrade preserves TEST record, publication, locks and conffile", snapshot("test") == before)
        check("New LIVE directories have correct ownership and remain empty",
              directory(BASE / "live", 0, 0, 0o755) and
              directory(BASE / "live/state", ngc.pw_uid, ngc.pw_gid, 0o700, True) and
              directory(BASE / "live/publish", ngc.pw_uid, nut.pw_gid, 0o2750, True))
        check("Installed dev2 exposes both modes and unchanged valid config",
              "--run-live" in call(BIN, "--help").stdout and "mode=TEST" in call(BIN, "--check-config").stdout)
        call("systemd-analyze", "verify", UNIT)
        # Keep the existing TEST event frozen while bootstrapping LIVE.
        bootstrap("live")
        check("Upgraded TEST unit restores original event", service_start())
        both = snapshot("test", "live")
        print(call("dpkg", "-r", NAME, timeout=90).stdout, end="", flush=True)
        check("Removal stops running service and retains conffile", pkg_status() == ["rc", VERSION] and
              inactive() and not Path(BIN).exists())
        check("Removal preserves both real event records, definitions, locks and config",
              snapshot("test", "live") == both)
        upgrade()
        check("Reinstallation does not start or enable unit", pkg_status() == ["ii", VERSION] and
              inactive() and disabled())
        check("Reinstallation preserves both event domains and original conffile",
              snapshot("test", "live") == both)
        check("Reinstalled TEST unit reconciles active group", service_start())
        proc, log = start("live", "live-restored")
        check("Reinstalled LIVE controller reconciles active group",
              wait(lambda: "startup reconciled; group=2" in log.read_text(), proc))
        time.sleep(2)
        check("No replay or record mutation while observations remain uncertain",
              snapshot("test", "live") == both and "published group=" not in log.read_text() and
              "published group=" not in service_log())
        power = "OL"
        check("Both isolated events reset to group zero before cleanup",
              wait(lambda: group("test", 0) and group("live", 0) and
                   "confirmed group=0" in log.read_text() and "confirmed group=0" in service_log(),
                   proc, 40))
        check("LIVE foreground stops cleanly after reset", end(proc))
        call("systemctl", "stop", UNIT)
        check("TEST unit stops cleanly after reset",
              inactive() and show("Result") == "success" and show("MainPID") == "0")
        check("NUT fixture received only expected read requests", not errors)
        check("Original conffile unchanged", config_identity() == baseline_config)
        check("Both fixture event trees contain only expected files", all(
              {p.name for p in (BASE / m / "state").iterdir()} == {"controller.state", "controller.lock"} and
              {p.name for p in (BASE / m / "publish").iterdir()} ==
              {data[m].name, "control.test.lock" if m == "test" else "control.lock"}
              for m in modes))
        ok = True
    except Exception as exc:
        print(f"Package lifecycle failure: {exc}", file=sys.stderr)
        for log in logs:
            print(f"=== {log.name} ===\n{log.read_text(errors='replace')[-8000:]}", file=sys.stderr)
    finally:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        for proc in processes:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=12)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)
                    safe = False
            if proc.returncode != 0:
                safe = False
        if drop_created:
            try:
                call("systemctl", "stop", UNIT, required=False)
                safe = safe and inactive() and show("MainPID") in ("0", "")
                if safe:
                    override.unlink()
                    DROP.rmdir()
                    call("systemctl", "daemon-reload")
            except Exception as exc:
                print(f"Unit cleanup failed: {exc}", file=sys.stderr)
                safe = False
        stop.set()
        if thread.is_alive():
            thread.join(5)
        server.close()
        safe = safe and not thread.is_alive()
        if ok and safe:
            # Only synthetic events created in the preflight-empty directories,
            # after both zero resets were durably confirmed and services stopped.
            for m in modes:
                for p in (data[m], BASE / m / "publish" /
                          ("control.test.lock" if m == "test" else "control.lock"),
                          BASE / m / "state/controller.state", BASE / m / "state/controller.lock"):
                    p.unlink()
            shutil.rmtree(root)
            check("Fixture removed; dev2 installed, service inactive and disabled",
                  inactive() and disabled() and pkg_status() == ["ii", VERSION] and
                  all(not list((BASE / m / leaf).iterdir())
                      for m in modes for leaf in ("state", "publish")))
        else:
            print(f"Fixture retained for inspection: {root}; do not initialise over saved events.",
                  file=sys.stderr)
    print(f"Package lifecycle summary: {passed} passed, {int(not (ok and safe))} failed")
    return int(not (ok and safe))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Package fixture refused: {exc}", file=sys.stderr)
        sys.exit(1)
