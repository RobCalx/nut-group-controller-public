#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""CLI, path validation and lifecycle; fake NUT target only."""
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time
import zlib

from status_readers import concurrent_idle_status

passed = failed = 0

def check(label, ok):
    global passed, failed
    print(f"{label}: {'PASS' if ok else 'FAIL'}")
    if ok:
        passed += 1
    else:
        failed += 1

def call(binary, *args):
    return subprocess.run([binary, *map(str, args)], capture_output=True,
                          text=True, timeout=5)

def until(predicate, proc, seconds=5):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if predicate():
            return True
        if proc.poll() is not None:
            return False
        time.sleep(0.02)
    return False

def absent(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return True
    except PermissionError:
        return False
    return False

def cleanup(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=8)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=2)

def main():
    if len(sys.argv) != 2 or os.getuid() == 0:
        print("Run offline CLI tests as an ordinary user.", file=sys.stderr)
        return 2
    binary = str(pathlib.Path(sys.argv[1]).resolve())
    # Keep path ancestry trusted; don't use the checkout if its
    # parent is group-writable. Override for constrained sandboxes.
    base = os.environ.get("NGC_TEST_TMPDIR", str(pathlib.Path.home()))
    with tempfile.TemporaryDirectory(prefix="ngc-cli-", dir=base) as tmp:
        root = pathlib.Path(tmp).resolve()
        conf = root / "controller.conf"
        state = root / "state"
        pub = root / "publish"
        state.mkdir(mode=0o700)
        pub.mkdir(mode=0o700)
        pub.chmod(0o2750)
        data = pub / "control.test.dev"
        canonical = ("device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                     "ups.status: OL\nshutdown.group: 0\n")
        data.write_text(canonical)
        data.chmod(0o640)
        text = ("MODE=TEST\nNUT_SERVER=localhost\nPHYSICAL_UPS=zinto\n"
                "CONTROL_UPS=control\nINTERVAL=1\nCONNECT_TIMEOUT=1\n"
                "QUERY_TIMEOUT=2\nGROUP 2 300 75\n")
        conf.write_text(text)
        conf.chmod(0o640)
        status_dir = root / "nut-group-controller-test"
        status_dir.mkdir(mode=0o700)
        snapshot = status_dir / "status.snapshot"
        status_args = ("--status", "--config", conf, "--status-dir", status_dir)
        args = ("--run-test", "--config", str(conf), "--state-dir", str(state),
                "--publish-dir", str(pub))
        check("Help", call(binary, "--help").returncode == 0)
        check("Version", call(binary, "-V").stdout.strip() == "nut-group-controller 1.1")
        for label, bad in [
            ("No implicit service start", ()),
            ("LIVE requires explicit paths", ("--run-live",)),
            ("Unknown command", ("--bogus",)),
            ("Help extra argument", ("--help", "--config", conf)),
            ("Relative config refused", ("--check-config", "--config", "config")),
            ("Missing argument refused", ("--check-config", "--config")),
            ("Root as config refused", ("--check-config", "--config", "/")),
            ("Duplicate config refused", ("--check-config", "--config", conf, "--config", conf)),
            ("Check refuses mutation option", ("--check-config", "--initialise")),
            ("TEST requires explicit paths", ("--run-test",)),
            ("Duplicate initialise refused", (*args, "--initialise", "--initialise")),
            ("Duplicate publish directory refused", (*args, "--publish-dir", pub)),
            ("Status refuses initialise", (*status_args, "--initialise")),
            ("Status refuses state directory", (*status_args, "--state-dir", state)),
            ("Status refuses duplicate directory", (*status_args, "--status-dir", status_dir)),
            ("Status refuses relative directory", ("--status", "--config", conf, "--status-dir", "test")),
            ("Status refuses other mode directory", ("--status", "--config", conf,
                "--status-dir", root / "nut-group-controller-live")),
        ]:
            check(label, call(binary, *bad).returncode == 2)
        def config_check(path=conf):
            return call(binary, "--check-config", "--config", path)
        check("Status unavailable before first run and creates no files",
              call(binary, *status_args).returncode == 1 and not list(status_dir.iterdir()))
        result = config_check()
        check("Read-only check accepts valid TEST", result.returncode == 0 and
              "mode=TEST" in result.stdout and "ignore_off_status=NO" in result.stdout)
        conf.write_text(text.replace("MODE=TEST", "MODE=LIVE\nNUT_TRANSPORT=PLAIN"))
        check("Read-only check accepts valid LIVE", "mode=LIVE" in config_check().stdout)
        check("LIVE config cannot start TEST", call(binary, *args, "--initialise").returncode == 1
              and not list(state.iterdir()))
        wrong_mode = call(binary, *args, "--status-dir", status_dir)
        check("TEST unit command with LIVE config rejects TEST status path before startup",
              wrong_mode.returncode == 2 and "Invalid arguments; use --help." in wrong_mode.stderr and
              not list(state.iterdir()) and not list(status_dir.iterdir()) and
              list(pub.iterdir()) == [data] and data.read_text() == canonical)
        conf.write_text(text + "NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/client-db\n")
        check("TLS with missing trust directory is refused",
              config_check().returncode == 1 and
              call(binary, *args, "--initialise").returncode == 1 and
              call(binary, *status_args).returncode == 1 and
              not list(state.iterdir()) and not list(status_dir.iterdir()) and
              list(pub.iterdir()) == [data] and data.read_text() == canonical)
        trust = root / "client-db"
        trust.mkdir(mode=0o700)
        for name in ("cert9.db", "key4.db", "pkcs11.txt"):
            entry = trust / name
            entry.write_text("fixture")
            entry.chmod(0o400)
        conf.write_text(text + f"NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH={trust}\n")
        trust.chmod(0o500)
        result = config_check()
        check("Unqualified backend refuses TLS even with read-only trust metadata",
              result.returncode == 1 and "backend unavailable or unqualified" in result.stderr)
        result = call(binary, *args, "--initialise")
        check("Unqualified TLS start refuses before acquiring durable locks",
              result.returncode == 1 and "backend unavailable or unqualified" in result.stderr and
              not list(state.iterdir()) and list(pub.iterdir()) == [data])
        idle_args = ("--check-idle-state", "--config", conf, "--state-dir", state)
        check("Idle inspection never creates missing lock",
              call(binary, *idle_args).returncode == 1 and not list(state.iterdir()))
        trust.chmod(0o700)
        check("TLS with writable trust directory refused", config_check().returncode == 1)
        for name in ("cert9.db", "key4.db", "pkcs11.txt"):
            (trust / name).chmod(0o600)
        conf.write_text(text)
        conf.chmod(0o660)
        check("Group-writable configuration refused", config_check().returncode == 1)
        conf.chmod(0o640)
        link = root / "link.conf"
        link.symlink_to(conf)
        check("Configuration symlink refused", config_check(link).returncode == 1)
        link.unlink()
        os.link(conf, link)
        check("Hard-linked configuration refused", config_check().returncode == 1)
        link.unlink()
        os.mkfifo(link)
        check("FIFO configuration refused without waiting", config_check(link).returncode == 1)
        link.unlink()
        check("Missing configuration refused", config_check(link).returncode == 1)
        conf.write_text(text + "BAD=1\n")
        check("Invalid configuration reports parser failure",
              "Configuration rejected:" in config_check().stderr)
        conf.write_text(text)
        root.chmod(0o770)
        check("Writable configuration ancestor refused", config_check().returncode == 1)
        root.chmod(0o700)
        check("Parent traversal refused", config_check(str(root) + "/state/../controller.conf").returncode == 1)
        check("Duplicate separator refused", config_check(str(root) + "//controller.conf").returncode == 1)
        check("Directory symlink refused", not link.exists() and
              (link.symlink_to(state, target_is_directory=True) is None) and
              call(binary, "--run-test", "--config", conf, "--state-dir", link,
                   "--publish-dir", pub, "--initialise").returncode == 1)
        link.unlink()
        pub.chmod(0o2770)
        check("Writable publication directory refused", call(binary, *args, "--initialise").returncode == 1
              and not list(state.iterdir()))
        pub.chmod(0o2750)
        check("Read-only checks never mutate TEST file or state", data.read_text() == canonical
              and not list(state.iterdir()))
        check("Missing state refused without explicit initialise", call(binary, *args).returncode == 1
              and not (state / "controller.state").exists())
        log = root / "service.log"
        with log.open("w+", encoding="utf-8") as output:
            proc = subprocess.Popen([binary, *args, "--initialise", "--status-dir", str(status_dir)],
                                    stdout=output, stderr=output)
            try:
                check("Explicit TEST service reconciles and persists idle state",
                      until(lambda: (state / "controller.state").exists() and
                            "startup reconciled" in log.read_text(), proc))
                check("Second instance excluded without disrupting first",
                      call(binary, *args, "--initialise").returncode == 1 and proc.poll() is None)
                record = state.joinpath("controller.state").read_bytes()
                check("Running TEST status reports observed mains and group zero",
                      until(lambda: (lambda r: r.returncode == 0 and
                            "[TEST]" in r.stdout and "UPS power: mains" in r.stdout and
                            "NUT raw status: OL" in r.stdout and
                            "Transport configured: PLAIN" in r.stdout and
                            "Transport observed: PLAIN (unencrypted; last fresh query)" in r.stdout and
                            "Last confirmed group: 0" in r.stdout)(call(binary, *status_args)), proc))
                check("Running TEST status shows separately aged measured battery voltage",
                      until(lambda: (lambda r: r.returncode == 0 and
                            "Battery voltage: 27.30 V" in r.stdout.splitlines() and
                            "Battery voltage age:" in r.stdout)(call(binary, *status_args)), proc))
                check("Idle status lists configured thresholds without predicting a shutdown",
                      (lambda r: r.returncode == 0 and
                       "  Group 2: battery time >= 0:05:00.000 OR charge <= 75.00%" in r.stdout.splitlines() and
                       "  Estimated time criterion: unavailable" in r.stdout.splitlines())(call(binary, *status_args)))
                check("Repeated status queries leave durable event and control data untouched",
                      all(call(binary, *status_args).returncode == 0 for _ in range(5)) and
                      state.joinpath("controller.state").read_bytes() == record and
                      data.read_text() == canonical)
                check("Concurrent readers observe live PLAIN snapshots without modifying durable files",
                      concurrent_idle_status(
                          lambda: call(binary, *status_args), snapshot,
                          state / "controller.state", data,
                          ["NUT Group Controller [TEST]", "Controller: ready (running)",
                           "Transport configured: PLAIN",
                           "Transport observed: PLAIN (unencrypted; last fresh query)",
                           "UPS power: mains", "Event: idle", "Last confirmed group: 0"]) and
                      proc.poll() is None)
                check("Configuration identity mismatch refuses snapshot",
                      (conf.write_text(text.replace("300 75", "301 75")) > 0) and
                      "configuration mismatch" in call(binary, *status_args).stderr)
                conf.write_text(text + "NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/client-db\n")
                check("Status checks identity without contacting TLS backend or trust directory",
                      "configuration mismatch" in call(binary, *status_args).stderr)
                conf.write_text(text)
                check("Offline idle inspection refuses running controller",
                      call(binary, *idle_args).returncode == 1)
                # Freeze this isolated fake-NUT process while editing only
                # its diagnostic snapshot. Recompute CRC to test identity,
                # not just accidental-corruption detection.
                proc.send_signal(signal.SIGSTOP)
                try:
                    _, stopped = os.waitpid(proc.pid, os.WUNTRACED)
                    if not os.WIFSTOPPED(stopped):
                        raise RuntimeError("fixture did not stop for status tampering")
                    original = snapshot.read_bytes()
                    fields = 40 + 3620  # status header plus exact policy identity
                    damaged = bytearray(original)
                    damaged[fields + 16:fields + 24] = (2**64 - 1).to_bytes(8, "big")
                    damaged[-4:] = zlib.crc32(damaged[:-4]).to_bytes(4, "big")
                    snapshot.write_bytes(damaged)
                    result = call(binary, *status_args)
                    check("Valid checksum but wrong process start time refused",
                          result.returncode == 1 and "source process" in result.stderr)
                    damaged = bytearray(original)
                    damaged[fields + 8:fields + 16] = os.getpid().to_bytes(8, "big")
                    damaged[-4:] = zlib.crc32(damaged[:-4]).to_bytes(4, "big")
                    snapshot.write_bytes(damaged)
                    result = call(binary, *status_args)
                    check("Different executable cannot impersonate status publisher",
                          result.returncode == 1 and "source process" in result.stderr)
                    damaged = bytearray(original)
                    capture = int.from_bytes(damaged[fields:fields + 8], "big")
                    if capture > 16000:
                        damaged[fields:fields + 8] = (capture - 16000).to_bytes(8, "big")
                        damaged[-4:] = zlib.crc32(damaged[:-4]).to_bytes(4, "big")
                        snapshot.write_bytes(damaged)
                        result = call(binary, *status_args)
                        check("Expired snapshot rejected even while source process exists",
                              result.returncode == 1 and "snapshot expired" in result.stderr)
                    else:
                        # The fixture runs after boot; deliberately future
                        # capture creates an invalid rather than stale test.
                        damaged[fields:fields + 8] = (2**64 - 1).to_bytes(8, "big")
                        damaged[-4:] = zlib.crc32(damaged[:-4]).to_bytes(4, "big")
                        snapshot.write_bytes(damaged)
                        check("Future snapshot rejected", call(binary, *status_args).returncode == 1)
                    snapshot.write_bytes(original[:2])
                    check("Corrupt status snapshot refused without touching durable state",
                          call(binary, *status_args).returncode == 1 and
                          state.joinpath("controller.state").read_bytes() == record)
                    snapshot.write_bytes(original)
                finally:
                    proc.send_signal(signal.SIGCONT)
                proc.send_signal(signal.SIGTERM)
                check("SIGTERM stops TEST service successfully", proc.wait(timeout=8) == 0)
            finally:
                cleanup(proc)
        check("Stopped process cannot be reported as a running controller",
              call(binary, *status_args).returncode == 1)
        check("Child library stdout and stderr suppressed", "FAKE LIBRARY CHATTER" not in log.read_text())
        check("Service logs include systemd INFO priority",
              "<6>TEST: foreground controller started" in log.read_text())
        check("TEST publication and durable state unchanged by stop",
              data.read_text() == canonical and state.joinpath("controller.state").read_bytes() == record)
        check("Stopped idle state confirmed without modification",
              (lambda r: r.returncode == 0 and "Persisted event: idle, group 0" in r.stdout)(
                  call(binary, *idle_args)) and state.joinpath("controller.state").read_bytes() == record)
        conf.write_text(text + "NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/client-db\n")
        check("Offline idle inspection refuses transport mismatch",
              call(binary, *idle_args).returncode == 1 and state.joinpath("controller.state").read_bytes() == record)
        conf.write_text(text)
        # A diagnostic write failure must not block startup or the runtime.
        (status_dir / "status.snapshot.tmp").touch(mode=0o600)
        with log.open("w", encoding="utf-8") as output:
            proc = subprocess.Popen([binary, *args, "--status-dir", str(status_dir)],
                                    stdout=output, stderr=output)
            try:
                check("Restart restores existing state without initialise",
                      until(lambda: "startup reconciled" in log.read_text(), proc))
                check("Unavailable telemetry does not block the controller",
                      until(lambda: "status snapshot unavailable" in log.read_text(), proc) and
                      proc.poll() is None)
                (status_dir / "status.snapshot.tmp").unlink()
                check("Telemetry recovers while existing controller continues",
                      until(lambda: "status snapshot recovered" in log.read_text() and
                            call(binary, *status_args).returncode == 0, proc))
                proc.send_signal(signal.SIGINT)
                check("SIGINT stops TEST service successfully", proc.wait(timeout=8) == 0)
            finally:
                cleanup(proc)
        live = root / "live"
        live.mkdir(mode=0o700)
        ls, lp = live / "state", live / "publish"
        ls.mkdir(mode=0o700)
        lp.mkdir(mode=0o700)
        lp.chmod(0o2750)
        live_file = lp / "control.dev"
        live_file.write_text(canonical)
        live_file.chmod(0o640)
        live_status = root / "nut-group-controller-live"
        live_status.mkdir(mode=0o700)
        live_status_args = ("--status", "--config", conf, "--status-dir", live_status)
        live_args = ("--run-live", "--config", str(conf), "--state-dir", str(ls),
                     "--publish-dir", str(lp))
        check("TEST config cannot start LIVE",
              call(binary, *live_args, "--initialise").returncode == 1 and not list(ls.iterdir()))
        wrong_mode = call(binary, *live_args, "--status-dir", live_status)
        check("LIVE unit command with TEST config rejects LIVE status path before startup",
              wrong_mode.returncode == 2 and "Invalid arguments; use --help." in wrong_mode.stderr and
              not list(ls.iterdir()) and not list(live_status.iterdir()) and
              list(lp.iterdir()) == [live_file] and live_file.read_text() == canonical)
        wrong_test = ("--run-test", *live_args[1:])
        check("TEST cannot use reserved LIVE directories",
              call(binary, *wrong_test, "--initialise").returncode == 1 and not list(ls.iterdir()))
        conf.write_text(text.replace("MODE=TEST", "MODE=LIVE\nNUT_TRANSPORT=PLAIN"))
        check("LIVE cannot use TEST directories",
              call(binary, "--run-live", *args[1:], "--initialise").returncode == 1)
        check("LIVE requires sibling state and publish directories",
              call(binary, "--run-live", "--config", conf, "--state-dir", ls,
                   "--publish-dir", pub, "--initialise").returncode == 1 and not list(ls.iterdir()))
        check("LIVE missing state refused without bootstrap",
              call(binary, *live_args).returncode == 1 and not (ls / "controller.state").exists())
        with log.open("w", encoding="utf-8") as output:
            proc = subprocess.Popen([binary, *live_args, "--initialise", "--status-dir", str(live_status)],
                                    stdout=output, stderr=output)
            try:
                check("Explicit LIVE bootstraps isolated group-zero record",
                      until(lambda: (ls / "controller.state").exists() and
                            "<6>LIVE: startup reconciled; group=0" in log.read_text(), proc))
                check("LIVE status isolated from TEST snapshot",
                      until(lambda: (lambda r: r.returncode == 0 and "[LIVE]" in r.stdout and
                           "Last confirmed group: 0" in r.stdout)(call(binary, *live_status_args)), proc) and
                      call(binary, *status_args).returncode == 2)
                check("Second LIVE instance excluded",
                      call(binary, *live_args).returncode == 1 and proc.poll() is None)
                proc.send_signal(signal.SIGTERM)
                check("LIVE foreground stops cleanly", proc.wait(timeout=8) == 0)
            finally:
                cleanup(proc)
        check("Separate TEST and LIVE state records",
              (ls / "controller.state").read_bytes() != record and
              (state / "controller.state").read_bytes() == record and
              data.read_text() == canonical and live_file.read_text() == canonical)
        with log.open("w", encoding="utf-8") as output:
            proc = subprocess.Popen([binary, *live_args], stdout=output, stderr=output)
            try:
                check("LIVE restarts without bootstrap",
                      until(lambda: "<6>LIVE: startup reconciled; group=0" in log.read_text(), proc))
                proc.send_signal(signal.SIGTERM)
                check("Restarted LIVE stops cleanly", proc.wait(timeout=8) == 0)
            finally:
                cleanup(proc)
        conf.write_text(text)
        # Separate endpoint identity -> fresh state directory.
        state2 = root / "stalled"
        state2.mkdir(mode=0o700)
        conf.write_text(text.replace("localhost", "stall.test"))
        stalled_args = ("--run-test", "--config", conf, "--state-dir", state2,
                        "--publish-dir", pub, "--initialise")
        marker = root / "child.pid"
        env = dict(os.environ, NGC_TEST_QUERY_MARKER=str(marker))
        with log.open("w", encoding="utf-8") as output:
            proc = subprocess.Popen([binary, *map(str, stalled_args)], stdout=output, stderr=output, env=env)
            try:
                ready = until(lambda: marker.exists() and bool(marker.read_text().strip()), proc)
                check("Stalled NUT child started", ready)
                worker = int(marker.read_text()) if ready else 0
                proc.send_signal(signal.SIGTERM)
                check("Stop kills and reaps pending NUT child", proc.wait(timeout=8) == 0 and
                      worker > 0 and absent(worker))
                check("Stop before initial snapshot creates no record",
                      not (state2 / "controller.state").exists())
            finally:
                cleanup(proc)
        # A separate ERROR-only run may emit no normal service messages.
        conf.write_text(text + "LOG_LEVEL=ERROR\n")
        marker = root / "quiet-child.pid"
        env = dict(os.environ, NGC_TEST_QUERY_MARKER=str(marker))
        with log.open("w", encoding="utf-8") as output:
            proc = subprocess.Popen([binary, *args], stdout=output, stderr=output, env=env)
            try:
                ready = until(lambda: marker.exists() and bool(marker.read_text().strip()), proc)
                if proc.poll() is None:
                    proc.send_signal(signal.SIGTERM)
                check("Configured ERROR level filters ordinary service diagnostics",
                      ready and proc.wait(timeout=8) == 0 and log.read_text() == "")
            finally:
                cleanup(proc)
    print(f"CLI summary: {passed} passed, {failed} failed")
    return int(failed != 0)

if __name__ == "__main__":
    sys.exit(main())
