#ifndef AFFINE_BOOT_UPDATER_H
#define AFFINE_BOOT_UPDATER_H

#include <stdbool.h>
#include <stdint.h>
#include "boot_target_ids.h"

#define BOOT_UPDATER_MAGIC BOOT_APP_UPDATER_MAGIC
#define BOOT_UPDATER_VERSION 2U
#define BOOT_UPDATER_UNIT 256U

typedef struct
{
    uint32_t target_id;
    uint32_t board_id;
    uint32_t layout_id;
    uint32_t variant;
} boot_updater_identity_t;

typedef struct
{
    uint32_t magic;
    uint32_t version;
    boot_updater_identity_t identity;
    uint32_t boot_size;
    uint32_t erase_size;
    uint32_t image_size;
    uint32_t image_crc32;
    uint8_t image_sha256[32];
    /* Zero disables the optional strict current-image fingerprint. */
    uint32_t current_size;
    uint32_t current_crc32;
    uint8_t current_sha256[32];
    uint32_t header_crc32;
} boot_updater_header_t;

typedef enum
{
    BOOT_UPDATER_UPDATED,
    BOOT_UPDATER_CURRENT,
    BOOT_UPDATER_BAD_IMAGE,
    BOOT_UPDATER_BAD_IDENTITY,
    BOOT_UPDATER_BAD_VARIANT,
    BOOT_UPDATER_UNKNOWN_CURRENT,
    BOOT_UPDATER_IO_ERROR
} boot_updater_result_t;

typedef enum
{
    BOOT_UPDATER_UNTOUCHED,
    BOOT_UPDATER_VALID,
    BOOT_UPDATER_MAY_BE_DAMAGED
} boot_updater_outcome_t;

typedef struct boot_updater_io
{
    void *context;
    boot_updater_identity_t expected;
    uint32_t boot_size;
    uint32_t erase_size;
    bool (*identity)(void *context, boot_updater_identity_t *out);
    bool (*read)(void *context, uint32_t offset, uint8_t *out, uint32_t length);
    bool (*erase)(void *context, uint32_t offset);
    bool (*program)(void *context, uint32_t offset, const uint8_t *data, uint32_t length);
    void (*finish)(void *context, boot_updater_outcome_t outcome);
    void (*service)(void *context);
#ifdef AFFINE_UPDATER_PER_CHIP
    bool (*prepare)(const struct boot_updater_io *io, const boot_updater_identity_t *current,
                    const boot_updater_header_t *header, const uint8_t *image, bool *keep_guard);
    void (*overlay)(void *context, uint32_t offset, uint8_t *unit);
#endif
} boot_updater_io_t;

boot_updater_result_t boot_updater_run(const boot_updater_header_t *header,
                                      const uint8_t *image,
                                      const boot_updater_io_t *io);

_Static_assert(sizeof(boot_updater_header_t) == 116U, "updater header ABI");

#endif
