/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned passed, failed;
static const char minimal[] =
    "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
    "MODE=TEST\nGROUP 1 60 90\n";

static void check(const char *name, bool ok)
{
    printf("%s: %s\n", name, ok ? "PASS" : "FAIL");
    if (ok)
        ++passed;
    else
        ++failed;
}

static bool parse(const char *text, struct ngc_config *c,
                  struct ngc_config_diagnostic *d)
{
    return ngc_config_parse(text, strlen(text), c, d);
}

static bool reject(const char *text, enum ngc_config_error expected, size_t line)
{
    struct ngc_config c, before;
    memset(&c, 0, sizeof c);
    struct ngc_config_diagnostic d = {0};
    c.port = 12345;
    memcpy(&before, &c, sizeof c);
    return !parse(text, &c, &d) && memcmp(&before, &c, sizeof c) == 0 &&
           d.code == expected && d.line == line;
}

static bool extension(const char *suffix, enum ngc_config_error expected,
                      size_t line)
{
    char input[2048];
    int n = snprintf(input, sizeof input, "%s%s", minimal, suffix);
    if (n < 0 || (size_t)n >= sizeof input)
        abort();
    return reject(input, expected, line);
}

static void valid_tests(void)
{
    struct ngc_config c = {0};
    struct ngc_config_diagnostic d;
    bool ok = parse(minimal, &c, &d);
    check("Minimal explicit TEST configuration", ok && d.code == NGC_CONFIG_OK &&
          d.line == 0 && c.mode == NGC_MODE_TEST);
    check("OFF workaround defaults to NO", !c.ignore_off_status);
    check("Default network settings", c.port == 3493 && c.interval_s == 5 &&
          c.connect_timeout_s == 5 && c.query_timeout_s == 10 &&
          c.transport == NGC_TRANSPORT_PLAIN);
    check("Default 300-second reset and 15-second observation gap",
          c.policy.reset_ms == 300000 && c.policy.max_gap_ms == 15000);
    check("Default INFO logging and repeat interval",
          c.log_level == NGC_LOG_INFO && c.log_repeat_s == 300);
    check("Device names and exact units", strcmp(c.server, "localhost") == 0 &&
          strcmp(c.physical_ups, "zinto") == 0 &&
          strcmp(c.control_ups, "control") == 0 &&
          c.policy.count == 1 && c.policy.rules[0].group == 1 &&
          c.policy.rules[0].time_ms == 60000 &&
          c.policy.rules[0].charge_centi == 9000);
    const char full[] =
        "# Zentraler Controller – Beispiel\r\n"
        "  NUT_SERVER = \"2001:db8::1\" # IPv6\r\n"
        "\tPHYSICAL_UPS = \"ups-main\"\r\nCONTROL_UPS = control.2\r\n"
        "MODE=LIVE\r\nNUT_TRANSPORT=PLAIN\r\nNUT_PORT=13493\r\n"
        "INTERVAL=2\r\nCONNECT_TIMEOUT=7\r\nQUERY_TIMEOUT=20\r\n"
        "RESET_DELAY=600\r\nMAX_SAMPLE_GAP=30\r\n"
        "LOG_LEVEL=DEBUG\r\nLOG_REPEAT_INTERVAL=60\r\n"
        "GROUP 1 0 -\r\nGROUP 2 300 75.01\r\nGROUP 255 - 30.5";
    ok = parse(full, &c, &d);
    check("Complete literal configuration, CRLF and final line without newline",
          ok && c.mode == NGC_MODE_LIVE && strcmp(c.server, "2001:db8::1") == 0 &&
          c.port == 13493 && c.interval_s == 2 && c.connect_timeout_s == 7 &&
          c.query_timeout_s == 20 && c.policy.reset_ms == 600000 &&
          c.policy.max_gap_ms == 30000 && c.log_level == NGC_LOG_DEBUG &&
          c.log_repeat_s == 60);
    check("Time-only, OR and charge-only rules preserve fixed-point precision",
          ok && c.policy.count == 3 && c.policy.rules[0].use_time &&
          c.policy.rules[0].time_ms == 0 && !c.policy.rules[0].use_charge &&
          c.policy.rules[1].charge_centi == 7501 && c.policy.rules[1].time_ms == 300000 &&
          !c.policy.rules[2].use_time && c.policy.rules[2].use_charge &&
          c.policy.rules[2].charge_centi == 3050 && c.policy.rules[2].group == 255);
    struct ngc_group s = {0};
    check("Parsed policy drives existing evaluator",
          ok && ngc_group_init(&s, &c.policy) &&
          ngc_group_step(&s, 0, (struct ngc_sample) {
              .power = NGC_POWER_BATTERY, .charge_valid = true, .charge_centi = 7501
          }) == NGC_STEP_RAISED && s.current == 2);
    char derived[512];
    snprintf(derived, sizeof derived, "%sINTERVAL=7\nQUERY_TIMEOUT=11\n", minimal);
    check("Default observation gap derived after parsing intervals",
          parse(derived, &c, NULL) && c.policy.max_gap_ms == 18000);
    check("Input may be supplied without a trailing NUL",
          ngc_config_parse(minimal, sizeof minimal - 1, &c, NULL));
    snprintf(derived, sizeof derived, "%sIGNORE_OFF_STATUS=YES\n", minimal);
    check("Explicit OFF workaround enabled", parse(derived, &c, NULL) && c.ignore_off_status);
    snprintf(derived, sizeof derived, "%sIGNORE_OFF_STATUS=NO\n", minimal);
    check("Explicit NO restores strict setting", parse(derived, &c, NULL) && !c.ignore_off_status);
    const char bounds[] =
        "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
        "MODE=TEST\nNUT_PORT=65535\nGROUP 1 18446744073709551 100.00\n"
        "GROUP 255 - 0.00\n";
    check("Maximum seconds conversion and inclusive percentage endpoints",
          parse(bounds, &c, NULL) && c.port == 65535 &&
          c.policy.rules[0].time_ms == UINT64_C(18446744073709551000) &&
          c.policy.rules[0].charge_centi == 10000 &&
          c.policy.rules[1].charge_centi == 0);
    char tls[512];
    snprintf(tls, sizeof tls, "%sNUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=\"/etc/nut/client-db\"\n", minimal);
    check("Pure parser accepts qualified TLS syntax and canonical trust path",
          parse(tls, &c, NULL) && c.transport == NGC_TRANSPORT_TLS_REQUIRED &&
          !strcmp(c.certpath, "/etc/nut/client-db") && ngc_config_transport_valid(&c));
    check("Pure parser accepts explicit LIVE TLS syntax", parse(
          "NUT_SERVER=ups.example.test\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
          "MODE=LIVE\nGROUP 1 60 90\nNUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/db\n",
          &c, NULL) && c.mode == NGC_MODE_LIVE && c.transport == NGC_TRANSPORT_TLS_REQUIRED);
}

static void invalid_tests(void)
{
    check("Empty configuration refused", reject("", NGC_CONFIG_REQUIRED, 0));
    check("Missing mode refused", reject(
          "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\nGROUP 1 60 90",
          NGC_CONFIG_REQUIRED, 0));
    check("Missing server refused", reject(
          "PHYSICAL_UPS=zinto\nCONTROL_UPS=control\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_REQUIRED, 0));
    check("Missing control device refused", reject(
          "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_REQUIRED, 0));
    check("Missing physical device refused", reject(
          "NUT_SERVER=localhost\nCONTROL_UPS=control\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_REQUIRED, 0));
    check("Missing groups refused", reject(
          "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\nMODE=TEST",
          NGC_CONFIG_REQUIRED, 0));
    check("LIVE requires explicit transport", reject(
          "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\nMODE=LIVE\nGROUP 1 60 90",
          NGC_CONFIG_REQUIRED, 0));
    check("Identical UPS identities refused", reject(
          "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=zinto\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_VALUE, 0));
    check("Unrecognised OFF workaround value refused", extension("IGNORE_OFF_STATUS=1\n", NGC_CONFIG_VALUE, 6));
    check("Duplicate OFF workaround refused", extension("IGNORE_OFF_STATUS=YES\nIGNORE_OFF_STATUS=NO\n", NGC_CONFIG_DUPLICATE, 7));
    check("Duplicate singleton refused", extension("MODE=TEST\n", NGC_CONFIG_DUPLICATE, 6));
    check("Unknown option refused", extension("NUT_SEVER=local\n", NGC_CONFIG_UNKNOWN, 6));
    check("Unknown command refused", extension("EXECUTE reboot\n", NGC_CONFIG_SYNTAX, 6));
    check("TLS without explicit trust path refused without fallback",
          extension("NUT_TRANSPORT=TLS_REQUIRED\n", NGC_CONFIG_TRANSPORT, 0));
    check("Trust path with default PLAIN refused",
          extension("CERTPATH=/etc/nut/client-db\n", NGC_CONFIG_TRANSPORT, 0));
    check("Trust path with explicit PLAIN refused",
          extension("NUT_TRANSPORT=PLAIN\nCERTPATH=/etc/nut/client-db\n", NGC_CONFIG_TRANSPORT, 0));
    check("Relative trust path refused",
          extension("NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=client-db\n", NGC_CONFIG_VALUE, 7));
    check("NSS URI in configuration refused",
          extension("NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=sql:/etc/nut/db\n", NGC_CONFIG_VALUE, 7));
    check("Traversal in trust path refused",
          extension("NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/../db\n", NGC_CONFIG_VALUE, 7));
    check("Empty path component refused",
          extension("NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc//db\n", NGC_CONFIG_VALUE, 7));
    check("Root trust path refused",
          extension("NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/\n", NGC_CONFIG_VALUE, 7));
    check("Duplicate trust path refused",
          extension("NUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/db\nCERTPATH=/etc/db2\n", NGC_CONFIG_DUPLICATE, 8));
    check("TLS IPv4 literal refused until identity contract is qualified", reject(
          "NUT_SERVER=127.0.0.1\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
          "MODE=TEST\nGROUP 1 60 90\nNUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/db\n",
          NGC_CONFIG_TRANSPORT, 0));
    check("TLS IPv6 literal refused until identity contract is qualified", reject(
          "NUT_SERVER=::1\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
          "MODE=TEST\nGROUP 1 60 90\nNUT_TRANSPORT=TLS_REQUIRED\nCERTPATH=/etc/nut/db\n",
          NGC_CONFIG_TRANSPORT, 0));
    check("Unknown transport refused", extension("NUT_TRANSPORT=auto\n", NGC_CONFIG_TRANSPORT, 6));
    check("Unsigned port zero refused", extension("NUT_PORT=0\n", NGC_CONFIG_VALUE, 6));
    check("Port overflow refused", extension("NUT_PORT=65536\n", NGC_CONFIG_VALUE, 6));
    check("Negative port refused", extension("NUT_PORT=-1\n", NGC_CONFIG_VALUE, 6));
    check("Plus-prefixed numeric refused", extension("INTERVAL=+1\n", NGC_CONFIG_VALUE, 6));
    check("Zero interval refused", extension("INTERVAL=0\n", NGC_CONFIG_VALUE, 6));
    check("Excessive query timeout refused", extension("QUERY_TIMEOUT=86401\n", NGC_CONFIG_VALUE, 6));
    check("Zero connect timeout refused", extension("CONNECT_TIMEOUT=0\n", NGC_CONFIG_VALUE, 6));
    check("Zero reset refused", extension("RESET_DELAY=0\n", NGC_CONFIG_VALUE, 6));
    check("Overflow converting seconds to milliseconds",
          extension("RESET_DELAY=18446744073709552\n", NGC_CONFIG_VALUE, 6));
    check("Gap smaller than polling interval refused",
          extension("MAX_SAMPLE_GAP=4\n", NGC_CONFIG_POLICY, 0));
    check("Zero freshness gap refused", extension("MAX_SAMPLE_GAP=0\n", NGC_CONFIG_VALUE, 6));
    check("Unknown log level refused", extension("LOG_LEVEL=TRACE\n", NGC_CONFIG_VALUE, 6));
    check("Zero log repeat refused", extension("LOG_REPEAT_INTERVAL=0\n", NGC_CONFIG_VALUE, 6));
    check("Duplicate group refused", extension("GROUP 1 90 80\n", NGC_CONFIG_POLICY, 6));
    check("Group zero refused", extension("GROUP 0 90 80\n", NGC_CONFIG_VALUE, 6));
    check("Group above 255 refused", extension("GROUP 256 90 80\n", NGC_CONFIG_VALUE, 6));
    check("Unordered time threshold refused", extension("GROUP 2 59 80\n", NGC_CONFIG_POLICY, 6));
    check("Unordered charge threshold refused", extension("GROUP 2 90 90.01\n", NGC_CONFIG_POLICY, 6));
    check("Both criteria disabled refused", extension("GROUP 2 - -\n", NGC_CONFIG_POLICY, 6));
    check("Fractional time refused", extension("GROUP 2 60.1 80\n", NGC_CONFIG_VALUE, 6));
    check("Fractional percentage beyond two digits refused",
          extension("GROUP 2 90 75.001\n", NGC_CONFIG_VALUE, 6));
    check("Percentage over 100 refused", extension("GROUP 2 90 100.01\n", NGC_CONFIG_VALUE, 6));
    check("Percentage exponent refused", extension("GROUP 2 90 1e1\n", NGC_CONFIG_VALUE, 6));
    check("Percentage comma refused", extension("GROUP 2 90 75,5\n", NGC_CONFIG_VALUE, 6));
    check("Negative charge refused", extension("GROUP 2 90 -1\n", NGC_CONFIG_VALUE, 6));
    check("Missing criterion refused", extension("GROUP 2 90\n", NGC_CONFIG_SYNTAX, 6));
    check("Trailing token refused", extension("GROUP 2 90 80 extra\n", NGC_CONFIG_SYNTAX, 6));
    check("Shell substitution refused", reject(
          "NUT_SERVER=$(hostname)\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_VALUE, 1));
    check("Unclosed quotation refused", reject(
          "NUT_SERVER=\"localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_VALUE, 1));
    check("Embedded endpoint refused for device name", reject(
          "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto@localhost\nCONTROL_UPS=control\nMODE=TEST\nGROUP 1 60 90",
          NGC_CONFIG_VALUE, 2));
}

static void limit_tests(void)
{
    struct ngc_config c = {0};
    struct ngc_config_diagnostic d;
    char line[NGC_CONFIG_MAX_LINE + 2u];
    memset(line, 'x', sizeof line);
    line[0] = '#';
    check("Oversized line refused even in comment",
          !ngc_config_parse(line, sizeof line, &c, &d) &&
          d.code == NGC_CONFIG_LIMIT && d.line == 1);
    check("Oversized input refused before access",
          !ngc_config_parse("", NGC_CONFIG_MAX_BYTES + 1u, &c, &d) &&
          d.code == NGC_CONFIG_LIMIT && d.line == 0);
    char nul[] = "NUT_SERVER=local\0host";
    check("Embedded NUL refused", !ngc_config_parse(nul, sizeof nul, &c, &d) &&
          d.code == NGC_CONFIG_SYNTAX && d.line == 1);
    check("Embedded control character refused", reject(
          "NUT_SERVER=local\001host", NGC_CONFIG_SYNTAX, 1));
    check("NULL input rejected", !ngc_config_parse(NULL, 0, &c, &d) &&
          d.code == NGC_CONFIG_ARGUMENT);
    check("NULL output rejected", !ngc_config_parse(minimal, sizeof minimal - 1, NULL, &d) &&
          d.code == NGC_CONFIG_ARGUMENT);
    char groups[8192];
    int n = snprintf(groups, sizeof groups,
        "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\nMODE=TEST\n");
    if (n < 0)
        abort();
    size_t off = (size_t)n;
    for (unsigned i = 1; i <= NGC_MAX_GROUP; ++i) {
        n = snprintf(groups + off, sizeof groups - off, "GROUP %u %u -\n", i, i);
        if (n < 0 || (size_t)n >= sizeof groups - off)
            abort();
        off += (size_t)n;
    }
    check("All 255 configured groups accepted", ngc_config_parse(groups, off, &c, &d) &&
          c.policy.count == NGC_MAX_GROUP && c.policy.rules[254].group == 255);
    n = snprintf(groups + off, sizeof groups - off, "GROUP 255 255 -\n");
    if (n < 0 || (size_t)n >= sizeof groups - off)
        abort();
    check("256th rule refused without replacing last valid config",
          !ngc_config_parse(groups, off + (size_t)n, &c, &d) &&
          d.code == NGC_CONFIG_LIMIT && c.policy.count == NGC_MAX_GROUP);
    check("Successful parser reuse after rejected document",
          parse(minimal, &c, &d) && c.policy.count == 1 && d.code == NGC_CONFIG_OK);
}

static void example_test(void)
{
    FILE *f = fopen("conf/nut-group-controller.conf.example", "rb");
    if (f == NULL) {
        check("Shipped example is available", false);
        return;
    }
    char text[NGC_CONFIG_MAX_BYTES + 1u];
    size_t n = fread(text, 1, sizeof text, f);
    bool read_ok = !ferror(f) && n <= NGC_CONFIG_MAX_BYTES;
    if (fclose(f) != 0)
        read_ok = false;
    struct ngc_config c = {0};
    check("Shipped example is valid and defaults to TEST",
          read_ok && ngc_config_parse(text, n, &c, NULL) &&
          c.mode == NGC_MODE_TEST && c.policy.count == 6 &&
          c.policy.reset_ms == 300000 &&
          c.policy.rules[1].time_ms == 300000 &&
          c.policy.rules[1].charge_centi == 7500);
}

int main(void)
{
    valid_tests();
    invalid_tests();
    limit_tests();
    example_test();
    printf("\nConfig summary: %u passed, %u failed\n", passed, failed);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
