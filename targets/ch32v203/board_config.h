#ifndef AFFINE_CH32_BOARD_CONFIG_H
#define AFFINE_CH32_BOARD_CONFIG_H

#include "boot_image.h"
#include "boot_target_ids.h"

#if defined(AFFINE_CH32_F8)
/*
 * Monica V2 boards on the CH32V203F8U6 (224 KiB flash, 20 KiB SRAM). Proposed
 * layout and board IDs; confirm before release. The last 4 KiB sector,
 * 0x08037000-0x08037FFF, holds the application's settings. It lies outside the
 * flash this bootloader manages (flash_size ends below it), so no erase, write
 * or clear-metadata request can reach it.
 */
#if !defined(AFFINE_CH32_BOARD_ID)
#error "Monica V2 builds need AFFINE_CH32_BOARD_ID"
#endif
#define BOOT_CH32_FLASH_BASE 0x08000000UL
#define BOOT_CH32_FLASH_SIZE (220UL * 1024UL)
#define BOOT_CH32_BOOT_SIZE (24UL * 1024UL)
#define BOOT_CH32_ERASE_SIZE 0x1000UL
#define BOOT_CH32_ERASED_HALFWORD 0xE339U
#define BOOT_CH32_REQUEST_ADDRESS 0x20004F00UL
#define BOOT_CH32_REQUEST_SIGNATURE 0x424F4F54UL
#define BOOT_CH32_USB_VID 0xAFF1U
#define BOOT_CH32_USB_PID 0x52B2U /* the Monica bootloader PID, as on STM32F072 */
#define BOOT_CH32_METADATA_BASE 0x08035000UL
#define BOOT_CH32_SETTINGS_BASE 0x08037000UL
#define BOOT_CH32_BOARD_ID AFFINE_CH32_BOARD_ID
#define BOOT_CH32_LAYOUT_ID BOOT_LAYOUT_ID_C203_F8
static const boot_target_config_t g_target_config =
{
    .flash_base = BOOT_CH32_FLASH_BASE,.flash_size = BOOT_CH32_FLASH_SIZE,.app_base = BOOT_CH32_FLASH_BASE + BOOT_CH32_BOOT_SIZE,.app_size = BOOT_CH32_METADATA_BASE - BOOT_CH32_FLASH_BASE - BOOT_CH32_BOOT_SIZE,.metadata_base = BOOT_CH32_METADATA_BASE,.metadata_size = 2UL * BOOT_CH32_ERASE_SIZE,.sram_base = 0x20000000UL,.sram_size = 0x4F00UL,.erase_size = BOOT_CH32_ERASE_SIZE,.write_size = 2UL,.max_chunk_size = 256UL,.target_id = BOOT_TARGET_ID_CH32V203,.board_id = BOOT_CH32_BOARD_ID,.board_revision = 1UL,.flash_layout_id = BOOT_CH32_LAYOUT_ID
};
_Static_assert(BOOT_CH32_METADATA_BASE + 2UL * BOOT_CH32_ERASE_SIZE == BOOT_CH32_SETTINGS_BASE &&
               BOOT_CH32_FLASH_BASE + BOOT_CH32_FLASH_SIZE == BOOT_CH32_SETTINGS_BASE,
               "the application settings sector must stay outside the managed flash");
#else
/* Provisional C8 layout and board; owner confirmation required. */
#define BOOT_CH32_FLASH_BASE 0x08000000UL
#define BOOT_CH32_FLASH_SIZE (64UL * 1024UL)
#define BOOT_CH32_BOOT_SIZE (24UL * 1024UL)
#define BOOT_CH32_ERASE_SIZE 0x1000UL
#define BOOT_CH32_ERASED_HALFWORD 0xE339U
#define BOOT_CH32_REQUEST_ADDRESS 0x20004F00UL
#define BOOT_CH32_REQUEST_SIGNATURE 0x424F4F54UL
#define BOOT_CH32_USB_VID 0xAFF1U
#define BOOT_CH32_USB_PID 0x52B5U
#define BOOT_CH32_BOARD_ID BOOT_BOARD_ID_C203_REF
#define BOOT_CH32_LAYOUT_ID BOOT_LAYOUT_ID_C203_A
static const boot_target_config_t g_target_config =
{
    .flash_base = BOOT_CH32_FLASH_BASE,.flash_size = BOOT_CH32_FLASH_SIZE,.app_base = BOOT_CH32_FLASH_BASE + BOOT_CH32_BOOT_SIZE,.app_size = 32UL * 1024UL,.metadata_base = 0x0800E000UL,.metadata_size = 2UL * BOOT_CH32_ERASE_SIZE,.sram_base = 0x20000000UL,.sram_size = 0x4F00UL,.erase_size = BOOT_CH32_ERASE_SIZE,.write_size = 2UL,.max_chunk_size = 256UL,.target_id = BOOT_TARGET_ID_CH32V203,.board_id = BOOT_BOARD_ID_C203_REF,.board_revision = 1UL,.flash_layout_id = BOOT_LAYOUT_ID_C203_A
};
#endif

#endif
