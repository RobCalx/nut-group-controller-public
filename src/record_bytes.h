/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_RECORD_BYTES_H
#define NGC_RECORD_BYTES_H
#include <stddef.h>
#include <stdint.h>

/* Canonical unsigned big-endian fields, independent of host ABI. */
static inline void ngc_record_put(unsigned char *p, uint64_t n, size_t length)
{
    while (length > 0) {
        p[--length] = (unsigned char)(n & 255u);
        n >>= 8;
    }
}

static inline uint64_t ngc_record_get(const unsigned char *p, size_t length)
{
    uint64_t n = 0;
    for (size_t i = 0; i < length; ++i)
        n = (n << 8) | p[i];
    return n;
}

/* CRC-32/ISO-HDLC detects accidental corruption, not malicious tampering. */
static inline uint32_t ngc_record_crc32(const unsigned char *p, size_t length)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return crc ^ UINT32_MAX;
}
#endif
