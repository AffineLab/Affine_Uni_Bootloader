/*
 * CH32V203F8U6 (Monica V2) flash adapter, targets/ch32v203/flash_f8.c, with
 * the real core on a 224 KiB E339 flash model: per-erase-unit write
 * eligibility, enhanced read mode (EHMOD) off exactly inside each masked
 * operation, the settings sector out of reach, and complete updates.
 * Built with -DAFFINE_CH32_F8=1 -DAFFINE_CH32_BOARD_ID=... (tests/host/run.py).
 */
#include <assert.h>
#include <string.h>
#include "sim_os.h"
#include "boot_platform.h"
#include "bootloader.h"
#include "boot_crypto.h"
#include "targets/ch32v203/board_config.h"
#include "targets/ch32v203/app_entry.h"
#include "ch32v20x.h"
#include "targets/ch32v203/flash_hw.h"

#define FLASH_TOTAL (224U * 1024U)
#define SETTINGS 0x08037000U
#define EHMOD BOOT_CH32_FLASH_CTLR_EHMOD
#define RSENACT BOOT_CH32_FLASH_CTLR_RSENACT

static uint8_t *flash;
static unsigned erases, programs, kicks, unlocks, locks, fast_pages, modekey_writes, modekey_stage;
static uint32_t fast_error_flags;
static bool corrupt_fast, reject_modekey, fail_erase, fail_program, corrupt_erase, corrupt_program;
FLASH_Type host_flash = {.CTLR = FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK};
static bool programmed[FLASH_TOTAL / 2U];
static bootloader_t ctx;
static uint8_t response[BOOT_FRAME_MAX_PAYLOAD];
static uint16_t sequence;
static unsigned mask;

uint32_t boot_platform_millis(void)
{
    return 0U;
}

bool boot_platform_force_bootloader(void)
{
    return false;
}

void boot_platform_transport_poll(void)
{
}

bool boot_platform_transport_get_diag(boot_diag_response_t *diag)
{
    (void)diag;
    return false;
}

void boot_platform_reboot(void)
{
}

void boot_platform_jump_to_app(uint32_t base)
{
    assert(base == g_target_config.app_base);
}

void boot_platform_transport_send(const uint8_t *data, size_t length)
{
    boot_frame_header_t header;
    assert(length >= sizeof(header));
    memcpy(&header, data, sizeof(header));
    assert(header.payload_len <= sizeof(response));
    memcpy(response, data + sizeof(header), header.payload_len);
}

static void fill_erased(uint32_t address, uint32_t length)
{
    for (uint32_t offset = 0U; offset < length; offset += 2U)
    {
        *(uint16_t *)(flash + address - BOOT_CH32_FLASH_BASE + offset) = BOOT_CH32_ERASED_HALFWORD;
        programmed[(address - BOOT_CH32_FLASH_BASE + offset) / 2U] = false;
    }
}

static bool reads_enhanced(void)
{
    return (FLASH->CTLR & EHMOD) != 0U;
}

/* Inside every masked operation: both locks open, EHMOD off, RSENACT set. */
static void assert_operating(void)
{
    assert(mask && (FLASH->CTLR & (FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK)) == 0U);
    assert(!reads_enhanced() && (FLASH->CTLR & RSENACT) != 0U);
}

uint32_t boot_ch32_irq_save(void)
{
    const uint32_t old = mask;
    assert(reads_enhanced());
    mask = 1U;
    return old;
}

void boot_ch32_irq_restore(uint32_t old)
{
    /* Every operation leaves enhanced reads on and FLOCK closed before unmasking. */
    assert(mask == 1U && reads_enhanced());
    assert(modekey_stage == 0U && (FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U);
    mask = old;
}

void boot_platform_watchdog_kick(void)
{
    assert(!mask);
    ++kicks;
}

void FLASH_Unlock(void)
{
    assert(!mask && modekey_stage == 0U);
    ++unlocks;
    FLASH->KEYR = BOOT_CH32_FLASH_KEY2;
    FLASH->CTLR &= ~FLASH_CTLR_LOCK;
}

void FLASH_Lock(void)
{
    assert(!mask && (FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U && reads_enhanced());
    ++locks;
    FLASH->CTLR |= FLASH_CTLR_LOCK;
}

void FLASH_ClearFlag(uint32_t f)
{
    assert(f == (FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR | FLASH_STATR_PGERR));
    FLASH->STATR &= ~f;
}

static void assert_mutable(uint32_t addr, uint32_t length)
{
    assert(addr >= 0x08006000U && addr + length <= SETTINGS);
}

FLASH_Status FLASH_ErasePage(uint32_t addr)
{
    assert_operating();
    assert_mutable(addr, 4096U);
    assert((addr & 4095U) == 0U);
    ++erases;
    if (fail_erase)
    {
        return FLASH_TIMEOUT;
    }
    fill_erased(addr, 4096U);
    if (corrupt_erase)
    {
        flash[addr - BOOT_CH32_FLASH_BASE + 4094U] = 0U;
    }
    return FLASH_COMPLETE;
}

FLASH_Status FLASH_ProgramHalfWord(uint32_t addr, uint16_t data)
{
    assert_operating();
    assert_mutable(addr, 2U);
    assert((addr & 1U) == 0U);
    ++programs;
    if (fail_program)
    {
        FLASH->STATR |= FLASH_FLAG_WRPRTERR;
        return FLASH_ERROR_WRP;
    }
    const uint32_t index = (addr - BOOT_CH32_FLASH_BASE) / 2U;
    assert(!programmed[index]);
    programmed[index] = true;
    *(uint16_t *)(flash + addr - BOOT_CH32_FLASH_BASE) = corrupt_program ? (uint16_t)(data ^ 1U) : data;
    FLASH->STATR |= FLASH_FLAG_EOP;
    return FLASH_COMPLETE;
}

void boot_ch32_flash_modekey_write(uint32_t key)
{
    assert((FLASH->CTLR & FLASH_CTLR_LOCK) == 0U && FLASH->KEYR == BOOT_CH32_FLASH_KEY2);
    if (modekey_stage == 0U)
    {
        /* Keys only while FLOCK is set: a wrong sequence locks until reset. */
        assert(key == BOOT_CH32_FLASH_KEY1 && (FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U);
        modekey_stage = 1U;
    }
    else
    {
        assert(modekey_stage == 1U && key == BOOT_CH32_FLASH_KEY2);
        if (!reject_modekey)
        {
            FLASH->CTLR &= ~FLASH_CTLR_FAST_LOCK;
        }
        modekey_stage = 2U;
    }
    FLASH->MODEKEYR = key;
    ++modekey_writes;
}

void FLASH_Lock_Fast(void)
{
    assert(reads_enhanced() && (FLASH->CTLR & FLASH_CTLR_LOCK) == 0U);
    FLASH->CTLR |= FLASH_CTLR_FAST_LOCK;
    modekey_stage = 0U;
}

FLASH_Status FLASH_GetStatus(void)
{
    assert(mask);
    if ((FLASH->STATR & 1U) != 0U)
    {
        return FLASH_BUSY;
    }
    return (FLASH->STATR & FLASH_FLAG_WRPRTERR) != 0U ? FLASH_ERROR_WRP : FLASH_COMPLETE;
}

void FLASH_ProgramPage_Fast(uint32_t address, uint32_t *data)
{
    assert_operating();
    assert(modekey_stage == 2U);
    assert((address % 256U) == 0U && ((uintptr_t)data % 4U) == 0U);
    assert(address >= g_target_config.app_base && address + 256U <= g_target_config.metadata_base);
    assert(FLASH->STATR == 0U);
    for (uint32_t offset = 0U; offset < 256U; offset += 2U)
    {
        const uint32_t index = (address + offset - BOOT_CH32_FLASH_BASE) / 2U;
        assert(!programmed[index]);
        programmed[index] = true;
    }
    memcpy(flash + address - BOOT_CH32_FLASH_BASE, data, 256U);
    if (corrupt_fast)
    {
        flash[address - BOOT_CH32_FLASH_BASE + 254U] ^= 1U;
    }
    FLASH->STATR |= FLASH_FLAG_EOP | fast_error_flags;
    ++fast_pages;
}

static void send_request(uint16_t opcode, const void *payload, uint32_t length)
{
    uint8_t frame[sizeof(boot_frame_header_t) + BOOT_FRAME_MAX_PAYLOAD];
    boot_frame_header_t header =
    {
        BOOT_FRAME_MAGIC, opcode, sequence++, length, 0U, 0U
    };
    header.payload_crc32 = boot_crc32_update(0U, payload, length);
    header.header_crc32 = boot_crc32_update(0U, &header, sizeof(header) - 4U);
    memcpy(frame, &header, sizeof(header));
    if (length != 0U)
    {
        memcpy(frame + sizeof(header), payload, length);
    }
    bootloader_receive_bytes(&ctx, frame, sizeof(header) + length);
}

static uint32_t last_error(void)
{
    boot_status_response_t status;
    memcpy(&status, response, sizeof(status));
    return status.last_error;
}

static void read_fixture(const char *directory, const char *name, void *out, size_t size)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    assert(fread(out, 1U, size, file) == size);
    assert(fgetc(file) == EOF);
    fclose(file);
}

static uint8_t settings_copy[4096];

static void settings_intact(void)
{
    assert(memcmp(flash + SETTINGS - BOOT_CH32_FLASH_BASE, settings_copy, sizeof(settings_copy)) == 0);
}

static void test_layout_and_startup(void)
{
    const boot_target_config_t *cfg = boot_platform_target();
    assert(cfg->flash_base == 0x08000000U && cfg->flash_size == 220U * 1024U);
    assert(cfg->app_base == 0x08006000U && cfg->app_size == 188U * 1024U);
    assert(cfg->metadata_base == 0x08035000U && cfg->metadata_size == 8192U);
    assert(boot_metadata_copy_count(cfg) == 2U && boot_metadata_copy_address(cfg, 1U) == 0x08036000U);
    assert(boot_security_state_copy_address(cfg, 1U) + sizeof(boot_security_state_t) < SETTINGS);
    assert(cfg->flash_base + cfg->flash_size == SETTINGS);
    assert(cfg->sram_base + cfg->sram_size == BOOT_CH32_REQUEST_ADDRESS);
    assert(cfg->target_id == 0x43323033U && cfg->flash_layout_id == 0x43323046U);
    assert(cfg->board_id == 0x4D4C5632U || cfg->board_id == 0x4D535632U);
    assert(cfg->erase_size == 4096U && cfg->write_size == 2U && cfg->max_chunk_size == 256U);

    /* Reset state: both locks set, EHMOD off. Start-up opens both, sets EHMOD, closes both. */
    assert(!reads_enhanced());
    boot_ch32_flash_enhanced_read_on();
    assert(reads_enhanced() && (FLASH->CTLR & (FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK)) ==
           (FLASH_CTLR_LOCK | FLASH_CTLR_FAST_LOCK));
    assert(unlocks == 1U && locks == 1U && modekey_writes == 2U && modekey_stage == 0U);
    /* Called with LOCK already open (it never is at start-up), it does not re-key KEYR. */
    FLASH_Unlock();
    boot_ch32_flash_enhanced_read_on();
    assert(unlocks == 2U && locks == 1U && reads_enhanced() && (FLASH->CTLR & FLASH_CTLR_LOCK) == 0U);
    FLASH_Lock();
    unlocks = locks = modekey_writes = 0U;
}

static void test_settings_unreachable(void)
{
    uint8_t bytes[8];
    memset(bytes, 0x11, sizeof(bytes));
    boot_platform_flash_unlock();
    const unsigned before = erases + programs + fast_pages;
    assert(boot_platform_flash_write(SETTINGS, bytes, 2U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_write(SETTINGS - 2U, bytes, 4U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_write(SETTINGS + 4094U, bytes, 2U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_erase(SETTINGS, 4096U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_erase(SETTINGS - 1U, 2U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_erase(0x08036000U, 4097U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_erase(0x08035000U, 0x3000U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_erase(0x08005000U, 0x2000U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_write(0x08005FFEU, bytes, 2U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_erase(0xFFFFF000U, 0x2000U) == BOOT_ERR_RANGE);
    assert(boot_platform_flash_write(0xFFFFFFFEU, bytes, 4U) == BOOT_ERR_RANGE);
    assert(erases + programs + fast_pages == before);
    /* The last metadata unit itself is reachable, up to its last halfword. */
    assert(boot_platform_flash_erase(SETTINGS - 1U, 1U) == BOOT_ERR_NONE);
    assert(boot_platform_flash_write(SETTINGS - 2U, bytes, 2U) == BOOT_ERR_NONE);
    boot_platform_flash_lock();
    settings_intact();
}

static void test_eligibility(void)
{
    const uint32_t app = g_target_config.app_base;
    uint8_t bytes[600];
    for (unsigned i = 0U; i < sizeof(bytes); ++i)
    {
        bytes[i] = (uint8_t)(i * 7U + 1U);
    }
    boot_platform_flash_unlock();
    /* E339 readback alone is not proof of an erase in this boot. */
    unsigned prior = programs;
    assert(boot_platform_flash_write(app, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    assert(boot_platform_flash_write(0x08030000U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    assert(boot_platform_flash_erase(app, 8192U) == BOOT_ERR_NONE);
    assert(boot_platform_flash_write(app, bytes, 2U) == BOOT_ERR_NONE);
    /* Never the same halfword twice, whatever its value. */
    prior = programs;
    assert(boot_platform_flash_write(app, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    const uint16_t erased_value = BOOT_CH32_ERASED_HALFWORD;
    assert(boot_platform_flash_write(app + 2U, (const uint8_t *)&erased_value, 2U) == BOOT_ERR_NONE);
    assert(boot_platform_flash_write(app + 2U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior + 1U);
    /* Skipping ahead is allowed; going back below the mark is refused (fails closed). */
    assert(boot_platform_flash_write(app + 512U, bytes, 2U) == BOOT_ERR_NONE);
    prior = programs;
    assert(boot_platform_flash_write(app + 256U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    assert(*(uint16_t *)(flash + app + 256U - BOOT_CH32_FLASH_BASE) == BOOT_CH32_ERASED_HALFWORD);
    /* Crossing into the next unit; the whole call is preflighted first. */
    assert(boot_platform_flash_write(app + 4094U, bytes, 4U) == BOOT_ERR_NONE);
    assert(memcmp(flash + app + 4094U - BOOT_CH32_FLASH_BASE, bytes, 4U) == 0);
    prior = programs;
    assert(boot_platform_flash_write(app + 4092U, bytes, 8U) == BOOT_ERR_FLASH && programs == prior);
    assert(boot_platform_flash_write(app + 4096U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    assert(boot_platform_flash_write(app + 4098U, bytes, 2U) == BOOT_ERR_NONE);
    /* A unit not erased in this boot stays closed next to an erased one. */
    assert(boot_platform_flash_write(app + 8190U, bytes, 4U) == BOOT_ERR_FLASH && programs == prior + 1U);
    /* A programmed cell read back as E339 is no reason to write it. */
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_NONE);
    *(uint16_t *)(flash + app + 100U - BOOT_CH32_FLASH_BASE) = 0U;
    prior = programs;
    assert(boot_platform_flash_write(app, bytes, 256U) == BOOT_ERR_FLASH && programs == prior);
    assert(boot_platform_flash_write(app + 102U, bytes, 2U) == BOOT_ERR_NONE);

    /* Failed program: its halfword is used up, the next one is still fine. */
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_NONE);
    fail_program = true;
    assert(boot_platform_flash_write(app + 10U, bytes, 2U) == BOOT_ERR_FLASH);
    fail_program = false;
    prior = programs;
    assert(boot_platform_flash_write(app + 10U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    corrupt_program = true;
    assert(boot_platform_flash_write(app + 12U, bytes, 2U) == BOOT_ERR_FLASH);
    corrupt_program = false;
    assert(boot_platform_flash_write(app + 12U, bytes, 2U) == BOOT_ERR_FLASH);
    /* The core locks after every request and clears the sticky flags on unlock. */
    boot_platform_flash_lock();
    boot_platform_flash_unlock();
    assert(boot_platform_flash_write(app + 14U, bytes, 2U) == BOOT_ERR_NONE);

    /* Failed or unverified erase: the unit stays closed. */
    fail_erase = true;
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_FLASH);
    fail_erase = false;
    assert(boot_platform_flash_write(app + 1024U, bytes, 2U) == BOOT_ERR_FLASH);
    corrupt_erase = true;
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_FLASH);
    corrupt_erase = false;
    assert(boot_platform_flash_write(app, bytes, 2U) == BOOT_ERR_FLASH);

    /* Fast pages: whole-page preflight, every failure consumes the whole page. */
    for (unsigned failure = 0U; failure < 4U; ++failure)
    {
        assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_NONE);
        fast_error_flags = failure == 0U ? FLASH_STATR_PGERR : failure == 1U ? FLASH_FLAG_WRPRTERR : 0U;
        corrupt_fast = failure == 2U;
        reject_modekey = failure == 3U;
        const unsigned fast_before = fast_pages;
        prior = programs;
        assert(boot_platform_flash_write(app, bytes, 256U) == BOOT_ERR_FLASH);
        assert(fast_pages == fast_before + (reject_modekey ? 0U : 1U) && programs == prior);
        assert(!mask && reads_enhanced() && (FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U);
        assert(boot_platform_flash_write(app + 254U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
        fast_error_flags = 0U;
        corrupt_fast = reject_modekey = false;
        boot_platform_flash_lock();
        boot_platform_flash_unlock();
        assert(boot_platform_flash_write(app + 256U, bytes, 2U) == BOOT_ERR_NONE);
    }
    /* A rejected MODEKEYR also stops erase and halfword programming. */
    reject_modekey = true;
    prior = erases;
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_FLASH && erases == prior);
    reject_modekey = false;
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_NONE);
    reject_modekey = true;
    prior = programs;
    assert(boot_platform_flash_write(app + 2U, bytes, 2U) == BOOT_ERR_FLASH && programs == prior);
    reject_modekey = false;
    assert(boot_platform_flash_write(app + 2U, bytes, 2U) == BOOT_ERR_FLASH);

    /* Mixed call: halfword prefix, one fast page, halfword tail. */
    assert(boot_platform_flash_erase(app, 4096U) == BOOT_ERR_NONE);
    unsigned fast_before = fast_pages;
    prior = programs;
    assert(boot_platform_flash_write(app + 254U, bytes, 300U) == BOOT_ERR_NONE);
    assert(fast_pages == fast_before + 1U && programs == prior + 1U + 21U);
    assert(memcmp(flash + app + 254U - BOOT_CH32_FLASH_BASE, bytes, 300U) == 0);

    /* Metadata units: record at 0 and state at 0x200, standard halfwords only. */
    for (uint32_t copy = 0U; copy < 2U; ++copy)
    {
        const uint32_t meta = boot_metadata_copy_address(&g_target_config, copy);
        assert(boot_platform_flash_erase(meta, 4096U) == BOOT_ERR_NONE);
        fast_before = fast_pages;
        assert(boot_platform_flash_write(meta, bytes, 368U) == BOOT_ERR_NONE);
        assert(boot_platform_flash_write(meta + 0x200U, bytes, 32U) == BOOT_ERR_NONE);
        assert(fast_pages == fast_before);
        assert(boot_platform_flash_write(meta + 0x100U, bytes, 2U) == BOOT_ERR_FLASH);
        assert(boot_platform_flash_write(meta + 0x1FEU, bytes, 2U) == BOOT_ERR_FLASH);
    }

    /* The whole 188 KiB slot, 47 units, in fast pages. */
    const unsigned erases_before = erases;
    const unsigned kicks_before = kicks;
    assert(boot_platform_flash_erase(app, g_target_config.app_size) == BOOT_ERR_NONE);
    assert(erases == erases_before + 47U);
    fast_before = fast_pages;
    prior = programs;
    for (uint32_t offset = 0U; offset < g_target_config.app_size; offset += 256U)
    {
        assert(boot_platform_flash_write(app + offset, bytes + (offset / 256U) % 64U, 256U) == BOOT_ERR_NONE);
    }
    assert(fast_pages == fast_before + 752U && programs == prior && kicks == kicks_before + 47U + 752U);
    assert(boot_platform_flash_write(app + g_target_config.app_size - 2U, bytes, 2U) == BOOT_ERR_FLASH);
    boot_platform_flash_lock();
    assert(!mask && reads_enhanced());
    settings_intact();
}

/*
 * Random erases and writes (any offset, any length, any order) over four units:
 * the program fakes assert that no halfword is ever programmed twice without an
 * erase in between; a model of the per-unit mark predicts every accept/refuse.
 */
static void test_random_sequences(void)
{
    const uint32_t base = g_target_config.app_base + 40U * 4096U;
    uint32_t mark[4] = {0U, 0U, 0U, 0U};
    bool open[4] = {false, false, false, false};
    uint8_t bytes[520];
    unsigned seed = 12345U, accepted = 0U, refused = 0U;
    for (unsigned i = 0U; i < sizeof(bytes); ++i)
    {
        bytes[i] = (uint8_t)(i * 13U);
    }
    boot_platform_flash_unlock();
    for (unsigned n = 0U; n < 20000U; ++n)
    {
        seed = seed * 1103515245U + 12345U;
        const uint32_t r = seed >> 8;
        if (r % 16U == 0U)
        {
            const uint32_t unit = (r >> 4) % 4U;
            assert(boot_platform_flash_erase(base + unit * 4096U, 4096U) == BOOT_ERR_NONE);
            open[unit] = true;
            mark[unit] = 0U;
            continue;
        }
        const uint32_t offset = ((r >> 4) % (4U * 4096U / 2U)) * 2U;
        uint32_t length = (((r >> 16) % 260U) + 1U) * 2U;
        if (offset + length > 4U * 4096U)
        {
            length = 4U * 4096U - offset;
        }
        bool expect = true;
        for (uint32_t at = offset; at < offset + length; at += 2U)
        {
            const uint32_t unit = at / 4096U;
            expect = expect && open[unit] && at % 4096U >= mark[unit];
        }
        const boot_error_t result = boot_platform_flash_write(base + offset, bytes, length);
        assert((result == BOOT_ERR_NONE) == expect);
        if (expect)
        {
            assert(memcmp(flash + base + offset - BOOT_CH32_FLASH_BASE, bytes, length) == 0);
            for (uint32_t at = offset; at < offset + length; at += 2U)
            {
                mark[at / 4096U] = at % 4096U + 2U;
            }
            ++accepted;
        }
        else
        {
            ++refused;
        }
    }
    boot_platform_flash_lock();
    assert(accepted > 1000U && refused > 1000U);
    printf("  random sequences: %u writes accepted, %u refused, no halfword programmed twice\n", accepted, refused);
}

static void upload(const uint8_t *image, uint32_t size, uint32_t mode, const boot_manifest_t *manifest)
{
    const uint32_t crc = boot_crc32_update(0U, image, size);
    bootloader_init(&ctx);
    boot_begin_request_t request =
    {
        g_target_config.target_id, g_target_config.board_id, g_target_config.flash_layout_id,
        size, crc, mode ? manifest->firmware_version : 1U, mode ? manifest->flags : 0U,
        mode ? manifest->security_version : 0U, 0U
    };
    send_request(BOOT_OP_BEGIN, &request, sizeof(request));
    assert(last_error() == BOOT_ERR_NONE);
    if (mode != 0U)
    {
        send_request(BOOT_OP_SET_MANIFEST, manifest, sizeof(*manifest));
        assert(last_error() == BOOT_ERR_NONE);
    }
    static uint8_t uploaded[96U * 1024U];
    assert(size <= sizeof(uploaded));
    memcpy(uploaded, image, size);
    if (mode == 2U)
    {
        const uint8_t key[16] =
        {
            0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF
        };
        boot_aes128_ctr_context_t aes;
        boot_aes128_ctr_init(&aes, key, manifest->encryption_nonce);
        boot_aes128_ctr_xcrypt(&aes, 0U, uploaded, size);
    }
    for (uint32_t offset = 0U; offset < size; offset += 256U)
    {
        uint8_t payload[sizeof(boot_data_prefix_t) + 256U];
        const uint32_t length = size - offset > 256U ? 256U : size - offset;
        const boot_data_prefix_t prefix =
        {
            offset, length
        };
        memcpy(payload, &prefix, sizeof(prefix));
        memcpy(payload + sizeof(prefix), uploaded + offset, length);
        send_request(BOOT_OP_DATA, payload, sizeof(prefix) + length);
        assert(last_error() == BOOT_ERR_NONE);
        /* Repeated DATA is deduplicated instead of programming cells twice. */
        --sequence;
        send_request(BOOT_OP_DATA, payload, sizeof(prefix) + length);
        assert(last_error() == BOOT_ERR_NONE);
    }
    boot_commit_request_t commit =
    {
        size, crc
    };
    send_request(BOOT_OP_COMMIT, &commit, sizeof(commit));
    assert(last_error() == BOOT_ERR_NONE);
    assert(memcmp(flash + 0x6000U, image, size) == 0);
}

static void test_updates(const char *directory)
{
    uint8_t image[514];
    read_fixture(directory, "ch32-app.bin", image, sizeof(image));
    for (unsigned mode = 0U; mode < 3U; ++mode)
    {
        boot_manifest_t manifest;
        memset(&manifest, 0, sizeof(manifest));
        if (mode != 0U)
        {
            char name[64];
            snprintf(name, sizeof(name), "ch32f8-%08lX-%s.manifest", (unsigned long)g_target_config.board_id,
                     mode == 1U ? "signed" : "encrypted");
            read_fixture(directory, name, &manifest, sizeof(manifest));
        }
        upload(image, sizeof(image), mode, &manifest);
        boot_metadata_t metadata;
        assert(boot_metadata_select_valid(&g_target_config, &metadata));
        assert(metadata.board_id == g_target_config.board_id && metadata.flash_layout_id == 0x43323046U);
        assert(boot_image_is_committed_and_valid(&g_target_config, &metadata));
        boot_security_state_t state;
        assert(boot_security_state_select_valid(&g_target_config, &state) == (mode != 0U));
        send_request(BOOT_OP_VERIFY_IMAGE, NULL, 0U);
        boot_verify_image_response_t verify;
        memcpy(&verify, response, sizeof(verify));
        assert(verify.result_error == BOOT_ERR_NONE);
        send_request(BOOT_OP_CLEAR_METADATA, NULL, 0U);
        assert(last_error() == BOOT_ERR_NONE);
        assert(!boot_metadata_select_valid(&g_target_config, NULL));
        assert(boot_security_state_select_valid(&g_target_config, &state) == (mode != 0U));
        /* Clear-metadata again: erase + state rewrite in freshly erased units. */
        send_request(BOOT_OP_CLEAR_METADATA, NULL, 0U);
        assert(last_error() == BOOT_ERR_NONE);
        settings_intact();
    }

    /* An unsigned image that runs well past the 64 KiB zero-wait boundary. */
    static uint8_t big[90U * 1024U];
    for (uint32_t i = 0U; i < sizeof(big); ++i)
    {
        big[i] = (uint8_t)(i ^ (i >> 9));
    }
    memcpy(big, image, 16U);
    upload(big, sizeof(big), 0U, NULL);
    boot_metadata_t metadata;
    assert(boot_metadata_select_valid(&g_target_config, &metadata));
    assert(boot_image_is_committed_and_valid(&g_target_config, &metadata));

    /* A wrong board or the C8 layout is refused before anything is erased. */
    const unsigned before = erases;
    bootloader_init(&ctx);
    for (unsigned wrong = 0U; wrong < 3U; ++wrong)
    {
        boot_begin_request_t request =
        {
            g_target_config.target_id,
            wrong == 0U ? (g_target_config.board_id ^ 0x001F0000U) : wrong == 1U ? 0x43323052U : g_target_config.board_id,
            wrong == 2U ? 0x43323041U : g_target_config.flash_layout_id,
            512U, 0U, 1U, 0U, 0U, 0U
        };
        send_request(BOOT_OP_BEGIN, &request, sizeof(request));
        assert(last_error() == BOOT_ERR_BAD_TARGET);
    }
    /* One byte more than the 188 KiB slot is too large. */
    boot_begin_request_t request =
    {
        g_target_config.target_id, g_target_config.board_id, g_target_config.flash_layout_id,
        g_target_config.app_size + 2U, 0U, 1U, 0U, 0U, 0U
    };
    send_request(BOOT_OP_BEGIN, &request, sizeof(request));
    assert(last_error() == BOOT_ERR_IMAGE_TOO_LARGE);
    assert(erases == before);
    settings_intact();
}

int main(int argc, char **argv)
{
    flash = sim_map_flash(0x08000000, FLASH_TOTAL);
    assert(flash);
    fill_erased(BOOT_CH32_FLASH_BASE, FLASH_TOTAL);
    for (unsigned i = 0U; i < sizeof(settings_copy); ++i)
    {
        settings_copy[i] = (uint8_t)(0x5A ^ i);
    }
    memcpy(flash + SETTINGS - BOOT_CH32_FLASH_BASE, settings_copy, sizeof(settings_copy));
    test_layout_and_startup();
    assert(!boot_metadata_select_valid(&g_target_config, NULL));
    assert(!boot_image_vector_is_valid(&g_target_config, g_target_config.app_base));
    test_settings_unreachable();
    test_eligibility();
    test_random_sequences();
    assert(argc == 2);
    test_updates(argv[1]);
    printf("ALL PASS: F8 board 0x%08lX: settings sector unreachable, per-unit eligibility (no double program, "
           "ascending only), EHMOD off only inside masked operations, 188 KiB slot, unsigned/signed/encrypted updates\n",
           (unsigned long)g_target_config.board_id);
    return 0;
}
