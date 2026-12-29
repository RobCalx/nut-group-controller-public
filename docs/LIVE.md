# LIVE publication — deployment prerequisites

The controller can publish an actual `shutdown.group` definition through
explicit foreground LIVE operation. This can cause connected LIVE monitors
to execute shutdown actions. Do not use a production endpoint in development
tests. The shipped systemd service defaults to TEST, and the 1.0 package
provisions separate LIVE directories without activating them.
Development package lifecycle acceptance passed on ngc-test-vm (28 checks).

## Mode separation

| | TEST | LIVE |
|---|---|---|
| CLI | `--run-test` | `--run-live` |
| Configuration | MODE=TEST | MODE=LIVE, explicit NUT_TRANSPORT=PLAIN or TLS_REQUIRED |
| Installed state | /var/lib/nut-group-controller/test/state | /var/lib/nut-group-controller/live/state |
| Installed publication directory | /var/lib/nut-group-controller/test/publish | /var/lib/nut-group-controller/live/publish |
| Publication filename | control.test.dev | control.dev |
| Lock and temporary leaf | control.test.lock / control.test.tmp | control.lock / control.tmp |

LIVE requires explicit existing sibling live/state and live/publish paths.
TEST rejects those reserved LIVE paths. Neither mode creates its control
definition, and neither mode restores an event with the other mode's
record. Both use the same event rules, durable-before-publication ordering,
fresh read-back and fail-closed reconciliation. Log prefixes identify the
requested mode. The service identity must not be root. Trusted ancestry,
state owner/group/mode and publication file owner/group/mode are checked.
Root and same-UID processes remain trusted; these are not isolation against
a malicious process with the controller's privileges.

## Before deployment

- Isolated native LIVE acceptance through real dummy-once and upsd with
  Monitor 1.1.1 in TEST passed all 28 checks on ngc-test-vm (Stage 15 in
  [TESTING.md](TESTING.md)). Keep production monitor actions disabled
  during development.
- The 1.0~dev2 package lifecycle and explicit LIVE systemd example
  passed on ngc-test-vm (28 and 22 checks respectively). LIVE must not
  become the installation default. Final installed 1.0 acceptance also
  passed all 90 isolated integration and systemd checks on ngc-test-vm.
- On the actual NUT server, plan a maintenance window, preserve existing
  configuration and verify stable utility power and group zero. Review
  measured UPS runtime and the local shutdown group policy.
- Replace only the old group-publication mechanism; ensure that no legacy
  timer/script or second publisher can write the new production definition.
  The native NUT emergency path (LOWBATT/FSD and UPS handling) remains
  independent and must not be disabled by this migration.
- Verify the production dummy-once device reads the new file and that the
  fresh advertised value matches durable state. Do not initialise over
  an active event or blindly copy old state. Review reconciliation and
  rollback before activating any production LIVE clients.

The current implementation uses synchronous local file commits and logging;
a stalled filesystem can delay the process. A failure blocks further
publication rather than inferring a reset. Native NUT emergency handling
is outside this controller. In 1.1, TLS_REQUIRED enables authenticated
native STARTTLS on the reviewed NUT 2.8.1 NSS backend; failures are
not silently downgraded to PLAIN. PLAIN is not authenticated transport
and is suitable only on an appropriately trusted, restricted network.
See [TLS.md](TLS.md) for administrator trust provisioning and
[CONFIGURATION.md](CONFIGURATION.md#transport-migration-plain--tls) for
the separately reviewed idle-only transition.

## Explicit systemd activation design

The source example [live.conf.example](../packaging/systemd/live.conf.example)
is an administrator opt-in. The 1.0 package includes it only under
`/usr/share/doc/nut-group-controller/examples/live.conf.example`,
not in an active systemd drop-in directory. A future
reviewed deployment can place it as a named drop-in for the same
`nut-group-controller.service`. It clears the TEST ExecStart and
ReadWritePaths and RuntimeDirectory lists before selecting the LIVE
command, LIVE paths and private /run/nut-group-controller-live directory.
The base unit's ReadOnlyPaths=/run remains in force, with the selected
LIVE runtime directory as the sole explicit writable /run exception.
The drop-in explicitly sets RuntimeDirectoryMode=0700 after resetting
RuntimeDirectory (systemd 257 resets the directory mode to 0755),
and reasserts RuntimeDirectoryPreserve=no. In 1.1, systemd removes this volatile directory on stop; the
LIVE status reader validates data without accessing the TEST directory.
The base unit's non-root identity, sandbox and Restart=no remain in force.
It does not initialise state. MODE=LIVE must be set explicitly in the
validated configuration. Stop any other controller instance and disable
the old group writer before such activation.

For rollback, stop the controller and remove only the administrator's
LIVE drop-in, then reload systemd and restore the appropriate reviewed
configuration. Changing the driver path or returning to the old writer
requires a separate coordinated procedure at confirmed stable idle/group
zero; never discard an active event or initialise over it. The regular
service remains TEST by default. See [Stage 18](TESTING.md#stage-18-explicit-live-systemd-activation)
for isolated acceptance. Do not apply the example to the production NUT
server before the reviewed migration.

Version 1.0.1 introduces the opt-in `IGNORE_OFF_STATUS` compatibility
setting for verified incorrect OFF flags. Default NO preserves the 1.0
behaviour and existing strict records. Do not change the setting on an
existing event domain without a reviewed migration; see CONFIGURATION.md.
