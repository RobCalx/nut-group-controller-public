# NUT Group Controller — Roadmap

## Version 1.0.1 (released)

Accepted release; optional OFF-status compatibility for a verified
incorrect status report. TEST/LIVE separation and durable event
handling remain unchanged. See [release notes](RELEASE_NOTES.md) and
[testing](TESTING.md).

## Version 1.1 — released on 29 December 2026

All planned work follows the [upstream integration principles](ARCHITECTURE.md#upstream-integration-principles-agreed-28-december-2026): reuse NUT facilities first, avoid parallel infrastructure and keep the reusable core separate from standalone deployment adapters.

### Read-only status command (agreed 28 December 2026)

- [x] Add a pure, read-only status projection of the group evaluator
  with observed counters, independent next thresholds, freshness and
  explicit non-advancing/stale conditions (first 1.1 development step).
- [x] Capture the completed NUT attempt, its age, controller phase and
  distinct group values in a read-only in-memory runtime inspection.
  No separate polling or extrapolated counters.
- [x] Add bounded read-only human-readable status rendering, distinguishing
  conditional observed counters, current observations and last confirmed
  groups. Transport security isn't claimed until measured.
- [x] Add an independent ephemeral snapshot codec and private atomic file
  adapter with mode/configuration identity, age checks and corruption
  detection. Reader-side source-process validation is implemented.
- [x] Implement `nut-group-controller --status` for foreground operation,
  with validated local snapshots and source process instance checks.
- [x] Integrate mode-specific systemd RuntimeDirectory provisioning and
  the explicit status publisher option into the packaged service/drop-in.
  Real isolated TEST (31 checks) and LIVE (36 checks) passed on ngc-test-vm.
- [x] Make repeated inspection practical, e.g.:

  ```sh
  watch -n 2 nut-group-controller --status
  ```

- [x] Display the mode, service/observation availability, observed power
  category, battery charge and snapshot age.
- [x] Distinguish the controller's desired group, last known published
  file group, observed NUT group and last confirmed group.
- [x] Display accumulated observed battery time, next applicable
  independent time and charge thresholds and conditional remaining
  battery time. Do not extrapolate or promise exact future transitions.
- [x] During observed mains recovery, display stable mains time,
  configured reset delay and remaining reset time.
- [x] Use trustworthy read-only telemetry from the running evaluator,
  refuse missing, stale, corrupt or unverifiable data and avoid inventing
  elapsed time across observation gaps or restart.
- [x] Repeated status queries do not acquire controller locks, initialise,
  modify state or publication files, contact NUT or execute service actions.
- [x] Document the status command and permissions in both manuals, README
  and systemd documentation; isolated native and systemd regression passed.
- [x] Accept original NUT status tokens in the read-only status command
  (stage 45 native acceptance: 799 total passed).
- [x] Optional fresh battery voltage where available (not inferred
  from battery charge). Stage 46a adds a separate diagnostic query
  primitive (792 total native acceptance). Stage 46b integrates
  best-effort idle-window scheduling, independent freshness, status codec and
  display; native CLI, TLS transition/outage and package acceptance passed.
- [x] Display first accepted event observation in UTC and monotonic elapsed
  event age separately from observed battery time (stage 47: 836 checks
  passed on ngc-test-vm). Restored active events have no inferred start.
- [x] Display all subsequent configured thresholds and a conditional
  UTC estimate for the next time criterion (stage 48: 846 checks
  passed on ngc-test-vm). Estimate uses the last observed remaining
  battery time and current host wall time, never an exact transition
  promise or extrapolated observed counter.
- [x] Show actual authenticated transport independently of configured
  transport; see TLS work below.
- [x] Accept concurrent-reader probes during live snapshot replacement
  in PLAIN and verified TLS on ngc-test-vm (commit 27af6e1, 745 checks passed).
- [x] Accept observation loss and verified recovery during an active
  TLS event (stage 41, commit 6c578a1: 10 passed).
- [x] Accept root and service-user status using the actual packaged
  binary and isolated systemd unit (stage 42, commit 704af92: 16 passed).
- [x] Accept actual upgrade and reinstall on ngc-test-vm (stage 43, commit
  f25ec2a: 13 passed); removal/purge/downgrade are separate.

### Authenticated TLS transport (agreed 28 December 2026)

- [x] Review the native NUT 2.8.1 STARTTLS/libupsclient client API and
  both upstream backend implementations. See the transport review in
  [ARCHITECTURE.md](ARCHITECTURE.md#native-tls-transport-review-281).
- [x] Confirm the actual Debian 2.8.1-5+deb13u1 libupsclient backend is
  NSS on ngc-test-vm. The certificate utility must be installed for testing.
- [x] Prove certificate trust and hostname verification using the isolated
  native test target before enabling TLS_REQUIRED. ngc-test-vm: 9 passed,
  0 failed on Debian NUT 2.8.1 NSS. No separate TLS protocol or trust
  infrastructure.
- [x] Accept the shared native connection adapter with the real TLS and
  PLAIN fixtures. ngc-test-vm: 634 offline checks, TLS 9, native NUT 11,
  native runtime 1; all passed.
- [x] Accept the conservative native backend guard and read-only NSS
  client trust DB fixture. ngc-test-vm: 635 offline, TLS 11, native NUT 11,
  native runtime 1; all passed.
- [x] Accept staged TLS syntax and exact durable transport identity.
  Legacy PLAIN v1/v2 records stay byte-compatible; TLS v3 binds the
  configured server name, trust path and OFF handling. ngc-test-vm: 664
  offline checks, TLS 11, native NUT 11, native runtime 1; all passed.
- [x] Accept the extended TLS status identity and atomic snapshot adapter.
  PLAIN status v1 remains unchanged; TLS status v2 binds the full v3
  configuration identity. ngc-test-vm: 680 offline checks, TLS 11, native
  NUT 11, native runtime 1; all passed.
- [x] Accept the read-only NSS SQL trust directory guard and staged
  TLS worker in both modes with separate physical and control UPS
  devices. ngc-test-vm: 696 offline checks, TLS 18, native NUT 11, native
  runtime 1; all passed after the fixture-base fix f1bc3ac.
- [x] Accept actual transport evidence through the worker packet,
  ephemeral status codec v3/v4 and status renderer. ngc-test-vm: 741
  checks passed (711 offline, TLS 18, native NUT 11, native runtime 1).
- [x] Activate TLS_REQUIRED with read-only NSS trust directory validation
  and qualified-backend preflight before opening state. Status remains
  independent of TLS preflight. PLAIN remains the default.
- [x] Exercise and accept the documented PLAIN→TLS transition procedure
  for existing installations on ngc-test-vm with `make test-transition-native`
  (8 checks passed); see
  [CONFIGURATION.md](CONFIGURATION.md#transport-migration-plain--tls).
  No automatic conversion or activation.
- [x] Accept the strengthened bidirectional PLAIN↔TLS transition test on
  ngc-test-vm, including the stopped-state idle guard and restart.
  Commit 7f97046: 724 offline and 19 native transition checks passed.
- [x] Full native regression and Debian archive acceptance on ngc-test-vm
  (commit 00a8805, 39 native and 50 package checks; all passed).
  Installed-package/service acceptance was a separate subsequent gate.
- [x] Implement explicit encrypted transport for the controller's NUT
  queries, including physical UPS observations and control-device
  read-back. Retain explicit PLAIN operation where intentionally
  configured. TLS_REQUIRED is now accepted by the CLI with trust
  validation; native acceptance on ngc-test-vm is complete.
- [x] Require encryption and peer certificate/identity verification in
  the required-TLS mode. Refuse unavailable TLS, invalid or expired
  certificates, untrusted issuers, identity mismatch and handshake
  failures; no silent or automatic plaintext fallback.
- [x] Refuse failed or unverified transport as a valid UPS observation
  or publication confirmation at the shared NUT worker boundary.
- [x] Exercise the running TLS controller through observation loss and
  verified mains recovery during an active event, preserving freshness,
  durable state and publication rules in isolated acceptance
  (`make test-tls-outage-native`; ngc-test-vm: 10 passed, commit 6c578a1).
  The outage followed confirmed publication, not pending read-back.
- [x] Report configured transport separately from actual verified
  transport in the status command and useful diagnostics without
  disclosing private keys or credentials.
- [x] Document trust provisioning, certificate renewal and supported
  NUT configurations; test trusted TLS, failure cases, reconnect,
  both modes and compatibility with intentional PLAIN operation.
  English and German manuals and Debian archive checks passed.
- [x] Verify packaged TLS preflight, service permissions and
  administrator status reading using an extracted archive and isolated
  actual systemd unit on ngc-test-vm (stage 42, commit 704af92: 16 passed).
- [x] Verify actual v1.1 upgrade from 1.0.1 and identical-archive
  reinstall on ngc-test-vm, preserving configuration, inactive/disabled
  units, empty durable domains and the existing monitor (stage 43,
  commit f25ec2a: 13 passed).
- [x] RC1 removal/purge/downgrade lifecycle accepted in snapshot-protected
  ngc-test-vm; all NUT services stopped and original snapshot restored.
  The exact final 1.1 archive also passed all 6 lifecycle checks.

### Release gates (feature freeze)

See [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md). No further
functional additions in 1.1. Native feature acceptance is complete;
the full development preflight passed on ngc-test-vm (stage 49: 948
check executions). RC1 passed full preflight, exact-archive TLS/systemd,
upgrade/reinstall, downgrade and complete snapshot lifecycle. Stage
51 accepted the exact final archive (991 check executions, zero
failures). The maintainer approved release v1.1 on source b98152a
and published the Debian archive and checksum in the original
private repository. This public source snapshot is the starting point
for future development. Production deployment remains separate.

### Battery charge confirmation (post-1.1 proposal for discussion)

A real Zinto D 800R/optiups TEST observation showed a fast voltage-derived
charge drop at the transition to battery and subsequent recovery while
still on battery. Consider an opt-in continuous below-threshold
confirmation period (e.g. `CHARGE_CONFIRM_DELAY`). The default,
duration, policy identity, timer behaviour on stale/invalid input and
emergency handling must be reviewed before implementation. Existing
time thresholds and independently reviewed NUT critical shutdown
must not be delayed by charge confirmation.

## Version 1.2 — planned

- [ ] Add an optional remaining-runtime criterion using NUT's existing
  `battery.runtime` variable where supported. Preserve time-on-battery
  and charge criteria; define the exact OR and validity/freshness rules
  before implementation. Missing or unsupported runtime must not be
  interpreted as zero remaining runtime. Do not duplicate UPS-driver
  battery runtime calculations. Runtime is explicitly outside 1.1.

Roadmap items are not released merely by listing them here.
