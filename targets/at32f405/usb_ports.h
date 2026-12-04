#ifndef AFFINE_AT32_USB_PORTS_H
#define AFFINE_AT32_USB_PORTS_H

#include <stdbool.h>
#include <stdint.h>

enum { AT32_USB_FS1 = 1U, AT32_USB_HS = 2U };

/* Zero is an absent or rejected board record. The common PLLU clock can
   serve both cores when the supported 12 MHz HEXT source is ready. */
static inline uint8_t boot_at32_usb_ports(uint8_t peripheral, bool hext_ready)
{
    if (peripheral == AT32_USB_FS1) return AT32_USB_FS1;
    if (peripheral == AT32_USB_HS && hext_ready) return AT32_USB_HS;
    return hext_ready ? AT32_USB_FS1 | AT32_USB_HS : AT32_USB_FS1;
}

#endif
