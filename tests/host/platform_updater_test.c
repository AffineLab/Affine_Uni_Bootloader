#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "boot_crypto.h"
#include "boot_protocol.h"
#include "targets/common/boot_updater.h"
#include "targets/stm32_blupdater/identity.h"

#if defined(TEST_RP2350)
#define SPAN 0x7000U
#define ERASE 4096U
#define WRITE 256U
#elif defined(TEST_ESP32S3)
#define SPAN 0x100000UL
#define ERASE 4096U
#define WRITE 4U
#else
#define SPAN 24576U
#define ERASE 2048U
#if defined(AFFINE_UPDATER_GUARD_FIRST)
#define WRITE 8U
#else
#define WRITE 2U
#endif
#endif

#define ADJACENT ERASE
static uint8_t flash[SPAN + ADJACENT];
static uint8_t previous[SPAN];
static uint8_t replacement[SPAN];
static uint8_t written[SPAN / WRITE];
static boot_updater_header_t capsule;
static boot_updater_identity_t current;
static boot_updater_outcome_t outcome;
static uint32_t operations;
static uint32_t cuts;
static uint32_t stop_at;
static bool body_complete;
static bool ota_selected;
static bool ota_confirmed;

static uint32_t body_sum(const uint8_t *bytes, uint32_t offset, uint32_t length)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < length; i += 4)
    {
        uint32_t word;
        memcpy(&word, bytes + offset + i, sizeof(word));
        sum = ((sum << 5) | (sum >> 27)) ^ word;
    }
    return sum;
}

static void stamp(uint8_t *bytes)
{
    const uint32_t start = ERASE / 2U;
    const uint32_t record[] = {0x44524147U, SPAN - start, body_sum(bytes, start, SPAN - start)};
    memcpy(bytes + STAMP_OFFSET, record, sizeof(record));
}

static void reseal(boot_updater_header_t *header)
{
    header->header_crc32 = 0;
    header->header_crc32 = boot_crc32_update(0, header, sizeof(*header));
}

static void sha(const uint8_t *bytes, uint32_t length, uint8_t out[32])
{
    boot_sha256_context_t state;
    boot_sha256_init(&state);
    boot_sha256_update(&state, bytes, length);
    boot_sha256_final(&state, out);
}

static void initialize(void)
{
    memcpy(flash, previous, sizeof(previous));
    memset(flash + SPAN, 0x49, ADJACENT);
    memset(written, false, sizeof(written));
    current = capsule.identity;
    operations = cuts = stop_at = 0;
    body_complete = false;
    outcome = BOOT_UPDATER_MAY_BE_DAMAGED;
    ota_selected = true;
    ota_confirmed = false;
}

static void checkpoint(uint32_t address)
{
    ++cuts;
#if defined(AFFINE_UPDATER_KEEP_GUARD)
    assert(address >= ERASE);
    assert(memcmp(flash, previous, ERASE) == 0);
#elif defined(AFFINE_UPDATER_GUARD_FIRST)
    if (address >= ERASE)
    {
        assert(memcmp(flash, replacement, ERASE) == 0);
    }
#elif defined(TEST_ESP32S3)
    assert(address < SPAN && ota_selected && ota_confirmed);
#else
    if (address >= ERASE)
    {
        assert(flash[0] == 0xffU);
    }
#endif
}

static bool identify(void *context, boot_updater_identity_t *out)
{
    (void)context;
    *out = current;
    return true;
}

static bool read_flash(void *context, uint32_t address, uint8_t *out, uint32_t length)
{
    (void)context;
    assert(address <= SPAN && length <= SPAN - address);
    memcpy(out, flash + address, length);
    return true;
}

static bool erase(void *context, uint32_t address)
{
    (void)context;
    assert(address < SPAN && address % ERASE == 0);
    if (++operations == stop_at) return false;
    ota_confirmed = true;
    memset(flash + address, 0xff, ERASE);
    memset(written + address / WRITE, false, ERASE / WRITE);
    checkpoint(address);
    return true;
}

static bool program(void *context, uint32_t address, const uint8_t *data, uint32_t length)
{
    (void)context;
    assert(address < SPAN && address % BOOT_UPDATER_UNIT == 0 && length == BOOT_UPDATER_UNIT);
#if !defined(AFFINE_UPDATER_KEEP_GUARD) && !defined(AFFINE_UPDATER_GUARD_FIRST)
    if (address < ERASE && !body_complete)
    {
        assert(memcmp(flash + ERASE, replacement + ERASE, SPAN - ERASE) == 0);
        body_complete = true;
    }
#endif
    if (++operations == stop_at) return false;
    for (uint32_t offset = 0; offset < length; offset += WRITE)
    {
        uint32_t start = address + offset;
        assert(!written[start / WRITE]);
        for (uint32_t i = 0; i < WRITE; ++i)
        {
            assert(flash[start + i] == 0xff);
        }
        memcpy(flash + start, data + offset, WRITE);
        written[start / WRITE] = true;
        checkpoint(start);
    }
    return true;
}

static void complete(void *context, boot_updater_outcome_t result)
{
    (void)context;
    outcome = result;
    if (result == BOOT_UPDATER_VALID)
    {
        assert(memcmp(flash, replacement, SPAN) == 0);
        ota_selected = false;
    }
}

static void service(void *context) { (void)context; }

int main(void)
{
    memset(previous, 0x5a, sizeof(previous));
    memset(replacement, 0xa5, sizeof(replacement));
#if defined(AFFINE_UPDATER_KEEP_GUARD)
    /* A synthetic equal-stamp pair exercises the allowed Lite rewrite. */
    memcpy(previous, replacement, SPAN);
    previous[ERASE] ^= 1U;
    previous[ERASE + 4U] ^= 32U;
    stamp(previous);
    stamp(replacement);
    assert(memcmp(previous, replacement, ERASE) == 0);
    assert(boot_stm32_guard_valid(previous, SPAN, STAMP_OFFSET));
    assert(boot_stm32_guard_valid(replacement, SPAN, STAMP_OFFSET));
#else
    stamp(previous);
    stamp(replacement);
#endif
    capsule = (boot_updater_header_t){
        .magic = BOOT_UPDATER_MAGIC, .version = BOOT_UPDATER_VERSION,
        .identity = {1, 2, 3, 1}, .boot_size = SPAN, .erase_size = ERASE,
        .image_size = SPAN, .image_crc32 = boot_crc32_update(0, replacement, SPAN)
    };
    sha(replacement, SPAN, capsule.image_sha256);
    reseal(&capsule);
    initialize();
    boot_updater_io_t io = {
        .expected = capsule.identity, .boot_size = SPAN, .erase_size = ERASE,
        .identity = identify, .read = read_flash, .erase = erase, .program = program,
        .finish = complete, .service = service
    };
    assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_UPDATED);
    assert(outcome == BOOT_UPDATER_VALID && !ota_selected);
    uint32_t cut_count = cuts;
    uint32_t total = operations;
#if defined(AFFINE_UPDATER_KEEP_GUARD)
    assert(cuts == (SPAN - ERASE) / WRITE + SPAN / ERASE - 1);
#else
    assert(cuts == SPAN / WRITE + SPAN / ERASE);
#endif
    assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_CURRENT && operations == total);

    initialize();
    current.board_id++;
    assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_BAD_IDENTITY && operations == 0);
    initialize();
    current.layout_id++;
    assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_BAD_IDENTITY && operations == 0);
    initialize();
    current.variant++;
    assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_BAD_VARIANT && operations == 0);
    boot_updater_header_t strict = capsule;
    strict.current_size = SPAN;
    strict.current_crc32 = boot_crc32_update(0, previous, SPAN);
    sha(previous, SPAN, strict.current_sha256);
    reseal(&strict);
    initialize();
    flash[SPAN - 1U] ^= 1U;
    assert(boot_updater_run(&strict, replacement, &io) == BOOT_UPDATER_UNKNOWN_CURRENT && operations == 0);
    initialize();
    assert(boot_updater_run(&strict, replacement, &io) == BOOT_UPDATER_UPDATED);
#if defined(AFFINE_UPDATER_KEEP_GUARD)
    initialize();
    flash[STAMP_OFFSET + 8] ^= 1U;
    assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_UNKNOWN_CURRENT && operations == 0);
#endif
    const uint32_t stops[] = {1U, 2U, total / 2U, total};
    for (uint32_t i = 0; i < sizeof(stops) / sizeof(stops[0]); ++i)
    {
        initialize();
        stop_at = stops[i];
        assert(boot_updater_run(&capsule, replacement, &io) == BOOT_UPDATER_IO_ERROR);
        assert(outcome == BOOT_UPDATER_MAY_BE_DAMAGED && ota_selected);
        for (uint32_t j = 0; j < ADJACENT; ++j) assert(flash[SPAN + j] == 0x49);
    }
    assert(boot_stm32_variant((uint32_t[48]){
        [0] = 0x20003F00U, [1] = 0x08000101U, [2] = 0x08000201U,
        [43] = 0x08000201U, [44] = 0x08000301U, [47] = 0x08000401U
    }, 0x20003F00U, true) == 3U);
    printf("ALL PASS: %lu erase/program cut boundaries, region bounds, default/strict, IDs and current\n",
           (unsigned long)cut_count);
    return 0;
}
