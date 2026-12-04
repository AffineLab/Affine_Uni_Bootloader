#include "lite_migration.h"

#include <string.h>

#include "boot_crypto.h"
#include "boot_board_record.h"
#include "boot_target_ids.h"
#include "targets/stm32f072/guard_trailer.h"

#define PAGE 0x800U
#define GUARD_CODE 0xD0U
#define GUARD_END 0x204U

static uint32_t word_at(const uint8_t *bytes, uint32_t offset)
{
    uint32_t value;
    memcpy(&value, bytes + offset, sizeof(value));
    return value;
}

static bool known_guard(const uint8_t *boot)
{
    /* v0.2.0-rc.1 Lite R1, Arm GNU 13.3.Rel1. Covers the guard and its reset
       path through _guard_end, with the USB, UART and dual startup fixups. */
    static const uint8_t accepted[][32] = {
        {0x82, 0xc1, 0xcf, 0x82, 0xaf, 0x5c, 0x9f, 0xb3, 0x27, 0x6f, 0x5f, 0x5c, 0x20, 0x66, 0x55, 0x29,
         0xa2, 0x73, 0x03, 0xa0, 0x36, 0x38, 0x88, 0x63, 0xe9, 0xac, 0x95, 0x89, 0xcb, 0xea, 0x6d, 0x3c},
        {0xd8, 0x89, 0x1a, 0x73, 0x5e, 0x17, 0x65, 0x5b, 0x00, 0xdf, 0x51, 0x19, 0xbd, 0x3c, 0xb2, 0xc0,
         0xd7, 0x5b, 0xf5, 0xd1, 0x2d, 0xc3, 0xaf, 0xfa, 0x7e, 0x74, 0xe2, 0x43, 0xa0, 0xee, 0x9f, 0x87},
        {0x32, 0xe7, 0x46, 0x1f, 0xf9, 0x89, 0x3a, 0x7d, 0x8f, 0x65, 0xa2, 0xdf, 0x21, 0x52, 0x0e, 0x73,
         0x0b, 0xfe, 0xec, 0x62, 0x6b, 0x53, 0x40, 0xb5, 0x2b, 0x71, 0xda, 0x20, 0xc9, 0x42, 0x22, 0x54},
    };
    boot_sha256_context_t sha;
    uint8_t digest[32];
    boot_sha256_init(&sha);
    boot_sha256_update(&sha, boot + GUARD_CODE, GUARD_END - GUARD_CODE);
    boot_sha256_final(&sha, digest);
    for (uint32_t i = 0; i < sizeof(accepted) / sizeof(*accepted); ++i)
    {
        if (memcmp(digest, accepted[i], sizeof(digest)) == 0) return true;
    }
    return false;
}

static bool is_lite(const boot_updater_identity_t *identity)
{
    return identity->target_id == BOOT_TARGET_ID_STM32F072 &&
           identity->board_id == BOOT_BOARD_ID_MONICA_LITE_R1 && identity->layout_id == BOOT_LAYOUT_ID_F072_A;
}

bool f072_lite_migration_page(const uint8_t boot[F072_LITE_MIGRATION_SPAN],
                              const boot_updater_identity_t *identity, uint32_t *offset)
{
    if (!is_lite(identity) ||
        word_at(boot, 0U) != 0x20003F00U || word_at(boot, 4U) != 0x080001B1U ||
        word_at(boot, 0xC0U) != 0x44524147U || word_at(boot, 0xCCU) != 0x00010006U || !known_guard(boot))
    {
        return false;
    }
    const uint32_t length = word_at(boot, 0xC4U);
    if (length == 0U || length % 4U != 0U || length > F072_LITE_MIGRATION_SPAN - GUARD_END)
    {
        return false;
    }
    const uint32_t end = GUARD_END + length;
    const uint32_t last_page = (end - 1U) & ~(PAGE - 1U);
    if (last_page == 0U) return false;

    uint32_t sum = 0U, erased_sum = 0U;
    for (uint32_t pos = GUARD_END; pos < end; pos += 4U)
    {
        const uint32_t value = word_at(boot, pos);
        sum = ((sum << 5) | (sum >> 27)) ^ value;
        erased_sum = ((erased_sum << 5) | (erased_sum >> 27)) ^ (pos < last_page ? value : UINT32_MAX);
    }
    if (sum != word_at(boot, 0xC8U) || erased_sum == sum) return false;
    *offset = last_page;
    return true;
}

bool f072_lite_can_restart(const uint8_t boot[F072_LITE_MIGRATION_SPAN], const boot_updater_identity_t *identity)
{
    const uint32_t reset = word_at(boot, 4U);
    const boot_board_record_t *record = (const boot_board_record_t *)(boot + 0x7C0U);
    return is_lite(identity) && word_at(boot, 0U) == 0x20003F00U &&
           reset >= 0x080000D1U && reset < 0x080007C0U && (reset & 1U) != 0U &&
           record->board_id == identity->board_id && record->layout_id == identity->layout_id &&
           boot_board_slot(record, identity->target_id, 0U) != 0U &&
           f072_guard_body_matches((const uint32_t *)(boot + F072_GUARD_PAGE_SIZE),
                                   (const uint32_t *)(boot + F072_GUARD_TRAILER_OFFSET));
}
