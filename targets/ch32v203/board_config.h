#ifndef AFFINE_CH32_BOARD_CONFIG_H
#define AFFINE_CH32_BOARD_CONFIG_H

#include "boot_image.h"
#include "boot_target_ids.h"

#define BOOT_CH32_FLASH_BASE 0x08000000UL
#define BOOT_CH32_BOOT_SIZE (24UL * 1024UL)
#if defined(AFFINE_CH32_F8)
#define BOOT_CH32_FLASH_SIZE (220UL * 1024UL)
#define BOOT_CH32_METADATA_BASE 0x08035000UL
#define BOOT_CH32_BOARD_ID BOOT_BOARD_ID_MONICA_LITE_V2
#define BOOT_CH32_LAYOUT_ID BOOT_LAYOUT_ID_C203_F8
#else
#define BOOT_CH32_FLASH_SIZE (64UL * 1024UL)
#define BOOT_CH32_METADATA_BASE 0x0800E000UL
#define BOOT_CH32_BOARD_ID BOOT_BOARD_ID_C203_REF
#define BOOT_CH32_LAYOUT_ID BOOT_LAYOUT_ID_C203_A
#endif
#define BOOT_CH32_ERASE_SIZE 0x1000UL
#define BOOT_CH32_ERASED_HALFWORD 0xE339U
#define BOOT_CH32_REQUEST_ADDRESS 0x20004F00UL
#define BOOT_CH32_REQUEST_SIGNATURE 0x424F4F54UL
#define BOOT_CH32_USB_VID BOOT_USB_VID
#define BOOT_CH32_USB_PID BOOT_USB_PID_FOR(CH32V203)
#if defined(AFFINE_PER_CHIP_BOARD) && !defined(AFFINE_BOARD_TEMPLATE)
#include "boot_board_record.h"
#define g_target_config g_board_target
#else
static const boot_target_config_t g_target_config =
{
    .flash_base = BOOT_CH32_FLASH_BASE, .flash_size = BOOT_CH32_FLASH_SIZE,
    .app_base = BOOT_CH32_FLASH_BASE + BOOT_CH32_BOOT_SIZE,
    .app_size = BOOT_CH32_METADATA_BASE - BOOT_CH32_FLASH_BASE - BOOT_CH32_BOOT_SIZE,
    .metadata_base = BOOT_CH32_METADATA_BASE, .metadata_size = 2UL * BOOT_CH32_ERASE_SIZE,
    .sram_base = 0x20000000UL, .sram_size = 0x4F00UL,
    .erase_size = BOOT_CH32_ERASE_SIZE, .write_size = 2UL, .max_chunk_size = 256UL,
    .target_id = BOOT_TARGET_ID_CH32V203, .board_id = BOOT_CH32_BOARD_ID,
    .board_revision = 1UL, .flash_layout_id = BOOT_CH32_LAYOUT_ID
};

#endif

#endif
