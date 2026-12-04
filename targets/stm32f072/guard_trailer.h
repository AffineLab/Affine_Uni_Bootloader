#ifndef AFFINE_F072_GUARD_TRAILER_H
#define AFFINE_F072_GUARD_TRAILER_H

#include <stdbool.h>
#include <stdint.h>

#define F072_GUARD_PAGE_SIZE 0x800U
#define F072_GUARD_TRAILER_OFFSET 0x5FF0U
#define F072_GUARD_TRAILER_MAGIC 0x32445247U /* GRD2 */
#define F072_GUARD_BODY_LENGTH (F072_GUARD_TRAILER_OFFSET - F072_GUARD_PAGE_SIZE)
#define F072_GUARD_PROFILE_OFFSET 0x7B8U
#define F072_GUARD_PROFILE_MAGIC 0x325A5246U /* FRZ2 */
#define F072_GUARD_PROFILE_MONICA 0x434E4F4DU /* MONC */
#define F072_GUARD_PROFILE_LITE 0x4554494CU /* LITE */

__attribute__((always_inline)) static inline bool f072_guard_body_matches(const volatile uint32_t *body,
                                                                          const volatile uint32_t *trailer)
{
    if (trailer[0] != F072_GUARD_TRAILER_MAGIC ||
        trailer[1] != F072_GUARD_BODY_LENGTH || trailer[3] != ~trailer[2])
    {
        return false;
    }
    const volatile uint8_t *bytes = (const volatile uint8_t *)body;
    uint32_t crc = UINT32_MAX;
    for (uint32_t i = 0; i < F072_GUARD_BODY_LENGTH; ++i)
    {
        crc ^= bytes[i];
        for (uint32_t bit = 0; bit < 8U; ++bit)
        {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc == trailer[2];
}

#endif
