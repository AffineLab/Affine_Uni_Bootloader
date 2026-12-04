#ifndef AFFINE_CH32_SYSTICK_H
#define AFFINE_CH32_SYSTICK_H

#include <stdint.h>

static inline uint32_t boot_ch32_systick_millis(uint32_t high, uint32_t low)
{
    const uint32_t cycles_per_ms = 48000U;
    /* Divide in 16-bit limbs. Even the largest remainder shifted by 16 fits
       in 32 bits. The quotient above these two limbs wraps out of uint32_t. */
    const uint32_t upper = ((high % cycles_per_ms) << 16U) | (low >> 16U);
    const uint32_t lower = ((upper % cycles_per_ms) << 16U) | (low & UINT16_MAX);
    return ((upper / cycles_per_ms) << 16U) | (lower / cycles_per_ms);
}

#endif
