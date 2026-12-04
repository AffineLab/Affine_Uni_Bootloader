#include "lite_migration.h"
#include "lite_restart.h"
#include "targets/common/boot_updater_arm.h"
#include "targets/common/boot_updater_arm_identity.h"
#include "targets/common/boot_legacy_identity.h"

#include <string.h>

extern const uint8_t __updater_image_size[];

void updater_main(void)
{
    boot_metadata_t metadata;
    boot_updater_identity_t identity;
    uint32_t offset;
    memcpy(&metadata, (const void *)g_target_config.metadata_base, sizeof(metadata));
    const uint32_t size = (uint32_t)__updater_image_size;
    const uint8_t *app = (const uint8_t *)g_target_config.app_base;
    const uint8_t *boot = (const uint8_t *)UPDATER_FLASH_BASE;
    updater_watchdog();
    if (boot_arm_metadata(&metadata, &g_target_config, size, boot_crc32_update(0, app, size), 0, &identity))
    {
        (void)boot_legacy_translate(&identity);
        const bool erase = f072_lite_migration_page(boot, &identity, &offset);
        if (erase)
        {
            /* The preserved guard checks the actual flash contents at restart. */
            (void)updater_erase(offset);
            updater_lock();
        }
        if (erase || f072_lite_can_restart(boot, &identity))
        {
            /* After a factory reinstall this app may still be committed. In
               that case return to the new loader without touching flash. */
            *(volatile uint32_t *)UPDATER_REQUEST = 0x424F4F54U;
            boot_f072_restart_lite(UPDATER_FLASH_BASE);
        }
    }
    /* The vectors and board may be unrecognized on refusal. */
    for (;;)
    {
        updater_watchdog();
    }
}
