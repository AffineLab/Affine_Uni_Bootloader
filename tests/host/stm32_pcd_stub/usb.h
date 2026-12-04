#ifndef TEST_STM32_PCD_USB_H
#define TEST_STM32_PCD_USB_H

#include "main.h"

#define BOOT_RX_CHANNEL_USB 0
extern PCD_HandleTypeDef hpcd_USB_FS;
void boot_stm32f072_receive_isr(uint32_t channel, const uint8_t *bytes, uint32_t length);
void boot_stm32f072_usb_diag_note_rx(uint16_t length);
void boot_stm32f072_usb_diag_note_tx_complete(uint16_t length);

#endif
