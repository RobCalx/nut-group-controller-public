# Architecture — initial design draft

```text
Physical UPS -> NUT driver -> upsd
                               |
                         read-only queries
                               |
                     NUT Group Controller
                               |
                 validation / evaluation / state
                               |
                      group publication
                               |
                   logical control UPS -> upsd
                                            |
                                 NUT Group Monitor clients
```

The controller is an independent server-side component. NUT Group
Monitor owns local action execution; the controller owns group decisions.

## Upstream integration principles (agreed 28 December 2026)

The standalone controller is an integration-ready companion to NUT,
not a competing UPS-management stack. Future inclusion is an explicit
design goal, subject to upstream review; no upstream acceptance is
assumed.

- Review existing NUT facilities before adding new functionality.
  Reuse supported NUT APIs, libupsclient, upsd, driver interfaces,
  configuration conventions, logging and authentication/transport
  mechanisms wherever they meet the requirements. Do not fork or
  duplicate the NUT protocol, TLS stack, certificate infrastructure,
  device polling or native UPS emergency shutdown.
- Keep group evaluation, timing and state transitions isolated from
  NUT I/O, publication, CLI, logging, operating-system service and
  packaging adapters. Avoid Debian/systemd-specific assumptions in
  the reusable core. The standalone dummy-ups control-file adapter
  and `shutdown.group` interface are a compatibility bridge, not
  a mandate for upstream's eventual implementation.
- Use small, testable changes, clear interfaces, NUT-compatible C
  conventions and existing build dependencies wherever practical.
  Explain any genuinely necessary new dependency or interface.
  Preserve GPL-2.0-or-later licensing and upstream attribution.
- Check upstream's existing interfaces and coding/build conventions
  before finalising a new configuration option, variable or public
  API. Discuss proposed upstream interfaces with the NUT maintainers;
  do not claim a standard NUT variable or accepted integration until
  upstream has agreed.
- For TLS, use NUT's native STARTTLS and libupsclient API rather than
  an alternative transport or independent certificate store. Review
  supported backends/version-specific limitations; fail closed if
  mandatory peer authentication cannot be established. Propose a
  missing capability upstream before creating a competing mechanism.
- For diagnostics, prefer existing NUT facilities where suitable.
  Keep standalone status telemetry local, read-only and bounded;
  avoid inventing a network management protocol for the status
  command. A new upstream-visible interface needs a reviewed design.
- Keep the existing safe TEST/LIVE separation, durable state,
  observed-time accounting, read-back confirmation, independent NUT
  emergency path and regression coverage. Upstream alignment must
  not weaken these safety properties.

## Initial components

1. Configuration parser and validator.
2. Pure group evaluator (time, valid charge, confirmed UPS status).
3. Persistent event state and monotonic deadline handling.
4. Bounded NUT observation and validated input.
5. Single-writer group publication adapter, initially targeting the
   existing logical control UPS interface. Verify dummy-ups update
   semantics before choosing a file-update mechanism.
6. Foreground runtime, diagnostics, and packaging.

The pure evaluator is independent of files, NUT sockets, wall-clock time
and systemd, so it can be tested deterministically. Integration tests
should use a loopback mock server, temporary state and an isolated
publication target.

The normal NUT emergency shutdown path is outside this controller.
Do not connect a development publisher to a production control device
with LIVE clients attached. The existing operational server scripts
remain unchanged until a separately reviewed migration is authorised.

## Development sequence

1. Agree group rules, failure semantics and configuration syntax.
2. Implement and test the pure evaluator.
3. Add validated configuration and persistence.
4. Integrate bounded NUT polling and isolated publication.
5. Add foreground service, packaging and documentation.
6. Isolated TEST acceptance, then explicit production migration review.

This is an architectural proposal, not a released implementation.

## Pure group evaluator (implemented)

The first module, `src/group.c`, accepts a validated policy and a fresh
observation with a monotonic timestamp supplied by the caller. The API
uses milliseconds and hundredths of one percent; the parser converts configured seconds and charge percentages. A rule has at least
one enabled criterion, with OR semantics. Group identifiers are strictly
ascending and within 1–255; sparse groups are allowed. Across enabled
criteria, time thresholds cannot decrease and charge thresholds cannot
increase. Equal thresholds are allowed. An explicitly enabled time
threshold of zero qualifies immediately during battery operation.

The evaluator owns a copy of the policy. Its response is unchanged,
raised, reset, or error; an event may be active even before a group
qualifies. A valid battery sample may raise directly to the highest
qualifying group, even after an unknown interval. Invalid or unavailable
charge cannot qualify a charge rule.

### Conservative interval accounting

The maintainer selected a frozen-event recovery policy. First observation
of mains power freezes both the reached group and accumulated battery
time. A new battery observation before the reset resumes the existing
event; neither online time nor an unknown interval adds battery time.

Credit elapsed time only between two adjacent observations of the same
confirmed status, with a separation no greater than the policy's
maximum observation gap. This intentionally does not credit a transition
interval whose actual transition instant is unknown. A missing, stale,
ambiguous or excessively separated observation breaks the continuous
online streak. It also pauses time-based escalation until confirmed
battery observations resume. A battery observation at the reset boundary
takes precedence over an inferred reset. A valid online streak at the
configured deadline (300 seconds by default)
clears all event fields and emits a single reset. Repeated idle
observations are silent.

This conservative rule can delay time thresholds by unobserved
intervals. Charge-based escalation and the independent native NUT
emergency path remain important. A backwards monotonic timestamp blocks
this evaluator instance without discarding the active group.

This first module holds only in-memory state. It has **no** NUT or file
I/O, CLI, real clock or publication authority. Its initial
group zero is an internal value, not permission to overwrite an existing
control record. The runtime must reconcile durable state and the
publication target before enabling production publication. The record codec below specifies restart and reboot semantics; actual
file persistence is implemented below; publication reconciliation is pending.

## Configuration parser (implemented)

The pure parser in `src/config.c` accepts a bounded byte buffer,
validates literal key/value settings and ordered group rows, and returns
a complete configuration only on success. Its group policy is directly
consumable by the evaluator. Neither shell syntax nor environment
expansion is supported. It detects unknown and duplicate singleton
settings and rejects unsupported transport without fallback. TEST and
LIVE are validated independently; LIVE requires explicit transport.
The parser does not grant publication authority. Trusted acquisition and
mode-specific CLI checks are described below.

## Persistent event record (codec implemented)

The v1 record format in `src/state.c` encodes only the known event flag,
reached group, accumulated confirmed battery duration and the exact
event policy identity. It uses a fixed wire layout, big-endian integers,
canonical zero padding and a CRC32 integrity check. See
[STATE_FORMAT.md](STATE_FORMAT.md) for offsets, identity and recovery rules.

On successful restoration, an incomplete online recovery streak and
all prior monotonic timestamps are discarded. The first valid new
observation establishes a new local time base without crediting time
during the interruption. The previous confirmed group and battery time
are restored, including active events that have not yet raised a group.
A policy mismatch fails closed without interpreting the record under the
new policy or modifying the caller's evaluator.

The codec does not write or lock files, establish authority to publish,
or authenticate hostile records. The file store below enforces private trusted ownership,
single-writer exclusion, atomic replacement and durable commit. Commit the selected group and event state before
publishing a changed group (including reset); reconcile the saved state
with the actual publication target on startup. A missing, corrupt or
incompatible record is not an implicit idle reset. The checkpoint
cadence and handling of interrupted commits are still to be designed.

## Atomic event state store (implemented)

The Linux store in `src/state_store.c` accepts a caller-supplied,
ordinary directory descriptor. It duplicates that descriptor and
holds an exclusive nonblocking advisory lock on a stable
`controller.lock` inode for the lifetime of the handle.
The directory must be owned by the effective UID/GID with mode 0700;
records, lock and temporary files must be regular single-link files
owned by the same identity with mode 0600. The runtime must establish
trusted path ancestry and separate TEST and LIVE directories; the
store itself does not open a configured path. Linux procfs is required
to reopen verified regular-file descriptors without opening special
files or following untrusted leaf symlinks.

An initial load distinguishes a missing record from an invalid,
incompatible or inaccessible record. Missing state requires explicit
caller reconciliation before initial creation; it is not permission
to reset publication. Invalid or incompatible records block the handle.
A normal save is permitted only after successful load or initial creation.

Each save writes a new exclusive temporary file, completes short writes
and retries interrupted writes, syncs the file, closes it, atomically
renames it over the previous record and syncs the directory. An abandoned
safe temporary file may be discarded, but not a symlink or unsafe file.
The previous record and lock identities are checked before replacement.
I/O errors poison the handle; a failure after rename (including directory
fsync failure) may leave the new file visible but never reports a
durable commit. A caller must not publish on that failure. Reopening
requires a new load and reconciliation, not automatic retry or reset.

The trusted directory owner is the security boundary. The advisory lock
excludes cooperating writers, not arbitrary processes already able to
modify files as the same UID. The runtime must prevent descriptor
inheritance by unrelated children. Crash durability depends on a local
filesystem and storage honouring fsync. No production publisher or
storage worker is implemented in this stage.

## Read-only NUT observation (implemented and accepted on ngc-test-vm)

The NUT reader uses the existing libupsclient API
([connection](https://networkupstools.org/docs/man/upscli_connect.html),
[GET](https://networkupstools.org/docs/man/upscli_get.html)).
Only three GET VAR requests are issued: physical UPS `ups.status` and
`battery.charge`, and control UPS `shutdown.group`. The library may
send its own LOGOUT during disconnect. There is no authentication,
SET, instant command, FSD or publisher in this module.
PLAIN is explicit; unsupported transport values are rejected before fork.
Future TLS support belongs at this boundary, without changing evaluation.

Each observation uses a fresh isolated child and a private nonblocking
pipe. The child closes inherited descriptors above standard streams
except the result pipe (Linux close_range, kernel 5.9+ and glibc 2.34+).
The runtime must start it under the intended unprivileged service identity,
from a single-threaded parent that owns child reaping and has not
initialised libupsclient. The configured connect timeout is passed into
the library; the parent's absolute monotonic query deadline covers the
whole operation including DNS, connection, reads, and cleanup. The parent
never waits in poll or reap. It cancels overdue work using SIGKILL and
reaps with WNOHANG; no replacement can start before reaping. A child stuck
in uninterruptible kernel I/O may not reap immediately, but the result
is still rejected by the deadline. The caller must poll regularly.
The TEST runtime below schedules queries at the configured interval; there
is no adaptive backoff.

Each response is checked against its requested variable and UPS identity.
An unavailable required value, malformed response or invalid group
rejects the snapshot. An explicitly unsupported or malformed numeric charge
does not qualify a charge rule; confirmed battery time remains usable.
Additional decimal digits are rounded upwards to hundredths of a percent
so a <= threshold is never triggered early by rounding down. An actual
zero charge remains valid. Unknown status tokens are tolerated, but only
unambiguous OL/OB establishes input power. By default OFF, WAIT, CAL and BYPASS
produce UNKNOWN; OL with FSD cannot prove recovery, while OB with FSD
remains battery. Native shutdown remains independent.

The three reads are sequential, not a simultaneous hardware snapshot.
A successful response is an observation, not permission to publish.
Unknown or failed observations must interrupt the recovery streak.
The runtime must combine validated observations with durable state and
startup reconciliation. No writes to NUT or UPS-specific files occur.

## Atomic dummy-ups publisher

The initial publication adapter uses a dedicated dummy-once definition
file. NUT 2.8+ documents re-reading the file when its modification time
changes ([dummy-ups(8)](https://networkupstools.org/docs/man/dummy-ups.html)).
The driver source uses whole-second mtime comparisons; successive atomic
replacements therefore receive strictly increasing whole-second mtime
values. A backwards wall-clock change or several rapid file updates
cannot reuse the preceding timestamp. This may give the file a future
mtime; it has no bearing on the monotonic event-time policy.

The adapter selects `control.test.dev` in TEST or `control.dev` in LIVE,
with corresponding mode-specific lock and temporary filenames. The caller
supplies the trusted dedicated 2750 setgid directory. LIVE refuses any
TEST definition in its directory, including a dangling symlink. TEST never
opens the LIVE definition.
The file must already exist and match the exact four-line controller
definition (manufacturer, model, OL status, group). The adapter does not
rewrite arbitrary dummy-ups scripts, initialise missing targets or edit
ups.conf. LIVE can replace the selected canonical control.dev only. It holds a stable nonblocking
exclusive lock, verifies regular single-link files and ownership, and
uses a new 0640 file with the directory's reader group. The final group
can be read by the NUT driver without granting it directory write access.
Actual separate service/driver identities remain deployment work.

A request includes the expected preceding group. It may raise the group,
explicitly reset to zero, or leave it unchanged. A nonzero decrease,
external replacement, invalid target or I/O failure blocks the handle.
The zero request itself is not proof of confirmed mains; the runtime must
authorise it. The adapter writes and fsyncs a new file, checks the old
record, renames, and fsyncs the directory. A failed directory fsync can
leave a visible replacement, but the operation is not reported as
successful. The runtime must reconcile before retry, not reset or
blindly repeat. The caller must persist the selected event state before
requesting publication.

The durable file replacement is **not** acknowledgement from upsd.
Driver polling may delay visibility or skip intermediate updates.
A native fixture exercises real dummy-once and upsd with isolated config,
state sockets, PID paths and a loopback port to confirm read-back of each
separate update. Real-driver acceptance on ngc-test-vm passed for all five observations
(0, 2, 5, 255, 0) using Debian NUT 2.8.1. No production path was used in those tests.

## Integrated controller core

`src/controller.c` owns the state-store and mode-specific publisher handles. It
receives only fresh completed NUT snapshots (or an explicit unavailable
observation) and monotonic timestamps. The runtime must issue fresh queries; a pending query is not a failed observation.
`tick` checks the monotonic clock and read-back deadline without I/O.
The core has no direct network calls; local file operations remain
synchronous.

Startup requires agreement between persisted group, mode-specific definition file
and the value advertised by NUT. A missing record may be created only
when explicitly permitted, with an existing group-zero file and a fresh
ONLINE group-zero snapshot. Initial active or unavailable observations
do not authorise creation. Missing state with nonzero file, corrupt
records, identity mismatch and differing persisted/file/advertised
groups fail closed. No inferred reset or automatic replay is attempted.

For each eligible observation the controller evaluates a copy of the
current event. Changes to active flag, group or confirmed battery time
are checkpointed (including active group zero). The online recovery
streak is deliberately not checkpointed. Only a successful durable
state commit permits the file publisher to write a changed group.
The file's previous group and lock are revalidated even on unchanged
observations. State and publication are distinct durable operations,
not a cross-file atomic transaction.

Publication starts a read-back gate with an absolute deadline
(caller-supplied duration from the triggering observation, including
the time taken to commit). The previous advertised group can be a
normal driver-poll delay. A matching fresh observation before expiry
confirms the update; an unrelated advertised group blocks immediately.
Unavailable observations and old read-back values break the evaluator's
continuity and do not advance the policy. There are no further group
changes while waiting for read-back. After confirmation evaluation
resumes, including on the confirming snapshot. Deadline expiry, clock
regression, storage or publisher failure permanently block that handle.
There is no automatic retry after ambiguity. Closing/reopening requires
fresh reconciliation: a matching durable state/file/server can resume,
a mismatch requires an explicit operational recovery procedure.

This decision prioritises avoiding a spurious reset or group replay over
guaranteed escalation in the face of failed local storage or publication.
It can delay a threshold during read-back or prevent further escalation
after a fault; the independent native NUT emergency path remains in
place. The deployment recovery procedure and real end-to-end NUT
runtime acceptance remain required before LIVE deployment.

## Foreground runtime module

`src/runtime.c` drives the integrated controller using CLOCK_MONOTONIC
and the isolated read-only NUT reader. The caller steps the runtime
regularly (for example every 20–50 ms). At this stage, only one query child could be
outstanding; no replacement starts until it has been reaped. The first
query is immediate and subsequent queries are scheduled from their start
at the configured polling interval. Missed intervals are not replayed.
A completed failed query breaks observation continuity; pending queries
are not synthetic failures. A completed publication schedules an immediate
fresh query after reaping the previous child. Old read-back values wait
for the next scheduled poll, never extend the absolute read-back deadline
(two configured polling intervals plus the query timeout), and never
permit further escalation until a matching observation arrives.

Every runtime step checks the read-back deadline even if a query is
still pending. A blocked controller cancels outstanding work and stops
new queries. Explicit stop cancels the child, then subsequent steps reap
it without waiting. Closing while a child is outstanding is refused.
The caller must continue stepping until STOPPED before closing. There is
no automatic reset or replay.

The foreground CLI described below drives this runtime. A TEST-only
systemd template and development package are supplied. NUT calls and child
reaping are nonblocking, but local state
and publication fsync operations remain synchronous. A stalled local
filesystem can therefore delay the parent, including deadlines and stop;
no bounded whole-service shutdown claim is made at this stage.

## Foreground executable and trusted acquisition

`src/main.c` provides help, version, read-only configuration validation
and explicit `--run-test` or `--run-live`. No implicit start exists. Command
and configured mode must match. LIVE requires sibling live/state and
live/publish paths beneath the same mode directory; TEST rejects those
reserved LIVE paths. The state record already binds the mode, so a copied
record from another mode cannot restore. Both modes use the same validated
event evaluator and commit/read-back rules.
The executable links the real libupsclient; the separate offline CLI
fixture links a fake library and cannot communicate with NUT. Both run
modes refuse root or mismatched real and
effective IDs. It uses pre-provisioned directories and files. Root can
perform read-only checks of trusted root-owned configuration.

`src/startup.c` walks every absolute path component from the root using
ordinary directory descriptors and O_NOFOLLOW. Only root or effective-UID
owned directories, not writable by group/other, are accepted; symlinks,
empty components, dot and dot-dot are refused. This includes writable
sticky ancestors such as /tmp. A configuration leaf is first acquired
using O_PATH without following links and verified as a single-link
regular trusted file, then reopened through its procfs descriptor and
read within the parser's byte limit. Metadata changes during the read
are rejected; no configuration fixup is attempted. Caller-supplied
state and publication directories must be distinct and satisfy the
existing adapter ownership and mode checks before any locks are opened.
Same-UID processes and root remain trusted. No privilege elevation,
user creation, path provisioning or installation is performed.

SIGTERM and SIGINT set a signal-safe stop flag. The main loop steps at
approximately 20 ms while running and cancels any outstanding query on
stop or fatal fault, then reaps it before releasing locks. A stop that
arrives during a synchronous controller step cannot interrupt that
step's commits. A child stuck in kernel I/O can outlive the approximately
six-second cleanup attempt; that condition reports failure. The
synchronous filesystem and stderr paths can themselves stall, so this
is not an absolute whole-service deadline. Diagnostics on stderr are described below. TEST systemd acceptance,
packaging and TEST integration passed; LIVE deployment remains separate work.

## Runtime diagnostics

`src/log.c` separates diagnostic severity and warning suppression from
state decisions. It maps ERROR/WARNING/INFO/DEBUG thresholds to syslog
priorities 3/4/6/7; NOTICE (5) is included at INFO. Output has a numeric
priority prefix (e.g. `<4>TEST: ...`) suitable for systemd journal stream
logging when the unit is provided. Messages are bounded single lines;
control characters are replaced and oversized messages rejected. Only
validated numeric observations and fixed messages enter the logger.

The first NUT failure reports immediately, with timeout distinguished
from a read or validation failure. Persistent NUT failure, ambiguous UPS
power and missing battery charge have separate monotonic warning repeat
intervals; no repeat occurs before LOG_REPEAT_INTERVAL. Mere pending
queries are not failures. Missing samples cannot falsely clear power or
charge warnings. A fresh valid recovery is NOTICE; a charge warning also
clears when confirmed mains makes charge-based escalation inapplicable.
Confirmed mains/battery transitions and startup/stop are INFO. Durable
publication and fresh matching read-back are NOTICE, including reset to
zero. Ordinary samples are DEBUG, with fixed-point charge or explicit
unavailable value. Blocked storage, publication, reconciliation, timeout
and clock faults are ERROR with fixed reason text. A logging decision
never authorises a group change.

The isolated NUT query child redirects stdout and stderr to /dev/null
before calling libupsclient. This suppresses repeated library SSL startup
messages and arbitrary child stream text; the parent's validated result
pipe and independently enforced deadline remain authoritative. Failed
redirection fails the query. This does not claim that third-party library
syslog calls are intercepted. The parent ignores SIGPIPE so a closed
logging pipe cannot terminate it before cleanup. Diagnostic output is
still synchronous and may block if its consumer stalls, as may the local
filesystem. A bounded service-wide I/O deadline is not claimed.

## TEST-only systemd unit

The unit in `packaging/systemd/nut-group-controller.service` uses the
separate non-login `ngc:ngc` identity, not root and not the NUT driver
account. A root administrator provisions the trusted paths and puts the
publication directory in the existing NUT reader group. The controller
owns and can replace the TEST definition; the reader group may read it
but cannot change the directory or file. The state directory and record
remain private to ngc. User and directory creation are not automated at
this stage; no deployed driver is changed.

The unit explicitly starts TEST with a preceding read-only config check.
It neither permits missing-state initialisation nor automatic restart.
A first TEST bootstrap is separately authorised, not an ordinary unit
start. Type=exec reports successful process execution, not startup
reconciliation or NUT health. No capabilities or new privileges are
allowed; the system is read-only except the two dedicated TEST paths,
home is hidden, and private temporary/device namespaces are used. Standard
output/error use the journal with numeric level-prefix interpretation.
Mixed termination signals the main process first and leaves final cgroup
cleanup to systemd; the unit sets a 15-second stop timeout. A blocked
kernel filesystem may still defeat a timely exit; the unit is not a
hard real-time guarantee.

See [SYSTEMD.md](SYSTEMD.md) for acceptance before deployment. The
root-only test runs a unique temporary unit under /run with a separate
mock server and ephemeral /var/lib directory, validates the unit through
systemd-analyze, and checks startup refusal, one-time bootstrap, actual
credentials, journal priorities, group publication, reader permissions,
stop and restart. It does not install or activate the permanent unit,
connect to a real UPS, or access the existing production control file.

## Debian development package

The package builder selects the native program, checks ELF and real
libupsclient dynamic linkage, resolves library dependencies, and stages
only the binary, TEST unit, TEST conffile, documentation, GPL licence
and bilingual manual pages. It never packages state or an actual control
file; the canonical zero-group definition is provided as a documentation
example. The unit and template do not target the existing production
control UPS. No installation or service action is performed by the build.

Maintainer scripts require the dedicated ngc:ngc identity, distinct
from nut:nut, with no supplementary groups. Existing state/publication
paths are verified rather than silently repaired. The publication directory
retains its group nut for reader access. Only the conffile's access mode
and group are enforced after validating the existing root-owned regular
file. Upgrades and removal stop only this unit; removal disables it.
Install and upgrade do not start or enable it. Even purge retains its
state/publication files and account for safety; dpkg manages the conffile.
An administrator separately authorises any new TEST definition and initial
state. First package installation and integrated TEST operation with the
installed Monitor 1.1.1 passed on ngc-test-vm. Isolated LIVE publication
through real dummy-ups/upsd with the monitor in TEST passed 28 checks.
The 1.0~dev2 and subsequent packages provision both directory layouts without creating
records or definitions and retains the unchanged TEST-only unit.
Package upgrade/removal and production activation remain separate. See [PACKAGING.md](PACKAGING.md) and
[TESTING.md](TESTING.md).


Version 1.0.1 passes the explicit IGNORE_OFF_STATUS policy to the isolated
NUT reader. Only the exact OFF token is disregarded when opted in;
all other ambiguity and FSD checks remain unchanged. The state record
version binds that setting to the persisted event identity. Strict v1
records remain byte-compatible with 1.0.

## Version 1.1 status foundation (development)

`src/status_view.c` projects a const group evaluator into an inspection
view. It is independent of files, processes, NUT sockets and the wall
clock. The caller supplies the observation's monotonic clock domain;
the projection never credits elapsed time beyond the evaluator's
observed counters. It distinguishes unobserved, fresh, unknown, stale
and blocked data. Restored historical counters are distinct from a
fresh observation. It finds the next higher configured group and the
next independent time-enabled and charge-enabled rules, without
predicting which will trigger first or authorising publication.

This is only the first layer of the status command. A later stage must
design bounded local read-only telemetry with process/configuration
identity, observation age, desired/advertised/confirmed groups and
appropriate access controls. No CLI, status file, NUT protocol, durable
wire-format or service changes are introduced by this layer. The
existing production executable is unchanged.


### In-process runtime inspection

The runtime records only completed NUT attempts at the monotonic instant
used for observation. Pending polls and scheduler ticks don't update
this timestamp. Failed queries clear the last sample rather than
retaining it as current data. `ngc_runtime_inspect` combines that
diagnostic copy with a pure evaluator projection and explicitly reports
lifecycle/fault, last NUT result, age and freshness. A freshly received
NUT sample may still have unknown power or missing charge.

The evaluator's candidate group, publisher's last known file group,
server's observed group and last reconciled group remain distinct.
A restored group isn't a confirmed group until startup reconciliation.
During read-back, the last confirmation may be older than the file;
the evaluator counters can't be reported as advancing. A blocked or
stopping process cannot report advancing counters or a fresh sample.
Historical diagnostic values are not control authority. A blocked
controller does not assert a known file or confirmed group.

This is single-owner, in-process inspection only. No new NUT query,
lock, durable write, transport, on-disk status file or CLI has been
added. The mechanism for transferring a bounded diagnostic snapshot to
a local status client, including identity and access policy, remains
a separate design step.


### Status rendering and proposed local snapshot adapter

The formatter is independent of the runtime loop and doesn't query NUT,
extrapolate time or acquire locks. Durations use integer milliseconds;
charge uses integer hundredths of a percent. It labels the last known
publisher value and confirmed group as such, only displays fresh NUT
sample values, and refuses to display a progressing timer outside
fresh READY operation. Configured PLAIN and actual transport information
are separate: actual transport is currently not measured. The text is
human diagnostic output, not a machine interface.

For the standalone Linux/systemd package, the next adapter is planned
to reuse systemd RuntimeDirectory under /run (distinct TEST and LIVE
directories, private ngc ownership and administrator read access).
Use a bounded, versioned local diagnostic snapshot, atomically replaced
within that directory; no network listener, NUT protocol extension,
additional database or persistent event format is needed. The public
CLI should render from validated data, not parse the journal or infer
time from the durable record. It must validate identity (mode, source
process instance and configuration association), age using the same
monotonic clock, and reject incompatible, missing or corrupt snapshots.
It must not mistake a leftover snapshot or a dead publisher for a
running service. Normal status reads must never touch controller locks
or state/publication files. Status publishing errors must not authorise,
block, or otherwise change the shutdown policy. The exact serialization,
process identity validation, reader privileges, freshness limits and
error handling are implementation and acceptance work, not guarantees
provided by the formatter. No files or services are created by this
stage. The renderer is not yet linked into the installed program.


### Ephemeral status snapshot codec and file adapter

The diagnostic codec uses versioned, fixed-size canonical integer
fields, a distinct magic and CRC-32 for accidental error detection.
The existing canonical event-policy identity encoder and byte/CRC
helpers are reused without changing durable v1/v2 records. Diagnostic
identity has a different magic and can't be consumed as event state.
Mode, endpoints, OFF policy, thresholds, reset/freshness, transport and
poll/connect/query intervals must match the reader configuration.
Logging-only options are not part of this association. CRC isn't
authentication; trusted ownership and a private directory are required.

The record includes capture monotonic time and the source PID/start
ticks. Reading rejects future or excessively old snapshots; the
freshness limit uses the existing observation gap. Within that limit
it increases age fields and clears expired observations/advancing
markers without crediting any battery or recovery time. The codec
does not establish PID identity/liveness; the reader integration must
perform that check independently before presenting running status.

The file adapter borrows a trusted 0700 runtime directory descriptor.
The single owner writes a new 0600 regular file and atomically renames
it to status.snapshot; a pre-existing temporary entry is never opened
or removed by this adapter. In the intended systemd-managed directory
cleanup on stop/restart removes abandoned temporary entries. Readers
validate the owner/group, mode, type, link count, size and record,
without accessing the state or publication directories, and read
one complete inode even if replacement occurs during reading.
There is no fsync requirement for this disposable diagnostic file.
Write/read errors concern diagnostics only. Service wiring, source
process verification, directory provisioning and the actual status CLI
are not implemented yet; use of a trusted directory and single writer
must be enforced by that wiring.


### Foreground status integration (development)

The standalone process accepts an optional absolute `--status-dir`
with a mode-specific leaf (nut-group-controller-test or
nut-group-controller-live). It must already be private (0700), owned
by the service user/group, and be separate from state and publication
paths. Only the successfully opened runtime publishes status. It
writes at startup, completed observations, approximately once per
second while waiting, and on stop/block. Publication failures are
diagnostic warnings, with a retry and recovery notice; they don't change
the result of the evaluator or the decision/publication path. Local
filesystem calls are synchronous, so a pathological filesystem stall
can still delay the standalone loop; production integration will use
the existing systemd-managed volatile /run directory. No hard realtime
or bounded storage latency guarantee is claimed.

The reader checks the configured mode and exact relevant configuration
identity, verifies private ownership/permissions and checks age in
the shared CLOCK_MONOTONIC domain. Linux /proc supplies the source
process owner/group, executable device/inode and process start ticks.
A different executable, vanished/zombie process or differing start
ticks is rejected. This verifies the instance at inspection, not a
guarantee that the process cannot exit immediately afterwards. Root
uses the installed ngc account identity; an ordinary user can inspect
its own explicitly provisioned private fixture. No privilege elevation
or process signals are used by the status client. A proc access failure
reports unavailable status.

The default reader location is /run/nut-group-controller-test or
/run/nut-group-controller-live, selected by configuration. The
foreground publisher is explicit, so existing foreground invocations
remain valid. The development systemd unit and drop-in do not yet
pass that option or provision those directories; systemd integration,
native and installed acceptance remain pending. No new NUT protocol,
TLS implementation or persistent state format is introduced.


### systemd-managed status lifecycle (development)

The TEST unit uses RuntimeDirectory=nut-group-controller-test,
RuntimeDirectoryMode=0700 and RuntimeDirectoryPreserve=no. Its ExecStart
selects the corresponding /run path explicitly. The LIVE documentation
example resets RuntimeDirectory as well as ExecStart and ReadWritePaths
and selects only nut-group-controller-live. After resetting the list,
the drop-in explicitly reapplies mode 0700 and preserve=no: systemd
257 resets the directory mode to 0755 on an empty assignment. systemd's existing
runtime-directory facility handles creation, ownership and cleanup.
The base unit explicitly makes /run read-only with ReadOnlyPaths and
allows the selected status leaf via ReadWritePaths, because on ngc-test-vm
the separate /run mount was writable despite ProtectSystem=strict.
The LIVE drop-in replaces the complete three-path write allow-list.
No maintainer-script changes,
extra user/group, tmpfiles configuration, new service or persistent data
are required. The durable state and NUT-readable publication directories
retain their original ownership and paths.

The updated root-only fixture substitutes runtime leaves beneath
separate unique root-owned /run parents. It verifies actual process status with
root and the service account, reader exclusion, mode-specific kernel
mount access, failure/recovery, idle state preservation and runtime
cleanup/recreation. The opposite mode sentinel must remain unchanged.
Isolated real systemd TEST and LIVE acceptance passed on ngc-test-vm.
No installation or real UPS activation is performed by ordinary tests.

## Native TLS transport review (2.8.1)

The upstream [NUT v2.8.1 client implementation](https://github.com/networkupstools/nut/blob/v2.8.1/clients/upsclient.c)
and [public client header](https://github.com/networkupstools/nut/blob/v2.8.1/clients/upsclient.h)
were reviewed before enabling encrypted transport. The existing
query worker remains the sole connection owner. The native API offers
upscli_init(certverify, certpath, certname, certpasswd),
upscli_tryconnect() with UPSCLI_CONN_REQSSL and UPSCLI_CONN_CERTVERIF,
and upscli_ssl() to report an established encrypted connection.
REQSSL must be used instead of TRYSSL; verification failures must
not reach the evaluator or confirm a publication. For NSS, set
global certverify=1 as well as the connection flag: the bad certificate
callback consults the global setting or an explicit host rule.
The NSS branch calls SSL_AuthCertificate and SSL_SetURL using the
connection host, or an explicitly configured CERTHOST/host certificate
mapping. Its trust anchors come from the existing NSS certificate DB.
The OpenSSL branch of the examined v2.8.1 source sets SSL_VERIFY_PEER
but does not perform hostname matching in the connection routine.
Chain verification alone is insufficient. Do not enable the strict
mode on an unreviewed backend or label upscli_ssl() alone as authenticated.
Debian patches and the exact installed library must be validated.
The first candidate capability guard requires NUT pkg-config version
2.8.1 and NSS link flags at build time. On Linux it uses the standard
dynamic loader to inspect the actual loaded libupsclient dependency
scope for the NSS APIs used by the reviewed NUT implementation,
excluding an OpenSSL SSL_CTX_new dependency. An unknown backend,
a failed lookup, or a non-candidate build refuses strict transport
before library initialisation. NSS loaded elsewhere in the process is
not sufficient. This guard is not a runtime library version detector
or proof of certificate verification: the native positive and negative
acceptance fixture qualifies each supported build. Rebuild and rerun
native tests after changing NUT versions or TLS backends.
No direct cryptographic API calls or new TLS library dependencies are
introduced by the controller.
Prefer NSS for the first supported target provided native positive
and negative tests establish the required semantics. A future backend
or upstream version must independently pass the same contract; prefer
an upstream fix rather than adding an independent TLS stack.

Before enabling a new configuration value, test the actual native
library against isolated NUT server instances with a trusted certificate
matching the configured host, wrong name, untrusted issuer, expired
certificate, unavailable STARTTLS and interrupted handshake; verify
that failed cases send no NUT GET requests and do not fall back to PLAIN.
Keep the existing worker timeout and monotonic freshness rules.
The status reader must distinguish configured transport, successful
verified observation and missing/stale/failed observations. The choice
of trust-path syntax and identity inputs will follow existing NUT
facilities and the verified Debian backend. The native fixture also
tests a read-only public CA trust DB, separately from the server's
private key DB. Certificate verification must not require write access
to trust anchors. No TLS functionality is
enabled by this review: PLAIN remains the only accepted transport.


### TLS configuration and durable identity

The pure parser recognises NUT_TRANSPORT=TLS_REQUIRED together with
CERTPATH=/absolute/path/to/client-db, using NUT's established trust-path
terminology. The path is a canonical absolute ASCII directory path
(maximum 255 bytes; no URI, dot or empty components). Initial TLS support
uses a DNS peer name in NUT_SERVER (no IP literals or name overrides).
PLAIN refuses CERTPATH rather than ignoring it. The CLI configuration
loader validates the trust directory through `ngc_tls_trust_valid()`
before accepting TLS_REQUIRED configuration.

The durable PLAIN v1 and v2 records retain their original 3620 bytes
and exact encodings. TLS v3 is a distinct 3877-byte record, using the
same common header, policy and event fields, transport byte 1, an
appended explicit OFF policy byte and zero-padded 256-byte CERTPATH;
the checksum covers the entire record except its final CRC field.
The configured peer name and endpoint, mode, physical and control
device identities and group policy remain part of the exact identity.
The path identifies administrator-managed trust configuration, not
certificate contents: certificate renewal within the same directory
does not implicitly change the event policy. The status identity
will need the same v3 coverage before TLS activation.

The store reads only recognised record sizes, validates the exact
identity and writes only the selected canonical format. PLAIN/TLS
mismatch or a changed trust path refuses reconciliation, including
an idle record; no automatic record rewrite, erasure or downgrade
is permitted. Existing installations require an explicit reviewed
transition procedure, which must not discard an active event.


### Extended TLS diagnostic identity

The disposable status record is separate from durable event state. PLAIN
status v1 remains 3960 bytes with the original field offsets and
encoding. TLS status v2 is 4217 bytes: the shared 40-byte diagnostic
header includes version 2 and its exact length; the full 3877-byte v3
configuration identity replaces the legacy 3620-byte identity. All 37
diagnostic integers follow at the shifted offsets, then the CRC-32.
No durable event fields or durable CRC are copied into the configuration
identity, and neither diagnostic format can be restored as event state.

The status file adapter accepts only the two recognised sizes and
continues to require a private directory and regular single-link 0600
file of the expected ownership. Atomic replacement remains valid
across sizes; a reader must still match configuration, mode, age and
process identity. Transport, peer and CERTPATH mismatches refuse the
snapshot. This change only prepares diagnostic identity; it neither
asserts observed security nor enables TLS in the CLI/query worker.


### Read-only client trust and native worker

The worker now selects the required transport from the validated
configuration. On the reviewed native NSS backend it validates the
configured trust directory inside the deadline-bounded child before
opening any connection. The absolute path must satisfy the existing
trusted ancestor walk (root or service identity, no group/other
write permission, no symbolic links). The leaf must be readable and
searchable but not writable by the non-root effective service user.
Only the reviewed SQL layout is accepted: nonempty cert9.db, key4.db
and pkcs11.txt, each a readable, non-writable, trusted-owner,
single-link regular file. Missing, extra (including journals/WAL),
symbolic, hard-linked or special entries are refused. No certificate
or module-file contents are parsed by the controller. An administrator
must provision the client-only database and trusted NSS module
configuration; file metadata is not proof of certificate validity.

The configured CERTPATH remains a canonical filesystem path. The
child constructs the internal sql: URI explicitly (not dependent on
NSS_DEFAULT_DB_TYPE) and uses the existing libupsclient adapter,
requiring both encryption and peer verification. No GET can follow
failure of trust validation, connection or verification. The physical
UPS status and charge and the distinct control UPS group are read
over the same single authenticated session. Failed queries continue
to provide no usable observation; timeout and cancellation are
unchanged.

Root and the service identity are trusted principals, as in the
existing acquisition model. Certificate DB changes are an explicit
administrator operation: stop the controller before replacing or
renewing files; this metadata validation is not a defence against a
concurrent trusted administrator modifying the DB during NSS startup.
The controller does not create, repair or write trust databases.
The CLI loader accepts TLS_REQUIRED configuration after successful
trust directory validation; the actual observed transport is encoded
and presented as authenticated in status.


### Transport evidence in status

A successful native worker result carries explicit security evidence:
PLAIN (unencrypted) or TLS_VERIFIED (required TLS and verified peer).
The shared adapter establishes the reviewed verification contract before
the three queries; the worker checks upscli_ssl after the reads as
well and reports evidence only after successful disconnect/cleanup.
The bounded packet adds one byte. Its parent independently rejects
evidence that does not match the requested transport. Failed and
timed-out results clear all observation fields, including security.
The pure text parser cannot assert transport evidence.

The runtime retains the last complete observation without polling
or inferring a connection from configuration. The renderer separates
configured transport from transport observed on the last fresh query;
it does not assert that a socket is still open. Startup, stale,
timed-out, failed, stopped and blocked observations display unavailable.
A successful response missing or contradicting its security evidence
is refused by the status codec and renderer.

The disposable status record now uses PLAIN version 3 (3968 bytes)
or TLS version 4 (4225 bytes). The original identity and observation
field offsets are retained; an explicit eight-byte integer
holding measured security is appended before the CRC. Older
development snapshots v1/v2 cannot prove measured transport and are
refused, not upgraded. The next valid atomic snapshot replaces the
obsolete ephemeral file; no persistent event record, identity or
publication changes. CLI TLS activation is a separate step.


### Original NUT status diagnostics (stage 45)

The raw decoded `ups.status` string comes from the existing required
GET, not an additional poll. It carries no decision authority beyond
the already classified sample. A fixed 256-byte zero-padded ASCII
field follows the numeric fields in the worker and diagnostic snapshot;
worker packets remain smaller than PIPE_BUF. Parent and snapshot
decoder validate the raw string against the exact OFF policy and
classified power. The ephemeral status record is now PLAIN v5 (4224
bytes) or TLS v6 (4481 bytes); the previous numeric offsets and
persistent event records remain unchanged. No stale or failed raw
status is presented as current. An optional voltage GET requires a
separate reviewed deadline/freshness contract: optional diagnosis
must not degrade the core control observation.


### Stage 46a: independent voltage observation

The optional voltage reader is a distinct typed result and a separate
connection using the same PLAIN/TLS_REQUIRED verification and absolute
monotonic query deadline as the mandatory reader. It issues only a
read-only `GET VAR <physical UPS> battery.voltage` and never produces
a group observation. The voltage is bounded, canonical zero-padded
decimal text, preserving the reported digits without floating-point
conversion. A failed or unsupported reading produces no measurement.
No new connection is scheduled by the controller in this stage.

The next integration stage must maintain a separate child handle and
timestamp, allow at most one optional worker at a time, prioritise
mandatory polls/readback, cancel optional work when mandatory work is
due, never wait on the optional worker in the mandatory path, and
expire or clear unavailable voltage independently. Neither diagnostic
success nor failure may enter the evaluator or alter durable state.


### Stage 46b: optional runtime voltage scheduling and status

Only foreground runs with a successfully opened private status directory
enable optional voltage. No new configuration setting or durable policy
identity is introduced. Mandatory poll/read-back scheduling is unchanged.
The optional reader starts only after successful reconciliation, with
current mandatory data, when at least 250 ms remain before the next
mandatory poll. Attempts are separated by max(30 seconds, poll interval).
Its absolute deadline never exceeds one second from scheduling or
100 ms before the next mandatory poll (and respects the query timeout).
Any optional read still outstanding when mandatory work is due is
cancelled without waiting; nonblocking child reaping never gates a
mandatory operation. A separate PID and typed result prevent completion
from being interpreted as an evaluator observation. A pathological OS
or server delay is not a hard real-time guarantee, and optional work
is deliberately skipped or discarded under load.

Voltage age is independent of mandatory sample age, and expires after
twice the optional period. The last measurement may remain visible
during read-back if both age contracts hold; failure/cancellation, stop,
mandatory failure or an observation gap clears it. A new success after a
gap cannot revive the old voltage. The read-only snapshot appends
age, transport and exact decimal value (48 bytes), changing to PLAIN
v7 / TLS v8. The codec also ages and clears the value on read. No
event-state or publication format changes, no voltage threshold,
and no direct NUT access from the status reader.


### Stage 47: diagnostic event clock

Runtime records an observed inactive-to-active transition only after
the mandatory sample is accepted by the controller. It stores the
monotonic timestamp and an optional UTC civil-clock reading taken
at the observation, outside the durable evaluator and policy. A
failed civil-clock reading cannot affect state or group decisions.
The timestamp stays fixed across changes in host wall time; elapsed
age uses CLOCK_MONOTONIC, which on Linux excludes suspended time.

This age includes gaps in UPS observation and recovery periods during
which the controller still considers the event active. It is not
proof that the UPS spent that time on battery. Reset removes the
diagnostic clock. An active event loaded from persistent state has
unknown first observation and elapsed age; no extrapolation from
persisted observed battery milliseconds is allowed. All started and
restored events retain their existing operational semantics. The
read-only status codec appends the age-present flag, UTC seconds and
elapsed age after voltage, raising its volatile formats to v9/v10.
Durable records remain unchanged and no control code consumes these
diagnostic values.


### Stage 48: full configured thresholds and estimated time criterion

The reader already validates the exact configured policy against the
private snapshot identity. Pass that policy into the renderer rather
than copying all rules into an enlarged wire format. Share the pure
projection-based validation of next thresholds between codec and
renderer. Iterate only enabled rules above the known desired group,
displaying their configured independent criteria with explicit OR
where both apply. No threshold, elapsed counter or group is inferred
from an unknown evaluator. Output is bounded for all 255 groups.

The read process supplies the current civil UTC time (or zero when
unavailable). Only fresh, reconciled, active battery observation with
a positive next time remainder qualifies for the conditional estimate:
UTC now plus the last observed remaining battery time, rounded up to
whole seconds. Do not credit sample age, predict charge or model
network/poll timing, and do not estimate during observation loss,
read-back or recovery. A charge rule may trigger earlier. Civil-clock
failure/overflow only makes the estimate unavailable. The calculation
never enters the evaluator or any durable state, and volatile formats
v9/v10 are unchanged.
