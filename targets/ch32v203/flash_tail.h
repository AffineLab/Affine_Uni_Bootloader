#ifndef AFFINE_CH32_FLASH_TAIL_H
#define AFFINE_CH32_FLASH_TAIL_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Write eligibility for the CH32V203F8U6 layout, one counter per erase unit
 * instead of one bit per halfword (a bitmap over 196 KiB would need 12,544 bytes of
 * the 20 KiB SRAM).
 *
 * tail[s] is the number of bytes at the end of erase unit s that were erased
 * and verified in this boot and have not been handed to a program operation
 * since. Zero-initialised RAM means "nothing writable", as for the C8 bitmap.
 * Invariant: every byte at offset o of unit s with o >= unit - tail[s] is
 * verified erased in this boot and was not programmed after that erase.
 *
 * - An erase sets tail[s] = 0 before it starts and tail[s] = unit only after
 *   the whole unit read back erased.
 * - A program of [o, o + n) inside unit s needs o >= unit - tail[s] and lowers
 *   tail[s] to unit - (o + n) before the operation, failure paths included.
 *   Nothing else changes a tail.
 *
 * So a halfword is never programmed twice without a verified erase in between.
 * The price: inside a unit, writes must ascend. The core does that (see
 * PORTING.md): DATA offsets must equal the bytes written so far, a metadata
 * copy is erased and then gets the record at 0 and the security state at 0x200,
 * clear-metadata erases and writes only at 0x200. A write below the mark is
 * refused, never let through.
 *
 * Offsets are relative to the first tracked unit; callers bound them.
 */

static inline void boot_ch32_tail_erase_begin(uint16_t *tail, uint32_t unit_index)
{
    tail[unit_index] = 0U;
}

static inline void boot_ch32_tail_erase_done(uint16_t *tail, uint32_t unit_index, uint32_t unit_size)
{
    tail[unit_index] = (uint16_t)unit_size;
}

static inline bool boot_ch32_tail_writable(const uint16_t *tail, uint32_t unit_size, uint32_t offset, uint32_t length)
{
    const uint32_t end = offset + length;
    while (offset < end)
    {
        const uint32_t unit_index = offset / unit_size;
        const uint32_t in_unit = offset % unit_size;
        uint32_t chunk = unit_size - in_unit;
        if (in_unit < unit_size - tail[unit_index])
        {
            return false;
        }
        if (chunk > end - offset)
        {
            chunk = end - offset;
        }
        offset += chunk;
    }
    return true;
}

/* Marks [offset, offset + length) and everything below it in its units as
 * used. Only ever lowers a tail, so it can never reopen a byte. */
static inline void boot_ch32_tail_consume(uint16_t *tail, uint32_t unit_size, uint32_t offset, uint32_t length)
{
    const uint32_t end = offset + length;
    while (offset < end)
    {
        const uint32_t unit_index = offset / unit_size;
        const uint32_t in_unit = offset % unit_size;
        uint32_t chunk = unit_size - in_unit;
        if (chunk > end - offset)
        {
            chunk = end - offset;
        }
        const uint32_t left = unit_size - (in_unit + chunk);
        if (left < tail[unit_index])
        {
            tail[unit_index] = (uint16_t)left;
        }
        offset += chunk;
    }
}

#endif
