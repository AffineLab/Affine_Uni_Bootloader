#include "main.h"

HAL_StatusTypeDef HAL_InitTick(uint32_t priority)
{
#if defined(STM32F072xB)
    const uint32_t ticks = SystemCoreClock == HSI_VALUE ? 8000U : 48000U;
#elif defined(STM32G431xx)
    const uint32_t ticks = SystemCoreClock == HSI_VALUE ? 16000U : 168000U;
#elif defined(STM32H503xx)
    const uint32_t ticks = 64000U;
#endif
    if (priority >= (1UL << __NVIC_PRIO_BITS))
    {
        return HAL_ERROR;
    }
    NVIC_SetPriority(SysTick_IRQn, priority);
    uwTickPrio = priority;
    SysTick->LOAD = ticks - 1U;
    SysTick->VAL = 0U;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
    return HAL_OK;
}

void SysTick_Handler(void)
{
    ++uwTick;
}
