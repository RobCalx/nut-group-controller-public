/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Test-only declarations for the subset of the libupsclient API used here.
 * Never included by the native target. No production networking. */
#ifndef NGC_TEST_UPSCLIENT_H
#define NGC_TEST_UPSCLIENT_H
#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
typedef struct { int step; int error; } UPSCONN_t;
#define UPSCLI_CONN_REQSSL 1
#define UPSCLI_CONN_CERTVERIF 2
#define UPSCLI_ERR_VARNOTSUPP 1
#define UPSCLI_ERR_VARUNKNOWN 11
#define UPSCLI_ERR_UNKNOWNVAR 15
int upscli_init(int certverify, const char *certpath, const char *certname, const char *certpasswd);
int upscli_cleanup(void);
int upscli_tryconnect(UPSCONN_t *, const char *, uint16_t, int, struct timeval *);
int upscli_get(UPSCONN_t *, size_t, const char **, size_t *, char ***);
int upscli_upserror(UPSCONN_t *);
int upscli_disconnect(UPSCONN_t *);
int upscli_ssl(UPSCONN_t *);
#endif
