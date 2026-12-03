#include "targets/common/boot_updater_arm.h"
#include "stm32h5xx.h"

#define FLASH_ERRORS (FLASH_SR_WRPERR | FLASH_SR_PGSERR | FLASH_SR_STRBERR | FLASH_SR_INCERR | FLASH_SR_OPTCHANGEERR)
static bool opened;
static volatile uint32_t ecc_errors;

UPDATER_RAM void updater_watchdog(void)
{
    IWDG->KR = 0xAAAAU;
}

uint32_t updater_ecc_count(void)
{
    return ecc_errors;
}

UPDATER_RAM void NMI_Handler(void)
{
    if ((FLASH->ECCDETR & FLASH_ECCR_ECCD) != 0U)
    {
        FLASH->ECCDETR |= FLASH_ECCR_ECCD;
        ++ecc_errors;
        return;
    }
    __disable_irq();
    for (;;)
    {
        updater_watchdog();
    }
}

static UPDATER_RAM bool flash_wait(void)
{
    while ((FLASH_NS->NSSR & (FLASH_SR_BSY | FLASH_SR_WBNE | FLASH_SR_DBNE)) != 0U)
    {
        updater_watchdog();
    }
    return (FLASH_NS->NSSR & FLASH_ERRORS) == 0U;
}

static UPDATER_RAM bool flash_open(void)
{
    if (!flash_wait())
    {
        return false;
    }
    if ((FLASH_NS->NSCR & FLASH_CR_LOCK) != 0U)
    {
        FLASH_NS->NSKEYR = 0x45670123U;
        FLASH_NS->NSKEYR = 0xCDEF89ABU;
    }
    opened = true;
    FLASH_NS->NSCCR = FLASH_ERRORS | FLASH_SR_EOP;
    return (FLASH_NS->NSCR & FLASH_CR_LOCK) == 0U;
}

UPDATER_RAM bool updater_erase(uint32_t offset)
{
    if (offset >= UPDATER_BOOT_SIZE || offset % UPDATER_ERASE_SIZE != 0U || !flash_open())
    {
        return false;
    }
    updater_watchdog();
    /* All three boot sectors are in bank 1, including with the Keychip layout. */
    FLASH_NS->NSCR &= ~(FLASH_CR_SNB | FLASH_CR_BKSEL);
    FLASH_NS->NSCR |= FLASH_CR_SER | ((offset / 8192U) << FLASH_CR_SNB_Pos) | FLASH_CR_START;
    bool ok = flash_wait();
    FLASH_NS->NSCR &= ~FLASH_CR_SER;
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
    uint32_t errors = ecc_errors;
    for (uint32_t i = 0U; i < length / 4U; ++i)
    {
        if (dst[i] != UINT32_MAX || ecc_errors != errors)
        {
            return false;
        }
    }
    for (uint32_t i = 0U; i < length / 4U; i += 4U)
    {
        updater_watchdog();
        FLASH_NS->NSCCR = FLASH_ERRORS | FLASH_SR_EOP;
        FLASH_NS->NSCR |= FLASH_CR_PG;
        dst[i] = src[i];
        dst[i + 1U] = src[i + 1U];
        dst[i + 2U] = src[i + 2U];
        dst[i + 3U] = src[i + 3U];
        bool ok = flash_wait();
        FLASH_NS->NSCR &= ~FLASH_CR_PG;
        if (!ok || ecc_errors != errors)
        {
            return false;
        }
        for (uint32_t j = 0U; j < 4U; ++j)
        {
            if (dst[i + j] != src[i + j] || ecc_errors != errors)
            {
                return false;
            }
        }
    }
    return true;
}

UPDATER_RAM void updater_lock(void)
{
    if (opened)
    {
        FLASH_NS->NSCR |= FLASH_CR_LOCK;
        opened = false;
    }
}
