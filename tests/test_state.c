/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned passed, failed;
static const char fixture[] =
    "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
    "MODE=TEST\nGROUP 1 60 90\nGROUP 2 300 75\nGROUP 6 1800 30\n";

static void check(const char *name, bool ok)
{
    printf("%s: %s\n", name, ok ? "PASS" : "FAIL");
    if (ok)
        ++passed;
    else
        ++failed;
}

static struct ngc_config configuration(void)
{
    struct ngc_config c = {0};
    if (!ngc_config_parse(fixture, strlen(fixture), &c, NULL))
        abort();
    return c;
}

static struct ngc_group fresh(const struct ngc_config *c)
{
    struct ngc_group s = {0};
    if (!ngc_group_init(&s, &c->policy))
        abort();
    return s;
}

static enum ngc_step step(struct ngc_group *s, uint64_t now, enum ngc_power power,
                          unsigned charge)
{
    return ngc_group_step(s, now, (struct ngc_sample) {
        .power = power, .charge_valid = true, .charge_centi = charge
    });
}

static void active_fixture(const struct ngc_config *c, struct ngc_group *s)
{
    *s = fresh(c);
    step(s, 1000000, NGC_POWER_BATTERY, 7500);
    for (uint64_t t = 1005000; t <= 1060000; t += 5000)
        step(s, t, NGC_POWER_BATTERY, 7500);
}

static bool unchanged(const unsigned char *p, size_t n, unsigned char byte)
{
    for (size_t i = 0; i < n; ++i)
        if (p[i] != byte)
            return false;
    return true;
}

/* Independent nibble table CRC-32 implementation used to construct
 * malformed-but-checksummed adversarial fixtures, not to check identity.
 */
static void rechecksum(unsigned char *p)
{
    static const uint32_t table[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < NGC_STATE_SIZE - 4; ++i) {
        crc ^= p[i];
        crc = (crc >> 4) ^ table[crc & 15u];
        crc = (crc >> 4) ^ table[crc & 15u];
    }
    crc ^= UINT32_MAX;
    for (unsigned i = 0; i < 4; ++i)
        p[NGC_STATE_SIZE - 1 - i] = (unsigned char)(crc >> (8u * i));
}

static bool rejects(const struct ngc_config *c, const unsigned char *p, size_t n,
                    enum ngc_state_result expected)
{
    struct ngc_group s = fresh(c), before;
    step(&s, 0, NGC_POWER_BATTERY, 7500);
    memcpy(&before, &s, sizeof s);
    return ngc_state_restore(c, p, n, &s) == expected &&
           memcmp(&s, &before, sizeof s) == 0;
}

static void record_tests(void)
{
    struct ngc_config c = configuration();
    struct ngc_group s = fresh(&c), restored = {0};
    unsigned char b[NGC_STATE_SIZE], other[NGC_STATE_SIZE];
    memset(b, 0x5a, sizeof b);
    check("Unobserved startup cannot produce an idle record",
          !ngc_state_encode(&c, &s, b, sizeof b) && unchanged(b, sizeof b, 0x5a));
    step(&s, 0, NGC_POWER_UNKNOWN, 0);
    check("Unknown startup cannot encode", !ngc_state_encode(&c, &s, b, sizeof b));
    step(&s, 5000, NGC_POWER_ONLINE, 10000);
    check("Known idle record encodes", ngc_state_encode(&c, &s, b, sizeof b));
    static const unsigned char idle_header[] = {
        'N','G','C','S','T','A','T','E', 0,1, 0x0e,0x24,
        0,0,0,0, 0x0d,0xa5,0,3
    };
    static const unsigned char idle_crc[] = {0x13,0xcc,0x75,0x4a};
    check("Canonical v1 header and independent idle CRC32 vector",
          memcmp(b, idle_header, sizeof idle_header) == 0 &&
          memcmp(b + NGC_STATE_SIZE - 4, idle_crc, 4) == 0);
    check("Idle round trip leaves observation clock unconfirmed",
          ngc_state_restore(&c, b, sizeof b, &restored) == NGC_STATE_OK &&
          restored.known && !restored.active && !restored.seen &&
          restored.current == 0 && restored.battery_ms == 0);
    check("Restored idle produces identical canonical bytes",
          ngc_state_encode(&c, &restored, other, sizeof other) &&
          memcmp(b, other, sizeof b) == 0);

    active_fixture(&c, &s);
    check("Active fixture contains group 2 and accumulated 60 seconds",
          s.current == 2 && s.battery_ms == 60000 && s.active);
    check("Active record encodes", ngc_state_encode(&c, &s, b, sizeof b));
    static const unsigned char active_crc[] = {0x6f,0x5a,0x75,0xb7};
    check("Independent active CRC32 vector",
          memcmp(b + NGC_STATE_SIZE - 4, active_crc, 4) == 0);
    check("Active round trip preserves group and battery time",
          ngc_state_restore(&c, b, sizeof b, &restored) == NGC_STATE_OK &&
          restored.active && restored.current == 2 && restored.battery_ms == 60000 &&
          !restored.seen && restored.online_ms == 0);
    check("First observation after reboot credits no unknown time",
          step(&restored, 20, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          restored.current == 2 && restored.battery_ms == 60000);
    check("Next battery interval adds to restored duration",
          step(&restored, 5020, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          restored.battery_ms == 65000);
    check("Fresh qualifying charge can escalate restored state",
          step(&restored, 10020, NGC_POWER_BATTERY, 3000) == NGC_STEP_RAISED &&
          restored.current == 6);

    step(&s, 1065000, NGC_POWER_ONLINE, 10000);
    for (uint64_t t = 1070000; t <= 1355000; t += 5000)
        step(&s, t, NGC_POWER_ONLINE, 10000);
    check("290 seconds of online evidence before restart", s.online_ms == 290000);
    check("Frozen record ignores transient reset streak",
          ngc_state_encode(&c, &s, other, sizeof other) &&
          memcmp(b, other, sizeof b) == 0);
    check("Restart loses prior online evidence but retains event",
          ngc_state_restore(&c, other, sizeof other, &restored) == NGC_STATE_OK &&
          restored.active && restored.current == 2 && restored.battery_ms == 60000 &&
          restored.online_ms == 0);
    step(&restored, 100, NGC_POWER_ONLINE, 10000);
    for (uint64_t t = 5100; t <= 295100; t += 5000)
        step(&restored, t, NGC_POWER_ONLINE, 10000);
    check("Prior reset time cannot shorten new recovery streak",
          restored.current == 2 && restored.online_ms == 295000);
    check("Complete new 300-second streak resets",
          step(&restored, 300100, NGC_POWER_ONLINE, 10000) == NGC_STEP_RESET &&
          restored.current == 0 && restored.battery_ms == 0 && !restored.active);
    check("Reset encodes and restores as idle",
          ngc_state_encode(&c, &restored, other, sizeof other) &&
          ngc_state_restore(&c, other, sizeof other, &s) == NGC_STATE_OK && !s.active);

    s = fresh(&c);
    step(&s, 0, NGC_POWER_BATTERY, 10000);
    check("Unqualified active event at group zero remains distinguishable",
          ngc_state_encode(&c, &s, b, sizeof b) &&
          ngc_state_restore(&c, b, sizeof b, &restored) == NGC_STATE_OK &&
          restored.active && restored.current == 0);
    check("Restored group-zero event counts only newly confirmed battery time",
          step(&restored, 100, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          step(&restored, 5100, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          restored.active && restored.current == 0 && restored.battery_ms == 5000);
    check("Clock-blocked evaluator cannot encode a record",
          step(&s, 5000, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          step(&s, 4999, NGC_POWER_BATTERY, 10000) == NGC_STEP_ERROR &&
          !ngc_state_encode(&c, &s, b, sizeof b));
}

static void identity_tests(void)
{
    struct ngc_config c = configuration(), changed;
    struct ngc_group s;
    active_fixture(&c, &s);
    unsigned char b[NGC_STATE_SIZE], other[NGC_STATE_SIZE];
    if (!ngc_state_encode(&c, &s, b, sizeof b))
        abort();
    changed = c; changed.mode = NGC_MODE_LIVE;
    check("TEST record cannot restore in LIVE", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    check("Explicit LIVE state round trip remains distinct",
          ngc_state_encode(&changed, &s, other, sizeof other) &&
          ngc_state_restore(&changed, other, sizeof other, &s) == NGC_STATE_OK &&
          s.current == 2 && rejects(&c, other, sizeof other, NGC_STATE_MISMATCH));
    changed = c; changed.ignore_off_status = true;
    check("Strict v1 active record refuses changed OFF policy",
          rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    check("Opt-in v2 record retains active group and battery time",
          ngc_state_encode(&changed, &s, other, sizeof other) &&
          other[8] == 0 && other[9] == 2 &&
          ngc_state_restore(&changed, other, sizeof other, &s) == NGC_STATE_OK &&
          s.current == 2 && s.battery_ms == 60000 && !s.seen);
    check("Opt-in v2 record refuses strict configuration",
          rejects(&c, other, sizeof other, NGC_STATE_MISMATCH));
    changed = c; changed.port = 13493;
    check("Changed NUT port refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; strcpy(changed.server, "other");
    check("Changed NUT server refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; strcpy(changed.physical_ups, "other");
    check("Changed physical UPS refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; strcpy(changed.control_ups, "other");
    check("Changed control UPS refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.policy.reset_ms = 600000;
    check("Changed reset policy refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.policy.max_gap_ms = 20000;
    check("Changed freshness policy refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.policy.rules[1].time_ms = 400000;
    check("Changed time threshold refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.policy.rules[1].charge_centi = 7200;
    check("Changed charge threshold refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.policy.rules[2].group = 7;
    check("Changed group numbering refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.policy.count = 2;
    check("Changed rule count refused", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = c; changed.log_level = NGC_LOG_DEBUG; changed.log_repeat_s = 600;
    changed.connect_timeout_s = 7;
    check("Logging and connect timeout changes preserve event identity",
          ngc_state_restore(&changed, b, sizeof b, &s) == NGC_STATE_OK &&
          s.current == 2 && ngc_state_encode(&changed, &s, other, sizeof other) &&
          memcmp(b, other, sizeof b) == 0);
    changed = c; changed.policy.rules[1].time_ms = 400000;
    memset(other, 0x5a, sizeof other);
    check("Evaluator policy mismatch cannot encode or alter output",
          !ngc_state_encode(&changed, &s, other, sizeof other) &&
          unchanged(other, sizeof other, 0x5a));
    changed = c; memset(changed.server, 'x', sizeof changed.server);
    check("Unterminated server identity refused",
          !ngc_state_encode(&changed, &s, other, sizeof other));
    changed = c; changed.server[0] = '\0';
    check("Empty identity refused", !ngc_state_encode(&changed, &s, other, sizeof other));
    changed = c; changed.transport = (enum ngc_transport)1;
    check("Unsupported transport refused", !ngc_state_encode(&changed, &s, other, sizeof other));
    changed = c; changed.mode = (enum ngc_mode)99;
    check("Invalid mode refused", !ngc_state_encode(&changed, &s, other, sizeof other));
    changed = c; changed.port = 0;
    check("Invalid port refused", !ngc_state_encode(&changed, &s, other, sizeof other));
}

static void tls_identity_tests(void)
{
    struct ngc_config plain = configuration(), tls = plain, changed;
    tls.transport = NGC_TRANSPORT_TLS_REQUIRED;
    strcpy(tls.certpath, "/etc/nut/client-db");
    struct ngc_group active, restored;
    active_fixture(&plain, &active);
    unsigned char legacy[NGC_STATE_SIZE], b[NGC_STATE_TLS_SIZE], other[NGC_STATE_TLS_SIZE];
    if (!ngc_state_encode(&plain, &active, legacy, sizeof legacy) ||
        !ngc_state_encode(&tls, &active, b, sizeof b))
        abort();
    check("TLS v3 record binds transport and preserves legacy record size",
          ngc_state_record_size(&plain) == sizeof legacy &&
          ngc_state_record_size(&tls) == sizeof b && b[8] == 0 && b[9] == 3 && b[13] == 1);
    check("TLS v3 active record restores group and elapsed battery time without old clock",
          ngc_state_restore(&tls, b, sizeof b, &restored) == NGC_STATE_OK &&
          restored.current == 2 && restored.battery_ms == 60000 && !restored.seen);
    check("PLAIN and TLS records refuse cross-transport restoration",
          rejects(&tls, legacy, sizeof legacy, NGC_STATE_MISMATCH) &&
          rejects(&plain, b, sizeof b, NGC_STATE_MISMATCH));
    changed = tls; strcpy(changed.certpath, "/etc/nut/other-db");
    check("Changed TLS trust directory refuses active record", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = tls; changed.ignore_off_status = true;
    check("TLS v3 binds OFF policy explicitly",
          rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH) &&
          ngc_state_encode(&changed, &active, other, sizeof other) &&
          ngc_state_restore(&changed, other, sizeof other, &restored) == NGC_STATE_OK &&
          rejects(&tls, other, sizeof other, NGC_STATE_MISMATCH));
    changed = tls; changed.mode = NGC_MODE_LIVE;
    check("TLS v3 TEST and LIVE remain distinct", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    changed = tls; strcpy(changed.server, "different.example");
    check("Changed TLS peer name refuses active record", rejects(&changed, b, sizeof b, NGC_STATE_MISMATCH));
    check("TLS identity record cannot be restored as active state",
          ngc_state_config_identity(&tls, other, sizeof other) &&
          rejects(&tls, other, sizeof other, NGC_STATE_INVALID));
    memset(other, 0x5a, sizeof other);
    check("TLS encoder refuses legacy-sized buffer without mutation",
          !ngc_state_encode(&tls, &active, other, sizeof legacy) &&
          unchanged(other, sizeof other, 0x5a));
    bool ok = true;
    for (size_t j = 0; j < sizeof b && ok; ++j) {
        b[j] ^= 1u;
        ok = rejects(&tls, b, sizeof b, NGC_STATE_INVALID);
        b[j] ^= 1u;
    }
    check("TLS v3 checksum covers every byte", ok);
}

static void corruption_tests(void)
{
    struct ngc_config c = configuration();
    struct ngc_group s, out = {0};
    active_fixture(&c, &s);
    unsigned char b[NGC_STATE_SIZE], bad[NGC_STATE_SIZE];
    if (!ngc_state_encode(&c, &s, b, sizeof b))
        abort();
    check("NULL record rejected", rejects(&c, NULL, sizeof b, NGC_STATE_INVALID));
    check("Truncated record rejected", rejects(&c, b, sizeof b - 1, NGC_STATE_INVALID));
    check("Oversized declared record rejected", rejects(&c, b, sizeof b + 1, NGC_STATE_INVALID));
    check("NULL output refused", ngc_state_restore(&c, b, sizeof b, NULL) == NGC_STATE_INVALID);
    check("NULL config refused", ngc_state_restore(NULL, b, sizeof b, &out) == NGC_STATE_INVALID);
    check("NULL encode arguments refused",
          !ngc_state_encode(NULL, &s, bad, sizeof bad) &&
          !ngc_state_encode(&c, NULL, bad, sizeof bad) &&
          !ngc_state_encode(&c, &s, NULL, sizeof bad));
    check("Wrong encode size refused", !ngc_state_encode(&c, &s, bad, sizeof bad - 1));

    memcpy(bad, b, sizeof bad);
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof bad; ++i) {
        bad[i] ^= 1u;
        ok = ngc_state_restore(&c, bad, sizeof bad, &out) == NGC_STATE_INVALID;
        bad[i] ^= 1u;
    }
    check("Single-bit corruption in every record byte rejected", ok);

    memcpy(bad, b, sizeof bad); bad[9] = 3; rechecksum(bad);
    check("Unsupported version with valid checksum refused", rejects(&c, bad, sizeof bad, NGC_STATE_INVALID));
    memcpy(bad, b, sizeof bad); bad[11] ^= 1u; rechecksum(bad);
    check("Incorrect embedded length with valid checksum refused", rejects(&c, bad, sizeof bad, NGC_STATE_INVALID));
    memcpy(bad, b, sizeof bad); bad[14] = 2; rechecksum(bad);
    check("Invalid event flag with valid checksum refused", rejects(&c, bad, sizeof bad, NGC_STATE_INVALID));
    memcpy(bad, b, sizeof bad); bad[14] = 0; rechecksum(bad);
    check("Idle with nonzero group and duration refused", rejects(&c, bad, sizeof bad, NGC_STATE_INVALID));
    memcpy(bad, b, sizeof bad); bad[15] = 5; rechecksum(bad);
    check("Unconfigured active group refused", rejects(&c, bad, sizeof bad, NGC_STATE_INVALID));
    memcpy(bad, b, sizeof bad); bad[15] = 0; rechecksum(bad);
    check("Group cannot lag a met time threshold", rejects(&c, bad, sizeof bad, NGC_STATE_INVALID));
    memcpy(bad, b, sizeof bad); bad[299] = 1; rechecksum(bad);
    check("Noncanonical identity padding refused", rejects(&c, bad, sizeof bad, NGC_STATE_MISMATCH));
    memcpy(bad, b, sizeof bad); bad[3615] = 1; rechecksum(bad);
    check("Noncanonical unused rule data refused", rejects(&c, bad, sizeof bad, NGC_STATE_MISMATCH));
    check("Valid record still restores after all rejected records",
          ngc_state_restore(&c, b, sizeof b, &out) == NGC_STATE_OK && out.current == 2);
}

int main(void)
{
    record_tests();
    identity_tests();
    tls_identity_tests();
    corruption_tests();
    printf("\nState summary: %u passed, %u failed\n", passed, failed);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
