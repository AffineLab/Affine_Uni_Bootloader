#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "targets/common/boot_updater.h"
#include "targets/common/boot_updater_arm_identity.h"
#include "boot_crypto.h"
#include "boot_protocol.h"

#define SIZE 24576U
#if defined(TEST_AT32)
#define ERASE 2048U
#define WRITE 4U
#define RAM_END 0x20019700U
#define IS_AT32 true
#else
#define ERASE 8192U
#define WRITE 16U
#define RAM_END 0x20007F00U
#define IS_AT32 false
#endif
static uint8_t flash[SIZE], old[SIZE], image[SIZE], before[SIZE];
static bool programmed[SIZE / WRITE];
static boot_updater_header_t header;
static unsigned operations, cut, erases, pages, resets, finishes, services;
static bool bad_identity, bad_variant, corrupt, bad_final_read, late_body_corruption;
static uint32_t request;
static boot_updater_outcome_t last_outcome;

static boot_metadata_t metadata;
static const boot_target_config_t cfg = {.app_base = 0x08006000U};
static uint32_t ecc_address, ecc_errors;
static bool inject_ecc;

static uint32_t variant(void)
{
    uint32_t words[94];
    memcpy(words, flash, sizeof(words));
    return boot_arm_variant(words, RAM_END, IS_AT32);
}

static void vectors(uint8_t *bytes, uint32_t usb)
{
    uint32_t words[94] = {0};
    words[0] = RAM_END;
    words[1] = 0x08000401U;
    words[2] = 0x08000501U;
    words[83] = usb == 1U ? 0x08000601U : words[2];
    words[93] = usb == 2U ? 0x08000601U : words[2];
    if (!IS_AT32 && usb == 0U)
    {
        words[1] = UINT32_MAX;
    }
    memcpy(bytes, words, sizeof(words));
}

static bool erased_first(void)
{
    for (unsigned i = 0U; i < ERASE; ++i)
    {
        if (flash[i] != 0xFFU)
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
    if (!boot_arm_metadata(&metadata, &cfg, 512U, 0xCAFEBABEU, variant(), out))
    {
        return false;
    }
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
    if (ecc_address < offset + length && ecc_address + WRITE > offset)
    {
        ++ecc_errors;
        return false;
    }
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
    memset(flash + offset, 0xFF, ERASE);
    memset(programmed + offset / WRITE, 0, ERASE / WRITE);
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
    for (unsigned i = offset; i < offset + length; i += WRITE)
    {
        assert(!programmed[i / WRITE]);
        for (unsigned j = 0U; j < WRITE; ++j)
        {
            assert(flash[i + j] == 0xFFU);
        }
    }
    for (unsigned i = offset; i < offset + length; i += WRITE)
    {
        if (++operations == cut)
        {
            /* Model a partially programmed quadword as an ECC read failure. */
            if (!IS_AT32)
            {
                flash[i] = 0U;
                ecc_address = i;
                programmed[i / WRITE] = true;
            }
            return false;
        }
        programmed[i / WRITE] = true;
        memcpy(flash + i, data + i - offset, WRITE);
    }
    if (inject_ecc)
    {
        ecc_address = offset;
    }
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
    ecc_address = SIZE + WRITE;
    ecc_errors = 0U;
    inject_ecc = false;
    memset(&metadata, 0, sizeof(metadata));
    metadata.magic = BOOT_METADATA_MAGIC;
    metadata.format_version = BOOT_METADATA_FORMAT_VERSION;
    metadata.target_id = 1U;
    metadata.board_id = 2U;
    metadata.flash_layout_id = 3U;
    metadata.app_base = cfg.app_base;
    metadata.image_size = 512U;
    metadata.image_crc32 = 0xCAFEBABEU;
    metadata.metadata_crc32 = boot_crc32_update(0U, &metadata, sizeof(metadata));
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
    assert(erases == SIZE / ERASE && pages == 96U && resets == 1U && request == 0x424F4F54U);
    const unsigned total = operations;
    assert(total == SIZE / ERASE + SIZE / WRITE && services > 0U);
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
    assert(run_update(&io) == BOOT_UPDATER_UPDATED && erases == SIZE / ERASE && resets == 1U);
    reset();
    strict_mode();
    assert(run_update(&io) == BOOT_UPDATER_UPDATED && resets == 1U);
    reset();
    strict_mode();
    flash[1000] ^= 1U;
    assert(run_update(&io) == BOOT_UPDATER_UNKNOWN_CURRENT && erases == 0U && resets == 1U);
    reset();
    if (IS_AT32)
    {
        vectors(flash, 2U);
        assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 1U);
    }
    reset();
    vectors(flash, 0U);
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    assert(last_outcome == BOOT_UPDATER_UNTOUCHED);
    reset();
    memset(flash, 0xFF, SIZE);
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    /* Even a matching three-slot pattern is rejected if entry/reserved/bounds fail. */
    memset(flash + 4U, 0xFF, 4U);
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    flash[7U * 4U] = 1U;
    assert(run_update(&io) == BOOT_UPDATER_BAD_VARIANT && erases == 0U && resets == 0U);
    reset();
    memset(flash + 4U, 0, 4U);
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
    metadata.metadata_crc32 ^= 1U;
    assert(run_update(&io) == BOOT_UPDATER_BAD_IDENTITY && erases == 0U && resets == 1U);
    reset();
    metadata.image_size += 16U;
    metadata.metadata_crc32 = 0U;
    metadata.metadata_crc32 = boot_crc32_update(0U, &metadata, sizeof(metadata));
    assert(run_update(&io) == BOOT_UPDATER_BAD_IDENTITY && erases == 0U && resets == 1U);
    reset();
    metadata.flash_layout_id ^= 1U;
    metadata.metadata_crc32 = 0U;
    metadata.metadata_crc32 = boot_crc32_update(0U, &metadata, sizeof(metadata));
    assert(run_update(&io) == BOOT_UPDATER_BAD_IDENTITY && erases == 0U && resets == 1U);
    reset();
    inject_ecc = !IS_AT32;
    if (!IS_AT32)
    {
        assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && erases > 0U && ecc_errors > 0U && resets == 0U);
    }
    reset();
    corrupt = true;
    assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && erased_first() && resets == 0U);
    reset();
    late_body_corruption = true;
    assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && erased_first() && resets == 0U);
    reset();
    bad_final_read = true;
    assert(run_update(&io) == BOOT_UPDATER_IO_ERROR && resets == 0U);
    printf("ALL PASS: Arm updater default/strict, metadata/layout binding, classification, reset/halt, "
           "word/quadword one-write rule, ECC/readback, order/FF/CRC/IDs/variant/idempotence, %u interruption boundaries\n", total);
    return 0;
}
