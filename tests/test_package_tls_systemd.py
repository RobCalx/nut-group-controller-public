#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""ngc-test-vm only: packaged v1.1 binary and unit, isolated real NSS TLS.

Extract a verified archive, not dpkg-install it. Only a uniquely named
temporary systemd unit and private loopback NUT processes are started.
"""
import hashlib
import ipaddress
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

NAME = "nut-group-controller"
UNIT = NAME + ".service"
EXPECTED_UNIT = """[Unit]
Description=NUT Shutdown Group Controller (TEST)
Wants=network-online.target
After=network-online.target
[Service]
Type=exec
User=ngc
Group=ngc
ExecStartPre=/usr/sbin/nut-group-controller --check-config --config /etc/nut/nut-group-controller.conf
ExecStart=/usr/sbin/nut-group-controller --run-test --config /etc/nut/nut-group-controller.conf --state-dir /var/lib/nut-group-controller/test/state --publish-dir /var/lib/nut-group-controller/test/publish --status-dir /run/nut-group-controller-test
Restart=no
KillMode=mixed
TimeoutStopSec=15s
UMask=0077
RuntimeDirectory=nut-group-controller-test
RuntimeDirectoryMode=0700
RuntimeDirectoryPreserve=no
NoNewPrivileges=yes
CapabilityBoundingSet=
AmbientCapabilities=
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
PrivateDevices=yes
ProtectKernelTunables=yes
ProtectKernelModules=yes
ProtectControlGroups=yes
RestrictSUIDSGID=yes
ReadOnlyPaths=/run
ReadWritePaths=/var/lib/nut-group-controller/test/state /var/lib/nut-group-controller/test/publish /run/nut-group-controller-test
StandardOutput=journal
StandardError=journal
SyslogIdentifier=nut-group-controller
SyslogLevelPrefix=yes
[Install]
WantedBy=multi-user.target
"""


def call(*args, expected=0, timeout=30, user=None, env=None):
    identity = {} if user is None else dict(user=user.pw_uid, group=user.pw_gid, extra_groups=())
    result = subprocess.run(list(map(str, args)), text=True, capture_output=True,
                            timeout=timeout, env=env, **identity)
    if expected is not None and result.returncode != expected:
        raise RuntimeError(f"{args[0]} returned {result.returncode}; expected {expected}\n"
                           f"{result.stdout}{result.stderr}")
    return result


def mode(path):
    s = path.lstat()
    return s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode)


def file_identity(path):
    s = path.lstat()
    if not stat.S_ISREG(s.st_mode) or s.st_nlink != 1:
        raise RuntimeError(f"Unexpected file: {path}")
    return (s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode), s.st_ino, s.st_mtime_ns,
            hashlib.sha256(path.read_bytes()).hexdigest())


def trusted_parents(path):
    if not path.is_absolute() or path != path.resolve(strict=True):
        raise RuntimeError(f"Noncanonical path: {path}")
    for parent in path.parents:
        s = parent.lstat()
        if s.st_uid != 0 or s.st_mode & 0o022 or not stat.S_ISDIR(s.st_mode):
            raise RuntimeError(f"Untrusted parent: {parent}")


def directory(path, uid, gid, permissions):
    path.mkdir(mode=0o700)
    os.chown(path, uid, gid)
    path.chmod(permissions)


def write(path, content, uid, gid, permissions):
    with path.open("x") as stream:
        stream.write(content)
    os.chown(path, uid, gid)
    path.chmod(permissions)


def installed_inventory():
    paths = [Path("/usr/sbin") / NAME, Path("/usr/lib/systemd/system") / UNIT,
             Path("/etc/nut") / (NAME + ".conf")]
    domain = Path("/var/lib") / NAME
    if domain.exists():
        paths.extend([domain, *sorted(domain.rglob("*"))])
    inventory = {}
    for path in paths:
        if path.is_symlink():
            raise RuntimeError(f"Unexpected installed symlink: {path}")
        if path.is_file():
            inventory[str(path)] = file_identity(path)
        elif path.is_dir():
            inventory[str(path)] = mode(path)
        else:
            inventory[str(path)] = None
    return (inventory, call("dpkg-query", "-W", "-f=${db:Status-Abbrev} ${Version}", NAME,
                            expected=None).stdout,
            call("systemctl", "show", UNIT, "-p", "ActiveState", "-p", "UnitFileState",
                 "-p", "FragmentPath", expected=None).stdout)


def interrupt(signum, frame):
    del signum, frame
    raise InterruptedError("Package TLS fixture interrupted")


def main():
    if len(sys.argv) != 3 or os.getuid() != 0 or os.geteuid() != 0:
        raise RuntimeError("Usage on ngc-test-vm only as root: test_package_tls_systemd.py ROOT_OWNED_DEB SHA256")
    if call("hostname", "-s").stdout.strip() != "ngc-test-vm":
        raise RuntimeError("Only ngc-test-vm is authorised for this fixture")
    if not sys.flags.isolated:
        raise RuntimeError("Run the root-owned fixture with python3 -I")
    script = Path(__file__)
    for name in (script.name, "test_publish_native.py", "test_tls_native.py"):
        helper = script.parent / name
        trusted_parents(helper)
        if file_identity(helper)[:3] != (0, 0, 0o644):
            raise RuntimeError(f"Expected root-owned fixture script: {helper}")
    sys.path.insert(0, str(script.parent))
    from test_publish_native import locate, locate_server
    from test_tls_native import certificates, trust_snapshot

    package = Path(sys.argv[1])
    trusted_parents(package)
    if file_identity(package)[:3] != (0, 0, 0o640) or file_identity(package)[-1] != sys.argv[2]:
        raise RuntimeError("Archive ownership, mode or SHA256 mismatch")
    for field, expected in (("Package", NAME), ("Version", "1.1"),
                            ("Architecture", call("dpkg", "--print-architecture").stdout.strip())):
        if call("dpkg-deb", "-f", package, field).stdout.strip() != expected:
            raise RuntimeError(f"Unexpected package {field}")
    for name in (UNIT, "nut-group-monitor.service"):
        if call("systemctl", "is-active", name, expected=None).stdout.strip() not in ("inactive", "unknown"):
            raise RuntimeError(f"Existing unit must be inactive: {name}")
    ngc, nut = pwd.getpwnam("ngc"), pwd.getpwnam("nut")
    if (len({0, ngc.pw_uid, nut.pw_uid}) != 3 or len({0, ngc.pw_gid, nut.pw_gid}) != 3 or
            ngc.pw_dir != "/nonexistent" or Path(ngc.pw_shell).name not in ("nologin", "false") or
            set(os.getgrouplist("ngc", ngc.pw_gid)) != {ngc.pw_gid}):
        raise RuntimeError("Expected distinct existing non-login service identities")
    addresses = socket.getaddrinfo("localhost", 0, type=socket.SOCK_STREAM)
    if not addresses or any(not ipaddress.ip_address(a[4][0]).is_loopback for a in addresses):
        raise RuntimeError("localhost must resolve exclusively to loopback")
    before = installed_inventory()
    passed = 0

    def check(label, result):
        nonlocal passed
        if not result:
            raise RuntimeError(label)
        print(f"{label}: PASS", flush=True)
        passed += 1

    signal.signal(signal.SIGTERM, interrupt)
    signal.signal(signal.SIGINT, interrupt)
    base = Path(tempfile.mkdtemp(prefix="ngc-pkg-tls-", dir="/var/lib"))
    base.chmod(0o755)
    unit = base.name + ".service"
    unit_path = Path("/run/systemd/system") / unit
    run_root = Path("/run") / base.name
    status_dir = run_root / "nut-group-controller-test"
    created_unit = False
    created_run_root = False
    processes, logs = [], []

    def show(key):
        return call("systemctl", "show", unit, "-p", key, "--value").stdout.strip()

    def wait_for(predicate, label, timeout=35):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if any(p.poll() is not None for p in processes):
                raise RuntimeError(f"Private NUT process exited during {label}")
            if predicate():
                return
            time.sleep(0.2)
        raise RuntimeError(f"Timed out: {label}")

    def start_nut(args, label, env):
        log = base / (label + ".log")
        logs.append(log)
        with log.open("wb") as stream:
            proc = subprocess.Popen(list(map(str, args)), user=nut.pw_uid, group=nut.pw_gid,
                                    extra_groups=(), cwd=base, env=env, stdin=subprocess.DEVNULL,
                                    stdout=stream, stderr=subprocess.STDOUT)
        processes.append(proc)

    try:
        if unit_path.exists() or unit_path.is_symlink() or run_root.exists() or run_root.is_symlink():
            raise RuntimeError("Fixture path collision")
        # Root-controlled ancestor is essential for the administrator reader.
        directory(run_root, 0, 0, 0o755)
        created_run_root = True
        archive = base / "archive"
        directory(archive, 0, 0, 0o755)
        call("dpkg-deb", "-x", package, archive)
        binary = archive / "usr/sbin" / NAME
        template = archive / "usr/lib/systemd/system" / UNIT
        trusted_parents(binary)
        trusted_parents(template)
        check("Verified archive contains root-owned 1.1 binary and reviewed service",
              file_identity(binary)[:3] == (0, 0, 0o755) and
              file_identity(template)[:3] == (0, 0, 0o644) and
              "\n".join(line for line in template.read_text().splitlines()
                        if line.strip() and not line.startswith("#")) + "\n" == EXPECTED_UNIT and
              call(binary, "--version", user=ngc).stdout.strip() == NAME + " 1.1")
        conf, nut_state, state, pub = (base / x for x in ("nut-conf", "nut-state", "state", "publish"))
        directory(conf, 0, nut.pw_gid, 0o750)
        directory(nut_state, nut.pw_uid, nut.pw_gid, 0o700)
        directory(state, ngc.pw_uid, ngc.pw_gid, 0o700)
        directory(pub, ngc.pw_uid, nut.pw_gid, 0o2750)
        physical, data = base / "physical.dev", pub / "control.test.dev"
        write(physical, "ups.mfr: Local\nups.model: Package TLS UPS\nups.status: OL\nbattery.charge: 100\n",
              0, nut.pw_gid, 0o640)
        write(data, "device.mfr: Local\ndevice.model: Shutdown Group Controller\nups.status: OL\nshutdown.group: 0\n",
              ngc.pw_uid, nut.pw_gid, 0o640)
        server_db, trust_uri, _ = certificates(base)
        server, trust = Path(server_db), Path(trust_uri.removeprefix("sql:"))
        os.chown(server, nut.pw_uid, nut.pw_gid)
        for path in server.iterdir():
            os.chown(path, nut.pw_uid, nut.pw_gid)
            path.chmod(0o600)
        os.chown(trust, 0, ngc.pw_gid)
        trust.chmod(0o750)
        for path in trust.iterdir():
            os.chown(path, 0, ngc.pw_gid)
            path.chmod(0o640)
        trust_before = trust_snapshot(trust_uri)
        trust_files_before = tuple(file_identity(path) for path in sorted(trust.iterdir()))
        with socket.socket() as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        write(conf / "nut.conf", "MODE=standalone\n", 0, nut.pw_gid, 0o640)
        write(conf / "ups.conf",
              f"[physical]\n    driver = dummy-ups\n    port = {physical}\n"
              "    mode = dummy-once\n    pollinterval = 1\n"
              f"[control]\n    driver = dummy-ups\n    port = {data}\n"
              "    mode = dummy-once\n    pollinterval = 1\n", 0, nut.pw_gid, 0o640)
        write(conf / "upsd.users", "", 0, nut.pw_gid, 0o640)
        write(conf / "upsd.conf", f'STATEPATH "{nut_state}"\nLISTEN 127.0.0.1 {port}\n'
              f'CERTPATH "{server}"\nCERTIDENT "good" "ngc-fixture-only"\n', 0, nut.pw_gid, 0o640)
        config = base / "controller.conf"
        write(config, f"MODE=TEST\nNUT_TRANSPORT=TLS_REQUIRED\nCERTPATH={trust}\n"
              f"NUT_SERVER=localhost\nNUT_PORT={port}\nPHYSICAL_UPS=physical\nCONTROL_UPS=control\n"
              "INTERVAL=1\nCONNECT_TIMEOUT=2\nQUERY_TIMEOUT=5\nGROUP 1 60 90\n", 0, ngc.pw_gid, 0o640)
        args = (binary, "--check-config", "--config", config)
        check("TLS preflight requires service identity and accepts root-managed read-only trust",
              "peer not contacted or verified" in call(*args, user=ngc).stdout and
              "unprivileged service identity" in call(*args, expected=1).stderr)
        env = dict(os.environ, LC_ALL="C", NSS_DEFAULT_DB_TYPE="sql", NUT_CONFPATH=str(conf),
                   NUT_STATEPATH=str(nut_state), NUT_ALTPIDPATH=str(nut_state), NUT_PIDPATH=str(nut_state))
        driver = locate("dummy-ups", ["/lib/nut/dummy-ups", "/usr/lib/nut/dummy-ups"])
        for name in ("physical", "control"):
            start_nut([driver, "-D", "-D", "-F", "-u", nut.pw_name, "-g", "nut", "-a", name], name, env)
            endpoint = nut_state / f"dummy-ups-{name}"
            wait_for(lambda: endpoint.exists() and stat.S_ISSOCK(endpoint.stat().st_mode), name + " driver")
        start_nut([locate_server(), "-D", "-D", "-F", "-u", nut.pw_name], "upsd", env)

        # Only relocate paths and identifiers in the reviewed archived unit.
        normal = template.read_text().replace("/usr/sbin/" + NAME, str(binary)).replace(
            "/etc/nut/" + NAME + ".conf", str(config)).replace(
            "/var/lib/nut-group-controller/test/state", str(state)).replace(
            "/var/lib/nut-group-controller/test/publish", str(pub)).replace(
            "/run/nut-group-controller-test", str(status_dir)).replace(
            "RuntimeDirectory=nut-group-controller-test\n",
            f"RuntimeDirectory={status_dir.relative_to('/run')}\n").replace(
            "SyslogIdentifier=nut-group-controller\n", f"SyslogIdentifier={base.name}\n")
        bootstrap = "\n".join(line + " --initialise" if line.startswith("ExecStart=") else line
                              for line in normal.splitlines()) + "\n"
        write(unit_path, bootstrap, 0, 0, 0o644)
        created_unit = True
        call("systemd-analyze", "verify", unit_path)
        call("systemctl", "daemon-reload")
        check("Relocated unit retains service identity, protected home and private writable domains",
              show("User") == "ngc" and show("Group") == "ngc" and show("ProtectHome") == "yes" and
              show("ProtectSystem") == "strict" and show("ReadOnlyPaths") == "/run" and
              set(show("ReadWritePaths").split()) == {str(state), str(pub), str(status_dir)})

        pub_before = file_identity(data)
        trust.chmod(0o700)
        call("systemctl", "start", unit, expected=None)
        wait_for(lambda: show("ActiveState") == "failed", "invalid trust preflight")
        def preflight_logged():
            journal = call("journalctl", "-b", "-u", unit, "--no-pager", "-o", "cat").stdout
            return "Configuration rejected: TLS trust directory unavailable, unsafe or writable" in journal
        wait_for(preflight_logged, "TLS preflight rejection journal")
        check("Invalid trust refuses ExecStartPre without opening state or publication",
              preflight_logged() and
              not list(state.iterdir()) and list(pub.iterdir()) == [data] and
              file_identity(data) == pub_before)
        wait_for(lambda: not status_dir.exists(), "failed-start runtime cleanup")
        check("Failed TLS preflight removes private runtime directory", not status_dir.exists())
        trust.chmod(0o750)
        if not run_root.exists():
            directory(run_root, 0, 0, 0o755)
        if mode(run_root) != (0, 0, 0o755):
            raise RuntimeError("Unexpected root status ancestor")
        call("systemctl", "reset-failed", unit, expected=None)
        call("systemctl", "start", unit)
        status_args = (binary, "--status", "--config", config, "--status-dir", status_dir)
        expected_lines = {"NUT Group Controller [TEST]", "Controller: ready (running)",
                          "Transport configured: TLS_REQUIRED", "Transport observed: TLS (peer verified; last fresh query)",
                          "UPS power: mains", "Event: idle", "Last confirmed group: 0"}

        def ready(user=None):
            result = call(*status_args, user=user, expected=None)
            return result.returncode == 0 and expected_lines <= set(result.stdout.splitlines())

        wait_for(lambda: ready(), "root verified TLS snapshot")
        check("Root reads actual verified TLS status from unprivileged service", ready())
        check("Service identity also reads verified TLS status, NUT identity cannot",
              ready(ngc) and call(*status_args, user=nut, expected=1).returncode == 1)
        pid = int(show("MainPID"))
        fields = dict(line.split(":", 1) for line in Path(f"/proc/{pid}/status").read_text().splitlines()
                      if ":" in line)
        check("Kernel confirms dedicated non-root service and no effective capabilities",
              all(int(v) == ngc.pw_uid for v in fields["Uid"].split()) and
              all(int(v) == ngc.pw_gid for v in fields["Gid"].split()) and
              int(fields["CapEff"].strip(), 16) == 0 and fields["NoNewPrivs"].strip() == "1")
        namespace = Path(f"/proc/{pid}/root")
        def readonly(path):
            return bool(os.statvfs(namespace / path.relative_to("/")).f_flag & os.ST_RDONLY)
        check("Kernel mount namespace protects trust and /run except selected writable domains",
              readonly(trust) and readonly(Path("/run")) and
              not any(readonly(path) for path in (state, pub, status_dir)))
        record, snapshot = state / "controller.state", status_dir / "status.snapshot"
        check("Systemd creates private snapshot and controller creates private durable record",
              mode(status_dir) == (ngc.pw_uid, ngc.pw_gid, 0o700) and
              mode(snapshot) == (ngc.pw_uid, ngc.pw_gid, 0o600) and
              mode(record) == (ngc.pw_uid, ngc.pw_gid, 0o600))
        check("NUT reader can read publication but cannot write it or its directory",
              "shutdown.group: 0" in call("cat", data, user=nut).stdout and
              call("test", "-w", data, user=nut, expected=1).returncode == 1 and
              call("test", "-w", pub, user=nut, expected=1).returncode == 1 and
              call("test", "-r", snapshot, user=nut, expected=1).returncode == 1)
        durable = file_identity(record)
        trust.chmod(0o700)
        try:
            check("Root and service status remain readable despite inaccessible trust directory",
                  call(*args, user=ngc, expected=1).returncode == 1 and
                  call(*status_args).returncode == 0 and call(*status_args, user=ngc).returncode == 0)
        finally:
            trust.chmod(0o750)
        check("Read-only TLS trust contents and durable files remain unchanged",
              trust_snapshot(trust_uri) == trust_before and mode(trust) == (0, ngc.pw_gid, 0o750) and
              tuple(file_identity(path) for path in sorted(trust.iterdir())) == trust_files_before and
              file_identity(record) == durable and
              file_identity(data) == pub_before)
        call("systemctl", "stop", unit)
        wait_for(lambda: not status_dir.exists(), "clean stop runtime cleanup")
        idle_args = (binary, "--check-idle-state", "--config", config, "--state-dir", state)
        check("Stopped service refuses root status and retains verified persisted idle",
              call(*status_args, expected=1).returncode == 1 and
              "Persisted event: idle, group 0" in call(*idle_args, user=ngc).stdout)
        if not run_root.exists():
            directory(run_root, 0, 0, 0o755)
        if mode(run_root) != (0, 0, 0o755):
            raise RuntimeError("Unexpected root status ancestor")
        unit_path.write_text(normal)
        call("systemctl", "daemon-reload")
        call("systemctl", "start", unit)
        wait_for(lambda: ready() and ready(ngc), "normal restart without initialisation")
        check("Packaged service restarts without initialise and preserves idle state",
              file_identity(record) == durable and file_identity(data) == pub_before)
        call("systemctl", "stop", unit)
        wait_for(lambda: not status_dir.exists(), "final runtime cleanup")
        check("Installed package, service and durable directories remained unchanged",
              installed_inventory() == before and not status_dir.exists())
    finally:
        failure = sys.exc_info()[0] is not None
        cleanup_ok = True
        try:
            if created_unit:
                stopped = call("systemctl", "stop", unit, expected=None)
                if stopped.returncode != 0 or show("ActiveState") not in ("inactive", "failed"):
                    cleanup_ok = False
                else:
                    call("systemctl", "reset-failed", unit, expected=None)
                    unit_path.unlink()
                    call("systemctl", "daemon-reload")
        except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
            cleanup_ok = False
            print(f"Fixture unit cleanup failed: {exc}", file=sys.stderr)
        finally:
            for proc in reversed(processes):
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(8)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(3)
        if failure or not cleanup_ok:
            if created_unit:
                journal = call("journalctl", "-b", "-u", unit, "--no-pager", "-n", "60",
                               expected=None).stdout
                print(f"=== fixture unit journal ===\n{journal}", file=sys.stderr)
            for log in logs:
                print(f"=== {log.name} ===\n{log.read_text(errors='replace')[-6000:]}", file=sys.stderr)
            print(f"Packaged TLS systemd summary: {passed} passed, 1 failed", file=sys.stderr)
        if not cleanup_ok:
            raise RuntimeError(f"Fixture cleanup refused; inspect {unit} and {base}")
        if created_run_root and run_root.exists():
            shutil.rmtree(run_root)
        shutil.rmtree(base)
    print(f"Packaged TLS systemd summary: {passed} passed, 0 failed", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Packaged TLS systemd fixture failed: {exc}", file=sys.stderr)
        sys.exit(1)
