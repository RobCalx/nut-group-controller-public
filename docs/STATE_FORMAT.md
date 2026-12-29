# Event record — wire formats v1, v2 and v3

The codec is independent of files and of the system clock. It does not
persist C structs or padding and does not provide publication authority.

All integers are unsigned big-endian. PLAIN v1/v2 records are exactly
3,620 bytes; TLS_REQUIRED v3 records are exactly 3,877 bytes. The
following common fields preserve their offsets.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | ASCII magic NGCSTATE |
| 8 | 2 | Version: 1 PLAIN strict OFF, 2 PLAIN explicit IGNORE_OFF_STATUS=YES, 3 TLS_REQUIRED |
| 10 | 2 | Record length 3620 (v1/v2) or 3877 (v3) |
| 12 | 1 | Mode: TEST=0, LIVE=1 |
| 13 | 1 | Transport: PLAIN=0, TLS_REQUIRED=1 |
| 14 | 1 | Active event flag 0 or 1 |
| 15 | 1 | Current group 0–255 |
| 16 | 2 | NUT port |
| 18 | 2 | Configured group count |
| 20 | 8 | Reset threshold, milliseconds |
| 28 | 8 | Maximum observation gap, milliseconds |
| 36 | 8 | Confirmed cumulative battery time, milliseconds |
| 44 | 256 | Server name, NUL-terminated and zero padded |
| 300 | 128 | Physical UPS name, NUL-terminated and zero padded |
| 428 | 128 | Control UPS name, NUL-terminated and zero padded |
| 556 | 3060 | 255 rule slots, 12 bytes each |
| 3616 | 4 | v1/v2 only: CRC-32/ISO-HDLC over bytes 0–3615 |

In v3 the v1/v2 checksum is replaced by the TLS-specific extension:

| Offset | Bytes | Field (v3 only) |
|---:|---:|---|
| 3616 | 1 | IGNORE_OFF_STATUS: NO=0, YES=1 |
| 3617 | 256 | Canonical CERTPATH directory, NUL-terminated and zero padded |
| 3873 | 4 | CRC-32/ISO-HDLC over bytes 0–3872 |

Rule slot: group (1 byte), flags (1 byte; bit 0 time, bit 1 charge),
charge (2 bytes in hundredths of one percent), time (8 bytes in
milliseconds). Disabled fields and unused slots are all zero.

## Validation

The codec rejects unknown versions, lengths, checksums, modes and
transports; it compares the canonical configured identity byte for byte,
including group policy and all padding. An idle record must have group
and duration zero. An active record may have group zero if no enabled
time criterion already qualifies. Its nonzero group must be configured,
and its group must be at least the highest qualifying time rule.
A charge-triggered group may be higher.

The record is strict about policy, reset and freshness semantics.
Version 1 retains the exact 1.0 layout and bytes. Version 2 has the same
size and fields but denotes explicit OFF-token compatibility. The version
is part of the event identity; records are not accepted across settings,
including idle records. Older 1.0 binaries refuse version 2.
Version 3 binds TLS_REQUIRED, its configured DNS peer name, trust directory
path and explicit OFF policy. Version 1.0.1 cannot restore v3 records.
Do not copy or automatically convert records across transport or OFF
settings. TLS trust certificates themselves are not stored in the event.
Logging and non-policy network timing changes do not change identity
unless they change the effective freshness policy. Even a previously
idle record is refused after a policy identity change. Use the explicit, reviewed
[transport migration procedure](CONFIGURATION.md#transport-migration-plain--tls)
at independently verified stable idle; simply deleting the record or
forcing group zero is not such a procedure.

CRC32 detects accidental corruption, not deliberate tampering.
File ownership, access control, atomicity and durability are separate
requirements, not properties of this codec.

## Restart behaviour

A restored record has a known event state but no confirmed current UPS
status. Restore group and cumulative battery duration. Discard monotonic
timestamps and any partial online recovery interval. Start the new reset
streak only at a fresh online observation; a full new reset interval is
needed. The next valid battery sample may qualify a charge rule even
without additional elapsed time. Count battery time only between new
adjacent valid battery observations. Downtime between checkpoints is
never assumed to be confirmed battery time.

A newly initialised evaluator cannot encode an idle record without a
known observation. Even known in-memory idle does not justify
overwriting an existing external control record. The atomic file store and startup reconciliation require matching
durable state, publication file and fresh NUT read-back before evaluation
can resume. Missing/incompatible or inconsistent records are not repaired
automatically. See [architecture](ARCHITECTURE.md).

## Volatile status is not event state

The read-only 1.1 diagnostic snapshot has a distinct magic and versions
(PLAIN v9, 4296 bytes; TLS v10, 4553 bytes). It is private, ephemeral,
bound to configuration and a live process instance, and contains only
diagnostic data, including raw NUT status, optional voltage and the
first observed event time. No timestamp or voltage is added to the
durable event record. Do not use a status snapshot as event state.
