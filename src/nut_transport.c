/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "nut_transport.h"
#ifdef NGC_NUT_NSS_281
#include <dlfcn.h>
#endif

bool ngc_nut_tls_supported(void)
{
#ifdef NGC_NUT_NSS_281
    /* NUT 2.8.1 has no public TLS backend query. On the supported Linux
     * target inspect the loaded libupsclient's dependency scope, not
     * whether NSS happens to be loaded elsewhere in this process.
     * This is only a conservative backend guard; the native certificate
     * acceptance suite remains necessary for each supported build. */
    Dl_info info;
    void *symbol = dlsym(RTLD_DEFAULT, "upscli_init");
    if (!symbol || !dladdr(symbol, &info) || !info.dli_fname)
        return false;
    void *handle = dlopen(info.dli_fname, RTLD_NOLOAD | RTLD_NOW);
    if (!handle)
        return false;
    bool supported = dlsym(handle, "NSS_Init") != NULL &&
                     dlsym(handle, "SSL_AuthCertificate") != NULL &&
                     dlsym(handle, "SSL_SetURL") != NULL &&
                     dlsym(handle, "SSL_CTX_new") == NULL;
    return dlclose(handle) == 0 && supported;
#else
    return false;
#endif
}

bool ngc_nut_disconnect(UPSCONN_t *conn)
{
    bool ok = upscli_disconnect(conn) == 0;
    return upscli_cleanup() == 1 && ok;
}

enum ngc_nut_connect_result ngc_nut_connect(
    UPSCONN_t *conn, const char *host, uint16_t port, struct timeval *limit,
    bool require_tls, const char *certpath)
{
    if (!conn || !host || !*host || !port || !limit ||
        (require_tls ? (!certpath || !*certpath) : certpath != NULL))
        return NGC_NUT_CONNECT_ERROR;

    if (require_tls && !ngc_nut_tls_supported())
        return NGC_NUT_CONNECT_ERROR;

    /* Native NUT STARTTLS and verification; never implement a second
     * handshake or retry with weaker connection flags. */
    if (upscli_init(require_tls ? 1 : 0, certpath, NULL, NULL) != 1)
        return NGC_NUT_CONNECT_ERROR;
    int flags = require_tls ? UPSCLI_CONN_REQSSL | UPSCLI_CONN_CERTVERIF : 0;
    if (upscli_tryconnect(conn, host, port, flags, limit) != 0)
        return upscli_cleanup() == 1 ? NGC_NUT_CONNECT_REJECTED : NGC_NUT_CONNECT_ERROR;
    if (upscli_ssl(conn) != (require_tls ? 1 : 0)) {
        (void)ngc_nut_disconnect(conn);
        return NGC_NUT_CONNECT_ERROR;
    }
    return NGC_NUT_CONNECT_OK;
}
