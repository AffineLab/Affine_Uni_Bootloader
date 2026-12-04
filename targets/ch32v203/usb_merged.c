#include "boot_board_record.h"
#include "usb_hw.h"

void boot_ch32_usbd_init(void);
void boot_ch32_usbd_deinit(void);
bool boot_ch32_usbd_ready(void);
bool boot_ch32_usbd_send(const uint8_t *, uint16_t);
void boot_ch32_usbd_rx_arm(void);
void boot_ch32_usbfs_init(void);
void boot_ch32_usbfs_deinit(void);
bool boot_ch32_usbfs_ready(void);
bool boot_ch32_usbfs_send(const uint8_t *, uint16_t);
void boot_ch32_usbfs_rx_arm(void);

static bool usbfs;

void boot_ch32_hw_init(void)
{
    const boot_board_record_t *board = boot_board_active();
    usbfs = board && board->usb_peripheral == 2U;
    if (usbfs) boot_ch32_usbfs_init();
    else boot_ch32_usbd_init();
}

void boot_ch32_hw_deinit(void)
{
    if (usbfs) boot_ch32_usbfs_deinit();
    else boot_ch32_usbd_deinit();
}

bool boot_ch32_hw_ready(void)
{
    return usbfs ? boot_ch32_usbfs_ready() : boot_ch32_usbd_ready();
}

bool boot_ch32_hw_send(const uint8_t *bytes, uint16_t length)
{
    return usbfs ? boot_ch32_usbfs_send(bytes, length) : boot_ch32_usbd_send(bytes, length);
}

void boot_ch32_hw_rx_arm(void)
{
    if (usbfs) boot_ch32_usbfs_rx_arm();
    else boot_ch32_usbd_rx_arm();
}
