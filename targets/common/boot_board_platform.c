#define AFFINE_BOARD_TEMPLATE
#include "board_config.h"
#include "boot_board_record.h"

/* The discriminator lets provision.py distinguish an erased record slot in
   this chip's image from coincidental padding in a different image. */
__attribute__((section(".board_record"), used))
const boot_board_record_t g_image_board_record = {
    .magic = BOOT_BOARD_RECORD_MAGIC, .format = BOOT_BOARD_RECORD_FORMAT,
    .length = BOOT_BOARD_RECORD_SIZE, .board_id = AFFINE_BOARD_CHIP,
    .board_revision = UINT32_MAX,
#if defined(AFFINE_CH32_F8)
    .layout_id = BOOT_LAYOUT_ID_C203_F8,
#else
    .layout_id = UINT32_MAX,
#endif
    .transport = UINT8_MAX, .usb_peripheral = UINT8_MAX,
    .uart_pins = UINT8_MAX, .clock = UINT8_MAX, .request_gpio = UINT16_MAX,
    .reserved = { [0 ... 33] = UINT8_MAX }, .crc32 = UINT32_MAX
};

#ifndef AFFINE_H503_KEYCHIP_ENABLED
#define AFFINE_H503_KEYCHIP_ENABLED 0
#endif
#if AFFINE_BOARD_CHIP == BOOT_TARGET_ID_STM32H503
__attribute__((section(".board_policy"), used))
static const uint32_t keychip_policy[2] = {0x3150434BU, AFFINE_H503_KEYCHIP_ENABLED}; /* KCP1 */
#endif

boot_target_config_t g_board_target;
static boot_board_record_t active_record;
static bool provisioned;

void boot_board_init(void)
{
    /* Volatile reads keep the post-link record and the ELF layout template
       observable even under LTO. */
    const volatile uint8_t *flash = (const volatile uint8_t *)&g_image_board_record;
    uint8_t *raw = (uint8_t *)&active_record;
    uint32_t size = 0U;
#ifdef AFFINE_RP2350_BOARD_OTP_ROW
    if (boot_board_read_otp(&active_record))
    {
        size = boot_board_slot(&active_record, AFFINE_BOARD_CHIP, AFFINE_BOARD_PERIPHERAL);
    }
#endif
    if (size == 0U)
    {
        for (uint32_t i = 0U; i < sizeof(active_record); ++i)
        {
            raw[i] = flash[i];
        }
        size = boot_board_slot(&active_record, AFFINE_BOARD_CHIP, AFFINE_BOARD_PERIPHERAL);
    }
    g_board_target = *(const volatile boot_target_config_t *)&g_target_config;
    provisioned = size != 0U && boot_board_layout_enabled(AFFINE_BOARD_CHIP, active_record.layout_id,
                                                        AFFINE_H503_KEYCHIP_ENABLED != 0);
#if AFFINE_BOARD_CHIP == BOOT_TARGET_ID_CH32V203
    provisioned = provisioned && active_record.layout_id == g_target_config.flash_layout_id;
#endif
    if (provisioned)
    {
        g_board_target.app_size = size;
        g_board_target.board_id = active_record.board_id;
        g_board_target.board_revision = active_record.board_revision;
        g_board_target.flash_layout_id = active_record.layout_id;
    }
    else
    {
        g_board_target.board_id = 0U;
        g_board_target.board_revision = 0U;
        g_board_target.flash_layout_id = 0U;
    }
}

bool boot_board_configured(void)
{
    return provisioned;
}

const boot_board_record_t *boot_board_active(void)
{
    return provisioned ? &active_record : 0;
}
