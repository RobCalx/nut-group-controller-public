/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATE_H
#define NGC_STATE_H

#include "config.h"

/* Canonical v1/v2 PLAIN and extended v3 TLS wire formats, independent of host ABI. */
#define NGC_STATE_SIZE 3620u
#define NGC_STATE_TLS_SIZE (NGC_STATE_SIZE + 1u + NGC_CERTPATH_MAX + 1u)
#define NGC_STATE_MAX_SIZE NGC_STATE_TLS_SIZE

enum ngc_state_result {
    NGC_STATE_OK = 0,
    NGC_STATE_INVALID,
    NGC_STATE_MISMATCH
};

/* Check the identity fields and policy required by the canonical records. */
bool ngc_state_config_valid(const struct ngc_config *config);
/* Exact encoded size, or zero for invalid configuration. */
size_t ngc_state_record_size(const struct ngc_config *config);

/* Exact canonical event-policy identity, without event fields or record
 * checksum. For diagnostic configuration matching only; not a valid
 * durable state record. Output unchanged on invalid input. */
bool ngc_state_config_identity(const struct ngc_config *config,
                               unsigned char *out, size_t size);

/* A known, unblocked evaluator can be encoded. No file I/O.
 * On failure, output is unchanged. Caller must separately establish
 * publication authority, even for an otherwise valid idle record.
 */
bool ngc_state_encode(const struct ngc_config *config,
                      const struct ngc_group *state,
                      unsigned char *out, size_t size);

/* Validate checksum, format and exact event identity. On success a
 * restored evaluator has no trusted prior timestamp or online streak.
 * On failure, output is unchanged, and there is no reset authority.
 */
enum ngc_state_result ngc_state_restore(const struct ngc_config *config,
                                       const unsigned char *record, size_t size,
                                       struct ngc_group *out);

#endif
