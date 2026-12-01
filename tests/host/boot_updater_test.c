#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "targets/common/boot_updater.h"
#include "targets/ch32v203_blupdater/identity.h"
#include "boot_crypto.h"
#include "boot_protocol.h"
#include "boot_target_ids.h"

#define SIZE 24576U
#define ERASE 4096U
static uint8_t flash[SIZE], old[SIZE], image[SIZE], before[SIZE];
static bool programmed[SIZE / 2U];
static boot_updater_header_t header;
static unsigned operations, cut, erases, pages, resets, finishes, services;
static bool bad_identity, bad_variant, corrupt, bad_final_read, late_body_corruption;
static uint32_t request;
static boot_updater_identity_t current_ids = {1U, 2U, 3U, 0U};
static boot_updater_outcome_t last_outcome;

static uint32_t variant(void)
{
    uint32_t words[64];
    memcpy(words, flash, sizeof(words));
    return boot_ch32_updater_variant(words);
}

static void vectors(uint8_t *bytes, uint32_t usb)
{
    uint32_t words[64] = {0};
    words[0] = 0x1000006FU;
    words[3] = 256U;
    words[37] = usb == 1U ? 300U : 256U;
    words[60] = usb == 2U ? 300U : 256U;
    memcpy(bytes, words, sizeof(words));
}

static bool erased_first(void)
{
    for (unsigned i = 0U; i < ERASE; ++i)
    {
        if (flash[i] != ((i & 1U) ? 0xE3U : 0x39U))
        {
            return false;
        }
    }
    return true;
}

static bool body_complete(void)
{
    return memcmp(flash + ERASE, image + ERASE, SIZE - ERASE) == 0;
}

static bool identity(void *context, boot_updater_identity_t *out)
{
    (void)context;
    *out = (boot_updater_identity_t){current_ids.target_id, current_ids.board_id, current_ids.layout_id, variant()};
    if (bad_identity)
    {
        out->board_id ^= 1U;
    }
    if (bad_variant)
    {
        out->variant ^= 3U;
    }
    return true;
}

static bool read_flash(void *context, uint32_t offset, uint8_t *out, uint32_t length)
{
    (void)context;
    assert(offset <= SIZE && length <= SIZE - offset);
    memcpy(out, flash + offset, length);
    if (bad_final_read && pages == SIZE / 256U && offset == 0U)
    {
        out[0] ^= 1U;
    }
    return true;
}

static bool erase_flash(void *context, uint32_t offset)
{
    (void)context;
    assert(offset % ERASE == 0U && offset < SIZE);
    if (erases == 0U)
    {
        assert(offset == 0U);
    }
    else
    {
        assert(erased_first());
        assert(offset == erases * ERASE);
    }
    if (++operations == cut)
    {
        return false;
    }
    for (unsigned i = offset; i < offset + ERASE; i += 2U)
    {
        flash[i] = 0x39U;
        flash[i + 1U] = 0xE3U;
        programmed[i / 2U] = false;
    }
    ++erases;
    return true;
}

static bool program_flash(void *context, uint32_t offset, const uint8_t *data, uint32_t length)
{
    (void)context;
    assert(length == 256U && offset % 256U == 0U && offset <= SIZE - 256U);
    assert(((uintptr_t)data & 3U) == 0U);
    assert(memcmp(data, image + offset, length) == 0);
    if (offset < ERASE)
    {
        assert(body_complete());
    }
    else
    {
        assert(erased_first());
    }
    if (++operations == cut)
    {
        return false;
    }
    for (unsigned i = offset; i < offset + length; i += 2U)
    {
        assert(!programmed[i / 2U]);
        assert(flash[i] == 0x39U && flash[i + 1U] == 0xE3U);
        programmed[i / 2U] = true;
    }
    memcpy(flash + offset, data, length);
    if (corrupt)
    {
        flash[offset + 129U] ^= 1U;
    }
    if (late_body_corruption && offset == SIZE - 256U)
    {
        flash[ERASE + 1U] ^= 1U;
    }
    ++pages;
    return true;
}

static void finish(void *context, boot_updater_outcome_t outcome)
{
    (void)context;
    ++finishes;
    last_outcome = outcome;
    if (outcome == BOOT_UPDATER_UNTOUCHED)
    {
        assert(operations == 0U && erases == 0U && pages == 0U);
        assert(memcmp(flash, before, SIZE) == 0);
    }
    if (outcome == BOOT_UPDATER_VALID)
    {
        assert(memcmp(flash, image, SIZE) == 0);
    }
    if (outcome == BOOT_UPDATER_VALID || (outcome == BOOT_UPDATER_UNTOUCHED && variant() != 0U))
    {
        request = 0x424F4F54U;
        ++resets;
    }
}

static void service(void *context)
{
    (void)context;
    ++services;
}

static void digest(const uint8_t *bytes, uint8_t out[32])
{
    boot_sha256_context_t hash;
    boot_sha256_init(&hash);
    boot_sha256_update(&hash, bytes, SIZE);
    boot_sha256_final(&hash, out);
}

static void seal(void)
{
    header.header_crc32 = 0U;
    header.header_crc32 = boot_crc32_update(0U, &header, sizeof(header));
}

static void reset(void)
{
    memcpy(flash, old, SIZE);
    memset(programmed, 1, sizeof(programmed));
    operations = erases = pages = resets = finishes = services = request = 0U;
    cut = UINT32_MAX;
    bad_identity = bad_variant = corrupt = bad_final_read = late_body_corruption = false;
    last_outcome = BOOT_UPDATER_MAY_BE_DAMAGED;
    memset(&header, 0, sizeof(header));
    header.magic = BOOT_UPDATER_MAGIC;
    header.version = BOOT_UPDATER_VERSION;
    header.identity = (boot_updater_identity_t){1U, 2U, 3U, 1U};
    header.boot_size = SIZE;
    header.erase_size = ERASE;
    header.image_size = SIZE;
    header.image_crc32 = boot_crc32_update(0U, image, SIZE);
    digest(image, header.image_sha256);
    seal();
}

static void strict_mode(void)
{
    header.current_size = SIZE;
    header.current_crc32 = boot_crc32_update(0U, old, SIZE);
    digest(old, header.current_sha256);
    seal();
}

static boot_updater_result_t run_update(const boot_updater_io_t *io)
{
    memcpy(before, flash, SIZE);
    return boot_updater_run(&header, image, io);
}

int main(void)
{
    memset(old, 0xA5, SIZE);
    for (unsigned i = 0U; i < SIZE; ++i)
    {
        image[i] = (uint8_t)(i * 17U + i / 256U);
    }
    vectors(old, 1U);
    vectors(image, 1U);
    boot_updater_io_t io = {NULL, {1U, 2U, 3U, 1U}, SIZE, ERASE,
                            identity, read_flash, erase_flash, program_flash, finish, service};
    reset();
    assert(run_update(&io) == BOOT_UPDATER_UPDATED);
    assert(erases == 6U && pages == 96U && resets == 1U && request == 0x424F4F54U);
    const unsigned total = operations;
    assert(total == 102U && services > 0U);
    /* Repeat immediately and after a simulated reset: no flash operation. */
    operations = erases = pages = resets = finishes = 0U;
    assert(run_update(&io) == BOOT_UPDATER_CURRENT);
    assert(operations == 0U && resets == 1U && finishes == 1U && request == 0x424F4F54U);
    for (unsigned interruption = 1U; interruption <= total; ++interruption)
    {
        reset();
        cut = interruption;
        assert(run_update(&io) == BOOT_UPDATER_IO_ERROR);
        assert(resets == 0U && request == 0U);
        assert(last_outcome == BOOT_UPDATER_MAY_BE_DAMAGED);
        if (erases > 0U && !body_complete())
        {
            assert(erased_first());
        }
    }
    reset();
    image[1234] ^= 1U;
    assert(run_update(&io) == BOOT_UPDATER_BAD_IMAGE && erases == 0U && resets == 1U);
    image[1234] ^= 1U;
    reset();
    header.identity.board_id ^= 1U;
    seal();
    assert(run_update(&io) == BOOT_UPDATER_BAD_IDENTITY && erases == 0U && resets == 1U);
    reset();
    bad_identity = true;
    assert(run_update(&io) == BOOT_UPDATER_BAD_IDENTITY && erases == 0U && resets == 1U);
    reset();
    header.identity.variant = 2U;
    seal();
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 1U);
    reset();
    bad_variant = true;
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 1U);
    reset();
    /* Default accepts different historical code without a historical BIN/ELF. */
    flash[1000] ^= 1U;
    assert(run_update(&io) == BOOT_UPDATER_UPDATED && erases == 6U && resets == 1U);
    reset();
    strict_mode();
    assert(run_update(&io) == BOOT_UPDATER_UPDATED && resets == 1U);
    reset();
    strict_mode();
    flash[1000] ^= 1U;
    assert(run_update(&io) == BOOT_UPDATER_UNKNOWN_CURRENT && erases == 0U && resets == 1U);
    reset();
    vectors(flash, 2U);
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 1U);
    reset();
    vectors(flash, 0U);
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    assert(last_outcome == BOOT_UPDATER_UNTOUCHED);
    reset();
    for (unsigned i = 0U; i < SIZE; i += 2U)
    {
        flash[i] = 0x39U;
        flash[i + 1U] = 0xE3U;
    }
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    /* Even a matching three-slot pattern is rejected if entry/reserved/bounds fail. */
    flash[0] = 0xFFU;
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    flash[8] = 1U;
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    memset(flash + 12U, 0xFF, 4U);
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    /* Strict mismatch never prevents the verified already-current no-write path. */
    strict_mode();
    memcpy(flash, image, SIZE);
    assert(run_update(&io) == BOOT_UPDATER_CURRENT && erases == 0U && resets == 1U);
    reset();
    header.current_crc32 = 1U;
    seal();
    assert(run_update(&io) == BOOT_UPDATER_BAD_IMAGE && erases == 0U && resets == 1U);
    reset();
    corrupt = true;
    assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && erased_first() && resets == 0U);
    reset();
    late_body_corruption = true;
    assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && erased_first() && resets == 0U);
    reset();
    bad_final_read = true;
    assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && resets == 0U);

    /* CH32 boards share target C203 and the USBD variant: board and layout IDs
     * keep a WeAct C8, a Monica Lite V2 and a Monica Standard V2 apart. */
    const boot_updater_identity_t c8 = {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_C203_REF, BOOT_LAYOUT_ID_C203_A, 1U};
    const boot_updater_identity_t lite = {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_MONICA_LITE_V2, BOOT_LAYOUT_ID_C203_F8, 1U};
    const boot_updater_identity_t standard = {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_MONICA_STD_V2, BOOT_LAYOUT_ID_C203_F8, 1U};
    const boot_updater_identity_t *boards[3] = {&c8, &lite, &standard};
    for (unsigned updater = 0U; updater < 3U; ++updater)
    {
        for (unsigned capsule = 0U; capsule < 3U; ++capsule)
        {
            for (unsigned installed = 0U; installed < 3U; ++installed)
            {
                reset();
                io.expected = *boards[updater];
                header.identity = *boards[capsule];
                seal();
                current_ids = *boards[installed];
                const bool match = updater == capsule && capsule == installed;
                const boot_updater_result_t result = run_update(&io);
                assert(match ? result == BOOT_UPDATER_UPDATED : result == BOOT_UPDATER_BAD_IDENTITY);
                assert(match ? erases == 6U : erases == 0U);
                assert(resets == 1U);
            }
        }
    }
    printf("ALL PASS: updater default/strict policies, D6 classification, untouched-reset/damaged-halt, C8/Monica V2 IDs, "
           "order/E339/CRC/IDs/variant/idempotence/readback, %u interruption boundaries\n", total);
    return 0;
}
