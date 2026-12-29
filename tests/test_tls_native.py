#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Native NSS/libupsclient STARTTLS acceptance, isolated real NUT on loopback."""
import grp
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
import threading
import time

# Reuse existing Debian-aware binary discovery; never run service wrappers.
from test_publish_native import locate, locate_server

GET_MARKER = "Calling command handler for GET"
TLS_MARKER = "OK STARTTLS"
REJECTED = 3


def run(*args, expected=0, input_text=None, timeout=15, env=None):
    if env is None:
        env = dict(os.environ, LC_ALL='C')
    r = subprocess.run(list(map(str, args)), text=True, input=input_text,
                       capture_output=True, timeout=timeout, env=env)
    if expected is not None and r.returncode != expected:
        raise RuntimeError(f"{args[0]} returned {r.returncode}; expected {expected}\n"
                           f"{r.stdout}{r.stderr}")
    return r


def certificates(root):
    tool = shutil.which("certutil")
    if not tool:
        raise RuntimeError("Missing certutil; install libnss3-tools on the development machine")
    server, trust, empty = (root / x for x in ("server-db", "trust-db", "empty-db"))
    for d in (server, trust, empty):
        d.mkdir(mode=0o700)
    pw = root / "password"
    pw.write_text("ngc-fixture-only\n")
    pw.chmod(0o600)
    noise = root / "noise"
    noise.write_bytes(os.urandom(1024))

    def cert(db, *args, **kwargs):
        return run(tool, *args, "-d", "sql:" + str(db), **kwargs)

    cert(server, "-N", "-f", pw)
    for db in (trust, empty):
        cert(db, "-N", "--empty-password")
    cert(server, "-S", "-f", pw, "-z", noise, "-n", "ngc-test-ca",
         "-s", "CN=NGC ephemeral test CA", "-x", "-t", "CT,,",
         "-m", "1", "-v", "24", "-w", "-6", "-k", "rsa", "-g", "2048",
         "-Z", "SHA256", "-2", "--keyUsage", "certSigning,crlSigning",
         input_text="y\n-1\nn\n")
    for serial, nick, hostname, warp, valid in (
            (2, "good", "localhost", "-1", "3"),
            (3, "wrong", "wrong.invalid", "-1", "3"),
            (4, "expired", "localhost", "-3", "1")):
        cert(server, "-S", "-f", pw, "-z", noise, "-n", nick,
             "-s", "CN=" + hostname, "-c", "ngc-test-ca", "-t", ",,",
             "-m", str(serial), "-w", warp, "-v", valid, "-k", "rsa",
             "-g", "2048", "-Z", "SHA256", "--extSAN", "dns:" + hostname,
             "--keyUsage", "digitalSignature,keyEncipherment",
             "--extKeyUsage", "serverAuth", input_text="")
    ca = root / "ca.pem"
    ca.write_text(cert(server, "-L", "-n", "ngc-test-ca", "-a").stdout)
    cert(trust, "-A", "-n", "ngc-test-ca", "-t", "CT,,", "-a", "-i", ca)
    for nick in ("good", "wrong"):
        cert(server, "-V", "-n", nick, "-u", "V")
    expired = cert(server, "-V", "-n", "expired", "-u", "V", expected=None)
    if expired.returncode == 0 or 'expired' not in (expired.stdout + expired.stderr).lower():
        raise RuntimeError("Fixture certificate did not fail specifically for expiry")
    # upsd 2.8.1 stats CERTPATH before handing it to NSS. Unlike the
    # direct libupsclient API, that configuration needs a filesystem
    # directory, not an NSS "sql:" URI. Set NSS_DEFAULT_DB_TYPE below.
    return str(server), "sql:" + str(trust), "sql:" + str(empty)


def trust_snapshot(db):
    directory = Path(db.removeprefix("sql:"))
    files = []
    for path in sorted(directory.iterdir()):
        st = path.lstat()
        if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1:
            raise RuntimeError("Unexpected trust database entry")
        files.append((path.name, stat.S_IMODE(st.st_mode),
                      hashlib.sha256(path.read_bytes()).hexdigest()))
    return stat.S_IMODE(directory.stat().st_mode), tuple(files)


def main(helper):
    if os.getuid() == 0 or os.geteuid() != os.getuid():
        raise RuntimeError("Run as ordinary development user, never root")
    # The DNS name is used for certificate identity, but never for external access.
    addresses = socket.getaddrinfo('localhost', 0, type=socket.SOCK_STREAM)
    if not addresses or any(not ipaddress.ip_address(a[4][0]).is_loopback for a in addresses):
        raise RuntimeError('localhost does not resolve exclusively to loopback')
    helper = str(Path(helper).resolve(strict=True))
    driver = locate("dummy-ups", ["/lib/nut/dummy-ups", "/usr/lib/nut/dummy-ups"])
    upsd = locate_server()
    username = pwd.getpwuid(os.getuid()).pw_name
    groupname = grp.getgrgid(os.getgid()).gr_name
    passed = 0

    def check(label, condition):
        nonlocal passed
        if not condition:
            raise RuntimeError(label)
        print(f"{label}: PASS", flush=True)
        passed += 1

    backend = run(helper, "--backend", expected=None)
    check("Loaded native library meets reviewed NSS backend guard",
          backend.returncode == 0 and "Reviewed NSS backend candidate" in backend.stdout)

    # The worker requires trusted path ancestry; /tmp is intentionally
    # refused. As with the CLI fixture, allow an explicitly trusted base.
    base = os.environ.get("NGC_TEST_TMPDIR", str(Path.home()))
    with tempfile.TemporaryDirectory(prefix="ngc-tls-", dir=base) as tmp:
        root = Path(tmp).resolve()
        conf, state = root / "conf", root / "state"
        for p in (conf, state):
            p.mkdir(mode=0o700)
        definition = root / "control.test.dev"
        definition.write_text("device.mfr: Local\ndevice.model: TLS fixture\n"
                              "ups.status: OL\nbattery.charge: 100\nbattery.voltage: 27.30\nshutdown.group: 2\n")
        definition.chmod(0o600)
        device = "ngctls_" + root.name.rsplit("-", 1)[-1].replace("-", "_")
        control = device + "_ctl"
        control_definition = root / "second.test.dev"
        control_definition.write_text("device.mfr: Local\ndevice.model: TLS control fixture\n"
                                      "ups.status: OB\nbattery.charge: 13\nbattery.voltage: 13.00\nshutdown.group: 3\n")
        control_definition.chmod(0o600)
        (conf / "nut.conf").write_text("MODE=standalone\n")
        (conf / "ups.conf").write_text(
            f"[{device}]\n    driver = dummy-ups\n    port = {definition}\n"
            "    mode = dummy-once\n    pollinterval = 1\n"
            f"[{control}]\n    driver = dummy-ups\n    port = {control_definition}\n"
            "    mode = dummy-once\n    pollinterval = 1\n")
        (conf / "upsd.users").write_text("")
        for p in conf.iterdir():
            p.chmod(0o600)
        env = os.environ.copy()
        env.update(LC_ALL='C', NSS_DEFAULT_DB_TYPE='sql',
                   NUT_CONFPATH=str(conf), NUT_STATEPATH=str(state),
                   NUT_ALTPIDPATH=str(state), NUT_PIDPATH=str(state), NUT_DEBUG_LEVEL="6")
        processes = []
        logs = []
        last_probe = ""
        readonly = {}

        def start(args, logname):
            log = root / logname
            logs.append(log)
            with log.open("wb") as stream:
                proc = subprocess.Popen(args, env=env, cwd=root,
                                        stdin=subprocess.DEVNULL,
                                        stdout=stream, stderr=subprocess.STDOUT)
            processes.append(proc)
            return proc

        def stop(proc):
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(3)

        def probe(mode, port, db):
            nonlocal last_probe
            r = run(helper, mode, str(port), db, device, expected=None, timeout=8, env=env)
            last_probe = f"{mode}: exit={r.returncode}\n{r.stdout}{r.stderr}"
            return r

        def worker_probe(mode, port, db):
            nonlocal last_probe
            r = run(helper, mode, str(port), db.removeprefix("sql:"), device, control,
                    expected=None, timeout=10, env=env)
            last_probe = f"{mode}: exit={r.returncode}\n{r.stdout}{r.stderr}"
            return r

        def ready(proc, port, db):
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError("Isolated upsd exited before ready")
                if (probe("plain", port, db).returncode == 0 and
                        worker_probe("worker-plain", port, db).returncode == 0):
                    return
                time.sleep(0.2)
            raise RuntimeError("Isolated upsd did not expose fixture data")

        try:
            server_db, trust_db, empty_db = certificates(root)
            check("Temporary trusted, wrong-name and expired certificates generated", True)
            # Service trust anchors must not require writes by the NUT client.
            for db in (trust_db, empty_db):
                directory = Path(db.removeprefix("sql:"))
                for entry in directory.iterdir():
                    entry.chmod(0o400)
                directory.chmod(0o500)
                readonly[db] = trust_snapshot(db)
                if os.access(directory, os.W_OK) or any(
                        os.access(entry, os.W_OK) for entry in directory.iterdir()):
                    raise RuntimeError("Fixture trust database is not read-only")
            for name in (device, control):
                drv = start([driver, "-D", "-D", "-F", "-u", username,
                             "-g", groupname, "-a", name], f"{name}.log")
                endpoint = state / f"dummy-ups-{name}"
                deadline = time.monotonic() + 20
                while time.monotonic() < deadline:
                    if drv.poll() is not None:
                        raise RuntimeError("dummy-ups exited")
                    if endpoint.exists() and stat.S_ISSOCK(endpoint.stat().st_mode):
                        break
                    time.sleep(0.1)
                else:
                    raise RuntimeError("dummy-ups socket absent")

            for nick, db, label, expected in (
                (None, trust_db, "Required TLS refuses server without STARTTLS", REJECTED),
                ("good", trust_db, "Trusted matching certificate permits encrypted NUT reads", 0),
                ("good", empty_db, "Required TLS refuses untrusted issuer", REJECTED),
                ("wrong", trust_db, "Required TLS refuses wrong hostname", REJECTED),
                ("expired", trust_db, "Required TLS refuses expired certificate", REJECTED),
            ):
                with socket.socket() as reserve:
                    reserve.bind(("127.0.0.1", 0))
                    port = reserve.getsockname()[1]
                ssl_conf = (f'CERTPATH "{server_db}"\nCERTIDENT "{nick}" "ngc-fixture-only"\n'
                            if nick else "")
                path = conf / "upsd.conf"
                path.write_text(f'STATEPATH "{state}"\nLISTEN 127.0.0.1 {port}\n' + ssl_conf)
                path.chmod(0o600)
                name = f"upsd-{passed}.log"
                server = start([upsd] + ["-D"] * 6 + ["-F", "-u", username], name)
                try:
                    ready(server, port, trust_db)
                    log = root / name
                    # Positive plaintext readiness also proves command tracing works.
                    baseline = log.read_text(errors="replace")
                    if GET_MARKER not in baseline:
                        raise RuntimeError("Cannot verify actual upsd GET command tracing")
                    offset = log.stat().st_size
                    result = probe("strict", port, db)
                    time.sleep(0.2)
                    with log.open("rb") as stream:
                        stream.seek(offset)
                        delta = stream.read().decode(errors="replace")
                    if expected == 0:
                        ok = (result.returncode == 0 and "upscli_ssl=1" in result.stdout and
                              delta.count(GET_MARKER) == 3 and TLS_MARKER in delta)
                    else:
                        ok = (result.returncode == REJECTED and "Connection rejected before GET" in result.stdout and
                              GET_MARKER not in delta and (nick is None or TLS_MARKER in delta))
                    check(label, ok)
                    offset = log.stat().st_size
                    result = worker_probe("worker-test", port, db)
                    time.sleep(0.2)
                    with log.open("rb") as stream:
                        stream.seek(offset)
                        delta = stream.read().decode(errors="replace")
                    if expected == 0:
                        ok = (result.returncode == 0 and "distinct control group 3" in result.stdout and
                              delta.count(GET_MARKER) == 3 and TLS_MARKER in delta)
                    else:
                        ok = (result.returncode == REJECTED and "Worker refused observation" in result.stdout and
                              GET_MARKER not in delta and (nick is None or TLS_MARKER in delta))
                    check("Isolated TEST worker: " + label, ok)
                    offset = log.stat().st_size
                    result = worker_probe("worker-voltage", port, db)
                    time.sleep(0.2)
                    with log.open("rb") as stream:
                        stream.seek(offset)
                        delta = stream.read().decode(errors="replace")
                    if expected == 0:
                        ok = (result.returncode == 0 and "verified physical voltage 27.30" in result.stdout and
                              delta.count(GET_MARKER) == 1 and TLS_MARKER in delta)
                    else:
                        ok = (result.returncode == REJECTED and "Worker refused voltage" in result.stdout and
                              GET_MARKER not in delta and (nick is None or TLS_MARKER in delta))
                    check("Independent voltage worker: " + label, ok)
                    if nick == "good" and expected == 0:
                        check("Isolated LIVE-mode worker uses the same verified read path",
                              worker_probe("worker-live", port, db).returncode == 0)
                        offset = log.stat().st_size
                        result = worker_probe("worker-test", port, db + "/cert9.db")
                        time.sleep(0.2)
                        with log.open("rb") as stream:
                            stream.seek(offset)
                            delta = stream.read().decode(errors="replace")
                        check("Worker refuses invalid trust directory before STARTTLS or GET",
                              result.returncode == REJECTED and GET_MARKER not in delta and TLS_MARKER not in delta)
                    if nick is None:
                        check("Explicit PLAIN still works without STARTTLS", probe("plain", port, trust_db).returncode == 0)
                    if nick == "good" and expected == 0:
                        # Subsequent fresh process repeats strict verification.
                        check("Fresh strict connection also succeeds", probe("strict", port, db).returncode == 0)
                finally:
                    stop(server)

            # Simulate only an interrupted handshake, not a TLS implementation.
            with socket.socket() as listener:
                listener.bind(("127.0.0.1", 0))
                listener.listen(1)
                listener.settimeout(8)
                port = listener.getsockname()[1]
                requests = []
                errors = []
                def interrupt():
                    try:
                        with listener.accept()[0] as conn:
                            conn.settimeout(4)
                            with conn.makefile("rb") as stream:
                                requests.append(stream.readline(128).strip())
                                conn.sendall(b"OK STARTTLS\n")
                            # Closing here interrupts the native handshake.
                    except OSError as exc:
                        errors.append(str(exc))
                thread = threading.Thread(target=interrupt, daemon=True)
                thread.start()
                result = probe("strict", port, trust_db)
                thread.join(10)
                check("Interrupted STARTTLS handshake refuses observation",
                      result.returncode == REJECTED and requests == [b"STARTTLS"] and
                      not errors and not thread.is_alive())
            check("Read-only client trust databases remain unchanged across all connections",
                  all(trust_snapshot(db) == snapshot for db, snapshot in readonly.items()))
            print(f"Native TLS summary: {passed} passed, 0 failed", flush=True)
        except Exception:
            print(f"Last probe: {last_probe}", file=sys.stderr)
            for log in logs:
                print(f"=== {log.name} ===\n{log.read_text(errors='replace')[-10000:]}", file=sys.stderr)
            print(f"Native TLS summary: {passed} passed, 1 failed", file=sys.stderr)
            raise
        finally:
            for proc in reversed(processes):
                stop(proc)
            for db in readonly:
                Path(db.removeprefix("sql:")).chmod(0o700)
    return 0


if __name__ == "__main__":
    def interrupted(signum, frame):
        del signum, frame
        raise InterruptedError("TLS fixture interrupted")
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    try:
        sys.exit(main(sys.argv[1]) if len(sys.argv) == 2 else 2)
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Native TLS fixture failed: {exc}", file=sys.stderr)
        sys.exit(1)
