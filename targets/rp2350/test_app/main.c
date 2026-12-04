#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "hardware/sync.h"
#include "hardware/structs/watchdog.h"
#include "board_config.h"
static const volatile uint32_t app_role[] = {BOOT_APP_TEST_MAGIC, BOOT_APP_TEST_VERSION, BOOT_TARGET_ID_RP2350};
int main(void)
{
    (void)app_role[0];
    sleep_ms(2000U);
    watchdog_hw->scratch[BOOT_RP2350_REQUEST_SCRATCH] = BOOT_RP2350_REQUEST_MAGIC;
    __dsb();
    watchdog_reboot(0U, 0U, 0U);
    for (;;) tight_loop_contents();
}
