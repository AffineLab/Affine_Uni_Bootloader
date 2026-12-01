#include "ch32v20x.h"
#include "ch32v20x_usb.h"
#include "debug.h"
#include "usb_hw.h"

/* SDK IAP_2_APP holds both pull-ups off for 50 ms before resetting clocks. */
void boot_ch32_hw_detach(void)
{
    EXTEN->EXTEN_CTR &= ~EXTEN_USBD_PU_EN;
#if !defined(AFFINE_CH32_F8)
    USBFSD->BASE_CTRL &= ~USBFS_UC_DEV_PU_EN;
#endif /* F8U6: USBD only, no USBFS block to touch */
    Delay_Ms(50U);
}
