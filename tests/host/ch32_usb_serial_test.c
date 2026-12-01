/*
 * The Monica V2 bootloader's USB serial number (targets/ch32v203/usb_serial.h)
 * against the STM32F072 Monica bootloader's own Get_SerialNum/IntToUnicode,
 * which tests/host/run.py copies verbatim out of targets/stm32f072/usbd_desc.c
 * (and its DEVICE_ID / USB_SIZ_STRING_SERIAL macros out of usbd_desc.h) into a
 * generated source with the UID pointed at host memory. The host matches a
 * reader to its bootloader by this string, so the two must agree everywhere.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "targets/ch32v203/usb_serial.h"

_Alignas(4) uint8_t host_uid[12];
extern uint8_t USBD_StringSerial[];
void f072_get_serial(void);
uint32_t f072_serial_size(void);

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void compare(const uint8_t uid[12])
{
    uint8_t ours[BOOT_CH32_USB_SERIAL_SIZE];
    memcpy(host_uid, uid, sizeof(host_uid));
    /* A fresh F072 boot: zeroed buffer behind the two header bytes. */
    memset(USBD_StringSerial + 2, 0, f072_serial_size() - 2U);
    f072_get_serial();
    /* The bootloader reads the three UID words; the app reads 12 bytes. Same on RISC-V LE. */
    boot_ch32_usb_serial(le32(uid), le32(uid + 4), le32(uid + 8), ours);
    assert(f072_serial_size() == sizeof(ours));
    assert(memcmp(ours, USBD_StringSerial, sizeof(ours)) == 0);
}

static void expect(const uint8_t uid[12], const char *text)
{
    uint8_t ours[BOOT_CH32_USB_SERIAL_SIZE];
    compare(uid);
    boot_ch32_usb_serial(le32(uid), le32(uid + 4), le32(uid + 8), ours);
    assert(ours[0] == 26U && ours[1] == 3U && strlen(text) == 12U);
    for (unsigned i = 0U; i < 12U; ++i)
    {
        assert(ours[2U + 2U * i] == (uint8_t)text[i] && ours[3U + 2U * i] == 0U);
    }
}

int main(void)
{
    uint8_t uid[12];
    for (unsigned i = 0U; i < 12U; ++i)
    {
        uid[i] = (uint8_t)i;
    }
    /* 0x03020100 + 0x0B0A0908, then the top half of 0x07060504. */
    expect(uid, "0E0C0A080706");
    /* word0 + word2 carries out of 32 bits. */
    const uint8_t carry[12] = {0xFF, 0xFF, 0xFF, 0xFF, 0xAB, 0xCD, 0xEF, 0x12, 0x02, 0, 0, 0};
    expect(carry, "0000000112EF");
    /* Upper-case A-F. */
    const uint8_t letters[12] = {0xEF, 0xCD, 0xAB, 0x00, 0x00, 0x00, 0xFE, 0xDC, 0x00, 0, 0, 0};
    expect(letters, "00ABCDEFDCFE");
    /* A zero sum leaves twelve U+0000, on both. */
    const uint8_t zero_sum[12] = {0x01, 0, 0, 0, 0x55, 0x55, 0x55, 0x55, 0xFF, 0xFF, 0xFF, 0xFF};
    compare(zero_sum);
    uint8_t ours[BOOT_CH32_USB_SERIAL_SIZE];
    boot_ch32_usb_serial(1U, 0x55555555U, 0xFFFFFFFFU, ours);
    for (unsigned i = 2U; i < sizeof(ours); ++i)
    {
        assert(ours[i] == 0U);
    }
    memset(uid, 0, sizeof(uid));
    compare(uid);
    memset(uid, 0xFF, sizeof(uid));
    compare(uid);
    unsigned seed = 7U;
    for (unsigned n = 0U; n < 100000U; ++n)
    {
        for (unsigned i = 0U; i < 12U; ++i)
        {
            seed = seed * 1103515245U + 12345U;
            uid[i] = (uint8_t)(seed >> 16);
        }
        compare(uid);
    }
    puts("ALL PASS: CH32 USB serial equals the STM32F072 Get_SerialNum string (vectors, carry, zero sum, 100000 random UIDs)");
    return 0;
}
