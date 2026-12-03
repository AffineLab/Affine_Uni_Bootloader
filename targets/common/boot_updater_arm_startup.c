#include "boot_updater_arm.h"
#if defined(AFFINE_UPDATER_AT32)
#include "at32f402_405.h"
#elif defined(AFFINE_UPDATER_F072)
#include "stm32f0xx.h"
#elif defined(AFFINE_UPDATER_G431)
#include "stm32g4xx.h"
#else
#include "stm32h5xx.h"
#endif

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
void NMI_Handler(void);
void Reset_Handler(void);
#if defined(AFFINE_UPDATER_F072)
#define VECTOR_WORDS 48U
#define ram_vectors ((volatile uint32_t *)0x20000000UL)
#else
#define VECTOR_WORDS 16U
static uint32_t ram_vectors[128] __attribute__((aligned(512)));
#endif

static UPDATER_RAM void fault_halt(void)
{
    __disable_irq();
    for (;;)
    {
        updater_watchdog();
    }
}

__attribute__((section(".isr_vector"), used))
const uintptr_t updater_vectors[VECTOR_WORDS] = {
    (uintptr_t)&_estack, (uintptr_t)Reset_Handler, (uintptr_t)NMI_Handler,
    (uintptr_t)fault_halt, (uintptr_t)fault_halt, (uintptr_t)fault_halt,
    (uintptr_t)fault_halt, 0U, 0U, 0U, 0U, (uintptr_t)fault_halt,
    (uintptr_t)fault_halt, 0U, (uintptr_t)fault_halt, (uintptr_t)fault_halt
};

void Reset_Handler(void)
{
    __disable_irq();
    uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata; ++dst)
    {
        *dst = *src++;
    }
    for (uint32_t *dst = &_sbss; dst < &_ebss; ++dst)
    {
        *dst = 0U;
    }
#if defined(AFFINE_UPDATER_F072)
    for (uint32_t i = 0U; i < VECTOR_WORDS; ++i)
    {
        ram_vectors[i] = i < 16U ? updater_vectors[i] : (uint32_t)fault_halt;
    }
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGCOMPEN;
    (void)RCC->APB2ENR;
    SYSCFG->CFGR1 |= SYSCFG_CFGR1_MEM_MODE;
#else
    for (uint32_t i = 0U; i < 128U; ++i)
    {
        ram_vectors[i] = i < 16U ? updater_vectors[i] : (uint32_t)fault_halt;
    }
    SCB->VTOR = (uint32_t)ram_vectors;
#endif
    SysTick->CTRL = 0U;
    __DSB();
    __ISB();
    updater_main();
    fault_halt();
}
