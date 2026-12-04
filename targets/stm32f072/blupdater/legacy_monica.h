#ifndef AFFINE_F072_LEGACY_MONICA_H
#define AFFINE_F072_LEGACY_MONICA_H

#include <stdbool.h>
#include <stdint.h>

bool boot_f072_legacy_monica(const uint8_t *image, uint32_t variant, void (*watchdog)(void));

#endif
