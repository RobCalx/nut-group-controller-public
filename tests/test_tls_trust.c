/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "startup.h"
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned passed, failed;
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static void require(bool ok)
{
    if (!ok) { fputs("TLS trust fixture failed\n", stderr); exit(2); }
}
static void file(int dir, const char *name)
{
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    require(fd >= 0 && write(fd, "fixture", 7) == 7 && fchmod(fd, 0400) == 0 && close(fd) == 0);
}
int main(void)
{
    require(getuid() != 0 && geteuid() == getuid());
    /* The checkout and build directory may legitimately be group-writable.
     * Mirror the CLI/native fixtures: use a trusted base outside the build
     * tree, not weakened production validation or permission repairs. */
    const char *base = getenv("NGC_TEST_TMPDIR");
    if (!base || !*base) base = getenv("HOME");
    if (!base || !*base) {
        struct passwd *pw = getpwuid(getuid());
        require(pw && pw->pw_dir && *pw->pw_dir);
        base = pw->pw_dir;
    }
    char *canonical = realpath(base, NULL);
    require(canonical != NULL);
    int base_fd = ngc_open_directory(canonical);
    if (base_fd < 0) {
        fputs("TLS trust fixture base has untrusted ancestry; "
              "set NGC_TEST_TMPDIR to a trusted directory\n", stderr);
        free(canonical);
        return 2;
    }
    require(close(base_fd) == 0);
    char temp[PATH_MAX];
    int length = snprintf(temp, sizeof temp, "%s/ngc-trust.XXXXXX", canonical);
    free(canonical);
    require(length > 0 && (size_t)length < sizeof temp && mkdtemp(temp) != NULL);
    char *root = realpath(temp, NULL);
    require(root != NULL);
    struct ngc_config c = { .transport = NGC_TRANSPORT_TLS_REQUIRED };
    strcpy(c.server, "localhost");
    int n = snprintf(c.certpath, sizeof c.certpath, "%s/db", root);
    require(n > 0 && (size_t)n < sizeof c.certpath);
    int parent = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(parent >= 0);
    check("Missing trust directory refused", !ngc_tls_trust_valid(&c));
    require(mkdirat(parent, "db", 0700) == 0);
    int dir = openat(parent, "db", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(dir >= 0);
    file(dir, "cert9.db"); file(dir, "key4.db"); file(dir, "pkcs11.txt");
    check("Writable trust directory refused", !ngc_tls_trust_valid(&c));
    require(fchmod(dir, 0500) == 0);
    check("Complete read-only SQL layout accepted structurally", ngc_tls_trust_valid(&c));
    struct ngc_config malformed = c;
    malformed.transport = NGC_TRANSPORT_PLAIN;
    check("PLAIN configuration cannot select trust DB", !ngc_tls_trust_valid(&malformed));
    malformed = c;
    strcpy(malformed.server, "127.0.0.1");
    check("Unqualified IP identity refused", !ngc_tls_trust_valid(&malformed));
    require(fchmod(parent, 0770) == 0);
    check("Writable trust ancestry refused", !ngc_tls_trust_valid(&c));
    require(fchmod(parent, 0700) == 0);
    require(fchmodat(dir, "cert9.db", 0600, 0) == 0);
    check("Writable client certificate DB refused", !ngc_tls_trust_valid(&c));
    require(fchmodat(dir, "cert9.db", 0400, 0) == 0);
    require(fchmodat(dir, "key4.db", 0000, 0) == 0);
    check("Unreadable key database refused", !ngc_tls_trust_valid(&c));
    require(fchmodat(dir, "key4.db", 0400, 0) == 0);
    require(fchmod(dir, 0700) == 0);
    require(renameat(dir, "pkcs11.txt", parent, "module") == 0);
    require(fchmod(dir, 0500) == 0);
    check("Missing SQL module record refused", !ngc_tls_trust_valid(&c));
    require(fchmod(dir, 0700) == 0 && symlinkat("../module", dir, "pkcs11.txt") == 0 &&
            fchmod(dir, 0500) == 0);
    check("Symbolic link in database refused", !ngc_tls_trust_valid(&c));
    require(fchmod(dir, 0700) == 0 && unlinkat(dir, "pkcs11.txt", 0) == 0 &&
            linkat(parent, "module", dir, "pkcs11.txt", 0) == 0 &&
            fchmod(dir, 0500) == 0);
    check("Hard-linked module record refused", !ngc_tls_trust_valid(&c));
    require(fchmod(dir, 0700) == 0 && unlinkat(dir, "pkcs11.txt", 0) == 0 &&
            mkfifoat(dir, "pkcs11.txt", 0400) == 0 && fchmod(dir, 0500) == 0);
    check("FIFO refused without opening data", !ngc_tls_trust_valid(&c));
    require(fchmod(dir, 0700) == 0 && unlinkat(dir, "pkcs11.txt", 0) == 0 &&
            renameat(parent, "module", dir, "pkcs11.txt") == 0);
    file(dir, "cert9.db-wal");
    require(fchmod(dir, 0500) == 0);
    check("Unexpected SQL journal refused", !ngc_tls_trust_valid(&c));
    require(fchmod(dir, 0700) == 0 && unlinkat(dir, "cert9.db-wal", 0) == 0 &&
            fchmod(dir, 0500) == 0 && symlinkat("db", parent, "alias") == 0);
    malformed = c;
    n = snprintf(malformed.certpath, sizeof malformed.certpath, "%s/alias", root);
    require(n > 0 && (size_t)n < sizeof malformed.certpath);
    check("Symlink trust directory refused", !ngc_tls_trust_valid(&malformed));
    check("Restored safe fixture still accepted, null rejected",
          ngc_tls_trust_valid(&c) && !ngc_tls_trust_valid(NULL));
    require(fchmod(dir, 0700) == 0 && unlinkat(dir, "cert9.db", 0) == 0 &&
            unlinkat(dir, "key4.db", 0) == 0 && unlinkat(dir, "pkcs11.txt", 0) == 0 &&
            close(dir) == 0 && unlinkat(parent, "alias", 0) == 0 &&
            unlinkat(parent, "db", AT_REMOVEDIR) == 0 && close(parent) == 0 && rmdir(root) == 0);
    free(root);
    printf("TLS trust summary: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
