# Configuration

See [example configuration](../conf/nut-group-controller.conf.example).
This is a test fixture, not a production shutdown policy. The parser
is independent of file access. The default check path is
`/etc/nut/nut-group-controller.conf`; the foreground executable is supplied in the Debian package.

## Syntax

One `KEY=VALUE` or `GROUP number seconds percent` directive per line.
Keys are case-sensitive. Spaces and tabs are accepted, as are blank
lines, LF/CRLF and a final line without a newline. A `#` starts a
comment; UTF-8 bytes are permitted in comments, not in directives.
Names accept unquoted or double-quoted literal values; no shell
expansion, escapes or commands are supported. Singleton settings may
not be repeated. Maximum input is 65,536 bytes and maximum line content
is 512 bytes, excluding the line ending. Embedded NUL and non-printing
control characters, other than tabs and line endings, are rejected.

| Setting | Default | Rules |
|---|---|---|
| NUT_SERVER | Required | Literal host/address, up to 255 bytes; separate port |
| NUT_PORT | 3493 | 1–65535 |
| NUT_TRANSPORT | PLAIN | Explicitly required for LIVE; TLS_REQUIRED requires CERTPATH and a valid NSS trust database |
| IGNORE_OFF_STATUS | NO | YES only for a verified incorrect OFF flag from the physical UPS |
| PHYSICAL_UPS | Required | Literal simple NUT device name |
| CONTROL_UPS | Required | Different from physical UPS |
| MODE | Required | TEST or LIVE |
| INTERVAL | 5 | Polling seconds, 1–86400 |
| CONNECT_TIMEOUT | 5 | Seconds, 1–86400 |
| QUERY_TIMEOUT | 10 | Seconds, 1–86400 |
| RESET_DELAY | 300 | Positive whole seconds |
| MAX_SAMPLE_GAP | INTERVAL + QUERY_TIMEOUT | Positive whole seconds, at least INTERVAL |
| LOG_LEVEL | INFO | ERROR, WARNING, INFO or DEBUG |
| LOG_REPEAT_INTERVAL | 300 | Seconds, 1–86400 |

Hosts begin with a letter, digit or colon and use ASCII letters, digits,
dot, hyphen, underscore, colon or percent. Device names begin with a
letter or digit, use letters, digits, dot, hyphen or underscore, and
are at most 127 bytes. These are lexical checks, not DNS lookup,
IP address validation or proof that NUT recognises a device. Modes
and other scalar options do not accept quoted values.

## Group rules

```text
GROUP 1 60 90
GROUP 2 300 75
GROUP 3 - 65.25
GROUP 4 1500 -
```

Time and charge have OR semantics. A dash disables that criterion;
both may not be disabled. Time is a nonnegative whole number of seconds;
enabled zero qualifies immediately during confirmed battery operation.
Charge accepts 0–100 inclusive with up to two fractional digits,
converted exactly to hundredths of one percent. No exponents,
locale-dependent commas or signed values are accepted. Time and reset
values must fit in unsigned 64-bit milliseconds. Groups must be in
strictly ascending order, 1–255, with nondecreasing enabled time
thresholds and nonincreasing enabled charge thresholds. At least one
group is required; sparse groups and equal thresholds are valid.

Invalid input leaves the previous configuration untouched. Errors
carry a class and 1-based line number (0 for whole-document errors).
Parsing itself performs no real network access, publication, local
shutdown or mode activation. The example's times and percentages have not been
verified against an actual UPS or site.

## Command line and mode-specific paths

```text
nut-group-controller --check-config [--config ABSOLUTE_PATH]
nut-group-controller --check-idle-state --config ABSOLUTE_PATH --state-dir ABSOLUTE_PATH
nut-group-controller --run-test --config ABSOLUTE_PATH
    --state-dir ABSOLUTE_PATH --publish-dir ABSOLUTE_PATH [--initialise]
nut-group-controller --run-live --config ABSOLUTE_PATH
    --state-dir ABSOLUTE_PATH --publish-dir ABSOLUTE_PATH [--initialise]
```

The check is read-only and accepts valid TEST or LIVE configuration;
checking LIVE syntax does not activate LIVE. For TLS_REQUIRED run the check
as the actual unprivileged service identity (installed service, from a root shell: `runuser -u ngc --
/usr/sbin/nut-group-controller --check-config`). It verifies backend eligibility and
read-only trust directory metadata, not database contents or the peer.
`--status` does not perform those checks and does not query NUT.
The requested start mode must
match MODE in the configuration, and both modes refuse root. LIVE is for
isolated acceptance until a reviewed site migration. All run
paths must be explicit, existing, absolute and free of symlinks,
empty, dot or dot-dot components. Every ancestor must be root- or
service-user-owned without group/other write permission (including
sticky directories: do not use /tmp). The configuration must be a
single-linked regular file owned by root or the service user, not
writable by group/other. Use an appropriately secured private directory
under the development user's home rather than a group-writable checkout.

- State directory: service UID/GID, mode 0700.
- Separate publication directory: service UID, intended NUT reader GID,
  mode 2750 (setgid).
- Existing TEST definition `control.test.dev`: service UID, reader GID,
  mode 0640, single link, canonical content:

```text
device.mfr: Local
device.model: Shutdown Group Controller
ups.status: OL
shutdown.group: 0
```

Use a separate TEST NUT device which reads that file, not the existing
production control device. Never overwrite an existing event to
initialise. `--initialise` permits a missing event record to be created
only after the existing zero mode-specific file and a freshly confirmed online
zero advertised group agree. It does not repair corrupt records, reset
existing events or create the target file. After the first successful
initialisation, omit the flag for normal restart. The installed unit defaults to TEST; see [SYSTEMD.md](SYSTEMD.md). LOG_LEVEL and LOG_REPEAT_INTERVAL control the foreground diagnostics.

LIVE uses an existing canonical `control.dev` instead of `control.test.dev`,
and requires separate sibling directories ending in `/live/state` and
`/live/publish`. TEST cannot select these reserved paths. The record's mode
is part of its identity; never copy a TEST record to LIVE. For the proposed
production layout and migration requirements see [LIVE.md](LIVE.md).

## Diagnostic levels

| LOG_LEVEL | Included priorities |
|---|---|
| ERROR | Error (3) |
| WARNING | Error, warning (4) |
| INFO | Error, warning, notice (5), information (6) |
| DEBUG | All of the above and debug (7) |

INFO is the recommended normal operating level. It logs power transitions,
publication and read-back, but not every unchanged snapshot. DEBUG adds
individual observations. The first occurrence of each persistent warning
is immediate; subsequent messages use LOG_REPEAT_INTERVAL (default 300
seconds), independently for unavailable NUT communication, uncertain power
status and unavailable charge on battery. Recovery notices are immediate.
A warning can recur immediately after it has cleared. Logging does not
alter the group policy, recovery delay or persistence. Foreground stderr
uses systemd-compatible numeric priority prefixes, not a separate syslog
transport. See [SYSTEMD.md](SYSTEMD.md) for the supplied TEST service.

## OFF status compatibility (1.0.1)

Some devices, including a reported Zinto D 800R using optiups, advertise
`OB OFF` while the load remains powered. The native NUT `OFFDURATION -1`
setting affects upsmon, not this controller. For a verified affected
installation only, set `IGNORE_OFF_STATUS=YES`. The default NO retains
strict 1.0 behaviour. YES ignores only the exact OFF token in power
classification; OB OFF and OB LB OFF indicate battery, OL OFF indicates
mains. OFF alone, OL OB OFF, WAIT, CAL, BYPASS and OL with FSD cannot prove
recovery. The normal full recovery delay and fresh-observation rules
still apply. Other NUT handling and native emergency shutdown are unchanged.

Changing this option changes the persistent event identity. Strict records
in PLAIN mode remain byte-compatible with 1.0; opted-in PLAIN records
use wire version 2. TLS_REQUIRED uses version 3 and binds the OFF
setting in its TLS-specific identity.
The controller refuses a record of the opposite setting even if idle.
Never delete, convert or reset an active record to change the option.
Choose it before initialising a new mode domain; an existing domain
requires a separately reviewed migration. See [STATE_FORMAT.md](STATE_FORMAT.md).

## Transport migration (PLAIN ↔ TLS)

The durable event record binds the exact transport identity: PLAIN records
(v1/v2) and TLS records (v3) are not interchangeable. The controller
refuses reconciliation across transports, including idle records, and
never automatically converts, rewrites, erases or downgrades a record.
Changing transport on an existing event domain therefore requires the
following reviewed administrator procedure. There is no automatic
conversion or activation.

A transport change is permitted only at confirmed stable idle. Keep the
native NUT emergency shutdown path independent, and prevent any other
controller or automatic restart from accessing the domain throughout the
procedure. LIVE requires separate site-specific review; this procedure
is exercised only in isolated TEST acceptance.

1. With the old configuration and controller **still running**, use
   `nut-group-controller --status` to confirm a ready controller, fresh
   mains observation, idle event, confirmed group zero and no pending
   read-back. If an event is active, wait for the full confirmed reset;
   never force group zero.
2. Stop the controller cleanly and prevent restart. With the **unchanged
   old configuration**, run as the service user:

   ```sh
   nut-group-controller --check-idle-state --config ABSOLUTE_OLD_CONFIG \
       --state-dir ABSOLUTE_STATE_DIR
   ```

   It acquires the existing state lock exclusively and reads the validated
   persisted record, without creating files, contacting NUT or modifying
   anything. A busy, missing, mismatched, unsafe, active or interrupted
   state is refused. It does not confirm mains or publication; ensure
   the existing mode-specific definition and NUT advertised group are
   both zero, using independent read-only checks. If any check fails or
   the UPS is not on mains, stop the migration. `--status` cannot be used
   after the controller stops.
3. For TLS, provision the administrator-managed read-only NSS SQL trust
   database and new configuration (`NUT_TRANSPORT=TLS_REQUIRED`, `CERTPATH`
   and DNS peer name in `NUT_SERVER`). For PLAIN, explicitly configure
   `NUT_TRANSPORT=PLAIN` and remove CERTPATH. Check the new configuration
   as the service identity with `--check-config`. TLS preflight does not
   authenticate the peer.
4. Securely move the verified old `controller.state` out of the state
   directory to a private administrator backup location. Leave
   `controller.lock` in place. Do not delete the record or overwrite any
   existing backup.
5. Start with the new configuration and explicit `--initialise`. It may
   create a new record only after the existing zero publication definition
   and a fresh confirmed online group-zero NUT observation agree.
6. Verify with `--status` that the controller is ready, the event is idle,
   the confirmed group is zero and the **observed** transport is the
   intended one (verified peer for TLS). Keep the backup outside the state
   directory. Subsequent restarts omit `--initialise`.

Rollback (TLS → PLAIN) requires the same idle checks, preserving the TLS
record as a distinct backup and creating a fresh PLAIN record. Never copy
records between transports, modes (TEST/LIVE) or event domains, and never
restore an old record over a newer one. A failed migration requires
administrator investigation; it is not permission to discard active state.

See [TLS.md](TLS.md) for administrator provisioning of the NSS client
trust database and certificate renewal.
