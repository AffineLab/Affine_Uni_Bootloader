include(${CMAKE_CURRENT_LIST_DIR}/platform-updater-capsule.cmake)

function(affine_add_arm_updater name cpu flash)
    set(common "${CMAKE_CURRENT_SOURCE_DIR}/targets/common")
    set(image "${${name}_IMAGE_DIR}")
    set(linker "${CMAKE_CURRENT_BINARY_DIR}/${name}.ld")
    set(protocol_sources src/boot_protocol.c src/boot_crypto.c)
    if(ARGV3 STREQUAL "LITE_MIGRATION")
        set(sources "${flash}" ${protocol_sources}
            targets/stm32f072/blupdater/lite_migration.c
            targets/stm32f072/blupdater/lite_migration_app.c
            "${common}/boot_board_record.c" "${common}/boot_legacy_identity.c")
    else()
        set(entry "${common}/boot_updater_arm.c")
        set(platform_sources "${flash}" "${image}/updater_image.c")
        # Input order affects addresses in the linked updater BIN.
        if(ARGV3 STREQUAL "CORE_FIRST")
            set(sources ${protocol_sources} ${platform_sources})
        else()
            set(sources ${platform_sources} ${protocol_sources})
        endif()
        list(PREPEND sources "${common}/boot_updater.c")
    endif()
    configure_file("${common}/blupdater/arm.ld.in" "${linker}" @ONLY)
    add_executable(${name} EXCLUDE_FROM_ALL
        ${entry}
        "${common}/boot_updater_arm_startup.c"
        "${common}/freestanding_memory.c"
        ${sources})
    target_include_directories(${name} PRIVATE . include "${image}")
    if(NOT ARGV3 STREQUAL "LITE_MIGRATION")
        if(AFFINE_PER_CHIP_BOOTLOADER)
            target_sources(${name} PRIVATE "${common}/boot_board_record.c" "${common}/boot_updater_board.c"
                "${common}/boot_legacy_identity.c")
            target_compile_definitions(${name} PRIVATE AFFINE_UPDATER_PER_CHIP=1)
        endif()
    endif()
    target_compile_options(${name} PRIVATE ${cpu} -Os -ffreestanding -fno-builtin
        -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables
        -Wall -Wextra -Werror)
    target_link_options(${name} PRIVATE ${cpu} -nostdlib "-T${linker}" -Wl,--gc-sections
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${name}.map")
    target_link_libraries(${name} PRIVATE gcc)
    set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS "${linker}")
    add_custom_command(TARGET ${name} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> "${CMAKE_CURRENT_BINARY_DIR}/${name}.bin"
        BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/${name}.bin" VERBATIM)
endfunction()

if(AFFINE_BUILD_AT32F405)
    set(variant "${AFFINE_BOOT_AT32_USB}")
    set(updater "at32f405_bl_updater_${variant}")
    if(AFFINE_PER_CHIP_BOOTLOADER)
        set(updater at32f405_bl_updater)
    endif()
    affine_platform_updater_capsule(${updater} TARGET at32f405 BOOT bootloader_at32f405
        BINARY "${CMAKE_CURRENT_BINARY_DIR}/bootloader_at32f405.bin" ELF $<TARGET_FILE:bootloader_at32f405>
        PREFIX AFFINE_AT32_UPDATER VARIANT "${variant}")
    set(UPDATER_SLOT 228K)
    set(UPDATER_RAM_BASE 0x20000000)
    set(UPDATER_RAM_SIZE 0x19700)
    set(UPDATER_REQUEST 0x20019700)
    affine_add_arm_updater(${updater} "-mcpu=cortex-m4;-mthumb;-mfpu=fpv4-sp-d16;-mfloat-abi=hard"
        targets/at32f405/blupdater/flash.c CORE_FIRST)
    target_include_directories(${updater} PRIVATE "${AT32_TARGET_DIR}")
    target_include_directories(${updater} SYSTEM PRIVATE ${AT32_SDK_INCLUDES})
    target_compile_options(${updater} PRIVATE -fno-lto)
    target_compile_definitions(${updater} PRIVATE AFFINE_UPDATER_AT32 AT32F405CCT7
        "AFFINE_AT32_USB_HS=$<STREQUAL:${variant},otghs>")
endif()

if(AFFINE_BUILD_STM32H503)
    if(AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT)
        set(UPDATER_SLOT 40K)
        set(variant keychip)
        set(updater stm32h503_bl_updater_keychip)
    else()
        set(UPDATER_SLOT 88K)
        set(variant linnea)
        set(updater stm32h503_bl_updater)
    endif()
    if(AFFINE_PER_CHIP_BOOTLOADER)
        set(UPDATER_SLOT 40K)
    endif()
    affine_platform_updater_capsule(${updater} TARGET stm32h503 BOOT bootloader_stm32h503
        BINARY "${CMAKE_CURRENT_BINARY_DIR}/bootloader_stm32h503.bin" ELF $<TARGET_FILE:bootloader_stm32h503>
        PREFIX AFFINE_H503_UPDATER VARIANT "${variant}")
    set(UPDATER_RAM_BASE 0x20000000)
    set(UPDATER_RAM_SIZE 0x7F00)
    set(UPDATER_REQUEST 0x20007F00)
    affine_add_arm_updater(${updater} "-mcpu=cortex-m33;-mthumb" targets/stm32h503/blupdater/flash.c CORE_FIRST)
    target_include_directories(${updater} SYSTEM PRIVATE
        "${STM32H503_CUBE_DIR}/Drivers/CMSIS/Include"
        "${STM32H503_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32H5xx/Include")
    target_compile_options(${updater} PRIVATE -fno-lto)
    target_compile_definitions(${updater} PRIVATE STM32H503xx)
    if(AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT)
        target_compile_definitions(${updater} PRIVATE AFFINE_BOOT_H503_KEYCHIP_LAYOUT=1)
    endif()
endif()
