/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "config.h"

#include <string.h>

enum key {
    K_SERVER, K_PORT, K_TRANSPORT, K_PHYSICAL, K_CONTROL, K_INTERVAL,
    K_CONNECT, K_QUERY, K_RESET, K_GAP, K_MODE, K_LEVEL, K_REPEAT, K_IGNORE_OFF, K_CERTPATH, K_COUNT
};

static const char *const keys[K_COUNT] = {
    "NUT_SERVER", "NUT_PORT", "NUT_TRANSPORT", "PHYSICAL_UPS",
    "CONTROL_UPS", "INTERVAL", "CONNECT_TIMEOUT", "QUERY_TIMEOUT",
    "RESET_DELAY", "MAX_SAMPLE_GAP", "MODE", "LOG_LEVEL",
    "LOG_REPEAT_INTERVAL", "IGNORE_OFF_STATUS", "CERTPATH"
};

static bool space(char c) { return c == ' ' || c == '\t'; }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool alpha(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static char *trim(char *s)
{
    while (space(*s))
        ++s;
    size_t n = strlen(s);
    while (n > 0 && space(s[n - 1]))
        s[--n] = '\0';
    return s;
}

static bool uint_value(const char *s, uint64_t max, uint64_t *value)
{
    uint64_t n = 0;
    if (!digit(*s))
        return false;
    for (; *s != '\0'; ++s) {
        if (!digit(*s))
            return false;
        uint64_t v = (uint64_t)(*s - '0');
        if (v > max || n > (max - v) / 10)
            return false;
        n = n * 10 + v;
    }
    *value = n;
    return true;
}

/* Exact decimal fixed-point percentage; no floating point or locale. */
static bool charge_value(const char *s, unsigned *out)
{
    if (!digit(*s))
        return false;
    unsigned whole = 0;
    for (; digit(*s); ++s) {
        whole = whole * 10u + (unsigned)(*s - '0');
        if (whole > 100)
            return false;
    }
    unsigned fraction = 0;
    if (*s == '.') {
        ++s;
        if (!digit(*s))
            return false;
        fraction = (unsigned)(*s++ - '0') * 10u;
        if (digit(*s))
            fraction += (unsigned)(*s++ - '0');
    }
    if (*s != '\0' || (whole == 100 && fraction != 0))
        return false;
    *out = whole * 100u + fraction;
    return true;
}

static bool seconds_value(const char *s, uint64_t *ms, bool nonzero)
{
    uint64_t n;
    if (!uint_value(s, UINT64_MAX / 1000, &n) || (nonzero && n == 0))
        return false;
    *ms = n * 1000;
    return true;
}

static bool small_seconds(const char *s, unsigned *out)
{
    uint64_t n;
    /* Bound polling, query and logging settings to one day per operation. */
    if (!uint_value(s, 86400, &n) || n == 0)
        return false;
    *out = (unsigned)n;
    return true;
}

/* Host/device names are literal, not shell syntax or NUT endpoints.
 * A separate port field is used; IPv6 addresses may contain colons.
 */
static bool name_value(char *s, char *out, size_t capacity, bool host)
{
    size_t n = strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        s[n - 1] = '\0';
        ++s;
        n -= 2;
    }
    if (n == 0 || n >= capacity || ! (alpha(*s) || digit(*s) ||
                                       (host && *s == ':')))
        return false;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        if (!alpha(c) && !digit(c) && c != '.' && c != '-' && c != '_' &&
            !(host && (c == ':' || c == '%')))
            return false;
    }
    memcpy(out, s, n + 1);
    return true;
}

static bool certpath_valid(const char *p, size_t capacity)
{
    const char *end = memchr(p, 0, capacity);
    if (!end || *p != '/' || p + 1 == end)
        return false;
    const char *start = p + 1;
    for (p = start; ; ++p) {
        if (p == end || *p == '/') {
            size_t n = (size_t)(p - start);
            if (!n || (n == 1 && start[0] == '.') ||
                (n == 2 && start[0] == '.' && start[1] == '.'))
                return false;
            if (p == end) return true;
            start = p + 1;
        } else if (!alpha(*p) && !digit(*p) && *p != '.' &&
                   *p != '_' && *p != '-') {
            return false;
        }
    }
}

/* Initial authenticated mode is qualified for a DNS certificate name,
 * not IPv4/IPv6 literals or alternate certificate-host mappings. */
static bool tls_dns_name(const char *s, size_t capacity)
{
    const char *end = memchr(s, 0, capacity);
    if (!end || end == s || (size_t)(end - s) > 253)
        return false;
    bool has_alpha = false;
    const char *start = s;
    for (const char *p = s; ; ++p) {
        if (p == end || *p == '.') {
            size_t n = (size_t)(p - start);
            if (!n || n > 63 || start[0] == '-' || p[-1] == '-')
                return false;
            if (p == end) return has_alpha;
            start = p + 1;
        } else if (alpha(*p)) {
            has_alpha = true;
        } else if (!digit(*p) && *p != '-') {
            return false;
        }
    }
}

bool ngc_config_transport_valid(const struct ngc_config *c)
{
    if (!c) return false;
    if (c->transport == NGC_TRANSPORT_PLAIN)
        return c->certpath[0] == 0;
    return c->transport == NGC_TRANSPORT_TLS_REQUIRED &&
           tls_dns_name(c->server, sizeof c->server) &&
           certpath_valid(c->certpath, sizeof c->certpath);
}

static char *token(char **cursor)
{
    char *s = *cursor;
    while (space(*s))
        ++s;
    if (*s == '\0') {
        *cursor = s;
        return NULL;
    }
    char *end = s;
    while (*end != '\0' && !space(*end))
        ++end;
    if (*end != '\0')
        *end++ = '\0';
    *cursor = end;
    return s;
}

static enum ngc_config_error rule_line(struct ngc_config *c, char *rest)
{
    char *id = token(&rest);
    char *time = token(&rest);
    char *charge = token(&rest);
    if (id == NULL || time == NULL || charge == NULL || token(&rest) != NULL)
        return NGC_CONFIG_SYNTAX;
    if (c->policy.count >= NGC_MAX_GROUP)
        return NGC_CONFIG_LIMIT;
    struct ngc_rule r = {0};
    uint64_t n;
    if (!uint_value(id, NGC_MAX_GROUP, &n) || n == 0)
        return NGC_CONFIG_VALUE;
    r.group = (unsigned)n;
    r.use_time = strcmp(time, "-") != 0;
    r.use_charge = strcmp(charge, "-") != 0;
    if ((r.use_time && !seconds_value(time, &r.time_ms, false)) ||
        (r.use_charge && !charge_value(charge, &r.charge_centi)))
        return NGC_CONFIG_VALUE;
    c->policy.rules[c->policy.count++] = r;
    return ngc_policy_valid(&c->policy) ? NGC_CONFIG_OK : NGC_CONFIG_POLICY;
}

static enum ngc_config_error field(struct ngc_config *c, enum key k, char *v)
{
    uint64_t n;
    switch (k) {
    case K_SERVER:
        if (!name_value(v, c->server, sizeof c->server, true))
            return NGC_CONFIG_VALUE;
        break;
    case K_PHYSICAL:
        if (!name_value(v, c->physical_ups, sizeof c->physical_ups, false))
            return NGC_CONFIG_VALUE;
        break;
    case K_CONTROL:
        if (!name_value(v, c->control_ups, sizeof c->control_ups, false))
            return NGC_CONFIG_VALUE;
        break;
    case K_PORT:
        if (!uint_value(v, 65535, &n) || n == 0)
            return NGC_CONFIG_VALUE;
        c->port = (unsigned)n;
        break;
    case K_TRANSPORT:
        if (strcmp(v, "PLAIN") == 0)
            c->transport = NGC_TRANSPORT_PLAIN;
        else if (strcmp(v, "TLS_REQUIRED") == 0)
            c->transport = NGC_TRANSPORT_TLS_REQUIRED;
        else
            return NGC_CONFIG_TRANSPORT;
        break;
    case K_CERTPATH: {
        size_t length = strlen(v);
        if (length >= 2 && v[0] == '"' && v[length - 1] == '"') {
            v[length - 1] = 0;
            ++v;
            length -= 2;
        }
        if (length >= sizeof c->certpath || !certpath_valid(v, length + 1))
            return NGC_CONFIG_VALUE;
        memcpy(c->certpath, v, length + 1);
        break;
    }
    case K_IGNORE_OFF:
        if (strcmp(v, "YES") == 0)
            c->ignore_off_status = true;
        else if (strcmp(v, "NO") == 0)
            c->ignore_off_status = false;
        else
            return NGC_CONFIG_VALUE;
        break;
    case K_INTERVAL:
        if (!small_seconds(v, &c->interval_s))
            return NGC_CONFIG_VALUE;
        break;
    case K_CONNECT:
        if (!small_seconds(v, &c->connect_timeout_s))
            return NGC_CONFIG_VALUE;
        break;
    case K_QUERY:
        if (!small_seconds(v, &c->query_timeout_s))
            return NGC_CONFIG_VALUE;
        break;
    case K_REPEAT:
        if (!small_seconds(v, &c->log_repeat_s))
            return NGC_CONFIG_VALUE;
        break;
    case K_RESET:
        if (!seconds_value(v, &c->policy.reset_ms, true))
            return NGC_CONFIG_VALUE;
        break;
    case K_GAP:
        if (!seconds_value(v, &c->policy.max_gap_ms, true))
            return NGC_CONFIG_VALUE;
        break;
    case K_MODE:
        if (strcmp(v, "TEST") == 0)
            c->mode = NGC_MODE_TEST;
        else if (strcmp(v, "LIVE") == 0)
            c->mode = NGC_MODE_LIVE;
        else
            return NGC_CONFIG_VALUE;
        break;
    case K_LEVEL:
        if (strcmp(v, "ERROR") == 0)
            c->log_level = NGC_LOG_ERROR;
        else if (strcmp(v, "WARNING") == 0)
            c->log_level = NGC_LOG_WARNING;
        else if (strcmp(v, "INFO") == 0)
            c->log_level = NGC_LOG_INFO;
        else if (strcmp(v, "DEBUG") == 0)
            c->log_level = NGC_LOG_DEBUG;
        else
            return NGC_CONFIG_VALUE;
        break;
    default:
        return NGC_CONFIG_UNKNOWN;
    }
    return NGC_CONFIG_OK;
}

static enum ngc_config_error parse_line(struct ngc_config *c, bool seen[K_COUNT],
                                       char *line)
{
    char *comment = strchr(line, '#');
    if (comment != NULL)
        *comment = '\0';
    char *s = trim(line);
    if (*s == '\0')
        return NGC_CONFIG_OK;
    if (strncmp(s, "GROUP", 5) == 0 && space(s[5]))
        return rule_line(c, s + 5);
    char *equals = strchr(s, '=');
    if (equals == NULL)
        return NGC_CONFIG_SYNTAX;
    *equals = '\0';
    char *name = trim(s);
    char *value = trim(equals + 1);
    enum key k = K_SERVER;
    for (; k < K_COUNT; ++k)
        if (strcmp(name, keys[k]) == 0)
            break;
    if (k == K_COUNT)
        return NGC_CONFIG_UNKNOWN;
    if (seen[k])
        return NGC_CONFIG_DUPLICATE;
    enum ngc_config_error result = field(c, k, value);
    if (result == NGC_CONFIG_OK)
        seen[k] = true;
    return result;
}

static bool fail(struct ngc_config_diagnostic *d, enum ngc_config_error code,
                 size_t line)
{
    if (d != NULL)
        *d = (struct ngc_config_diagnostic) { .code = code, .line = line };
    return false;
}

bool ngc_config_parse(const char *text, size_t length, struct ngc_config *out,
                      struct ngc_config_diagnostic *d)
{
    if (text == NULL || out == NULL)
        return fail(d, NGC_CONFIG_ARGUMENT, 0);
    if (length > NGC_CONFIG_MAX_BYTES)
        return fail(d, NGC_CONFIG_LIMIT, 0);
    struct ngc_config c = {
        .port = 3493, .interval_s = 5, .connect_timeout_s = 5,
        .query_timeout_s = 10, .log_repeat_s = 300,
        .mode = NGC_MODE_TEST, .transport = NGC_TRANSPORT_PLAIN,
        .log_level = NGC_LOG_INFO,
        .policy = { .reset_ms = 300000, .max_gap_ms = 15000 }
    };
    bool seen[K_COUNT] = {false};
    size_t offset = 0, number = 0;
    while (offset < length) {
        ++number;
        size_t start = offset;
        while (offset < length && text[offset] != '\n')
            ++offset;
        size_t n = offset - start;
        if (offset < length)
            ++offset;
        if (n > 0 && text[start + n - 1] == '\r')
            --n; /* CRLF or final CR */
        if (n > NGC_CONFIG_MAX_LINE)
            return fail(d, NGC_CONFIG_LIMIT, number);
        char line[NGC_CONFIG_MAX_LINE + 1u];
        bool in_comment = false;
        for (size_t i = 0; i < n; ++i) {
            unsigned char ch = (unsigned char)text[start + i];
            if (ch == '#')
                in_comment = true;
            if ((ch < 32 && ch != '\t') || ch == 127 ||
                (ch > 127 && !in_comment))
                return fail(d, NGC_CONFIG_SYNTAX, number);
            line[i] = (char)ch;
        }
        line[n] = '\0';
        enum ngc_config_error result = parse_line(&c, seen, line);
        if (result != NGC_CONFIG_OK)
            return fail(d, result, number);
    }
    if (!seen[K_SERVER] || !seen[K_PHYSICAL] || !seen[K_CONTROL] ||
        !seen[K_MODE] || c.policy.count == 0 ||
        (c.mode == NGC_MODE_LIVE && !seen[K_TRANSPORT]))
        return fail(d, NGC_CONFIG_REQUIRED, 0);
    if (!ngc_config_transport_valid(&c))
        return fail(d, NGC_CONFIG_TRANSPORT, 0);
    if (strcmp(c.physical_ups, c.control_ups) == 0)
        return fail(d, NGC_CONFIG_VALUE, 0);
    if (!seen[K_GAP])
        c.policy.max_gap_ms = ((uint64_t)c.interval_s + c.query_timeout_s) * 1000;
    if (c.policy.max_gap_ms < (uint64_t)c.interval_s * 1000 ||
        !ngc_policy_valid(&c.policy))
        return fail(d, NGC_CONFIG_POLICY, 0);
    *out = c;
    if (d != NULL)
        *d = (struct ngc_config_diagnostic) { .code = NGC_CONFIG_OK };
    return true;
}

const char *ngc_config_error_name(enum ngc_config_error code)
{
    switch (code) {
    case NGC_CONFIG_OK: return "OK";
    case NGC_CONFIG_ARGUMENT: return "invalid argument";
    case NGC_CONFIG_LIMIT: return "configuration limit exceeded";
    case NGC_CONFIG_SYNTAX: return "invalid syntax";
    case NGC_CONFIG_UNKNOWN: return "unknown option";
    case NGC_CONFIG_DUPLICATE: return "duplicate option";
    case NGC_CONFIG_VALUE: return "invalid value";
    case NGC_CONFIG_REQUIRED: return "required option missing";
    case NGC_CONFIG_POLICY: return "invalid group or freshness policy";
    case NGC_CONFIG_TRANSPORT: return "unsupported transport";
    default: return "unknown diagnostic";
    }
}
