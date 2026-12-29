#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Root-only temporary systemd fixture, with optional explicit LIVE drop-in."""
import grp
import json
import os
import pathlib
import pwd
import shutil
import shlex
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time

QUERIES = (b"GET VAR zinto ups.status", b"GET VAR zinto battery.charge",
           b"GET VAR control shutdown.group")
passed = failed = 0

def check(label, ok):
    global passed, failed
    print(f"{label}: {'PASS' if ok else 'FAIL'}", flush=True)
    if ok:
        passed += 1
    else:
        failed += 1
        raise RuntimeError(label)

def call(*args, required=True, timeout=30):
    r = subprocess.run(list(map(str, args)), text=True, capture_output=True, timeout=timeout)
    if required and r.returncode:
        raise RuntimeError(f"{args[0]} failed: {r.stdout} {r.stderr}")
    return r

def show(unit, prop):
    return call("systemctl", "show", unit, "-p", prop, "--value").stdout.strip()

def wait_for(predicate, seconds=12):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(0.2)
    return False

def entries(unit):
    result = call("journalctl", "-b", "--no-pager", "-o", "json", f"_SYSTEMD_UNIT={unit}")
    return [json.loads(line) for line in result.stdout.splitlines() if line.startswith("{")]

def logged(unit, message, priority):
    return any(message in str(e.get("MESSAGE", "")) and str(e.get("PRIORITY")) == str(priority)
               for e in entries(unit))

def owner(path, uid, gid, mode):
    s = path.stat()
    return s.st_uid == uid and s.st_gid == gid and stat.S_IMODE(s.st_mode) == mode

def write_owned(path, content, uid, gid, mode):
    path.write_text(content)
    os.chown(path, uid, gid)
    path.chmod(mode)

def make_dir(path, uid, gid, mode):
    path.mkdir(mode=0o700)
    os.chown(path, uid, gid)
    path.chmod(mode)

def interrupted(sig, frame):
    del sig, frame
    raise InterruptedError("systemd fixture interrupted")

def main():
    global failed
    if len(sys.argv) not in (3, 4) or os.getuid() != 0 or os.geteuid() != 0:
        print("Usage as root: test_systemd.py BINARY UNIT_FILE [LIVE_DROPIN]", file=sys.stderr)
        return 2
    live = len(sys.argv) == 4
    mode = "LIVE" if live else "TEST"
    account = pwd.getpwnam("ngc")
    ngc_gid = grp.getgrnam("ngc").gr_gid
    nut_uid = pwd.getpwnam("nut").pw_uid
    nut_gid = grp.getgrnam("nut").gr_gid
    if (account.pw_uid in (0, nut_uid) or ngc_gid in (0, nut_gid) or
        account.pw_gid != ngc_gid or pathlib.Path(account.pw_shell).name not in ("nologin", "false") or
        account.pw_dir != "/nonexistent" or set(os.getgrouplist("ngc", ngc_gid)) != {ngc_gid}):
        raise RuntimeError("ngc must be a dedicated non-login identity with its own group")
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    template = pathlib.Path(sys.argv[2]).read_text()
    if ("--initialise" in template or "--run-live" in template or
        template.count("ExecStart=") != 1 or template.count("ExecStartPre=") != 1 or
        "User=ngc\n" not in template or "Group=ngc\n" not in template or
        [line for line in template.splitlines() if line.startswith("RuntimeDirectory=")] !=
        ["RuntimeDirectory=nut-group-controller-test"] or
        "RuntimeDirectoryMode=0700\n" not in template or "RuntimeDirectoryPreserve=no\n" not in template or
        template.count("--status-dir /run/nut-group-controller-test") != 1 or
        [line for line in template.splitlines() if line.startswith("ReadOnlyPaths=")] !=
        ["ReadOnlyPaths=/run"] or
        [line for line in template.splitlines() if line.startswith("ReadWritePaths=")] !=
        ["ReadWritePaths=/var/lib/nut-group-controller/test/state "
         "/var/lib/nut-group-controller/test/publish /run/nut-group-controller-test"]):
        raise RuntimeError("Unexpected TEST service template")
    if live:
        live_template = pathlib.Path(sys.argv[3]).read_text()
        # The supplied drop-in must contain only these exact mode changes.
        expected = ["[Unit]", "Description=NUT Shutdown Group Controller (LIVE)", "[Service]",
                    "ExecStart=", "ExecStart=/usr/sbin/nut-group-controller --run-live "
                    "--config /etc/nut/nut-group-controller.conf --state-dir "
                    "/var/lib/nut-group-controller/live/state --publish-dir "
                    "/var/lib/nut-group-controller/live/publish --status-dir /run/nut-group-controller-live", "ReadWritePaths=",
                    "ReadWritePaths=/var/lib/nut-group-controller/live/state "
                    "/var/lib/nut-group-controller/live/publish /run/nut-group-controller-live", "RuntimeDirectory=",
                    "RuntimeDirectory=nut-group-controller-live",
                    "RuntimeDirectoryMode=0700", "RuntimeDirectoryPreserve=no"]
        if [line for line in live_template.splitlines()
                if line.strip() and not line.startswith("#")] != expected:
            raise RuntimeError("Unexpected LIVE drop-in template")
    # Unique, root-controlled directory, no production filenames or units.
    base = pathlib.Path(tempfile.mkdtemp(prefix="ngc-systemd-", dir="/var/lib"))
    base.chmod(0o755)
    unit = base.name + ".service"
    unit_path = pathlib.Path("/run/systemd/system") / unit
    drop_dir = unit_path.with_name(unit + ".d")
    drop_path = drop_dir / "90-live.conf"
    # Separate top-level fixture parents mirror the independent production
    # RuntimeDirectory paths, while preserving the required mode suffix.
    test_run_root = pathlib.Path("/run") / (base.name + "-test")
    live_run_root = pathlib.Path("/run") / (base.name + "-live")
    run_roots = (test_run_root, live_run_root)
    test_status_dir = test_run_root / "nut-group-controller-test"
    live_status_dir = live_run_root / "nut-group-controller-live"
    status_dir = live_status_dir if live else test_status_dir
    other_status_dir = test_status_dir if live else live_status_dir
    snapshot = status_dir / "status.snapshot"
    if (unit_path.exists() or unit_path.is_symlink() or drop_dir.exists() or
            drop_dir.is_symlink() or any(p.exists() or p.is_symlink() for p in run_roots)):
        base.rmdir()
        raise RuntimeError("Unexpected unit collision")
    binary = base / "nut-group-controller"
    config = base / "controller.conf"
    test_state, test_pub = (base / "test/state", base / "test/publish") if live else (base / "state", base / "publish")
    state, pub = (base / "live/state", base / "live/publish") if live else (test_state, test_pub)
    data = pub / ("control.dev" if live else "control.test.dev")
    normal = template.replace("/usr/sbin/nut-group-controller", str(binary)).replace(
        "/etc/nut/nut-group-controller.conf", str(config)).replace(
        "/var/lib/nut-group-controller/test/state", str(test_state)).replace(
        "/var/lib/nut-group-controller/test/publish", str(test_pub))
    normal = normal.replace("/run/nut-group-controller-test", str(test_status_dir)).replace(
        "RuntimeDirectory=nut-group-controller-test\n",
        f"RuntimeDirectory={test_status_dir.relative_to('/run')}\n")
    normal = normal.replace("SyslogIdentifier=nut-group-controller\n",
                            "SyslogIdentifier=" + base.name + "\n")
    if live:
        live_normal = live_template.replace("/usr/sbin/nut-group-controller", str(binary)).replace(
            "/etc/nut/nut-group-controller.conf", str(config)).replace(
            "/var/lib/nut-group-controller/live/state", str(state)).replace(
            "/var/lib/nut-group-controller/live/publish", str(pub))
        live_normal = live_normal.replace("/run/nut-group-controller-live", str(live_status_dir)).replace(
            "RuntimeDirectory=nut-group-controller-live\n",
            f"RuntimeDirectory={live_status_dir.relative_to('/run')}\n")
        bootstrap_source = live_normal
    else:
        bootstrap_source = normal
    bootstrap = "\n".join(line + " --initialise" if line.startswith("ExecStart=") and
                           line != "ExecStart=" else line
                           for line in bootstrap_source.splitlines()) + "\n"
    errors = []
    battery = threading.Event()
    outage = threading.Event()
    stop = threading.Event()
    contacted = threading.Event()
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    thread = None
    installed = False
    created_run_roots = []
    try:
        # Root-owned parents; systemd provisions only the selected leaf.
        for root in run_roots:
            root.mkdir(mode=0o755)
            created_run_roots.append(root)
            root.chmod(0o755)
        shutil.copyfile(sys.argv[1], binary)
        os.chown(binary, 0, 0); binary.chmod(0o755)
        if not live:
            make_dir(other_status_dir, account.pw_uid, ngc_gid, 0o700)
            status_sentinel = other_status_dir / "sentinel"
            write_owned(status_sentinel, "other mode diagnostic sentinel\n",
                        account.pw_uid, ngc_gid, 0o600)
        if live:
            make_dir(base / "test", 0, 0, 0o755)
            make_dir(base / "live", 0, 0, 0o755)
            make_dir(test_state, account.pw_uid, ngc_gid, 0o700)
            make_dir(test_pub, account.pw_uid, nut_gid, 0o2750)
            test_sentinel = test_pub / "control.test.dev"
            write_owned(test_sentinel, "TEST fixture sentinel; never publish\n",
                        account.pw_uid, nut_gid, 0o640)
            sentinel_before = (test_sentinel.stat().st_ino, test_sentinel.stat().st_mtime_ns,
                               test_sentinel.read_bytes())
        make_dir(state, account.pw_uid, ngc_gid, 0o700)
        make_dir(pub, account.pw_uid, nut_gid, 0o2750)
        write_owned(data, "device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                    "ups.status: OL\nshutdown.group: 0\n", account.pw_uid, nut_gid, 0o640)
        server.bind(("127.0.0.1", 0))
        server.listen(4)
        server.settimeout(0.2)
        port = server.getsockname()[1]
        write_owned(config, f"MODE={mode}\nNUT_TRANSPORT=PLAIN\nNUT_SERVER=127.0.0.1\nNUT_PORT={port}\n"
                    "PHYSICAL_UPS=zinto\nCONTROL_UPS=control\nINTERVAL=1\n"
                    "CONNECT_TIMEOUT=1\nQUERY_TIMEOUT=2\nLOG_REPEAT_INTERVAL=300\n"
                    "GROUP 2 300 75\n", 0, ngc_gid, 0o640)

        def serve():
            try:
                while not stop.is_set():
                    try:
                        conn, _ = server.accept()
                    except socket.timeout:
                        continue
                    contacted.set()
                    try:
                        with conn, conn.makefile("rb") as stream:
                            conn.settimeout(4)
                            request = stream.readline(1024).rstrip(b"\r\n")
                            if not request:
                                continue  # cancelled before first request
                            if request == b"GET VAR zinto battery.voltage":
                                conn.sendall(b"ERR DATA-STALE\n" if outage.is_set() else
                                             b'VAR zinto battery.voltage "27.30"\n')
                                line = stream.readline(1024).rstrip(b"\r\n")
                                if line == b"LOGOUT":
                                    conn.sendall(b"OK Goodbye\n")
                                elif line:
                                    raise ValueError(f"Unexpected diagnostic command: {line!r}")
                                continue
                            if request != QUERIES[0]:
                                raise ValueError(f"Unexpected NUT request: {request!r}")
                            if outage.is_set():
                                conn.sendall(b"ERR DATA-STALE\n")
                                # Library may send LOGOUT, or close on error.
                            else:
                                group = data.read_text().split("shutdown.group: ")[1].strip()
                                power, charge = ("OB", "75") if battery.is_set() else ("OL", "100")
                                replies = [f'VAR zinto ups.status "{power}"',
                                           f'VAR zinto battery.charge "{charge}"',
                                           f'VAR control shutdown.group "{group}"']
                                conn.sendall(replies[0].encode("ascii") + b"\n")
                                for query, reply in zip(QUERIES[1:], replies[1:]):
                                    request = stream.readline(1024).rstrip(b"\r\n")
                                    if not request:
                                        break  # cancelled during controlled stop
                                    if request != query:
                                        raise ValueError(f"Unexpected NUT request: {request!r}")
                                    conn.sendall(reply.encode("ascii") + b"\n")
                            line = stream.readline(1024).rstrip(b"\r\n")
                            if line == b"LOGOUT":
                                try:
                                    conn.sendall(b"OK Goodbye\n")
                                except (BrokenPipeError, ConnectionResetError):
                                    pass
                            elif line:
                                raise ValueError(f"Unexpected NUT request: {line!r}")
                    except (BrokenPipeError, ConnectionResetError):
                        # A stopped one-shot worker may close its connection
                        # before reading the final response.
                        continue
            except (OSError, ValueError) as exc:
                if not stop.is_set():
                    errors.append(str(exc))

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        # Exclusive create, never replace pre-existing /run units.
        with unit_path.open("x") as f:
            f.write(normal)
        installed = True
        unit_path.chmod(0o644)
        call("systemd-analyze", "verify", unit_path)
        check("systemd verifies actual TEST unit with fixture paths", True)
        call("systemctl", "daemon-reload")
        if live:
            live_definition_before = (data.stat().st_ino, data.stat().st_mtime_ns, data.read_bytes())
            call("systemctl", "start", unit, required=False)
            # The TEST command supplies a TEST status path, which is invalid
            # for a LIVE config. Argument validation refuses it before run().
            # A mode mismatch without --status-dir instead returns 1.
            check("Default TEST unit rejects LIVE config without a drop-in",
                  wait_for(lambda: show(unit, "ActiveState") == "failed") and
                  show(unit, "Result") == "exit-code" and show(unit, "ExecMainStatus") == "2" and
                  wait_for(lambda: any(e.get("MESSAGE") == "Invalid arguments; use --help."
                                       for e in entries(unit))) and
                  not contacted.is_set() and not list(test_state.iterdir()) and not list(state.iterdir()) and
                  list(test_pub.iterdir()) == [test_sentinel] and list(pub.iterdir()) == [data] and
                  (test_sentinel.stat().st_ino, test_sentinel.stat().st_mtime_ns,
                   test_sentinel.read_bytes()) == sentinel_before and
                  (data.stat().st_ino, data.stat().st_mtime_ns, data.read_bytes()) == live_definition_before and
                  not live_status_dir.exists())
            call("systemctl", "reset-failed", unit, required=False)
            if not wait_for(lambda: not test_status_dir.exists()):
                raise RuntimeError("Failed TEST unit did not clean its runtime directory")
            make_dir(other_status_dir, account.pw_uid, ngc_gid, 0o700)
            status_sentinel = other_status_dir / "sentinel"
            write_owned(status_sentinel, "other mode diagnostic sentinel\n",
                        account.pw_uid, ngc_gid, 0o600)
            drop_dir.mkdir(mode=0o755)
            with drop_path.open("x") as f:
                f.write(live_normal)
            drop_path.chmod(0o644)
            call("systemctl", "daemon-reload")
            call("systemd-analyze", "verify", unit_path)
            check("LIVE drop-in replaces TEST command and writable paths",
                  "--run-live" in show(unit, "ExecStart") and "--run-test" not in show(unit, "ExecStart") and
                  set(shlex.split(show(unit, "ReadWritePaths"))) == {str(state), str(pub), str(status_dir)})
        status_sentinel_before = (status_sentinel.stat().st_ino,
                                  status_sentinel.stat().st_mtime_ns, status_sentinel.read_bytes())
        runtime_name = show(unit, "RuntimeDirectory")
        runtime_mode = show(unit, "RuntimeDirectoryMode")
        runtime_preserve = show(unit, "RuntimeDirectoryPreserve")
        print(f"Effective RuntimeDirectory={runtime_name}; RuntimeDirectoryMode={runtime_mode}; "
              f"RuntimeDirectoryPreserve={runtime_preserve}", flush=True)
        check("Effective unit selects only its mode-specific private runtime directory",
              runtime_name == str(status_dir.relative_to("/run")) and
              runtime_mode == "0700" and runtime_preserve == "no" and
              str(status_dir) in show(unit, "ExecStart"))
        check("Effective unit explicitly protects /run and allows only selected writable paths",
              shlex.split(show(unit, "ReadOnlyPaths")) == ["/run"] and
              set(shlex.split(show(unit, "ReadWritePaths"))) == {str(state), str(pub), str(status_dir)})
        call("systemctl", "start", unit, required=False)
        check("Normal unit refuses absent state without initialisation",
              wait_for(lambda: show(unit, "ActiveState") == "failed") and
              show(unit, "ExecMainStatus") == "1" and not (state / "controller.state").exists())
        check("Startup refusal is journal ERROR priority 3",
              wait_for(lambda: logged(unit, "startup refused", 3)))
        check("Failed start removes diagnostic runtime directory",
              wait_for(lambda: not status_dir.exists()))
        call("systemctl", "reset-failed", unit, required=False)
        (drop_path if live else unit_path).write_text(bootstrap)
        call("systemctl", "daemon-reload")
        call("systemctl", "start", unit)
        check(f"Explicit one-time {mode} bootstrap establishes durable state",
              wait_for(lambda: (state / "controller.state").exists() and
                       logged(unit, "startup reconciled; group=0", 6)))
        pid = int(show(unit, "MainPID"))
        status = pathlib.Path(f"/proc/{pid}/status").read_text().splitlines()
        fields = dict(line.split(":", 1) for line in status if ":" in line)
        check("Kernel confirms dedicated non-root identity, no privileges",
              all(int(x) == account.pw_uid for x in fields["Uid"].split()) and
              all(int(x) == ngc_gid for x in fields["Gid"].split()) and
              int(fields["CapEff"].strip(), 16) == 0 and fields["NoNewPrivs"].strip() == "1")
        check("Durable state owner and mode", owner(state / "controller.state", account.pw_uid, ngc_gid, 0o600))
        status_args = (binary, "--status", "--config", config, "--status-dir", status_dir)
        def status_matches(group, power):
            result = call(*status_args, required=False)
            return (result.returncode == 0 and f"[{mode}]" in result.stdout and
                    f"UPS power: {power}" in result.stdout and
                    f"Last confirmed group: {group}" in result.stdout and
                    f"Observed NUT group: {group}" in result.stdout)
        check("systemd creates private runtime directory and snapshot with correct owner/mode",
              wait_for(lambda: status_dir.exists() and snapshot.exists() and
                       owner(status_dir, account.pw_uid, ngc_gid, 0o700) and
                       owner(snapshot, account.pw_uid, ngc_gid, 0o600)))
        check("Root status sees reconciled group zero",
              wait_for(lambda: status_matches(0, "mains")))
        user_status = call("runuser", "-u", "ngc", "--", *status_args, required=False)
        check("Service user can inspect private status; NUT user cannot read it",
              user_status.returncode == 0 and f"[{mode}]" in user_status.stdout and
              call("runuser", "-u", "nut", "--", "test", "-r", snapshot, required=False).returncode == 1)
        idle_state = (state / "controller.state").read_bytes()
        idle_data = data.read_bytes()
        check("Repeated status reads do not modify idle state or control definition",
              all(status_matches(0, "mains") for _ in range(3)) and
              (state / "controller.state").read_bytes() == idle_state and data.read_bytes() == idle_data)
        namespace_root = pathlib.Path(f"/proc/{pid}/root")
        def readonly(path):
            return bool(os.statvfs(namespace_root / path.relative_to("/")).f_flag & os.ST_RDONLY)
        run_ro = readonly(pathlib.Path("/run"))
        selected_ro = readonly(status_dir)
        other_ro = readonly(other_status_dir)
        print(f"Mount namespace: /run={'ro' if run_ro else 'rw'}; {status_dir}={'ro' if selected_ro else 'rw'}; "
              f"{other_status_dir}={'ro' if other_ro else 'rw'}", flush=True)
        if not run_ro or selected_ro or not other_ro:
            print("Relevant service mountinfo:", flush=True)
            for line in pathlib.Path(f"/proc/{pid}/mountinfo").read_text().splitlines():
                mountpoint = pathlib.Path(line.split()[4])
                if any(mountpoint == p or mountpoint in p.parents
                       for p in (status_dir, other_status_dir)):
                    print(line, flush=True)
        check("Kernel mount namespace permits only selected mode's status writes",
              run_ro and not selected_ro and other_ro)
        if live:
            check("Kernel mount namespace allows LIVE writes but not TEST writes",
                  not readonly(state) and not readonly(pub) and readonly(test_state) and readonly(test_pub))
        battery.set()
        check(f"Real library and systemd service publish {mode} group 2",
              wait_for(lambda: "shutdown.group: 2\n" in data.read_text() and
                       logged(unit, "confirmed group=2", 5)))
        check("Status confirms battery operation and group two through actual service",
              wait_for(lambda: status_matches(2, "battery")))
        check("Publication keeps separate NUT-reader group and mode",
              owner(data, account.pw_uid, nut_gid, 0o640) and data.stat().st_nlink == 1)
        check("nut account reads control data but cannot write file or directory",
              "shutdown.group: 2" in call("runuser", "-u", "nut", "--", "cat", data).stdout and
              call("runuser", "-u", "nut", "--", "test", "-w", data, required=False).returncode == 1 and
              call("runuser", "-u", "nut", "--", "test", "-w", pub, required=False).returncode == 1)
        outage.set()
        check("NUT failure logged as journal WARNING priority 4",
              wait_for(lambda: logged(unit, "NUT observation unavailable", 4)))
        def failed_status():
            result = call(*status_args, required=False)
            return (result.returncode == 0 and "NUT observation: failed" in result.stdout and
                    "Battery charge: unavailable" in result.stdout and
                    "Last confirmed group: 2" in result.stdout)
        check("Status reports failed NUT observation without clearing confirmed group",
              wait_for(failed_status))
        outage.clear()
        check("Recovery logged as journal NOTICE priority 5",
              wait_for(lambda: logged(unit, "NUT observations recovered", 5)))
        check("Status observes fresh battery data again after recovery",
              wait_for(lambda: status_matches(2, "battery")))
        call("systemctl", "stop", unit)
        check("Controlled systemd stop succeeds without restart",
              show(unit, "Result") == "success" and show(unit, "ExecMainStatus") == "0" and
              show(unit, "ActiveState") == "inactive" and show(unit, "NRestarts") == "0" and
              not pathlib.Path(f"/proc/{pid}").exists())
        check("Normal stop removes status directory and status becomes unavailable",
              wait_for(lambda: not status_dir.exists()) and
              call(*status_args, required=False).returncode == 1)
        restored = live_normal if live else normal
        (drop_path if live else unit_path).write_text(restored)
        check("Original normal activation restored without initialise", "--initialise" not in restored)
        call("systemctl", "daemon-reload")
        call("systemctl", "start", unit)
        check("Normal restart restores active group 2",
              wait_for(lambda: logged(unit, "startup reconciled; group=2", 6)) and
              show(unit, "ActiveState") == "active")
        check("Restart recreates status directory with current process and confirmed group",
              wait_for(lambda: status_matches(2, "battery")) and
              owner(status_dir, account.pw_uid, ngc_gid, 0o700))
        call("systemctl", "stop", unit)
        check("Selected runtime directory removed; other mode sentinel unchanged",
              wait_for(lambda: not status_dir.exists()) and
              (status_sentinel.stat().st_ino, status_sentinel.stat().st_mtime_ns,
               status_sentinel.read_bytes()) == status_sentinel_before)
        count = sum("published group=2;" in str(e.get("MESSAGE", ""))
                    and str(e.get("PRIORITY")) == "5" for e in entries(unit))
        check("No second publication during restart", count == 1 and "shutdown.group: 2\n" in data.read_text())
        check("No library SSL chatter in service journal",
              not any("Init SSL" in str(e.get("MESSAGE", "")) for e in entries(unit)))
        check("NUT fixture received only expected read requests", not errors)
        if live:
            check("LIVE unit leaves separate TEST definition and state unchanged",
                  (test_sentinel.stat().st_ino, test_sentinel.stat().st_mtime_ns,
                   test_sentinel.read_bytes()) == sentinel_before and
                  not list(test_state.iterdir()) and list(test_pub.iterdir()) == [test_sentinel] and
                  not (pub / "control.test.dev").exists())
            check("LIVE journal includes LIVE prefix",
                  logged(unit, "LIVE: startup reconciled; group=2", 6))
    except Exception as exc:
        print(f"Fixture failure: {exc}", file=sys.stderr)
        if installed:
            try:
                print(call("systemctl", "status", unit, "--no-pager", required=False).stdout)
                print(call("journalctl", "-b", "-u", unit, "--no-pager", required=False).stdout)
            except Exception as diagnostic:
                print(f"Diagnostics unavailable: {diagnostic}", file=sys.stderr)
        if not failed:
            failed += 1
    finally:
        # Do not let a second ordinary stop signal interrupt cleanup.
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        safe = True
        if installed:
            try:
                stopped = call("systemctl", "stop", unit, required=False, timeout=25)
                safe = stopped.returncode == 0 and show(unit, "MainPID") == "0" and show(unit, "ActiveState") in (
                    "inactive", "failed")
                if safe:
                    call("systemctl", "reset-failed", unit, required=False)
                    if drop_path.exists():
                        drop_path.unlink()
                    if drop_dir.exists():
                        drop_dir.rmdir()
                    unit_path.unlink()
                    call("systemctl", "daemon-reload")
            except Exception as exc:
                print(f"Cleanup failure: {exc}", file=sys.stderr)
                safe = False
        stop.set()
        if thread:
            thread.join(6)
        server.close()
        if safe:
            for root in created_run_roots:
                if root.exists():
                    shutil.rmtree(root)
            shutil.rmtree(base)
            print("Temporary unit and fixture removed", flush=True)
        else:
            print(f"Cleanup incomplete: inspect {unit}, {base} and {run_roots}", file=sys.stderr)
            failed += 1
    print(f"Systemd {mode} summary: {passed} passed, {failed} failed")
    return int(failed != 0)

if __name__ == "__main__":
    sys.exit(main())
