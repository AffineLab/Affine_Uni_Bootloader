#include "targets/common/stm32_usb_pma.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t tx[64], tx_ep, rx_ep, device_address;
static uint8_t *rx;
static uint16_t tx_size, rx_size, delivered, completed;
static bool halted[256], endpoints;

bool stm32_pma_send(uint8_t ep, const uint8_t *bytes, uint16_t size)
{
    assert(size <= sizeof(tx));
    tx_ep = ep;
    tx_size = size;
    if (size) memcpy(tx, bytes, size);
    return true;
}
void stm32_pma_receive(uint8_t ep, uint8_t *bytes, uint16_t size)
{
    rx_ep = ep;
    rx = bytes;
    rx_size = size;
}
void stm32_pma_configure(bool enabled) { endpoints = enabled; }
void stm32_pma_address(uint8_t address) { device_address = address; }
bool stm32_pma_halted(uint8_t ep) { return halted[ep]; }
void stm32_pma_halt(uint8_t ep, bool halt) { halted[ep] = halt; }
void stm32_pma_deliver(const uint8_t *bytes, uint16_t size)
{
    assert(size == 2 && bytes[0] == 0x11 && bytes[1] == 0x22);
    delivered = size;
}
void stm32_pma_transmitted(uint16_t size) { completed = size; }

static void request(uint8_t type, uint8_t id, uint16_t value, uint8_t index, uint8_t size)
{
    const uint8_t setup[] = {type, id, (uint8_t)value, (uint8_t)(value >> 8), index, 0, size, 0};
    stm32_usb_setup(setup);
}

int main(void)
{
    const uint8_t line[] = {0x80, 0x25, 0, 0, 0, 0, 8};
    uint8_t payload[64] = {0};
    stm32_usb_reset(0x52b2, 0x12345678, 0xABCDEF00);
    assert(CDC_Transmit(0, payload, sizeof(payload)) != 0);
    request(0x80, 6, 0x100, 0, 64);
    assert(tx_ep == 0x80 && tx_size == 18 && tx[8] == 0xf1 && tx[9] == 0xaf &&
           tx[10] == 0xb2 && tx[11] == 0x52);
    request(0x80, 6, 0x200, 0, 255);
    assert(tx_size == 64 && tx[2] == 75 && tx[47] == 0x82);
    stm32_usb_in(0);
    assert(tx_size == 11 && tx[6] == 0x81);
    stm32_usb_in(0);
    assert(rx_ep == 0 && rx_size == 0);
    request(0x80, 6, 0x303, 0, 255);
    assert(tx_size == 26 && tx[2] == '1' && tx[16] == '8' && tx[18] == 'A');
    request(0, 5, 17, 0, 0);
    assert(device_address == 17 && tx_size == 0);
    request(0, 9, 1, 0, 0);
    assert(endpoints && rx_ep == 1 && rx_size == 64);
    rx[0] = 0x11;
    rx[1] = 0x22;
    stm32_usb_out(1, 2);
    assert(delivered == 2 && rx_size == 64);
    request(0x21, 0x20, 0, 0, sizeof(line));
    assert(rx_ep == 0 && rx_size == sizeof(line));
    memcpy(rx, line, sizeof(line));
    stm32_usb_out(0, sizeof(line));
    assert(tx_size == 0);
    request(0xa1, 0x21, 0, 0, sizeof(line));
    assert(tx_size == sizeof(line) && memcmp(tx, line, sizeof(line)) == 0);
    request(0x21, 0x22, 3, 0, 0);
    assert(tx_size == 0);
    assert(CDC_Transmit(0, payload, sizeof(payload)) == 0 && tx_ep == 0x81 && CDC_IsBusy(0));
    stm32_usb_in(1);
    assert(tx_size == 0 && CDC_IsBusy(0));
    stm32_usb_in(1);
    assert(!CDC_IsBusy(0) && completed == sizeof(payload));
    request(2, 3, 0, 0x81, 0);
    assert(halted[0x81]);
    request(2, 1, 0, 0x81, 0);
    assert(!halted[0x81]);
    request(0, 9, 0, 0, 0);
    assert(!endpoints && CDC_Transmit(0, payload, 1) != 0);
    request(0x80, 6, 0x600, 0, 64);
    assert(halted[0] && halted[0x80]);
    puts("ALL PASS");
    return 0;
}
