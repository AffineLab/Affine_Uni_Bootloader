if(NOT (AFFINE_BUILD_STM32F072 OR AFFINE_BUILD_STM32G431))
    return()
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

if(AFFINE_BUILD_STM32G431)
    set(AFFINE_G431_BL_UPDATER_IMAGE "" CACHE FILEPATH "Override with a stamped G431 bootloader BIN")
    if(AFFINE_G431_BL_UPDATER_IMAGE)
        if(AFFINE_PER_CHIP_BOOTLOADER)
            message(FATAL_ERROR "The per-chip G431 capsule requires the paired bootloader BIN and ELF from this build")
        endif()
        set(g431_artifact BINARY "${AFFINE_G431_BL_UPDATER_IMAGE}")
    else()
        set(g431_artifact BOOT bootloader_stm32g431 BINARY "${CMAKE_CURRENT_BINARY_DIR}/bootloader_stm32g431.bin"
            ELF $<TARGET_FILE:bootloader_stm32g431>)
    endif()
    affine_platform_updater_capsule(g431_bl_updater TARGET stm32g431 PREFIX AFFINE_G431_UPDATER ${g431_artifact})
    set(UPDATER_SLOT 92K)
    set(UPDATER_RAM_BASE 0x20000000)
    set(UPDATER_RAM_SIZE 0x7F00)
    set(UPDATER_REQUEST 0x20007F00)
    affine_add_arm_updater(g431_bl_updater "-mcpu=cortex-m4;-mthumb;-mfpu=fpv4-sp-d16;-mfloat-abi=hard"
        targets/common/blupdater/stm32_flash.c)
    target_include_directories(g431_bl_updater SYSTEM PRIVATE
        "${STM32G431_CUBE_DIR}/Drivers/CMSIS/Include"
        "${STM32G431_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32G4xx/Include")
    target_compile_definitions(g431_bl_updater PRIVATE STM32G431xx AFFINE_UPDATER_G431 AFFINE_UPDATER_GUARD_FIRST)
endif()

if(AFFINE_BUILD_STM32F072)
    set(f072_source "${CMAKE_CURRENT_BINARY_DIR}/bootloader_stm32f072.bin")
    set(f072_policies)
    if(AFFINE_BOOT_F072_BOARD STREQUAL "monica_lite_r1" AND NOT AFFINE_PER_CHIP_BOOTLOADER)
        set(f072_stamped "${CMAKE_CURRENT_BINARY_DIR}/bootloader_stm32f072_stamped.bin")
        add_custom_command(OUTPUT "${f072_stamped}"
            COMMAND ${CMAKE_COMMAND} -E copy "${f072_source}" "${f072_stamped}"
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_boot_guard.py"
                $<TARGET_FILE:bootloader_stm32f072> "${f072_stamped}" --nm "${AFFINE_ARM_NM}"
            DEPENDS bootloader_stm32f072 "${f072_source}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_boot_guard.py"
            VERBATIM)
        set(f072_source "${f072_stamped}")
        set(f072_policies AFFINE_BOARD_MONICA_LITE_R1 AFFINE_UPDATER_KEEP_GUARD)
    endif()
    set(f072_variants usb uart dual)
    list(FIND f072_variants "${AFFINE_BOOT_TRANSPORT}" f072_variant)
    math(EXPR f072_variant "${f072_variant} + 1")
    set(f072_updater "stm32f072_bl_updater_${AFFINE_BOOT_F072_BOARD}_${AFFINE_BOOT_TRANSPORT}")
    if(AFFINE_PER_CHIP_BOOTLOADER)
        set(f072_updater stm32f072_bl_updater)
    endif()
    affine_platform_updater_capsule(${f072_updater}
        TARGET stm32f072 BOOT bootloader_stm32f072 PREFIX AFFINE_F072_UPDATER
        BINARY "${f072_source}" ELF $<TARGET_FILE:bootloader_stm32f072>
        BOARD "${AFFINE_BOOT_F072_BOARD}" TRANSPORT "${AFFINE_BOOT_TRANSPORT}")
    set(UPDATER_SLOT 102K)
    set(UPDATER_RAM_BASE 0x200000C0)
    set(UPDATER_RAM_SIZE 0x3E40)
    set(UPDATER_REQUEST 0x20003F00)
    affine_add_arm_updater(${f072_updater} "-mcpu=cortex-m0;-mthumb" targets/common/blupdater/stm32_flash.c)
    target_include_directories(${f072_updater} SYSTEM PRIVATE
        "${STM32F072_CUBE_DIR}/Drivers/CMSIS/Include"
        "${STM32F072_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32F0xx/Include")
    target_compile_definitions(${f072_updater} PRIVATE STM32F072xB AFFINE_UPDATER_F072 ${f072_policies}
        "AFFINE_F072_UPDATER_TRANSPORT=${f072_variant}")
    if(AFFINE_PER_CHIP_BOOTLOADER)
        target_sources(${f072_updater} PRIVATE targets/stm32f072/blupdater/legacy_monica.c)
        set(migration stm32f072_lite_r1_migration)
        affine_add_arm_updater(${migration} "-mcpu=cortex-m0;-mthumb" targets/common/blupdater/stm32_flash.c LITE_MIGRATION)
        target_include_directories(${migration} SYSTEM PRIVATE
            "${STM32F072_CUBE_DIR}/Drivers/CMSIS/Include"
            "${STM32F072_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32F0xx/Include")
        target_compile_definitions(${migration} PRIVATE STM32F072xB AFFINE_UPDATER_F072 AFFINE_UPDATER_KEEP_GUARD)
    endif()
endif()
