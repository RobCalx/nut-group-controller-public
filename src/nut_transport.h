/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_NUT_TRANSPORT_H
#define NGC_NUT_TRANSPORT_H
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/time.h>
#include <upsclient.h>

enum ngc_nut_connect_result {
    NGC_NUT_CONNECT_OK, NGC_NUT_CONNECT_REJECTED, NGC_NUT_CONNECT_ERROR
};

/* Candidate capability of the reviewed native backend. No network I/O.
 * This is a conservative backend check, not a certificate authentication. */
bool ngc_nut_tls_supported(void);

/* One session per isolated query process. On success the caller owns the
 * session and must close it; on failure no GET may follow.
 * Strict mode is staged for the isolated worker and native acceptance probe.
 * The CLI remains gated until authenticated status integration is complete. */
enum ngc_nut_connect_result ngc_nut_connect(
    UPSCONN_t *conn, const char *host, uint16_t port, struct timeval *limit,
    bool require_tls, const char *certpath);
bool ngc_nut_disconnect(UPSCONN_t *conn);
#endif
