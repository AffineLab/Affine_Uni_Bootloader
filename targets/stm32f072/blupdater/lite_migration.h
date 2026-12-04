#ifndef AFFINE_F072_LITE_MIGRATION_H
#define AFFINE_F072_LITE_MIGRATION_H

#include "targets/common/boot_updater.h"

#define F072_LITE_MIGRATION_SPAN 0x6000U
bool f072_lite_migration_page(const uint8_t boot[F072_LITE_MIGRATION_SPAN],
                              const boot_updater_identity_t *identity, uint32_t *offset);
bool f072_lite_can_restart(const uint8_t boot[F072_LITE_MIGRATION_SPAN],
                          const boot_updater_identity_t *identity);

#endif
