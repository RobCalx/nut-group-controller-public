#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Static package-source checks and optional real binary archive inspection."""
import gzip
import io
import pathlib
import re
import stat
import subprocess
import sys
import tarfile
import tempfile

passed = failed = 0

def check(label, result):
    global passed, failed
    print(f"{label}: {'PASS' if result else 'FAIL'}")
    if result:
        passed += 1
    else:
        failed += 1

def call(*args):
    return subprocess.check_output(args, text=True)

def mode(path):
    return stat.S_IMODE(path.stat().st_mode)

def source():
    root = pathlib.Path(__file__).resolve().parents[1]
    deb = root / "packaging/debian"
    builder = root / "scripts/build-deb.sh"
    for script in (builder, *(deb / f for f in ("preinst", "postinst", "prerm", "postrm"))):
        check(f"{script.name} shell syntax",
              subprocess.run(["sh", "-n", str(script)]).returncode == 0)
    scripts = "\n".join((deb / f).read_text() for f in ("preinst", "postinst", "prerm", "postrm"))
    check("No maintainer script starts/enables/restarts service",
          not re.search(r"systemctl\s+(?:start|enable|restart|try-restart)\b", scripts))
    check("Scripts stop only the controller unit", all(
        line.strip().endswith("nut-group-controller.service")
        for line in scripts.splitlines() if re.search(r"systemctl\s+(?:stop|disable)\b", line)))
    check("Scripts do not delete event state or identities",
          not re.search(r"\b(rm|rmdir|deluser|userdel|delgroup|groupdel)\s", scripts))
    post = (deb / "postinst").read_text()
    check("Dedicated account provision and supplementary group check",
          'adduser --system --group --no-create-home --home /nonexistent' in post and
          '"$(id -G ngc)" = "$ngc_gid"' in post)
    check("Package validation hint uses the unprivileged service identity",
          'echo "Validate (as root): runuser -u ngc -- /usr/sbin/nut-group-controller --check-config"' in post)
    check("Strict state and publication directory provisioning",
          'ensure_dir "$base/test/state" "$ngc_uid" "$ngc_gid" 700' in post and
          'ensure_dir "$base/test/publish" "$ngc_uid" "$nut_gid" 2750' in post)
    check("Strict separate LIVE directory provisioning",
          'ensure_dir "$base/live" 0 0 755' in post and
          'ensure_dir "$base/live/state" "$ngc_uid" "$ngc_gid" 700' in post and
          'ensure_dir "$base/live/publish" "$ngc_uid" "$nut_gid" 2750' in post)
    check("Existing mode directories never silently repaired",
          'if [ ! -e "$path" ] && [ ! -L "$path" ]; then' in post and
          """[ "$(stat -c '%u:%g:%a' "$path")" = "$owner:$group:$mode" ]""" in post and
          'install -d -o "$owner" -g "$group" -m "$mode" "$path"' in post)
    check("Separate TEST and LIVE configuration and no automatic activation",
          "Default service is TEST-only" in post and "--run-live" not in scripts and
          "--initialise" not in scripts)
    check("No deployed control/device files or event records written",
          "/etc/nut/ups.conf" not in scripts and "control.test.dev" not in scripts and
          "controller.state" not in scripts and "control.dev" not in scripts)
    check("One registered configuration file",
          (deb / "conffiles").read_text().splitlines() == ["/etc/nut/nut-group-controller.conf"])
    config = (root / "conf/nut-group-controller.conf.example").read_text()
    check("Configuration defaults to distinct TEST device",
          "MODE=TEST\n" in config and 'CONTROL_UPS="control-test"\n' in config and 'IGNORE_OFF_STATUS=NO\n' in config)
    check("Canonical example is data only", (root / "conf/control.test.dev.example").read_text() ==
          "device.mfr: Local\ndevice.model: Shutdown Group Controller\nups.status: OL\nshutdown.group: 0\n")
    check("Both manual sources present and describe TEST and LIVE",
          all((root / p).read_text().startswith(".TH NUT-GROUP-CONTROLLER 8") and
              all(flag in (root / p).read_text() for flag in ("--run-test", "--run-live")) for p in
              ("docs/man/nut-group-controller.8", "docs/man/de/nut-group-controller.8")))
    check("Builder requires native library and resolves dependencies",
          "libupsclient" in builder.read_text() and "dpkg-shlibdeps" in builder.read_text())
    build = builder.read_text()
    install_binary = 'install -D -m 0755 "$binary" "$stage/usr/sbin/nut-group-controller"'
    analyse_binary = 'dpkg-shlibdeps -O -edebian/nut-group-controller/usr/sbin/nut-group-controller'
    check("Dependency analysis uses the staged executable",
          "stage=$work/debian/nut-group-controller" in build and
          install_binary in build and analyse_binary in build and
          build.index(install_binary) < build.index(analyse_binary))
    check("LIVE drop-in is staged only as a documentation example",
          'install -m 0644 "$root/packaging/systemd/live.conf.example" "$doc/examples/live.conf.example"' in build and
          build.count("live.conf.example") == 2)
    unit_text = (root / "packaging/systemd/nut-group-controller.service").read_text()
    drop_text = (root / "packaging/systemd/live.conf.example").read_text()
    check("Private volatile status directories selected by mode",
          "--status-dir /run/nut-group-controller-test" in unit_text and
          "RuntimeDirectory=nut-group-controller-test\n" in unit_text and
          "RuntimeDirectoryMode=0700\n" in unit_text and
          "RuntimeDirectoryPreserve=no\n" in unit_text and
          "--status-dir /run/nut-group-controller-live" in drop_text and
          "RuntimeDirectory=\nRuntimeDirectory=nut-group-controller-live\n" in drop_text and
          "RuntimeDirectoryMode=0700\n" in drop_text and "RuntimeDirectoryPreserve=no\n" in drop_text and
          drop_text.index("RuntimeDirectoryMode=0700\n") > drop_text.index("RuntimeDirectory=\n") and
          drop_text.index("RuntimeDirectoryPreserve=no\n") > drop_text.index("RuntimeDirectory=\n"))
    check("Explicit read-only /run with only mode-specific writable exception",
          "ReadOnlyPaths=/run\n" in unit_text and
          "ReadWritePaths=/var/lib/nut-group-controller/test/state "
          "/var/lib/nut-group-controller/test/publish /run/nut-group-controller-test\n" in unit_text and
          "ReadWritePaths=\nReadWritePaths=/var/lib/nut-group-controller/live/state "
          "/var/lib/nut-group-controller/live/publish /run/nut-group-controller-live\n" in drop_text and
          "ReadOnlyPaths=" not in drop_text)
    check("Builder includes TLS administrator guide",
          "RELEASE_NOTES.md TLS.md RELEASE_CHECKLIST.md; do" in build and (root / "docs/TLS.md").is_file())
    check("Builder includes release checklist",
          "RELEASE_CHECKLIST.md; do" in build and (root / "docs/RELEASE_CHECKLIST.md").is_file())
    for label in ("1.1~rc1", "1.1~dev1", "1.1.1"):
        rejected = subprocess.run(["sh", str(builder), label], text=True, capture_output=True)
        check(f"1.1 builder refuses unapproved package label {label}",
              rejected.returncode != 0 and "Refusing unapproved package version from 1.1 release tree." in rejected.stderr)
    check("Final lifecycle fixture shell syntax",
          subprocess.run(["bash", "-n", str(root / "tests/test_release_lifecycle.sh")]).returncode == 0)
    check("Builder uses root-owned Debian archive", "--root-owner-group" in builder.read_text())

def archive(package, version):
    package = str(pathlib.Path(package).resolve())
    field = lambda name: call("dpkg-deb", "-f", package, name).strip()
    check("Package name", field("Package") == "nut-group-controller")
    check("Package version", field("Version") == version)
    check("Architecture", field("Architecture") == call("dpkg", "--print-architecture").strip())
    deps = field("Depends")
    check("Required runtime dependencies", all(p in deps for p in ("nut-client", "adduser", "systemd", "libc6", "libupsclient")))
    check("Server suggested, not forced as dependency", "nut-server" in field("Suggests") and "nut-server" not in deps)
    with tempfile.TemporaryDirectory(prefix="ngc-pkg-", dir="build") as directory:
        root = pathlib.Path(directory)
        subprocess.run(["dpkg-deb", "-x", package, str(root)], check=True)
        subprocess.run(["dpkg-deb", "-e", package, str(root / "DEBIAN")], check=True)
        binary = root / "usr/sbin/nut-group-controller"
        check("Native executable and mode", binary.read_bytes()[:4] == b"\x7fELF" and mode(binary) == 0o755)
        check("Native libupsclient linkage", bool(re.search(r"NEEDED.*libupsclient\.so", call("readelf", "-d", str(binary)))))
        check("Packaged executable exposes both explicit start modes",
              all(flag in call(str(binary.resolve()), "--help") for flag in ("--run-test", "--run-live", "--status")))
        check("Packaged executable reports 1.1 version",
              call(str(binary.resolve()), "--version").strip() == "nut-group-controller 1.1" and
              version == "1.1")
        conf = root / "etc/nut/nut-group-controller.conf"
        check("TEST conffile and mode", mode(conf) == 0o640 and "MODE=TEST\n" in conf.read_text() and
              'CONTROL_UPS="control-test"\n' in conf.read_text() and
              'IGNORE_OFF_STATUS=NO\n' in conf.read_text())
        check("Registered conffile", (root / "DEBIAN/conffiles").read_text().splitlines() ==
              ["/etc/nut/nut-group-controller.conf"])
        unit = root / "usr/lib/systemd/system/nut-group-controller.service"
        check("Installed unit is TEST-only", "--run-test" in unit.read_text() and
              "--run-live" not in unit.read_text() and "--initialise" not in unit.read_text())
        check("Installed unit provisions private TEST status directory on start only",
              "--status-dir /run/nut-group-controller-test" in unit.read_text() and
              "RuntimeDirectory=nut-group-controller-test\n" in unit.read_text() and
              "RuntimeDirectoryMode=0700\n" in unit.read_text() and
              "RuntimeDirectoryPreserve=no\n" in unit.read_text() and
              not (root / "run").exists())
        check("Installed unit explicitly protects /run and allows only TEST paths",
              "ReadOnlyPaths=/run\n" in unit.read_text() and
              "ReadWritePaths=/var/lib/nut-group-controller/test/state "
              "/var/lib/nut-group-controller/test/publish /run/nut-group-controller-test\n" in unit.read_text() and
              unit.read_bytes() ==
              (pathlib.Path(__file__).resolve().parents[1] / "packaging/systemd/nut-group-controller.service").read_bytes())
        archived_post = (root / "DEBIAN/postinst").read_text()
        check("Archive provisions both mode layouts without activation",
              all(f'ensure_dir "$base/{mode}/{leaf}"' in archived_post
                  for mode in ("test", "live") for leaf in ("state", "publish")) and
              "--run-live" not in archived_post and "--initialise" not in archived_post)
        check("Packaged postinst prints the service-identity preflight command",
              'echo "Validate (as root): runuser -u ngc -- /usr/sbin/nut-group-controller --check-config"' in archived_post)
        check("No preinitialised state or control definition", not (root / "var").exists() and
              sorted(p.name for p in (root / "etc/nut").iterdir()) == ["nut-group-controller.conf"])
        for name in ("preinst", "postinst", "prerm", "postrm"):
            script = root / "DEBIAN" / name
            check(f"Archived {name} mode and syntax", mode(script) == 0o755 and
                  subprocess.run(["sh", "-n", str(script)]).returncode == 0)
        doc = root / "usr/share/doc/nut-group-controller"
        check("Packaged documentation and licence",
              all((doc / p).is_file() for p in ("PACKAGING.md", "SYSTEMD.md", "CONFIGURATION.md", "LIVE.md", "copyright", "LICENSE",
                                                  "examples/control.test.dev", "STATE_FORMAT.md", "RELEASE_NOTES.md", "examples/live.conf.example")))
        check("TLS administrator guide installed and identical to reviewed source",
              (doc / "TLS.md").is_file() and (doc / "TLS.md").read_bytes() ==
              (pathlib.Path(__file__).resolve().parents[1] / "docs/TLS.md").read_bytes())
        check("Release checklist installed and identical to reviewed source",
              (doc / "RELEASE_CHECKLIST.md").is_file() and (doc / "RELEASE_CHECKLIST.md").read_bytes() ==
              (pathlib.Path(__file__).resolve().parents[1] / "docs/RELEASE_CHECKLIST.md").read_bytes())
        dropin = doc / "examples/live.conf.example"
        check("LIVE example matches reviewed source and is not activated",
              mode(dropin) == 0o644 and dropin.read_bytes() ==
              (pathlib.Path(__file__).resolve().parents[1] / "packaging/systemd/live.conf.example").read_bytes() and
              not (root / "etc/systemd").exists() and
              sorted(p.name for p in (root / "usr/lib/systemd/system").iterdir()) ==
              ["nut-group-controller.service"])
        for language, path in (("English", "usr/share/man/man8"), ("German", "usr/share/man/de/man8")):
            manual = root / path / "nut-group-controller.8.gz"
            check(f"{language} compressed manual", mode(manual) == 0o644 and
                  gzip.decompress(manual.read_bytes()).startswith(b".TH NUT-GROUP-CONTROLLER 8") and
                  b"--run-live" in gzip.decompress(manual.read_bytes()))
    data = subprocess.check_output(["dpkg-deb", "--fsys-tarfile", package])
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:") as tar:
        members = tar.getmembers()
        check("Archive root-owned regular files and directories",
              all(m.uid == m.gid == 0 and (m.isfile() or m.isdir()) for m in members))
        check("No packaged test binaries", not any("test_cli" in m.name or "fake" in m.name for m in members))

def main():
    if len(sys.argv) not in (1, 3):
        return 2
    source()
    if len(sys.argv) == 3:
        archive(sys.argv[1], sys.argv[2])
    print(f"Package summary: {passed} passed, {failed} failed")
    return int(failed != 0)

if __name__ == "__main__":
    sys.exit(main())
