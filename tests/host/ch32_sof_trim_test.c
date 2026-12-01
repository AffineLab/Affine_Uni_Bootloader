/*
 * SOF-based HSI trim loop (targets/ch32v203/sof_trim.c) against a simulated
 * HSI: HCLK cycles per 1 ms frame follow the HSI error, which follows HSITRIM
 * with a step size and direction the loop does not know.
 *
 * The loop keeps state across calls (as on the chip), so each scenario runs in
 * its own process: ch32_sof_trim_test <scenario>.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "targets/ch32v203/sof_trim.h"

#define CYCLES BOOT_CH32_SOF_TRIM_CYCLES_PER_FRAME
#define WINDOW BOOT_CH32_SOF_TRIM_WINDOW_FRAMES

static struct
{
    int32_t error0_ppm; /* HSI error at HSITRIM 16 */
    int32_t step_ppm;   /* what one HSITRIM step does */
    int direction;      /* +1: higher HSITRIM is faster */
    int trim;
    uint32_t cycles;    /* SysTick low word */
    uint16_t frame;
    double frac;        /* sub-cycle remainder */
    unsigned seed;
    uint32_t jitter;    /* max extra latency of the time stamp, cycles */
    int steps_taken;
} chip;

static int32_t chip_error_ppm(void)
{
    return chip.error0_ppm + chip.direction * chip.step_ppm * (chip.trim - 16);
}

static void chip_init(int32_t error0, int32_t step, int direction)
{
    memset(&chip, 0, sizeof(chip));
    chip.error0_ppm = error0;
    chip.step_ppm = step;
    chip.direction = direction;
    chip.trim = 16;
    chip.cycles = 0xFFF00000U; /* wraps during the run */
    chip.frame = 2000U;        /* wraps too */
    chip.seed = 1U;
}

static uint32_t jitter(void)
{
    if (chip.jitter == 0U)
    {
        return 0U;
    }
    chip.seed = chip.seed * 1103515245U + 12345U;
    return (chip.seed >> 8) % (chip.jitter + 1U);
}

/* One SOF: the frame advances, the clock runs 1 ms of host time, the
 * interrupt stamps it (late by up to chip.jitter cycles), the main loop polls. */
static void chip_sof(void)
{
    const double per_frame = (double)CYCLES * (1.0 + chip_error_ppm() / 1e6) + chip.frac;
    const uint32_t whole = (uint32_t)per_frame;
    chip.frac = per_frame - whole;
    chip.cycles += whole;
    chip.frame = (uint16_t)((chip.frame + 1U) & 0x7FFU);
    boot_ch32_sof_trim_isr_sof(chip.cycles + jitter(), chip.frame);
    const int delta = boot_ch32_sof_trim_poll();
    if (delta != 0)
    {
        assert(delta == 1 || delta == -1);
        chip.steps_taken++;
        chip.trim += delta;
        chip.trim = chip.trim < 0 ? 0 : (chip.trim > 31 ? 31 : chip.trim);
    }
}

static void run_frames(unsigned n)
{
    for (unsigned i = 0; i < n; i++)
    {
        chip_sof();
    }
}

static int32_t abs32(int32_t v)
{
    return v < 0 ? -v : v;
}

/* Converges to within 60 % of a step and then holds still. */
static uint32_t settle_jitter;

static void check_settles(int32_t error0, int32_t step, int direction)
{
    boot_ch32_sof_trim_status_t st;
    chip_init(error0, step, direction);
    chip.jitter = settle_jitter;
    run_frames(30U * WINDOW);
    assert(abs32(chip_error_ppm()) <= step * 6 / 10);
    const int steps = chip.steps_taken;
    run_frames(30U * WINDOW);
    assert(chip.steps_taken == steps); /* no toggling */
    boot_ch32_sof_trim_status(&st);
    assert(st.measured);
    assert(st.direction == direction);
    assert(abs32(st.error_ppm - chip_error_ppm()) < 100);
    printf("  error0 %+6d ppm, step %d ppm, dir %+d: trim %d, error %+5d ppm, %d steps\n",
           (int)error0, (int)step, direction, chip.trim, (int)chip_error_ppm(), chip.steps_taken);
}

static void scenario_settle(void)
{
    check_settles(+8000, 2500, +1);
    check_settles(-9000, 2500, +1);
    check_settles(+1400, 2500, +1); /* inside the dead band: no step at all */
    assert(chip.steps_taken == 0);
    check_settles(+16000, 2500, +1); /* the datasheet's worst case, +1.6 % */
    check_settles(-10000, 2500, +1); /* and -1.0 % */
}

static void scenario_reverse(void)
{
    /* HSITRIM works the other way round: the first step goes wrong, is seen,
     * undone, and the loop carries on the right way. */
    check_settles(+8000, 2500, -1);
}

static void scenario_reverse_negative(void)
{
    check_settles(-6000, 2500, -1);
}

static void scenario_reverse_small_step(void)
{
    /* Wrong way and a step much smaller than assumed: the wrong-way check must
     * not depend on the assumed step size. */
    check_settles(+8000, 1000, -1);
}

static void scenario_big_step(void)
{
    check_settles(+5000, 3800, +1);
}

static void scenario_small_step(void)
{
    check_settles(+5000, 1500, +1);
}

static void scenario_jitter(void)
{
    /* Time stamps late by up to 20 us (other interrupts, masked sections). */
    boot_ch32_sof_trim_status_t st;
    chip_init(+3000, 2500, +1);
    chip.jitter = CYCLES / 50U; /* 20 us */
    run_frames(WINDOW + 2U);
    boot_ch32_sof_trim_status(&st);
    assert(st.measured && st.windows == 1U);
    assert(abs32(st.error_ppm - 3000) < 100);
    printf("  jitter 20 us: measured %+d ppm of +3000\n", (int)st.error_ppm);
}

static void scenario_jitter_settle(void)
{
    /* It still settles, and holds, with that jitter throughout. */
    settle_jitter = CYCLES / 50U;
    check_settles(+12000, 2500, +1);
}

static void scenario_jitter_reverse(void)
{
    settle_jitter = CYCLES / 50U;
    check_settles(-7000, 2500, -1);
}

static void scenario_restarts(void)
{
    boot_ch32_sof_trim_status_t st;
    chip_init(+500, 2500, +1);

    /* A missed SOF (frame number skips) restarts the window. */
    run_frames(WINDOW * 2U / 3U);
    chip.frame = (uint16_t)((chip.frame + 1U) & 0x7FFU);
    chip.cycles += CYCLES;
    run_frames(WINDOW * 2U / 3U);
    boot_ch32_sof_trim_status(&st);
    assert(!st.measured);
    run_frames(WINDOW - WINDOW * 2U / 3U + 2U);
    boot_ch32_sof_trim_status(&st);
    assert(st.measured && st.windows == 1U);

    /* A time stamp more than 3 % late restarts it too. */
    run_frames(WINDOW / 2U);
    chip.cycles += CYCLES * 3U / 100U + 60U;
    run_frames(WINDOW - WINDOW / 4U);
    boot_ch32_sof_trim_status(&st);
    assert(st.windows == 1U);
    run_frames(WINDOW / 2U);
    boot_ch32_sof_trim_status(&st);
    assert(st.windows == 2U);

    /* Bus reset / suspend seen in the interrupt. */
    run_frames(WINDOW * 3U / 4U);
    boot_ch32_sof_trim_isr_restart();
    run_frames(WINDOW * 3U / 4U);
    boot_ch32_sof_trim_status(&st);
    assert(st.windows == 2U);

    /* Restart requested from the main loop. */
    boot_ch32_sof_trim_restart();
    run_frames(WINDOW - 100U);
    boot_ch32_sof_trim_status(&st);
    assert(st.windows == 2U);
    run_frames(200U);
    boot_ch32_sof_trim_status(&st);
    assert(st.windows == 3U);
    assert(abs32(st.error_ppm - 500) < 20);
    assert(chip.steps_taken == 0);
}

int main(int argc, char **argv)
{
    static const struct
    {
        const char *name;
        void (*run)(void);
    } scenarios[] =
    {
        {"settle", scenario_settle},
        {"reverse", scenario_reverse},
        {"reverse_negative", scenario_reverse_negative},
        {"reverse_small_step", scenario_reverse_small_step},
        {"big_step", scenario_big_step},
        {"small_step", scenario_small_step},
        {"jitter", scenario_jitter},
        {"jitter_settle", scenario_jitter_settle},
        {"jitter_reverse", scenario_jitter_reverse},
        {"restarts", scenario_restarts},
    };
    if (argc != 2)
    {
        printf("usage: ch32_sof_trim_test <scenario>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++)
    {
        if (strcmp(argv[1], scenarios[i].name) == 0)
        {
            scenarios[i].run();
            printf("ALL PASS: %s\n", argv[1]);
            return 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
