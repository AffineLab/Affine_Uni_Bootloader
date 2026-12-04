#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "boot_target_ids.h"
#include "boot_board_record.h"
#include "boot_protocol.h"
#include "targets/stm32f072/blupdater/lite_migration.h"
#include "targets/stm32f072/guard_trailer.h"

#define GUARD_END 0x204U

static _Alignas(4) uint8_t boot[F072_LITE_MIGRATION_SPAN];
static const boot_updater_identity_t lite = {
    BOOT_TARGET_ID_STM32F072, BOOT_BOARD_ID_MONICA_LITE_R1, BOOT_LAYOUT_ID_F072_A, 0
};

static void stamp(uint32_t end)
{
    const uint32_t length = end - GUARD_END;
    uint32_t sum = 0;
    for (uint32_t pos = GUARD_END; pos < end; pos += 4U)
    {
        uint32_t word;
        memcpy(&word, boot + pos, 4);
        sum = ((sum << 5) | (sum >> 27)) ^ word;
    }
    memcpy(boot + 0xC4, &length, 4);
    memcpy(boot + 0xC8, &sum, 4);
}

static void check_refused(const boot_updater_identity_t *identity)
{
    uint32_t page = UINT32_MAX;
    assert(!f072_lite_migration_page(boot, identity, &page) && page == UINT32_MAX);
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    for (int i = 1; i < argc; ++i)
    {
        FILE *fixture = fopen(argv[i], "rb");
        assert(fixture);
        size_t length = fread(boot, 1, sizeof(boot), fixture);
        assert(fclose(fixture) == 0 && length >= GUARD_END);
        uint32_t page;
        if (length > GUARD_END)
        {
            assert(f072_lite_migration_page(boot, &lite, &page));
            assert(page == ((length - 1U) & ~0x7FFU));
        }
        memset(boot + GUARD_END, 0xff, sizeof(boot) - GUARD_END);
        boot[0x7FF] = 0x19;
        stamp(0x800);
        check_refused(&lite);
        boot[0xFFF] = 0x26;
        stamp(0x1000);
        assert(f072_lite_migration_page(boot, &lite, &page) && page == 0x800);
        boot[0x1000] = 0x33;
        stamp(0x1004);
        assert(f072_lite_migration_page(boot, &lite, &page) && page == 0x1000);
        boot[sizeof(boot) - 1U] = 0x42;
        stamp(sizeof(boot));
        assert(f072_lite_migration_page(boot, &lite, &page) && page == 0x5800);

        boot_updater_identity_t wrong = lite;
        wrong.board_id = BOOT_BOARD_ID_MONICA_NFC;
        check_refused(&wrong);
        wrong = lite;
        wrong.layout_id ^= 1;
        check_refused(&wrong);
        wrong = lite;
        wrong.target_id ^= 1;
        check_refused(&wrong);
        const uint32_t critical[] = {4, 0xC0, 0xC4, 0xC8, 0xCC, 0xD4, 0x200, 0x800};
        for (unsigned j = 0; j < sizeof(critical) / sizeof(*critical); ++j)
        {
            boot[critical[j]] ^= 1;
            check_refused(&lite);
            boot[critical[j]] ^= 1;
        }
        memset(boot + 0x5800, 0xff, 0x800);
        check_refused(&lite); /* After the erase the original stamp is invalid. */
        stamp(sizeof(boot));
        check_refused(&lite); /* Erasing the last page would have no effect. */
        memset(boot + 0xC4, 0, 4);
        check_refused(&lite); /* An unstamped build takes the legacy bypass. */
        memset(boot + 0xC4, 0xff, 4);
        check_refused(&lite);
        assert(!f072_lite_can_restart(boot, &lite));
    }
    boot_board_record_t record;
    assert(boot_board_migrate(lite.target_id, lite.board_id, lite.layout_id, 1, &record));
    memcpy(boot + 0x7C0, &record, sizeof(record));
    const uint32_t crc = boot_crc32_update(0, boot + F072_GUARD_PAGE_SIZE, F072_GUARD_BODY_LENGTH);
    const uint32_t trailer[] = {F072_GUARD_TRAILER_MAGIC, F072_GUARD_BODY_LENGTH, crc, ~crc};
    memcpy(boot + F072_GUARD_TRAILER_OFFSET, trailer, sizeof(trailer));
    assert(f072_lite_can_restart(boot, &lite));
    check_refused(&lite);
    boot[0x7C0] ^= 1;
    assert(!f072_lite_can_restart(boot, &lite));
    puts("ALL PASS");
    return 0;
}
