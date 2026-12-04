#include "boot_target_ids.h"
#include "main.h"
#include "usb.h"
#include "boot_platform.h"
#include "stm32_usb_pma.h"

/* Retain the Cube PMA register layer. H5 and F0/G4 have different PMA
   access widths and endpoint register layouts. */
#if defined(STM32H503xx)
#define PCD hpcd_USB_DRD_FS
#define PID BOOT_USB_PID_FOR(STM32H503)
#define USB_RX boot_stm32h503_usb_receive_isr
#define NOTE_RX boot_stm32h503_usb_diag_note_rx
#define NOTE_TX boot_stm32h503_usb_diag_note_tx_complete
#elif defined(STM32G431xx)
#define PCD hpcd_USB_FS
#define PID BOOT_USB_PID_FOR(STM32G431)
#define USB_RX boot_stm32g431_usb_receive_isr
#define NOTE_RX boot_stm32g431_usb_diag_note_rx
#define NOTE_TX boot_stm32g431_usb_diag_note_tx_complete
#else
#define PCD hpcd_USB_FS
#define PID BOOT_USB_PID_FOR(STM32F072)
#define NOTE_RX boot_stm32f072_usb_diag_note_rx
#define NOTE_TX boot_stm32f072_usb_diag_note_tx_complete
#endif

static bool connected;

void MX_USB_DEVICE_Init(void)
{
    /* The first 64 PMA bytes hold the endpoint buffer descriptors. */
    HAL_PCDEx_PMAConfig(&PCD, 0x00U, PCD_SNG_BUF, 0x40U);
    HAL_PCDEx_PMAConfig(&PCD, 0x80U, PCD_SNG_BUF, 0x80U);
    HAL_PCDEx_PMAConfig(&PCD, STM32_USB_DATA_IN, PCD_SNG_BUF, 0xC0U);
    HAL_PCDEx_PMAConfig(&PCD, STM32_USB_DATA_OUT, PCD_SNG_BUF, 0x100U);
    HAL_PCDEx_PMAConfig(&PCD, STM32_USB_NOTIFICATION, PCD_SNG_BUF, 0x140U);
    connected = HAL_PCD_Start(&PCD) == HAL_OK;
}

void boot_stm32_usb_disconnect(void)
{
    if (connected)
    {
        connected = false;
        (void)HAL_PCD_DevDisconnect(&PCD);
        const uint32_t start = HAL_GetTick();
        while (HAL_GetTick() - start < 50U)
        {
            boot_platform_watchdog_kick();
        }
    }
}

bool stm32_pma_send(uint8_t endpoint, const uint8_t *bytes, uint16_t length)
{
    return HAL_PCD_EP_Transmit(&PCD, endpoint, (uint8_t *)bytes, length) == HAL_OK;
}

void stm32_pma_receive(uint8_t endpoint, uint8_t *bytes, uint16_t length)
{
    (void)HAL_PCD_EP_Receive(&PCD, endpoint, bytes, length);
}

void stm32_pma_configure(bool configured)
{
    if (configured)
    {
        (void)HAL_PCD_EP_Open(&PCD, STM32_USB_DATA_IN, STM32_USB_PACKET, 2U);
        (void)HAL_PCD_EP_Open(&PCD, STM32_USB_DATA_OUT, STM32_USB_PACKET, 2U);
        (void)HAL_PCD_EP_Open(&PCD, STM32_USB_NOTIFICATION, 8U, 3U);
    }
    else
    {
        (void)HAL_PCD_EP_Close(&PCD, STM32_USB_DATA_IN);
        (void)HAL_PCD_EP_Close(&PCD, STM32_USB_DATA_OUT);
        (void)HAL_PCD_EP_Close(&PCD, STM32_USB_NOTIFICATION);
    }
}

void stm32_pma_address(uint8_t address)
{
    /* HAL applies a nonzero address upon completion of the EP0 status IN. */
    (void)HAL_PCD_SetAddress(&PCD, address);
}

bool stm32_pma_halted(uint8_t endpoint)
{
    return ((endpoint & 0x80U) ? PCD.IN_ep : PCD.OUT_ep)[endpoint & 0x7FU].is_stall != 0U;
}

void stm32_pma_halt(uint8_t endpoint, bool halt)
{
    if (halt)
    {
        (void)HAL_PCD_EP_SetStall(&PCD, endpoint);
    }
    else
    {
        (void)HAL_PCD_EP_ClrStall(&PCD, endpoint);
    }
}

void stm32_pma_deliver(const uint8_t *bytes, uint16_t length)
{
    NOTE_RX(length);
#if defined(STM32F072xB)
    boot_stm32f072_receive_isr(BOOT_RX_CHANNEL_USB, bytes, length);
#else
    USB_RX(bytes, length);
#endif
}

void stm32_pma_transmitted(uint16_t length)
{
    NOTE_TX(length);
}

void HAL_PCD_ResetCallback(PCD_HandleTypeDef *pcd)
{
    const volatile uint32_t *uid = (const volatile uint32_t *)UID_BASE;
    (void)HAL_PCD_EP_Open(pcd, 0x00U, STM32_USB_PACKET, 0U);
    (void)HAL_PCD_EP_Open(pcd, 0x80U, STM32_USB_PACKET, 0U);
    stm32_usb_reset(PID, uid[0] + uid[2], uid[1]);
}

void HAL_PCD_SetupStageCallback(PCD_HandleTypeDef *pcd)
{
    stm32_usb_setup((const uint8_t *)pcd->Setup);
}

void HAL_PCD_DataInStageCallback(PCD_HandleTypeDef *pcd, uint8_t endpoint)
{
    (void)pcd;
    stm32_usb_in(endpoint);
}

void HAL_PCD_DataOutStageCallback(PCD_HandleTypeDef *pcd, uint8_t endpoint)
{
    stm32_usb_out(endpoint, (uint16_t)HAL_PCD_EP_GetRxCount(pcd, endpoint));
}
