#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Explicit ngc-test-vm-only upgrade and reinstall from the installed 1.1~rc1 package to 1.1.

No start, activation, removal, purge, automatic downgrade or event creation.
Retain the root-owned rollback package and original configuration.
"""
import hashlib
import json
import os
from pathlib import Path
import pwd
import shutil
import stat
import subprocess
import sys
import tempfile

NAME = "nut-group-controller"
MONITOR = "nut-group-monitor"
CONF = Path("/etc/nut") / (NAME + ".conf")
BASE = Path("/var/lib") / NAME
BIN = Path("/usr/sbin") / NAME
UNIT = Path("/usr/lib/systemd/system") / (NAME + ".service")
OLD, NEW = "1.1~rc1", "1.1"


def call(*args, expected=0, timeout=60, user=None):
    identity = {} if user is None else dict(user=user.pw_uid, group=user.pw_gid, extra_groups=())
    r = subprocess.run(list(map(str, args)), text=True, capture_output=True,
                       timeout=timeout, **identity)
    if expected is not None and r.returncode != expected:
        raise RuntimeError(f"{args[0]} returned {r.returncode}; expected {expected}\n{r.stdout}{r.stderr}")
    return r


def regular(path):
    s = path.lstat()
    if not stat.S_ISREG(s.st_mode) or s.st_nlink != 1:
        raise RuntimeError(f"Unexpected file: {path}")
    return (s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode), s.st_ino,
            s.st_mtime_ns, hashlib.sha256(path.read_bytes()).hexdigest())


def directory(path, owner, group, permissions, empty=False):
    s = path.lstat()
    if not stat.S_ISDIR(s.st_mode) or (s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode)) != (
            owner, group, permissions) or (empty and list(path.iterdir())):
        raise RuntimeError(f"Unexpected directory: {path}")
    return (s.st_dev, s.st_ino, s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode))


def trusted(path):
    if not path.is_absolute() or path != path.resolve(strict=True):
        raise RuntimeError(f"Noncanonical path: {path}")
    for parent in path.parents:
        s = parent.lstat()
        if s.st_uid != 0 or s.st_mode & 0o022 or not stat.S_ISDIR(s.st_mode):
            raise RuntimeError(f"Untrusted parent: {parent}")


def package_status(name):
    return call("dpkg-query", "-W", "-f=${db:Status-Abbrev} ${Version}", name).stdout.split()


def conffile_md5():
    lines = call("dpkg-query", "-W", "-f=${Conffiles}", NAME).stdout.splitlines()
    fields = [line.split() for line in lines if line.split() and line.split()[0] == str(CONF)]
    if len(fields) != 1 or len(fields[0]) != 2 or len(fields[0][1]) != 32:
        raise RuntimeError("Unexpected conffile registration")
    return fields[0][1]


def inactive_disabled(name):
    return (call("systemctl", "is-active", name + ".service", expected=None).stdout.strip() == "inactive" and
            call("systemctl", "is-enabled", name + ".service", expected=None).stdout.strip() == "disabled" and
            call("systemctl", "show", name + ".service", "-p", "MainPID", "--value").stdout.strip() == "0")


def domains(ngc, nut):
    result = {str(BASE): directory(BASE, 0, 0, 0o755)}
    for mode in ("test", "live"):
        parent = BASE / mode
        result[str(parent)] = directory(parent, 0, 0, 0o755)
        result[str(parent / "state")] = directory(parent / "state", ngc.pw_uid, ngc.pw_gid, 0o700, True)
        result[str(parent / "publish")] = directory(parent / "publish", ngc.pw_uid, nut.pw_gid, 0o2750, True)
    return result


def monitor_inventory():
    paths = [Path("/usr/sbin") / MONITOR, Path("/usr/lib/systemd/system") / (MONITOR + ".service"),
             Path("/etc/nut") / (MONITOR + ".conf"), Path("/etc/nut/nut-group-actions"),
             Path("/var/lib") / MONITOR]
    items = {}
    for root in paths:
        for path in [root, *sorted(root.rglob("*"))] if root.is_dir() else [root]:
            if path.is_symlink():
                raise RuntimeError(f"Unexpected monitor symlink: {path}")
            if path.is_file():
                items[str(path)] = regular(path)
            elif path.is_dir():
                s = path.lstat()
                items[str(path)] = (s.st_uid, s.st_gid, stat.S_IMODE(s.st_mode), s.st_ino)
            else:
                items[str(path)] = None
    return (package_status(MONITOR), items)


def archive(path, version, digest):
    trusted(path)
    identity = regular(path)
    if identity[:3] != (0, 0, 0o640) or identity[-1] != digest:
        raise RuntimeError(f"Archive owner, mode or SHA256 mismatch: {path}")
    for field, value in (("Package", NAME), ("Version", version),
                         ("Architecture", call("dpkg", "--print-architecture").stdout.strip())):
        if call("dpkg-deb", "-f", path, field).stdout.strip() != value:
            raise RuntimeError(f"Unexpected archive {field}: {path}")


def installed_check(ngc):
    return (call(BIN, "--version", user=ngc).stdout.strip() == NAME + " 1.1" and
            "mode=TEST" in call(BIN, "--check-config", user=ngc).stdout and
            call("systemd-analyze", "verify", UNIT).returncode == 0 and
            "--run-test" in call("systemctl", "show", NAME + ".service", "-p", "ExecStart",
                                 "--value").stdout and
            "--initialise" not in call("systemctl", "show", NAME + ".service", "-p", "ExecStart",
                                       "--value").stdout)


def main():
    if len(sys.argv) != 6 or sys.argv[1] != "--apply" or os.getuid() != 0 or os.geteuid() != 0:
        raise RuntimeError("ngc-test-vm root only: test_upgrade_11.py --apply OLD_DEB OLD_SHA256 NEW_DEB NEW_SHA256")
    if call("hostname", "-s").stdout.strip() != "ngc-test-vm":
        raise RuntimeError("Only ngc-test-vm is authorised for this actual upgrade")
    script = Path(__file__)
    trusted(script)
    if not sys.flags.isolated or regular(script)[:3] != (0, 0, 0o644):
        raise RuntimeError("Use a root-owned fixture script and python3 -I")
    old, new = Path(sys.argv[2]), Path(sys.argv[4])
    old_sha, new_sha = sys.argv[3], sys.argv[5]
    if old.parent != new.parent or old == new:
        raise RuntimeError("Require distinct archives in the same private backup directory")
    backup = old.parent
    directory(backup, 0, 0, 0o700)
    archive(old, OLD, old_sha)
    archive(new, NEW, new_sha)
    if package_status(NAME) != ["ii", OLD] or package_status(MONITOR) != ["ii", "1.1.1"]:
        raise RuntimeError("Expected installed controller 1.1~rc1 and monitor 1.1.1")
    if call("dpkg", "--compare-versions", OLD, "lt", NEW, expected=None).returncode != 0:
        raise RuntimeError("Only a forward upgrade is authorised")
    if not all(inactive_disabled(name) for name in (NAME, MONITOR)):
        raise RuntimeError("Both installed units must be inactive and disabled")
    if call("systemctl", "show", NAME + ".service", "-p", "DropInPaths", "--value").stdout.strip():
        raise RuntimeError("Refusing controller drop-ins")
    ngc, nut = pwd.getpwnam("ngc"), pwd.getpwnam("nut")
    if (len({0, ngc.pw_uid, nut.pw_uid}) != 3 or len({0, ngc.pw_gid, nut.pw_gid}) != 3 or
            set(os.getgrouplist("ngc", ngc.pw_gid)) != {ngc.pw_gid}):
        raise RuntimeError("Unexpected service identities")
    original_domains, original_monitor = domains(ngc, nut), monitor_inventory()
    trusted(CONF)
    if regular(CONF)[:3] != (0, ngc.pw_gid, 0o640) or "MODE=TEST" not in CONF.read_text().splitlines():
        raise RuntimeError("Require a regular root:ngc TEST conffile")
    config_before = CONF.read_bytes()
    # dpkg may replace an unmodified old default by the new default, even
    # with --force-confold. A locally modified site file must be retained.
    modified = hashlib.md5(config_before, usedforsecurity=False).hexdigest() != conffile_md5()
    if call(BIN, "--version", user=ngc).stdout.strip() != NAME + " 1.1-rc1":
        raise RuntimeError("Unexpected installed RC1 executable")
    call(BIN, "--check-config", user=ngc)
    with tempfile.TemporaryDirectory(prefix="old-archive-", dir=backup) as tmp:
        call("dpkg-deb", "-x", old, tmp)
        for installed in (BIN, UNIT):
            packaged = Path(tmp) / installed.relative_to("/")
            if regular(installed)[-1] != regular(packaged)[-1]:
                raise RuntimeError(f"Installed RC1 package differs from retained archive: {installed}")
    with tempfile.TemporaryDirectory(prefix="new-archive-", dir=backup) as tmp:
        call("dpkg-deb", "-x", new, tmp)
        shipped = (Path(tmp) / CONF.relative_to("/")).read_bytes()
    recovery = backup / "controller.conf.before"
    with recovery.open("xb") as stream:
        stream.write(config_before)
    recovery.chmod(0o600)
    with (backup / "baseline.json").open("x") as stream:
        json.dump({"controller": OLD, "monitor": original_monitor, "domains": original_domains,
                   "old_sha256": old_sha, "new_sha256": new_sha,
                   "config_sha256": hashlib.sha256(config_before).hexdigest(),
                   "locally_modified": modified}, stream, indent=2)
    (backup / "baseline.json").chmod(0o600)
    print(f"Retained rollback archive and original configuration: {backup}", flush=True)
    passed = 0

    def check(label, result):
        nonlocal passed
        if not result:
            raise RuntimeError(label)
        print(f"{label}: PASS", flush=True)
        passed += 1

    def install(label):
        # No --force-depends, automatic checkout, enable or start.
        r = call("dpkg", "--force-confold", "--install", new, expected=None, timeout=120)
        print(r.stdout + r.stderr, end="", flush=True)
        check(label, r.returncode == 0 and package_status(NAME) == ["ii", NEW])

    try:
        check("Verified retained RC1 archive, final archive, configuration backup and empty domains",
              recovery.read_bytes() == config_before and domains(ngc, nut) == original_domains)
        check("dpkg dry-run accepts the upgrade",
              call("dpkg", "--no-act", "--force-confold", "--install", new).returncode == 0)
        # Recheck immediately before the first actual package mutation.
        if (not all(inactive_disabled(name) for name in (NAME, MONITOR)) or
                domains(ngc, nut) != original_domains or CONF.read_bytes() != config_before):
            raise RuntimeError("Preconditions changed before upgrade")
        install("Actual upgrade from 1.1~rc1 to 1.1 succeeded")
        after_config = CONF.read_bytes()
        check("Upgrade preserves local configuration or updates only an unmodified shipped default",
              regular(CONF)[:3] == (0, ngc.pw_gid, 0o640) and
              (after_config == config_before or (not modified and after_config == shipped)))
        print("Conffile outcome: " + ("preserved byte-for-byte" if after_config == config_before
                                     else "unmodified release default updated by dpkg"), flush=True)
        check("Installed v1.1 binary and TEST systemd unit validate without NUT access",
              installed_check(ngc))
        check("Upgrade leaves both units inactive and disabled",
              all(inactive_disabled(name) for name in (NAME, MONITOR)))
        check("Upgrade leaves existing TEST and LIVE directories unchanged and empty",
              domains(ngc, nut) == original_domains)
        check("Monitor package, files and state are unchanged", monitor_inventory() == original_monitor)
        check("Stopped status and missing idle-state checks fail without creating state",
              call(BIN, "--status", expected=1).returncode == 1 and
              call(BIN, "--check-idle-state", "--config", CONF, "--state-dir", BASE / "test/state",
                   user=ngc, expected=1).returncode == 1 and domains(ngc, nut) == original_domains)
        if not all(inactive_disabled(name) for name in (NAME, MONITOR)):
            raise RuntimeError("Unit state changed before reinstall")
        install("Reinstallation of the identical 1.1 archive succeeded")
        check("Reinstallation preserves installed conffile and validates the TEST unit",
              CONF.read_bytes() == after_config and regular(CONF)[:3] == (0, ngc.pw_gid, 0o640) and
              installed_check(ngc))
        check("Reinstallation leaves both units inactive, disabled and all durable domains empty",
              all(inactive_disabled(name) for name in (NAME, MONITOR)) and domains(ngc, nut) == original_domains)
        check("Reinstallation leaves monitor untouched and rollback backup intact",
              monitor_inventory() == original_monitor and recovery.read_bytes() == config_before and
              regular(old)[-1] == old_sha and regular(new)[-1] == new_sha)
        print(f"Native upgrade/reinstall summary: {passed} passed, 0 failed", flush=True)
        print("Controller remains installed at 1.1, inactive and disabled. No LIVE activation.", flush=True)
    except (RuntimeError, OSError, subprocess.SubprocessError):
        print(f"Native upgrade/reinstall summary: {passed} passed, 1 failed", file=sys.stderr)
        print(f"STOP: retained backup at {backup}; no automatic downgrade attempted.", file=sys.stderr)
        raise


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(f"Upgrade fixture refused or failed: {exc}", file=sys.stderr)
        sys.exit(1)
