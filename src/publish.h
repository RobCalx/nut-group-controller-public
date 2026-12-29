/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_PUBLISH_H
#define NGC_PUBLISH_H

#include "config.h"
#include <sys/stat.h>
#include <sys/types.h>

/* Distinct mode-specific leaves. TEST never opens control.dev. */
#define NGC_PUBLISH_FILE "control.test.dev"
#define NGC_PUBLISH_LOCK "control.test.lock"
#define NGC_PUBLISH_TEMP "control.test.tmp"
#define NGC_PUBLISH_LIVE_FILE "control.dev"
#define NGC_PUBLISH_LIVE_LOCK "control.lock"
#define NGC_PUBLISH_LIVE_TEMP "control.tmp"

enum ngc_publish_result {
    NGC_PUBLISH_ERROR, NGC_PUBLISH_UNCHANGED, NGC_PUBLISH_WRITTEN
};

struct ngc_publisher {
    int directory;
    int lock;
    bool failed;
    enum ngc_mode mode;
    gid_t reader_gid;
    unsigned current;
    struct stat record;
};

#define NGC_PUBLISH_INITIALIZER { .directory = -1, .lock = -1 }

/* Caller supplies a trusted, existing 2750 directory owned by the
 * effective UID and reader_gid, and a pre-provisioned canonical 0640
 * fixture. The setgid directory gives new files the reader group.
 * No device file is implicitly created/reset. The caller selects the
 * mode and supplies separate trusted publication directories. */
bool ngc_publish_open(struct ngc_publisher *p, int directory, gid_t reader_gid,
                      enum ngc_mode mode, unsigned *current);
void ngc_publish_close(struct ngc_publisher *p);

/* Format exactly the four controller fields. No I/O. */
bool ngc_publish_format(unsigned group, char *out, size_t capacity);

/* A compare-and-replace of the known current value. Only a higher group
 * or zero may be written. Caller must separately authorise a reset,
 * commit event state and reconcile NUT read-back. File commit is not
 * proof that upsd has seen the update. Failure poisons the handle. */
enum ngc_publish_result ngc_publish_set(struct ngc_publisher *p,
                                       unsigned expected, unsigned next);

#endif
