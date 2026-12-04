#include "main.h"
#include "boot_board_record.h"

#include <string.h>

#include "boot_platform.h"
#include "bootloader.h"

#if defined(AFFINE_BOOT_TRANSPORT_DUAL)
#include "targets/common/boot_rx_arbiter.h"
#define BOOT_RX_CHANNELS BOOT_RX_ARBITER_CHANNELS
#else
#define BOOT_RX_CHANNELS 1U
#endif

#define BOOT_RX_FIFO_SIZE      1024U
#define BOOT_RX_DRAIN_CHUNK      64U
#define BOOT_AUTO_BOOT_DELAY_MS 1000U
/* See boot_guard_stm32f072.c: the request word and value the guard looks for. */
#define BOOT_ROM_LOADER_REQUEST_ADDRESS (0x20000000UL + 0x3F00UL)
#define BOOT_ROM_LOADER_REQUEST         0x55444621UL
#define BOOT_ROM_LOADER_FALLBACK_MS     60000U

static bootloader_t g_bootloader;
/* Filled by the transport's interrupt, drained by the main loop. */
typedef struct
{
    volatile uint16_t head;
    volatile uint16_t tail;
    uint8_t data[BOOT_RX_FIFO_SIZE];
} boot_rx_fifo_t;

static boot_rx_fifo_t g_rx[BOOT_RX_CHANNELS];

#if defined(AFFINE_BOOT_TRANSPORT_DUAL)
static boot_rx_arbiter_t g_rx_arbiter;

uint8_t boot_stm32f072_locked_channel(void)
{
    return g_rx_arbiter.locked;
}
#endif

static void boot_fifo_push_isr(uint32_t channel, uint8_t value)
{
    boot_rx_fifo_t *fifo = &g_rx[channel];
    const uint16_t next = (uint16_t)((fifo->head + 1U) % BOOT_RX_FIFO_SIZE);

    if (next == fifo->tail)
    {
        boot_stm32f072_transport_note_rx_overflow(channel);
        return;
    }

    fifo->data[fifo->head] = value;
    fifo->head = next;
}

void boot_stm32f072_receive_isr(uint32_t channel, const uint8_t *data, uint32_t length)
{
#if defined(AFFINE_BOOT_TRANSPORT_DUAL)
    const uint8_t locked = g_rx_arbiter.locked;

    if ((locked != BOOT_RX_ARBITER_NONE) && (locked != channel))
    {
        return; /* the other transport won */
    }
#endif

    for (uint32_t i = 0U; i < length; ++i)
    {
        boot_fifo_push_isr(channel, data[i]);
    }
}

static uint32_t boot_fifo_drain(uint32_t channel, uint8_t *chunk)
{
    boot_rx_fifo_t *fifo = &g_rx[channel];
    uint32_t count = 0U;

    while ((fifo->tail != fifo->head) && (count < BOOT_RX_DRAIN_CHUNK))
    {
        chunk[count++] = fifo->data[fifo->tail];
        fifo->tail = (uint16_t)((fifo->tail + 1U) % BOOT_RX_FIFO_SIZE);
    }

    return count;
}

#if defined(AFFINE_BOOT_TRANSPORT_DUAL)
/* Nobody has spoken yet: look for a frame header on either channel. */
static void boot_rx_arbitrate(uint8_t *chunk)
{
    for (uint8_t channel = 0U; channel < BOOT_RX_CHANNELS; ++channel)
    {
        const uint32_t count = boot_fifo_drain(channel, chunk);

        for (uint32_t i = 0U; i < count; ++i)
        {
            if (boot_rx_arbiter_feed(&g_rx_arbiter, channel, chunk[i]))
            {
                bootloader_receive_bytes(&g_bootloader,
                                         g_rx_arbiter.window[channel],
                                         sizeof(g_rx_arbiter.window[channel]));
                bootloader_receive_bytes(&g_bootloader, &chunk[i + 1U], count - i - 1U);
                return;
            }
        }
    }
}
#endif

void boot_stm32f072_poll(void)
{
    uint8_t chunk[BOOT_RX_DRAIN_CHUNK];
    uint32_t channel = 0U;
    uint32_t count;

#if defined(AFFINE_BOOT_TRANSPORT_DUAL)
    channel = g_rx_arbiter.locked;
    if (channel == BOOT_RX_ARBITER_NONE)
    {
        boot_rx_arbitrate(chunk);
        bootloader_poll(&g_bootloader);
        return;
    }
#endif

    count = boot_fifo_drain(channel, chunk);
    if (count > 0U)
    {
        bootloader_receive_bytes(&g_bootloader, chunk, count);
    }

    bootloader_poll(&g_bootloader);
}

#if defined(STM32F072xB)
static void clock_ready(volatile uint32_t *reg, uint32_t mask, uint32_t value)
{
    const uint32_t start = HAL_GetTick();
    while ((*reg & mask) != value)
    {
        if ((HAL_GetTick() - start) > 100U)
        {
            Error_Handler();
        }
    }
}
#endif

void SystemClock_Config(void)
{
#if defined(STM32F072xB)
    RCC->CR |= RCC_CR_HSION;
    clock_ready(&RCC->CR, RCC_CR_HSIRDY, RCC_CR_HSIRDY);
    __HAL_RCC_HSI_CALIBRATIONVALUE_ADJUST(RCC_HSICALIBRATION_DEFAULT);
    __HAL_FLASH_SET_LATENCY(FLASH_LATENCY_1);
#if defined(AFFINE_PER_CHIP_BOARD)
    const boot_board_record_t *board = boot_board_active();
    const bool uart_only = board && board->transport == BOOT_BOARD_UART;
#elif defined(AFFINE_BOOT_TRANSPORT_UART)
    const bool uart_only = true;
#else
    const bool uart_only = false;
#endif
    if (uart_only)
    {
        /* USB-free operation uses factory-trimmed HSI8 through PLL x6. */
        RCC->CFGR2 &= ~RCC_CFGR2_PREDIV;
        MODIFY_REG(RCC->CFGR, RCC_CFGR_PLLSRC | RCC_CFGR_PLLMUL,
                   RCC_PLLSOURCE_HSI | RCC_PLL_MUL6);
        RCC->CR |= RCC_CR_PLLON;
        clock_ready(&RCC->CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY);
        MODIFY_REG(RCC->CFGR, RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE, RCC_SYSCLKSOURCE_PLLCLK);
        clock_ready(&RCC->CFGR, RCC_CFGR_SWS, RCC_SYSCLKSOURCE_STATUS_PLLCLK);
    }
    else
    {
        RCC->CR2 |= RCC_CR2_HSI48ON;
        clock_ready(&RCC->CR2, RCC_CR2_HSI48RDY, RCC_CR2_HSI48RDY);
        MODIFY_REG(RCC->CFGR, RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE, RCC_SYSCLKSOURCE_HSI48);
        clock_ready(&RCC->CFGR, RCC_CFGR_SWS, RCC_SYSCLKSOURCE_STATUS_HSI48);
        __HAL_RCC_USB_CONFIG(RCC_USBCLKSOURCE_HSI48);
        __HAL_RCC_CRS_CLK_ENABLE();
        RCC_CRSInitTypeDef crs = {
            .Prescaler = RCC_CRS_SYNC_DIV1,
            .Source = RCC_CRS_SYNC_SOURCE_USB,
            .Polarity = RCC_CRS_SYNC_POLARITY_RISING,
            .ReloadValue = 48000000U / 1000U - 1U,
            .ErrorLimitValue = RCC_CRS_ERRORLIMIT_DEFAULT,
            .HSI48CalibrationValue = RCC_CRS_HSI48CALIBRATION_DEFAULT
        };
        HAL_RCCEx_CRSConfig(&crs);
    }
    SystemCoreClock = 48000000U;
    (void)HAL_InitTick(uwTickPrio);
#endif
}

void Error_Handler(void)
{
    __disable_irq();
    for (;;)
    {
    }
}

int main(void)
{
#if defined(AFFINE_PER_CHIP_BOARD)
    boot_board_init();
#endif

    uint32_t boot_wait_start_ms;

    memset((void *)g_rx, 0, sizeof(g_rx));
#if defined(AFFINE_BOOT_TRANSPORT_DUAL)
    boot_rx_arbiter_init(&g_rx_arbiter);
#endif

    bootloader_init(&g_bootloader);

    HAL_Init();
    SystemClock_Config();
    boot_stm32f072_transport_init();

    boot_wait_start_ms = HAL_GetTick();
    while (((HAL_GetTick() - boot_wait_start_ms) < BOOT_AUTO_BOOT_DELAY_MS) && (g_bootloader.frame_ok_count == 0U))
    {
        boot_stm32f072_poll();
    }

    if (g_bootloader.frame_ok_count == 0U)
    {
        bootloader_try_boot_app(&g_bootloader);
    }

#if defined(AFFINE_BOARD_MONICA_LITE_R1) && defined(AFFINE_BOOT_F072_ROM_LOADER_ESCAPE)
    /*
     * Development builds for a board without a button: a bootloader that
     * nobody manages to talk to (no application yet, USB not coming up) hands
     * over to the MCU's ROM loader after a while, through the boot guard.
     */
    boot_wait_start_ms = HAL_GetTick();
    for (;;)
    {
        boot_stm32f072_poll();
        if ((g_bootloader.frame_ok_count == 0U) &&
            ((HAL_GetTick() - boot_wait_start_ms) >= BOOT_ROM_LOADER_FALLBACK_MS))
        {
            *(volatile uint32_t *)BOOT_ROM_LOADER_REQUEST_ADDRESS = BOOT_ROM_LOADER_REQUEST;
            boot_platform_reboot();
        }
    }
#else
    for (;;)
    {
        boot_stm32f072_poll();
    }
#endif
}
