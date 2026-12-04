#ifndef AFFINE_CH32_SYSTEM_F8_H
#define AFFINE_CH32_SYSTEM_F8_H

/* CH32V203F8U6 (Monica V2) only: SWD release, HSI trim, USB serial number. */
void boot_ch32_f8_swd_off(void);
void boot_ch32_f8_poll(void);
void boot_ch32_usb_serial_init(void);

#endif
