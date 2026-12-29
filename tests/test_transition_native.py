#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Native PLAIN<->TLS transition procedure acceptance with the real controller.

Exercises the documented administrator procedure from CONFIGURATION.md on
isolated real NUT on loopback: confirmed stable idle, stopped controller,
secured backup of controller.state, explicit --initialise, and verification
of confirmed group zero and observed transport. Never uses system NUT
configuration and never touches a production endpoint.

With --outage, use the same private fixture for an active TLS event
through loss of the server, unobserved mains return and verified recovery.
"""
import ipaddress
import os
from pathlib import Path
import pwd
import grp
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time

from test_publish_native import locate, locate_server
from test_tls_native import certificates
from status_readers import concurrent_idle_status

PLAIN_STATE_SIZE = 3620
TLS_STATE_SIZE = 3877


def run(*args, expected=0, timeout=15, env=None):
    if env is None:
        env = dict(os.environ, LC_ALL='C')
    r = subprocess.run(list(map(str, args)), text=True, capture_output=True,
                       timeout=timeout, env=env)
    if expected is not None and r.returncode != expected:
        raise RuntimeError(f"{args[0]} returned {r.returncode}; expected {expected}\n"
                           f"{r.stdout}{r.stderr}")
    return r


def main(binary, outage=False):
    if os.getuid() == 0 or os.geteuid() != os.getuid():
        raise RuntimeError("Run as ordinary development user, never root")
    addresses = socket.getaddrinfo('localhost', 0, type=socket.SOCK_STREAM)
    if not addresses or any(not ipaddress.ip_address(a[4][0]).is_loopback for a in addresses):
        raise RuntimeError('localhost does not resolve exclusively to loopback')
    binary = str(Path(binary).resolve(strict=True))
    driver = locate("dummy-ups", ["/lib/nut/dummy-ups", "/usr/lib/nut/dummy-ups"])
    upsd = locate_server()
    username = pwd.getpwuid(os.getuid()).pw_name
    groupname = grp.getgrgid(os.getgid()).gr_name
    passed = 0
    summary = "Native TLS outage" if outage else "Native transition"

    def check(label, condition):
        nonlocal passed
        if not condition:
            raise RuntimeError(label)
        print(f"{label}: PASS", flush=True)
        passed += 1

    base = os.environ.get("NGC_TEST_TMPDIR", str(Path.home()))
    with tempfile.TemporaryDirectory(prefix="ngc-transition-", dir=base) as tmp:
        root = Path(tmp).resolve()
        conf = root / "conf"
        nut_state = root / "nut-state"
        publish = root / "publish"
        controller_state = root / "controller-state"
        status = root / "status"
        for p in (conf, nut_state, controller_state, status):
            p.mkdir(mode=0o700)
        publish.mkdir(mode=0o700)
        publish.chmod(0o2750)
        status_leaf = status / "nut-group-controller-test"
        status_leaf.mkdir(mode=0o700)

        device, control = "transition", "transitionctl"
        physical_def = root / "physical.dev"
        physical_def.write_text("ups.mfr: Local\nups.model: Transition UPS\n"
                                "ups.status: OL\nbattery.charge: 100\nbattery.voltage: 27.30\n")
        physical_def.chmod(0o600)
        control_def = publish / "control.test.dev"
        control_def.write_text("device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                               "ups.status: OL\nshutdown.group: 0\n")
        control_def.chmod(0o640)

        (conf / "nut.conf").write_text("MODE=standalone\n")
        (conf / "ups.conf").write_text(
            f"[{device}]\n    driver = dummy-ups\n    port = {physical_def}\n"
            "    mode = dummy-once\n    pollinterval = 1\n"
            f"[{control}]\n    driver = dummy-ups\n    port = {control_def}\n"
            "    mode = dummy-once\n    pollinterval = 1\n")
        (conf / "upsd.users").write_text("")
        for p in conf.iterdir():
            p.chmod(0o600)

        env = os.environ.copy()
        env.update(LC_ALL='C', NSS_DEFAULT_DB_TYPE='sql',
                   NUT_CONFPATH=str(conf), NUT_STATEPATH=str(nut_state),
                   NUT_ALTPIDPATH=str(nut_state), NUT_PIDPATH=str(nut_state))
        processes = []
        logs = []

        def start(args, logname):
            log = root / logname
            logs.append(log)
            with log.open("wb") as stream:
                proc = subprocess.Popen(list(map(str, args)), env=env, cwd=root,
                                        stdin=subprocess.DEVNULL,
                                        stdout=stream, stderr=subprocess.STDOUT)
            processes.append(proc)
            return proc

        def stop(proc):
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(8)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(3)

        def wait_for(predicate, description, timeout=30):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                for proc in processes:
                    if proc.poll() not in (None, 0):
                        raise RuntimeError(f"Process exited during {description}")
                if predicate():
                    return
                time.sleep(0.2)
            raise RuntimeError(f"Timed out waiting for {description}")

        def status_result():
            return run(binary, "--status", "--config", controller_conf,
                       "--status-dir", status_leaf, expected=None, env=env)

        last_probe = ""
        trust_dir = None
        try:
            server_db, trust_db, _ = certificates(root)
            trust_dir = Path(trust_db.removeprefix("sql:"))
            for entry in trust_dir.iterdir():
                entry.chmod(0o400)
            trust_dir.chmod(0o500)

            with socket.socket() as reserve:
                reserve.bind(("127.0.0.1", 0))
                port = reserve.getsockname()[1]
            (conf / "upsd.conf").write_text(
                f'STATEPATH "{nut_state}"\nLISTEN 127.0.0.1 {port}\n'
                f'CERTPATH "{server_db}"\nCERTIDENT "good" "ngc-fixture-only"\n')
            (conf / "upsd.conf").chmod(0o600)

            for name in (device, control):
                start([driver, "-D", "-D", "-F", "-u", username,
                       "-g", groupname, "-a", name], f"{name}.log")
                endpoint = nut_state / f"dummy-ups-{name}"
                wait_for(lambda: endpoint.exists() and
                         stat.S_ISSOCK(endpoint.stat().st_mode),
                         f"driver socket for {name}")
            server_proc = start([upsd, "-D", "-D", "-F", "-u", username], "upsd.log")

            def nut_ready():
                nonlocal last_probe
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=2):
                        pass
                    log = (root / "upsd.log").read_text(errors="replace")
                    last_probe = "upsd accepts TCP connections"
                    return "Found 2 UPS defined in ups.conf" in log
                except OSError as exc:
                    last_probe = f"upsd connect error: {exc}"
                    return False
            wait_for(nut_ready, "isolated NUT fixture with online group zero")
            check("Isolated NUT server accepts loopback connections", nut_ready())

            controller_conf = root / "controller.conf"
            base_cfg = (
                "MODE=TEST\n"
                "NUT_SERVER=localhost\n"
                f"NUT_PORT={port}\n"
                f"PHYSICAL_UPS={device}\n"
                f"CONTROL_UPS={control}\n"
                "INTERVAL=1\nCONNECT_TIMEOUT=2\nQUERY_TIMEOUT=5\n"
                "GROUP 1 60 90\n")
            if outage:
                base_cfg += "RESET_DELAY=6\nGROUP 2 180 40\nGROUP 3 - 30\n"
            controller_conf.write_text(base_cfg)
            controller_conf.chmod(0o640)
            state_file = controller_state / "controller.state"

            def controller_args():
                return [binary, "--run-test", "--config", controller_conf,
                        "--state-dir", controller_state, "--publish-dir", publish,
                        "--status-dir", status_leaf]

            def start_controller(initialise=True):
                return start(controller_args() + (["--initialise"] if initialise else []),
                             f"controller-{len(logs)}.log")

            def controller_ready(transport):
                if not state_file.exists():
                    return False
                r = status_result()
                return (r.returncode == 0 and "Controller: ready (running)" in r.stdout and
                        "Last confirmed group: 0" in r.stdout and "Event: idle" in r.stdout and
                        "UPS power: mains" in r.stdout and "NUT raw status: OL" in r.stdout.splitlines() and
                        transport in r.stdout)

            def idle_check(expected=0):
                return run(binary, "--check-idle-state", "--config", controller_conf,
                           "--state-dir", controller_state, expected=expected, env=env)

            plain = "Transport observed: PLAIN (unencrypted; last fresh query)"
            tls = "Transport observed: TLS (peer verified; last fresh query)"
            tls_cfg = base_cfg + "NUT_TRANSPORT=TLS_REQUIRED\n" + f"CERTPATH={trust_dir}\n"
            if outage:
                # The actual NUT server and both drivers are private
                # foreground processes. No system service or external UPS
                # is stopped or modified during this test.
                controller_conf.write_text(tls_cfg)
                run(binary, "--check-config", "--config", controller_conf, env=env)
                proc = start_controller()
                wait_for(lambda: controller_ready(tls), "verified TLS initial idle")
                wait_for(lambda: "Battery voltage: 27.30 V" in status_result().stdout.splitlines(),
                         "verified TLS voltage")
                initial_idle = state_file.read_bytes()
                check("TLS controller starts at fresh verified idle and exposes independent voltage",
                      len(initial_idle) == TLS_STATE_SIZE)

                def physical(power, charge):
                    temp = root / "physical.next"
                    temp.write_text("ups.mfr: Local\nups.model: Transition UPS\n"
                                    f"ups.status: {power}\nbattery.charge: {charge}\nbattery.voltage: 27.30\n")
                    temp.chmod(0o600)
                    temp.replace(physical_def)

                def shows(*lines):
                    result = status_result()
                    return result.returncode == 0 and all(line in result.stdout.splitlines()
                                                          for line in lines)

                active = ("Controller: ready (running)", "Transport configured: TLS_REQUIRED",
                          "Event: active", "Desired group (evaluator): 1",
                          "Last known file group: 1", "Last confirmed group: 1")
                physical("OB", 50)
                wait_for(lambda: shows(*active, tls, "UPS power: battery",
                                       "Observed NUT group: 1"), "confirmed TLS battery group 1")
                check("Real TLS battery event confirms group 1",
                      "shutdown.group: 1" in control_def.read_text().splitlines() and
                      state_file.read_bytes() != initial_idle)

                event_prefix = "Event age (elapsed; not battery time): "
                def event_age(result):
                    line = next((line for line in result.stdout.splitlines()
                                 if line.startswith(event_prefix)), "")
                    try:
                        h, m, sec = line.removeprefix(event_prefix).split(":")
                        return int(h) * 3600 + int(m) * 60 + float(sec)
                    except ValueError:
                        return -1
                active_status = status_result()
                start_line = next((line for line in active_status.stdout.splitlines()
                                   if line.startswith("Event first observed: ")), "")
                check("First battery event records observed start and elapsed age",
                      start_line.endswith(" UTC") and event_age(active_status) >= 0)
                check("Active TLS event shows all higher thresholds and conditional time estimate",
                      "  Group 2: battery time >= 0:03:00.000 OR charge <= 40.00%" in active_status.stdout.splitlines() and
                      "  Group 3: charge <= 30.00%" in active_status.stdout.splitlines() and
                      not any(line.startswith("  Group 1:") for line in active_status.stdout.splitlines()) and
                      any(line.startswith("  Estimated time criterion: ") and "UTC (conditional;" in line
                          for line in active_status.stdout.splitlines()))
                stop(server_proc)
                processes.remove(server_proc)  # intentionally stopped, not an unexpected exit
                check("Only the private NUT server is stopped while the controller runs",
                      server_proc.poll() is not None and proc.poll() is None)
                unavailable = (*active, "Transport observed: unavailable",
                               "UPS power: unavailable", "NUT raw status: unavailable", "Battery voltage: unavailable",
                               "Observed NUT group: unavailable", "  Estimated time criterion: unavailable",
                               "  Group 2: battery time >= 0:03:00.000 OR charge <= 40.00%",
                               "  Group 3: charge <= 30.00%")
                wait_for(lambda: shows(*unavailable), "TLS observation loss")
                failed_status = status_result()
                frozen_line = next((line for line in failed_status.stdout.splitlines()
                                    if line.startswith("Accumulated battery time:")), "")
                unavailable += (frozen_line, start_line, "Stable mains time: 0:00:00.000 (frozen)",
                                "Reset remaining: 0:00:06.000 (not counting down)")
                check("Lost TLS observation reports frozen counters and no fresh transport",
                      frozen_line.endswith(" (frozen)") and shows(*unavailable))
                frozen = state_file.read_bytes()
                published = control_def.read_bytes()
                state_inode = state_file.stat().st_ino
                pub_inode = control_def.stat().st_ino

                # Return the simulated UPS to mains while communication is
                # unavailable. An outage longer than RESET_DELAY must not
                # count toward battery time or the continuous mains reset.
                physical("OL", 100)
                deadline = time.monotonic() + 8
                stable = True
                while time.monotonic() < deadline:
                    stable = (stable and shows(*unavailable) and
                              state_file.read_bytes() == frozen and
                              control_def.read_bytes() == published and
                              state_file.stat().st_ino == state_inode and
                              control_def.stat().st_ino == pub_inode)
                    time.sleep(0.25)
                check("Unobserved mains return and connection loss beyond reset delay preserve active record and group",
                      stable and proc.poll() is None)
                check("Elapsed event age grows during outage while observed battery time stays frozen",
                      event_age(failed_status) >= 0 and
                      event_age(status_result()) >= event_age(failed_status) + 6 and shows(*unavailable))

                server_proc = start([upsd, "-D", "-D", "-F", "-u", username],
                                    "upsd-recovered.log")
                mains = (*active, tls, "UPS power: mains", "Observed NUT group: 1",
                         "  Estimated time criterion: unavailable")
                wait_for(lambda: shows(*mains), "verified TLS mains recovery retaining group 1")
                recovered = time.monotonic()
                check("Verified TLS reconnects without clearing the active event",
                      state_file.read_bytes() == frozen and control_def.read_bytes() == published)
                # The first confirmed mains sample cannot credit the outage.
                # Require the old group for at least two more seconds; the
                # precise sample clock is tested by the offline evaluator.
                hold_until = recovered + 2
                held = True
                while time.monotonic() < hold_until:
                    held = (held and shows(*mains) and state_file.read_bytes() == frozen and
                            control_def.read_bytes() == published)
                    time.sleep(0.2)
                check("Group remains active during the new confirmed mains reset delay", held)
                wait_for(lambda: controller_ready(tls), "verified TLS group-zero reset")
                idle_status = status_result()
                check("Only confirmed continuous mains permits group-zero reset",
                      time.monotonic() - recovered >= 4.5 and
                      state_file.read_bytes() == initial_idle and
                      "shutdown.group: 0" in control_def.read_text().splitlines() and
                      idle_status.returncode == 0 and "Event: idle" in idle_status.stdout.splitlines() and
                      "Event first observed:" not in idle_status.stdout and
                      "Event age (elapsed; not battery time):" not in idle_status.stdout)
                stop(proc)
                check("Recovered TLS controller stops at independently verified idle",
                      proc.returncode == 0 and idle_check().returncode == 0)
                print(f"{summary} summary: {passed} passed, 0 failed", flush=True)
                return 0

            proc = start_controller()
            wait_for(lambda: controller_ready(plain), "PLAIN controller ready")
            check("PLAIN initialisation created confirmed idle state",
                  state_file.stat().st_size == PLAIN_STATE_SIZE)
            check("Idle inspection refuses running controller", idle_check(1).returncode == 1)
            stop(proc)
            check("PLAIN controller stopped cleanly", proc.returncode == 0)
            check("Stopped PLAIN state independently confirmed idle",
                  "Persisted event: idle, group 0" in idle_check().stdout and
                  status_result().returncode == 1)
            plain_bytes = state_file.read_bytes()
            controller_conf.write_text(tls_cfg)
            trust_dir.chmod(0o700)
            r = run(binary, "--check-config", "--config", controller_conf, expected=1, env=env)
            check("TLS preflight rejects writable trust directory", "trust directory" in r.stderr)
            trust_dir.chmod(0o500)
            r = run(binary, "--check-config", "--config", controller_conf, env=env)
            check("TLS preflight accepts qualified backend and read-only trust metadata",
                  "transport=TLS_REQUIRED" in r.stdout and "peer not contacted or verified" in r.stdout)
            r = run(*controller_args(), "--initialise", expected=1, env=env)
            check("TLS start refuses existing PLAIN record without rewriting it",
                  state_file.read_bytes() == plain_bytes and idle_check(1).returncode == 1)
            backup = root / "backup-plain.state"
            state_file.rename(backup)
            check("PLAIN record secured outside state directory",
                  backup.read_bytes() == plain_bytes and not state_file.exists())

            proc = start_controller()
            wait_for(lambda: controller_ready(tls), "TLS controller ready")
            wait_for(lambda: "Battery voltage: 27.30 V" in status_result().stdout.splitlines(),
                     "verified TLS voltage")
            check("TLS initialisation confirms fresh verified TLS, idle group zero and voltage",
                  state_file.stat().st_size == TLS_STATE_SIZE)
            check("Concurrent readers observe live verified TLS without modifying durable files",
                  concurrent_idle_status(
                      status_result, status_leaf / "status.snapshot", state_file, control_def,
                      ["NUT Group Controller [TEST]", "Controller: ready (running)",
                       "Transport configured: TLS_REQUIRED", tls, "UPS power: mains",
                       "NUT raw status: OL", "Event: idle", "Last confirmed group: 0"]) and proc.poll() is None)
            trust_dir.chmod(0o700)
            try:
                check("Running TLS status is readable even when trust preflight would fail",
                      status_result().returncode == 0)
            finally:
                trust_dir.chmod(0o500)
            stop(proc)
            check("TLS controller stopped cleanly", proc.returncode == 0)
            check("Stopped TLS state independently confirmed idle",
                  "Persisted event: idle, group 0" in idle_check().stdout)
            proc = start_controller(initialise=False)
            wait_for(lambda: controller_ready(tls), "TLS restart without initialise")
            check("TLS record restarts without initialise", state_file.stat().st_size == TLS_STATE_SIZE)
            stop(proc)
            check("Restarted TLS controller stopped at persisted idle",
                  proc.returncode == 0 and idle_check().returncode == 0)

            tls_bytes = state_file.read_bytes()
            controller_conf.write_text(base_cfg)
            r = run(*controller_args(), "--initialise", expected=1, env=env)
            check("PLAIN start refuses existing TLS record without rewriting it",
                  state_file.read_bytes() == tls_bytes and idle_check(1).returncode == 1)
            tls_backup = root / "backup-tls.state"
            state_file.rename(tls_backup)
            check("TLS record secured outside state directory",
                  tls_backup.read_bytes() == tls_bytes and not state_file.exists())
            proc = start_controller()
            wait_for(lambda: controller_ready(plain), "PLAIN rollback ready")
            check("PLAIN rollback creates fresh idle state with observed unencrypted transport",
                  state_file.stat().st_size == PLAIN_STATE_SIZE)
            stop(proc)
            check("Rollback stops at persisted idle and preserves both backups",
                  proc.returncode == 0 and idle_check().returncode == 0 and
                  backup.read_bytes() == plain_bytes and tls_backup.read_bytes() == tls_bytes)
            print(f"{summary} summary: {passed} passed, 0 failed", flush=True)
        except Exception:
            print(f"Last NUT probe: {last_probe}", file=sys.stderr)
            for log in logs:
                print(f"=== {log.name} ===\n{log.read_text(errors='replace')[-10000:]}",
                      file=sys.stderr)
            print(f"{summary} summary: {passed} passed, 1 failed", file=sys.stderr)
            raise
        finally:
            for proc in reversed(processes):
                stop(proc)
            if trust_dir is not None:
                trust_dir.chmod(0o700)
    return 0


if __name__ == "__main__":
    try:
        args = sys.argv[1:]
        if len(args) == 1:
            sys.exit(main(args[0]))
        if len(args) == 2 and args[1] == "--outage":
            sys.exit(main(args[0], outage=True))
        sys.exit(2)
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Native transition fixture failed: {exc}", file=sys.stderr)
        sys.exit(1)
