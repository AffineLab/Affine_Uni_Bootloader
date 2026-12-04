#include "main.h"
#include "targets/common/stm32_usb_pma.h"
#include "usb.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

const uint32_t fake_uid[3] = {1, 2, 3};
PCD_HandleTypeDef hpcd_USB_FS;
static uint32_t millis = UINT32_MAX - 20U, fed;
static bool pullup;

static endpoint_t *registers(PCD_HandleTypeDef *usb, uint8_t ep)
{
    return ((ep & 0x80U) != 0 ? usb->IN_ep : usb->OUT_ep) + (ep & 7U);
}

uint32_t HAL_GetTick(void) { return millis; }
void boot_platform_watchdog_kick(void) { ++fed; ++millis; }
int HAL_PCD_Start(PCD_HandleTypeDef *usb) { assert(usb == &hpcd_USB_FS); pullup = true; return HAL_OK; }
int HAL_PCD_DevDisconnect(PCD_HandleTypeDef *usb) { assert(usb == &hpcd_USB_FS); pullup = false; return HAL_OK; }
int HAL_PCDEx_PMAConfig(PCD_HandleTypeDef *usb, uint8_t ep, uint8_t mode, uint16_t address)
{
    assert(mode == PCD_SNG_BUF);
    registers(usb, ep)->pma = address;
    return HAL_OK;
}
int HAL_PCD_EP_Transmit(PCD_HandleTypeDef *usb, uint8_t ep, uint8_t *bytes, uint16_t length)
{
    assert(usb == &hpcd_USB_FS && ep == 0x80 && bytes == NULL && length == 0);
    return HAL_OK;
}
int HAL_PCD_EP_Receive(PCD_HandleTypeDef *usb, uint8_t ep, uint8_t *bytes, uint16_t length)
{
    assert(usb == &hpcd_USB_FS && ep == 1 && bytes != NULL && length == 64);
    return HAL_OK;
}
int HAL_PCD_EP_Open(PCD_HandleTypeDef *usb, uint8_t ep, uint16_t size, uint8_t type)
{
    assert(size == ((ep == 0x82) ? 8 : 64));
    registers(usb, ep)->type = type;
    return HAL_OK;
}
int HAL_PCD_EP_Close(PCD_HandleTypeDef *usb, uint8_t ep) { registers(usb, ep)->type = 0; return HAL_OK; }
int HAL_PCD_SetAddress(PCD_HandleTypeDef *usb, uint8_t address) { (void)usb; (void)address; return HAL_OK; }
int HAL_PCD_EP_SetStall(PCD_HandleTypeDef *usb, uint8_t ep) { registers(usb, ep)->is_stall = 1; return HAL_OK; }
int HAL_PCD_EP_ClrStall(PCD_HandleTypeDef *usb, uint8_t ep) { registers(usb, ep)->is_stall = 0; return HAL_OK; }
uint32_t HAL_PCD_EP_GetRxCount(PCD_HandleTypeDef *usb, uint8_t ep) { (void)usb; (void)ep; return 0; }
void boot_stm32f072_receive_isr(uint32_t channel, const uint8_t *bytes, uint32_t length)
{ (void)channel; (void)bytes; (void)length; }
void boot_stm32f072_usb_diag_note_rx(uint16_t length) { (void)length; }
void boot_stm32f072_usb_diag_note_tx_complete(uint16_t length) { (void)length; }

int main(void)
{
    PCD_HandleTypeDef *usb = &hpcd_USB_FS;
    MX_USB_DEVICE_Init();
    assert(pullup && usb->OUT_ep[0].pma == 0x40 && usb->IN_ep[0].pma == 0x80 &&
           usb->IN_ep[1].pma == 0xc0 && usb->OUT_ep[1].pma == 0x100 && usb->IN_ep[2].pma == 0x140);
    HAL_PCD_ResetCallback(usb);
    const uint8_t configured[8] = {0, 9, 1};
    memcpy(usb->Setup, configured, sizeof(configured));
    HAL_PCD_SetupStageCallback(usb);
    assert(usb->IN_ep[1].type == 2 && usb->OUT_ep[1].type == 2 && usb->IN_ep[2].type == 3);
    boot_stm32_usb_disconnect();
    assert(!pullup && fed == 50 && millis == 29);
    boot_stm32_usb_disconnect();
    assert(fed == 50);
    puts("ALL PASS");
    return 0;
}
