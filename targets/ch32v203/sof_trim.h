#ifndef AFFINE_CH32_SOF_TRIM_H
#define AFFINE_CH32_SOF_TRIM_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Crystal-less USB on the CH32V203F8U6: keeps the HSI, and with it the 48 MHz
 * PLL that clocks both HCLK and USB, on the host's 1 kHz SOF. The chip has no
 * automatic trimming unit (the STM32F072's CRS). The USB interrupt time-stamps
 * every SOF with the HCLK cycle counter (SysTick); averaging and deciding run in
 * the main loop, which applies at most one RCC_CTLR.HSITRIM step per window.
 *
 * Pure logic, no registers (tests/host/ch32_sof_trim_test.c).
 */

#define BOOT_CH32_SOF_TRIM_CYCLES_PER_FRAME 48000U /* HCLK cycles in 1 ms at exactly 48 MHz */
/*
 * Frames per measurement, about half a second. An interval counts only within
 * +-3 % of nominal (beyond the HSI's -1.0/+1.6 % spread), so a time stamp late
 * by d (masked interrupts) moves a window end by less than 30 us: below 60 ppm
 * per end over the window, against about 2500 ppm per trim step.
 */
#define BOOT_CH32_SOF_TRIM_WINDOW_FRAMES 512U
#define BOOT_CH32_SOF_TRIM_STEP_PPM 2500 /* about 20 kHz of 8 MHz per HSITRIM step (RM V2.2 3.4.1) */

/* Interrupt side. cycles: SysTick count at interrupt entry; frame: FNR[10:0].
 * A frame-number gap (missed SOF) or an interval out of range starts the
 * window again. */
void boot_ch32_sof_trim_isr_sof(uint32_t cycles, uint16_t frame);
/* Bus reset or suspend: start again from the next SOF. */
void boot_ch32_sof_trim_isr_restart(void);

/* Main loop side: start again (the trim was changed by someone else). */
void boot_ch32_sof_trim_restart(void);
/* Looks at a finished window, if any. Returns the HSITRIM change to make now:
 * -1, +1 or 0. The caller applies it; the measurement restarts by itself. */
int boot_ch32_sof_trim_poll(void);

typedef struct
{
    bool measured;     /* at least one window completed */
    int32_t error_ppm; /* last window: HSI error, + is fast */
    uint32_t windows;  /* windows completed */
    int8_t direction;  /* +1: a higher HSITRIM runs faster (assumed until a step shows otherwise) */
    int32_t step_ppm;  /* size of one HSITRIM step, as last measured */
} boot_ch32_sof_trim_status_t;

void boot_ch32_sof_trim_status(boot_ch32_sof_trim_status_t *out);

#endif
