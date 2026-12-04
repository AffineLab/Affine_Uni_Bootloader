#include "affine_esp_boot.h"
#include "boot_target_ids.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "spi_flash_mmap.h"
#include "targets/common/boot_updater_arm_identity.h"
#include "targets/common/boot_legacy_identity.h"
#include "updater_image.h"

#include <stddef.h>
#include <string.h>

#define FACTORY_SIZE 0x100000U
#define OTA_SIZE 0x400000U
#define SECTOR_SIZE 4096U
static const char tag[] = "factory_update";
static const char project[] = "affine_esp32s3_agent";

typedef struct
{
    const esp_partition_t *factory;
    const esp_partition_t *ota;
    const esp_partition_t *metadata;
    bool may_return_to_factory;
    bool ota_confirmed;
    bool subscribed;
    TickType_t last_yield;
} update_t;

static void service(void *context)
{
    update_t *update = context;
    if (update->subscribed)
    {
        (void)esp_task_wdt_reset();
    }
    const TickType_t now = xTaskGetTickCount();
    if (now != update->last_yield)
    {
        vTaskDelay(1);
        update->last_yield = xTaskGetTickCount();
    }
}

static bool matches(const esp_partition_t *part, uint32_t address, uint32_t size)
{
    return part != NULL && !part->encrypted && part->address == address && part->size == size;
}

static bool factory_valid(const esp_partition_t *factory)
{
    const esp_partition_pos_t position = { .offset = factory->address, .size = factory->size };
    esp_image_metadata_t data;
    esp_app_desc_t desc;
    return esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &position, &data) == ESP_OK &&
           esp_ota_get_partition_description(factory, &desc) == ESP_OK &&
           memcmp(desc.project_name, project, sizeof(project)) == 0;
}

static bool ota_is_selected(const update_t *update)
{
    const esp_partition_t *selected = esp_ota_get_boot_partition();
    return selected != NULL && selected->address == update->ota->address;
}

static bool identity(void *context, boot_updater_identity_t *out)
{
    update_t *update = context;
    esp_ota_img_states_t state;
    if (!ota_is_selected(update) ||
        esp_ota_get_state_partition(update->ota, &state) != ESP_OK ||
        (state != ESP_OTA_IMG_PENDING_VERIFY && state != ESP_OTA_IMG_VALID))
    {
        return false;
    }
    update->ota_confirmed = state == ESP_OTA_IMG_VALID;
    if (!update->may_return_to_factory && !update->ota_confirmed)
    {
        /* Only an already confirmed updater may resume over a damaged factory. */
        return false;
    }
    const size_t capsule = spi_flash_cache2phys(g_updater_image);
    if (capsule < update->ota->address || capsule - update->ota->address > OTA_SIZE - FACTORY_SIZE ||
        capsule % 65536U != 0U ||
        spi_flash_cache2phys(g_updater_image + FACTORY_SIZE - 1U) != capsule + FACTORY_SIZE - 1U)
    {
        return false;
    }
    const esp_partition_pos_t payload = { .offset = capsule, .size = g_updater_header.image_size };
    const esp_partition_pos_t running = { .offset = update->ota->address, .size = update->ota->size };
    esp_image_metadata_t image;
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &payload, &image) != ESP_OK ||
        image.image_len != payload.size ||
        memcmp(g_updater_image + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) +
               offsetof(esp_app_desc_t, project_name), project, sizeof(project)) != 0 ||
        esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &running, &image) != ESP_OK)
    {
        return false;
    }
    const uint32_t size = image.image_len;
    uint32_t crc = 0U;
    uint8_t chunk[BOOT_UPDATER_UNIT];
    for (uint32_t offset = 0U; offset < size;)
    {
        const uint32_t remaining = size - offset;
        const uint32_t length = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        if (esp_partition_read(update->ota, offset, chunk, length) != ESP_OK)
        {
            return false;
        }
        crc = boot_crc32_update(crc, chunk, length);
        offset += length;
        service(update);
    }
    for (uint32_t offset = 0U; offset < 2U * SECTOR_SIZE; offset += SECTOR_SIZE)
    {
        boot_metadata_t record;
        if (esp_partition_read(update->metadata, offset, &record, sizeof(record)) == ESP_OK &&
            record.app_base >= 0x3C010000U && record.app_base < 0x3E000000U &&
            record.app_base % 65536U == 0U)
        {
            /* The committed address is an agent-local DROM mapping, not the
               physical OTA offset. Identity is bound to the full OTA CRC. */
            const boot_target_config_t layout = {.app_base = record.app_base};
            if (boot_arm_metadata(&record, &layout, size, crc, 1U, out))
            {
                (void)boot_legacy_translate(out);
                if (out->board_id == BOOT_BOARD_WILDCARD(BOOT_TARGET_ID_ESP32S3))
                    out->board_id = BOOT_BOARD_ID_ES3_WEACT_N16R8;
                return true;
            }
        }
    }
    return false;
}

static bool read_boot(void *context, uint32_t offset, uint8_t *buffer, uint32_t length)
{
    const update_t *update = context;
    return offset <= FACTORY_SIZE && length <= FACTORY_SIZE - offset &&
           esp_partition_read(update->factory, offset, buffer, length) == ESP_OK;
}

static bool erase_boot(void *context, uint32_t offset)
{
    update_t *update = context;
    if (offset >= FACTORY_SIZE || offset % SECTOR_SIZE != 0U)
    {
        return false;
    }
    if (!update->ota_confirmed)
    {
        /* Commit OTA selection before the first factory sector can change. */
        esp_ota_img_states_t state;
        if (!ota_is_selected(update) || esp_ota_mark_app_valid_cancel_rollback() != ESP_OK ||
            esp_ota_get_state_partition(update->ota, &state) != ESP_OK || state != ESP_OTA_IMG_VALID)
        {
            return false;
        }
        update->ota_confirmed = true;
    }
    return esp_partition_erase_range(update->factory, offset, SECTOR_SIZE) == ESP_OK;
}

static bool program_boot(void *context, uint32_t offset, const uint8_t *data, uint32_t length)
{
    const update_t *update = context;
    return update->ota_confirmed && offset < FACTORY_SIZE && offset % BOOT_UPDATER_UNIT == 0U &&
           length == BOOT_UPDATER_UNIT &&
           esp_partition_write(update->factory, offset, data, length) == ESP_OK;
}

static void finish(void *context, boot_updater_outcome_t outcome)
{
    const update_t *update = context;
    if ((outcome == BOOT_UPDATER_VALID && factory_valid(update->factory)) ||
        (outcome == BOOT_UPDATER_UNTOUCHED && update->may_return_to_factory))
    {
        const esp_err_t err = affine_esp_enter_bootloader();
        ESP_LOGE(tag, "Factory selection failed: %s", esp_err_to_name(err));
    }
}

void app_main(void)
{
    update_t update = {
        .factory = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, "factory"),
        .ota = esp_ota_get_running_partition(),
        .metadata = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "affmeta"),
        .subscribed = esp_task_wdt_status(NULL) == ESP_OK,
    };
    if (!matches(update.factory, 0x10000U, FACTORY_SIZE) ||
        !matches(update.ota, 0x120000U, OTA_SIZE) || update.ota->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 ||
        !matches(update.metadata, 0x110000U, 0x10000U))
    {
        ESP_LOGE(tag, "Unexpected factory, OTA or metadata layout");
        return;
    }
    update.may_return_to_factory = factory_valid(update.factory);
    if (!update.may_return_to_factory)
    {
        esp_app_desc_t desc;
        if (esp_ota_get_partition_description(update.factory, &desc) == ESP_OK &&
            memcmp(desc.project_name, project, sizeof(project)) != 0)
        {
            ESP_LOGE(tag, "Factory contains a different project");
            return;
        }
    }
    const boot_updater_io_t io = {
        .context = &update,
        .expected = {BOOT_TARGET_ID_ESP32S3, BOOT_BOARD_ID_ES3_WEACT_N16R8, BOOT_LAYOUT_ID_ES3_A, 1U},
        .boot_size = FACTORY_SIZE, .erase_size = SECTOR_SIZE,
        .identity = identity, .read = read_boot, .erase = erase_boot, .program = program_boot,
        .finish = finish, .service = service
    };
    const boot_updater_result_t result = boot_updater_run(&g_updater_header, g_updater_image, &io);
    ESP_LOGE(tag, "Update stopped: %d", (int)result);
    for (;;)
    {
        service(&update);
        vTaskDelay(1);
    }
}
