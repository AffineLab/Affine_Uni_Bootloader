#include "boot_board_record.h"

#include <stddef.h>
#include <string.h>

#include "boot_protocol.h"
#include "boot_target_ids.h"

typedef struct
{
    uint32_t target, layout, app_size;
} board_layout_t;

static const board_layout_t layouts[] = {
    {BOOT_TARGET_ID_STM32F072, BOOT_LAYOUT_ID_F072_A, 0x19800},
    {BOOT_TARGET_ID_STM32G431, BOOT_LAYOUT_ID_G431_A, 0x17000},
    {BOOT_TARGET_ID_STM32H503, BOOT_LAYOUT_ID_H503_A, 0x16000},
    {BOOT_TARGET_ID_STM32H503, BOOT_LAYOUT_ID_H503_KEYCHIP, 0xa000},
    {BOOT_TARGET_ID_AT32F405, BOOT_LAYOUT_ID_A405_A, 0x39000},
    {BOOT_TARGET_ID_CH32V203, BOOT_LAYOUT_ID_C203_A, 0x8000},
    {BOOT_TARGET_ID_CH32V203, BOOT_LAYOUT_ID_C203_F8, 0x2f000},
    {BOOT_TARGET_ID_RP2350, BOOT_LAYOUT_ID_R235_A, 0x1f6000},
};

static bool options_valid(const boot_board_record_t *record, uint32_t target, uint8_t peripheral)
{
    if (target == BOOT_TARGET_ID_STM32F072)
    {
        return record->transport >= BOOT_BOARD_USB && record->transport <= BOOT_BOARD_DUAL &&
               (record->request_gpio == BOOT_BOARD_GPIO_NONE || record->request_gpio == BOOT_BOARD_F072_REQUEST_PB1) &&
               record->usb_peripheral == 0U && record->clock == 0U &&
               record->uart_pins == (record->transport == BOOT_BOARD_USB ? 0U : 1U);
    }
    if (record->transport != BOOT_BOARD_USB || record->uart_pins != 0U || record->request_gpio != BOOT_BOARD_GPIO_NONE)
    {
        return false;
    }
    if (target == BOOT_TARGET_ID_AT32F405 || target == BOOT_TARGET_ID_CH32V203)
    {
        if ((record->usb_peripheral != 1U && record->usb_peripheral != 2U) ||
            (peripheral != 0U && peripheral != record->usb_peripheral))
        {
            return false;
        }
        /* AT32 HS uses HEXT 12 MHz. CH32 index 1 is the existing 8 MHz HSE. */
        if (record->layout_id == BOOT_LAYOUT_ID_C203_F8)
            return record->usb_peripheral == 1U && record->clock == 2U;
        return record->clock == (target == BOOT_TARGET_ID_CH32V203 ? 1U : record->usb_peripheral - 1U);
    }
    return record->usb_peripheral == 0U && record->clock == 0U;
}

void boot_board_seal(boot_board_record_t *record)
{
    record->crc32 = boot_crc32_update(0U, record, offsetof(boot_board_record_t, crc32));
}

uint32_t boot_board_slot(const boot_board_record_t *record, uint32_t target, uint8_t peripheral)
{
    if (record->magic != BOOT_BOARD_RECORD_MAGIC || record->format != BOOT_BOARD_RECORD_FORMAT ||
        record->length != sizeof(*record) || !boot_board_number_valid(target, record->board_id) ||
        record->board_revision == 0U ||
        boot_crc32_update(0U, record, offsetof(boot_board_record_t, crc32)) != record->crc32 ||
        !options_valid(record, target, peripheral))
    {
        return 0U;
    }
    for (size_t i = 0; i < sizeof(record->reserved); ++i)
    {
        if (record->reserved[i] != UINT8_MAX)
        {
            return 0U;
        }
    }
    for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); ++i)
    {
        if (layouts[i].target == target && layouts[i].layout == record->layout_id)
        {
            return layouts[i].app_size;
        }
    }
    return 0U;
}

bool boot_board_apply(const boot_board_record_t *record, uint8_t peripheral, boot_target_config_t *config)
{
    const uint32_t size = boot_board_slot(record, config->target_id, peripheral);
    if (size == 0U)
    {
        return false;
    }
    /* These layouts differ only in slot length. The chip template supplies all bases. */
    config->app_size = size;
    config->flash_layout_id = record->layout_id;
    config->board_id = record->board_id;
    config->board_revision = record->board_revision;
    return true;
}

bool boot_board_migrate(uint32_t target, uint32_t board, uint32_t layout,
                       uint8_t variant, boot_board_record_t *out)
{
    static const struct { uint32_t target, board, layout; uint8_t last_variant; } known[] = {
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
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
    {
        if (known[i].target != target || known[i].board != board || known[i].layout != layout ||
            variant == 0U || variant > known[i].last_variant)
        {
            continue;
        }
        *out = (boot_board_record_t){
            .magic = BOOT_BOARD_RECORD_MAGIC, .format = BOOT_BOARD_RECORD_FORMAT,
            .length = sizeof(*out), .board_id = board, .board_revision = 1U, .layout_id = layout,
            .transport = BOOT_BOARD_USB, .request_gpio = BOOT_BOARD_GPIO_NONE,
        };
        memset(out->reserved, UINT8_MAX, sizeof(out->reserved));
        if (target == BOOT_TARGET_ID_STM32F072)
        {
            out->transport = variant;
            out->uart_pins = variant == BOOT_BOARD_USB ? 0U : 1U;
        }
        if (target == BOOT_TARGET_ID_AT32F405 || target == BOOT_TARGET_ID_CH32V203)
        {
            out->usb_peripheral = variant;
            out->clock = target == BOOT_TARGET_ID_AT32F405 ? variant - 1U : layout == BOOT_LAYOUT_ID_C203_F8 ? 2U : 1U;
        }
        boot_board_seal(out);
        return true;
    }
    return false;
}
