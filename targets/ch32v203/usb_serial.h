#ifndef AFFINE_CH32_USB_SERIAL_H
#define AFFINE_CH32_USB_SERIAL_H

#include <stdint.h>

/*
 * USB serial number of the Monica V2 bootloader. The host matches the
 * bootloader's port to the reader by serial number, so it must equal the
 * application's, which uses the STM32F072 Monica scheme
 * (targets/stm32f072/usbd_desc.c, Get_SerialNum and IntToUnicode): the 96-bit
 * unique ID as three little-endian words, eight upper-case hex digits of
 * word0 + word2, then the top four hex digits of word1, most significant
 * nibble first; a 26-byte string descriptor (12 UTF-16 characters). A zero sum
 * leaves the twelve characters U+0000, as the F072's zeroed buffer does.
 */
#define BOOT_CH32_UID_ADDRESS 0x1FFFF7E8UL /* ESIG UNIID1..3 */
#define BOOT_CH32_USB_SERIAL_SIZE 26U

static inline void boot_ch32_usb_serial_hex(uint32_t value, uint8_t *out, uint32_t digits)
{
    for (uint32_t i = 0U; i < digits; ++i)
    {
        const uint32_t nibble = value >> 28;
        out[2U * i] = (uint8_t)(nibble < 10U ? nibble + '0' : nibble - 10U + 'A');
        out[2U * i + 1U] = 0U;
        value <<= 4;
    }
}

static inline void boot_ch32_usb_serial(uint32_t uid0, uint32_t uid1, uint32_t uid2,
                                        uint8_t out[BOOT_CH32_USB_SERIAL_SIZE])
{
    const uint32_t first = uid0 + uid2;
    out[0] = (uint8_t)BOOT_CH32_USB_SERIAL_SIZE;
    out[1] = 3U;
    for (uint32_t i = 2U; i < BOOT_CH32_USB_SERIAL_SIZE; ++i)
    {
        out[i] = 0U;
    }
    if (first != 0U)
    {
        boot_ch32_usb_serial_hex(first, &out[2], 8U);
        boot_ch32_usb_serial_hex(uid1, &out[18], 4U);
    }
}

#endif
