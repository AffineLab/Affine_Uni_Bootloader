/*
 * SOF-based HSI trimming, see sof_trim.h.
 *
 * Interrupt side: one time stamp per SOF, a frame-number continuity check, an
 * interval range check and a counter; a finished window is handed over as one
 * number. Main loop side: error in ppm, hysteresis, the step to take.
 *
 * The hysteresis threshold is 60 % of one trim step: after a step the error
 * lands about 40 % of a step on the other side of zero, inside the dead band,
 * so the trim does not toggle. The step size starts from the RM (about 20 kHz
 * of 8 MHz) and then follows what each step actually did.
 *
 * Which way HSITRIM moves the frequency is not written down in the RM ("a
 * trimming value that is added to HSICAL"). Higher = faster is assumed and
 * checked after every step: a step that moved the error the wrong way by more
 * than the measurement noise flips the assumption and is undone. The check
 * does not rely on the assumed step size. At most one step per window.
 */
#include "sof_trim.h"

#define FRAME_MASK 0x7FFU
#define CYCLES BOOT_CH32_SOF_TRIM_CYCLES_PER_FRAME
#define WINDOW BOOT_CH32_SOF_TRIM_WINDOW_FRAMES
#define INTERVAL_MIN (CYCLES - CYCLES * 3U / 100U)
#define INTERVAL_MAX (CYCLES + CYCLES * 3U / 100U)
#define WINDOW_NOMINAL (CYCLES * WINDOW)
#define STEP_PPM_MIN 1000
#define STEP_PPM_MAX 5000
/* What a window can be off by with no trim change: up to ~120 ppm from time
 * stamp latency (both ends), plus HSI drift between the windows compared. */
#define NOISE_PPM 300

/* ppm = (cycles - nominal) * 1e6 / (CYCLES * W) = (cycles - nominal) * 125 / (CYCLES / 8000 * W),
 * in 32 bits as long as 3 % of the window times 125 fits. */
_Static_assert(CYCLES % 8000U == 0U, "ppm scaling needs a multiple of 8 MHz");
_Static_assert((INTERVAL_MAX - CYCLES) * (uint64_t)WINDOW * 125U < 0x80000000ULL,
               "window too long for the 32-bit ppm calculation");

/* Interrupt side only. */
static bool have_last;
static uint32_t last_cycles;
static uint16_t last_frame;
static uint32_t window_start;
static uint32_t intervals;

/* Handed between the two sides. */
static volatile bool restart_request;
static volatile bool result_ready;
static volatile uint32_t result_cycles;

/* Main loop side only. */
static boot_ch32_sof_trim_status_t status =
{
    .direction = 1,.step_ppm = BOOT_CH32_SOF_TRIM_STEP_PPM
};
static bool check_step; /* the next window shows what the last step did */
static int last_delta;
static int32_t error_before;

void boot_ch32_sof_trim_isr_restart(void)
{
    have_last = false;
}

void boot_ch32_sof_trim_isr_sof(uint32_t cycles, uint16_t frame)
{
    if (restart_request)
    {
        restart_request = false;
        have_last = false;
    }
    if (!have_last)
    {
        have_last = true;
        intervals = 0U;
        window_start = cycles;
    }
    else
    {
        const uint32_t dt = cycles - last_cycles;
        if (((uint16_t)(frame - last_frame) & FRAME_MASK) != 1U || dt < INTERVAL_MIN || dt > INTERVAL_MAX)
        {
            /* Missed SOF or a late time stamp: this one starts a new window. */
            intervals = 0U;
            window_start = cycles;
        }
        else if (++intervals == WINDOW)
        {
            result_cycles = cycles - window_start;
            result_ready = true;
            intervals = 0U;
            window_start = cycles;
        }
    }
    last_cycles = cycles;
    last_frame = frame;
}

void boot_ch32_sof_trim_restart(void)
{
    restart_request = true;
    result_ready = false;
    check_step = false;
}

static int32_t clamp_step(int32_t ppm)
{
    if (ppm < 0)
    {
        ppm = -ppm;
    }
    return ppm < STEP_PPM_MIN ? STEP_PPM_MIN : (ppm > STEP_PPM_MAX ? STEP_PPM_MAX : ppm);
}

int boot_ch32_sof_trim_poll(void)
{
    if (!result_ready)
    {
        return 0;
    }
    const int32_t err = ((int32_t)result_cycles - (int32_t)WINDOW_NOMINAL) * 125 /
        (int32_t)(CYCLES / 8000U * WINDOW);
    result_ready = false;
    status.measured = true;
    status.error_ppm = err;
    status.windows++;

    if (check_step)
    {
        /* +1 x direction makes the clock faster, i.e. the error larger. */
        const int32_t expected = (last_delta * status.direction > 0) ? 1 : -1;
        const int32_t moved = (err - error_before) * expected;
        check_step = false;
        if (moved < -NOISE_PPM)
        {
            /* The wrong way: flip the assumption and undo the step. */
            status.direction = (int8_t)-status.direction;
            restart_request = true;
            return -last_delta;
        }
        if (moved > NOISE_PPM)
        {
            status.step_ppm = clamp_step(err - error_before);
        }
    }

    const int32_t threshold = status.step_ppm * 3 / 5;
    int delta = 0;
    if (err > threshold)
    {
        delta = -status.direction;
    }
    else if (err < -threshold)
    {
        delta = status.direction;
    }
    if (delta != 0)
    {
        check_step = true;
        last_delta = delta;
        error_before = err;
        restart_request = true;
    }
    return delta;
}

void boot_ch32_sof_trim_status(boot_ch32_sof_trim_status_t *out)
{
    *out = status;
}
