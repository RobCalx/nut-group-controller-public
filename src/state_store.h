/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATE_STORE_H
#define NGC_STATE_STORE_H

#include "state.h"

#include <sys/stat.h>

#define NGC_STORE_RECORD "controller.state"
#define NGC_STORE_LOCK "controller.lock"
#define NGC_STORE_TEMP "controller.tmp"

enum ngc_store_status {
    NGC_STORE_OK = 0,
    NGC_STORE_MISSING,
    NGC_STORE_INVALID,
    NGC_STORE_MISMATCH,
    NGC_STORE_ERROR
};

enum ngc_store_phase {
    NGC_STORE_CLOSED = 0,
    NGC_STORE_UNSCANNED,
    NGC_STORE_EMPTY,
    NGC_STORE_LOADED,
    NGC_STORE_FAILED
};

/* Linux file store. Treat fields as private. Do not copy an open handle. */
struct ngc_store {
    int directory;
    int lock;
    enum ngc_store_phase phase;
    struct ngc_config config;
    struct stat record;
};

#define NGC_STORE_INITIALIZER { .directory = -1, .lock = -1 }

/* Caller supplies a trusted, ordinary directory descriptor, 0700,
 * effective UID/GID owned. The descriptor is borrowed, not consumed.
 * Config is copied and held constant until close. No production path
 * is opened by this module; path traversal and mode-specific layout
 * are the caller's responsibility.
 */
bool ngc_store_open(struct ngc_store *store, int directory,
                    const struct ngc_config *config);
void ngc_store_close(struct ngc_store *store);

/* Read-only inspection with an existing exclusive lock. No creation or
 * repair, no NUT query, no publication authority. False on busy, missing,
 * invalid, mismatched, active or interrupted state. */
bool ngc_store_check_idle(int directory, const struct ngc_config *config);

/* Exactly one initial load per handle. On failure, output is unchanged.
 * Invalid/mismatched/I/O-failed state poisons the handle; absent is distinct.
 */
enum ngc_store_status ngc_store_load(struct ngc_store *store,
                                    struct ngc_group *out);

/* Explicit initial creation only after missing-record reconciliation by
 * the caller. A missing record is never an implicit reset permission.
 */
bool ngc_store_create_initial(struct ngc_store *store,
                              const struct ngc_group *state);

/* Update an already loaded or explicitly created record. True means
 * completed file and directory fsync; false never authorises publication.
 * A storage error poisons the handle until it is closed and reopened.
 */
bool ngc_store_save(struct ngc_store *store, const struct ngc_group *state);

#endif
