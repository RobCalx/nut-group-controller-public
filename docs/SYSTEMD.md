# systemd — TEST default and explicit LIVE acceptance

The supplied unit is at
[`packaging/systemd/nut-group-controller.service`](../packaging/systemd/nut-group-controller.service).
It is not installed or enabled by make. Do not deploy it on the production
NUT server before the reviewed site migration.

## Intended layout (provisioned by Debian package)

| Path / identity | Owner and mode |
|---|---|
| Service identity | `ngc:ngc`, dedicated non-login system user |
| `/usr/sbin/nut-group-controller` | root:root 0755, actual native binary |
| `/etc/nut/nut-group-controller.conf` | root:ngc 0640 |
| `/var/lib/nut-group-controller` and `test` | root:root 0755 |
| `/var/lib/nut-group-controller/test/state` | ngc:ngc 0700 |
| `/var/lib/nut-group-controller/test/publish` | ngc:nut 2750 |
| `.../publish/control.test.dev` | ngc:nut 0640, pre-existing canonical TEST definition |
| `/run/nut-group-controller-test` | ngc:ngc 0700, created by systemd only at start |
| `.../status.snapshot` | ngc:ngc 0600, volatile diagnostic data |

The NUT driver needs read/traverse permission to access the TEST file,
not permission to modify it. ngc is not a member of nut. Setgid on the
publication directory preserves the reader group on atomic replacements.
Never change an existing production control device or the current NUT
server's configuration to use this TEST path. The unit defaults to TEST,
never creates a missing state record, and does not automatically restart
a failed controller. A missing state record requires explicit supervised
initialisation after a fresh online zero observation.

## Read-only status (1.1)

The unit selects `RuntimeDirectory=nut-group-controller-test`,
`RuntimeDirectoryMode=0700` and `RuntimeDirectoryPreserve=no`;
systemd provisions the private runtime leaf. The base unit explicitly
sets `ReadOnlyPaths=/run` and includes only the selected runtime leaf in
`ReadWritePaths` alongside the durable state and publication directories.
This supplements `ProtectSystem=strict`: the first real fixture runs
showed that the separate /run mount remained writable without it.
The LIVE drop-in replaces all three writable paths and inherits the
read-only /run policy. No additional network service, tmpfiles script
or persistent status database is used. Status publishing is explicit
through `--status-dir /run/nut-group-controller-test`. The LIVE
drop-in clears the TEST runtime directory setting before selecting
`nut-group-controller-live`. The drop-in explicitly reapplies
`RuntimeDirectoryMode=0700` and `RuntimeDirectoryPreserve=no` after
that reset, since systemd 257 restores the default directory mode
0755 when clearing the list. Only the selected directory is created
by the service manager. Manual foreground bootstrapping without
`--status-dir` still works and creates no diagnostic file.

An administrator can inspect the running, configured controller using
`nut-group-controller --status` or
`watch -n 2 nut-group-controller --status`. Root and the controller
identity may read the private file; nut and unrelated users may not.
The live process and observation freshness are checked separately.
Status data are not an event record or control authority; stop removes
the volatile directory without deleting durable state. An I/O error
is diagnostic only; synchronous filesystem stalls remain possible.

## Isolated acceptance on the development machine

Build the actual program (not the fake CLI binary) and run ordinary tests:

```sh
make program
make test-unit
make test
```

As root on the development machine only, provision the dedicated service
identity if absent (Debian):

```sh
if ! getent passwd ngc >/dev/null; then
    adduser --system --group --no-create-home \
        --home /nonexistent --shell /usr/sbin/nologin ngc
fi
id ngc
```

The acceptance fixture refuses an existing identity that is root, nut,
has the wrong primary group, a login shell or supplementary groups.
It verifies the real native program and template on a running systemd
manager with journald. Run the root test with the actual binary and unit
template as arguments, e.g.:

```sh
python3 tests/test_systemd.py build/nut-group-controller \
    packaging/systemd/nut-group-controller.service
```

For manual acceptance, copy the three input files into a root-owned
temporary directory first. The fixture creates a unique temporary unit
in /run/systemd/system, a unique private runtime tree under /run and
private data in /var/lib, and listens only
on an ephemeral loopback port. The active NUT installation is not queried
or modified. The normal unit first refuses missing state. The fixture then
explicitly enables initialisation in the temporary unit, checks the
unprivileged process, simulates group publication and NUT unavailability,
checks priorities and reader permissions, status read-only behaviour,
runtime directory creation and removal, root and ngc reader permissions,
mode separation in the kernel mount namespace, communication failure and
recovery status, then stops it, restores the normal unit and confirms
restart without replay. The 1.1 development fixtures passed 31 TEST and
36 LIVE checks on ngc-test-vm. Earlier development archives passed
packaged TLS/systemd acceptance and actual upgrade/reinstall.
The exact final 1.1 archive passed all 16 packaged TLS/systemd checks
and 13 installed upgrade/reinstall checks. The fixture removes its temporary unit
and files after stop; if its service cannot be confirmed stopped it
keeps the fixture and prints its path for inspection. The ngc system
account remains for future installation. No permanent service is enabled
or started and no actual shutdown command exists in this project.

The original Debian 1.1 package passed acceptance; the public
source snapshot does not distribute that archive. See
[PACKAGING.md](PACKAGING.md). The 1.0/1.0.1 and final 1.1
installation and lifecycle checks are documented in TESTING.md.
Do not confuse earlier development archives with the final release.
Deployment and LIVE migration remain separate steps.


## Explicit LIVE drop-in (documentation example)

[The example](../packaging/systemd/live.conf.example) changes only the
mode-specific command, description, writable paths and runtime directory. It is not in an
active systemd drop-in directory. Version 1.0 includes it only at
`/usr/share/doc/nut-group-controller/examples/live.conf.example`. All three list-valued directives (ExecStart, ReadWritePaths and
RuntimeDirectory) are reset first, so the TEST paths and runtime directory
are not writable in the LIVE service's mount namespace.
No automatic activation, initialisation or retry is added.
The optional third argument of `tests/test_systemd.py` tests this exact
example using only a temporary service and loopback mock (22 checks
passed for release 1.0 on ngc-test-vm, Stage 18 in
[TESTING.md](TESTING.md); 1.1 package/systemd acceptance also passed). See [LIVE.md](LIVE.md) for deployment constraints.
