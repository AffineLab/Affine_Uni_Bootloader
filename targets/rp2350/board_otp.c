#include "boot_board_record.h"
#include "pico/bootrom.h"

bool boot_board_read_otp(boot_board_record_t *record)
{
    /* bootrom.h documents IS_ECC (bit 17) and IS_WRITE (bit 16).
       Leaving IS_WRITE clear selects a read, including on blank rows. */
    const otp_cmd_t command = { .flags = (UINT32_C(1) << 17U) | AFFINE_RP2350_BOARD_OTP_ROW };
    return rom_func_otp_access((uint8_t *)record, sizeof(*record), command) == BOOTROM_OK;
}
