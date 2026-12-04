#ifndef AFFINE_BOOT_BOARD_RECORD_H
#define AFFINE_BOOT_BOARD_RECORD_H

#include <stdbool.h>
#include <stdint.h>
#include "boot_image.h"
#include "boot_target_ids.h"

#define BOOT_BOARD_RECORD_MAGIC 0x31445242UL /* BRD1 */
#define BOOT_BOARD_RECORD_FORMAT 1U
#define BOOT_BOARD_RECORD_SIZE 64U
#define BOOT_BOARD_ANY UINT32_MAX
#define BOOT_BOARD_RECORD_CAP (UINT32_C(1) << 30U)
#define BOOT_BOARD_UNPROVISIONED_CAP (UINT32_C(1) << 31U)
#define BOOT_BOARD_GPIO_NONE UINT16_MAX
#define BOOT_BOARD_F072_REQUEST_PB1 1U

enum { BOOT_BOARD_USB = 1, BOOT_BOARD_UART = 2, BOOT_BOARD_DUAL = 3 };

typedef struct
{
    uint32_t magic;
    uint16_t format, length;
    uint32_t board_id, board_revision, layout_id;
    uint8_t transport, usb_peripheral, uart_pins, clock;
    uint16_t request_gpio;
    uint8_t reserved[34];
    uint32_t crc32;
} boot_board_record_t;

_Static_assert(sizeof(boot_board_record_t) == BOOT_BOARD_RECORD_SIZE, "board record ABI");

/* configured_peripheral is zero for a single controller or a unified build. */
bool boot_board_apply(const boot_board_record_t *record, uint8_t configured_peripheral,
                      boot_target_config_t *config);
/* Returns the compiled slot size, or zero if any record field is invalid. */
uint32_t boot_board_slot(const boot_board_record_t *record, uint32_t target, uint8_t peripheral);
static inline bool boot_board_layout_enabled(uint32_t target, uint32_t layout, bool keychip_enabled)
{
    return target != BOOT_TARGET_ID_STM32H503 || layout != BOOT_LAYOUT_ID_H503_KEYCHIP || keychip_enabled;
}
bool boot_board_migrate(uint32_t target, uint32_t board, uint32_t layout,
                       uint8_t variant, boot_board_record_t *out);
void boot_board_seal(boot_board_record_t *record);
bool boot_board_read_otp(boot_board_record_t *record);

#if defined(AFFINE_PER_CHIP_BOARD)
void boot_board_init(void);
bool boot_board_configured(void);
const boot_board_record_t *boot_board_active(void);
extern boot_target_config_t g_board_target;
#endif

#endif
