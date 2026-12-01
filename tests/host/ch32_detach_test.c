#include <assert.h>
#include <stdio.h>
#include "ch32v20x.h"
#include "ch32v20x_usb.h"
#include "usb_hw.h"

EXTEN_Type host_exten;
USBFSD_Type host_usbfs;
static uint32_t delay_calls;

void Delay_Ms(uint32_t ms)
{
    assert(ms == 50U);
    assert((host_exten.EXTEN_CTR & EXTEN_USBD_PU_EN) == 0U);
#if defined(AFFINE_CH32_F8)
    /* CH32V203F8U6 has no USBFS block: its register is never touched. */
    assert(host_usbfs.BASE_CTRL == (USBFS_UC_DEV_PU_EN | 0x01U));
#else
    assert((host_usbfs.BASE_CTRL & USBFS_UC_DEV_PU_EN) == 0U);
#endif
    ++delay_calls;
}

int main(void)
{
    /* Exercise the exact function called by both USB hardware deinitializers. */
    host_exten.EXTEN_CTR = EXTEN_USBD_PU_EN | 0x80U;
    host_usbfs.BASE_CTRL = USBFS_UC_DEV_PU_EN | 0x01U;
    boot_ch32_hw_detach();
    assert(delay_calls == 1U);
    assert(host_exten.EXTEN_CTR == 0x80U);
#if defined(AFFINE_CH32_F8)
    assert(host_usbfs.BASE_CTRL == (USBFS_UC_DEV_PU_EN | 0x01U));
    puts("ALL PASS: F8U6 USBD pull-up off before the 50 ms detach interval, no USBFS access");
#else
    assert(host_usbfs.BASE_CTRL == 0x01U);
    puts("ALL PASS: both CH32 pull-ups off before the 50 ms detach interval");
#endif
    return 0;
}
