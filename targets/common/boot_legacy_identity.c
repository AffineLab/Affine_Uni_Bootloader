#define AFFINE_MIGRATION_IDS 1
#include "boot_target_ids.h"
#include "boot_legacy_identity.h"

#define ENTRY(chip, board, layout) \
    { {LEGACY_BOOT_TARGET_ID_##chip, LEGACY_BOOT_BOARD_ID_##board, LEGACY_BOOT_LAYOUT_ID_##layout}, \
      {BOOT_TARGET_ID_##chip, BOOT_BOARD_ID_##board, BOOT_LAYOUT_ID_##layout} }

bool boot_legacy_translate(boot_updater_identity_t *identity)
{
    static const struct { uint32_t legacy[3], current[3]; } rows[] = {
        ENTRY(STM32G431, MAI_G431, G431_A),
        ENTRY(STM32H503, LP_H503, H503_A),
        ENTRY(STM32H503, KEYCHIP_H503, H503_KEYCHIP),
        ENTRY(STM32F072, MONICA_NFC, F072_A),
        ENTRY(STM32F072, MONICA_LITE_R1, F072_A),
        ENTRY(AT32F405, A405_REF, A405_A),
        ENTRY(RP2350, R235_PICO2, R235_A),
        ENTRY(RP2350, R235_RP2354, R235_A),
        ENTRY(CH32V203, C203_REF, C203_A),
        ENTRY(CH32V203, MONICA_LITE_V2, C203_F8),
        ENTRY(CH32V203, MONICA_STD_V2, C203_F8),
        ENTRY(ESP32S3, ES3_WEACT_N16R8, ES3_A),
        ENTRY(STM32F401, F401_REF, F401_A),
    };
    for (unsigned int i = 0; i < sizeof(rows) / sizeof(*rows); ++i)
    {
        if (identity->target_id == rows[i].legacy[0] && identity->board_id == rows[i].legacy[1] &&
            identity->layout_id == rows[i].legacy[2])
        {
            identity->target_id = rows[i].current[0];
            identity->board_id = rows[i].current[1];
            identity->layout_id = rows[i].current[2];
            return true;
        }
    }
    return false;
}
