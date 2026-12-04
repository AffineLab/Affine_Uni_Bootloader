#ifndef AFFINE_CH32_UPDATER_IDENTITY_H
#define AFFINE_CH32_UPDATER_IDENTITY_H

#include <stdbool.h>
#include <stdint.h>

#define BOOT_CH32_UPDATER_BOOT_SIZE 24576U

static inline bool boot_ch32_updater_handler(uint32_t address)
{
    return address >= 256U && address < BOOT_CH32_UPDATER_BOOT_SIZE && (address & 1U) == 0U;
}

/* D6 startup occupies four entry bytes followed by 63 absolute vector words. */
static inline uint32_t boot_ch32_updater_variant(const uint32_t words[64])
{
    const uint32_t insn = words[0];
    uint32_t imm;
    int32_t offset;
    if ((insn & 0xFFFU) == 0x06FU)
    {
        imm = ((insn >> 31) << 20) | (((insn >> 12) & 255U) << 12) |
              (((insn >> 20) & 1U) << 11) | (((insn >> 21) & 1023U) << 1);
        offset = (int32_t)(imm << 11) >> 11;
    }
    else if ((insn & 0xE003U) == 0xA001U)
    {
        imm = (((insn >> 12) & 1U) << 11) | (((insn >> 11) & 1U) << 4) |
              (((insn >> 9) & 3U) << 8) | (((insn >> 8) & 1U) << 10) |
              (((insn >> 7) & 1U) << 6) | (((insn >> 6) & 1U) << 7) |
              (((insn >> 3) & 7U) << 1) | (((insn >> 2) & 1U) << 5);
        offset = (int32_t)(imm << 20) >> 20;
    }
    else
    {
        return 0U;
    }
    if (offset < 256 || (uint32_t)offset >= BOOT_CH32_UPDATER_BOOT_SIZE ||
        words[1] != 0U || words[2] != 0U || words[5] != 0U ||
        words[7] != 0U || words[8] != 0U || words[11] != 0U ||
        words[12] != 0U || words[14] != 0U || words[16] != 0U)
    {
        return 0U;
    }
    const uint32_t fallback = words[3];
    const uint32_t lp = words[37];
    const uint32_t fs = words[60];
    if (!boot_ch32_updater_handler(fallback) || !boot_ch32_updater_handler(lp) ||
        !boot_ch32_updater_handler(fs))
    {
        return 0U;
    }
    if (lp != fallback && fs == fallback)
    {
        return 1U;
    }
    if (fs != fallback && lp == fallback)
    {
        return 2U;
    }
    return 0U;
}

#endif
