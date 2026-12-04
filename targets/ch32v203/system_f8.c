#include "boot_platform.h"
#include "ch32v20x.h"
#include "flash_hw.h"
#include "sof_trim.h"
#include "system_f8.h"
#include "usb_hw.h"

/*
 * CH32V203F8U6 (Monica V2): no HSE pins. SYSCLK = HCLK = PCLK2 = 48 MHz from
 * the 8 MHz HSI, undivided into the PLL (EXTEN_CTR.PLL_HSI_PRE) times 6;
 * PCLK1 24 MHz; USB = PLL / 1 = 48 MHz. The SDK's SetSysClockTo48_HSI sequence,
 * with the PLL source prescaler set only while the PLL is stopped. The HSI is
 * kept on the host's SOF by sof_trim.c; until the first step it relies on the
 * factory trim.
 */
void SystemInit(void)
{
    RCC_DeInit();
    while (RCC_GetFlagStatus(RCC_FLAG_HSIRDY) == RESET || RCC_GetSYSCLKSource() != 0x00U ||
           RCC_GetFlagStatus(RCC_FLAG_PLLRDY) != RESET)
    {
        boot_platform_watchdog_kick();
    }
    EXTEN->EXTEN_CTR |= EXTEN_PLL_HSI_PRE;
    RCC_HCLKConfig(RCC_SYSCLK_Div1);
    RCC_PCLK2Config(RCC_HCLK_Div1);
    RCC_PCLK1Config(RCC_HCLK_Div2);
    /* "HSI_Div2" is the HSI source; PLL_HSI_PRE above removes the /2. */
    RCC_PLLConfig(RCC_PLLSource_HSI_Div2, RCC_PLLMul_6);
    RCC_PLLCmd(ENABLE);
    while (RCC_GetFlagStatus(RCC_FLAG_PLLRDY) == RESET)
    {
        boot_platform_watchdog_kick();
    }
    RCC_SYSCLKConfig(RCC_SYSCLKSource_PLLCLK);
    while (RCC_GetSYSCLKSource() != 0x08U)
    {
        boot_platform_watchdog_kick();
    }
    RCC_USBCLKConfig(RCC_USBCLKSource_PLLCLK_Div1);
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = UINT64_MAX;
    SysTick->CTLR = 5U;
    /* STE + STCLK(HCLK), STIE remains clear; core_riscv.h */

    /* Metadata and most of the app slot lie above the 64 KiB zero-wait area. */
    boot_ch32_flash_enhanced_read_on();
}

/*
 * PA13/PA14 (SWDIO/SWCLK) share their pads with PA12/PA11 (USB D+/D-) on the
 * QFN20. AFIO_PCFR1 SW_CFG = 100b frees them before USB starts (RM V2.2
 * 10.3.2.2). From here on a debugger cannot attach; a WCH-LinkE power-off
 * erase recovers the chip.
 */
void boot_ch32_f8_swd_off(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
    AFIO->PCFR1 = (AFIO->PCFR1 & ~AFIO_PCFR1_SWJ_CFG) | AFIO_PCFR1_SWJ_CFG_DISABLE;
}

/* Main loop: one HSITRIM step (RCC_CTLR[7:3], 0..31) when a window asks for it. */
void boot_ch32_f8_poll(void)
{
    const int delta = boot_ch32_sof_trim_poll();
    if (delta != 0)
    {
        const uint32_t irq = boot_ch32_irq_save();
        int value = (int)((RCC->CTLR & RCC_HSITRIM) >> 3) + delta;
        value = value < 0 ? 0 : (value > 31 ? 31 : value);
        RCC->CTLR = (RCC->CTLR & ~RCC_HSITRIM) | ((uint32_t)value << 3);
        boot_ch32_irq_restore(irq);
    }
}
