#include "targets/common/boot_updater_arm.h"
#include "at32f402_405.h"

static bool opened;

UPDATER_RAM void updater_watchdog(void)
{
    WDT->cmd = WDT_CMD_RELOAD;
}

uint32_t updater_ecc_count(void)
{
    return 0U;
}

UPDATER_RAM void NMI_Handler(void)
{
    __disable_irq();
    for (;;)
    {
        updater_watchdog();
    }
}

static UPDATER_RAM bool flash_wait(void)
{
    while (FLASH->sts_bit.obf != 0U)
    {
        updater_watchdog();
    }
    return (FLASH->sts & (FLASH_PRGMERR_FLAG | FLASH_EPPERR_FLAG)) == 0U;
}

static UPDATER_RAM bool flash_open(void)
{
    if (!flash_wait())
    {
        return false;
    }
    if (FLASH->ctrl_bit.oplk != 0U)
    {
        FLASH->unlock = FLASH_UNLOCK_KEY1;
        FLASH->unlock = FLASH_UNLOCK_KEY2;
    }
    opened = true;
    FLASH->sts = FLASH_PRGMERR_FLAG | FLASH_EPPERR_FLAG | FLASH_ODF_FLAG;
    return FLASH->ctrl_bit.oplk == 0U;
}

UPDATER_RAM bool updater_erase(uint32_t offset)
{
    if (offset >= UPDATER_BOOT_SIZE || offset % UPDATER_ERASE_SIZE != 0U || !flash_open())
    {
        return false;
    }
    updater_watchdog();
    FLASH->ctrl_bit.secers = 1U;
    FLASH->addr = UPDATER_FLASH_BASE + offset;
    FLASH->ctrl_bit.erstr = 1U;
    bool ok = flash_wait();
    FLASH->ctrl_bit.secers = 0U;
    return ok;
}

UPDATER_RAM bool updater_program(uint32_t offset, const uint8_t *data, uint32_t length)
{
    if (length != 256U || offset % 256U != 0U || offset > UPDATER_BOOT_SIZE - length ||
        ((uintptr_t)data & 15U) != 0U || !opened)
    {
        return false;
    }
    volatile uint32_t *dst = (volatile uint32_t *)(UPDATER_FLASH_BASE + offset);
    const uint32_t *src = (const uint32_t *)data;
    for (uint32_t i = 0U; i < length / 4U; ++i)
    {
        if (dst[i] != UINT32_MAX)
        {
            return false;
        }
    }
    for (uint32_t i = 0U; i < length / 4U; ++i)
    {
        updater_watchdog();
        FLASH->sts = FLASH_PRGMERR_FLAG | FLASH_EPPERR_FLAG | FLASH_ODF_FLAG;
        FLASH->ctrl_bit.fprgm = 1U;
        dst[i] = src[i];
        bool ok = flash_wait();
        FLASH->ctrl_bit.fprgm = 0U;
        if (!ok || dst[i] != src[i])
        {
            return false;
        }
    }
    return true;
}

UPDATER_RAM void updater_lock(void)
{
    if (opened)
    {
        FLASH->ctrl_bit.oplk = 1U;
        opened = false;
    }
}
