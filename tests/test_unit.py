#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline invariants for the shipped TEST-only systemd unit."""
import configparser
import pathlib
import shlex
import sys

def main():
    if len(sys.argv) != 3:
        return 2
    unit = configparser.ConfigParser(interpolation=None)
    unit.optionxform = str
    with pathlib.Path(sys.argv[1]).open() as stream:
        unit.read_file(stream)
    s = unit["Service"]
    pre = shlex.split(s["ExecStartPre"])
    start = shlex.split(s["ExecStart"])
    checks = [
        ("Dedicated non-root service identity", s["User"] == s["Group"] == "ngc"),
        ("Explicit config validation", pre == ["/usr/sbin/nut-group-controller", "--check-config",
                                               "--config", "/etc/nut/nut-group-controller.conf"]),
        ("Only explicit TEST start", start == [
            "/usr/sbin/nut-group-controller", "--run-test", "--config",
            "/etc/nut/nut-group-controller.conf", "--state-dir",
            "/var/lib/nut-group-controller/test/state", "--publish-dir",
            "/var/lib/nut-group-controller/test/publish", "--status-dir",
            "/run/nut-group-controller-test"]),
        ("No implicit initialisation or LIVE", "--initialise" not in start and "--run-live" not in start),
        ("No automatic retry after blocked controller", s["Restart"] == "no"),
        ("Exec foreground and parent-first termination", s["Type"] == "exec" and s["KillMode"] == "mixed"),
        ("Stop timeout and private umask", s["TimeoutStopSec"] == "15s" and s["UMask"] == "0077"),
        ("No new privileges or capabilities", s["NoNewPrivileges"] == "yes" and
         s["CapabilityBoundingSet"] == s["AmbientCapabilities"] == ""),
        ("Read-only system and hidden home", s["ProtectSystem"] == "strict" and s["ProtectHome"] == "yes"),
        ("Explicit read-only /run mount", shlex.split(s["ReadOnlyPaths"]) == ["/run"]),
        ("Only dedicated TEST paths writable", shlex.split(s["ReadWritePaths"]) == [
            "/var/lib/nut-group-controller/test/state", "/var/lib/nut-group-controller/test/publish",
            "/run/nut-group-controller-test"]),
        ("Private mode-specific volatile TEST directory",
         s["RuntimeDirectory"] == "nut-group-controller-test" and
         s["RuntimeDirectoryMode"] == "0700" and s["RuntimeDirectoryPreserve"] == "no"),
        ("Private temp and device namespaces", s["PrivateTmp"] == s["PrivateDevices"] == "yes"),
        ("Kernel and cgroup protection", all(s[k] == "yes" for k in (
            "ProtectKernelTunables", "ProtectKernelModules", "ProtectControlGroups", "RestrictSUIDSGID"))),
        ("Journal streams preserve severity", s["StandardOutput"] == s["StandardError"] == "journal"
         and s["SyslogLevelPrefix"] == "yes" and s["SyslogIdentifier"] == "nut-group-controller"),
        ("Network-online ordering", unit["Unit"]["After"] == unit["Unit"]["Wants"] == "network-online.target"),
    ]
    # systemd's repeated directives reset list-valued settings. Verify the
    # exact opt-in directives, not a ConfigParser interpretation of them.
    drop = pathlib.Path(sys.argv[2]).read_text().splitlines()
    directives = [line for line in drop if line.strip() and not line.startswith("#")]
    live = ["/usr/sbin/nut-group-controller", "--run-live", "--config",
            "/etc/nut/nut-group-controller.conf", "--state-dir",
            "/var/lib/nut-group-controller/live/state", "--publish-dir",
            "/var/lib/nut-group-controller/live/publish", "--status-dir",
            "/run/nut-group-controller-live"]
    checks.extend([
        ("LIVE example is an explicit drop-in, not another enabled unit",
         directives[:3] == ["[Unit]", "Description=NUT Shutdown Group Controller (LIVE)", "[Service]"]
         and "[Install]" not in directives),
        ("LIVE replaces TEST ExecStart instead of appending",
         directives[3:5] == ["ExecStart=", "ExecStart=" + " ".join(live)]),
        ("LIVE replaces all TEST writable paths",
         directives[5:7] == ["ReadWritePaths=", "ReadWritePaths=/var/lib/nut-group-controller/live/state "
                            "/var/lib/nut-group-controller/live/publish /run/nut-group-controller-live"]),
        ("LIVE replaces TEST runtime directory instead of sharing it",
         directives[7:9] == ["RuntimeDirectory=", "RuntimeDirectory=nut-group-controller-live"]),
        ("LIVE explicitly restores private runtime mode and cleanup after reset",
         directives[9:] == ["RuntimeDirectoryMode=0700", "RuntimeDirectoryPreserve=no"]),
        ("LIVE inherits all base sandbox settings and forbids bootstrap",
         len(directives) == 11 and "--initialise" not in "\n".join(drop) and
         "User=" not in "\n".join(drop) and "Restart=" not in "\n".join(drop)),
    ])
    total = sum(ok for _, ok in checks)
    for label, ok in checks:
        print(f"{label}: {'PASS' if ok else 'FAIL'}")
    print(f"Unit summary: {total} passed, {len(checks)-total} failed")
    return int(total != len(checks))

if __name__ == "__main__":
    sys.exit(main())
