/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STARTUP_H
#define NGC_STARTUP_H
#include "config.h"
#include <sys/types.h>

/* Absolute paths only, no symbolic or writable untrusted ancestors.
 * Returns a close-on-exec ordinary directory descriptor, or -1. */
int ngc_open_directory(const char *path);
/* Same ancestor trust, exact private leaf owner/group and mode 0700.
 * Allows an administrator to inspect an unprivileged service directory. */
int ngc_open_private_directory(const char *path, uid_t owner, gid_t group);
/* Validate only the filesystem contract of the reviewed NSS SQL client
 * database as the non-root service user. No NSS initialization or I/O to
 * the database contents; certificates are authenticated by libupsclient.
 * The trusted administrator must not replace it during a query. */
bool ngc_tls_trust_valid(const struct ngc_config *config);
/* Bounded, read-only acquisition of a trusted regular configuration.
 * Does not check transport backend or trust database.
 * Parse errors populate diagnostic; acquisition errors leave it zero. */
bool ngc_load_config(const char *path, struct ngc_config *out,
                     struct ngc_config_diagnostic *diagnostic);
#endif
