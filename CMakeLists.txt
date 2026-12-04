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

option(AFFINE_PER_CHIP_BOOTLOADER "Enable provisioned board records" ON)
if(NOT AFFINE_PER_CHIP_BOOTLOADER)
    add_compile_definitions(AFFINE_LEGACY_IDS=1)
endif()
function(affine_board_record target chip peripheral)
    if(AFFINE_PER_CHIP_BOOTLOADER)
        target_sources(${target} PRIVATE targets/common/boot_board_platform.c targets/common/boot_board_record.c)
        target_compile_definitions(${target} PRIVATE AFFINE_PER_CHIP_BOARD=1
            "AFFINE_BOARD_CHIP=${chip}" "AFFINE_BOARD_PERIPHERAL=${peripheral}")
    endif()
endfunction()

option(AFFINE_BUILD_CH32V203 "Build CH32V203 C8 RISC-V bootloader" OFF)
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

    affine_require_existing_path("${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver"
        "STM32G431 HAL driver directory")
    affine_require_existing_path("${STM32G431_CUBE_DIR}/Core/Startup/startup_stm32g431cbux.s"
        "STM32G431 startup file")

    add_executable(bootloader_stm32g431
        src/boot_protocol.c
        src/boot_crypto.c
        src/boot_image.c
        src/boot_security.c
        src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES}
        ${STM32G431_TARGET_DIR}/main.c
        ${STM32G431_TARGET_DIR}/usb.c
        ${STM32G431_TARGET_DIR}/boot_platform_stm32g431.c
        ${STM32G431_TARGET_DIR}/boot_guard_stm32g431.c
        targets/common/stm32_libc_stub.c
        ${STM32G431_TARGET_DIR}/stm32g4xx_it.c
        targets/common/stm32_tick.c
        ${STM32G431_CUBE_DIR}/Core/Src/system_stm32g4xx.c
        ${STM32G431_TARGET_DIR}/startup_stm32g431cbux_guarded.s
        targets/common/stm32_usb_pma.c
        targets/common/stm32_usb_pcd.c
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

    affine_board_record(bootloader_stm32g431 BOOT_TARGET_ID_STM32G431 0)
    target_compile_definitions(bootloader_stm32g431 PRIVATE
        AFFINE_BOOT_FIXED_ERASE_SIZE=4096U AFFINE_BOOT_FIXED_WRITE_SIZE=8U)

    target_include_directories(bootloader_stm32g431 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${STM32G431_TARGET_DIR}
        ${STM32G431_CUBE_DIR}/Core/Inc
        ${STM32G431_CUBE_DIR}/Drivers/STM32G4xx_HAL_Driver/Inc
        ${STM32G431_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32G431_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32G4xx/Include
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

endif()

if(AFFINE_BUILD_STM32F072)
    if(AFFINE_PER_CHIP_BOOTLOADER)
        set(AFFINE_BOOT_TRANSPORT dual)
        set(AFFINE_BOOT_F072_BOARD monica)
    endif()
    set(STM32F072_CUBE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stm32cube_f0")
    set(STM32F072_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/stm32f072")

    affine_require_existing_path("${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver"
        "STM32F072 HAL driver directory")
    affine_require_existing_path("${STM32F072_CUBE_DIR}/Core/Startup/startup_stm32f072cbtx.s"
        "STM32F072 startup file")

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

    if(AFFINE_PER_CHIP_BOOTLOADER)
        set(STM32F072_STARTUP ${STM32F072_CUBE_DIR}/Core/Startup/startup_stm32f072cbtx.s)
        set(STM32F072_LINKER_SCRIPT ${STM32F072_TARGET_DIR}/STM32F072CBTX_PER_CHIP.ld)
        set(STM32F072_BOARD_SOURCES ${STM32F072_TARGET_DIR}/boot_guard_trailer.c)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(STM32F072_STAMP_TRAILER
            COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_boot_guard.py"
                $<TARGET_FILE:bootloader_stm32f072> "${CMAKE_BINARY_DIR}/bootloader_stm32f072.bin" --trailer)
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
            targets/common/stm32_usb_pma.c
            targets/common/stm32_usb_pcd.c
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
        targets/common/stm32_libc_stub.c
        targets/common/stm32_tick.c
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

    affine_board_record(bootloader_stm32f072 BOOT_TARGET_ID_STM32F072 0)
    target_compile_definitions(bootloader_stm32f072 PRIVATE
        AFFINE_BOOT_FIXED_ERASE_SIZE=2048U AFFINE_BOOT_FIXED_WRITE_SIZE=2U)

    target_include_directories(bootloader_stm32f072 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${STM32F072_TARGET_DIR}
        ${STM32F072_CUBE_DIR}/Core/Inc
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Inc
        ${STM32F072_CUBE_DIR}/Drivers/STM32F0xx_HAL_Driver/Inc/Legacy
        ${STM32F072_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32F072_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32F0xx/Include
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
        targets/common/stm32_usb_pma.c
        PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter"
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
            ${STM32F072_STAMP_TRAILER}
            BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_stm32f072.bin
            COMMENT "Generating bootloader_stm32f072.bin"
        )
    endif()
endif()

if(AFFINE_BUILD_STM32H503)
    set(STM32H503_CUBE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stm32cube_h5")
    set(STM32H503_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/stm32h503")

    affine_require_existing_path("${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver"
        "STM32H503 HAL driver directory")
    affine_require_existing_path("${STM32H503_CUBE_DIR}/Core/Startup/startup_stm32h503cbtx.s"
        "STM32H503 startup file")

    add_executable(bootloader_stm32h503
        src/boot_protocol.c
        src/boot_crypto.c
        src/boot_image.c
        src/boot_security.c
        src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES}
        ${STM32H503_TARGET_DIR}/main.c
        ${STM32H503_TARGET_DIR}/usb.c
        targets/common/stm32_usb_pma.c
        targets/common/stm32_usb_pcd.c
        ${STM32H503_TARGET_DIR}/boot_platform_stm32h503.c
        ${STM32H503_TARGET_DIR}/baremetal_runtime.c
        ${STM32H503_TARGET_DIR}/stm32h5xx_it.c
        targets/common/stm32_tick.c
        ${STM32H503_CUBE_DIR}/Core/Src/system_stm32h5xx.c
        ${STM32H503_CUBE_DIR}/Core/Startup/startup_stm32h503cbtx.s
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

    affine_board_record(bootloader_stm32h503 BOOT_TARGET_ID_STM32H503 0)
    if(AFFINE_PER_CHIP_BOOTLOADER AND AFFINE_BOOT_KEYS_HEADER AND AFFINE_BOOT_REQUIRE_SIGNED_UPDATES
       AND AFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED AND AFFINE_BOOT_PRESERVE_SECURITY_STATE_ON_CLEAR_METADATA)
        target_compile_definitions(bootloader_stm32h503 PRIVATE AFFINE_H503_KEYCHIP_ENABLED=1)
    endif()
    target_compile_definitions(bootloader_stm32h503 PRIVATE
        AFFINE_BOOT_FIXED_ERASE_SIZE=8192U AFFINE_BOOT_FIXED_WRITE_SIZE=16U)

    target_include_directories(bootloader_stm32h503 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${STM32H503_TARGET_DIR}
        ${STM32H503_CUBE_DIR}/Core/Inc
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Inc
        ${STM32H503_CUBE_DIR}/Drivers/STM32H5xx_HAL_Driver/Inc/Legacy
        ${STM32H503_CUBE_DIR}/Drivers/CMSIS/Include
        ${STM32H503_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32H5xx/Include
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
    affine_board_record(bootloader_at32f405 BOOT_TARGET_ID_AT32F405 0)
    target_compile_definitions(bootloader_at32f405 PRIVATE
        AFFINE_BOOT_FIXED_ERASE_SIZE=2048U AFFINE_BOOT_FIXED_WRITE_SIZE=4U)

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
    option(AFFINE_CH32_F8 "Build for CH32V203F8U6 flash and USBD wiring" OFF)
    if(AFFINE_PER_CHIP_BOOTLOADER AND NOT AFFINE_CH32_F8)
        set(ch32_default_usb merged)
    else()
        set(ch32_default_usb usbd)
    endif()
    set(AFFINE_BOOT_CH32_USB "${ch32_default_usb}" CACHE STRING "CH32 USB peripheral: merged, usbd or usbfs")
    set_property(CACHE AFFINE_BOOT_CH32_USB PROPERTY STRINGS merged usbd usbfs)
    if(NOT AFFINE_BOOT_CH32_USB MATCHES "^(merged|usbd|usbfs)$" OR
       (AFFINE_BOOT_CH32_USB STREQUAL "merged" AND NOT AFFINE_PER_CHIP_BOOTLOADER))
        message(FATAL_ERROR "CH32 USB mode must be usbd or usbfs, or merged for a per-chip build")
    endif()
    if(AFFINE_CH32_F8 AND (NOT AFFINE_BOOT_CH32_USB STREQUAL "usbd" OR AFFINE_CH32_MEASURE_MERGE))
        message(FATAL_ERROR "CH32V203F8U6 supports only USBD")
    endif()
    set(AFFINE_CH32_HSE_HZ "8000000" CACHE STRING "CH32 HSE crystal frequency (Hz)")
    if(NOT AFFINE_CH32_HSE_HZ MATCHES "^[1-9][0-9]*$" OR AFFINE_CH32_HSE_HZ LESS 3000000 OR AFFINE_CH32_HSE_HZ GREATER 24000000)
        message(FATAL_ERROR "AFFINE_CH32_HSE_HZ must be an integer between 3000000 and 24000000")
    endif()
    math(EXPR _ch32_mul "48000000 / ${AFFINE_CH32_HSE_HZ}")
    math(EXPR _ch32_remainder "48000000 % ${AFFINE_CH32_HSE_HZ}")
    if(NOT _ch32_remainder EQUAL 0 OR _ch32_mul LESS 2 OR _ch32_mul GREATER 16)
        message(FATAL_ERROR "HSE must divide 48 MHz with a supported integer PLL multiplier 2..16")
    endif()
    set(CH32_TARGET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/targets/ch32v203")
    set(ch32_chip c8)
    set(ch32_flash ${CH32_TARGET_DIR}/flash.c)
    if(AFFINE_CH32_F8)
        set(ch32_chip f8)
        set(ch32_flash ${CH32_TARGET_DIR}/flash_f8.c ${CH32_TARGET_DIR}/system_f8.c ${CH32_TARGET_DIR}/sof_trim.c)
    endif()
    set(ch32_sdk_usb "${AFFINE_BOOT_CH32_USB}")
    if(AFFINE_BOOT_CH32_USB STREQUAL "merged")
        set(ch32_sdk_usb usbd)
    endif()
    include(cmake/ch32-sdk.cmake)
    option(AFFINE_CH32_MEASURE_MERGE "Link both CH32 USB controllers for size measurement only" OFF)
    set(ch32_usb_sources ${CH32_TARGET_DIR}/usb_${ch32_sdk_usb}.c)
    set(ch32_record_io "$<IF:$<STREQUAL:${AFFINE_BOOT_CH32_USB},usbfs>,2,1>")
    set(ch32_linker "${CH32_TARGET_DIR}/CH32V203C8_BOOTLOADER.ld")
    if(AFFINE_CH32_MEASURE_MERGE OR AFFINE_BOOT_CH32_USB STREQUAL "merged")
        if(NOT AFFINE_PER_CHIP_BOOTLOADER OR NOT ch32_sdk_usb STREQUAL "usbd")
            message(FATAL_ERROR "CH32 merged USB requires per-chip USBD SDK configuration")
        endif()
        set(ch32_record_io 0)
        set(ch32_usbfs_dir "${CH32_GENERATED}/usbfs")
        execute_process(COMMAND "${Python3_EXECUTABLE}"
            "${CH32_TARGET_DIR}/prepare_sdk.py" "${AFFINE_CH32_SDK_DIR}" "${ch32_usbfs_dir}" usbfs
            COMMAND_ERROR_IS_FATAL ANY)
        list(APPEND CH32_SDK_SOURCES "${ch32_usbfs_dir}/ch32v20x_usbfs_device.c")
        list(APPEND ch32_usb_sources "${CH32_TARGET_DIR}/usb_usbfs.c" "${CH32_TARGET_DIR}/usb_merged.c")
        foreach(peripheral usbd usbfs)
            foreach(operation init deinit ready send rx_arm)
                set_property(SOURCE "${CH32_TARGET_DIR}/usb_${peripheral}.c" APPEND PROPERTY COMPILE_DEFINITIONS
                    "boot_ch32_hw_${operation}=boot_ch32_${peripheral}_${operation}")
            endforeach()
        endforeach()
        # The measurement probe can exceed the merged release size limit.
        set(ch32_merged_limit 23500)
        if(AFFINE_CH32_MEASURE_MERGE)
            set(ch32_merged_limit 32K)
        endif()
        file(READ "${ch32_linker}" ch32_merged_linker)
        string(REPLACE "LENGTH = 24K" "LENGTH = ${ch32_merged_limit}" ch32_merged_linker "${ch32_merged_linker}")
        set(ch32_linker "${CMAKE_CURRENT_BINARY_DIR}/ch32-c8-merged.ld")
        file(WRITE "${ch32_linker}" "${ch32_merged_linker}")
    endif()
    add_executable(bootloader_ch32v203
        src/boot_protocol.c src/boot_crypto.c src/boot_image.c src/boot_security.c src/bootloader.c
        ${BOOT_TARGET_COMMON_SOURCES} ${CH32_SDK_SOURCES}
        ${CH32_TARGET_DIR}/jump_prepare.c ${CH32_TARGET_DIR}/main.c ${CH32_TARGET_DIR}/platform.c ${ch32_flash}
        ${CH32_TARGET_DIR}/usb_detach.c targets/common/freestanding_memory.c ${CH32_TARGET_DIR}/usb.c ${CH32_TARGET_DIR}/usb_irq.c
        ${ch32_usb_sources} ${CH32_TARGET_DIR}/usb_descriptors.c)
    set_source_files_properties(${CH32_SDK_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
    file(GLOB _ch32_target_sources CONFIGURE_DEPENDS "${CH32_TARGET_DIR}/*.c")
    set_source_files_properties(${_ch32_target_sources} PROPERTIES COMPILE_OPTIONS "-Werror")
    affine_board_record(bootloader_ch32v203 BOOT_TARGET_ID_CH32V203 "${ch32_record_io}")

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
    target_compile_definitions(bootloader_ch32v203 PRIVATE
        CH32V20x_D6 AFFINE_BOOT_CH32V203=1 AFFINE_CH32_USBFS=${_ch32_usbfs}
        HSE_VALUE=${AFFINE_CH32_HSE_HZ} AFFINE_CH32_PLL_MUL=RCC_PLLMul_${_ch32_mul})
    if(AFFINE_CH32_F8)
        target_compile_definitions(bootloader_ch32v203 PRIVATE AFFINE_CH32_F8=1)
    endif()
    if(AFFINE_CH32_MEASURE_MERGE OR AFFINE_BOOT_CH32_USB STREQUAL "merged")
        target_compile_definitions(bootloader_ch32v203 PRIVATE AFFINE_CH32_USB_MERGED=1)
        target_include_directories(bootloader_ch32v203 PRIVATE "${ch32_usbfs_dir}")
    endif()
    set_property(TARGET bootloader_ch32v203 PROPERTY C_EXTENSIONS ON)
    affine_apply_boot_policy(bootloader_ch32v203)
    target_compile_options(bootloader_ch32v203 PRIVATE
        -march=rv32imac_zicsr_zifencei -mabi=ilp32 -msmall-data-limit=0
        -Os -flto -ffreestanding -fno-builtin -ffunction-sections -fdata-sections
        -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra)
    set_source_files_properties(targets/common/freestanding_memory.c PROPERTIES COMPILE_OPTIONS "-fno-lto;-Werror")
    # Link rv32imc libgcc only; it is an ISA subset of the CH32. No libc.
    target_link_options(bootloader_ch32v203 PRIVATE
        -march=rv32imc -mabi=ilp32 -flto -nostdlib
        -T${ch32_linker} -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/bootloader_ch32v203.map)
    target_link_libraries(bootloader_ch32v203 PRIVATE gcc)
    add_custom_command(TARGET bootloader_ch32v203 POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:bootloader_ch32v203>
            ${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin
        BYPRODUCTS ${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin)
endif()

if(AFFINE_BUILD_CH32V203)
    set(CH32_UPDATER_DIR "${CH32_TARGET_DIR}/blupdater")
    if(AFFINE_PER_CHIP_BOOTLOADER)
        set(_ch32_board_args --per-chip)
        set(_ch32_board_sources targets/common/boot_board_record.c targets/common/boot_updater_board.c
            targets/common/boot_legacy_identity.c)
    endif()
    set(CH32_UPDATER_NAME "ch32v203_bl_updater_${AFFINE_BOOT_CH32_USB}")
    if(AFFINE_CH32_F8)
        set(CH32_UPDATER_NAME ch32v203_f8_bl_updater)
    elseif(AFFINE_BOOT_CH32_USB STREQUAL "merged")
        set(CH32_UPDATER_NAME ch32v203_bl_updater)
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
            --variant "${AFFINE_BOOT_CH32_USB}" --out "${CH32_UPDATER_IMAGE_DIR}" ${_ch32_current_args} ${_ch32_board_args}
        DEPENDS bootloader_ch32v203 "${CMAKE_BINARY_DIR}/bootloader_ch32v203.bin"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_updater_image.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/elf32.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_boot_guard.py" "${CMAKE_CURRENT_SOURCE_DIR}/tools/provision.py"
            ${_ch32_current_depends})
    # Unmodified SDK D6 startup: app main is U-mode, SW_Handler performs the update in M-mode.
    set(CH32_UPDATER_STARTUP "${CMAKE_CURRENT_BINARY_DIR}/ch32-updater-startup.S")
    configure_file("${CH32_SRC}/Startup/startup_ch32v20x_D6.S" "${CH32_UPDATER_STARTUP}" COPYONLY)
    add_executable(${CH32_UPDATER_NAME} EXCLUDE_FROM_ALL
        "${CH32_UPDATER_DIR}/main.c" "${CH32_UPDATER_IMAGE_DIR}/updater_image.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_updater.c"
        src/boot_protocol.c src/boot_crypto.c targets/common/freestanding_memory.c
        ${_ch32_board_sources}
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
    target_compile_definitions(${CH32_UPDATER_NAME} PRIVATE CH32V20x_D6 HSE_VALUE=${AFFINE_CH32_HSE_HZ}
        AFFINE_CH32_USBFS=${_ch32_usbfs})
    if(AFFINE_CH32_F8)
        target_compile_definitions(${CH32_UPDATER_NAME} PRIVATE AFFINE_CH32_F8=1)
    endif()
    if(AFFINE_PER_CHIP_BOOTLOADER)
        target_compile_definitions(${CH32_UPDATER_NAME} PRIVATE AFFINE_UPDATER_PER_CHIP=1)
    endif()
    if(AFFINE_BOOT_CH32_USB STREQUAL "merged")
        target_compile_definitions(${CH32_UPDATER_NAME} PRIVATE AFFINE_CH32_USB_MERGED=1)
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

include(cmake/arm-updaters.cmake)
include(cmake/stm32-updaters.cmake)
