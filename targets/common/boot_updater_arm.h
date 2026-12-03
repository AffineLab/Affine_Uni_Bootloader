#ifndef AFFINE_BOOT_UPDATER_ARM_H
#define AFFINE_BOOT_UPDATER_ARM_H

#include "boot_updater.h"
#include "boot_image.h"

#define UPDATER_RAM __attribute__((section(".ramtext"), noinline))
#define UPDATER_FLASH_BASE 0x08000000UL
#define UPDATER_BOOT_SIZE 24576U

#if defined(AFFINE_UPDATER_AT32)
#include "targets/at32f405/board_config.h"
#define UPDATER_ERASE_SIZE 2048U
#define UPDATER_WRITE_SIZE 4U
#define UPDATER_REQUEST BOOT_AT32_REQUEST_ADDRESS
#define UPDATER_VARIANT (AFFINE_AT32_USB_HS ? 2U : 1U)
#else
#include "targets/stm32h503/board_config.h"
#define UPDATER_ERASE_SIZE 8192U
#define UPDATER_WRITE_SIZE 16U
#define UPDATER_REQUEST 0x20007F00UL
#define UPDATER_VARIANT 1U
#endif

void updater_watchdog(void);
uint32_t updater_ecc_count(void);
bool updater_erase(uint32_t offset);
bool updater_program(uint32_t offset, const uint8_t *data, uint32_t length);
void updater_lock(void);
void updater_main(void);

#endif
