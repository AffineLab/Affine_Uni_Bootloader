#define AFFINE_MIGRATION_IDS 1
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "boot_crypto.h"
#include "boot_protocol.h"
#include "boot_target_ids.h"
#include "targets/common/boot_updater_board.h"
#include "targets/common/boot_legacy_identity.h"
#include "targets/common/blupdater/stm32_identity.h"
#include "targets/stm32f072/blupdater/legacy_monica.h"
#include "targets/stm32f072/guard_trailer.h"

#define SPAN 0x6000U
#define RECORD_OFFSET 0x7c0U
#define ERASE F072_GUARD_PAGE_SIZE

static const boot_target_config_t config = {.target_id = BOOT_TARGET_ID_STM32F072};
static boot_updater_identity_t identity;
static _Alignas(4) uint8_t flash[SPAN], previous[SPAN], replacement[SPAN], expected[SPAN];
static boot_updater_board_t board = {.target = &config, .record_offset = RECORD_OFFSET};
static unsigned int mutations, cut;
static boot_updater_outcome_t outcome;
static bool verify_subunits;

static void assert_recoverable(void)
{
    assert(memcmp(flash, previous, ERASE) == 0);
    if (f072_guard_body_matches((const uint32_t *)(flash + ERASE),
                                (const uint32_t *)(flash + F072_GUARD_TRAILER_OFFSET)))
    {
        assert(memcmp(flash, previous, SPAN) == 0 || memcmp(flash, expected, SPAN) == 0);
    }
}

static bool identify(void *ctx, boot_updater_identity_t *out) { (void)ctx; *out = identity; return true; }
static bool read_boot(void *ctx, uint32_t off, uint8_t *out, uint32_t n)
{
    (void)ctx;
    assert(off <= SPAN && n <= SPAN - off);
    memcpy(out, flash + off, n);
    return true;
}
static bool erase(void *ctx, uint32_t off)
{
    (void)ctx;
    assert(off % ERASE == 0 && off < SPAN);
    if (++mutations == cut) { memset(flash + off, 0xff, ERASE / 2); return false; }
    if (verify_subunits)
    {
        for (uint32_t i = 0; i < ERASE; i += 2)
        {
            memset(flash + off + i, 0xff, 2);
            assert_recoverable();
        }
    }
    else
    {
        memset(flash + off, 0xff, ERASE);
    }
    return true;
}
static bool write(void *ctx, uint32_t off, const uint8_t *data, uint32_t n)
{
    (void)ctx;
    assert((uintptr_t)data % 16 == 0 && off % BOOT_UPDATER_UNIT == 0 && n == BOOT_UPDATER_UNIT);
    const bool torn = ++mutations == cut;
    for (uint32_t i = 0; i < (torn ? n / 2 : n); ++i)
    {
        assert(flash[off + i] == 0xff);
        flash[off + i] = data[i];
        if (verify_subunits && i % 2 == 1) assert_recoverable();
    }
    return !torn;
}
static void finish(void *ctx, boot_updater_outcome_t value) { (void)ctx; outcome = value; }
static void service(void *ctx) { (void)ctx; }
static void watchdog(void) {}

static const boot_updater_io_t io = {
    .context = &board, .boot_size = SPAN, .erase_size = ERASE,
    .identity = identify, .read = read_boot, .erase = erase, .program = write,
    .finish = finish, .service = service, .prepare = boot_updater_board_prepare,
    .overlay = boot_updater_board_overlay
};

static void trailer(uint8_t *image)
{
    const uint32_t crc = boot_crc32_update(0, image + ERASE, F072_GUARD_BODY_LENGTH);
    const uint32_t stamp[] = {F072_GUARD_TRAILER_MAGIC, F072_GUARD_BODY_LENGTH, crc, ~crc};
    memcpy(image + F072_GUARD_TRAILER_OFFSET, stamp, sizeof(stamp));
}

static bool body_matches(const uint8_t *image)
{
    return f072_guard_body_matches((const uint32_t *)(image + ERASE),
                                   (const uint32_t *)(image + F072_GUARD_TRAILER_OFFSET));
}

static void migration_table(void)
{
    static const struct { uint32_t target, board, layout; uint8_t variants; } cases[] = {
        {BOOT_TARGET_ID_STM32F072, BOOT_BOARD_ID_MONICA_NFC, BOOT_LAYOUT_ID_F072_A, 3},
        {BOOT_TARGET_ID_STM32F072, BOOT_BOARD_ID_MONICA_LITE_R1, BOOT_LAYOUT_ID_F072_A, 3},
        {BOOT_TARGET_ID_STM32G431, BOOT_BOARD_ID_MAI_G431, BOOT_LAYOUT_ID_G431_A, 1},
        {BOOT_TARGET_ID_STM32H503, BOOT_BOARD_ID_LP_H503, BOOT_LAYOUT_ID_H503_A, 1},
        {BOOT_TARGET_ID_STM32H503, BOOT_BOARD_ID_KEYCHIP_H503, BOOT_LAYOUT_ID_H503_KEYCHIP, 1},
        {BOOT_TARGET_ID_AT32F405, BOOT_BOARD_ID_A405_REF, BOOT_LAYOUT_ID_A405_A, 2},
        {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_C203_REF, BOOT_LAYOUT_ID_C203_A, 2},
        {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_MONICA_LITE_V2, BOOT_LAYOUT_ID_C203_F8, 1},
        {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_MONICA_STD_V2, BOOT_LAYOUT_ID_C203_F8, 1},
        {BOOT_TARGET_ID_RP2350, BOOT_BOARD_ID_R235_PICO2, BOOT_LAYOUT_ID_R235_A, 1},
        {BOOT_TARGET_ID_RP2350, BOOT_BOARD_ID_R235_RP2354, BOOT_LAYOUT_ID_R235_A, 1},
    };
    for (unsigned int i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        boot_target_config_t cfg = {.target_id = cases[i].target, .app_base = 0x1234};
        boot_board_record_t record;
        for (uint8_t variant = 1; variant <= cases[i].variants; ++variant)
        {
            assert(boot_board_migrate(cfg.target_id, cases[i].board, cases[i].layout, variant, &record));
            assert(boot_board_apply(&record, 0, &cfg) && cfg.app_base == 0x1234 && cfg.board_id == cases[i].board);
            record.request_gpio = BOOT_BOARD_F072_REQUEST_PB1;
            boot_board_seal(&record);
            assert(boot_board_apply(&record, 0, &cfg) == (cfg.target_id == BOOT_TARGET_ID_STM32F072));
            record.request_gpio = BOOT_BOARD_GPIO_NONE;
            boot_board_seal(&record);
            record.reserved[0] = 0;
            assert(!boot_board_apply(&record, 0, &cfg));
            boot_board_seal(&record);
            assert(!boot_board_apply(&record, 0, &cfg));
        }
        assert(!boot_board_migrate(cfg.target_id, cases[i].board, cases[i].layout, 0, &record));
        assert(!boot_board_migrate(cfg.target_id, cases[i].board, cases[i].layout, cases[i].variants + 1, &record));
        assert(!boot_board_migrate(cfg.target_id, 0x1234, cases[i].layout, 1, &record));
        assert(!boot_board_migrate(cfg.target_id, cases[i].board, 0x1234, 1, &record));
    }
}

static void legacy_ids(void)
{
#define CHECK_MAPPING(chip, board_name, layout_name) do { \
    boot_updater_identity_t entry = {LEGACY_BOOT_TARGET_ID_##chip, LEGACY_BOOT_BOARD_ID_##board_name, \
                                    LEGACY_BOOT_LAYOUT_ID_##layout_name, 3}; \
    assert(boot_legacy_translate(&entry)); \
    assert(entry.target_id == BOOT_TARGET_ID_##chip && entry.board_id == BOOT_BOARD_ID_##board_name && \
           entry.layout_id == BOOT_LAYOUT_ID_##layout_name && entry.variant == 3); \
    assert(!boot_legacy_translate(&entry)); \
} while (0)
    CHECK_MAPPING(STM32G431, MAI_G431, G431_A);
    CHECK_MAPPING(STM32H503, LP_H503, H503_A);
    CHECK_MAPPING(STM32H503, KEYCHIP_H503, H503_KEYCHIP);
    CHECK_MAPPING(STM32F072, MONICA_NFC, F072_A);
    CHECK_MAPPING(STM32F072, MONICA_LITE_R1, F072_A);
    CHECK_MAPPING(AT32F405, A405_REF, A405_A);
    CHECK_MAPPING(RP2350, R235_PICO2, R235_A);
    CHECK_MAPPING(RP2350, R235_RP2354, R235_A);
    CHECK_MAPPING(CH32V203, C203_REF, C203_A);
    CHECK_MAPPING(CH32V203, MONICA_LITE_V2, C203_F8);
    CHECK_MAPPING(CH32V203, MONICA_STD_V2, C203_F8);
    CHECK_MAPPING(ESP32S3, ES3_WEACT_N16R8, ES3_A);
    CHECK_MAPPING(STM32F401, F401_REF, F401_A);
#undef CHECK_MAPPING
    boot_updater_identity_t mixed = {LEGACY_BOOT_TARGET_ID_STM32H503, LEGACY_BOOT_BOARD_ID_KEYCHIP_H503,
                                    LEGACY_BOOT_LAYOUT_ID_H503_A, 1};
    assert(!boot_legacy_translate(&mixed));
    assert(!boot_board_number_valid(BOOT_TARGET_ID_STM32F072, BOOT_BOARD_WILDCARD(BOOT_TARGET_ID_STM32F072)));
    assert(!boot_board_number_valid(BOOT_TARGET_ID_STM32F072, BOOT_BOARD_ID_MAI_G431));
    assert(!boot_board_number_valid(BOOT_TARGET_ID_STM32F072, BOOT_TARGET_ID_STM32F072 << 16));
}

static void check_f072_fingerprints(int argc, char **argv)
{
    uint32_t vectors[48] = {0x20003F00, 0x08000201, 0x08000221};
    vectors[43] = vectors[44] = vectors[47] = vectors[2];
    assert(boot_f072_restart_after_update(BOOT_UPDATER_UNTOUCHED, vectors, 0x20003F00));
    assert(!boot_f072_restart_after_update(BOOT_UPDATER_MAY_BE_DAMAGED, vectors, 0x20003F00));
    vectors[1] = UINT32_MAX;
    assert(!boot_f072_restart_after_update(BOOT_UPDATER_UNTOUCHED, vectors, 0x20003F00));
    vectors[1] = 0x08000201;
    vectors[44] = 0x08000241;
    assert(boot_stm32_variant(vectors, 0x20003F00, true) == (2U | BOOT_F072_VARIANT_USART2));
    vectors[47] = 0x08000261;
    assert(boot_stm32_variant(vectors, 0x20003F00, true) == (3U | BOOT_F072_VARIANT_USART2));
    assert(!boot_f072_legacy_monica(flash, 2U | BOOT_F072_VARIANT_USART2, watchdog));
    vectors[43] = 0x08000281;
    assert(boot_stm32_variant(vectors, 0x20003F00, true) == 0U);
    assert(!boot_f072_legacy_monica(flash, 1U, watchdog));
    for (int i = 1; i < argc; ++i)
    {
        FILE *file = fopen(argv[i], "rb");
        assert(file && fread(flash, 1, sizeof(flash), file) > 0 && fclose(file) == 0);
        assert(boot_f072_legacy_monica(flash, (uint32_t)i, watchdog));
        flash[0x800] ^= 1; /* A change such as adding a GPIO invalidates approval. */
        assert(!boot_f072_legacy_monica(flash, (uint32_t)i, watchdog));
    }
}

static void check_policy_and_offsets(void)
{
    assert(!boot_board_layout_enabled(BOOT_TARGET_ID_STM32H503, BOOT_LAYOUT_ID_H503_KEYCHIP, false));
    assert(boot_board_layout_enabled(BOOT_TARGET_ID_STM32H503, BOOT_LAYOUT_ID_H503_KEYCHIP, true));
    const boot_target_config_t h503 = {.target_id = BOOT_TARGET_ID_STM32H503};
    const boot_target_config_t g431 = {.target_id = BOOT_TARGET_ID_STM32G431};
    boot_updater_identity_t current = {h503.target_id, BOOT_BOARD_ID_KEYCHIP_H503, BOOT_LAYOUT_ID_H503_KEYCHIP, 1};
    boot_updater_header_t header = {.identity = {h503.target_id, BOOT_ID_WILDCARD(h503.target_id),
                                                BOOT_ID_WILDCARD(h503.target_id), 0}, .image_size = SPAN};
    boot_board_record_t record = {.magic = BOOT_BOARD_RECORD_MAGIC, .board_id = h503.target_id};
    bool keep = false;
    board.target = &h503;
    board.record_offset = 0x260;
    memcpy(replacement + board.record_offset, &record, sizeof(record));
    memset(flash, 0xff, SPAN);
    assert(!boot_updater_board_prepare(&io, &current, &header, replacement, &keep));
    current.board_id = BOOT_BOARD_WILDCARD(h503.target_id);
    assert(!boot_updater_board_prepare(&io, &current, &header, replacement, &keep));

    board.target = &g431;
    board.record_offset = 0x3e0; /* Straddles a staging-unit boundary. */
    current = (boot_updater_identity_t){g431.target_id, BOOT_BOARD_ID_MAI_G431, BOOT_LAYOUT_ID_G431_A, 1};
    header.identity.target_id = g431.target_id;
    header.identity.board_id = BOOT_ID_WILDCARD(g431.target_id);
    header.identity.layout_id = BOOT_ID_WILDCARD(g431.target_id);
    const uint32_t stamp[] = {0x44524147, SPAN - 0x3e0, 0};
    memset(replacement, 0, SPAN);
    memcpy(replacement + 0x1d8, stamp, sizeof(stamp));
    record.board_id = g431.target_id;
    memcpy(replacement + board.record_offset, &record, sizeof(record));
    assert(boot_board_migrate(g431.target_id, current.board_id, current.layout_id, 1, &record));
    record.board_revision = 19;
    boot_board_seal(&record);
    memcpy(flash + 0x390, &record, sizeof(record)); /* Installed guard has a different extent. */
    header.identity.layout_id = 0U;
    assert(!boot_updater_board_prepare(&io, &current, &header, replacement, &keep));
    header.identity.layout_id = BOOT_ID_WILDCARD(g431.target_id);
    assert(boot_updater_board_prepare(&io, &current, &header, replacement, &keep));
    assert(!keep && board.record.board_revision == 19);
    memcpy(expected, replacement, SPAN);
    for (uint32_t offset = 0; offset < SPAN; offset += BOOT_UPDATER_UNIT)
        boot_updater_board_overlay(&board, offset, expected + offset);
    assert(memcmp(expected + board.record_offset, &record, sizeof(record)) == 0);
    assert(boot_stm32_guard_valid(expected, SPAN, 0x1d8));
    board.target = &config;
    board.record_offset = RECORD_OFFSET;
}

static void check_default_entry_cut(void)
{
    const boot_target_config_t at32 = {.target_id = BOOT_TARGET_ID_AT32F405};
    identity = (boot_updater_identity_t){at32.target_id, BOOT_BOARD_ID_A405_REF, BOOT_LAYOUT_ID_A405_A, 1};
    const uint32_t offset = 0x1E0;
    board.target = &at32;
    board.record_offset = offset;
    boot_board_record_t record;
    assert(boot_board_migrate(at32.target_id, identity.board_id, identity.layout_id, 1, &record));
    memset(flash, 0x13, SPAN);
    memcpy(flash + offset, &record, sizeof(record));
    memset(replacement, 0x66, SPAN);
    record.board_id = at32.target_id;
    memcpy(replacement + offset, &record, sizeof(record));
    boot_updater_header_t h = {
        .magic = BOOT_UPDATER_MAGIC, .version = BOOT_UPDATER_VERSION,
        .identity = {at32.target_id, BOOT_ID_WILDCARD(at32.target_id), BOOT_ID_WILDCARD(at32.target_id), 0},
        .boot_size = SPAN, .erase_size = ERASE, .image_size = SPAN
    };
    boot_sha256_context_t sha;
    boot_sha256_init(&sha);
    boot_sha256_update(&sha, replacement, SPAN);
    boot_sha256_final(&sha, h.image_sha256);
    h.image_crc32 = boot_crc32_update(0, replacement, SPAN);
    h.header_crc32 = boot_crc32_update(0, &h, sizeof(h));
    cut = 2; /* First page erase completed. Publication has not started. */
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_IO_ERROR);
    assert(outcome == BOOT_UPDATER_MAY_BE_DAMAGED && mutations == 2);
    for (unsigned i = 0; i < ERASE; ++i) assert(flash[i] == 0xff);
    cut = mutations = 0;
    board.target = &config;
    board.record_offset = RECORD_OFFSET;
}

int main(int argc, char **argv)
{
    legacy_ids();
    check_f072_fingerprints(argc, argv);
    check_policy_and_offsets();
    check_default_entry_cut();
    migration_table();
    identity = (boot_updater_identity_t){config.target_id, BOOT_BOARD_ID_MONICA_LITE_R1, BOOT_LAYOUT_ID_F072_A, 3};
    boot_board_record_t record;
    assert(boot_board_migrate(config.target_id, identity.board_id, identity.layout_id, 3, &record));
    record.board_revision = 7;
    boot_board_seal(&record);
    memset(previous, 0x11, sizeof(previous));
    memset(replacement, 0x22, sizeof(replacement));
    memcpy(replacement, previous, ERASE);
    const uint32_t lite_profile[] = {F072_GUARD_PROFILE_MAGIC, F072_GUARD_PROFILE_LITE};
    const uint32_t template_profile[] = {F072_GUARD_PROFILE_MAGIC, UINT32_MAX};
    memcpy(previous + F072_GUARD_PROFILE_OFFSET, lite_profile, sizeof(lite_profile));
    memcpy(replacement + F072_GUARD_PROFILE_OFFSET, template_profile, sizeof(template_profile));
    memcpy(previous + RECORD_OFFSET, &record, sizeof(record));
    record.board_id = config.target_id;
    memcpy(replacement + RECORD_OFFSET, &record, sizeof(record));
    trailer(previous);
    trailer(replacement);
    memcpy(expected, replacement, SPAN);
    memcpy(expected + RECORD_OFFSET, previous + RECORD_OFFSET, sizeof(record));
    memcpy(expected + F072_GUARD_PROFILE_OFFSET, lite_profile, sizeof(lite_profile));

    boot_updater_header_t h = {
        .magic = BOOT_UPDATER_MAGIC, .version = BOOT_UPDATER_VERSION,
        .identity = {config.target_id, BOOT_ID_WILDCARD(config.target_id), BOOT_ID_WILDCARD(config.target_id), 0},
        .boot_size = SPAN, .erase_size = ERASE, .image_size = SPAN
    };
    boot_sha256_context_t sha;
    boot_sha256_init(&sha);
    boot_sha256_update(&sha, replacement, SPAN);
    boot_sha256_final(&sha, h.image_sha256);
    h.image_crc32 = boot_crc32_update(0, replacement, SPAN);
    h.header_crc32 = boot_crc32_update(0, &h, sizeof(h));

    memset(flash, 0xff, SPAN);
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_BAD_IDENTITY && mutations == 0);
    memcpy(flash, previous, SPAN);
    flash[RECORD_OFFSET + 8] ^= 1;
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_BAD_IDENTITY && mutations == 0);
    memcpy(flash, previous, SPAN);
    flash[10] ^= 1;
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_UNKNOWN_CURRENT && mutations == 0);
    memcpy(flash, previous, SPAN);
    flash[F072_GUARD_PROFILE_OFFSET + 4] ^= 1;
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_BAD_IDENTITY && mutations == 0);
    /* An independently marked Lite guard must survive even a record bearing
       Monica's ID (or a custom ID). That decision cannot rely on the name. */
    memcpy(&record, previous + RECORD_OFFSET, sizeof(record));
    record.board_id = 0x00034233;
    boot_board_seal(&record);
    memcpy(flash + RECORD_OFFSET, &record, sizeof(record));
    memcpy(flash + F072_GUARD_PROFILE_OFFSET, lite_profile, sizeof(lite_profile));
    identity.board_id = record.board_id;
    bool keep = false;
    assert(boot_updater_board_prepare(&io, &identity, &h, replacement, &keep) && keep);
    record.board_id = BOOT_BOARD_ID_MONICA_NFC;
    boot_board_seal(&record);
    memcpy(previous + RECORD_OFFSET, &record, sizeof(record));
    memcpy(expected + RECORD_OFFSET, &record, sizeof(record));
    identity.board_id = BOOT_BOARD_WILDCARD(config.target_id);
    const unsigned int total = (SPAN / ERASE - 1) * (1 + ERASE / BOOT_UPDATER_UNIT);
    for (cut = 1; cut <= total; ++cut)
    {
        memcpy(flash, previous, SPAN);
        mutations = 0;
        assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_IO_ERROR);
        assert(outcome == BOOT_UPDATER_MAY_BE_DAMAGED && mutations == cut);
        assert(memcmp(flash, previous, ERASE) == 0 && !body_matches(flash));
    }
    memcpy(flash, previous, SPAN);
    mutations = 0;
    verify_subunits = true;
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_UPDATED);
    verify_subunits = false;
    assert(mutations == total && body_matches(flash) && memcmp(flash, expected, SPAN) == 0);
    mutations = 0;
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_CURRENT && mutations == 0);
    memset(flash, 0xff, SPAN);
    cut = 0;
    identity.board_id = BOOT_BOARD_ID_MONICA_NFC;
    assert(boot_updater_run(&h, replacement, &io) == BOOT_UPDATER_UPDATED && body_matches(flash));
    assert(boot_board_migrate(config.target_id, identity.board_id, identity.layout_id, 3, &record));
    assert(memcmp(flash + RECORD_OFFSET, &record, sizeof(record)) == 0);
    uint32_t installed_profile;
    memcpy(&installed_profile, flash + F072_GUARD_PROFILE_OFFSET + 4, sizeof(installed_profile));
    assert(installed_profile == F072_GUARD_PROFILE_MONICA);
    printf("ALL PASS (%u Lite interruptions)\n", total);
    return 0;
}
