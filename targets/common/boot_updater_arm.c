#include "boot_updater_arm.h"
#include "boot_updater_arm_identity.h"
#include "updater_image.h"

#if defined(AFFINE_UPDATER_AT32)
#include "at32f402_405.h"
#elif defined(AFFINE_UPDATER_F072)
#include "stm32f0xx.h"
#include "targets/stm32_blupdater/identity.h"
#elif defined(AFFINE_UPDATER_G431)
#include "stm32g4xx.h"
#include "targets/stm32_blupdater/identity.h"
#else
#include "stm32h5xx.h"
#endif

#include <string.h>

extern const uint8_t __updater_image_size[];
volatile uint32_t g_updater_result;

static void service(void *context)
{
    (void)context;
    updater_watchdog();
}

static bool checked_read(uint32_t address, void *out, uint32_t length)
{
    uint32_t errors = updater_ecc_count();
    memcpy(out, (const void *)address, length);
    return errors == updater_ecc_count();
}

static uint32_t current_variant(void)
{
#if defined(AFFINE_UPDATER_F072) || defined(AFFINE_UPDATER_G431)
    uint32_t words[48];
    return checked_read(UPDATER_FLASH_BASE, words, sizeof(words)) ?
           boot_stm32_variant(words, UPDATER_REQUEST, UPDATER_VARIANT_IS_F072) : 0U;
#else
    uint32_t words[94];
    if (!checked_read(UPDATER_FLASH_BASE, words, sizeof(words)))
    {
        return 0U;
    }
    return boot_arm_variant(words, UPDATER_REQUEST,
#if defined(AFFINE_UPDATER_AT32)
                            true);
#else
                            false);
#endif
#endif
}

static bool running_identity(void *context, boot_updater_identity_t *out)
{
    (void)context;
#if defined(AFFINE_UPDATER_KEEP_GUARD) || defined(AFFINE_UPDATER_GUARD_FIRST)
    if (!boot_stm32_guard_valid(g_updater_image, g_updater_header.image_size, STAMP_OFFSET))
    {
        return false;
    }
#endif
    uint32_t crc = 0U;
    const uint32_t size = (uint32_t)__updater_image_size;
    for (uint32_t offset = 0U; offset < size; offset += 256U)
    {
        updater_watchdog();
        const uint32_t n = size - offset < 256U ? size - offset : 256U;
        crc = boot_crc32_update(crc, (const void *)(g_target_config.app_base + offset), n);
    }
    /* Includes any ECC NMI during the engine's direct capsule CRC/SHA reads. */
    if (updater_ecc_count() != 0U)
    {
        return false;
    }
#if defined(AFFINE_UPDATER_F072) || defined(AFFINE_UPDATER_G431)
    const uint32_t stride = g_target_config.erase_size;
    const uint32_t copies = g_target_config.metadata_size / stride;
#else
    const uint32_t stride = UPDATER_ERASE_SIZE;
    const uint32_t copies = 2U;
#endif
    for (uint32_t copy = 0U; copy < copies; ++copy)
    {
        boot_metadata_t metadata;
        if (checked_read(g_target_config.metadata_base + copy * stride,
                         &metadata, sizeof(metadata)) &&
            boot_arm_metadata(&metadata, &g_target_config, size, crc, current_variant(), out))
        {
            return true;
        }
    }
    return false;
}

static bool read_boot(void *context, uint32_t offset, uint8_t *out, uint32_t length)
{
    (void)context;
    return offset <= UPDATER_BOOT_SIZE && length <= UPDATER_BOOT_SIZE - offset &&
           checked_read(UPDATER_FLASH_BASE + offset, out, length);
}

static bool erase_boot(void *context, uint32_t offset)
{
    (void)context;
    if (updater_ecc_count() != 0U || !updater_erase(offset))
    {
        return false;
    }
    uint32_t words[64];
    for (uint32_t i = 0U; i < UPDATER_ERASE_SIZE; i += sizeof(words))
    {
        if (!checked_read(UPDATER_FLASH_BASE + offset + i, words, sizeof(words)))
        {
            return false;
        }
        for (uint32_t j = 0U; j < 64U; ++j)
        {
            if (words[j] != UINT32_MAX)
            {
                return false;
            }
        }
    }
    return true;
}

static bool program_boot(void *context, uint32_t offset, const uint8_t *data, uint32_t length)
{
    (void)context;
    return updater_ecc_count() == 0U && updater_program(offset, data, length);
}

static void finish_update(void *context, boot_updater_outcome_t outcome)
{
    (void)context;
    updater_lock();
    if (outcome == BOOT_UPDATER_VALID ||
        (outcome == BOOT_UPDATER_UNTOUCHED && current_variant() != 0U))
    {
        *(volatile uint32_t *)UPDATER_REQUEST = 0x424F4F54U;
        __DSB();
        __ISB();
        NVIC_SystemReset();
    }
}

void updater_main(void)
{
    const boot_updater_io_t io = {
        .expected = {g_target_config.target_id, g_target_config.board_id,
                     g_target_config.flash_layout_id, UPDATER_VARIANT},
        .boot_size = UPDATER_BOOT_SIZE,
        .erase_size = UPDATER_ERASE_SIZE,
        .identity = running_identity,
        .read = read_boot,
        .erase = erase_boot,
        .program = program_boot,
        .finish = finish_update,
        .service = service
    };
    g_updater_result = boot_updater_run(&g_updater_header, g_updater_image, &io);
    for (;;)
    {
        updater_watchdog();
    }
}
