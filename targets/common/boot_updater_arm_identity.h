#ifndef AFFINE_BOOT_UPDATER_ARM_IDENTITY_H
#define AFFINE_BOOT_UPDATER_ARM_IDENTITY_H

#include "boot_updater.h"
#include "boot_image.h"
#include "boot_protocol.h"

static inline bool boot_arm_handler(uint32_t address)
{
    return (address & 1U) != 0U && address >= 0x08000001U && address < 0x08006000U;
}

/* AT32 SDK IRQ numbers are 67 (FS1) and 77 (HS), plus 16 core slots. */
static inline uint32_t boot_arm_variant(const uint32_t words[94], uint32_t ram_end, bool at32)
{
    if (words[0] <= 0x20000000U || words[0] > ram_end || (words[0] & 7U) != 0U ||
        !boot_arm_handler(words[1]) || words[7] != 0U || words[8] != 0U ||
        words[9] != 0U || words[10] != 0U || words[13] != 0U)
    {
        return 0U;
    }
    /* H503 has one USB transport; its layouts are bound by board/layout IDs. */
    if (!at32)
    {
        return 1U;
    }
    const uint32_t fallback = words[2];
    const uint32_t fs = words[83];
    const uint32_t hs = words[93];
    if (!boot_arm_handler(fallback) || !boot_arm_handler(fs) || !boot_arm_handler(hs))
    {
        return 0U;
    }
    if (fs != fallback && hs == fallback)
    {
        return 1U;
    }
    if (hs != fallback && fs == fallback)
    {
        return 2U;
    }
    return 0U;
}

static inline bool boot_arm_metadata(const boot_metadata_t *record, const boot_target_config_t *cfg,
                                      uint32_t app_size, uint32_t app_crc,
                                      uint32_t variant, boot_updater_identity_t *out)
{
    boot_metadata_t copy = *record;
    copy.metadata_crc32 = 0U;
    if (record->magic != BOOT_METADATA_MAGIC || record->format_version != BOOT_METADATA_FORMAT_VERSION ||
        record->metadata_crc32 == 0U ||
        boot_crc32_update(0U, &copy, sizeof(copy)) != record->metadata_crc32 ||
        record->app_base != cfg->app_base || record->image_size != app_size ||
        record->image_crc32 != app_crc)
    {
        return false;
    }
    *out = (boot_updater_identity_t){record->target_id, record->board_id, record->flash_layout_id, variant};
    return true;
}

#endif
