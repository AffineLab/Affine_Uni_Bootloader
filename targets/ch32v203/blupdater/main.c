#include "ch32v20x.h"
#include "targets/ch32v203/board_config.h"
#include "targets/common/boot_updater.h"
#include "updater_image.h"
#include "boot_protocol.h"
#include "identity.h"
#if defined(AFFINE_CH32_F8)
#include "targets/ch32v203/flash_hw.h"
#endif

#include <string.h>

#define RAM_FLASH __attribute__((section(".ramtext"), noinline))
#if defined(AFFINE_CH32_USB_MERGED)
#define UPDATER_VARIANT 0U
#else
#define UPDATER_VARIANT (AFFINE_CH32_USBFS ? 2U : 1U)
#endif

#ifdef AFFINE_UPDATER_PER_CHIP
#include "targets/common/boot_updater_board.h"
static boot_updater_board_t board_update = {
    .target = &g_target_config, .record_offset = AFFINE_UPDATER_RECORD_OFFSET, .peripheral = UPDATER_VARIANT
};
#endif

extern const uint8_t __updater_image_size[];
volatile uint32_t g_updater_result;
static bool g_flash_open;
uint32_t SystemCoreClock = 8000000U;

#if defined(AFFINE_CH32_F8)
/*
 * CH32V203F8U6: the metadata (0x08035000) reads correctly only in enhanced read
 * mode, and erase/program need it off (RM V2.2 section 32.3). Toggling it needs
 * LOCK and FLOCK open. The bootloader hands over with EHMOD on; set it again
 * here rather than rely on that.
 */
static inline __attribute__((always_inline)) void enhanced_on(void)
{
    FLASH->CTLR |= BOOT_CH32_FLASH_CTLR_EHMOD;
    for (uint32_t i = 0U; (FLASH->STATR & BOOT_CH32_FLASH_STATR_EHMODS) == 0U && i < BOOT_CH32_FLASH_MODE_WAIT; ++i)
    {
    }
}

static inline __attribute__((always_inline)) bool operation_open(void)
{
    if ((FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U)
    {
        FLASH->MODEKEYR = 0x45670123U;
        FLASH->MODEKEYR = 0xCDEF89ABU;
    }
    if ((FLASH->CTLR & FLASH_CTLR_FAST_LOCK) != 0U)
    {
        return false;
    }
    FLASH->CTLR &= ~BOOT_CH32_FLASH_CTLR_EHMOD;
    FLASH->CTLR |= BOOT_CH32_FLASH_CTLR_RSENACT;
    for (uint32_t i = 0U; (FLASH->STATR & BOOT_CH32_FLASH_STATR_EHMODS) != 0U && i < BOOT_CH32_FLASH_MODE_WAIT; ++i)
    {
    }
    return true;
}

static void prepare_extended_reads(void)
{
    FLASH_Unlock();
    FLASH->MODEKEYR = BOOT_CH32_FLASH_KEY1;
    FLASH->MODEKEYR = BOOT_CH32_FLASH_KEY2;
    enhanced_on();
    FLASH_Lock_Fast();
    FLASH_Lock();
}
#endif

/* The app does not enumerate USB. A reset restarts the selected bootloader. */
void SystemInit(void)
{
    RCC_DeInit();
    SysTick->CTLR = 0U;
}

static void service(void *context)
{
    (void)context;
    IWDG->CTLR = 0xAAAAU;
}

static uint32_t app_crc(uint32_t length)
{
    uint32_t crc = 0U;
    for (uint32_t offset = 0U; offset < length; offset += 256U)
    {
        service(NULL);
        uint32_t n = length - offset < 256U ? length - offset : 256U;
        crc = boot_crc32_update(crc, (const void *)(g_target_config.app_base + offset), n);
    }
    return crc;
}

static uint32_t detected_variant(void)
{
#if defined(AFFINE_CH32_USB_MERGED)
    const boot_board_record_t *record = (const void *)(BOOT_CH32_FLASH_BASE + AFFINE_UPDATER_RECORD_OFFSET);
    if (boot_board_slot(record, BOOT_TARGET_ID_CH32V203, 0U) != 0U)
        return record->usb_peripheral;
#endif
    uint32_t words[64];
    memcpy(words, (const void *)BOOT_CH32_FLASH_BASE, sizeof(words));
    return boot_ch32_updater_variant(words);
}

static bool running_identity(void *context, boot_updater_identity_t *out)
{
    (void)context;
    for (uint32_t copy = 0U; copy < 2U; ++copy)
    {
        boot_metadata_t metadata;
        memcpy(&metadata, (const void *)(g_target_config.metadata_base + copy * BOOT_CH32_ERASE_SIZE), sizeof(metadata));
        const uint32_t expected_crc = metadata.metadata_crc32;
        metadata.metadata_crc32 = 0U;
        if (metadata.magic != BOOT_METADATA_MAGIC || metadata.format_version != BOOT_METADATA_FORMAT_VERSION ||
            expected_crc == 0U || boot_crc32_update(0U, &metadata, sizeof(metadata)) != expected_crc)
        {
            continue;
        }
        /* The existing bootloader bound this updater app to its own identity. */
        if (metadata.app_base != g_target_config.app_base ||
            metadata.image_size != (uint32_t)__updater_image_size ||
            metadata.image_crc32 != app_crc(metadata.image_size))
        {
            return false;
        }
        out->target_id = metadata.target_id;
        out->board_id = metadata.board_id;
        out->layout_id = metadata.flash_layout_id;
        out->variant = detected_variant();
        return true;
    }
    return false;
}

static bool read_boot(void *context, uint32_t offset, uint8_t *out, uint32_t length)
{
    (void)context;
    if (offset > BOOT_CH32_BOOT_SIZE || length > BOOT_CH32_BOOT_SIZE - offset)
    {
        return false;
    }
    memcpy(out, (const void *)(BOOT_CH32_FLASH_BASE + offset), length);
    return true;
}

static RAM_FLASH bool erase_boot(void *context, uint32_t offset)
{
    (void)context;
    if (offset % BOOT_CH32_ERASE_SIZE != 0U || offset >= BOOT_CH32_BOOT_SIZE)
    {
        return false;
    }
    IWDG->CTLR = 0xAAAAU;
    if ((FLASH->CTLR & FLASH_CTLR_LOCK) != 0U)
    {
        FLASH_Unlock();
    }
    g_flash_open = true;
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR | FLASH_STATR_PGERR);
#if defined(AFFINE_CH32_F8)
    const bool opened = operation_open();
    const FLASH_Status status = opened ? FLASH_ErasePage(BOOT_CH32_FLASH_BASE + offset) : FLASH_TIMEOUT;
    enhanced_on();
    FLASH_Lock_Fast();
    if (status != FLASH_COMPLETE)
    {
        return false;
    }
#else
    if (FLASH_ErasePage(BOOT_CH32_FLASH_BASE + offset) != FLASH_COMPLETE)
    {
        return false;
    }
#endif
    for (uint32_t i = 0U; i < BOOT_CH32_ERASE_SIZE; i += 2U)
    {
        if (*(volatile uint16_t *)(BOOT_CH32_FLASH_BASE + offset + i) != BOOT_CH32_ERASED_HALFWORD)
        {
            return false;
        }
    }
    return true;
}

static RAM_FLASH bool program_boot(void *context, uint32_t offset, const uint8_t *data, uint32_t length)
{
    (void)context;
    if (length != BOOT_UPDATER_UNIT || offset % BOOT_UPDATER_UNIT != 0U ||
        offset > BOOT_CH32_BOOT_SIZE - BOOT_UPDATER_UNIT)
    {
        return false;
    }
    /* The engine supplies aligned RAM, never an in-flash pointer while busy. */
    for (uint32_t i = 0U; i < length; i += 2U)
    {
        if (*(volatile uint16_t *)(BOOT_CH32_FLASH_BASE + offset + i) != BOOT_CH32_ERASED_HALFWORD)
        {
            return false;
        }
    }
    IWDG->CTLR = 0xAAAAU;
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR | FLASH_STATR_PGERR);
#if defined(AFFINE_CH32_F8)
    bool ok = operation_open();
#else
    FLASH->MODEKEYR = 0x45670123U;
    FLASH->MODEKEYR = 0xCDEF89ABU;
    bool ok = (FLASH->CTLR & FLASH_CTLR_FAST_LOCK) == 0U;
#endif
    if (ok)
    {
        FLASH_ProgramPage_Fast(BOOT_CH32_FLASH_BASE + offset, (uint32_t *)data);
        ok = FLASH_GetStatus() == FLASH_COMPLETE &&
             (FLASH->STATR & (FLASH_STATR_PGERR | FLASH_FLAG_WRPRTERR)) == 0U;
    }
#if defined(AFFINE_CH32_F8)
    enhanced_on();
#endif
    FLASH_Lock_Fast();
    return ok;
}

static void finish_update(void *context, boot_updater_outcome_t outcome)
{
    (void)context;
    if (g_flash_open)
    {
        FLASH_Lock();
        g_flash_open = false;
    }
    if (outcome == BOOT_UPDATER_VALID ||
        (outcome == BOOT_UPDATER_UNTOUCHED && detected_variant() != 0U))
    {
        *(volatile uint32_t *)BOOT_CH32_REQUEST_ADDRESS = BOOT_CH32_REQUEST_SIGNATURE;
        __asm volatile("fence rw, rw\n\tfence.i" ::: "memory");
        NVIC_SystemReset();
        for (;;)
        {
        }
    }
}

void SW_Handler(void) __attribute__((interrupt("machine")));
void SW_Handler(void)
{
    __disable_irq();
    __asm volatile("fence.i" ::: "memory");
#if defined(AFFINE_CH32_F8)
    prepare_extended_reads();
#endif
    const boot_updater_io_t io = {
#ifdef AFFINE_UPDATER_PER_CHIP
        .context = &board_update,
        .prepare = boot_updater_board_prepare,
        .overlay = boot_updater_board_overlay,
#else
        .context = NULL,
#endif
        .expected = {BOOT_TARGET_ID_CH32V203, BOOT_BOARD_ID_C203_REF, BOOT_LAYOUT_ID_C203_A, UPDATER_VARIANT},
        .boot_size = BOOT_CH32_BOOT_SIZE,
        .erase_size = BOOT_CH32_ERASE_SIZE,
        .identity = running_identity,
        .read = read_boot,
        .erase = erase_boot,
        .program = program_boot,
        .finish = finish_update,
        .service = service
    };
    g_updater_result = boot_updater_run(&g_updater_header, g_updater_image, &io);
    if (g_flash_open)
    {
        FLASH_Lock();
    }
    /* Only a damaged or unclassifiable boot region remains halted here. */
    for (;;)
    {
        service(NULL);
    }
}

int main(void)
{
    g_updater_result = UINT32_MAX;
    /* SDK D6 startup enters User mode. SDK IAP uses this M-mode interrupt path. */
    NVIC_EnableIRQ(Software_IRQn);
    NVIC_SetPendingIRQ(Software_IRQn);
    for (;;)
    {
    }
}
