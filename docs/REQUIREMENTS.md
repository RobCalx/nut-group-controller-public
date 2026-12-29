# Requirements — 1.0 baseline and 1.1 additions

Target: native C17 on Debian 13 with systemd. The original 1.0
requirements remain the baseline for 1.1. The client NUT Group Monitor
1.1.1 is not changed.

## Scope

Read UPS status and charge from NUT, evaluate a single central group
policy and publish the resulting integer via the existing logical NUT
control device. No local host shutdown, remote startup, UPS power switching,
or replacement of native NUT emergency shutdown/FSD. Future upstream
integration is a goal, not an accepted upstream design.

## Functional requirements

- REQ-01: Idle is group 0; configured active groups are in 1–255.
- REQ-02: Each group has a configured time-on-battery threshold and/or
  battery-charge threshold. A group qualifies if either enabled condition
  is met during confirmed battery operation; threshold equality qualifies.
- REQ-03: Publish the highest qualifying group; skipping groups is allowed.
  Never reduce an active group before a confirmed idle reset.
- REQ-04: Missing, stale, malformed or out-of-range measurements must not
  be treated as valid zero charge. A charge-reading failure alone does
  not disable time evaluation when battery status is reliably confirmed.
- REQ-05: Default reset delay is 300 seconds of confirmed continuous
  mains operation. During the recovery window, freeze the reached group
  and cumulative observed battery time. A new outage resumes the same
  event and invalidates the reset. Loss of reliable observations also
  invalidates the reset without clearing group or battery time. Reset
  does not restart hosts.
- REQ-06: Persist and restore event state safely. Restore the last durably
  confirmed group and battery time. Do not retain runtime timestamps or
  an incomplete online reset streak across process restart or reboot.
  Missing, corrupt or incompatible state must not silently reset an
  active event; require explicit reconciliation before publication.
- REQ-07: Make publication failures visible. Only an authorised, single
  publisher may update the control device. Validate records and test
  driver visibility of complete updates.
- REQ-08: TEST must not alter the production control device. LIVE requires
  explicit activation; the default installation does not start a service.
- REQ-09: Validate configuration without side effects. Provide diagnostic
  logging and read-only status/check commands as appropriate.
- REQ-10: Native NUT emergency handling remains independent. Group policy
  must not suppress, delay or replace LOWBATT/FSD behaviour.
- REQ-11: Preserve compatibility with NUT Group Monitor 1.1.1 clients.
- REQ-12: Provide native Debian packaging, systemd integration,
  English and German manuals and an offline test suite.

- REQ-13: Review and reuse established NUT functionality first; no
  independent NUT protocol or TLS implementation. Keep the reusable
  group core separate from standalone deployment adapters and minimise
  upstream integration friction. Document and review any new interface
  or dependency; upstream acceptance remains a separate decision.

- REQ-14 (1.1): Explicit required authenticated TLS through the reviewed
  native NUT library, with peer verification and no silent PLAIN fallback;
  bind transport and trust path to durable event identity.
- REQ-15 (1.1): Read-only private status projection for the running
  controller, with process/configuration identity, freshness and distinct
  group roles; raw status, optional diagnostic voltage, observed event
  age and conditional threshold estimates must not affect decisions.

## Deployment and open design questions

- Production recovery documentation and handling of stalled synchronous
  filesystem operations. TEST already has trusted configuration loading,
  monotonic scheduling, freshness limits and bounded NUT queries.
- Production directory provisioning, service activation and safe migration.
  Explicit foreground LIVE publication and mode/path separation are implemented;
  isolated native TEST and LIVE acceptance with Monitor 1.1.1 and
  subsequent 1.1 native CLI/TLS acceptance passed on ngc-test-vm.
  Actual production migration remains separate.
- Interaction with the existing upssched scripts and safe migration.
- Transport security for potential upstream contribution.

No battery percentages or group times are universally safe. Deployment
values require measured UPS runtime, load, and shutdown completion times.
