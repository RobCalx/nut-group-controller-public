#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Installed TEST or isolated development LIVE controller, real NUT and TEST monitor."""
import hashlib
import json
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
import time

CONTROLLER = "/usr/sbin/nut-group-controller"
MONITOR = "/usr/sbin/nut-group-monitor"
passed = 0

def check(label, result):
    global passed
    print(f"{label}: {'PASS' if result else 'FAIL'}", flush=True)
    if not result:
        raise RuntimeError(label)
    passed += 1

def call(*args, env=None, required=True, timeout=6):
    r = subprocess.run(list(map(str, args)), text=True, capture_output=True,
                       env=env, timeout=timeout)
    if required and r.returncode:
        raise RuntimeError(f"{args[0]} exit={r.returncode}: {r.stdout}{r.stderr}")
    return r

def directory(path, uid, gid, mode):
    path.mkdir(mode=0o700)
    os.chown(path, uid, gid)
    path.chmod(mode)

def owned(path, content, uid, gid, mode):
    path.write_text(content)
    os.chown(path, uid, gid)
    path.chmod(mode)

def elf(candidates):
    for path in candidates:
        try:
            if path and os.access(path, os.X_OK):
                with open(path, "rb") as f:
                    if f.read(4) == b"\x7fELF":
                        return path
        except OSError:
            pass
    raise RuntimeError(f"No native ELF executable from {candidates}")

def live_executable(path):
    # A root-owned, non-writable copy, not a development checkout binary.
    binary = Path(path)
    if not binary.is_absolute() or binary != binary.resolve(strict=True):
        raise RuntimeError("LIVE fixture binary must have a canonical absolute path")
    for parent in binary.parents:
        info = parent.lstat()
        if info.st_uid != 0 or info.st_mode & 0o022 or not stat.S_ISDIR(info.st_mode):
            raise RuntimeError(f"Untrusted LIVE fixture binary ancestor: {parent}")
    info = binary.lstat()
    if (not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or info.st_uid != 0 or
            stat.S_IMODE(info.st_mode) != 0o755):
        raise RuntimeError("LIVE fixture binary requires a root-owned regular file mode 0755")
    return elf((str(binary),))

def installed_snapshot():
    result = {}
    paths = [Path("/etc/nut/nut-group-controller.conf"),
             Path("/etc/nut/nut-group-monitor.conf"), Path("/etc/nut/nut-group-actions")]
    for base in (Path("/var/lib/nut-group-controller"), Path("/var/lib/nut-group-monitor")):
        if base.is_dir():
            paths.extend(sorted(base.rglob("*")))
    for path in paths:
        s = path.lstat()
        if path.is_symlink():
            raise RuntimeError(f"Unexpected installed symlink: {path}")
        result[str(path)] = (s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode),
                             hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None)
    return result

def interrupted(sig, frame):
    del sig, frame
    raise InterruptedError("Integration fixture interrupted")

def main():
    args = sys.argv[1:]
    ignore_off = bool(args and args[-1] == "--ignore-off")
    if ignore_off:
        args = args[:-1]
    if (os.getuid() != 0 or os.geteuid() != 0 or
            not (not args or (len(args) == 2 and args[0] == "--live-controller"))):
        print("Run as root, on the development machine only: "
              "[--live-controller /absolute/root-owned/binary] [--ignore-off]", file=sys.stderr)
        return 2
    live = len(args) == 2
    controller = live_executable(args[1]) if live else CONTROLLER
    mode = "LIVE" if live else "TEST"
    if live and "--run-live" not in call(controller, "--help").stdout:
        raise RuntimeError("The supplied controller binary has no LIVE command")
    for name in ("nut-group-controller", "nut-group-monitor"):
        status = call("systemctl", "is-active", name + ".service", required=False).stdout.strip()
        if status != "inactive":
            raise RuntimeError(f"Installed unit must be inactive: {name} ({status})")
    if call(CONTROLLER, "--version").stdout.strip() != "nut-group-controller 1.0.1":
        raise RuntimeError("Unexpected installed controller version")
    if call(controller, "--version").stdout.strip() != "nut-group-controller 1.0.1":
        raise RuntimeError("Unexpected fixture controller version")
    if call(MONITOR, "--version").stdout.strip() != "nut-group-monitor 1.1.1":
        raise RuntimeError("Unexpected installed monitor version")
    ngc = pwd.getpwnam("ngc")
    nut = pwd.getpwnam("nut")
    verifier = pwd.getpwnam("ngm-verify")
    if len({0, ngc.pw_uid, nut.pw_uid, verifier.pw_uid}) != 4 or ngc.pw_gid == nut.pw_gid:
        raise RuntimeError("Separate service identities required")
    if set(os.getgrouplist("ngc", ngc.pw_gid)) != {ngc.pw_gid}:
        raise RuntimeError("ngc must not have supplemental groups")
    driver = elf(("/lib/nut/dummy-ups", "/usr/lib/nut/dummy-ups", shutil.which("dummy-ups")))
    upsd = elf(("/usr/lib/nut/upsd", "/lib/nut/upsd", shutil.which("upsd")))
    upsc = elf(("/usr/bin/upsc", shutil.which("upsc")))
    baseline = installed_snapshot()
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    root = Path(tempfile.mkdtemp(prefix="ngc-e2e-", dir="/var/lib"))
    root.chmod(0o755)
    token = root.name.rsplit("-", 1)[-1].replace("-", "_")
    physical = "p_" + token
    control = "c_" + token
    mark = "NGC integration " + token
    processes, logs = [], []
    expected_stopped = set()
    ok = False
    safe = True
    try:
        conf, nutstate, state, pub, mstate = [root / n for n in
                                             ("conf", "nutstate", "state", "publish", "monitor")]
        if live:
            directory(root / "live", 0, 0, 0o755)
            state, pub = root / "live/state", root / "live/publish"
            directory(root / "test", 0, 0, 0o755)
            directory(root / "test/publish", ngc.pw_uid, nut.pw_gid, 0o2750)
            directory(root / "test/state", ngc.pw_uid, ngc.pw_gid, 0o700)
        directory(conf, 0, nut.pw_gid, 0o750)
        directory(nutstate, nut.pw_uid, nut.pw_gid, 0o700)
        directory(state, ngc.pw_uid, ngc.pw_gid, 0o700)
        directory(pub, ngc.pw_uid, nut.pw_gid, 0o2750)
        directory(mstate, 0, 0, 0o700)
        for monitor_mode in ("test", "live"):
            directory(mstate / monitor_mode, 0, 0, 0o700)
            directory(mstate / monitor_mode / "monitor", nut.pw_uid, nut.pw_gid, 0o700)
        physical_file = root / "physical.dev"
        control_file = pub / ("control.dev" if live else "control.test.dev")
        def physical_data(power, charge):
            if ignore_off and power == "OB":
                power = "OB OFF"
            return ("device.mfr: Local\ndevice.model: Isolated Test UPS\n"
                    f"ups.status: {power}\nbattery.charge: {charge}\n")
        owned(physical_file, physical_data("OL", 100), 0, nut.pw_gid, 0o640)
        owned(control_file, "device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
              "ups.status: OL\nshutdown.group: 0\n", ngc.pw_uid, nut.pw_gid, 0o640)
        if live:
            sentinel = root / "test/publish/control.test.dev"
            owned(sentinel, control_file.read_text(), ngc.pw_uid, nut.pw_gid, 0o640)
            sentinel_original = (sentinel.stat().st_ino, sentinel.stat().st_mtime_ns,
                                 sentinel.read_bytes())
        def change(power, charge):
            previous = int(physical_file.stat().st_mtime)
            new = root / "physical.next"
            owned(new, physical_data(power, charge), 0, nut.pw_gid, 0o640)
            current = max(int(time.time()), previous + 1)
            os.utime(new, (current, current))
            os.replace(new, physical_file)

        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        if port <= 1024 or port == 3493:
            raise RuntimeError("Unexpected isolated port")
        owned(conf / "nut.conf", "MODE=standalone\n", 0, nut.pw_gid, 0o640)
        owned(conf / "ups.conf",
              f'[{physical}]\n    driver = dummy-ups\n    port = "{physical_file}"\n'
              f'    mode = dummy-once\n    pollinterval = 1\n'
              f'[{control}]\n    driver = dummy-ups\n    port = "{control_file}"\n'
              '    mode = dummy-once\n    pollinterval = 1\n', 0, nut.pw_gid, 0o640)
        owned(conf / "upsd.conf", f'STATEPATH "{nutstate}"\nLISTEN 127.0.0.1 {port}\n',
              0, nut.pw_gid, 0o640)
        owned(conf / "upsd.users", "", 0, nut.pw_gid, 0o640)
        nutenv = dict(os.environ, NUT_CONFPATH=str(conf), NUT_STATEPATH=str(nutstate),
                      NUT_ALTPIDPATH=str(nutstate), NUT_PIDPATH=str(nutstate),
                      NUT_DEBUG_LEVEL="2")
        common = (f"NUT_SERVER=127.0.0.1\nNUT_PORT={port}\nPHYSICAL_UPS={physical}\n"
                  f"CONTROL_UPS={control}\nMODE=TEST\nNUT_TRANSPORT=PLAIN\n"
                  "INTERVAL=1\nCONNECT_TIMEOUT=1\nQUERY_TIMEOUT=3\n")
        cfg = root / "controller.conf"
        mcfg = root / "monitor.conf"
        actions = root / "actions"
        owned(cfg, common.replace("MODE=TEST", "MODE=" + mode) +
              f"IGNORE_OFF_STATUS={'YES' if ignore_off else 'NO'}\n"
              "RESET_DELAY=12\nGROUP 1 4 -\nGROUP 2 300 75\n",
              0, ngc.pw_gid, 0o640)
        owned(actions, f'LOG "{mark}"\n', 0, nut.pw_gid, 0o640)
        owned(mcfg, common + f"LOCAL_GROUP=2\nACTION_FILE={actions}\n", 0, nut.pw_gid, 0o640)
        check(f"Configuration checks accept isolated {mode} controller and TEST monitor",
              f"mode={mode}" in call(controller, "--check-config", "--config", cfg).stdout and
              "mode=TEST" in call(MONITOR, "--check-config", "--config", mcfg).stdout)

        def start(args, name, identity=None, env=None):
            path = root / (name + ".log")
            logs.append(path)
            kwargs = {}
            if identity:
                kwargs = dict(user=identity.pw_uid, group=identity.pw_gid, extra_groups=[])
            with path.open("wb") as stream:
                proc = subprocess.Popen(list(map(str, args)), cwd=root, env=env,
                                        stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT,
                                        **kwargs)
            processes.append((name, proc))
            return proc
        def alive():
            for name, proc in processes:
                if proc not in expected_stopped and proc.poll() is not None:
                    raise RuntimeError(f"{name} exited with status {proc.returncode}")
        def wait(predicate, seconds=18):
            deadline = time.monotonic() + seconds
            while time.monotonic() < deadline:
                alive()
                if predicate():
                    return True
                time.sleep(0.2)
            return False
        def read(device, var):
            try:
                r = call(upsc, f"{device}@127.0.0.1:{port}", var, env=nutenv,
                         required=False, timeout=2)
                return r.stdout.strip() if r.returncode == 0 else None
            except subprocess.TimeoutExpired:
                return None
        def group_is(group):
            return read(control, "shutdown.group") == str(group)
        def monitor_record(phase, authority=False):
            r = call(MONITOR, "--status", "--config", mcfg, "--state-dir", mstate,
                     required=False, timeout=3)
            return (r.returncode == 0 and f"monitor_record={phase}" in r.stdout and
                    (not authority or f"authority_record={phase}" in r.stdout))
        def controller_log():
            return "".join((root / n).read_text(errors="replace") for n in
                           ("controller.log", "controller-restart.log") if (root / n).exists())
        def marks():
            r = call("journalctl", "-b", "-t", "nut-group-monitor", "--grep", mark,
                     "--no-pager", "-o", "json", required=False)
            return sum("TEST: action LOG: " + mark in str(json.loads(line).get("MESSAGE", ""))
                       for line in r.stdout.splitlines() if line.startswith("{"))
        def stop_proc(p):
            expected_stopped.add(p)
            p.terminate()
            return p.wait(timeout=12) == 0
        print(f"Isolated endpoint: 127.0.0.1:{port}, devices={physical},{control}", flush=True)
        for device in (physical, control):
            start([driver, "-D", "-D", "-F", "-u", "nut", "-g", "nut", "-a", device],
                  "driver-" + device, nut, nutenv)
        check("Both independent real driver sockets created",
              wait(lambda: all((nutstate / ("dummy-ups-" + d)).is_socket() for d in (physical, control)), 20))
        start([upsd, "-D", "-D", "-F", "-u", "nut"], "upsd", nut, nutenv)
        check(f"Real upsd publishes online physical UPS and isolated {mode} group zero",
              wait(lambda: group_is(0) and read(physical, "ups.status") == "OL" and
                   read(physical, "battery.charge") in ("100", "100.0", "100.00"), 25))
        controller_args = [controller, "--run-live" if live else "--run-test",
                           "--config", cfg, "--state-dir", state, "--publish-dir", pub]
        cp = start([*controller_args, "--initialise"], "controller", ngc)
        check(f"{mode} controller reconciles online zero",
              wait(lambda: f"{mode}: startup reconciled; group=0" in controller_log()))
        if ignore_off:
            check("Opt-in creates v2 state and records warning",
                  (state / "controller.state").read_bytes()[8:10] == b"\x00\x02" and
                  "IGNORE_OFF_STATUS=YES" in controller_log())
        mp = start([MONITOR, "--run-test", "--config", mcfg, "--state-dir", mstate],
                   "monitor")
        check("Installed TEST monitor persists separate idle state",
              wait(lambda: monitor_record("ARMED", authority=True)))
        check("No TEST action during idle", marks() == 0)

        change("OB", 100)
        if ignore_off:
            check("Real upsd publishes exact OB OFF status",
                  wait(lambda: set((read(physical, "ups.status") or "").split()) == {"OB", "OFF"}))
        check("Time threshold publishes group one despite full battery",
              wait(lambda: group_is(1) and "confirmed group=1" in controller_log()))
        check("Local group two monitor does not act at group one", marks() == 0)
        change("OB", 75)
        check("Charge threshold publishes group two through actual upsd",
              wait(lambda: group_is(2) and "confirmed group=2" in controller_log()))
        check("Monitor executes one TEST LOG action at group two", wait(lambda: marks() == 1))

        check("TEST monitor stops cleanly", stop_proc(mp))
        mp = start([MONITOR, "--run-test", "--config", mcfg, "--state-dir", mstate],
                   "monitor-restart")
        check("Restart restores durable monitor latch", wait(lambda: monitor_record("LATCHED")))
        time.sleep(4)
        alive()
        check("Restart with group two does not repeat TEST action", marks() == 1 and group_is(2))

        if live:
            original = (control_file.stat().st_ino, control_file.stat().st_mtime_ns,
                        control_file.read_bytes())
            check("LIVE control definition has dedicated owner and reader group",
                  control_file.stat().st_uid == ngc.pw_uid and
                  control_file.stat().st_gid == nut.pw_gid and
                  stat.S_IMODE(control_file.stat().st_mode) == 0o640)
            check("LIVE controller stops cleanly at active group two", stop_proc(cp))
            cp = start(controller_args, "controller-restart", ngc)
            restart_log = root / "controller-restart.log"
            check("LIVE controller restores active durable group through real upsd",
                  wait(lambda: "LIVE: startup reconciled; group=2" in restart_log.read_text()))
            time.sleep(3)
            alive()
            check("LIVE restart does not replace definition or repeat monitor action",
                  group_is(2) and marks() == 1 and
                  "published group=" not in restart_log.read_text() and
                  (control_file.stat().st_ino, control_file.stat().st_mtime_ns,
                   control_file.read_bytes()) == original)
        mains_before = controller_log().count("UPS reports mains power")
        change("OL", 100)
        check("Mains return observed while group remains two",
              wait(lambda: controller_log().count("UPS reports mains power") > mains_before and group_is(2)))
        time.sleep(2)
        alive()
        battery_before = controller_log().count("UPS reports battery power")
        change("OB", 99)
        check("Short mains interruption freezes group and event",
              wait(lambda: controller_log().count("UPS reports battery power") > battery_before and group_is(2)))
        check("Short mains return does not rearm monitor", marks() == 1)
        mains_before = controller_log().count("UPS reports mains power")
        change("OL", 100)
        check("Stable mains starts new recovery interval",
              wait(lambda: controller_log().count("UPS reports mains power") > mains_before and group_is(2)))
        check("Stable mains reset published and confirmed through real upsd",
              wait(lambda: group_is(0) and "confirmed group=0" in controller_log(), 25))
        check("Monitor durably rearms after group zero",
              wait(lambda: monitor_record("ARMED", authority=True)))
        change("OB", 75)
        check("Fresh outage after reset raises group two again",
              wait(lambda: group_is(2) and controller_log().count("published group=2;") == 2 and
                   controller_log().rfind("confirmed group=2") >
                   controller_log().rfind("published group=2;")))
        check("Exactly one new TEST action after durable reset", wait(lambda: marks() == 2))
        if ignore_off:
            check("New event retains v2 policy after recovery",
                  (state / "controller.state").read_bytes()[8:10] == b"\x00\x02")
        check("Both foreground programs stop cleanly", stop_proc(mp) and stop_proc(cp))
        if live:
            check("LIVE never touched separate TEST sentinel or created TEST state",
                  (sentinel.stat().st_ino, sentinel.stat().st_mtime_ns,
                   sentinel.read_bytes()) == sentinel_original and
                  list(sentinel.parent.iterdir()) == [sentinel] and
                  not list((root / "test/state").iterdir()) and
                  not (pub / "control.test.dev").exists())
        check("Installed configurations and regular state untouched", installed_snapshot() == baseline)
        ok = True
    except Exception as exc:
        print(f"Integration failure: {exc}", file=sys.stderr)
        for path in logs:
            print(f"=== {path.name} ===\n{path.read_text(errors='replace')[-10000:]}", file=sys.stderr)
    finally:
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        for name, proc in reversed(processes):
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    try:
                        proc.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        safe = False
                    # A forced monitor-supervisor stop cannot prove descendants reaped.
                    if name.startswith("monitor") or name.startswith("controller"):
                        safe = False
            if (name.startswith("monitor") or name.startswith("controller")) and proc.returncode != 0:
                safe = False
        if safe:
            shutil.rmtree(root)
            print("Isolated NUT processes and fixture removed", flush=True)
        else:
            print(f"Cleanup incomplete: inspect fixture {root}", file=sys.stderr)
    print(f"Isolated {mode} integration summary: {passed} passed, {int(not (ok and safe))} failed")
    return int(not (ok and safe))

if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Integration refused: {exc}", file=sys.stderr)
        sys.exit(1)
