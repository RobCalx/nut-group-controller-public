# NUT Group Controller 1.1

Version 1.1 was released in the original private repository on
29 December 2026 after successful archive acceptance. This public
source snapshot excludes the original private release assets and
Git history. See [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md) for
historical acceptance; public-source builds require their own checks.

## Changes since 1.0.1

- Authenticated native STARTTLS via NUT 2.8.1 NSS with explicit
  TLS_REQUIRED, peer verification, administrator-managed read-only
  NSS SQL client trust and no silent downgrade. PLAIN is retained as
  an explicit unencrypted option (default for TEST).
- Read-only `--status` with private per-mode systemd runtime directory,
  verified process/configuration identity, transport evidence, group
  roles, raw UPS status, charge and independently aged optional voltage.
- Observed event start in UTC and elapsed monotonic age (unavailable
  for a restored active event), cumulative observed battery time,
  stable mains/reset counters, all remaining configured thresholds and
  a conditional UTC estimate of the next time criterion.
- PLAIN durable state v1/v2 remains byte-compatible with 1.0.1. TLS
  uses v3, bound to transport, DNS peer, trust directory and OFF
  setting. Neither transport conversion nor event reinitialisation
  is automatic; follow the reviewed idle-only migration procedure.
- TEST remains the installed default; no automatic service enable,
  start, control definition or LIVE activation. Monitor 1.1.1 and
  native NUT emergency behaviour are not changed.

## Acceptance and limitations

Stage 48 (660ad1a) passed 809 offline and 37 native CLI/transition/
outage checks on ngc-test-vm. Earlier development archives passed 16
packaged TLS/systemd checks and 13 actual upgrade/reinstall checks.
Stage 49 passed the complete ordinary-user development preflight.
RC1 passed 954 preflight check executions (including repeated package
source checks), 16 packaged TLS/systemd checks, 13 installed upgrade/
reinstall checks, downgrade to 1.0.1 and five lifecycle checks. The
pre-test snapshot was restored. The final 1.1 archive subsequently
passed 956 preflight, 16 packaged TLS/systemd, 13 actual upgrade and
reinstallation, and 6 snapshot-protected lifecycle checks: 991 total
check executions, including 31 repeated package source checks, zero
failures. Source b98152a, Debian 1.1 amd64 SHA-256
`eb21bd68a9666fea5d2a754fdd3d9fa31ae5b038ef26375b3879adab70648c30`.
Only the reviewed Debian NUT 2.8.1 NSS backend
is qualified for TLS_REQUIRED; other builds must be reviewed.
Optional voltage and all status estimates are diagnostic only.
Elapsed event age is not observed battery time; it is not restored
from persistent state. Synchronous local filesystem operations can
still delay the process; independent NUT emergency handling remains
essential. No production migration is part of the 1.1 release checks.

# NUT Group Controller 1.0.1 — release

Targeted compatibility correction for a reported Zinto D 800R/optiups
status of OB OFF while the load remains powered. IGNORE_OFF_STATUS=YES
ignores only the exact OFF token in the physical UPS status; default NO
preserves 1.0 behaviour. The option is bound to the durable record
identity (v2 when enabled, v1 otherwise). No automatic migration or
reset. Native NUT emergency handling, TEST/LIVE separation and the
300-second default recovery remain unchanged. The 523 offline and
15 native reader/CLI checks passed on ngc-test-vm, followed by six further
native checks, 46 package checks and all 108 installed integration
checks (strict and opted-in TEST/LIVE). No failures in these completed
suites. Final installed systemd regression passed 39 further checks.
Technically accepted on 28 December 2026. See TESTING.md for the
accepted archive SHA256 and upgrade details. The real UPS server has
not been migrated.

# NUT Group Controller 1.0

First release, technically accepted 28 December 2026. Independent companion to Network UPS Tools (NUT), licensed
GPL-2.0-or-later.

## Functionality

- Central shutdown groups 1–255 with time and battery-charge criteria
  combined by OR; escalation never decreases within an event.
- Freeze during mains recovery and reset only after validated continuous
  mains observation for the configured interval (default 300 seconds).
- Durable event state, atomic control-file replacement, independent NUT
  read-back and restart without replay. Missing or inconsistent state
  requires explicit operator review; no automatic initialisation or repair.
- Separate TEST and LIVE domains and an unprivileged systemd service.
  The installed unit and configuration default to TEST. The package
  never starts or enables the service or creates a control device.
- Debian package, configuration guide, and English/German man pages.
  The LIVE drop-in is an inactive documentation example.

## Acceptance and scope

Validated on ngc-test-vm with NUT 2.8.1 and Monitor 1.1.1 in TEST. Real isolated
NUT integration (TEST and LIVE), development-package upgrade/remove/
reinstall, and LIVE systemd isolation passed. Final installed release
acceptance: 90 checks passed, zero failed. See TESTING.md in the
repository for the detailed results. The accepted amd64 archive was
built from source commit 404b26a43f3fc2ef2909622dcd5cc816e2ecc6b2;
subsequent commits record acceptance and align the integration test
with the release version, without changing the shipped executable.
SHA256 of that exact archive:
`d079a172e5ee4b7631265b70a7bd0d9af7ba2f8066955e31028c9c1fa1315029`. No production UPS was switched
and no host shutdown was requested by the controller.

## Known limitations and deployment

PLAIN transport only; use a trusted restricted network. The controller
publishes a group, not a host shutdown command, and does not replace
native NUT emergency shutdown or FSD. A blocked or unavailable controller
cannot advance groups; retain an independently reviewed NUT emergency
policy. Synchronous local filesystem commits and logging can delay the
controller. Site-specific battery thresholds, runtime, NUT device setup,
old-writer retirement and rollback must be reviewed before LIVE deployment.
See PACKAGING.md and LIVE.md. No production deployment is claimed.
