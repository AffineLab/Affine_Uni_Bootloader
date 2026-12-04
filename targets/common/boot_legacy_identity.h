#ifndef AFFINE_BOOT_LEGACY_IDENTITY_H
#define AFFINE_BOOT_LEGACY_IDENTITY_H

#include "boot_updater.h"

/* Translates complete historical tuples only. Never called by a bootloader. */
bool boot_legacy_translate(boot_updater_identity_t *identity);

#endif
