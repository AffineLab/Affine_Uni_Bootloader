#include "stm32_usb_pma.h"

#include <stddef.h>
#include <string.h>

/* Match the full-speed, single CDC-ACM AL94 configuration. */
static const uint8_t configuration[] = {
    9, 2, 75, 0, 2, 1, 0, 0xc0, 0x32,
    8, 11, 0, 2, 2, 2, 1, 0,
    9, 4, 0, 0, 1, 2, 2, 1, 0,
    5, 0x24, 0, 0x10, 1,
    5, 0x24, 1, 0, 1,
    4, 0x24, 2, 2,
    5, 0x24, 6, 0, 1,
    7, 5, STM32_USB_NOTIFICATION, 3, 8, 0, 16,
    9, 4, 1, 0, 2, 0x0a, 0, 0, 0,
    7, 5, STM32_USB_DATA_OUT, 2, 64, 0, 0,
    7, 5, STM32_USB_DATA_IN, 2, 64, 0, 0
};
_Static_assert(sizeof(configuration) == 75U, "CDC descriptor length");

static uint8_t device[] = {
    18, 1, 0, 2, 0xef, 2, 1, 64, 0xf1, 0xaf, 0, 0, 0, 1, 1, 2, 3, 1
};
static const char *const strings[] = {
    "AffineLab", "Affine Uni Bootloader", NULL, "Bootloader CDC", "CDC Interface"
};
static const uint8_t default_line[] = { 0x00, 0xc2, 0x01, 0x00, 0, 0, 8 };

static _Alignas(4) uint8_t control[64], bulk_rx[64];
static uint8_t line_coding[7];
static uint32_t serial_hi, serial_lo;
static const uint8_t *control_data;
static uint16_t control_remaining;
static uint16_t tx_length;
static bool control_zlp, line_pending, tx_zlp;
static volatile bool configured, tx_busy;

static uint16_t word(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}

static void stall(void)
{
    stm32_pma_halt(0x80U, true);
    stm32_pma_halt(0, true);
}

static void send_control(void)
{
    uint16_t count = control_remaining;
    if (count > STM32_USB_PACKET)
    {
        count = STM32_USB_PACKET;
    }
    (void)stm32_pma_send(0x80U, control_data, count);
    if (count != 0U)
    {
        control_data += count;
        control_remaining -= count;
    }
}

static void reply(const uint8_t *bytes, uint16_t size, uint16_t requested)
{
    control_data = bytes;
    control_remaining = size < requested ? size : requested;
    control_zlp = size != 0U && size < requested && (size & (STM32_USB_PACKET - 1U)) == 0U;
    send_control();
}

static uint8_t hex_digit(uint32_t value)
{
    value &= 15U;
    return (uint8_t)(value < 10U ? '0' + value : 'A' + value - 10U);
}

static uint16_t string_descriptor(uint8_t index)
{
    if (index == 0U)
    {
        control[2] = 9;
        control[3] = 4;
        control[0] = 4;
    }
    else if (index == 3U)
    {
        for (uint32_t i = 0; i < 12U; ++i)
        {
            uint32_t value = i < 8U ? serial_hi : serial_lo;
            control[2 + i * 2U] = serial_hi == 0U ? 0U : hex_digit(value >> (28U - (i & 7U) * 4U));
            control[3 + i * 2U] = 0;
        }
        control[0] = 26;
    }
    else
    {
        if (index > sizeof(strings) / sizeof(strings[0]))
        {
            return 0;
        }
        const char *source = strings[index - 1U];
        uint16_t size = 2;
        while (*source != 0)
        {
            control[size++] = (uint8_t)*source++;
            control[size++] = 0;
        }
        control[0] = (uint8_t)size;
    }
    control[1] = 3;
    return control[0];
}

static bool active_endpoint(uint16_t index)
{
    return configured && (index == STM32_USB_DATA_OUT || index == STM32_USB_DATA_IN ||
                          index == STM32_USB_NOTIFICATION);
}

static bool standard(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t size)
{
    if (type == 0x80U && request == 6U)
    {
        if (value == 0x100U)
        {
            reply(device, sizeof(device), size);
            return true;
        }
        if (value == 0x200U)
        {
            reply(configuration, sizeof(configuration), size);
            return true;
        }
        if ((value >> 8) == 3U)
        {
            uint16_t count = string_descriptor((uint8_t)value);
            if (count != 0U)
            {
                reply(control, count, size);
                return true;
            }
        }
        return false;
    }
    if (type == 0U && index == 0U && size == 0U)
    {
        if (request == 5U && value < 128U && !configured)
        {
            stm32_pma_address((uint8_t)value);
            reply(NULL, 0, 0);
            return true;
        }
        if (request == 9U && value <= 1U)
        {
            if ((value != 0U) != configured)
            {
                stm32_pma_configure(value != 0U);
                configured = value != 0U;
                tx_busy = false;
                if (configured)
                {
                    memcpy(line_coding, default_line, sizeof(line_coding));
                    stm32_pma_receive(STM32_USB_DATA_OUT, bulk_rx, sizeof(bulk_rx));
                }
            }
            reply(NULL, 0, 0);
            return true;
        }
    }
    if (request == 0U && value == 0U && size == 2U)
    {
        control[0] = 0;
        control[1] = 0;
        if (type == 0x80U && index == 0U)
        {
            control[0] = 1U; /* self-powered */
        }
        else if (type == 0x82U && active_endpoint(index))
        {
            control[0] = stm32_pma_halted((uint8_t)index);
        }
        else if (!(type == 0x81U && configured && index < 2U) &&
                 !(type == 0x82U && (index == 0U || index == 0x80U)))
        {
            return false;
        }
        reply(control, 2, size);
        return true;
    }
    if (type == 0x80U && request == 8U && index == 0U && value == 0U && size == 1U)
    {
        control[0] = configured;
        reply(control, 1, size);
        return true;
    }
    if (configured && value == 0U && size <= 1U && index < 2U)
    {
        if (type == 0x81U && request == 10U && size == 1U)
        {
            control[0] = 0;
            reply(control, 1, size);
            return true;
        }
        if (type == 0x01U && request == 11U && size == 0U)
        {
            reply(NULL, 0, 0);
            return true;
        }
    }
    if (type == 0x02U && active_endpoint(index) && value == 0U &&
        size == 0U && (request == 1U || request == 3U))
    {
        stm32_pma_halt((uint8_t)index, request == 3U);
        if (request == 1U && index == STM32_USB_DATA_OUT)
        {
            stm32_pma_receive(STM32_USB_DATA_OUT, bulk_rx, sizeof(bulk_rx));
        }
        reply(NULL, 0, 0);
        return true;
    }
    return false;
}

void stm32_usb_reset(uint16_t pid, uint32_t serial_high, uint32_t serial_low)
{
    device[10] = (uint8_t)pid;
    device[11] = (uint8_t)(pid >> 8);
    serial_hi = serial_high;
    serial_lo = serial_low;
    configured = tx_busy = false;
    control_remaining = 0;
    control_zlp = line_pending = false;
    memcpy(line_coding, default_line, sizeof(line_coding));
}

void stm32_usb_setup(const uint8_t setup[8])
{
    const uint8_t type = setup[0], request = setup[1];
    const uint16_t value = word(setup + 2), index = word(setup + 4), size = word(setup + 6);
    control_remaining = 0;
    control_zlp = line_pending = false;
    if ((type & 0x60U) == 0U && standard(type, request, value, index, size))
    {
        return;
    }
    if (configured && index == 0U)
    {
        if (type == 0x21U && request == 0x20U && size == sizeof(line_coding))
        {
            line_pending = true;
            stm32_pma_receive(0, control, sizeof(line_coding));
            return;
        }
        if (type == 0xa1U && request == 0x21U)
        {
            reply(line_coding, sizeof(line_coding), size);
            return;
        }
        if (type == 0x21U && (request == 0x22U || request == 0x23U) && size == 0U)
        {
            reply(NULL, 0, 0);
            return;
        }
    }
    stall();
}

void stm32_usb_in(uint8_t endpoint)
{
    if (endpoint == 0U)
    {
        if (control_remaining != 0U)
        {
            send_control();
        }
        else if (control_zlp)
        {
            control_zlp = false;
            send_control();
        }
        else
        {
            stm32_pma_receive(0, control, 0);
        }
    }
    else if (endpoint == (STM32_USB_DATA_IN & 0x7fU) && tx_busy)
    {
        if (tx_zlp)
        {
            tx_zlp = false;
            (void)stm32_pma_send(STM32_USB_DATA_IN, NULL, 0);
        }
        else
        {
            tx_busy = false;
            stm32_pma_transmitted(tx_length);
        }
    }
}

void stm32_usb_out(uint8_t endpoint, uint16_t length)
{
    if (endpoint == 0U && line_pending)
    {
        line_pending = false;
        if (length == sizeof(line_coding))
        {
            memcpy(line_coding, control, sizeof(line_coding));
            reply(NULL, 0, 0);
        }
        else
        {
            stall();
        }
    }
    else if (endpoint == STM32_USB_DATA_OUT && configured && length <= sizeof(bulk_rx))
    {
        stm32_pma_deliver(bulk_rx, length);
        stm32_pma_receive(STM32_USB_DATA_OUT, bulk_rx, sizeof(bulk_rx));
    }
}

uint8_t CDC_Transmit(uint8_t channel, uint8_t *buffer, uint16_t length)
{
    if (channel != 0U || !configured || tx_busy)
    {
        return 1U;
    }
    tx_length = length;
    tx_zlp = length != 0U && (length & (STM32_USB_PACKET - 1U)) == 0U;
    tx_busy = true;
    if (!stm32_pma_send(STM32_USB_DATA_IN, buffer, length))
    {
        tx_busy = false;
        return 1U;
    }
    return 0U;
}

uint8_t CDC_IsBusy(uint8_t channel)
{
    return channel != 0U || tx_busy;
}
