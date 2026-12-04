#include "board_config.h"
#include "boot/picobin.h"
#include "hardware/flash.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "targets/common/boot_updater_arm_identity.h"
#include "updater_image.h"

#include <string.h>

#ifdef AFFINE_UPDATER_PER_CHIP
#include "targets/common/boot_updater_board.h"
static boot_updater_board_t board_update = {
    .target = &g_target_config, .record_offset = AFFINE_UPDATER_RECORD_OFFSET,
#ifdef AFFINE_RP2350_BOARD_OTP_ROW
    .read_otp = boot_board_read_otp,
#endif
};
#endif

#define BOOT_IMAGE_SPAN (BOOT_RP2350_REGION_SIZE - FLASH_SECTOR_SIZE)
_Static_assert(BOOT_UPDATER_UNIT == FLASH_PAGE_SIZE, "RP2350 page size");
extern const uint8_t __flash_binary_end[];
static volatile boot_updater_result_t updater_result;

static void service(void *context)
{
    (void)context;
    watchdog_update();
}

static bool boot_entry_present(void)
{
    const uint32_t *vectors = (const uint32_t *)(uintptr_t)g_target_config.flash_base;
    if (vectors[0] <= g_target_config.sram_base || vectors[0] >
        g_target_config.sram_base + g_target_config.sram_size || (vectors[0] & 7U) != 0U ||
        vectors[1] < g_target_config.flash_base || vectors[1] >= BOOT_RP2350_APP_BASE ||
        (vectors[1] & 1U) == 0U)
    {
        return false;
    }
    for (uint32_t i = 2U; i < FLASH_SECTOR_SIZE / sizeof(uint32_t) - 1U; ++i)
    {
        if (vectors[i] == PICOBIN_BLOCK_MARKER_START &&
            (vectors[i + 1U] & 0xffU) == PICOBIN_BLOCK_ITEM_1BS_IMAGE_TYPE)
        {
            return true;
        }
    }
    return false;
}

static bool identity(void *context, boot_updater_identity_t *out)
{
    (void)context;
    const uint32_t size = (uint32_t)(uintptr_t)__flash_binary_end - BOOT_RP2350_APP_BASE;
    uint32_t crc = 0U;
    for (uint32_t offset = 0U; offset < size; offset += BOOT_UPDATER_UNIT)
    {
        const uint32_t remaining = size - offset;
        crc = boot_crc32_update(crc, (const void *)(uintptr_t)(BOOT_RP2350_APP_BASE + offset),
                                remaining < BOOT_UPDATER_UNIT ? remaining : BOOT_UPDATER_UNIT);
        watchdog_update();
    }
    for (uint32_t offset = 0U; offset < g_target_config.metadata_size; offset += FLASH_SECTOR_SIZE)
    {
        boot_metadata_t record;
        memcpy(&record, (const void *)(uintptr_t)(g_target_config.metadata_base + offset), sizeof(record));
        if (boot_arm_metadata(&record, &g_target_config, size, crc, boot_entry_present() ? 1U : 0U, out))
        {
            return true;
        }
    }
    return false;
}

static bool read_boot(void *context, uint32_t offset, uint8_t *out, uint32_t length)
{
    (void)context;
    if (offset > BOOT_IMAGE_SPAN || length > BOOT_IMAGE_SPAN - offset)
    {
        return false;
    }
    memcpy(out, (const void *)(uintptr_t)(g_target_config.flash_base + offset), length);
    return true;
}

static void __no_inline_not_in_flash_func(erase_sector)(uint32_t offset)
{
    flash_range_erase(offset, FLASH_SECTOR_SIZE);
}

static void __no_inline_not_in_flash_func(program_page)(uint32_t offset, const uint8_t *data)
{
    flash_range_program(offset, data, FLASH_PAGE_SIZE);
}

static bool erase_boot(void *context, uint32_t offset)
{
    (void)context;
    if (offset >= BOOT_IMAGE_SPAN || offset % FLASH_SECTOR_SIZE != 0U)
    {
        return false;
    }
    watchdog_update();
    erase_sector(offset);
    const uint32_t *words = (const uint32_t *)(uintptr_t)(g_target_config.flash_base + offset);
    for (uint32_t i = 0U; i < FLASH_SECTOR_SIZE / sizeof(*words); ++i)
    {
        if (words[i] != UINT32_MAX)
        {
            return false;
        }
    }
    return true;
}

static bool program_boot(void *context, uint32_t offset, const uint8_t *data, uint32_t length)
{
    (void)context;
    if (offset >= BOOT_IMAGE_SPAN || offset % FLASH_PAGE_SIZE != 0U || length != FLASH_PAGE_SIZE)
    {
        return false;
    }
    watchdog_update();
    program_page(offset, data);
    return true;
}

static void finish(void *context, boot_updater_outcome_t outcome)
{
    (void)context;
    if (outcome == BOOT_UPDATER_VALID || (outcome == BOOT_UPDATER_UNTOUCHED && boot_entry_present()))
    {
        watchdog_hw->scratch[BOOT_RP2350_REQUEST_SCRATCH] = BOOT_RP2350_REQUEST_MAGIC;
        watchdog_reboot(0U, 0U, 0U);
        for (;;) __wfi();
    }
}

int main(void)
{
    /* Core 1 is unused. Nothing may fetch from XIP while the SDK disconnects it. */
    (void)save_and_disable_interrupts();
    watchdog_enable(8000U, false);
    const boot_updater_io_t io = {
#ifdef AFFINE_UPDATER_PER_CHIP
        .context = &board_update,
        .prepare = boot_updater_board_prepare,
        .overlay = boot_updater_board_overlay,
#endif
        .expected = {g_target_config.target_id, g_target_config.board_id, g_target_config.flash_layout_id, 1U},
        .boot_size = BOOT_IMAGE_SPAN, .erase_size = FLASH_SECTOR_SIZE,
        .identity = identity, .read = read_boot, .erase = erase_boot, .program = program_boot,
        .finish = finish, .service = service
    };
    updater_result = boot_updater_run(&g_updater_header, g_updater_image, &io);
    for (;;)
    {
        watchdog_update();
    }
}
