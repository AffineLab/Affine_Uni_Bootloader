include("${BOOT_ROOT}/cmake/platform-updater-capsule.cmake")
set(name "rp2350_bl_updater_${AFFINE_RP2350_BOARD}")
affine_platform_updater_capsule(${name} TARGET rp2350 BOARD "${AFFINE_RP2350_BOARD}"
    PREFIX AFFINE_RP2350_UPDATER BOOT bootloader_rp2350
    BINARY "${CMAKE_BINARY_DIR}/bootloader_rp2350.bin" ELF $<TARGET_FILE:bootloader_rp2350>)
set(image "${${name}_IMAGE_DIR}")
add_executable(${name} EXCLUDE_FROM_ALL main.c "${image}/updater_image.c"
    "${BOOT_ROOT}/targets/common/boot_updater.c"
    "${BOOT_ROOT}/src/boot_protocol.c" "${BOOT_ROOT}/src/boot_crypto.c")
target_include_directories(${name} PRIVATE .. "${BOOT_ROOT}" "${BOOT_ROOT}/include" "${image}")
target_compile_options(${name} PRIVATE -Os -Wall -Wextra -Werror)
target_compile_definitions(${name} PRIVATE PICO_FLASH_SIZE_BYTES=2097152)
target_link_libraries(${name} pico_stdlib hardware_flash hardware_watchdog)
pico_enable_stdio_usb(${name} 0)
pico_enable_stdio_uart(${name} 0)
pico_add_linker_script_override_path(${name} "${CMAKE_CURRENT_LIST_DIR}/../test_app/link" FILES pico_flash_region.ld)
pico_set_uf2_family(${name} rp2350-arm-s)
set_target_properties(${name} PROPERTIES PICOTOOL_EXTRA_UF2_ARGS "--abs-block;0x10007F00")
pico_add_extra_outputs(${name})
