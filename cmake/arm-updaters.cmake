# Offset application updaters. Existing bootloader target flags/sources are unchanged.
function(affine_arm_updater family variant name cpu)
    set(updater_dir "${CMAKE_CURRENT_SOURCE_DIR}/targets/${family}_blupdater")
    set(image_dir "${CMAKE_BINARY_DIR}/${name}-image")
    if(family STREQUAL "at32f405")
        set(boot bootloader_at32f405)
        set(prefix AFFINE_AT32_UPDATER)
    else()
        set(boot bootloader_stm32h503)
        set(prefix AFFINE_H503_UPDATER)
    endif()
    set(${prefix}_CURRENT_BIN "" CACHE FILEPATH "Optional strict current bootloader BIN")
    set(${prefix}_CURRENT_ELF "" CACHE FILEPATH "Matching optional strict bootloader ELF")
    set(current_args)
    set(current_depends)
    if(${prefix}_CURRENT_BIN OR ${prefix}_CURRENT_ELF)
        if(NOT ${prefix}_CURRENT_BIN OR NOT ${prefix}_CURRENT_ELF)
            message(FATAL_ERROR "Supply both ${prefix}_CURRENT_BIN and _CURRENT_ELF")
        endif()
        set(current_args --current-bin "${${prefix}_CURRENT_BIN}" --current-elf "${${prefix}_CURRENT_ELF}")
        set(current_depends "${${prefix}_CURRENT_BIN}" "${${prefix}_CURRENT_ELF}")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    configure_file("${updater_dir}/updater.ld.in" "${CMAKE_BINARY_DIR}/${name}.ld" @ONLY)
    add_custom_command(
        OUTPUT "${image_dir}/updater_image.c" "${image_dir}/updater_image.h"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_updater_image.py"
            --target ${family} --variant ${variant} --bin "${CMAKE_BINARY_DIR}/${boot}.bin"
            --elf $<TARGET_FILE:${boot}> --out "${image_dir}" ${current_args}
        DEPENDS ${boot} "${CMAKE_BINARY_DIR}/${boot}.bin"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_updater_image.py" ${current_depends})
    add_executable(${name} EXCLUDE_FROM_ALL
        "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_updater_arm.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_updater_arm_startup.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_updater_arm_runtime.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/boot_updater.c"
        src/boot_protocol.c src/boot_crypto.c "${updater_dir}/flash.c"
        "${image_dir}/updater_image.c")
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/include" "${image_dir}")
    if(family STREQUAL "at32f405")
        target_include_directories(${name} PRIVATE "${AT32_TARGET_DIR}")
        target_include_directories(${name} SYSTEM PRIVATE ${AT32_SDK_INCLUDES})
        target_compile_definitions(${name} PRIVATE AFFINE_UPDATER_AT32 AT32F405CCT7)
        if(variant STREQUAL "otghs")
            target_compile_definitions(${name} PRIVATE AFFINE_AT32_USB_HS=1)
        else()
            target_compile_definitions(${name} PRIVATE AFFINE_AT32_USB_HS=0)
        endif()
    else()
        target_include_directories(${name} SYSTEM PRIVATE
            "${STM32H503_CUBE_DIR}/Drivers/CMSIS/Include"
            "${STM32H503_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32H5xx/Include")
        target_compile_definitions(${name} PRIVATE STM32H503xx)
        if(AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT)
            target_compile_definitions(${name} PRIVATE AFFINE_BOOT_H503_KEYCHIP_LAYOUT=1)
        endif()
    endif()
    target_compile_options(${name} PRIVATE ${cpu} -Os -ffreestanding -fno-builtin -fno-lto
        -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -Wall -Wextra -Werror)
    target_link_options(${name} PRIVATE ${cpu} -nostdlib
        "-T${CMAKE_BINARY_DIR}/${name}.ld" -Wl,--gc-sections "-Wl,-Map=${CMAKE_BINARY_DIR}/${name}.map")
    target_link_libraries(${name} PRIVATE gcc)
    add_custom_command(TARGET ${name} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${name}> "${CMAKE_BINARY_DIR}/${name}.bin"
        BYPRODUCTS "${CMAKE_BINARY_DIR}/${name}.bin")
endfunction()

if(AFFINE_BUILD_AT32F405)
    affine_arm_updater(at32f405 ${AFFINE_BOOT_AT32_USB} "at32f405_bl_updater_${AFFINE_BOOT_AT32_USB}"
        "-mcpu=cortex-m4;-mthumb;-mfpu=fpv4-sp-d16;-mfloat-abi=hard")
endif()
if(AFFINE_BUILD_STM32H503)
    if(AFFINE_BOOT_STM32H503_KEYCHIP_LAYOUT)
        set(H503_SLOT 40K)
        set(h503_variant keychip)
        set(h503_updater stm32h503_bl_updater_keychip)
    else()
        set(H503_SLOT 88K)
        set(h503_variant linnea)
        set(h503_updater stm32h503_bl_updater)
    endif()
    affine_arm_updater(stm32h503 ${h503_variant} ${h503_updater} "-mcpu=cortex-m33;-mthumb")
endif()
