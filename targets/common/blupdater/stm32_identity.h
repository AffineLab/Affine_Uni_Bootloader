#ifndef AFFINE_STM32_UPDATER_IDENTITY_H
#define AFFINE_STM32_UPDATER_IDENTITY_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "targets/common/boot_updater_arm_identity.h"

#if defined(AFFINE_UPDATER_G431)
#define UPDATER_VARIANT_IS_F072 false
#define STAMP_OFFSET 0x1D8U
#else
#define UPDATER_VARIANT_IS_F072 true
#define STAMP_OFFSET 0xC0U
#endif

static inline bool boot_f072_restart_entry(const uint32_t vectors[2], uint32_t ram_end)
{
    return vectors[0] > 0x20000000U && vectors[0] <= ram_end && (vectors[0] & 7U) == 0U &&
           boot_arm_handler(vectors[1]);
}

static inline bool boot_f072_restart_after_update(boot_updater_outcome_t outcome,
                                                  const uint32_t vectors[2], uint32_t ram_end)
{
    return outcome != BOOT_UPDATER_MAY_BE_DAMAGED && boot_f072_restart_entry(vectors, ram_end);
}

#define BOOT_F072_VARIANT_USART2 4U

static inline uint32_t boot_stm32_variant(const uint32_t vectors[48], uint32_t ram_end, bool f072)
{
    if (!boot_f072_restart_entry(vectors, ram_end))
    {
        return 0U;
    }
    if (!f072)
    {
        return 1U;
    }
    /* F072 IRQs 27, 28, 31. Unused external IRQs share the NMI weak alias. */
    const uint32_t fallback = vectors[2];
    const uint32_t uart1 = vectors[43];
    const uint32_t uart2 = vectors[44];
    const uint32_t usb = vectors[47];
    if (!boot_arm_handler(fallback) || !boot_arm_handler(uart1) ||
        !boot_arm_handler(uart2) || !boot_arm_handler(usb) ||
        (uart1 != fallback && uart2 != fallback))
    {
        return 0U;
    }
    return (usb != fallback ? 1U : 0U) |
           (uart1 != fallback ? 2U : uart2 != fallback ? 2U | BOOT_F072_VARIANT_USART2 : 0U);
}

static inline bool boot_stm32_guard_valid(const uint8_t *image, uint32_t size, uint32_t record_offset)
{
    uint32_t record[3];
    if (size < record_offset + 16U)
    {
        return false;
    }
    memcpy(record, image + record_offset, sizeof(record));
    if (record[0] != 0x44524147U || record[1] == 0U || record[1] > size ||
        ((record[1] | size) & 3U) != 0U)
    {
        return false;
    }
    const uint32_t start = size - record[1];
    if (start < record_offset + 16U || start > 2048U)
    {
        return false;
    }
    uint32_t sum = 0U;
    for (uint32_t i = start; i < size; i += 4U)
    {
        uint32_t word;
        memcpy(&word, image + i, sizeof(word));
        sum = ((sum << 5) | (sum >> 27)) ^ word;
    }
    return sum == record[2];
}

#endif
