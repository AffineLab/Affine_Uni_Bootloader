#ifndef AFFINE_STM32_USB_PMA_H
#define AFFINE_STM32_USB_PMA_H

#include <stdbool.h>
#include <stdint.h>

#define STM32_USB_PACKET 64U
#define STM32_USB_DATA_IN 0x81U
#define STM32_USB_DATA_OUT 0x01U
#define STM32_USB_NOTIFICATION 0x82U

void stm32_usb_reset(uint16_t pid, uint32_t serial_high, uint32_t serial_low);
void stm32_usb_setup(const uint8_t setup[8]);
void stm32_usb_in(uint8_t endpoint);
void stm32_usb_out(uint8_t endpoint, uint16_t length);

bool stm32_pma_send(uint8_t endpoint, const uint8_t *bytes, uint16_t length);
void stm32_pma_receive(uint8_t endpoint, uint8_t *bytes, uint16_t length);
void stm32_pma_configure(bool configured);
void stm32_pma_address(uint8_t address);
bool stm32_pma_halted(uint8_t endpoint);
void stm32_pma_halt(uint8_t endpoint, bool halt);
void stm32_pma_deliver(const uint8_t *bytes, uint16_t length);
void stm32_pma_transmitted(uint16_t length);

void MX_USB_DEVICE_Init(void);
void boot_stm32_usb_disconnect(void);
uint8_t CDC_Transmit(uint8_t channel, uint8_t *buffer, uint16_t length);
uint8_t CDC_IsBusy(uint8_t channel);

#endif
