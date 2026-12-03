#include "targets/common/boot_updater_arm.h"

#if defined(AFFINE_UPDATER_G431)
#include "stm32g4xx.h"
#define FLASH_ERRORS (FLASH_SR_OPERR | FLASH_SR_PROGERR | FLASH_SR_WRPERR | \
                      FLASH_SR_PGAERR | FLASH_SR_SIZERR | FLASH_SR_PGSERR | \
                      FLASH_SR_MISERR | FLASH_SR_FASTERR | FLASH_SR_RDERR)
static volatile uint32_t ecc_errors;
#else
#include "stm32f0xx.h"
#define FLASH_ERRORS (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)
#endif

UPDATER_RAM void updater_watchdog(void)
{
    IWDG->KR = 0xAAAAU;
}

UPDATER_RAM void NMI_Handler(void)
{
#if defined(AFFINE_UPDATER_G431)
    if ((FLASH->ECCR & FLASH_ECCR_ECCD) != 0U)
    {
        FLASH->ECCR |= FLASH_ECCR_ECCD;
        ++ecc_errors;
        return;
    }
#endif
    for (;;)
    {
        updater_watchdog();
    }
}

uint32_t updater_ecc_count(void)
{
#if defined(AFFINE_UPDATER_G431)
    return ecc_errors;
#else
    return 0U;
#endif
}

static UPDATER_RAM bool wait_idle(void)
{
    while ((FLASH->SR & FLASH_SR_BSY) != 0U)
    {
        updater_watchdog();
    }
    return (FLASH->SR & FLASH_ERRORS) == 0U;
}

static bool unlock_flash(void)
{
    if ((FLASH->CR & FLASH_CR_LOCK) != 0U)
    {
#if defined(AFFINE_UPDATER_G431)
        /* Keep reads uncached throughout verification. The reset restores ACR. */
        FLASH->ACR &= ~(FLASH_ACR_ICEN | FLASH_ACR_DCEN);
        FLASH->ACR |= FLASH_ACR_ICRST | FLASH_ACR_DCRST;
        FLASH->ACR &= ~(FLASH_ACR_ICRST | FLASH_ACR_DCRST);
        __DSB();
        __ISB();
#endif
        FLASH->KEYR = 0x45670123U;
        FLASH->KEYR = 0xCDEF89ABU;
    }
    return (FLASH->CR & FLASH_CR_LOCK) == 0U;
}

static UPDATER_RAM bool erase_page(uint32_t offset)
{
    (void)wait_idle();
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
#if defined(AFFINE_UPDATER_G431)
    FLASH->CR = (FLASH->CR & ~FLASH_CR_PNB) | FLASH_CR_PER |
                ((offset / UPDATER_ERASE_SIZE) << FLASH_CR_PNB_Pos);
#else
    FLASH->CR |= FLASH_CR_PER;
    FLASH->AR = UPDATER_FLASH_BASE + offset;
#endif
    FLASH->CR |= FLASH_CR_STRT;
    const bool ok = wait_idle();
#if defined(AFFINE_UPDATER_G431)
    FLASH->CR &= ~(FLASH_CR_PER | FLASH_CR_PNB);
#else
    FLASH->CR &= ~FLASH_CR_PER;
#endif
    return ok;
}

static UPDATER_RAM bool program_page(uint32_t address, const uint8_t *data, uint32_t length)
{
    (void)wait_idle();
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR |= FLASH_CR_PG;
    bool ok = true;
    for (uint32_t i = 0U; i < length; i += UPDATER_WRITE_SIZE)
    {
#if defined(AFFINE_UPDATER_G431)
        /* The engine stages an aligned flash-independent buffer in SRAM. */
        const uint32_t *source = (const uint32_t *)(const void *)(data + i);
        volatile uint32_t *destination = (volatile uint32_t *)(address + i);
        destination[0] = source[0];
        __ISB();
        destination[1] = source[1];
#else
        const uint16_t value = data[i] | ((uint16_t)data[i + 1U] << 8U);
        *(volatile uint16_t *)(address + i) = value;
#endif
        if (!wait_idle())
        {
            ok = false;
            break;
        }
        FLASH->SR = FLASH_SR_EOP;
    }
    FLASH->CR &= ~FLASH_CR_PG;
    return ok;
}

static bool in_writable_region(uint32_t offset, uint32_t length)
{
#if defined(AFFINE_UPDATER_KEEP_GUARD)
    if (offset < UPDATER_ERASE_SIZE)
    {
        return false;
    }
#endif
    return offset < UPDATER_BOOT_SIZE && length <= UPDATER_BOOT_SIZE - offset;
}

bool updater_erase(uint32_t offset)
{
    return offset % UPDATER_ERASE_SIZE == 0U && in_writable_region(offset, UPDATER_ERASE_SIZE) &&
           unlock_flash() && erase_page(offset);
}

bool updater_program(uint32_t offset, const uint8_t *data, uint32_t length)
{
    return offset % BOOT_UPDATER_UNIT == 0U && length == BOOT_UPDATER_UNIT &&
           in_writable_region(offset, length) && program_page(UPDATER_FLASH_BASE + offset, data, length);
}

void updater_lock(void)
{
    FLASH->CR |= FLASH_CR_LOCK;
}
