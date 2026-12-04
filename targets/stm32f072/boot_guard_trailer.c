#include "stm32f0xx.h"
#include "guard_trailer.h"
#include "targets/common/boot_jump.h"

#define GUARD_CODE __attribute__((section(".entry_guard.code"), noinline, noreturn))
#define BOOT_BASE 0x08000000U
#define REQUEST_ADDRESS 0x20003F00U
#define ROM_ADDRESS 0x1FFFC800U
#define ROM_REQUEST 0x55444621U

static GUARD_CODE void guard_rom(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGCOMPEN;
    (void)RCC->APB2ENR;
    SYSCFG->CFGR1 = (SYSCFG->CFGR1 & ~SYSCFG_CFGR1_MEM_MODE) | SYSCFG_CFGR1_MEM_MODE_0;
    (void)SYSCFG->CFGR1;
    const uint32_t *rom = (const uint32_t *)ROM_ADDRESS;
    __DSB();
    __ISB();
    __enable_irq();
    boot_jump_with_stack(rom[0], rom[1]);
}

static GUARD_CODE void guard_reset(void)
{
    const uint32_t *body = (const uint32_t *)(BOOT_BASE + F072_GUARD_PAGE_SIZE);
    const uint32_t *trailer = (const uint32_t *)(BOOT_BASE + F072_GUARD_TRAILER_OFFSET);
    volatile uint32_t *request = (volatile uint32_t *)REQUEST_ADDRESS;
    __disable_irq();
    NVIC->ICER[0] = UINT32_MAX;
    NVIC->ICPR[0] = UINT32_MAX;
    SysTick->CTRL = 0U;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    if ((RCC->APB1ENR & RCC_APB1ENR_USBEN) != 0U)
    {
        RCC->APB1RSTR |= RCC_APB1RSTR_USBRST;
        RCC->APB1RSTR &= ~RCC_APB1RSTR_USBRST;
    }
    if (*request == ROM_REQUEST)
    {
        *request = 0U;
        guard_rom();
    }
    if (!f072_guard_body_matches(body, trailer) || body[0] != REQUEST_ADDRESS ||
        (body[1] & 1U) == 0U || body[1] < BOOT_BASE + F072_GUARD_PAGE_SIZE ||
        body[1] >= BOOT_BASE + F072_GUARD_TRAILER_OFFSET)
    {
        guard_rom();
    }
    volatile uint32_t *vectors = (volatile uint32_t *)0x20000000U;
    for (uint32_t i = 0; i < 48U; ++i)
    {
        vectors[i] = body[i];
    }
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGCOMPEN;
    (void)RCC->APB2ENR;
    SYSCFG->CFGR1 |= SYSCFG_CFGR1_MEM_MODE;
    __DSB();
    __ISB();
    __enable_irq();
    boot_jump_with_stack(body[0], body[1]);
}

__attribute__((section(".entry_guard.vectors"), used))
static const uintptr_t guard_vectors[48] = {
    REQUEST_ADDRESS, (uintptr_t)guard_reset, (uintptr_t)guard_rom, (uintptr_t)guard_rom
};

/* Freeze the legacy handoff word with the rest of the recovery page. */
__attribute__((section(".entry_guard.info"), used))
static const uint32_t guard_info[4] = {0x44524147U, 0, 0, 0x00010006U};

/* The factory profile is outside the board record and inside the frozen page. */
__attribute__((section(".guard_profile"), used))
static const uint32_t guard_profile[2] = {F072_GUARD_PROFILE_MAGIC, UINT32_MAX};

__attribute__((section(".guard_trailer"), used))
static const uint32_t guard_trailer[4] = {F072_GUARD_TRAILER_MAGIC, 0, UINT32_MAX, UINT32_MAX};
