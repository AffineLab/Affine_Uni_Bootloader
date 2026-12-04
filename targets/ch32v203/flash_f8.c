#include "boot_platform.h"
#include <string.h>
#include "board_config.h"
#include "ch32v20x.h"
#include "usb_hw.h"
#include "flash_hw.h"
#include "flash_tail.h"
#include "targets/common/boot_target_common.h"

/*
 * CH32V203F8U6 (Monica V2) flash adapter. Same erase/program methods and checks
 * as flash.c (standard 4 KiB erase, 256-byte fast pages for whole app pages,
 * halfwords otherwise, E339 preflight and readback), plus:
 *
 * - Write eligibility per erase unit (flash_tail.h), not per halfword: 98 bytes
 *   of RAM for app + metadata instead of 12,544 bytes.
 * - Enhanced read mode: on for every read (set at start-up), off only inside
 *   each masked erase/program operation, which runs from this bootloader in the
 *   zero-wait area. Toggling EHMOD needs both LOCK and FLOCK open (the core
 *   opens LOCK; FLOCK is opened here and closed again in the same operation).
 * - Only app + metadata is mutable: the settings sector above it is out of
 *   range for erase and write even before the flash map check.
 */
#define MUTABLE_END (BOOT_CH32_METADATA_BASE + 2UL * BOOT_CH32_ERASE_SIZE)
#define TRACKED_UNITS ((MUTABLE_END - BOOT_CH32_FLASH_BASE - BOOT_CH32_BOOT_SIZE) / BOOT_CH32_ERASE_SIZE)

_Static_assert(BOOT_CH32_ERASE_SIZE <= UINT16_MAX, "tail counters are 16-bit");

static uint16_t g_tail[TRACKED_UNITS];

const boot_target_config_t *boot_platform_target(void)
{
    return &g_target_config;
}

uint32_t boot_platform_flash_ecc_error_count(void)
{
    return 0U;
}

void boot_platform_flash_unlock(void)
{
    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR | FLASH_STATR_PGERR);
}

void boot_platform_flash_lock(void)
{
    FLASH_Lock();
}

static bool mutable_range(uint32_t address, uint32_t length)
{
    return address >= g_target_config.app_base && address < MUTABLE_END && length <= MUTABLE_END - address &&
           boot_target_flash_range_is_valid(&g_target_config, address, length);
}

static void enhanced_on(void)
{
    FLASH->CTLR |= BOOT_CH32_FLASH_CTLR_EHMOD;
    for (uint32_t i = 0U; (FLASH->STATR & BOOT_CH32_FLASH_STATR_EHMODS) == 0U && i < BOOT_CH32_FLASH_MODE_WAIT; ++i)
    {
    }
}

static void enhanced_off(void)
{
    FLASH->CTLR &= ~BOOT_CH32_FLASH_CTLR_EHMOD;
    FLASH->CTLR |= BOOT_CH32_FLASH_CTLR_RSENACT;
    for (uint32_t i = 0U; (FLASH->STATR & BOOT_CH32_FLASH_STATR_EHMODS) != 0U && i < BOOT_CH32_FLASH_MODE_WAIT; ++i)
    {
    }
}

static void open_fast_lock(void)
{
    if ((FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U)
    {
        boot_ch32_flash_modekey_write(BOOT_CH32_FLASH_KEY1);
        boot_ch32_flash_modekey_write(BOOT_CH32_FLASH_KEY2);
    }
}

/* Start-up, before the core reads metadata or the app above 64 KiB. */
void boot_ch32_flash_enhanced_read_on(void)
{
    const bool locked = (FLASH->CTLR & FLASH_CTLR_LOCK) != 0U;
    if (locked)
    {
        FLASH_Unlock();
    }
    open_fast_lock();
    enhanced_on();
    FLASH_Lock_Fast();
    if (locked)
    {
        FLASH_Lock();
    }
}

/* IRQs masked. False: FLOCK stayed closed, EHMOD untouched, do not operate. */
static bool operation_open(void)
{
    open_fast_lock();
    if ((FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U)
    {
        return false;
    }
    enhanced_off();
    return true;
}

/* IRQs still masked: back to enhanced reads, FLOCK closed. LOCK stays with the core. */
static void operation_close(void)
{
    enhanced_on();
    FLASH_Lock_Fast();
}

static bool flash_has_error(void)
{
    /* SDK FLASH_GetStatus omits the PGERR bit present in ch32v20x.h. */
    return FLASH_GetStatus() != FLASH_COMPLETE ||
           (FLASH->STATR & (FLASH_STATR_PGERR | FLASH_FLAG_WRPRTERR)) != 0U;
}

boot_error_t boot_platform_flash_erase(uint32_t address, uint32_t length)
{
    if (length == 0U)
    {
        return BOOT_ERR_NONE;
    }
    if (!mutable_range(address, length))
    {
        return BOOT_ERR_RANGE;
    }
    const uint32_t end = address + length;
    address &= ~(g_target_config.erase_size - 1U);
    while (address < end)
    {
        const uint32_t unit = (address - g_target_config.app_base) / g_target_config.erase_size;
        boot_ch32_tail_erase_begin(g_tail, unit);
        boot_platform_watchdog_kick();
        const uint32_t irq = boot_ch32_irq_save();
        FLASH_Status status = FLASH_TIMEOUT;
        if (operation_open())
        {
            status = FLASH_ErasePage(address);
        }
        operation_close();
        boot_ch32_irq_restore(irq);
        if (status != FLASH_COMPLETE)
        {
            return BOOT_ERR_FLASH;
        }
        for (uint32_t offset = 0U; offset < g_target_config.erase_size; offset += 2U)
        {
            if (*(volatile uint16_t *)(address + offset) != BOOT_CH32_ERASED_HALFWORD)
            {
                return BOOT_ERR_FLASH;
            }
        }
        boot_ch32_tail_erase_done(g_tail, unit, g_target_config.erase_size);
        address += g_target_config.erase_size;
    }
    return BOOT_ERR_NONE;
}

static boot_error_t program_fast_page(uint32_t address, const uint8_t *data)
{
    _Alignas(4) uint32_t page[BOOT_CH32_FAST_PAGE_SIZE / sizeof(uint32_t)];
    memcpy(page, data, sizeof(page));

    /* Consume the whole page before the operation, including failure paths. */
    boot_ch32_tail_consume(g_tail, g_target_config.erase_size, address - g_target_config.app_base, sizeof(page));
    boot_platform_watchdog_kick();
    const uint32_t irq = boot_ch32_irq_save();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR | FLASH_STATR_PGERR);
    bool failed = !operation_open();
    if (!failed)
    {
        FLASH_ProgramPage_Fast(address, page);
        failed = flash_has_error();
    }
    operation_close();
    boot_ch32_irq_restore(irq);
    if (failed)
    {
        return BOOT_ERR_FLASH;
    }

    for (uint32_t offset = 0U; offset < sizeof(page); offset += sizeof(uint32_t))
    {
        if (*(volatile uint32_t *)(address + offset) != page[offset / sizeof(uint32_t)])
        {
            return BOOT_ERR_FLASH;
        }
    }
    return BOOT_ERR_NONE;
}

boot_error_t boot_platform_flash_write(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (length == 0U)
    {
        return BOOT_ERR_NONE;
    }
    if (((address | length) & 1U) != 0U)
    {
        return BOOT_ERR_ALIGNMENT;
    }
    if (data == NULL || !mutable_range(address, length))
    {
        return BOOT_ERR_RANGE;
    }
    /* Preflight the complete write before programming any halfword. */
    if (!boot_ch32_tail_writable(g_tail, g_target_config.erase_size, address - g_target_config.app_base, length))
    {
        return BOOT_ERR_FLASH;
    }
    for (uint32_t offset = 0U; offset < length; offset += 2U)
    {
        if (*(volatile uint16_t *)(address + offset) != BOOT_CH32_ERASED_HALFWORD)
        {
            return BOOT_ERR_FLASH;
        }
    }
    uint32_t offset = 0U;
    while (offset < length)
    {
        const uint32_t current = address + offset;
        /* Metadata/state records retain standard programming, even if large. */
        if ((current % BOOT_CH32_FAST_PAGE_SIZE) == 0U &&
            (length - offset) >= BOOT_CH32_FAST_PAGE_SIZE &&
            current < g_target_config.metadata_base)
        {
            const boot_error_t error = program_fast_page(current, data + offset);
            if (error != BOOT_ERR_NONE)
            {
                return error;
            }
            offset += BOOT_CH32_FAST_PAGE_SIZE;
            continue;
        }

        uint16_t word;
        memcpy(&word, data + offset, sizeof(word));
        boot_ch32_tail_consume(g_tail, g_target_config.erase_size, current - g_target_config.app_base, 2U);
        boot_platform_watchdog_kick();
        const uint32_t irq = boot_ch32_irq_save();
        FLASH_Status status = FLASH_TIMEOUT;
        if (operation_open())
        {
            status = FLASH_ProgramHalfWord(current, word);
        }
        const bool failed = status != FLASH_COMPLETE || flash_has_error();
        operation_close();
        boot_ch32_irq_restore(irq);
        if (failed || *(volatile uint16_t *)current != word)
        {
            return BOOT_ERR_FLASH;
        }
        offset += 2U;
    }
    return BOOT_ERR_NONE;
}
