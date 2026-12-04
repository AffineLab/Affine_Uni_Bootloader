#ifndef AFFINE_TARGET_STM32G431_H
#define AFFINE_TARGET_STM32G431_H

#include "boot_image.h"
#include "boot_target_ids.h"

#if defined(AFFINE_PER_CHIP_BOARD) && !defined(AFFINE_BOARD_TEMPLATE)
#include "boot_board_record.h"
#define g_target_config g_board_target
#else
static const boot_target_config_t g_target_config = {
    .flash_base = 0x08000000UL,
    .flash_size = 128UL * 1024UL,
    .app_base = 0x08006000UL,
    /* 92 KiB: 0x0801D000-0x0801DFFF, between the slot and the metadata, is the
     * application's settings page (Mai_stm32 flash.c), which an update must
     * never erase. Images fit in 92 KiB, so the layout ID stays the same. */
    .app_size = 0x00017000UL,
    .metadata_base = 0x0801E000UL,
    .metadata_size = 0x2000UL,
    .sram_base = 0x20000000UL,
    .sram_size = 32UL * 1024UL,
    .erase_size = 0x1000UL,
    .write_size = 8UL,
    .max_chunk_size = 256UL,
    .target_id = BOOT_TARGET_ID_STM32G431,
    .board_id = BOOT_BOARD_ID_MAI_G431,
    .board_revision = 1UL,
    .flash_layout_id = BOOT_LAYOUT_ID_G431_A
};

#endif

#endif
