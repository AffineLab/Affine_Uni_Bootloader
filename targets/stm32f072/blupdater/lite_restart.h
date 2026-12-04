#ifndef AFFINE_F072_LITE_RESTART_H
#define AFFINE_F072_LITE_RESTART_H

#include "stm32f0xx.h"

static inline __attribute__((noreturn)) void boot_f072_restart_lite(uint32_t address)
{
    const uint32_t *vectors = (const uint32_t *)address;
    SysTick->CTRL = 0U;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    NVIC->ICER[0] = UINT32_MAX;
    NVIC->ICPR[0] = UINT32_MAX;
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGCOMPEN;
    (void)RCC->APB2ENR;
    SYSCFG->CFGR1 &= ~SYSCFG_CFGR1_MEM_MODE;
    __DSB();
    __ISB();
    __asm volatile("msr msp, %0\n cpsie i\n bx %1" :: "r" (vectors[0]), "r" (vectors[1]) : "memory");
    __builtin_unreachable();
}

#endif
