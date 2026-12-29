# Testing

## Public test record

The historical VM name is anonymised as `ngc-test-vm` throughout
this repository. Privileged fixtures require a dedicated disposable
test VM with that hostname where applicable; this name is a safety
guard, not a requirement for installation or regular operation.
Never rename or repurpose an actual UPS server for these tests.
Replace example paths with your own reviewed test checkout paths.

The observations, counts and original archive digests below refer to
the historical private builds. Earlier source commit identifiers are
provided for provenance, but that private Git history is not included.
A public-source package rebuild requires its own acceptance.

## Stage 1: independent group evaluator

Build and run without root, NUT or internet access:

```sh
make test-group
```

`make test` runs all implemented offline suites. The executable contains no NUT
client code, file publication, shutdown commands or service startup.

Tests cover policy range and ordering, optional time/charge criteria,
threshold equality, skipped groups, all 255 group boundaries, missing
and malformed observations, conservative elapsed-time accounting,
recovery freeze, short interruption, exact 300-second reset, repeated
idle samples, clock regression and maximum monotonic timestamps.

## Initial development results

Local development sandbox (Debian GCC 14.2.0):

- Strict C17 build with configured warnings and `-Werror`: 62 passed,
  0 failed.
- AddressSanitizer and UndefinedBehaviorSanitizer build: 62 passed,
  0 failed, with leak detection disabled because LeakSanitizer could
  not operate under the sandbox's tracing restrictions. The evaluator
  uses no dynamic allocations.
- Acceptance on ngc-test-vm: 62 passed, 0 failed (reported by the maintainer).

No real NUT server, files belonging to a live controller, or actual
shutdown actions were used in these tests.

## Stage 2: configuration parser

```sh
make test-config
make test-group
```

Tests validate literal options, defaults, exact fixed-point charge,
optional rules, all 255 groups, overflow, unknown and duplicate
options, malformed byte strings, unsupported TLS, missing configuration,
failure preserving the previous output, and the shipped TEST example.
Both suites are offline; the config test reads only the repository's
example fixture.

Local development sandbox (Debian GCC 14.2.0): C17 strict warnings and
`-Werror`, 64 configuration tests and 62 group tests passed, zero
failed. AddressSanitizer and UndefinedBehaviorSanitizer: same counts
passed, with leak detection disabled owing to sandbox tracing
restrictions. Acceptance on ngc-test-vm: 64 configuration tests and 62 group tests passed,
zero failed (reported by the maintainer).

## Stage 3: persistent event record codec

```sh
make test-state
make test-config
make test-group
```

Tests cover canonical version-1 bytes, independent CRC32 reference
vectors, idle and active round trips, group-zero active events,
interrupted recovery, restarting at an earlier monotonic clock,
identity/policy mismatch, TEST/LIVE separation, invalid transitions,
length validation, single-bit corruption in every record byte and
malformed records with recomputed checksums.

Local development sandbox (Debian GCC 14.2.0): strict C17 warnings and
`-Werror`, 58 state, 64 config and 62 group tests passed, zero failed.
AddressSanitizer and UndefinedBehaviorSanitizer: same counts passed
with leak detection disabled for sandbox tracing restrictions.
Acceptance on ngc-test-vm: 58 state, 64 config and 62 group tests passed,
zero failed (reported by the maintainer).

These tests do not write persistent files or communicate with NUT.

## Stage 4: atomic state store

```sh
make test-state-store
make test-state
make test-config
make test-group
```

Tests use private temporary directories beneath the build directory.
They exercise real file locks, independent process exclusion,
initial-load and explicit-creation semantics, restart, atomic inode
replacement, permissions, symlink/FIFO/hard-link rejection, corrupt and
mismatched records, temporary-file recovery, and detection of replaced
lock and record inodes. Linker wrappers inject ENOSPC, EINTR, short writes,
file and directory fsync errors and rename failure. No production state,
NUT server or shutdown action is accessed. A directory fsync failure is
tested as a failed commit even when the new record is visible.

Local development sandbox (Debian GCC 14.2.0): strict C17 warnings and
`-Werror`, 37 state-store, 58 state, 64 config and 62 group tests passed
(221 total, zero failed). AddressSanitizer and UndefinedBehaviorSanitizer:
same counts passed, leak detection disabled owing to sandbox tracing
restrictions. Real power-loss durability is not simulated.
Acceptance on ngc-test-vm: all 221 tests passed, zero failed (reported
by the maintainer).

## Stage 5: read-only NUT reader

```sh
make test-nut
make test-nut-native
make test
```

The offline reader tests use a test-only libupsclient double with exact
request and connection-parameter assertions. They cover power status
ambiguity, charge precision, unavailable charge, invalid groups,
malformed or stale responses, child descriptor isolation, single
outstanding request, nonblocking polling, timeout, cancellation, reaping
and fresh observations after failure. The double is never linked to the
native test binary.

The native suite requires the libupsclient development headers/library,
pkg-config and Python 3. It automatically binds a local fixture to
127.0.0.1 on an ephemeral port, checks exact read-only requests, and tests
battery and mains snapshots, unsupported charge, invalid group, stale data
and a silent server. No existing NUT installation is modified or queried.
No root access is needed. Native acceptance must pass on ngc-test-vm before
this layer is considered accepted.

Local development sandbox: strict C17 warnings and `-Werror`,
35 reader tests and all 221 earlier tests passed (256 total, zero failed).
AddressSanitizer and UndefinedBehaviorSanitizer: same counts passed
with leak detection disabled owing to sandbox tracing restrictions.
The native fixture's C driver was compiled and Python syntax checked.
The real libupsclient development library is unavailable in this sandbox;
native build, linkage and loopback integration remain unverified here.
Acceptance on ngc-test-vm: all 256 offline tests and all six native NUT
integration tests passed, zero failed (reported by the maintainer).

## Stage 6: TEST file publisher

```sh
make test-publish
make test-publish-native
make test
```

Offline tests exercise the exact canonical definition, existing-target
validation, cooperative lock exclusion, expected-group checks, no-op,
atomic replacement, reader-group permissions, whole-second timestamp
advancement, explicit reset, nonzero decrease rejection, file replacement,
and injected ENOSPC, short writes, fsync, rename and timestamp failures.
A production-named sentinel must remain unchanged. The fixture exclusively
uses a TEST filename beneath a temporary build directory.

The separate native fixture requires installed dummy-ups, upsd, upsc
and Python 3. It refuses root and starts its own foreground driver and
server using temporary configuration, socket and PID directories and a
loopback-only port. It never uses systemctl or upsdrvctl. It checks the
initial group 0, then read-back after atomic replacements to 2, 5, 255 and
0 via upsc. It only terminates processes it started. It does not test final
deployment user/group separation or the actual production device.

Local development sandbox: strict C17 warnings and `-Werror`,
37 publisher tests and all 256 prior offline tests passed (293 total,
zero failed). AddressSanitizer and UndefinedBehaviorSanitizer: same counts
passed, with leak detection disabled owing to sandbox tracing restrictions.
The native helper compiled and Python syntax checked, but dummy-ups and
upsd are unavailable in the sandbox. Actual driver read-back acceptance
on ngc-test-vm remains pending.

On ngc-test-vm the 37 offline publisher tests passed. The first native
fixture attempt did not expose initial group 0; no group update was
attempted. The test did not capture useful daemon output. The fixture
now waits for the private driver socket before starting upsd, sets all
NUT config/socket/PID environment paths, explicitly enables foreground
debugging and reports process exit status, last client response and both
daemon logs on failure. Native acceptance remains pending; the publisher
implementation itself is unchanged.

The second ngc-test-vm attempt (Debian NUT 2.8.1) confirmed that dummy-ups
parsed group 0 and opened its private socket, but /usr/sbin/upsd exited
with status 1 and no output. Debian packages the real server at
/usr/lib/nut/upsd and exposes a MODE-checking system wrapper at
/usr/sbin/upsd. The fixture now prefers the real ELF daemon and rejects
shell wrappers, so it does not source /etc/nut/nut.conf. The isolated
driver also receives the current development user's group instead of the
built-in nut group. The daemon selection was checked locally with three
mocked cases (private binary, wrapper rejection, direct PATH binary),
and Python syntax passed. Real-driver acceptance on ngc-test-vm remains
pending; no production configuration or publisher code was changed.

The third native publisher attempt on ngc-test-vm passed all five checks
after selecting /usr/lib/nut/upsd: initial 0 and atomic updates to 2,
5, 255 and 0, each independently read through the real upsd. This
confirms dummy-once on Debian NUT 2.8.1 observes the replacement files.
No production service or device was changed (maintainer's report).

## Stage 7: integrated TEST controller core

```sh
make test-controller
make test
```

The tests feed parsed observations and deterministic monotonic times
through the joined controller with real temporary state and publisher
files. They cover explicit zero-state initialisation, time and charge
thresholds, missing charge, checkpoint-before-publication ordering,
old and matching advertised groups, exact 300-second stable mains reset,
interrupted recovery, restart, inconsistent records, clock regression,
read-back deadlines, storage fsync and publication failures. Wrappers
verify that the actual state-directory fsync succeeds before any file
publication rename. The fixture never contacts NUT or modifies a
production path. Full network/service scheduling is still separate.

Local development sandbox: strict C17 warnings and `-Werror`,
42 controller tests and all 293 earlier offline tests passed (335 total,
zero failed). AddressSanitizer and UndefinedBehaviorSanitizer:
same counts passed, leak detection disabled owing to sandbox tracing
restrictions. Acceptance on ngc-test-vm: all 335 offline tests passed,
zero failed (maintainer's report).

## Stage 8: foreground TEST runtime

```sh
make test-runtime
make test-runtime-native
make test
```

The offline runtime uses the fake libupsclient and real temporary TEST
files, the real monotonic clock and real child processes. It exercises
initialisation, scheduled observations, prompt read-back, stale group
rejection, sequential escalation, pending queries, query timeout and
recovery, cancellation/reaping, restart, and fail-closed reconciliation.
The native runtime fixture uses real libupsclient against an isolated
loopback server, checks all read-only commands, intentionally returns
one stale advertised group and verifies durable group 3 after two
separate publications. It shares no production files, service or UPS.
No root is required. Native target requires libupsclient-dev, pkg-config
and Python 3; it is separate from the offline suite.

Local strict C17 build with `-Werror`: 18 runtime tests and all 335
prior offline tests passed (353 total, zero failed). AddressSanitizer and
UndefinedBehaviorSanitizer passed the same 353 tests, with leak detection
disabled owing to sandbox tracing restrictions. Native C helper
compiled and Python syntax checked; real libupsclient is unavailable in
the sandbox. Acceptance on ngc-test-vm: all 353 offline tests and one
native runtime test passed, zero failed (maintainer's report). The native
fixture recorded two publications, one stale read-back, one final
confirmation, clean stop and durable state.

## Stage 9: command line and foreground TEST executable

```sh
make program
make test-cli
make test-cli-native
make test
```

Run as an ordinary user, not root. CLI fixtures create temporary private
paths under the user's home, rather than beneath potentially writable
checkout ancestry. Set NGC_TEST_TMPDIR to a suitable trusted absolute
parent if needed. Offline CLI tests link only the fake NUT library,
exercise argument and mode rejection, bounded read-only configuration
acquisition (unsafe modes/links/paths), explicit initialisation,
exclusive locks, SIGTERM, SIGINT, restart, and cancelling a deliberately
stalled fake NUT child. They never use the installed service or actual UPS.
The native fixture starts the actual executable and an isolated loopback
NUT server, checks two group publications with one deliberately stale
read-back, stops the process, and tests restart at group 3 without replay.
No production file or service is modified.

Local strict C17 build with `-Werror`: 39 CLI tests and all 353 prior
offline tests passed (392 total, zero failed). AddressSanitizer and
UndefinedBehaviorSanitizer also passed all 392, with leak detection
disabled owing to sandbox tracing restrictions. Native fixture Python
syntax checked, but real libupsclient is unavailable in the sandbox;
native executable linking and integration were subsequently verified on
ngc-test-vm: all 392 offline tests and one native CLI test passed. The native
CLI test confirmed two publications, stale read-back handling, clean stop
and restart at group 3 without replay (maintainer's report).

## Stage 10: diagnostic severity and warning throttling

```sh
make test-log
make test-cli
make test-cli-native
make test
```

The logger is tested with a deterministic monotonic clock and a capture
sink. Tests cover every configured level, exact repeat deadline,
independent warning categories, recovery, pending samples, backwards
clock, maximum timestamp, no repeated confirmation, reset to zero,
fixed-point debug output and bounded single-line diagnostics. Offline CLI
fixtures also verify that fake library stdout/stderr do not escape the
child, service prefix priority and configured ERROR filtering. Native
CLI fixture checks NOTICE prefixes and the absence of the repeated
library SSL initialisation message. No production NUT server is accessed.
Local strict C17 build with `-Werror`: 34 logger tests, 42 CLI tests and
353 previous non-CLI tests passed (429 total, zero failed). AddressSanitizer
and UndefinedBehaviorSanitizer also passed all 429 tests, with leak
detection disabled because of sandbox tracing restrictions. Native fixture
Python syntax checked; real libupsclient is unavailable in the sandbox.
Acceptance on ngc-test-vm: all 429 offline tests and one native CLI test
passed. NOTICE and INFO prefixes were present and the repeated SSL
initialisation output absent (maintainer's report). Actual systemd
journal integration is tested in the next stage.

## Stage 11: systemd TEST unit

```sh
make test-unit
make test
```

Fourteen offline checks validate the unit's TEST command, no initialisation
or restart, separated identity, protected paths, stop timeout, private
namespaces, capabilities and logging settings. All 443 offline tests
passed locally with the configured C17 warnings and -Werror. The root-only
fixture in `tests/test_systemd.py` is syntax checked; this sandbox has no
running systemd manager or usable systemd verification environment. Actual
unit verification, journal priority and credential acceptance were
subsequently confirmed on ngc-test-vm: all 443 offline tests and all 17 root
systemd tests passed, zero failed (maintainer's report). The temporary
unit and fixture were removed. Follow [SYSTEMD.md](SYSTEMD.md) for the isolated root
fixture. Do not run the root fixture on a deployed production server.

## Stage 12: Debian development package

```sh
make test-package-source
make test-package
make test
```

Seventeen offline package-source checks validate script syntax, no
start/enable/restart, no state or account deletion, identity and
path provisioning, TEST-only template, conffile, bilingual manual
sources and native-only build rules. The separate archive test checks
metadata, actual shared-library dependencies, ELF type, permissions,
conffile registration, TEST unit, no packaged state, documentation,
compressed English/German man pages and root-owned archive data.
Local strict C17 build with -Werror: all 443 previous offline checks
plus 17 new source checks passed (460 total, zero failed). A fake CLI
binary was deliberately presented to the package builder and refused
with exit status 1 before staging. Native libupsclient development
files are not available in the sandbox; the actual Debian archive
build and tests remain pending on ngc-test-vm. Installation and package
lifecycle acceptance are separate from archive inspection.

Acceptance on ngc-test-vm: all 37 package-source and archive checks passed.
The archive reported the expected native libc and libupsclient dependencies.
The build emitted a non-fatal dpkg-shlibdeps warning about analysing the
binary outside its package directory. The builder now stages the executable
under debian/nut-group-controller before analysing that exact file. The
additional offline check passed (18 package-source checks); dpkg's local
path helper also identified the expected package-relative binary path.
Rebuild and native package acceptance of this correction remain pending.

The corrected native package was rebuilt on ngc-test-vm without the
dpkg-shlibdeps warning: all 38 source and archive checks passed.
First installation of 1.0~dev1 also passed on ngc-test-vm: program reports
1.0-dev, default configuration is valid and TEST-only, configuration
is root:ngc 0640, state is ngc:ngc 0700, publication is ngc:nut
2750, and both English and German section-8 manuals resolve.
The unit validates and is inactive and disabled. No device file or
event record was created by installation (maintainer's report).

## Stage 13: installed controller and monitor integration

Run only on a development machine, with the installed NUT Group
Controller 1.0~dev1 (binary 1.0-dev), NUT Group Monitor 1.1.1,
Python 3, real NUT dummy-ups, upsd and upsc, and the dedicated
ngc, nut and ngm-verify identities. Both installed service units
must be inactive; the fixture refuses to stop or change them.

As root on the development machine, run a root-owned copy of
`tests/test_installed_integration.py`:

```sh
timeout --kill-after=45s 180s python3 /path/to/root-owned/test_installed_integration.py
```

The test creates a separate temporary directory under /var/lib,
an independent loopback NUT server on an ephemeral port, and two
real dummy-once devices with unique names. Both installed
executables run in TEST mode with their own temporary configuration
and state. The monitor has a single LOG action, no SHUTDOWN or SYNC.
The controller publishes only control.test.dev. The fixture checks
a time-based group increase at full battery, a charge-based increase,
the monitor's single action, durable restart protection, retention
during a short return of mains power, reset after a stable recovery,
and a new action in the next event. The recovery interval is
accelerated to 12 seconds only in this test, not the installed
300-second policy. Regular installed configuration and state are
compared before and after the test. The test stops only its own
processes and removes its fixture after clean termination; on a
controller/monitor cleanup failure it retains the fixture for
inspection. The isolated action messages remain in the journal.

Python syntax and non-root refusal checked locally. Installed integration
acceptance on ngc-test-vm: **23 passed, 0 failed** (maintainer's report,
2026-12-27). Both real driver sockets and the isolated upsd exposed the
initial zero; group 1 was raised on time at full charge, group 2 on charge,
and Monitor 1.1.1 logged exactly one action. Its durable latch survived
restart. A brief mains return did not reset the event; after a new stable
recovery interval, group zero was confirmed and the monitor durably
rearmed. A subsequent outage raised group 2 and produced exactly one new
TEST action. Both executables stopped cleanly, the regular configuration
and state stayed unchanged, and the isolated processes and fixture were
removed. No production code or package was changed for this test.
This is acceptance of the integrated TEST path, not of LIVE publication.

## Stage 14: explicit foreground LIVE implementation

```sh
make test-publish
make test-controller
make test-cli
make test
make test-cli-native
make test-cli-live-native
```

All commands are run as an ordinary development user. The LIVE tests
use only temporary fixture files, not a deployed control device or
production NUT server. The offline publisher checks mode-specific
basenames, missing-target refusal, write isolation, lock exclusion,
monotonic updates, reset and the appearance of an unexpected TEST
definition. Coordinator tests cover explicit bootstrap, initial
battery refusal, durable-before-publish ordering, stale/fresh
read-back, mode-bound restoration, restart, exact 300-second
recovery, storage and publication faults, and refusal to replay
ambiguous state. The offline CLI fixture checks mode and path
refusal, explicit LIVE bootstrap and clean lifecycle; its NUT
library double cannot open network connections.

The separate native LIVE CLI target uses the real libupsclient against
an isolated loopback mock server, with an explicit LIVE configuration,
private sibling directories and a temporary control.dev. It exercises
two group increases, stale read-back, restart without replay and clean
stop. No production paths, services or client actions are used.

Local strict C17 build with -Werror: 494 offline checks passed, zero
failed (45 publisher, 56 coordinator, 53 CLI). Python syntax checked.
Native libupsclient and the deployed NUT test environment are not
available locally. Acceptance on ngc-test-vm (maintainer's report,
2026-12-27): all 494 offline checks, all 5 native publisher checks,
and both native CLI targets passed, zero failed (501 checks total).
The LIVE CLI reached groups 2 and 3, confirmed both via the real NUT
client library, restored group 3 without publishing again, and stopped
cleanly. The endpoint was an isolated mock, not real dummy-ups.
The already installed 1.0~dev1 package is unchanged. No production
service activation or package installation is requested in this stage.

## Stage 15: isolated LIVE publisher with real NUT and TEST monitor

Use the development build of the controller from Stage 14 and the
installed Monitor 1.1.1. On ngc-test-vm both regular services must be
inactive. As root copy the test script and the development executable
to a private root-owned directory beneath /usr/local, with ancestors
not writable by group/other. The directory must be traversable by ngc
(0755), the executable root-owned 0755. The script checks the binary
and refuses symlinked or untrusted paths.

```sh
timeout --kill-after=45s 180s python3 /path/to/test_installed_integration.py \
    --live-controller /path/to/root-owned/nut-group-controller
```

The test uses the same isolated real upsd and two dummy-once devices as
Stage 13, with temporary sibling live/state and live/publish directories,
an explicitly selected LIVE controller and a separate TEST monitor with
LOG as its only action. No production NUT endpoint is contacted and no
shutdown is executed. The regular installed configuration and state are
compared at the end. In addition to the Stage 13 event lifecycle, the
test checks ownership of control.dev, restarts the controller at group
2 without reinitialisation, verifies the unchanged inode/content and
absence of replay, and checks that separate TEST state and publication
sentinels were not touched. The recovery interval is 12 seconds only
in the isolated fixture; the installed 300-second setting is unchanged.
The no-argument test retains its original installed TEST mode.

Python syntax and non-root refusal checked locally. Stage 15 acceptance
on ngc-test-vm (maintainer's report, 2026-12-27): **28 passed, 0 failed**.
The real isolated NUT instance published groups 0, 1, 2, 0 and 2 as
expected, Monitor 1.1.1 logged exactly one action for each event, and
both controller and monitor restarted at active group 2 without replay.
The control.dev ownership and unchanged inode at restart were checked.
A short mains return froze the event; stable recovery confirmed zero
and allowed a new event. Separate TEST sentinels, regular configuration
and installed state were unchanged. All fixture processes stopped and
were removed. No production NUT endpoint or real shutdown was used.

## Stage 16: Debian 1.0~dev2 package

```sh
make test
make test-package
dpkg-deb --info dist/nut-group-controller_1.0~dev2_$(dpkg --print-architecture).deb
```

The development package now contains the explicit LIVE-capable binary and
provisions a second, separate LIVE directory tree. Existing directory
ownership and mode are validated, not repaired. Neither TEST nor LIVE
control definitions, state records or locks are packaged or initialised.
The registered conffile, TEST unit and its restricted writable paths
remain unchanged. The package does not start, enable or activate LIVE.
Both manuals describe the separated layouts; the LIVE acceptance guide
is included.

Local tests: 497 offline checks passed, including 21 package-source checks.
The native archive inspection now additionally checks explicit mode support
in the packaged executable and both provisioned layouts in the archived
postinst. Native archive acceptance on ngc-test-vm (maintainer's report, 2026-12-27):
all 43 package-source and archive checks passed. The native amd64 package
was built without dependency-analysis warnings, contains the two explicit
start modes, TEST-only unit, both manuals and LIVE guide. Reported archive
SHA256: 7e237801d740ea3cb9d858abf39d797bd97f3fa83b2773d1544a33c502fbd547.
The 1.0~dev1 installed package is unchanged; lifecycle acceptance follows.

## Stage 17: real package upgrade, remove and reinstall on ngc-test-vm

Use only the dedicated development VM ngc-test-vm, with 1.0~dev1 installed,
both controller and monitor services inactive, controller disabled, no
unit drop-ins and the installed TEST state and publication directories
empty. Refuses any existing LIVE directory or prior event. Run a root-owned
copy of `tests/test_package_lifecycle.py` with a canonical root-owned
mode 0640 dev2 package and its expected SHA256:

```sh
timeout --kill-after=45s 240s python3 /path/to/test_package_lifecycle.py /path/to/nut-group-controller_1.0~dev2_amd64.deb EXPECTED_SHA256
```

This changes the installed package on ngc-test-vm (upgrade, ordinary remove,
reinstall; no purge). A temporary loopback NUT fixture supplies only
read responses. A temporary configuration uses the actual installed TEST
directories, creates a durable active group-2 event with the installed
dev1 executable, freezes it with an uncertain power observation, and
starts the actual TEST systemd unit with a fixture-only runtime override.
The upgrade must stop the running unit and preserve all existing TEST
record/lock/definition inodes and contents, conffile contents/ownership,
and provision empty LIVE directories.

Then the new executable creates an isolated LIVE event using its separate
installed directories. Ordinary removal of the running TEST service and
reinstallation must preserve both real event domains and the conffile;
the two modes must restore their groups without replay. The mock returns
stable mains to complete both resets before the fixture stops both
controllers, removes the runtime override and deletes only the synthetic
state/definition/lock files it created in the initially empty directories.
The accelerated 12-second recovery applies only to temporary fixture
configuration. On failure it retains fixture state and configuration for
inspection and attempts to stop only its own service/processes. The
regular conffile, monitor and production NUT endpoint are not changed.
The intended final package is dev2, inactive and disabled, with empty
TEST and LIVE directories.

Python syntax and non-root refusal checked locally. Real package lifecycle
acceptance on ngc-test-vm (maintainer's report, 2026-12-27): **28 passed,
0 failed**. Upgrade stopped the running TEST unit, preserved its active
record, definition, locks and conffile, and provisioned empty LIVE paths.
Removal and reinstallation preserved both active event domains. Both
controllers reconciled group 2 without replay, reset after stable mains,
and stopped cleanly. The fixture was removed; dev2 is installed with the
service inactive and disabled. No production NUT endpoint was used.


## Stage 18: explicit LIVE systemd activation

The source-only example `packaging/systemd/live.conf.example` replaces
both ExecStart and ReadWritePaths of the shipped TEST unit, without
changing its identity, sandbox, stop behaviour or restart policy.
It is not installed or activated by the dev2 package. Ordinary tests
check the base unit and the exact drop-in directives (18 checks).
All 501 offline checks passed locally; Python syntax checked. On ngc-test-vm
(maintainer's report, 2026-12-28), all 18 static unit checks and all
22 LIVE systemd checks passed. The kernel mount namespace permitted
writes only in LIVE paths; TEST state and definition were unchanged.
The temporary service restored group 2 without a second publication,
logged failures and recovery at the expected priorities and stopped
cleanly. The temporary unit and fixture were removed.

Run the root-owned fixture with the installed dev2 binary, installed
base unit and a root-owned copy of the example:

```sh
timeout --kill-after=35s 120s python3 /path/to/test_systemd.py \
    /usr/sbin/nut-group-controller \
    /usr/lib/systemd/system/nut-group-controller.service \
    /path/to/live.conf.example
```

Both regular services must remain stopped. The fixture creates a unique
runtime unit and separate temporary TEST/LIVE paths; it talks only to
an ephemeral loopback mock NUT server. It first verifies that the
unchanged TEST unit rejects a LIVE configuration, then adds a temporary
LIVE drop-in and checks the effective command and write allowlist. It
checks missing-state refusal, explicit fixture-only initialisation,
actual process credentials and mount-namespace read-only restrictions,
publication, journal priorities, controlled stop and restart without
replay, and unchanged TEST sentinels. It removes its temporary unit,
drop-in and directories after stopping. Without the third argument the
original TEST fixture remains available. No regular unit or real NUT
server configuration is changed.

## Stage 19: version 1.0 release candidate package

Feature freeze: 2026-12-28. The accepted event, storage, publication
and service logic remains unchanged. This stage updates the program
and package version, both manuals, release documentation and packages
the previously accepted LIVE drop-in as an inactive example. The
package archive checks require the release version, the exact example
and absence of any active drop-in. Local static checks passed: 22
package-source checks and 18 unit checks; Python syntax checked.

Release build acceptance on ngc-test-vm (maintainer's report, 2026-12-28,
source commit 404b26a43f3fc2ef2909622dcd5cc816e2ecc6b2): 502 offline
checks, 14 native checks and 46 package-source/archive checks passed,
zero failed. The 22 package-source checks are included in both the
offline and package suites. The native amd64 package is version 1.0,
reports program version 1.0, includes the English and German manuals,
and has the reviewed LIVE example only in its documentation directory.
Reported SHA256:
`d079a172e5ee4b7631265b70a7bd0d9af7ba2f8066955e31028c9c1fa1315029`.

## Stage 20: final installed release acceptance

Upgrade the existing stopped, disabled dev2 package on ngc-test-vm with
the exact accepted 1.0 archive after checking its SHA256. Compare the
regular configuration and state, verify both manuals, and repeat the
isolated integration/systemd acceptance with the installed release
binary. The integration script now requires version 1.0; earlier
historical stages used the script at their own revisions. Only isolated
loopback NUT fixtures and temporary service units may be used. The
regular controller and monitor must remain inactive. No production
migration, package rebuild or tag before final acceptance.


Final acceptance on ngc-test-vm (maintainer's report, 2026-12-28): upgrade
from 1.0~dev2 to 1.0 using the accepted archive SHA256 succeeded. The
controller and monitor conffiles and actions were unchanged, the regular
controller state directories remained empty, both manuals were found,
the installed unit validated, and the controller was inactive and disabled.
The installed executable reported 1.0; configuration remained TEST with
300-second recovery. No real NUT device was changed by the installation.

| Installed-release suite | Passed | Failed |
| --- | ---: | ---: |
| TEST controller and TEST monitor, real isolated NUT | 23 | 0 |
| LIVE controller and TEST monitor, real isolated NUT | 28 | 0 |
| TEST systemd fixture | 17 | 0 |
| LIVE systemd fixture with the installed example | 22 | 0 |
| Total | 90 | 0 |

Both integration fixtures verified time/charge escalation, frozen short
mains recovery, reset after stable mains, replay protection and a new
event. The LIVE fixture preserved its TEST sentinel. Both systemd
fixtures confirmed the unprivileged identity, durable state, journal
priorities, clean stops and restart without duplicate publication; the
LIVE fixture also verified the kernel mount namespace and explicit
mode override. All temporary units, NUT processes and fixtures were
removed. Regular controller and monitor services remained inactive;
the controller remained disabled. No actual host shutdown was requested.

Version 1.0 is technically accepted. The package checksum recorded in
Stage 19 identifies the tested binary archive; the acceptance-only
repository documentation changes do not replace that archive. The
site-specific deployment and migration on the real UPS server remain
separate and have not yet been performed.

## Stage 21: 1.0.1 OFF status compatibility

Reported on the intended NUT server: Zinto D 800R with optiups reports
OB OFF during battery operation. Add explicit IGNORE_OFF_STATUS=YES;
default NO retains the 1.0 classifier and v1 record. The opted-in
record uses wire version 2 to prevent switching policy on an existing
event. Test configuration validation, strict/opt-in token treatment,
independent NUT query propagation, time and charge escalation, full
recovery delay and cross-policy state rejection. Real libupsclient
fixture tests include OB OFF, OB LB OFF and OL OFF. The native CLI
compatibility target tests both modes, group escalation, restart with
record v2 and refusal of a changed setting even with --initialise.
Local offline suite: 523 checks passed with compiler warnings treated
as errors. No production NUT
changes or device commands are requested.

Native acceptance on ngc-test-vm (maintainer's report, 2026-12-28): 523
offline tests and 15 native checks passed, zero failed (11 NUT reader
checks and four CLI fixtures). Both modes confirmed groups 2 and 3
using OB OFF and restarted without repeat publication. The changed
OFF setting was refused even with --initialise. Subsequent build and
installed acceptance are recorded below.

The installed integration fixture additionally accepts `--ignore-off`
after the existing arguments. With that option the real isolated
physical dummy-ups advertises OB OFF while on battery and OL on mains,
matching the reported Zinto behaviour. It verifies the raw upsd
status, the v2 record and warning, and recovery followed by a new
v2 event, with Monitor 1.1.1 in TEST. No real UPS is used.

### Package and installed integration acceptance

Maintainer's report, ngc-test-vm, 2026-12-28. Source commit
`83c1e83d684415852869f1858ca7e63ccc3afed8`.
The native publisher (5 checks), native runtime (1 check) and package
source/archive suite (46 checks) passed, zero failed. The tested
`nut-group-controller_1.0.1_amd64.deb` archive has SHA256:

`af4b4fff4bb77bd26b3df1b4c44fd9a53be2eaf9b9b7c5063f7509be012a27b2`.

Upgrade from 1.0 succeeded. dpkg updated the unmodified controller
conffile to include the new comment and IGNORE_OFF_STATUS=NO; this
caused the initial blanket checksum comparison to fail as expected for
a changed shipped template, not an installation failure. The monitor
configuration and actions retained their checksums. Follow-up checks
confirmed version 1.0.1, valid TEST configuration with strict OFF
handling, both manuals, valid systemd unit, inactive/disabled controller
and empty regular controller state directories.

| Installed integration (Monitor 1.1.1 in TEST) | Passed | Failed |
| --- | ---: | ---: |
| TEST controller, strict | 23 | 0 |
| LIVE controller, strict | 28 | 0 |
| TEST controller, OB OFF opt-in | 26 | 0 |
| LIVE controller, OB OFF opt-in | 31 | 0 |
| Total | 108 | 0 |

All four fixtures used real isolated dummy-ups and upsd. Both opt-in
fixtures verified the exact OB OFF tokens, warning and v2 record,
time/charge escalation, frozen short mains recovery, reset and a
subsequent v2 event. The LIVE opt-in fixture also restored the active
group without repeated publication. Each fixture preserved the installed
configuration and regular state, stopped cleanly and removed its
temporary NUT processes and directories. No real UPS or LIVE monitor
was used.

### Final installed systemd regression and release acceptance

Maintainer's report, ngc-test-vm, 2026-12-28: the installed 1.0.1 binary,
installed service unit and packaged inactive LIVE drop-in passed:

| Systemd fixture | Passed | Failed |
| --- | ---: | ---: |
| TEST | 17 | 0 |
| LIVE | 22 | 0 |
| Total | 39 | 0 |

Both fixtures confirmed missing-state refusal, unprivileged process
identity, durable state, reader-only NUT permissions, publication,
journal severity, controlled stop and restart without replay. The LIVE
fixture also verified explicit mode selection, kernel mount-namespace
isolation and unchanged TEST state. Temporary units and fixtures were
removed. The regular controller was inactive and disabled at completion.

Version 1.0.1 is technically accepted: 523 offline checks, 21 native
checks, 46 package-source/archive checks, 108 installed integration
checks and 39 installed systemd checks passed with zero failures in
the completed suites. Package-source checks overlap with the offline
suite; these counts describe suite results, not distinct test cases.
The tested archive and its SHA256 above remain authoritative; subsequent
documentation-only commits do not replace that archive. The actual
UPS server migration, emergency policy and site-specific thresholds
remain separate; no real UPS deployment is claimed.

## Stage 22: real UPS field observation (1.0.1, TEST only)

Maintainer's report, 28 December 2026, following the 1.0.1 release.
Installed the accepted amd64 archive on the real NUT server with
NUT 2.8.1 and an ONLINE Zinto D 800R (optiups, RS-232). The new
controller ran as ngc under the packaged TEST unit with a separate
control-test dummy-once device. The existing timer-driven control
device remained independent. IGNORE_OFF_STATUS=YES, polling interval
5 s, reset delay 300 s. TEST groups: 900/75, 960/72, 1200/70,
1500/68, 1620/65, 1800/60 (seconds / reported charge percent).
These are observation thresholds, not an accepted production policy.

| Local time (CET) | Observed event |
| --- | --- |
| 11:10:23 | Service startup, mains, reconciled group 0 |
| 11:13:39 | First battery observation |
| 11:13:44 / 11:13:49 | Published / confirmed group 1 |
| 11:13:49 / 11:13:54 | Published / confirmed group 2 |
| 11:18:04 | Mains observed; group 2 retained |
| 11:20:09 | Battery observed again; no reset |
| 11:32:55 / 11:33:00 | Published / confirmed group 3 |
| 11:34:21 | Mains observed |
| 11:39:21 / 11:39:26 | Published / confirmed group 0 |

The first recovery lasted 125 seconds, less than the configured
300-second delay. The new controller retained group 2 while the old
controller reset its group. The second recovery published group zero
exactly 300 seconds after the recorded mains observation and confirmed
it five seconds later. The final observed state was OL with both
control devices at zero (11:40:01).

The screenshots show real OB OFF, charge 71.2% at 24.5 V during the
initial battery transition and 78.8% at 24.9 V later while still
on battery. Escalation stayed monotonic despite the rising charge
estimate. Group 3 was published before 1200 seconds of approximately
observed cumulative battery operation, consistent with a charge
threshold crossing; the individual triggering sample was not logged.
The optiups voltage-derived charge estimate is not a direct capacity
measurement. The observation motivates the roadmap proposal for
charge-threshold confirmation and a read-only status command.

This field observation confirms real-device OFF compatibility,
group publication/read-back, retention across short recovery and
delayed reset. It does not establish a safe production charge policy,
remaining battery runtime, a full real-load shutdown sequence or
emergency shutdown behaviour. The controller remained TEST-only;
no actual client shutdown was tested. No production LIVE activation
or change to the 1.0.1 release archive is claimed.

## Stage 23: version 1.1 development — status projection

The first 1.1 module is a pure projection of the group evaluator for
read-only inspection. Run `make test-status-view` (also in `make test`).
It verifies unknown startup, independent sparse time/charge criteria,
active event at group zero, skipped groups, observed counters without
extrapolation, exact freshness boundary, stale and unknown
observations, interrupted recovery, restored history, full reset,
blocked state, reversed clock and invalid arguments. It does not open
files, query NUT or modify the evaluator. No actual status CLI is
exposed yet and no change is made to the deployed 1.0.1 service.

Local offline run: 19 new checks and all 523 existing checks passed
(542 total), no failures. The new status module and tests compiled
with warnings treated as errors. Maintainer's ngc-test-vm report for commit `77689ff`: all 19 projection
checks and all 542 checks in the complete offline suite passed.
Remaining-runtime criteria are reserved for 1.2.


## Stage 24: version 1.1 development — runtime status capture

The runtime retains the most recent completed NUT attempt and its
monotonic completion timestamp separately from evaluator observations.
`ngc_runtime_inspect` reads the live in-memory runtime without querying
NUT, acquiring locks, extending counters or writing records. It
distinguishes candidate, publisher, observed server and confirmed
groups. Startup, stale samples, pending queries and publication,
timeouts, stop, restored history and reconciliation failures are
covered by 13 added checks in `make test-runtime`.

Local regression: runtime 31 passed, complete offline suite 555 passed,
zero failed; rebuilt changed objects with warnings treated as errors.
Maintainer's ngc-test-vm report for commit `600ec86`: runtime 31 and
complete offline suite 555 passed, zero failed. Native regression
remains pending. This layer is not
a status command or an installed telemetry mechanism. No service,
package version, persistent record or NUT wire format changes.


## Stage 25: version 1.1 development — diagnostic rendering

`make test-status-format` (included in `make test`) validates the
bounded, side-effect-free human-readable status formatter. It handles
startup, both modes, separate group roles, stale/unavailable samples,
fixed-point charge, attempts and time counters, independent next
criteria, pending read-back, recovery, timeout and error, blocked
operation, maximum duration, invalid arguments and short output
buffers. Configured transport is explicitly separate from observed
transport, which is not yet measured. The formatter uses the existing
fault descriptions. It does not retrieve the status or modify the
controller.

Local offline regression: 17 new formatter checks and 572 total
checks passed, zero failed. The formatter was compiled with warnings
treated as errors. Maintainer's ngc-test-vm report for commit `720c2ed`:
17 formatter checks and all 572 offline checks passed, zero failed.
The standalone status command, runtime snapshot publication and
package integration are not implemented in this stage.


## Stage 26: version 1.1 development — ephemeral status snapshot

`make test-status-record` (20 checks) verifies canonical diagnostic
encoding, exact policy and relevant polling identity, process metadata,
read-time age adjustment without crediting battery or mains time, exact
freshness bounds, expired/future data, corruption detection across every
byte, wrong mode or configuration, absent state, pending read-back,
blocked state and invalid arguments. Diagnostic identity and snapshot
records cannot be restored as durable controller state. The runtime
fixture also encodes actual observed states and adds one explicit
blocked-state encoding check (32 runtime checks in total).

`make test-status-file` (15 checks) verifies missing data, directory
permissions, atomic replacement and complete old/new reader data,
private ownership and size, stale data and mode mismatch, refusal of
occupied temp paths, unsafe modes, hard links, symlinks and FIFOs,
truncated data recovery and repeated non-mutating reads. The fixture
uses a temporary dedicated directory, not /run or the real controller
state/publication directories.

Local offline regression: 608 passed, zero failed; new and rebuilt
objects used warnings-as-errors. The 61 existing durable-state tests
passed after factoring common byte and CRC helpers; the persistent
state format is unchanged. Maintainer's ngc-test-vm report for commit `347ca57`: all 608 offline
checks passed, zero failed. Native regression remains pending.
The snapshot file adapter isn't yet called by the
running service; process-instance validation and public status CLI,
systemd RuntimeDirectory integration and installed acceptance remain
open. No change to a real UPS installation is claimed.


## Stage 27: version 1.1 development — foreground status CLI

`--status` is implemented in the development executable, now reporting
1.1-dev. Foreground TEST and LIVE runs can optionally publish a bounded
diagnostic snapshot to a private matching `--status-dir`, separate
from state and publication. Status reads require the exact configuration
identity, private directory and file, fresh capture, and matching live
PID, process start ticks, owner/group and executable inode. The CLI
does not acquire event locks or contact NUT. Repeated reads don't alter
event data. Snapshot write failures report a warning and are retried
without changing controller decisions. A stopped process or expired
snapshot is not reported as running. Native NUT deadline and runtime
clock helpers now share the same monotonic conversion.

Local offline regression: CLI 70 passed (17 added), 625 in total,
zero failed. New and rebuilt objects used warnings-as-errors. The
new tests exercise actual foreground processes with fake NUT, both
modes, rejected CLI arguments, missing/corrupt/expired snapshots,
config mismatch, valid-CRC wrong PID/start time, unchanged durable
files, status write failure/recovery and stopped-process rejection.
Both manuals describe the development CLI. Native CLI fixtures now
also check the active confirmed group and refusal after stop, in both
modes with and without OFF compatibility. Maintainer's ngc-test-vm report for commit `d4dbc69`: all 625 offline
checks passed; native NUT 11, runtime 1, TEST/LIVE CLI 2 and
TEST/LIVE OFF-compatibility CLI 2 passed (16 native checks, zero failures).
All four native CLI fixtures passed active/stopped read-only status.
The binary reported 1.1-dev.

The shipped systemd unit is still unchanged; its private runtime
directory and status option are the next deployment-adapter step.
The development package default is 1.1~dev1 and the builder refuses
release-version labels for this development binary. No development
archive has been accepted or installed; prior release acceptance
remains historical and unchanged.


## Stage 28: version 1.1 development — systemd status lifecycle

The TEST service explicitly selects /run/nut-group-controller-test and
RuntimeDirectoryMode=0700, RuntimeDirectoryPreserve=no. The LIVE drop-in
resets RuntimeDirectory to the separate LIVE directory. Both manuals,
README and deployment documentation describe the mode-specific volatile
status paths. No daemon is started by any build or package script.

Local offline regression: 20 unit checks, 23 package-source checks,
628 total checks, zero failed. The three added checks cover the
mode-specific runtime-directory directives and package source. The root
fixture has been extended with 13 additional checks per mode:
expected 30 TEST and 35 LIVE. It substitutes unique /run fixture
paths, verifies systemd lifecycle and actual namespace isolation, root
and service-user status, NUT communication failure/recovery, idle
read-only behaviour, and preserves a sentinel for the other mode.
The fixture is syntax-checked but requires a running systemd manager
and native executable on ngc-test-vm. The development archive inspection
also verifies status directory provisioning only on service start.
No real systemd or archive acceptance is yet claimed.

### ngc-test-vm first systemd run (28 December 2026)

The development package passed all 48 archive checks; the first real TEST
systemd fixture passed 12 checks, including bootstrap, private runtime
ownership, read-only status queries and NUT-user access denial. It stopped
at the mount namespace assertion (12 passed, 1 failed, temporary fixture
removed). This is not systemd acceptance. LIVE was not reached.

The fixture now uses separate, unique top-level parents under /run for
TEST and LIVE instead of a common temporary parent, preserving each
required mode-specific leaf name. The deployed service/drop-in and C
implementation are unchanged. The kernel read-only assertion is retained;
the fixture prints the flags for both paths and their relevant mountinfo
entries on failure. Both modes must be rerun on ngc-test-vm to determine
whether the failure is resolved. No production service or state is changed.

### ngc-test-vm second systemd run (28 December 2026)

The distinct temporary runtime parents alone did not resolve the kernel
assertion (12 passed, 1 failed, temporary fixture removed). Mountinfo
showed / mounted read-only, /run mounted rw and the selected TEST leaf
mounted rw. Both TEST and LIVE status paths were writable in the TEST
service's mount namespace. This confirmed a real isolation gap in the
unit, not a false assertion or a controller algorithm error.

The base unit now explicitly specifies ReadOnlyPaths=/run and allows
only the selected runtime leaf in ReadWritePaths alongside its state
and publication paths. The LIVE drop-in clears and replaces the entire
write allow-list, while preserving the inherited /run protection.
RuntimeDirectory still handles creation and removal. The kernel test
now also requires the /run mount itself to be read-only; diagnostics
are retained. The effective unit properties are checked in both modes.
Source and archive tests verify the additional directives and archived
unit contents. Offline regression: 630 passed, 0 failed (21 unit and
24 package-source checks); real systemd TEST (31 expected) and LIVE
(36 expected) and the rebuilt package (50 expected) still require
acceptance on ngc-test-vm. The earlier 48 archive checks passed before
this unit change. No C code or installed release is changed.

### ngc-test-vm third systemd run (28 December 2026)

The hardened development unit passed all 31 real TEST systemd checks.
The kernel confirmed /run was ro, the selected TEST leaf rw, and the
other LIVE leaf ro. Status, communication failure and recovery, durable
state, restart, non-republication and runtime cleanup all passed.
The rebuilt development package passed all 50 archive checks, and
the offline regression passed all 630 checks on ngc-test-vm.

The LIVE fixture stopped at its initial negative startup check
(1 passed, 1 failed, temporary fixture removed). The normal TEST unit
correctly refused a valid LIVE configuration: its TEST status-directory
argument is incompatible with MODE=LIVE, so argument validation returns
2 (INVALIDARGUMENT) before run(), as documented by both manuals.
The fixture still expected exit 1, which remains correct for a mode
mismatch in a foreground command without a status-directory argument.
This was an outdated test expectation, not a bypass of the mode guard.

The updated fixture requires exactly exit 2 and the invalid-arguments
diagnostic, no NUT connection, no new state or publication files,
unchanged TEST and LIVE definitions and no LIVE runtime directory
created. It still checks cleanup of the refused TEST runtime directory
before activating the isolated LIVE drop-in. Two symmetric offline CLI
regressions check exact exit 2 for the respective systemd-style command
with mismatched configuration and status path, with no side effects.
No binary, unit, package contents or production configuration changes.
Real LIVE acceptance (36 checks expected) remains outstanding.
Local regression after the test correction: 632 passed, 0 failed
(including 72 CLI checks). The updated fixture is syntax-checked only.

### ngc-test-vm fourth systemd run (28 December 2026)

Both new CLI regressions passed on ngc-test-vm (72/72). The LIVE fixture
passed the guarded TEST refusal and the LIVE command/write-path
replacement, then stopped at the effective runtime-directory check
(3 passed, 1 failed, temporary fixture removed). No LIVE process started.

Source inspection of systemd v257 identified the reset side effect:
config_parse_exec_directories() in src/core/load-fragment.c calls
exec_directory_done() on an empty assignment, and the latter sets
the directory mode back to 0755 (src/core/execute.c, lines 2729–2741).
Consequently inheriting the base unit's RuntimeDirectoryMode is not
sufficient. The LIVE drop-in explicitly reapplies 0700 and preserve=no
after clearing and selecting the LIVE runtime directory. The test
prints the actual effective RuntimeDirectory, mode and preserve value
before the unchanged assertion. Static unit and package checks
require the directives in this order; the archive test compares the
packaged example with the reviewed source. The root fixture must
still confirm mode and kernel isolation in LIVE. The development
package must be rebuilt because its documented drop-in has changed.
No C implementation or installed release is changed.
Local offline regression after the correction: 633 passed, 0 failed
(including 22 unit checks). Expected archive count remains 50.

### ngc-test-vm status component acceptance (28 December 2026)

At develop commit 693b7007a3d50751deec7c8b2a8c102ff6287df6 the
offline regression passed 633 checks and the rebuilt development
archive passed 50 checks. The real LIVE systemd fixture passed all
36 checks, including effective RuntimeDirectoryMode=0700 and
RuntimeDirectoryPreserve=no. Kernel flags: /run ro, selected LIVE
status leaf rw, TEST status leaf ro. LIVE state/publication writes,
TEST isolation, group-2 confirmation, communications failure/recovery,
private ownership, restart without replay and cleanup all passed.
The corresponding TEST fixture passed 31 checks before the LIVE-only
drop-in correction; the base TEST unit was unchanged. This accepts the
isolated status component and source deployment adapter, not the
complete 1.1 release or an installed/production 1.1 service.
The remaining roadmap work and authenticated TLS are separate.

## Stage 29: native NSS transport contract (1.1 development)

ngc-test-vm reported NUT 2.8.1-5+deb13u1, libupsclient pkg-config version
2.8.1 and direct ELF dependencies libnss3.so and libssl3.so (NSS,
not OpenSSL). The development library and native upsd are present;
certutil is missing. Install the Debian libnss3-tools package on
ngc-test-vm only to prepare isolated test certificates. No new runtime
package dependency or production configuration change is made.

As the ordinary dev user, run:

```sh
make test-tls-native
```

The test-only C probe uses upscli_init, upscli_tryconnect, upscli_ssl
and upscli_get from the installed library, requests TLS and certificate
verification together, and checks all three read-only UPS variables.
The Python fixture reuses native daemon discovery; it starts only
temporary dummy-ups and real upsd processes on unique loopback ports,
with an ephemeral NSS server DB, a public CA-only trust DB and an
empty trust DB. It generates a valid localhost certificate, a
wrong-name certificate signed by the same CA, and an expired
certificate. It verifies the certificate-generation preconditions,
reads native upsd debug command tracing (requires positive GET
and STARTTLS evidence), and requires that strict failure cases
have no GET commands. It also checks intentional PLAIN, a fresh
strict connection and an interrupted handshake (small loopback
disconnect fixture, not a TLS implementation). No global NUT
configuration, systemd services, trust databases or event state
are used or changed. All test certificates and fixture processes
are temporary; no real keys or credentials are required.

Expected native summary: 9 passed, 0 failed. Certificate creation
(including the expiry precondition) was exercised locally using
certutil, Python syntax checked, and the C probe syntax checked
against the reviewed API declarations. The 633 offline regression
checks still pass. The local workspace has no native libupsclient
or upsd, so the real TLS contract is not yet accepted. The controller
continues to reject TLS_REQUIRED until the native contract is proven.

First native build on ngc-test-vm stopped at the Debian 2.8.1 upsclient.h
header: it uses ssize_t without declaring the type itself. The test
probe now explicitly includes sys/types.h before upsclient.h, as
required for the POSIX type. A local syntax surrogate includes the
same dependency and compiles; the real TLS fixture did not run yet.
The controller's existing query worker is unaffected.

The next ngc-test-vm run compiled and linked the probe without warnings.
Certificate preparation, mandatory TLS refusal against a PLAIN server
and intentional PLAIN access passed (3 passed, 1 failed thereafter).
The second isolated upsd exited before listening for queries because
its preflight stat treated the sql: prefix in CERTPATH as part of the
filesystem path. The fixture now supplies the absolute bare server DB
directory, with NSS_DEFAULT_DB_TYPE=sql in its private process
environment. The direct client API keeps the explicit sql: trust DB
specifier. Local certutil verified opening the prepared DB through
the bare path with that setting. Native TLS acceptance still awaits
the rerun; no installed configuration or controller code changes.

The ngc-test-vm run at dded1e8 completed the native NSS contract:
9 passed, 0 failed. Both trusted encrypted sessions succeeded;
no STARTTLS support, untrusted issuer, wrong hostname, expired
certificate and interrupted handshake were refused before UPS
queries. Intentional PLAIN remained available.

## Stage 30: shared native connection adapter (1.1 development)

The controller's isolated PLAIN query worker and the strict native
TLS probe now share src/nut_transport.c. The adapter owns native
library initialisation, connection flags, actual encryption checks,
disconnect and cleanup. It issues no UPS commands; the existing
query and parsing code is unchanged. There is no downgrade or retry
path. The strict branch is used only by the acceptance probe until
backend capability, trust configuration, state identity and status
integration are reviewed. TLS_REQUIRED remains rejected by the
controller configuration.

Local offline regression: 634 passed, 0 failed, including refusal of
an unexpected encrypted connection for explicit PLAIN. The local
workspace lacks native libupsclient and upsd. Run as dev on ngc-test-vm:

```sh
make test
make test-tls-native
make test-nut-native
make test-runtime-native
make
```

The native TLS suite must still pass all nine checks with the shared
adapter; native PLAIN query and runtime fixtures must also pass.
No installed or production service is modified by this stage.

ngc-test-vm accepted the shared transport adapter at 1768747:
634 offline checks, native TLS 9, native NUT 11, native runtime 1;
0 failures. The native executable built without compiler warnings.

## Stage 31: native backend guard and read-only trust DB (1.1 development)

Strict transport now requires both the reviewed build metadata (NUT
2.8.1, NSS link flags) and the loaded library's NSS dependency scope.
An unsupported/unknown backend refuses strict operation before
upscli_init or connection; explicit PLAIN is independent of this
guard. The native probe checks the same capability function. This is
a conservative guard, not authentication or a runtime version check.
The actual trusted and negative native certificate tests remain
required. Do not infer native qualification from a build flag alone.

The TLS fixture makes client trust and empty databases read-only
(directory 0500, regular files 0400) as the ordinary development
user, and checks their content hashes, names and permissions after
all queries. The server DB remains separate. These fixture modes
test lack of write access and are not a production permissions recipe.

Local offline regression: 635 passed, 0 failed. Both guarded and
unguarded code compiled against the test API. A local loader-only
surrogate with real NSS dependencies passed the guard, a surrogate
without them was refused, and unrelated preloaded NSS libraries
did not qualify that surrogate. No real TLS connection was tested
locally. Python syntax checked.

Run as dev on ngc-test-vm:

```sh
make test
make test-tls-native
make test-nut-native
make test-runtime-native
make
```

Expected native TLS summary: 11 passed, 0 failed. Rebuild from clean
sources after changing the native NUT development/runtime library;
repeat all native acceptance tests. The configuration still refuses
TLS_REQUIRED; no production trust DB or service changes are made.

ngc-test-vm accepted 432a0b1: 635 offline checks, TLS 11, native NUT
11, native runtime 1 (658 total), all passed. Native compilation
was clean; read-only client DBs were unchanged.

## Stage 32: staged TLS configuration and durable identity

Pure config parser accepts TLS_REQUIRED with an explicit, canonical
CERTPATH and DNS peer name. PLAIN with CERTPATH, missing or relative
path, URI, traversal, duplicate path and IP literals are refused.
The actual CLI config loader still explicitly rejects TLS; the
native query worker and diagnostic format remain PLAIN-only.

Legacy v1/v2 bytes and golden CRC tests pass unchanged. New v3
identity tests exercise active event restoration, isolation between
modes, PLAIN/TLS mismatch both ways, changed trust path, OFF policy,
peer name, exact record size and every byte of the checksum. The
state store uses the validated size and rejects a different identity
without changing the original stored event. The CLI test confirms
that even complete staged TLS syntax cannot start or initialise
the controller nor create diagnostic state.

Local regression: 664 passed, 0 failed. Run on ngc-test-vm as dev:

```sh
make test
make test-tls-native
make test-nut-native
make test-runtime-native
make
```

The native fixtures should remain at 11 TLS, 11 NUT and 1 runtime
checks. Existing PLAIN state and packaged defaults are unchanged.
No production service or certificate configuration is changed.


ngc-test-vm accepted b04b69b: 664 offline checks, TLS 11, native NUT 11,
native runtime 1 (687 total), all passed; native compilation completed.

## Stage 33: extended TLS diagnostic identity (staged)

The TLS status record v2 and file adapter retain the full v3
configuration identity. Tests cover exact format sizes, active
observation round trip, cross-transport/mode rejection, changed peer,
trust path and OFF policy, byte corruption, wrong version with valid
CRC, wrong buffer size, stale observations without counter advancement,
and atomic file replacement across the two recognised sizes.
The existing PLAIN tests and the CLI activation refusal remain intact.
No TLS connection, trust provisioning or operational state transition
is enabled by this step.

On ngc-test-vm run the same five build/test commands as in Stage 32.
Expected offline total: 680; native TLS: 11; native NUT: 11;
native runtime: 1 (703 total).


ngc-test-vm accepted d672a7f: 680 offline checks, TLS 11, native NUT 11,
native runtime 1 (703 total), all passed; native compilation completed.

## Stage 34: read-only NSS SQL trust guard and staged isolated worker

Offline fixtures exercise the required three-file layout and refusal
of missing, writable, unreadable, symbolic, hard-linked, FIFO and
unexpected entries, untrusted path ancestry and invalid transport
identity. These files are dummy bytes; offline success is deliberately
not a certificate validation claim. The unqualified fake backend
refuses a syntactically valid TLS configuration before forking.

The native TLS suite additionally runs the actual isolated query
worker against a separate physical dummy UPS (mains, 100%) and control
dummy UPS (group 3, different status/charge), in a trusted home
directory rather than /tmp. It exercises valid authenticated TLS in
TEST and LIVE configuration, missing STARTTLS, untrusted issuer,
wrong hostname, expired certificate and invalid trust directory.
Refused connections must not issue GET; the invalid trust path must
not even initiate STARTTLS. The SQL trust database must remain
unchanged. These are isolated loopback queries, never a service start
or LIVE publication. Use NGC_TEST_TMPDIR if the ordinary development
user's home is unsuitable; it must have trusted ancestry and short
enough paths for UNIX driver sockets and CERTPATH.

Expected offline total: 696; native TLS: 18; native NUT: 11;
native runtime: 1 (726 total). Run the same five commands as Stage 32
as the ordinary dev user. The CLI remains gated until actual
transport reporting and end-to-end acceptance.


ngc-test-vm reported two positive TLS trust fixture failures at 246ac1a;
the regression run stopped before native tests. The new offline fixture
had incorrectly used the checkout's build directory, although a
legitimately group-writable checkout/ancestor is not suitable for
testing trusted path acquisition. The exact host-side permissions
were not captured in the log. The fixture now uses the same home-based
trusted directory selection as the CLI/native fixtures (optional
NGC_TEST_TMPDIR), checks its canonical ancestry explicitly, and emits
an actionable fixture precondition error for an unsuitable base. No
production trust checks are relaxed. Expected totals remain 696
offline and 18/11/1 native; the complete ngc-test-vm rerun is outstanding.


ngc-test-vm accepted f1bc3ac: 696 offline checks, TLS 18, native NUT 11,
native runtime 1 (726 total), all passed; native compilation completed.

## Stage 35: measured transport in query and diagnostic status

The native worker packet adds a measured security byte, independently
matched against the requested mode by the parent. Fake NUT fixtures
check successful plaintext evidence, parser-only absence, mismatched
packet evidence, a changed session result after GET and failure
clearing. The native worker helper now also requires verified TLS or
observed plaintext as appropriate, and unknown security on rejection.

The diagnostic codec v3/v4 binds evidence to the exact configuration
and completed observation; old v1/v2 status snapshots are invalid.
The renderer shows configured transport independently, never current
security for an unavailable observation. Tests cover startup, fresh,
stale and contradictory evidence, unchanged output on rejected
encoding, valid-CRC tampering and status read-only behaviour. The CLI
fake run must display fresh measured PLAIN; TLS activation still
remains refused.

Expected totals: 711 offline, TLS 18, native NUT 11, native runtime 1
(741 total). Run the same five commands on ngc-test-vm; no production
activation or state migration is part of this stage.

## Stage 36: TLS_REQUIRED activation in CLI configuration loader

The CLI configuration loader now accepts NUT_TRANSPORT=TLS_REQUIRED
after successful validation of the configured NSS trust directory
through `ngc_tls_trust_valid()`. Previously, all non-PLAIN transports
were refused unconditionally. PLAIN remains the default and does not
require CERTPATH.

The `--check-config` output now displays the configured transport
(`PLAIN` or `TLS_REQUIRED`) instead of hardcoded `PLAIN`.

The CLI regression test previously asserted that TLS syntax cannot
activate a controller; it now verifies that TLS with a missing trust
directory is refused. A valid trust database is required for TLS
activation; the test fixture continues to use an invalid path to
verify refusal without side effects.

No durable event record format, publication adapter, or runtime
behaviour changes. Existing PLAIN installations remain unaffected.
TLS activation requires an administrator-provisioned, read-only NSS
SQL client database at the configured CERTPATH.

## Stage 37: documented transport transition procedure

The safe PLAIN↔TLS transition for existing installations is documented
as an administrator procedure in CONFIGURATION.md: confirmed stable idle,
stopped controller, secured backup of `controller.state`, explicit
`--initialise`, and verification of confirmed group zero and observed
transport. The controller still performs no automatic conversion,
rewrite, erasure or downgrade, and an active event is never discarded.
Exercise and native acceptance of this procedure on ngc-test-vm remain
outstanding; no production activation is part of this stage.

## Stage 38: native PLAIN->TLS transition procedure acceptance

The new `make test-transition-native` target runs the real controller
against isolated real NUT on loopback and exercises the documented
administrator procedure from CONFIGURATION.md: PLAIN initialisation at
confirmed idle, clean stop, administrator backup of `controller.state`,
TLS configuration with a read-only NSS trust directory, explicit
`--initialise`, and verification of a new confirmed idle TLS record and
verified transport in the status output. It never uses system NUT
configuration or a production endpoint. ngc-test-vm: 8 passed, 0 failed.
No production activation is part of this stage.


## Stage 39: independent TLS preflight and bidirectional migration guard

`--check-config` and startup reject an unqualified TLS backend before
state/publication access; start additionally rechecks the read-only trust
directory in the worker. `--status` checks config identity and the live
snapshot, not the backend or trust database. `--check-idle-state` uses
the existing exclusive state lock and validated record to refuse missing,
busy, active, mismatched or interrupted state without creating files.
Offline regression: 724 passed, 0 failed. Native bidirectional transition
fixture extends stage 38 with persisted idle checks after stop, negative
cross-transport startup checks, TLS restart, and TLS→PLAIN rollback.
Native acceptance on ngc-test-vm (28 December 2026, commit 7f97046):
724 offline and 19 native transition checks passed (743 total, zero
failures). The test ran against native NUT 2.8.1 NSS on loopback.
Both transport mismatches preserved the prior record, idle inspection
refused a running controller, TLS restart worked without initialise,
and PLAIN rollback preserved both backups. No compiler warnings or
errors were reported in the supplied test log. This is not a full native
regression or installed-package acceptance; no production activation.


## Stage 40: native full regression and concurrent status readers

On ngc-test-vm (28 December 2026, commit 00a8805), all requested native
regressions passed: TLS 18, NUT 11, publisher 5, runtime 1, foreground
TEST/LIVE and OFF compatibility 4. Debian archive build and package
verification: 50 passed. No package installation was performed.
Together with stage 39 this is 832 passed test executions, including
the 24 repeated package-source checks.

The new concurrent-reader probe uses four independent readers with 24
CLI requests each across live snapshot replacement at stable idle.
Every read must show the expected mode, fresh mains, observed transport,
idle event and confirmed group zero. The durable event and publication
file bytes, inode and modification time must remain unchanged.
The probe runs in the offline CLI suite (PLAIN) and native bidirectional
transport fixture (verified TLS). ngc-test-vm acceptance (28 December 2026,
commit 27af6e1): 725 offline and 20 native transition checks passed;
both concurrent-reader probes succeeded, 745 total and zero failures.
Installed-service acceptance is still pending.


## Stage 41: native TLS outage during an active event

`make test-tls-outage-native` runs the real controller against the same
isolated NSS TLS fixture used for transport migration, with its own
temporary configuration and a six-second reset delay. It confirms an
actual battery observation and group-one publication/read-back, stops
only the private upsd process, and switches the simulated physical UPS
to mains while communication remains unavailable for longer than the
reset delay. The controller must report unavailable transport,
unavailable NUT observation, frozen counters and unchanged durable
event/publication records. The private server is then restarted; the
fresh verified TLS observation must retain the old group while the
newly observed continuous mains reset period accrues. Only verified
mains recovery can reconcile group zero and persist idle. The test
stops cleanly and independently verifies persisted idle.

No production endpoints, system NUT services or installed controller
package files are used. Offline regression remains 725 passed, 0 failed.
Native acceptance on ngc-test-vm (28 December 2026, commit 6c578a1):
10 passed, 0 failed. The private server outage and unobserved mains
return preserved the active event and group-one publication. Verified
TLS recovery retained the group until the newly confirmed mains reset
period elapsed, then returned to persisted idle.


## Stage 42: packaged TLS service acceptance without installation

Historical procedure: the command below uses the development fixture
from this stage, not the RC1 fixture in the current checkout.

On ngc-test-vm only, build the development Debian archive as the ordinary
development user. The fixture extracts the verified archive in a
temporary root-owned directory under /var/lib and uses the reviewed
archived unit with relocated paths and unique identifiers. It never
runs dpkg installation/upgrade/removal or starts/stops the installed
controller or monitor units. Both existing units must be inactive.
The existing installed package and persistent domains are left
unchanged and compared before and after the test.

As the ordinary development user:

```sh
make test-package
```

Then in a root login shell on ngc-test-vm (no sudo dependency):

```sh
cd /path/to/nut-group-controller-public
archive="dist/nut-group-controller_1.1~dev1_$(dpkg --print-architecture).deb"
archive_sha=$(sha256sum "$archive" | awk '{print $1}')
fixture=$(mktemp -d /root/ngc-v11-tls.XXXXXX)
install -o root -g root -m 0640 "$archive" "$fixture/package.deb"
install -o root -g root -m 0644 \
    tests/test_package_tls_systemd.py tests/test_publish_native.py \
    tests/test_tls_native.py "$fixture/"
timeout --kill-after=45s 180s python3 -I \
    "$fixture/test_package_tls_systemd.py" "$fixture/package.deb" "$archive_sha"
```

The root-owned fixture uses existing ngc and nut identities, its own
dummy-ups/upsd on loopback with temporary NSS certificates, a root:ngc
read-only trust directory and the actual packaged binary. It verifies
TLS preflight refusal under root and under the unit with unusable trust,
no durable writes on failed preflight, real verified TLS observations
and status as root and ngc (not nut), kernel credentials and mount
protections, untouched trust/state/publication, stopped status refusal,
and restart without initialise. The private unit and temporary state
are removed on clean completion. The root-owned staging copies of the
archive and scripts remain for review.

Native acceptance on ngc-test-vm (28 December 2026, commit 704af92):
16 passed, 0 failed. Root and ngc read fresh verified TLS status; nut
could read the control definition but not write it or its directory.
The unit refused unusable trust before state/publication access, the
kernel confirmed the restricted identity and mount namespace, and the
existing installed package, service and durable directories remained
unchanged. The fixture was executed in a root shell without sudo.
This is packaged-artifact acceptance, **not** dpkg lifecycle acceptance;
the latter remains a separate future test on ngc-test-vm or a disposable VM.


## Stage 43: actual 1.0.1 → 1.1 development upgrade and reinstall

Historical procedure: use the original stage 43 checkout for these
commands. The stage 50 upgrade fixture targets the subsequent RC1 upgrade.

The maintainer confirmed on ngc-test-vm: controller 1.0.1 and monitor
1.1.1 installed, both inactive and disabled, TEST and LIVE state and
publication directories empty, original accepted 1.0.1 Debian archive
available. This is an explicit real dpkg upgrade of the **development
machine only**, followed by reinstall of the same new archive. It
does not run, enable, remove, purge or automatically downgrade either
service. The controller remains at 1.1~dev1, inactive and disabled.

Build the new archive as the ordinary development user:

```sh
git pull --ff-only origin develop
make test-package
```

In a root shell on ngc-test-vm, stage both archives in a private directory.
The fixture independently verifies the original release SHA256 from
the accepted release record, the new archive SHA256 and identities,
the installed old binary/unit, the pristine state/publication domains
and the inactive/disabled units. It saves the existing conffile and
baseline inventory before any dpkg mutation.

```sh
cd /path/to/nut-group-controller-public
old="dist/nut-group-controller_1.0.1_$(dpkg --print-architecture).deb"
new="dist/nut-group-controller_1.1~dev1_$(dpkg --print-architecture).deb"
new_sha=$(sha256sum "$new" | awk '{print $1}')
backup=$(mktemp -d /root/ngc-v11-upgrade.XXXXXX)
install -o root -g root -m 0640 "$old" "$backup/old.deb"
install -o root -g root -m 0640 "$new" "$backup/new.deb"
install -o root -g root -m 0644 tests/test_upgrade_11.py "$backup/"
python3 -I "$backup/test_upgrade_11.py" --apply \
    "$backup/old.deb" "$backup/new.deb" "$new_sha"
```

Expected: 13 checks passed. A locally modified conffile must be
preserved byte-for-byte; dpkg may update an **unmodified** old shipped
default to the new shipped default (now explicitly PLAIN). The original
conffile is retained either way. All existing state/publication
directories must retain ownership, modes, inode and empty contents.
The monitor package, unit, configuration and durable paths must be
unchanged. The fixture retains both archives and the original config
under the printed root-only backup path. On failure it stops without
retrying, starting a service or automatically downgrading. Removal,
purge and actual downgrade acceptance remain separate; no claim is
made that they were exercised. Native acceptance on ngc-test-vm
(28 December 2026, commit f25ec2a): 13 passed, 0 failed. Both real
dpkg operations succeeded. The existing conffile was preserved
byte-for-byte, the monitor was unchanged, and both units remained
inactive and disabled. All durable domains remained empty. The
controller now runs the installed 1.1~dev1 package only when explicitly
started; no LIVE activation occurred. The root-only rollback backup
was retained on ngc-test-vm.


## Stage 44: package administrator guidance

The successful upgrade log exposed the old postinst hint, which told
administrators to invoke configuration validation directly as root.
TLS preflight requires the service identity. The package now prints
the root-shell-compatible runuser command and includes the TLS
administrator guide referenced in its configuration and packaging
documentation. Source and archive checks cover both. Controller
code and service/maintenance behaviour are otherwise unchanged.
Offline regression: 727 passed, 0 failed. Native archive acceptance
on ngc-test-vm (28 December 2026, commit 3ed8ea9): 54 passed, 0 failed.


## Stage 45: original NUT status tokens in the diagnostic snapshot

The physical UPS status string is already returned by the required
`ups.status` GET. Preserve the exact decoded string (at most 255
printable ASCII characters, including original spaces and token order)
in the existing worker result; no extra network query or change to
power classification, timing or durable event identity. Parent and
snapshot codec independently check its canonical representation and
agreement with the configured OFF policy and classified power. The
raw string is cleared on failed or timed-out observations. The status
renderer prints `NUT raw status:` separately from interpreted UPS
power, and reports unavailable for stale, failed or stopped samples.
Terminal control characters and trailing nonzero padding are rejected.

The ephemeral format changes to PLAIN v5 (4224 bytes) and TLS v6
(4481 bytes); previous development snapshots are refused and atomically
replaced by the next valid publisher. Durable state versions and
publication output are unchanged. Native tests check exact status
tokens (including OB OFF) through real libupsclient. Battery voltage is
a separate subsequent diagnostic step: its query/deadline must not
delay or invalidate mandatory power/charge/group observations.

Offline regression: 736 passed, 0 failed. Native acceptance on ngc-test-vm
(28 December 2026, commit 142d2aa): 736 offline, 11 NUT, 18 TLS,
4 TEST/LIVE CLI (including OFF compatibility), 20 transition and
10 TLS outage checks passed; 799 total, 0 failed.


## Stage 46a: isolated battery voltage query

Introduce a separate typed diagnostic worker using the existing
deadline-bounded fork, transport verification and nonblocking pipe
mechanics. Its only GET is physical `battery.voltage`. Preserve the exact
unsigned decimal value (at most 31 ASCII characters, no exponent, sign,
unit, whitespace or rounding); unsupported, malformed, timed-out or
unverified readings return no value. A voltage handle cannot be
consumed by the mandatory sample API or vice versa. A stalled diagnostic
worker does not gate a separately started mandatory reader, and both
are independently cancellable and reapable. This stage does not
schedule voltage queries in the running controller, change the status
record, or provide a voltage display.

Native loopback tests exercise exact values, absent/malformed/mismatched
responses and silence. The real NSS fixture checks one authenticated
GET, no GET after failed TLS authentication, and a distinct physical
voltage rather than the control-device value. Native acceptance on ngc-test-vm
(28 December 2026, commit 2e7cced): 753 offline, 16 native NUT and
23 native TLS checks passed; 792 total, 0 failed.

## Stage 46b: best-effort voltage in the running status snapshot

Enable the optional read only when a validated status directory is
available. Schedule at most one optional worker in a reconciled idle
window with a current mandatory observation. Minimum start-to-start
period is max(30 seconds, configured poll interval). Skip windows with
less than 250 ms before mandatory work; the optional absolute deadline
is the earliest of its configured query deadline, one second from
scheduling, or 100 ms before the next mandatory poll. Mandatory work
cancels any outstanding optional connection without waiting for its
exit; WNOHANG reaping is independent. A failed diagnostic, failed or
expired mandatory observation, or a gap preceding a new observation
cannot revive stale voltage. Shutdown cancels and reaps both workers.

The volatile record changes to PLAIN v7 (4272 bytes) and TLS v8
(4529 bytes), preserving prior field offsets and appending voltage
age, measured transport and exact decimal text. Unavailable voltage
has no evidence, text or age. The value expires after twice its
diagnostic period and is only displayed with current mandatory data.
The reader ages the value independently, does not contact NUT, and
displays no value during a mandatory outage. Previous snapshot versions
are refused; safe old snapshots can be atomically replaced. Durable
event records, policy identities, group decisions and publication
formats are unchanged.

Offline tests cover idle scheduling, skipped windows, independently
timed and typed voltage, cancellation/mandatory priority, unsupported
values, expiry, mandatory gap and failure, shutdown, snapshot validation
and read-only status. Native TEST/LIVE CLI fixtures serve the single
diagnostic GET separately; TLS transition/outage fixtures include
physical voltage and refuse stale voltage when observations are lost.
Native acceptance on ngc-test-vm (28 December 2026): 16 NUT, 23 TLS,
4 native CLI including OFF compatibility, 20 transition, 10 outage
and 54 archive checks passed. The submitted log also showed 716 offline
checks passed; its beginning (62 group checks) was omitted.


Offline regression: 778 passed, 0 failed.


## Stage 47: observed event start and elapsed event age

Capture the first accepted inactive-to-active transition: record its
monotonic observation time and, if available, the host civil timestamp
in UTC seconds. This is the time the controller observed the event,
not the inferred physical transition instant. A civil-clock failure
cannot prevent an accepted observation or monotonic age; wall-clock
changes do not alter an already recorded timestamp or elapsed age.

The event clock advances across read-back, NUT observation loss and
mains recovery until an accepted reset. Unlike battery or recovery
counters it measures elapsed time since the first observed event;
CLOCK_MONOTONIC excludes suspend time on Linux. A stopped/blocked
snapshot reports its captured age only. Restored active events have
no known start or total age because the durable record does not store
a timestamp. No inferred start is reconstructed from battery time.
The stored time-on-battery and all control state and decisions remain
unchanged.

The private volatile record appends 24 bytes (age-present flag, UTC
seconds or zero, monotonic elapsed milliseconds) to PLAIN v9 (4296
bytes) / TLS v10 (4553 bytes). The decoder ages only the diagnostic
elapsed event age while running, and validates identity, chronology,
canonical absence and separation from battery/recovery counters.
Older development snapshots are rejected, but safe old files may
be atomically replaced.

Native CLI fixtures require a known start in fresh active events and
unavailable start/age after active restart; the actual TLS outage test
requires an unchanged start, increasing elapsed age with frozen
battery time, and disappearance of both fields after reset.
Native acceptance on ngc-test-vm (28 December 2026, commit a9d7fa8):
799 offline, 1 native runtime, 4 TEST/LIVE CLI including OFF,
20 transition and 12 TLS outage; 836 total, 0 failed.

Offline regression: 799 passed, 0 failed.


## Stage 48: complete remaining thresholds and conditional estimate

The status command lists all configured groups above the evaluator's
desired group, including time-only, charge-only and explicit OR rules.
It consumes the exact policy already matched to the snapshot identity;
no new serialized fields, no new configuration inputs and no NUT
queries. The codec and renderer share the existing derived-threshold
validation. Unknown evaluator state has no invented next group or rule
list. Stale/read-back/blocked state can still show configured rules
after the last known desired group, but cannot provide a time estimate.

The next time criterion's conditional UTC estimate uses the read
process's current wall clock plus the last observed remaining battery
duration rounded upward to a whole second. It never credits sample
age, extrapolates battery counters or promises an actual shutdown
instant. Show it only for current reconciled active battery operation
with a positive remaining time and representable civil timestamp;
suppress it on mains, stale/unavailable/ambiguous observation, pending
read-back, stop, missing clock or overflow. A charge threshold can
trigger a different or earlier group. The optional estimate does not
affect the controller, event files or publication.

Bounded rendering now accommodates all 255 groups. Offline tests
cover mixed criteria, skipped/reached groups, absent rules, maximum
durations and output capacity, mismatched policies, conditional
estimation and invalid/missing clock. Native CLI fixtures include
three higher groups of distinct rule types; the real TLS outage
fixture requires the list to remain available and the time estimate
to disappear during observation loss and mains recovery. Native
acceptance on ngc-test-vm (28 December 2026, 660ad1a): 809 offline,
4 TEST/LIVE CLI including OFF, 20 transition and 13 outage checks;
846 total, 0 failed.

Offline regression: 809 passed, 0 failed.


## Stage 49: feature freeze and release preflight

Documentation reconciled with implemented TLS, state formats, status
diagnostics and earlier native acceptance. No controller runtime
changes; executable and package remain 1.1-dev and 1.1~dev1.
The package includes the reviewed release checklist; source and
archive checks cover its inclusion and source identity.

`make test-release` is the ordinary-user clean-checkout gate. It runs
each offline/native suite and package inspection sequentially, fails
on the first error, checks source identity before and after and prints
the exact archive hash. It excludes privileged and destructive
lifecycle checks. Offline regression: 810 passed, 0 failed.
Full native preflight passed on ngc-test-vm on 28 December 2026:
810 offline, 16 native NUT, 5 publication, 1 runtime, 4 CLI,
23 TLS, 20 transition, 13 outage and 56 package checks (948
executions including 27 repeated package source checks).
Source b93a657215604c1ac7570818a7626c8f803e24e9; Debian 1.1~dev1
amd64 SHA256 199716a707ab99352f4afcb0fe24509fb42b113bcd77017c72deefb43c3c48cf.
No installation performed.

## Stage 50: release candidate 1 (RC1)

Only version strings, version-specific tests and release documentation
change; the controller policy, transport, formats, units and maintainer
scripts remain unchanged. The executable reports 1.1-rc1 and the Debian
package 1.1~rc1. The builder refuses 1.1, the development label and
other RC labels before building; tests cover those refusals.
Both manuals report the candidate version.

Run `make test-release` as the ordinary development user. Record the
source hash, Debian archive SHA256 and all results; do not rebuild an
accepted candidate in place. Privileged checks are separate and follow
successful candidate preflight. At this stage the isolated package TLS fixture required RC1. The
upgrade fixture required the existing 1.1~dev1
installation, the retained old archive matching its installed binary
and unit, and the verified RC1 archive. It requires both archive
digests, only permits a forward upgrade, and retains the rollback
archive and conffile. The old archive must come from the earlier actual
installation backup, not the stage 49 development rebuild.

Offline regression: 813 passed, 0 failed (including the three
version-label refusals). Debian version ordering dev < RC1 < stable
also checked. Both root fixtures reject invocation without required
arguments.

RC1 acceptance on ngc-test-vm, 28 December 2026:
813 offline, 16 native NUT, 5 publication, 1 runtime, 4 CLI, 23 TLS,
20 transition, 13 outage and 59 package checks (954 executions including
30 repeated package source checks). Source
48a90f951852d50bc4a91efd760dc547d89b6b46, Debian 1.1~rc1 amd64,
SHA256 54714024d9cff66d624396884ef345d0f285992431fbfbb5234204d09e5044d6.
Isolated package TLS/systemd: 16 passed; actual dev1 to RC1 upgrade and
reinstallation: 13 passed, conffile preserved byte-for-byte, monitor
untouched, both units inactive and disabled, durable domains empty.
Rollback archive retained in a private root-owned backup directory.

Maintainer authorised ngc-test-vm as a disposable snapshot-protected
environment. The stopped Xen guest's disk/swap ZFS snapshots were taken
on the test virtualisation host, all NUT services stopped, and actual downgrade to the exact
1.0.1 archive succeeded. An actual stable-to-RC1 upgrade, remove,
reinstall, purge and fresh install (5 passed) preserved synthetic
TEST/LIVE marker file contents, metadata and identity. Configuration
retained except at purge; fresh install restored the default.
The pre-test snapshot was restored and installed RC1, inactive/disabled
controller and monitor and empty durable domains verified. No production
deployment or service activation.

## Stage 51: final version 1.1

The program, Debian archive and both manuals report exactly 1.1.
Only version labels, acceptance fixtures and documentation change.
The controller's policy, transport, state formats, unit and maintainer
scripts are unchanged. The builder refuses 1.1~rc1, 1.1~dev1 and 1.1.1.
Run `make test-release` from the clean pinned checkout; retain the
exact archive and source/digest result. Do not rebuild it.

Privileged acceptance requires the exact final archive. The packaged
TLS/systemd fixture requires 1.1; the actual upgrade/reinstall fixture
requires the installed RC1, its retained archive, the final archive
and both verified SHA256 values. After these pass, the final lifecycle
fixture `tests/test_release_lifecycle.sh` repeats real downgrade to
1.0.1, upgrade, remove, reinstall, purge and fresh install against
synthetic data. Use a new snapshot of the *accepted final installation*
on ngc-test-vm only; stop all NUT services before the fixture, run a verified
root-owned private copy of the script as root with the explicit
`--snapshot-confirmed OLD_DEB FINAL_DEB FINAL_SHA256` argument, and
restore the snapshot afterward. The fixture retains invalid marker
data deliberately; never start NUT or the controller before restoration.
No actual production UPS is involved.

Offline regression: 814 passed, 0 failed. Both Python root fixtures
and the shell lifecycle fixture pass syntax checks and refuse ordinary
unauthorised invocation.

### Exact final 1.1 archive acceptance and publication

Accepted source: b98152a2fa73aedf40c82231c91133ed74b2a879.
Archive: nut-group-controller_1.1_amd64.deb, SHA-256
`eb21bd68a9666fea5d2a754fdd3d9fa31ae5b038ef26375b3879adab70648c30`.

ngc-test-vm full preflight:

| Suite | Passed | Failed |
|---|---:|---:|
| Offline | 814 | 0 |
| Native NUT | 16 | 0 |
| Native publication | 5 | 0 |
| Native runtime | 1 | 0 |
| Native TEST/LIVE CLI including OFF | 4 | 0 |
| TLS | 23 | 0 |
| Transition | 20 | 0 |
| Outage | 13 | 0 |
| Debian package | 60 | 0 |
| Preflight total (31 repeated package source checks included) | 956 | 0 |
| Isolated packaged TLS/systemd | 16 | 0 |
| Actual RC1 upgrade and reinstall | 13 | 0 |
| Snapshot-protected final lifecycle | 6 | 0 |
| Total check executions | 991 | 0 |

All six final lifecycle operations passed: downgrade to the exact
1.0.1 package, upgrade to 1.1 with synthetic TEST/LIVE data, remove,
reinstall, purge and fresh install. Durable files and service identity
were preserved; purge removed the conffile and fresh install restored
the shipped default. All NUT services were stopped during the test.
Xen guest ngc-test-vm was shut down and both ZFS volumes and parent dataset
were rolled back to the final pre-lifecycle snapshot. On restart,
controller 1.1 and monitor 1.1.1 were inactive and disabled, all four
durable domains empty, and the final retained archive checksum matched.
The actual upgrade rollback archive and original conffile remain
retained in a private root-owned backup directory.

Maintainer approved publication; main was fast-forwarded to the
accepted source, the v1.1 tag created on that commit, and the GitHub
release published on 29 December 2026 with the Debian archive and
checksum. The maintainer confirmed the release page and assets.
The original release tag and tested archive remain unchanged in the
private repository. This public source snapshot retains the historic
acceptance record, but does not publish that private binary archive. No actual production NUT deployment.
See [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md).
