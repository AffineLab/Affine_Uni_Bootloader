#include "usb.h"
#include <string.h>
#include "cdc_class.h"
#include "targets/common/boot_target_common.h"

typedef struct
{
    boot_target_usb_transport_t transport;
    /* The SDK FIFO writer reads rounded-up 32-bit words. */
    _Alignas(4) uint8_t tx_frame[sizeof(boot_frame_header_t) + BOOT_FRAME_MAX_PAYLOAD];
    _Alignas(4) uint8_t rx[USBD_HS_CDC_MAXPACKET_SIZE];
    _Alignas(4) uint8_t control[USB_MAX_EP0_SIZE];
    uint32_t alt_setting;
    volatile uint32_t rx_length;
    volatile bool rx_ready;
    volatile bool tx_busy;
    bool tx_zlp;
    uint16_t tx_length;
    bool set_line_coding;
} cdc_port_t;

otg_core_type g_boot_usb;
static cdc_port_t primary;
#if defined(AFFINE_PER_CHIP_BOARD)
otg_core_type g_recovery_usb;
static cdc_port_t recovery;
static bootloader_t recovery_bootloader;
static cdc_port_t *active = &primary;

void boot_at32_usb_prepare_recovery(void) { bootloader_init(&recovery_bootloader); }
#else
#define active (&primary)
#endif

static cdc_port_t *cdc_port(const usbd_core_type *dev)
{
#if defined(AFFINE_PER_CHIP_BOARD)
    return dev == &g_recovery_usb.dev ? &recovery : &primary;
#else
    (void)dev;
    return &primary;
#endif
}

static usbd_core_type *device_of(const cdc_port_t *port)
{
#if defined(AFFINE_PER_CHIP_BOARD)
    if (port == &recovery) return &g_recovery_usb.dev;
#else
    (void)port;
#endif
    return &g_boot_usb.dev;
}

static uint16_t packet_size(const usbd_core_type *dev)
{
    return dev->speed == USB_HIGH_SPEED ? USBD_HS_CDC_MAXPACKET_SIZE : USBD_FS_CDC_MAXPACKET_SIZE;
}

static usb_sts_type class_init(void *context)
{
    usbd_core_type *dev = context;
    cdc_port_t *port = cdc_port(dev);
    port->rx_ready = false;
    port->tx_busy = false;
    port->set_line_coding = false;
    port->alt_setting = 0U;
    const uint8_t default_line[] = {0x00, 0xC2, 0x01, 0, 0, 0, 8};
    memcpy(port->control, default_line, sizeof(default_line));
    usbd_ept_open(dev, USBD_CDC_BULK_IN_EPT, EPT_BULK_TYPE, packet_size(dev));
    usbd_ept_open(dev, USBD_CDC_BULK_OUT_EPT, EPT_BULK_TYPE, packet_size(dev));
    usbd_ept_open(dev, USBD_CDC_INT_EPT, EPT_INT_TYPE, USBD_CDC_CMD_MAXPACKET_SIZE);
    usbd_ept_recv(dev, USBD_CDC_BULK_OUT_EPT, port->rx, packet_size(dev));
    return USB_OK;
}

static usb_sts_type class_clear(void *context)
{
    usbd_core_type *dev = context;
    cdc_port_t *port = cdc_port(dev);
    port->rx_ready = false;
    port->tx_busy = false;
    port->set_line_coding = false;
    usbd_ept_close(dev, USBD_CDC_BULK_IN_EPT);
    usbd_ept_close(dev, USBD_CDC_BULK_OUT_EPT);
    usbd_ept_close(dev, USBD_CDC_INT_EPT);
    return USB_OK;
}

static usb_sts_type class_setup(void *context, usb_setup_type *setup)
{
    usbd_core_type *dev = context;
    cdc_port_t *port = cdc_port(dev);
    port->set_line_coding = false;
    /* Bound control transfers before handing a buffer to the SDK. */
    if (setup->wIndex == 0U && setup->wValue == 0U && setup->wLength == 7U)
    {
        if (setup->bmRequestType == 0x21U && setup->bRequest == SET_LINE_CODING)
        {
            port->set_line_coding = true;
            usbd_ctrl_recv(dev, port->control, 7U);
            return USB_OK;
        }
        if (setup->bmRequestType == 0xA1U && setup->bRequest == GET_LINE_CODING)
        {
            usbd_ctrl_send(dev, port->control, 7U);
            return USB_OK;
        }
    }
    if (setup->bmRequestType == 0x21U && setup->wIndex == 0U && setup->wLength == 0U &&
        (setup->bRequest == 0x22U /* SET_CONTROL_LINE_STATE */ || setup->bRequest == 0x23U /* SEND_BREAK */))
    {
        return USB_OK;
    }
    if (setup->wIndex <= 1U && setup->wValue == 0U)
    {
        if (setup->bmRequestType == 0x81U && setup->bRequest == USB_STD_REQ_GET_INTERFACE && setup->wLength == 1U)
        {
            usbd_ctrl_send(dev, (uint8_t *)&port->alt_setting, 1U);
            return USB_OK;
        }
        if (setup->bmRequestType == 0x01U && setup->bRequest == USB_STD_REQ_SET_INTERFACE && setup->wLength == 0U)
        {
            return USB_OK;
        }
    }
    /* The SDK handles the endpoint halt bit and data toggle itself. */
    if (setup->bmRequestType == 0x02U && setup->bRequest == USB_STD_REQ_CLEAR_FEATURE &&
        setup->wValue == USB_FEATURE_EPT_HALT && setup->wLength == 0U &&
        (setup->wIndex == USBD_CDC_BULK_IN_EPT || setup->wIndex == USBD_CDC_BULK_OUT_EPT ||
         setup->wIndex == USBD_CDC_INT_EPT))
    {
        return USB_OK;
    }
    usbd_ctrl_unsupport(dev);
    return USB_FAIL;
}

static usb_sts_type control_received(void *context)
{
    usbd_core_type *dev = context;
    cdc_port_t *port = cdc_port(dev);
    if (!port->set_line_coding || usbd_get_recv_len(dev, 0U) != 7U)
    {
        usbd_ctrl_unsupport(dev);
    }
    port->set_line_coding = false;
    return USB_OK;
}

static usb_sts_type data_sent(void *context, uint8_t endpoint)
{
    usbd_core_type *dev = context;
    cdc_port_t *port = cdc_port(dev);
    if (endpoint == (USBD_CDC_BULK_IN_EPT & 0x7FU))
    {
        if (port->tx_zlp)
        {
            /* End a transfer whose length is a multiple of wMaxPacketSize. */
            port->tx_zlp = false;
            usbd_ept_send(dev, USBD_CDC_BULK_IN_EPT, port->rx, 0U);
        }
        else
        {
            boot_target_usb_transport_note_tx_complete(&port->transport, port->tx_length, boot_platform_millis());
            port->tx_busy = false;
        }
    }
    return USB_OK;
}

static usb_sts_type data_received(void *context, uint8_t endpoint)
{
    usbd_core_type *dev = context;
    cdc_port_t *port = cdc_port(dev);
    if (endpoint == USBD_CDC_BULK_OUT_EPT)
    {
        port->rx_length = usbd_get_recv_len(dev, endpoint);
        boot_target_usb_transport_note_rx(&port->transport, port->rx_length, boot_platform_millis());
        port->rx_ready = true;
        /* Leave OUT NAKed until the main loop has copied this packet. */
    }
    return USB_OK;
}

static usb_sts_type class_event(void *context, usbd_event_type event)
{
    cdc_port_t *port = cdc_port(context);
    if (event == USBD_RESET_EVENT || event == USBD_DISCONNECT_EVNET)
    {
        port->rx_ready = false;
        port->tx_busy = false;
        port->set_line_coding = false;
        memset(&port->transport, 0, sizeof(port->transport));
    }
    return USB_OK;
}

usbd_class_handler boot_usb_class = {
    .init_handler = class_init,
    .clear_handler = class_clear,
    .setup_handler = class_setup,
    .ept0_rx_handler = control_received,
    .in_handler = data_sent,
    .out_handler = data_received,
    .event_handler = class_event
};

static uint8_t tx_busy(uint8_t channel)
{
    (void)channel;
    return active->tx_busy || device_of(active)->conn_state != USB_CONN_STATE_CONFIGURED;
}

static uint8_t transmit(uint8_t channel, uint8_t *data, uint16_t length)
{
    (void)channel;
    if (tx_busy(0U))
    {
        return 1U;
    }
    active->tx_busy = true;
    active->tx_length = length;
    active->tx_zlp = length > 0U && length % packet_size(device_of(active)) == 0U;
    memcpy(active->tx_frame, data, length);
    usbd_ept_send(device_of(active), USBD_CDC_BULK_IN_EPT, active->tx_frame, length);
    return 0U;
}

void boot_platform_transport_send(const uint8_t *data, size_t length)
{
    const uint32_t mask = boot_at32_irq_save();
    boot_target_usb_transport_send(&active->transport, data, length);
    boot_at32_irq_restore(mask);
}

void boot_platform_transport_poll(void)
{
    const uint32_t mask = boot_at32_irq_save();
    boot_target_usb_transport_poll(&active->transport, tx_busy, transmit, 0U, boot_platform_millis());
    boot_at32_irq_restore(mask);
}

bool boot_platform_transport_get_diag(boot_diag_response_t *out_diag)
{
    const uint32_t mask = boot_at32_irq_save();
    const bool result = boot_target_usb_transport_get_diag(&active->transport, out_diag);
    boot_at32_irq_restore(mask);
    return result;
}

#if defined(AFFINE_PER_CHIP_BOARD)
/* Keep a single copy of the shared frame decoder across both USB ports. */
__attribute__((noipa))
#endif
static void receive_on(cdc_port_t *port, bootloader_t *bootloader)
{
    uint8_t packet[sizeof(port->rx)];
    uint32_t length = 0U;
    const uint32_t mask = boot_at32_irq_save();
    if (port->rx_ready)
    {
        usbd_core_type *dev = device_of(port);
        length = port->rx_length;
        if (length > packet_size(dev))
        {
            boot_target_usb_transport_note_rx_overflow(&port->transport);
            length = 0U;
        }
        memcpy(packet, port->rx, length);
        port->rx_ready = false;
        usbd_ept_recv(dev, USBD_CDC_BULK_OUT_EPT, port->rx, packet_size(dev));
    }
    boot_at32_irq_restore(mask);
    if (length != 0U)
    {
        bootloader_receive_bytes(bootloader, packet, length);
    }
}

void boot_at32_usb_receive(bootloader_t *bootloader)
{
#if defined(AFFINE_PER_CHIP_BOARD)
    if (boot_at32_usb_has_recovery())
    {
        /* Discovery ports have separate decoders and queues. Application
           writes remain disabled because this mode has no valid record. */
        active = &recovery;
        receive_on(&recovery, &recovery_bootloader);
        bootloader_poll(&recovery_bootloader);
        active = &primary;
    }
#endif
    receive_on(&primary, bootloader);
}
