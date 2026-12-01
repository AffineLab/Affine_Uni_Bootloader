cmake_minimum_required(VERSION 3.20)

project(affine_uni_bootloader C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(AFFINE_BOOT_ALLOW_UNSIGNED_UPDATES "1" CACHE STRING "Allow unsigned firmware updates")
set(AFFINE_BOOT_REQUIRE_SIGNED_UPDATES "0" CACHE STRING "Require signed firmware updates and signed committed apps")
set(AFFINE_BOOT_ALLOW_OPTIONAL_ANTI_ROLLBACK "1" CACHE STRING "Allow signed manifests to opt into anti-rollback")
set(AFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED "0" CACHE STRING "Require anti-rollback for every signed update")
set(AFFINE_BOOT_PRESERVE_SECURITY_STATE_ON_CLEAR_METADATA "1" CACHE STRING "Preserve rollback state when clearing app metadata")
set(AFFINE_BOOT_KEYS_HEADER "" CACHE FILEPATH "Optional generated boot key override header")

function(affine_bool_define out value)
    if("${value}")
        set(${out} 1 PARENT_SCOPE)
    else()
        set(${out} 0 PARENT_SCOPE)
    endif()
endfunction()

function(affine_apply_boot_policy target_name)
    affine_bool_define(_allow_unsigned "${AFFINE_BOOT_ALLOW_UNSIGNED_UPDATES}")
    affine_bool_define(_require_signed "${AFFINE_BOOT_REQUIRE_SIGNED_UPDATES}")
    affine_bool_define(_allow_optional_rollback "${AFFINE_BOOT_ALLOW_OPTIONAL_ANTI_ROLLBACK}")
    affine_bool_define(_require_rollback "${AFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED}")
    affine_bool_define(_preserve_security_state "${AFFINE_BOOT_PRESERVE_SECURITY_STATE_ON_CLEAR_METADATA}")

    target_compile_definitions(${target_name} PRIVATE
        AFFINE_BOOT_ALLOW_UNSIGNED_UPDATES=${_allow_unsigned}
        AFFINE_BOOT_REQUIRE_SIGNED_UPDATES=${_require_signed}
        AFFINE_BOOT_ALLOW_OPTIONAL_ANTI_ROLLBACK=${_allow_optional_rollback}
        AFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED=${_require_rollback}
        AFFINE_BOOT_PRESERVE_SECURITY_STATE_ON_CLEAR_METADATA=${_preserve_security_state}
    )

    if(AFFINE_BOOT_KEYS_HEADER)
        get_filename_component(_boot_keys_header "${AFFINE_BOOT_KEYS_HEADER}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT EXISTS "${_boot_keys_header}")
            message(FATAL_ERROR "AFFINE_BOOT_KEYS_HEADER does not exist: ${_boot_keys_header}")
        endif()
        target_compile_definitions(${target_name} PRIVATE
            "AFFINE_BOOT_KEYS_OVERRIDE_HEADER=\"${_boot_keys_header}\"")
    endif()
endfunction()

add_library(boot_core STATIC
    src/boot_protocol.c
    src/boot_crypto.c
    src/boot_image.c
    src/boot_security.c
    src/bootloader.c
)

target_include_directories(boot_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
affine_apply_boot_policy(boot_core)

add_executable(bootloader_stub EXCLUDE_FROM_ALL
    src/main.c
    targets/stub/boot_platform_stub.c
)

target_include_directories(bootloader_stub
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(bootloader_stub PRIVATE boot_core)

option(AFFINE_BUILD_CH32V203 "Build CH32V203 RISC-V bootloader (board: AFFINE_CH32_BOARD)" OFF)
option(AFFINE_BUILD_AT32F405 "Build AT32F405 xC bootloader target" OFF)
set(AFFINE_BOOT_AT32_USB "otgfs1" CACHE STRING "AT32F405 USB port: otgfs1 or otghs")
set_property(CACHE AFFINE_BOOT_AT32_USB PROPERTY STRINGS otgfs1 otghs)

option(AFFINE_BUILD_STM32G431 "Build STM32G431 bootloader target" OFF)
option(AFFINE_BUILD_STM32H503 "Build STM32H503 bootloader target" OFF)
option(AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT "Use the protected 40 KiB Keychip application slot" OFF)
option(AFFINE_BOOT_KEYCHIP_PRODUCTION_POLICY "Require signed anti-rollback updates for the Keychip layout" OFF)
option(AFFINE_BUILD_STM32F072 "Build STM32F072 bootloader target" OFF)
set(AFFINE_BOOT_F072_BOARD "monica" CACHE STRING "STM32F072 board: monica or monica_lite_r1")
option(AFFINE_BOOT_F072_ROM_LOADER_ESCAPE "monica_lite_r1: let the application ask for the MCU ROM loader (development only)" OFF)
# How the host reaches the bootloader: usb (USB CDC), uart (a USART, for boards
# without USB and MCUs behind a master), or dual (both: the first valid frame
# picks one until the next reset). uart and dual are STM32F072 only so far, pins
# in targets/stm32f072/board_pins.h.
set(AFFINE_BOOT_TRANSPORT "usb" CACHE STRING "Bootloader transport: usb, uart or dual")
set_property(CACHE AFFINE_BOOT_TRANSPORT PROPERTY STRINGS usb uart dual)
if(NOT AFFINE_BOOT_TRANSPORT MATCHES "^(usb|uart|dual)$")
    message(FATAL_ERROR "Unknown AFFINE_BOOT_TRANSPORT: ${AFFINE_BOOT_TRANSPORT} (usb, uart or dual)")
endif()
if(NOT AFFINE_BOOT_TRANSPORT STREQUAL "usb" AND (AFFINE_BUILD_STM32G431 OR AFFINE_BUILD_STM32H503 OR AFFINE_BUILD_AT32F405))
    message(FATAL_ERROR "AFFINE_BOOT_TRANSPORT=${AFFINE_BOOT_TRANSPORT} is only implemented for STM32F072 so far")
endif()

if(AFFINE_BOOT_KEYCHIP_PRODUCTION_POLICY)
    if(NOT AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT)
        message(FATAL_ERROR "AFFINE_BOOT_KEYCHIP_PRODUCTION_POLICY requires AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT")
    endif()
    if(NOT AFFINE_BOOT_KEYS_HEADER)
        message(FATAL_ERROR "Keychip production policy requires AFFINE_BOOT_KEYS_HEADER with reviewed production keys")
    endif()
    set(AFFINE_BOOT_ALLOW_UNSIGNED_UPDATES 0)
    set(AFFINE_BOOT_REQUIRE_SIGNED_UPDATES 1)
    set(AFFINE_BOOT_ALLOW_OPTIONAL_ANTI_ROLLBACK 1)
    set(AFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED 1)
endif()

set(BOOT_TARGET_COMMON_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_target_common.c
)

function(affine_require_existing_path path description)
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR
            "Vendored ${description} was not found at:\n"
            "  ${path}\n"
            "Restore the required third_party subtree before building this target."
        )
    endif()
endfunction()

if(AFFINE_BUILD_STM32G431)
    set(STM32G431_CUBE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stm32cube_g4")
    set(STM32G431_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/stm32g431")
    set(STM32G431_COMPOSITE_DIR "${STM32G431_CUBE_DIR}/Middlewares/Third_Party/AL94_USB_Composite/COMPOSITE")

    affine_require_existing_path("${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver"
        "STM32G431 HAL driver directory")
    affine_require_existing_path("${STM32G431_CUBE_DIR}/Core/Startup/startup_stm32g431cbux.s"
        "STM32G431 startup file")
    affine_require_existing_path("${STM32G431_COMPOSITE_DIR}/Core/Src/usbd_core.c"
        "STM32G431 USB Device middleware")

    add_executable(bootloader_stm32g431
        src/boot_protocol.c
        src/boot_crypto.c
        src/boot_image.c
        src/boot_security.c
        src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES}
        ${STM32G431_TARGET_DIR}/main.c
        ${STM32G431_TARGET_DIR}/usb.c
        ${STM32G431_TARGET_DIR}/usbd_desc.c
        ${STM32G431_TARGET_DIR}/usbd_cdc_acm_if.c
        ${STM32G431_TARGET_DIR}/boot_platform_stm32g431.c
        ${STM32G431_TARGET_DIR}/boot_guard_stm32g431.c
        ${STM32G431_TARGET_DIR}/baremetal_runtime.c
        ${STM32G431_TARGET_DIR}/stm32g4xx_it.c
        ${STM32G431_CUBE_DIR}/Core/Src/system_stm32g4xx.c
        ${STM32G431_TARGET_DIR}/startup_stm32g431cbux_guarded.s
        ${STM32G431_COMPOSITE_DIR}/App/usb_device.c
        ${STM32G431_TARGET_DIR}/usbd_conf.c
        ${STM32G431_COMPOSITE_DIR}/Core/Src/usbd_core.c
        ${STM32G431_COMPOSITE_DIR}/Core/Src/usbd_ctlreq.c
        ${STM32G431_COMPOSITE_DIR}/Core/Src/usbd_ioreq.c
        ${STM32G431_COMPOSITE_DIR}/Class/COMPOSITE/Src/usbd_composite.c
        ${STM32G431_COMPOSITE_DIR}/Class/CDC_ACM/Src/usbd_cdc_acm.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_cortex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash_ex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash_ramfunc.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_pcd.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_pcd_ex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_pwr.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_pwr_ex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_rcc.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_rcc_ex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_ll_usb.c
    )

    target_include_directories(bootloader_stm32g431 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${STM32G431_TARGET_DIR}
        ${STM32G431_CUBE_DIR}/Core/Inc
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Inc
        ${STM32G431_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32G431_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32G4xx/Include
        ${STM32G431_COMPOSITE_DIR}/Core/Inc
        ${STM32G431_COMPOSITE_DIR}/Class/CDC_ACM/Inc
        ${STM32G431_COMPOSITE_DIR}/Class/COMPOSITE/Inc
    )

    target_compile_definitions(bootloader_stm32g431 PRIVATE
        STM32G431xx
        USE_HAL_DRIVER
    )
    affine_apply_boot_policy(bootloader_stm32g431)

    target_compile_options(bootloader_stm32g431 PRIVATE
        -mcpu=cortex-m4
        -mthumb
        -mfpu=fpv4-sp-d16
        -mfloat-abi=hard
        -Os
        -flto
        -ffunction-sections
        -fdata-sections
        -fomit-frame-pointer
        -fno-unwind-tables
        -fno-asynchronous-unwind-tables
        -Wall
        -Wextra
    )

    set_source_files_properties(
        ${STM32G431_COMPOSITE_DIR}/Class/COMPOSITE/Src/usbd_composite.c
        ${STM32G431_COMPOSITE_DIR}/Class/CDC_ACM/Src/usbd_cdc_acm.c
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter"
    )

    target_link_options(bootloader_stm32g431 PRIVATE
        -mcpu=cortex-m4
        -mthumb
        -mfpu=fpv4-sp-d16
        -mfloat-abi=hard
        -flto
        -nostartfiles
        --specs=nano.specs
        --specs=nosys.specs
        -T${STM32G431_TARGET_DIR}/STM32G431CBUX_BOOTLOADER.ld
        -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/bootloader_stm32g431.map
    )

    # The G431 bootloader is always guarded (boot_guard_stm32g431.c): the .bin
    # is stamped with the length and sum the guard checks at every start, so a
    # bootloader replaced in the field (g431_bl_updater) survives a power loss
    # after its first page. An unstamped image boots without the check.
    find_package(Python3 COMPONENTS Interpreter)
    if(CMAKE_OBJCOPY)
        if(Python3_Interpreter_FOUND AND AFFINE_ARM_NM)
            set(STM32G431_STAMP_COMMAND
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_boot_guard.py
                    $<TARGET_FILE:bootloader_stm32g431>
                    ${CMAKE_BINARY_DIR}/bootloader_stm32g431.bin
                    --nm ${AFFINE_ARM_NM}
                    --record-offset 0x1D8)
        else()
            message(WARNING "Python 3 or arm-none-eabi-nm missing: bootloader_stm32g431.bin stays unstamped and g431_bl_updater cannot be built")
            set(STM32G431_STAMP_COMMAND)
        endif()
        add_custom_command(TARGET bootloader_stm32g431 POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -O binary
                $<TARGET_FILE:bootloader_stm32g431>
                ${CMAKE_BINARY_DIR}/bootloader_stm32g431.bin
            ${STM32G431_STAMP_COMMAND}
            BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_stm32g431.bin
            COMMENT "Generating bootloader_stm32g431.bin"
        )
    endif()

    # --- G431 bootloader self-update app (reflashes the bootloader region) ---
    # It carries the bootloader built above, stamped; embed_bl_image.py refuses
    # an image without a stamped guard. AFFINE_G431_BL_UPDATER_IMAGE selects
    # another stamped image instead (a released bootloader, say).
    set(STM32G431_UPDATER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/stm32g431_blupdater")
    set(STM32G431_UPDATER_IMAGE_DIR "${CMAKE_BINARY_DIR}/g431_bl_image")
    set(AFFINE_G431_BL_UPDATER_IMAGE "" CACHE FILEPATH "Stamped bootloader .bin for g431_bl_updater (default: this build's)")
    if(AFFINE_G431_BL_UPDATER_IMAGE)
        set(STM32G431_UPDATER_IMAGE_SOURCE "${AFFINE_G431_BL_UPDATER_IMAGE}")
        set(STM32G431_UPDATER_IMAGE_DEPENDS "${AFFINE_G431_BL_UPDATER_IMAGE}")
    else()
        set(STM32G431_UPDATER_IMAGE_SOURCE "${CMAKE_BINARY_DIR}/bootloader_stm32g431.bin")
        set(STM32G431_UPDATER_IMAGE_DEPENDS bootloader_stm32g431 "${CMAKE_BINARY_DIR}/bootloader_stm32g431.bin")
    endif()
    add_custom_command(
        OUTPUT ${STM32G431_UPDATER_IMAGE_DIR}/v3_bl_image.c ${STM32G431_UPDATER_IMAGE_DIR}/v3_bl_image.h
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_bl_image.py
            ${STM32G431_UPDATER_IMAGE_SOURCE} ${STM32G431_UPDATER_IMAGE_DIR} --record-offset 0x1D8
        DEPENDS ${STM32G431_UPDATER_IMAGE_DEPENDS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_bl_image.py
        COMMENT "Embedding the stamped bootloader image into g431_bl_updater"
    )
    add_executable(g431_bl_updater EXCLUDE_FROM_ALL
        ${STM32G431_UPDATER_DIR}/main.c
        ${STM32G431_UPDATER_IMAGE_DIR}/v3_bl_image.c
        ${STM32G431_TARGET_DIR}/baremetal_runtime.c
        ${STM32G431_CUBE_DIR}/Core/Startup/startup_stm32g431cbux.s
        ${STM32G431_CUBE_DIR}/Core/Src/system_stm32g4xx.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_cortex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash_ex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_flash_ramfunc.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_rcc.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_rcc_ex.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_pwr.c
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Src/stm32g4xx_hal_pwr_ex.c
    )
    target_include_directories(g431_bl_updater PRIVATE
        ${STM32G431_UPDATER_IMAGE_DIR}
        ${STM32G431_UPDATER_DIR}
        ${STM32G431_TARGET_DIR}
        ${STM32G431_CUBE_DIR}/Core/Inc
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Inc
        ${STM32G431_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32G431_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32G4xx/Include
    )
    target_compile_definitions(g431_bl_updater PRIVATE STM32G431xx USE_HAL_DRIVER)
    target_compile_options(g431_bl_updater PRIVATE
        -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
        -Os -ffunction-sections -fdata-sections -Wall -Wextra
    )
    target_link_options(g431_bl_updater PRIVATE
        -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
        -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${STM32G431_TARGET_DIR}/STM32G431CBUX_APP.ld
        -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/g431_bl_updater.map
    )
    if(CMAKE_OBJCOPY)
        add_custom_command(TARGET g431_bl_updater POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -O binary
                $<TARGET_FILE:g431_bl_updater>
                ${CMAKE_BINARY_DIR}/g431_bl_updater.bin
            BYPRODUCTS ${CMAKE_BINARY_DIR}/g431_bl_updater.bin
            COMMENT "Generating g431_bl_updater.bin"
        )
    endif()
endif()

if(AFFINE_BUILD_STM32F072)
    set(STM32F072_CUBE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stm32cube_f0")
    set(STM32F072_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/stm32f072")
    set(STM32F072_COMPOSITE_DIR "${STM32F072_CUBE_DIR}/Middlewares/Third_Party/AL94_USB_Composite/COMPOSITE")

    affine_require_existing_path("${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver"
        "STM32F072 HAL driver directory")
    affine_require_existing_path("${STM32F072_CUBE_DIR}/Core/Startup/startup_stm32f072cbtx.s"
        "STM32F072 startup file")
    affine_require_existing_path("${STM32F072_COMPOSITE_DIR}/Core/Src/usbd_core.c"
        "STM32F072 USB Device middleware")

    if(AFFINE_BOOT_F072_BOARD STREQUAL "monica_lite_r1")
        set(STM32F072_STARTUP ${STM32F072_TARGET_DIR}/startup_stm32f072cbtx_guarded.s)
        set(STM32F072_LINKER_SCRIPT ${STM32F072_TARGET_DIR}/STM32F072CBTX_BOOTLOADER_GUARDED.ld)
        set(STM32F072_BOARD_SOURCES ${STM32F072_TARGET_DIR}/boot_guard_stm32f072.c)
    elseif(AFFINE_BOOT_F072_BOARD STREQUAL "monica")
        set(STM32F072_STARTUP ${STM32F072_CUBE_DIR}/Core/Startup/startup_stm32f072cbtx.s)
        set(STM32F072_LINKER_SCRIPT ${STM32F072_TARGET_DIR}/STM32F072CBTX_BOOTLOADER.ld)
        set(STM32F072_BOARD_SOURCES ${STM32F072_TARGET_DIR}/boot_info_stm32f072.c)
    else()
        message(FATAL_ERROR "Unknown AFFINE_BOOT_F072_BOARD: ${AFFINE_BOOT_F072_BOARD}")
    endif()

    set(STM32F072_TRANSPORT_SOURCES ${STM32F072_TARGET_DIR}/transport.c)
    if(NOT AFFINE_BOOT_TRANSPORT STREQUAL "usb")
        list(APPEND STM32F072_TRANSPORT_SOURCES ${STM32F072_TARGET_DIR}/transport_uart.c)
    endif()
    if(AFFINE_BOOT_TRANSPORT STREQUAL "dual")
        list(APPEND STM32F072_TRANSPORT_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_rx_arbiter.c)
    endif()
    if(NOT AFFINE_BOOT_TRANSPORT STREQUAL "uart")
        list(APPEND STM32F072_TRANSPORT_SOURCES
            ${STM32F072_TARGET_DIR}/transport_usb.c
            ${STM32F072_TARGET_DIR}/usb.c
            ${STM32F072_TARGET_DIR}/usbd_desc.c
            ${STM32F072_TARGET_DIR}/usbd_cdc_acm_if.c
            ${STM32F072_COMPOSITE_DIR}/App/usb_device.c
            ${STM32F072_TARGET_DIR}/usbd_conf.c
            ${STM32F072_COMPOSITE_DIR}/Core/Src/usbd_core.c
            ${STM32F072_COMPOSITE_DIR}/Core/Src/usbd_ctlreq.c
            ${STM32F072_COMPOSITE_DIR}/Core/Src/usbd_ioreq.c
            ${STM32F072_COMPOSITE_DIR}/Class/COMPOSITE/Src/usbd_composite.c
            ${STM32F072_COMPOSITE_DIR}/Class/CDC_ACM/Src/usbd_cdc_acm.c
            ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_pcd.c
            ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_pcd_ex.c
            ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_pwr.c
            ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_ll_usb.c
        )
    endif()

    add_executable(bootloader_stm32f072
        src/boot_protocol.c
        src/boot_crypto.c
        src/boot_image.c
        src/boot_security.c
        src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES}
        ${STM32F072_TARGET_DIR}/main.c
        ${STM32F072_TRANSPORT_SOURCES}
        ${STM32F072_TARGET_DIR}/boot_platform_stm32f072.c
        ${STM32F072_TARGET_DIR}/baremetal_runtime.c
        ${STM32F072_TARGET_DIR}/stm32f0xx_it.c
        ${STM32F072_CUBE_DIR}/Core/Src/system_stm32f0xx.c
        ${STM32F072_STARTUP}
        ${STM32F072_BOARD_SOURCES}
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal.c
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_cortex.c
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_flash.c
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_flash_ex.c
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_gpio.c
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_rcc.c
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_rcc_ex.c
    )

    target_include_directories(bootloader_stm32f072 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${STM32F072_TARGET_DIR}
        ${STM32F072_CUBE_DIR}/Core/Inc
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Inc
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Inc/Legacy
        ${STM32F072_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32F072_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32F0xx/Include
        ${STM32F072_COMPOSITE_DIR}/App
        ${STM32F072_COMPOSITE_DIR}/Target
        ${STM32F072_COMPOSITE_DIR}/Core/Inc
        ${STM32F072_COMPOSITE_DIR}/Class/CDC_ACM/Inc
        ${STM32F072_COMPOSITE_DIR}/Class/COMPOSITE/Inc
    )

    target_compile_definitions(bootloader_stm32f072 PRIVATE
        STM32F072xB
        USE_HAL_DRIVER
    )
    if(AFFINE_BOOT_TRANSPORT STREQUAL "uart")
        target_compile_definitions(bootloader_stm32f072 PRIVATE AFFINE_BOOT_TRANSPORT_UART=1)
    elseif(AFFINE_BOOT_TRANSPORT STREQUAL "dual")
        target_compile_definitions(bootloader_stm32f072 PRIVATE AFFINE_BOOT_TRANSPORT_DUAL=1)
    endif()
    if(AFFINE_BOOT_F072_BOARD STREQUAL "monica_lite_r1")
        target_compile_definitions(bootloader_stm32f072 PRIVATE AFFINE_BOARD_MONICA_LITE_R1)
        if(AFFINE_BOOT_F072_ROM_LOADER_ESCAPE)
            target_compile_definitions(bootloader_stm32f072 PRIVATE AFFINE_BOOT_F072_ROM_LOADER_ESCAPE=1)
        endif()
    endif()
    affine_apply_boot_policy(bootloader_stm32f072)

    target_compile_options(bootloader_stm32f072 PRIVATE
        -mcpu=cortex-m0
        -mthumb
        -Os
        -flto
        -ffunction-sections
        -fdata-sections
        -fomit-frame-pointer
        -fno-unwind-tables
        -fno-asynchronous-unwind-tables
        -Wall
        -Wextra
    )

    set_source_files_properties(
        ${STM32F072_TARGET_DIR}/usbd_conf.c
        ${STM32F072_COMPOSITE_DIR}/Class/CDC_ACM/Src/usbd_cdc_acm.c
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter"
    )
    set_source_files_properties(
        ${STM32F072_COMPOSITE_DIR}/Class/COMPOSITE/Src/usbd_composite.c
        PROPERTIES COMPILE_OPTIONS "-w"
    )
    set_source_files_properties(
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Src/stm32f0xx_hal_pwr.c
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter"
    )

    target_link_options(bootloader_stm32f072 PRIVATE
        -mcpu=cortex-m0
        -mthumb
        -flto
        -nostartfiles
        --specs=nano.specs
        --specs=nosys.specs
        -T${STM32F072_LINKER_SCRIPT}
        -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/bootloader_stm32f072.map
    )

    if(CMAKE_OBJCOPY)
        add_custom_command(TARGET bootloader_stm32f072 POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -O binary
                $<TARGET_FILE:bootloader_stm32f072>
                ${CMAKE_BINARY_DIR}/bootloader_stm32f072.bin
            BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_stm32f072.bin
            COMMENT "Generating bootloader_stm32f072.bin"
        )
    endif()
endif()

if(AFFINE_BUILD_STM32H503)
    set(STM32H503_CUBE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stm32cube_h5")
    set(STM32H503_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/stm32h503")
    set(STM32H503_COMPOSITE_DIR "${STM32H503_CUBE_DIR}/Middlewares/Third_Party/AL94_USB_Composite/COMPOSITE")

    affine_require_existing_path("${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver"
        "STM32H503 HAL driver directory")
    affine_require_existing_path("${STM32H503_CUBE_DIR}/Core/Startup/startup_stm32h503cbtx.s"
        "STM32H503 startup file")
    affine_require_existing_path("${STM32H503_COMPOSITE_DIR}/Core/Src/usbd_core.c"
        "STM32H503 USB Device middleware")

    add_executable(bootloader_stm32h503
        src/boot_protocol.c
        src/boot_crypto.c
        src/boot_image.c
        src/boot_security.c
        src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES}
        ${STM32H503_TARGET_DIR}/main.c
        ${STM32H503_TARGET_DIR}/usb.c
        ${STM32H503_TARGET_DIR}/usbd_desc.c
        ${STM32H503_TARGET_DIR}/usbd_cdc_acm_if.c
        ${STM32H503_TARGET_DIR}/boot_platform_stm32h503.c
        ${STM32H503_TARGET_DIR}/baremetal_runtime.c
        ${STM32H503_TARGET_DIR}/stm32h5xx_it.c
        ${STM32H503_CUBE_DIR}/Core/Src/system_stm32h5xx.c
        ${STM32H503_CUBE_DIR}/Core/Startup/startup_stm32h503cbtx.s
        ${STM32H503_COMPOSITE_DIR}/App/usb_device.c
        ${STM32H503_COMPOSITE_DIR}/Target/usbd_conf.c
        ${STM32H503_COMPOSITE_DIR}/Core/Src/usbd_core.c
        ${STM32H503_COMPOSITE_DIR}/Core/Src/usbd_ctlreq.c
        ${STM32H503_COMPOSITE_DIR}/Core/Src/usbd_ioreq.c
        ${STM32H503_COMPOSITE_DIR}/Class/COMPOSITE/Src/usbd_composite.c
        ${STM32H503_COMPOSITE_DIR}/Class/CDC_ACM/Src/usbd_cdc_acm.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_cortex.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_flash.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_flash_ex.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_pcd.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_pcd_ex.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_pwr.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_pwr_ex.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_rcc.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_hal_rcc_ex.c
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Src/stm32h5xx_ll_usb.c
    )

    target_include_directories(bootloader_stm32h503 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${STM32H503_TARGET_DIR}
        ${STM32H503_CUBE_DIR}/Core/Inc
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Inc
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Inc/Legacy
        ${STM32H503_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32H503_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32H5xx/Include
        ${STM32H503_COMPOSITE_DIR}/App
        ${STM32H503_COMPOSITE_DIR}/Target
        ${STM32H503_COMPOSITE_DIR}/Core/Inc
        ${STM32H503_COMPOSITE_DIR}/Class/CDC_ACM/Inc
        ${STM32H503_COMPOSITE_DIR}/Class/COMPOSITE/Inc
    )

    target_compile_definitions(bootloader_stm32h503 PRIVATE
        STM32H503xx
        USE_HAL_DRIVER
    )
    if(AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT)
        target_compile_definitions(bootloader_stm32h503 PRIVATE AFFINE_BOOT_H503_KEYCHIP_LAYOUT=1)
    endif()
    affine_apply_boot_policy(bootloader_stm32h503)

    target_compile_options(bootloader_stm32h503 PRIVATE
        -mcpu=cortex-m33
        -mthumb
        -Oz
        -flto
        -ffunction-sections
        -fdata-sections
        -fomit-frame-pointer
        -fno-unwind-tables
        -fno-asynchronous-unwind-tables
        -Wall
        -Wextra
    )

    set_source_files_properties(
        ${STM32H503_COMPOSITE_DIR}/Target/usbd_conf.c
        ${STM32H503_COMPOSITE_DIR}/Class/COMPOSITE/Src/usbd_composite.c
        ${STM32H503_COMPOSITE_DIR}/Class/CDC_ACM/Src/usbd_cdc_acm.c
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter"
    )

    target_link_options(bootloader_stm32h503 PRIVATE
        -mcpu=cortex-m33
        -mthumb
        -flto
        -nostartfiles
        --specs=nano.specs
        --specs=nosys.specs
        -T${STM32H503_TARGET_DIR}/STM32H503CBTX_BOOTLOADER.ld
        -Wl,--gc-sections
        -Wl,--wrap=HAL_RCC_GetSysClockFreq
        -Wl,--wrap=HAL_RCC_GetHCLKFreq
        -Wl,-Map=${CMAKE_BINARY_DIR}/bootloader_stm32h503.map
    )

    if(CMAKE_OBJCOPY)
        add_custom_command(TARGET bootloader_stm32h503 POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -O binary
                $<TARGET_FILE:bootloader_stm32h503>
                ${CMAKE_BINARY_DIR}/bootloader_stm32h503.bin
            BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_stm32h503.bin
            COMMENT "Generating bootloader_stm32h503.bin"
        )
    endif()

endif()

if(AFFINE_BUILD_AT32F405)
    if(NOT AFFINE_BOOT_AT32_USB MATCHES "^(otgfs1|otghs)$")
        message(FATAL_ERROR "Unknown AFFINE_BOOT_AT32_USB: ${AFFINE_BOOT_AT32_USB} (otgfs1 or otghs)")
    endif()
    include(cmake/at32-sdk.cmake)
    set(AT32_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/at32f405")
    set(AT32_TARGET_SOURCES
        ${AT32_TARGET_DIR}/main.c
        ${AT32_TARGET_DIR}/usb.c
        ${AT32_TARGET_DIR}/usb_hw.c
        ${AT32_TARGET_DIR}/usbd_desc.c
        ${AT32_TARGET_DIR}/boot_platform_at32f405.c
    )
    add_executable(bootloader_at32f405
        src/boot_protocol.c src/boot_crypto.c src/boot_image.c
        src/boot_security.c src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES}
        ${AT32_TARGET_SOURCES}
        ${AT32_SDK_SOURCES}
    )
    target_include_directories(bootloader_at32f405 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/include ${AT32_TARGET_DIR})
    target_include_directories(bootloader_at32f405 SYSTEM PRIVATE ${AT32_SDK_INCLUDES})
    target_compile_definitions(bootloader_at32f405 PRIVATE AT32F405CCT7)
    if(AFFINE_BOOT_AT32_USB STREQUAL "otghs")
        target_compile_definitions(bootloader_at32f405 PRIVATE AFFINE_AT32_USB_HS=1)
    else()
        target_compile_definitions(bootloader_at32f405 PRIVATE AFFINE_AT32_USB_HS=0)
    endif()
    affine_apply_boot_policy(bootloader_at32f405)
    target_compile_options(bootloader_at32f405 PRIVATE
        -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard
        -Os -flto -ffunction-sections -fdata-sections -fomit-frame-pointer
        -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra)
    # SDK callbacks intentionally leave arguments unused. Do not hide warnings
    # in Affine's target or core sources.
    set_source_files_properties(${AT32_SDK_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
    set_source_files_properties(${AT32_TARGET_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-Werror")
    target_link_options(bootloader_at32f405 PRIVATE
        -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard -flto
        -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${AT32_TARGET_DIR}/AT32F405xC_BOOTLOADER.ld -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/bootloader_at32f405.map)
    if(CMAKE_OBJCOPY)
        add_custom_command(TARGET bootloader_at32f405 POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:bootloader_at32f405>
                ${CMAKE_BINARY_DIR}/bootloader_at32f405.bin
            BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_at32f405.bin)
    endif()
endif()

if(AFFINE_BUILD_CH32V203)
    if(AFFINE_BUILD_STM32F072 OR AFFINE_BUILD_STM32G431 OR AFFINE_BUILD_STM32H503 OR AFFINE_BUILD_AT32F405)
        message(FATAL_ERROR "Use a separate RISC-V build directory for CH32V203")
    endif()
    if(NOT AFFINE_BOOT_TRANSPORT STREQUAL "usb")
        message(FATAL_ERROR "CH32V203 supports only USB")
    endif()
    set(AFFINE_BOOT_CH32_USB "usbd" CACHE STRING "CH32 USB peripheral: usbd or usbfs")
    set_property(CACHE AFFINE_BOOT_CH32_USB PROPERTY STRINGS usbd usbfs)
    if(NOT AFFINE_BOOT_CH32_USB MATCHES "^(usbd|usbfs)$")
        message(FATAL_ERROR "AFFINE_BOOT_CH32_USB must be usbd or usbfs")
    endif()
    # weact_c8: CH32V203C8T6 with an HSE crystal. monica_lite_v2 / monica_std_v2:
    # CH32V203F8U6 (QFN20), HSI with SOF trimming, USBD only, 0x52B2, Monica layout.
    set(AFFINE_CH32_BOARD "weact_c8" CACHE STRING "CH32V203 board: weact_c8, monica_lite_v2 or monica_std_v2")
    set_property(CACHE AFFINE_CH32_BOARD PROPERTY STRINGS weact_c8 monica_lite_v2 monica_std_v2)
    option(AFFINE_CH32_KEEP_SWD "Monica V2 bring-up: keep SWD on the USB pads; USB is never started" OFF)
    if(AFFINE_CH32_BOARD STREQUAL "weact_c8")
        set(_ch32_chip c8)
        if(AFFINE_CH32_KEEP_SWD)
            message(FATAL_ERROR "AFFINE_CH32_KEEP_SWD applies to the Monica V2 (F8U6) boards only")
        endif()
    elseif(AFFINE_CH32_BOARD MATCHES "^monica_(lite|std)_v2$")
        set(_ch32_chip f8)
        if(NOT AFFINE_BOOT_CH32_USB STREQUAL "usbd")
            message(FATAL_ERROR "CH32V203F8U6 has no USBFS: Monica V2 boards need AFFINE_BOOT_CH32_USB=usbd")
        endif()
        if(AFFINE_CH32_BOARD STREQUAL "monica_lite_v2")
            set(_ch32_board_id BOOT_BOARD_ID_MONICA_LITE_V2)
        else()
            set(_ch32_board_id BOOT_BOARD_ID_MONICA_STD_V2)
        endif()
    else()
        message(FATAL_ERROR "Unknown AFFINE_CH32_BOARD: ${AFFINE_CH32_BOARD} (weact_c8, monica_lite_v2 or monica_std_v2)")
    endif()
    if(_ch32_chip STREQUAL "c8")
        set(AFFINE_CH32_HSE_HZ "8000000" CACHE STRING "CH32 HSE crystal frequency (Hz)")
        if(NOT AFFINE_CH32_HSE_HZ MATCHES "^[1-9][0-9]*$" OR AFFINE_CH32_HSE_HZ LESS 3000000 OR AFFINE_CH32_HSE_HZ GREATER 24000000)
            message(FATAL_ERROR "AFFINE_CH32_HSE_HZ must be an integer between 3000000 and 24000000")
        endif()
        math(EXPR _ch32_mul "48000000 / ${AFFINE_CH32_HSE_HZ}")
        math(EXPR _ch32_remainder "48000000 % ${AFFINE_CH32_HSE_HZ}")
        if(NOT _ch32_remainder EQUAL 0 OR _ch32_mul LESS 2 OR _ch32_mul GREATER 16)
            message(FATAL_ERROR "HSE must divide 48 MHz with a supported integer PLL multiplier 2..16")
        endif()
        set(_ch32_flash_source flash.c)
    else()
        set(_ch32_flash_source flash_f8.c)
    endif()
    set(CH32_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/ch32v203")
    include(cmake/ch32-sdk.cmake)
    add_executable(bootloader_ch32v203
        src/boot_protocol.c src/boot_crypto.c src/boot_image.c src/boot_security.c src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES} ${CH32_SDK_SOURCES}
        ${CH32_TARGET_DIR}/jump_prepare.c ${CH32_TARGET_DIR}/main.c ${CH32_TARGET_DIR}/platform.c ${CH32_TARGET_DIR}/${_ch32_flash_source}
        ${CH32_TARGET_DIR}/usb_detach.c ${CH32_TARGET_DIR}/runtime.c ${CH32_TARGET_DIR}/usb.c ${CH32_TARGET_DIR}/usb_irq.c
        ${CH32_TARGET_DIR}/usb_${AFFINE_BOOT_CH32_USB}.c ${CH32_TARGET_DIR}/usb_descriptors.c)
    set_source_files_properties(${CH32_SDK_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
    file(GLOB _ch32_target_sources CONFIGURE_DEPENDS "${CH32_TARGET_DIR}/*.c")
    set_source_files_properties(${_ch32_target_sources} PROPERTIES COMPILE_OPTIONS "-Werror")
    target_include_directories(bootloader_ch32v203 PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CH32_TARGET_DIR}" "${CH32_GENERATED}")
    target_include_directories(bootloader_ch32v203 SYSTEM PRIVATE
        "${CH32_SRC}/Peripheral/inc" "${CH32_SRC}/Core" "${CH32_USBD}/USB-Driver/inc")
    if(AFFINE_BOOT_CH32_USB STREQUAL "usbfs")
        set(_ch32_usbfs 1)
    else()
        set(_ch32_usbfs 0)
    endif()
    if(_ch32_chip STREQUAL "c8")
        target_compile_definitions(bootloader_ch32v203 PRIVATE
            CH32V20x_D6 AFFINE_BOOT_CH32V203=1 AFFINE_CH32_USBFS=${_ch32_usbfs}
            HSE_VALUE=${AFFINE_CH32_HSE_HZ} AFFINE_CH32_PLL_MUL=RCC_PLLMul_${_ch32_mul})
    else()
        # Same 24 KiB boot region, linker script and SDK D6 startup as the C8.
        target_sources(bootloader_ch32v203 PRIVATE
            ${CH32_TARGET_DIR}/system_f8.c ${CH32_TARGET_DIR}/sof_trim.c)
        target_compile_definitions(bootloader_ch32v203 PRIVATE
            CH32V20x_D6 AFFINE_BOOT_CH32V203=1 AFFINE_CH32_USBFS=0
            AFFINE_CH32_F8=1 AFFINE_CH32_BOARD_ID=${_ch32_board_id})
        if(AFFINE_CH32_KEEP_SWD)
            target_compile_definitions(bootloader_ch32v203 PRIVATE AFFINE_CH32_KEEP_SWD=1)
        endif()
    endif()
    set_property(TARGET bootloader_ch32v203 PROPERTY C_EXTENSIONS ON)
    affine_apply_boot_policy(bootloader_ch32v203)
    target_compile_options(bootloader_ch32v203 PRIVATE
        -march=rv32imac_zicsr_zifencei -mabi=ilp32 -msmall-data-limit=0
        -Os -flto -ffreestanding -fno-builtin -ffunction-sections -fdata-sections
        -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra)
    set_source_files_properties(${CH32_TARGET_DIR}/runtime.c PROPERTIES COMPILE_OPTIONS "-fno-lto;-Werror")
    # Link rv32imc libgcc only; it is an ISA subset of the CH32. No libc.
    target_link_options(bootloader_ch32v203 PRIVATE
        -march=rv32imc -mabi=ilp32 -flto -nostdlib
        -T${CH32_TARGET_DIR}/CH32V203C8_BOOTLOADER.ld -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/bootloader_ch32v203.map)
    target_link_libraries(bootloader_ch32v203 PRIVATE gcc)
    add_custom_command(TARGET bootloader_ch32v203 POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:bootloader_ch32v203>
            ${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin
        BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin)
endif()

if(AFFINE_BUILD_CH32V203)
    set(CH32_UPDATER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/ch32v203_blupdater")
    # C8: ch32v203_bl_updater_usbd / _usbfs; Monica V2: ch32v203_bl_updater_monica_lite_v2 / _std_v2.
    if(_ch32_chip STREQUAL "c8")
        set(CH32_UPDATER_NAME "ch32v203_bl_updater_${AFFINE_BOOT_CH32_USB}")
    else()
        set(CH32_UPDATER_NAME "ch32v203_bl_updater_${AFFINE_CH32_BOARD}")
    endif()
    set(CH32_UPDATER_IMAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/ch32-updater-image")
    set(AFFINE_CH32_UPDATER_CURRENT_BIN "" CACHE FILEPATH "Optional strict deployed-image BIN (paired with CURRENT_ELF)")
    set(AFFINE_CH32_UPDATER_CURRENT_ELF "" CACHE FILEPATH "Optional strict reference ELF proving identity and variant")
    if(AFFINE_CH32_UPDATER_CURRENT_BIN OR AFFINE_CH32_UPDATER_CURRENT_ELF)
        if(NOT AFFINE_CH32_UPDATER_CURRENT_BIN OR NOT AFFINE_CH32_UPDATER_CURRENT_ELF)
            message(FATAL_ERROR "Supply both AFFINE_CH32_UPDATER_CURRENT_BIN and _CURRENT_ELF")
        endif()
        set(_ch32_current_args --current-bin "${AFFINE_CH32_UPDATER_CURRENT_BIN}" --current-elf "${AFFINE_CH32_UPDATER_CURRENT_ELF}")
        set(_ch32_current_depends "${AFFINE_CH32_UPDATER_CURRENT_BIN}" "${AFFINE_CH32_UPDATER_CURRENT_ELF}")
    else()
        set(_ch32_current_args)
        set(_ch32_current_depends)
    endif()
    add_custom_command(
        OUTPUT "${CH32_UPDATER_IMAGE_DIR}/updater_image.c" "${CH32_UPDATER_IMAGE_DIR}/updater_image.h"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_updater_image.py"
            --bin "${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin" --elf $<TARGET_FILE:bootloader_ch32v203>
            --variant "${AFFINE_BOOT_CH32_USB}" --chip "${_ch32_chip}" --out "${CH32_UPDATER_IMAGE_DIR}" ${_ch32_current_args}
        DEPENDS bootloader_ch32v203 "${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_updater_image.py" ${_ch32_current_depends})
    # Unmodified SDK D6 startup: app main is U-mode, SW_Handler performs the update in M-mode.
    set(CH32_UPDATER_STARTUP "${CMAKE_CURRENT_BINARY_DIR}/ch32-updater-startup.S")
    configure_file("${CH32_SRC}/Startup/startup_ch32v20x_D6.S" "${CH32_UPDATER_STARTUP}" COPYONLY)
    add_executable(${CH32_UPDATER_NAME} EXCLUDE_FROM_ALL
        "${CH32_UPDATER_DIR}/main.c" "${CH32_UPDATER_IMAGE_DIR}/updater_image.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_updater.c"
        src/boot_protocol.c src/boot_crypto.c "${CH32_TARGET_DIR}/runtime.c"
        "${CH32_UPDATER_STARTUP}"
        "${CH32_SRC}/Peripheral/src/ch32v20x_flash.c" "${CH32_SRC}/Peripheral/src/ch32v20x_rcc.c")
    # Standard GCC software interrupt frames require the bootloader's non-nesting ABI.
    file(READ "${CH32_UPDATER_STARTUP}" _ch32_app_startup)
    string(REPLACE "li t0, 0x3" "li t0, 0x0" _ch32_app_startup "${_ch32_app_startup}")
    file(WRITE "${CH32_UPDATER_STARTUP}" "${_ch32_app_startup}")
    target_include_directories(${CH32_UPDATER_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CH32_UPDATER_IMAGE_DIR}" "${CH32_TARGET_DIR}")
    target_include_directories(${CH32_UPDATER_NAME} SYSTEM PRIVATE "${CH32_SRC}/Peripheral/inc" "${CH32_SRC}/Core")
    if(_ch32_chip STREQUAL "c8")
        target_compile_definitions(${CH32_UPDATER_NAME} PRIVATE CH32V20x_D6 HSE_VALUE=${AFFINE_CH32_HSE_HZ}
            AFFINE_CH32_USBFS=${_ch32_usbfs})
    else()
        # Same 0x6000 link address and 32 KiB bound: the updater stays in the
        # 64 KiB zero-wait area, whatever the larger F8 app slot allows.
        target_compile_definitions(${CH32_UPDATER_NAME} PRIVATE CH32V20x_D6 AFFINE_CH32_USBFS=0
            AFFINE_CH32_F8=1 AFFINE_CH32_BOARD_ID=${_ch32_board_id})
    endif()
    set_property(TARGET ${CH32_UPDATER_NAME} PROPERTY C_EXTENSIONS ON)
    target_compile_options(${CH32_UPDATER_NAME} PRIVATE
        -march=rv32imac_zicsr_zifencei -mabi=ilp32 -msmall-data-limit=0 -Os
        -ffreestanding -fno-builtin -ffunction-sections -fdata-sections
        -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra)
    target_link_options(${CH32_UPDATER_NAME} PRIVATE
        -march=rv32imc -mabi=ilp32 -nostdlib -T${CH32_UPDATER_DIR}/CH32V203C8_UPDATER.ld
        -Wl,--gc-sections -Wl,-Map=${CMAKE_BINARY_DIR}/${CH32_UPDATER_NAME}.map)
    target_link_libraries(${CH32_UPDATER_NAME} PRIVATE gcc)
    add_custom_command(TARGET ${CH32_UPDATER_NAME} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${CH32_UPDATER_NAME}>
            "${CMAKE_BINARY_DIR}/${CH32_UPDATER_NAME}.bin")
endif()
