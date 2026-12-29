/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "state.h"
#include "record_bytes.h"

#include <string.h>

/* Common v1/v2/v3 offsets. Reserved/unused fields and string padding are zero. */
enum {
    O_VERSION = 8, O_SIZE = 10, O_MODE = 12, O_TRANSPORT = 13,
    O_ACTIVE = 14, O_GROUP = 15, O_PORT = 16, O_COUNT = 18,
    O_RESET = 20, O_GAP = 28, O_BATTERY = 36,
    O_SERVER = 44, O_PHYSICAL = 300, O_CONTROL = 428,
    O_RULES = 556, RULE_SIZE = 12, O_CRC = 3616,
    O_TLS_OFF = O_CRC, O_TLS_CERTPATH = O_TLS_OFF + 1,
    O_TLS_CRC = O_TLS_CERTPATH + NGC_CERTPATH_MAX + 1
};
_Static_assert(O_CRC + 4 == NGC_STATE_SIZE, "v1 record size");
_Static_assert(O_TLS_CRC + 4 == NGC_STATE_TLS_SIZE, "v3 record size");
_Static_assert(O_RULES + NGC_MAX_GROUP * RULE_SIZE == O_CRC, "v1 rules");
_Static_assert(O_SERVER + NGC_HOST_MAX + 1 == O_PHYSICAL, "v1 host");
_Static_assert(O_PHYSICAL + NGC_DEVICE_MAX + 1 == O_CONTROL, "v1 physical");
_Static_assert(O_CONTROL + NGC_DEVICE_MAX + 1 == O_RULES, "v1 control");

static const unsigned char magic[8] = {'N','G','C','S','T','A','T','E'};

static bool nonempty_terminated(const char *s, size_t capacity)
{
    return s[0] != '\0' && memchr(s, '\0', capacity) != NULL;
}

bool ngc_state_config_valid(const struct ngc_config *c)
{
    return c != NULL && (c->mode == NGC_MODE_TEST || c->mode == NGC_MODE_LIVE) &&
           ngc_config_transport_valid(c) && c->port > 0 && c->port <= 65535 &&
           nonempty_terminated(c->server, sizeof c->server) &&
           nonempty_terminated(c->physical_ups, sizeof c->physical_ups) &&
           nonempty_terminated(c->control_ups, sizeof c->control_ups) &&
           strcmp(c->physical_ups, c->control_ups) != 0 &&
           ngc_policy_valid(&c->policy);
}

size_t ngc_state_record_size(const struct ngc_config *c)
{
    if (!ngc_state_config_valid(c)) return 0;
    return c->transport == NGC_TRANSPORT_TLS_REQUIRED ? NGC_STATE_TLS_SIZE : NGC_STATE_SIZE;
}

static bool same_policy(const struct ngc_policy *a, const struct ngc_policy *b)
{
    if (!ngc_policy_valid(a) || !ngc_policy_valid(b) ||
        a->count != b->count || a->reset_ms != b->reset_ms ||
        a->max_gap_ms != b->max_gap_ms)
        return false;
    for (size_t i = 0; i < a->count; ++i) {
        const struct ngc_rule *r = &a->rules[i], *q = &b->rules[i];
        if (r->group != q->group || r->use_time != q->use_time ||
            r->use_charge != q->use_charge ||
            (r->use_time && r->time_ms != q->time_ms) ||
            (r->use_charge && r->charge_centi != q->charge_centi))
            return false;
    }
    return true;
}

static bool valid_event(const struct ngc_group *s)
{
    if (!s->initialised || !s->known || s->blocked)
        return false;
    if (!s->active)
        return s->current == 0 && s->battery_ms == 0;
    bool group_found = s->current == 0;
    for (size_t i = 0; i < s->policy.count; ++i) {
        const struct ngc_rule *r = &s->policy.rules[i];
        if (r->group == s->current)
            group_found = true;
        /* Confirmed battery time must not lag a qualifying time rule. */
        if (r->use_time && s->battery_ms >= r->time_ms &&
            r->group > s->current)
            return false;
    }
    return group_found;
}

/* Write all event identity fields, not transient runtime/logging settings.
 * The record is zero-filled first, including disabled criteria and padding.
 */
static void identity(unsigned char *b, const struct ngc_config *c)
{
    const size_t size = ngc_state_record_size(c);
    const bool tls = c->transport == NGC_TRANSPORT_TLS_REQUIRED;
    memset(b, 0, size);
    memcpy(b, magic, sizeof magic);
    /* v1 bytes remain identical for strict status parsing; v2 binds opt-in. */
    ngc_record_put(b + O_VERSION, tls ? 3u : c->ignore_off_status ? 2u : 1u, 2);
    ngc_record_put(b + O_SIZE, size, 2);
    b[O_MODE] = c->mode == NGC_MODE_LIVE ? 1u : 0u;
    b[O_TRANSPORT] = tls ? 1u : 0u;
    if (tls) {
        b[O_TLS_OFF] = c->ignore_off_status ? 1u : 0u;
        memcpy(b + O_TLS_CERTPATH, c->certpath, strlen(c->certpath));
    }
    ngc_record_put(b + O_PORT, c->port, 2);
    ngc_record_put(b + O_COUNT, c->policy.count, 2);
    ngc_record_put(b + O_RESET, c->policy.reset_ms, 8);
    ngc_record_put(b + O_GAP, c->policy.max_gap_ms, 8);
    memcpy(b + O_SERVER, c->server, strlen(c->server));
    memcpy(b + O_PHYSICAL, c->physical_ups, strlen(c->physical_ups));
    memcpy(b + O_CONTROL, c->control_ups, strlen(c->control_ups));
    for (size_t i = 0; i < c->policy.count; ++i) {
        unsigned char *d = b + O_RULES + i * RULE_SIZE;
        const struct ngc_rule *r = &c->policy.rules[i];
        d[0] = (unsigned char)r->group;
        d[1] = (unsigned char)((r->use_time ? 1u : 0u) |
                               (r->use_charge ? 2u : 0u));
        ngc_record_put(d + 2, r->use_charge ? r->charge_centi : 0, 2);
        ngc_record_put(d + 4, r->use_time ? r->time_ms : 0, 8);
    }
}

bool ngc_state_config_identity(const struct ngc_config *c,
                               unsigned char *out, size_t size)
{
    if (!out || size == 0 || size != ngc_state_record_size(c))
        return false;
    identity(out, c);
    /* Keep this diagnostic identity unmistakably distinct from state. */
    memcpy(out, "NGCIDENT", sizeof magic);
    return true;
}

bool ngc_state_encode(const struct ngc_config *c, const struct ngc_group *s,
                      unsigned char *out, size_t size)
{
    if (out == NULL || size == 0 || size != ngc_state_record_size(c) ||
        s == NULL || !same_policy(&c->policy, &s->policy) || !valid_event(s))
        return false;

    unsigned char b[NGC_STATE_MAX_SIZE];
    identity(b, c);
    b[O_ACTIVE] = s->active ? 1u : 0u;
    b[O_GROUP] = (unsigned char)s->current;
    ngc_record_put(b + O_BATTERY, s->battery_ms, 8);
    ngc_record_put(b + size - 4, ngc_record_crc32(b, size - 4), 4);
    memcpy(out, b, size);
    return true;
}

enum ngc_state_result ngc_state_restore(const struct ngc_config *c,
                                       const unsigned char *record, size_t size,
                                       struct ngc_group *out)
{
    if (!record || !out || !ngc_state_config_valid(c) ||
        (size != NGC_STATE_SIZE && size != NGC_STATE_TLS_SIZE))
        return NGC_STATE_INVALID;
    const uint64_t version = ngc_record_get(record + O_VERSION, 2);
    const bool tls = size == NGC_STATE_TLS_SIZE;
    if (memcmp(record, magic, sizeof magic) != 0 ||
        (tls ? version != 3 : (version != 1 && version != 2)) ||
        ngc_record_get(record + O_SIZE, 2) != size ||
        ngc_record_get(record + size - 4, 4) != ngc_record_crc32(record, size - 4) ||
        record[O_ACTIVE] > 1 || record[O_MODE] > 1 ||
        record[O_TRANSPORT] != (tls ? 1u : 0u) ||
        (tls && record[O_TLS_OFF] > 1))
        return NGC_STATE_INVALID;
    if (size != ngc_state_record_size(c))
        return NGC_STATE_MISMATCH;

    unsigned char expected[NGC_STATE_MAX_SIZE];
    identity(expected, c);
    if (version != ngc_record_get(expected + O_VERSION, 2) ||
        memcmp(record + O_MODE, expected + O_MODE, O_ACTIVE - O_MODE) != 0 ||
        memcmp(record + O_PORT, expected + O_PORT, O_BATTERY - O_PORT) != 0 ||
        memcmp(record + O_SERVER, expected + O_SERVER, size - 4 - O_SERVER) != 0)
        return NGC_STATE_MISMATCH;

    struct ngc_group candidate = {0};
    if (!ngc_group_init(&candidate, &c->policy))
        return NGC_STATE_INVALID;
    candidate.known = true;
    candidate.active = record[O_ACTIVE] != 0;
    candidate.current = record[O_GROUP];
    candidate.battery_ms = ngc_record_get(record + O_BATTERY, 8);
    if (!valid_event(&candidate))
        return NGC_STATE_INVALID;
    /* seen, last_ms, last_power and online_ms remain unconfirmed. */
    *out = candidate;
    return NGC_STATE_OK;
}
