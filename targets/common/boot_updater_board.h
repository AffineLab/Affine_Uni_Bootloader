#ifndef AFFINE_BOOT_UPDATER_BOARD_H
#define AFFINE_BOOT_UPDATER_BOARD_H

#include "boot_board_record.h"
#include "boot_updater.h"

typedef struct
{
    const boot_target_config_t *target;
    uint32_t record_offset;
    uint8_t peripheral;
    bool (*read_otp)(boot_board_record_t *record);
    boot_board_record_t record;
    uint32_t guard_sum;
    uint32_t guard_profile;
} boot_updater_board_t;

bool boot_updater_board_prepare(const boot_updater_io_t *io, const boot_updater_identity_t *current,
                                const boot_updater_header_t *header, const uint8_t *image,
                                bool *keep_guard);
void boot_updater_board_overlay(void *context, uint32_t offset, uint8_t *unit);

#endif
