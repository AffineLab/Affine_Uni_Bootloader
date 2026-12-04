get_filename_component(BOOT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
idf_component_register(SRCS "main.c"
    "${BOOT_ROOT}/targets/common/boot_updater.c" "${BOOT_ROOT}/targets/common/boot_legacy_identity.c"
    "${BOOT_ROOT}/src/boot_protocol.c" "${BOOT_ROOT}/src/boot_crypto.c"
    PRIV_INCLUDE_DIRS "${BOOT_ROOT}" "${BOOT_ROOT}/include"
    REQUIRES affine_esp_boot app_update bootloader_support esp_mm esp_system spi_flash)
set(AFFINE_ESP32S3_AGENT_BIN "" CACHE FILEPATH "Factory image from the ESP32-S3 agent build")
if(NOT EXISTS "${AFFINE_ESP32S3_AGENT_BIN}")
    message(FATAL_ERROR "Set AFFINE_ESP32S3_AGENT_BIN to affine_esp32s3_agent.bin from the matching agent build")
endif()
set(image "${CMAKE_CURRENT_BINARY_DIR}/updater-image")
target_include_directories(${COMPONENT_LIB} PRIVATE "${image}")
add_custom_command(OUTPUT "${image}/updater_image.c" "${image}/updater_image.h"
    COMMAND "${PYTHON}" "${BOOT_ROOT}/tools/embed_updater_image.py" --target esp32s3
        --bin "${AFFINE_ESP32S3_AGENT_BIN}" --out "${image}"
    DEPENDS "${AFFINE_ESP32S3_AGENT_BIN}" "${BOOT_ROOT}/tools/embed_updater_image.py"
        "${BOOT_ROOT}/tools/elf32.py" "${BOOT_ROOT}/tools/patch_boot_guard.py"
    VERBATIM)
target_sources(${COMPONENT_LIB} PRIVATE "${image}/updater_image.c")
