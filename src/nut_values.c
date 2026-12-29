/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "nut.h"
#include <string.h>

static bool token_is(const char *p, size_t n, const char *word)
{
    return strlen(word) == n && memcmp(p, word, n) == 0;
}

static bool power_value(const char *p, bool ignore_off_status, enum ngc_power *out)
{
    if (p == NULL || strlen(p) > 255)
        return false;
    bool ol = false, ob = false, uncertain = false, fsd = false, seen = false;
    while (*p != '\0') {
        if (*p == ' ') { ++p; continue; }
        const char *start = p;
        while (*p != '\0' && *p != ' ') {
            if ((unsigned char)*p < 33 || (unsigned char)*p > 126)
                return false;
            ++p;
        }
        size_t n = (size_t)(p - start);
        seen = true;
        if (token_is(start, n, "OL")) ol = true;
        else if (token_is(start, n, "OB")) ob = true;
        else if (token_is(start, n, "FSD")) fsd = true;
        else if ((token_is(start, n, "OFF") && !ignore_off_status) ||
                 token_is(start, n, "WAIT") ||
                 token_is(start, n, "CAL") || token_is(start, n, "BYPASS"))
            uncertain = true;
        /* Additional NUT status tokens do not identify input line status. */
    }
    *out = NGC_POWER_UNKNOWN;
    if (!uncertain && ol != ob) {
        if (ob) *out = NGC_POWER_BATTERY;
        else if (!fsd) *out = NGC_POWER_ONLINE;
    }
    return seen;
}

bool ngc_nut_raw_status_matches(const char raw[NGC_NUT_STATUS_CAPACITY],
                                bool ignore_off_status, enum ngc_power expected)
{
    enum ngc_power power;
    return ngc_nut_raw_status_valid(raw, true) &&
           power_value(raw, ignore_off_status, &power) && power == expected;
}

static bool integer(const char **p, unsigned max, unsigned *out)
{
    const char *s = *p;
    if (*s < '0' || *s > '9')
        return false;
    unsigned n = 0;
    while (*s >= '0' && *s <= '9') {
        unsigned d = (unsigned)(*s++ - '0');
        if (d > max || n > (max - d) / 10u)
            return false;
        n = n * 10u + d;
    }
    *p = s;
    *out = n;
    return true;
}

static bool charge_value(const char *p, unsigned *out)
{
    unsigned whole, fraction = 0, digits = 0;
    bool remainder = false;
    if (p == NULL || strlen(p) > 63 || !integer(&p, 100, &whole))
        return false;
    if (*p == '.') {
        ++p;
        if (*p < '0' || *p > '9')
            return false;
        while (*p >= '0' && *p <= '9') {
            unsigned d = (unsigned)(*p++ - '0');
            if (digits < 2) {
                fraction = fraction * 10u + d;
                ++digits;
            } else if (d != 0) remainder = true;
        }
    }
    if (*p != '\0' || (whole == 100 && (fraction != 0 || remainder)))
        return false;
    while (digits < 2) { fraction *= 10u; ++digits; }
    /* Round up to avoid triggering a <= threshold prematurely. */
    *out = whole * 100u + fraction + (remainder ? 1u : 0u);
    return true;
}

bool ngc_nut_parse_with_policy(const char *status, const char *charge, const char *group,
                               bool ignore_off_status, struct ngc_nut_snapshot *out)
{
    if (out == NULL)
        return false;
    *out = (struct ngc_nut_snapshot){0};
    struct ngc_nut_snapshot s = {0};
    if (!power_value(status, ignore_off_status, &s.sample.power) ||
        group == NULL || strlen(group) > 63 ||
        !integer(&group, NGC_MAX_GROUP, &s.published_group) ||
        *group != '\0')
        return false;
    memcpy(s.raw_status, status, strlen(status) + 1u);
    s.sample.charge_valid = charge_value(charge, &s.sample.charge_centi);
    *out = s;
    return true;
}

bool ngc_nut_parse(const char *status, const char *charge, const char *group,
                   struct ngc_nut_snapshot *out)
{
    return ngc_nut_parse_with_policy(status, charge, group, false, out);
}


bool ngc_nut_voltage_valid(const char value[NGC_NUT_VOLTAGE_CAPACITY])
{
    if (!value) return false;
    bool ended = false, dot = false, digit = false;
    for (size_t i = 0; i < NGC_NUT_VOLTAGE_CAPACITY; ++i) {
        char c = value[i];
        if (c == 0) ended = true;
        else if (ended) return false;
        else if (c >= '0' && c <= '9') digit = true;
        else if (c == '.' && !dot && digit) { dot = true; digit = false; }
        else return false;
    }
    return ended && digit;
}
