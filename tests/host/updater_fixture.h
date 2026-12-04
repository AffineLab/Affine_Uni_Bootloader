#ifndef AFFINE_HOST_UPDATER_FIXTURE_H
#define AFFINE_HOST_UPDATER_FIXTURE_H

#include "boot_crypto.h"
#include "boot_protocol.h"
#include "targets/common/boot_updater.h"

static inline void fixture_sha256(const uint8_t *bytes, uint32_t length, uint8_t out[32])
{
    boot_sha256_context_t hash;
    boot_sha256_init(&hash);
    boot_sha256_update(&hash, bytes, length);
    boot_sha256_final(&hash, out);
}

static inline void fixture_seal(boot_updater_header_t *header)
{
    header->header_crc32 = 0U;
    header->header_crc32 = boot_crc32_update(0U, header, sizeof(*header));
}

#endif
