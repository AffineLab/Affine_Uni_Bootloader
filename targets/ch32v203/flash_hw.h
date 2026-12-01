#ifndef AFFINE_CH32_FLASH_HW_H
#define AFFINE_CH32_FLASH_HW_H

#include <stdint.h>

/* ch32v20x_flash.c: FLASH_Unlock_Fast / FLASH_ROM_WRITE key sequence. */
#define BOOT_CH32_FLASH_KEY1 0x45670123UL
#define BOOT_CH32_FLASH_KEY2 0xCDEF89ABUL
#define BOOT_CH32_FAST_PAGE_SIZE 256U

/* Narrow MODEKEYR register seam; normal KEYR ownership stays with the core. */
void boot_ch32_flash_modekey_write(uint32_t key);

/*
 * CH32V203F8U6 enhanced read mode (RM V2.2 section 32.3): flash above 64 KiB
 * reads correctly only with FLASH_CTLR.EHMOD set, and every erase and program
 * needs it clear. Leaving it: clear EHMOD, then set RSENACT. STATR.EHMODS
 * follows the mode; it is polled with a short bound only.
 */
#define BOOT_CH32_FLASH_CTLR_RSENACT (1UL << 22)
#define BOOT_CH32_FLASH_CTLR_EHMOD (1UL << 24)
#define BOOT_CH32_FLASH_STATR_EHMODS (1UL << 7)
#define BOOT_CH32_FLASH_MODE_WAIT 1000U
/* Turns enhanced read mode on with both locks open, then closes them again. */
void boot_ch32_flash_enhanced_read_on(void);

#endif
