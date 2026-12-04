#include "boot_image.h"
#include "boot_target_ids.h"

#include <string.h>

#include "boot_platform.h"
#include "boot_protocol.h"
#if defined(AFFINE_BOOT_CH32V203)
#include "targets/ch32v203/app_entry.h"
#endif
#if defined(AFFINE_BOOT_ESP32S3)
#include "esp_app_format.h"
#endif

/* Metadata sizes of the layouts that kept the security state right behind the
 * record (rounded up to the write unit), from board identity binding on. */
static const uint16_t g_legacy_metadata_sizes[] = {352U, 356U, 360U, 368U};

bool boot_flash_read(uint32_t address, void *out, uint32_t length)
{
    const uint32_t ecc_errors = boot_platform_flash_ecc_error_count();

    memcpy(out, (const void *)address, length);
    return boot_platform_flash_ecc_error_count() == ecc_errors;
}

uint32_t boot_metadata_crc32(const boot_metadata_t *metadata)
{
    boot_metadata_t copy;

    if (metadata == NULL)
    {
        return 0U;
    }

    copy = *metadata;
    copy.metadata_crc32 = 0U;
    return boot_crc32_update(0U, &copy, sizeof(copy));
}

void boot_metadata_update_crc(boot_metadata_t *metadata)
{
    if (metadata == NULL)
    {
        return;
    }

    metadata->metadata_crc32 = 0U;
    metadata->metadata_crc32 = boot_metadata_crc32(metadata);
}

uint32_t boot_security_state_crc32(const boot_security_state_t *state)
{
    boot_security_state_t copy;

    if (state == NULL)
    {
        return 0U;
    }

    copy = *state;
    copy.state_crc32 = 0U;
    return boot_crc32_update(0U, &copy, sizeof(copy));
}

void boot_security_state_update_crc(boot_security_state_t *state)
{
    if (state == NULL)
    {
        return;
    }

    state->state_crc32 = 0U;
    state->state_crc32 = boot_security_state_crc32(state);
}

void boot_security_state_prepare(const boot_target_config_t *cfg,
                                 boot_security_state_t *state,
                                 uint32_t rollback_floor_version)
{
    if ((cfg == NULL) || (state == NULL))
    {
        return;
    }

    memset(state, 0, sizeof(*state));
    state->magic = BOOT_SECURITY_STATE_MAGIC;
    state->format_version = BOOT_SECURITY_STATE_VERSION;
    state->target_id = cfg->target_id;
    state->board_id = cfg->board_id;
    state->flash_layout_id = cfg->flash_layout_id;
    state->rollback_floor_version = rollback_floor_version;
    state->flags = BOOT_SECURITY_STATE_FLAG_ROLLBACK_FLOOR_VALID;
    boot_security_state_update_crc(state);
}

#if !defined(AFFINE_BOOT_CH32V203) && !defined(AFFINE_BOOT_ESP32S3)
static bool boot_address_in_sram(const boot_target_config_t *cfg, uint32_t addr)
{
    const uint32_t sram_end = cfg->sram_base + cfg->sram_size;
    return (addr >= cfg->sram_base) && (addr <= sram_end);
}

static bool boot_address_in_app_slot(const boot_target_config_t *cfg, uint32_t addr)
{
    return (addr >= cfg->app_base) &&
           ((addr - cfg->app_base) < cfg->app_size);
}

#endif

bool boot_image_vector_is_valid(const boot_target_config_t *cfg, uint32_t app_base)
{
#if defined(AFFINE_BOOT_CH32V203)
    uint32_t words[2];
    return boot_flash_read(app_base, words, sizeof(words)) &&
           boot_ch32_entry_prepare(cfg, app_base, words, NULL);
#elif defined(AFFINE_BOOT_ESP32S3)
    esp_image_header_t header;
    return app_base == cfg->app_base && cfg->app_size >= sizeof(header) &&
           boot_flash_read(app_base, &header, sizeof(header)) &&
           header.magic == ESP_IMAGE_HEADER_MAGIC &&
           header.chip_id == ESP_CHIP_ID_ESP32S3 &&
           header.segment_count > 0 && header.segment_count <= ESP_IMAGE_MAX_SEGMENTS;
#else
    uint32_t vt[2];
    uint32_t initial_sp;
    uint32_t reset_handler;
    uint32_t reset_handler_addr;

    if (!boot_flash_read(app_base, vt, sizeof(vt)))
    {
        return false;
    }

    initial_sp = vt[0];
    reset_handler = vt[1];
    reset_handler_addr = reset_handler & ~1UL;

    if (!boot_address_in_sram(cfg, initial_sp))
    {
        return false;
    }

    if ((reset_handler & 1U) == 0U)
    {
        return false;
    }

    return boot_address_in_app_slot(cfg, reset_handler_addr);
#endif
}

bool boot_metadata_is_valid(const boot_target_config_t *cfg, const boot_metadata_t *metadata)
{
    const uint32_t slot_size = cfg->app_size;

    if (metadata->magic != BOOT_METADATA_MAGIC)
    {
        return false;
    }

    if (metadata->target_id != cfg->target_id)
    {
        return false;
    }

    if (metadata->board_id != cfg->board_id
#if !defined(AFFINE_LEGACY_IDS)
        && metadata->board_id != BOOT_BOARD_WILDCARD(cfg->target_id)
#endif
       )
    {
        return false;
    }

    if (metadata->flash_layout_id != cfg->flash_layout_id)
    {
        return false;
    }

    if (metadata->app_base != cfg->app_base)
    {
        return false;
    }

    if (metadata->image_size == 0U)
    {
        return false;
    }

    if (metadata->image_size > slot_size)
    {
        return false;
    }

    if (metadata->format_version != BOOT_METADATA_FORMAT_VERSION)
    {
        return false;
    }

    return (metadata->metadata_crc32 != 0U) && (metadata->metadata_crc32 == boot_metadata_crc32(metadata));
}

bool boot_metadata_select_valid(const boot_target_config_t *cfg, boot_metadata_t *out_metadata)
{
    const uint32_t copy_count = boot_metadata_copy_count(cfg);

    for (uint32_t copy = 0U; copy < copy_count; ++copy)
    {
        boot_metadata_t candidate;

        if (!boot_metadata_read_copy(cfg, copy, &candidate))
        {
            continue;
        }

        if (out_metadata != NULL)
        {
            *out_metadata = candidate;
        }
        return true;
    }

    return false;
}

bool boot_metadata_read_copy(const boot_target_config_t *cfg, uint32_t copy_index, boot_metadata_t *out_metadata)
{
    return boot_flash_read(boot_metadata_copy_address(cfg, copy_index), out_metadata, sizeof(*out_metadata)) &&
           boot_metadata_is_valid(cfg, out_metadata);
}

bool boot_security_state_is_valid(const boot_target_config_t *cfg, const boot_security_state_t *state)
{
    if (state->magic != BOOT_SECURITY_STATE_MAGIC)
    {
        return false;
    }

    if (state->format_version != BOOT_SECURITY_STATE_VERSION)
    {
        return false;
    }

    if (state->target_id != cfg->target_id)
    {
        return false;
    }

    if (state->board_id != cfg->board_id)
    {
        return false;
    }

    if (state->flash_layout_id != cfg->flash_layout_id)
    {
        return false;
    }

    if ((state->flags & BOOT_SECURITY_STATE_FLAG_ROLLBACK_FLOOR_VALID) == 0U)
    {
        return false;
    }

    return (state->state_crc32 != 0U) && (state->state_crc32 == boot_security_state_crc32(state));
}

bool boot_security_state_select_valid(const boot_target_config_t *cfg, boot_security_state_t *out_state)
{
    const uint32_t copy_count = boot_metadata_copy_count(cfg);
    const uint32_t align = (cfg->write_size == 0U) ? 4U : cfg->write_size;
    const uint32_t legacy_count = (uint32_t)(sizeof(g_legacy_metadata_sizes) / sizeof(g_legacy_metadata_sizes[0]));

    /* The current offset first, then where older layouts kept it. */
    for (uint32_t slot = 0U; slot <= legacy_count; ++slot)
    {
        const uint32_t offset = (slot == 0U)
            ? boot_security_state_offset(cfg)
            : ((g_legacy_metadata_sizes[slot - 1U] + align - 1U) & ~(align - 1U));

        if ((offset + (uint32_t)sizeof(boot_security_state_t)) > cfg->erase_size)
        {
            continue;
        }

        for (uint32_t copy = 0U; copy < copy_count; ++copy)
        {
            boot_security_state_t candidate;

            if (!boot_flash_read(boot_metadata_copy_address(cfg, copy) + offset, &candidate, sizeof(candidate)) ||
                !boot_security_state_is_valid(cfg, &candidate))
            {
                continue;
            }

            if (out_state != NULL)
            {
                *out_state = candidate;
            }
            return true;
        }
    }

    return false;
}

bool boot_image_crc_is_valid(const boot_metadata_t *metadata)
{
    const uint8_t *image = (const uint8_t *)metadata->app_base;
    const uint32_t ecc_errors = boot_platform_flash_ecc_error_count();
    const uint32_t crc = boot_crc32_update(0U, image, metadata->image_size);

    return (boot_platform_flash_ecc_error_count() == ecc_errors) && (crc == metadata->image_crc32);
}

bool boot_image_is_committed_and_valid(const boot_target_config_t *cfg, const boot_metadata_t *metadata)
{
    if (!boot_metadata_is_valid(cfg, metadata))
    {
        return false;
    }

    if (!boot_image_vector_is_valid(cfg, metadata->app_base))
    {
        return false;
    }

    return boot_image_crc_is_valid(metadata);
}
