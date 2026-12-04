# Sourced by ci.sh after resolving pinned SDKs.

per_chip="${BUILD_ROOT}/per-chip"
artifacts="${per_chip}/artifacts"
mkdir -p "$artifacts"

record_build() {
    local chip="$1" updater="$2"
    shift 2
    local directory="$per_chip/$chip"
    cmake_arm_build "$directory" "$updater" "$@"
    if [ "$chip" = stm32f072 ]; then
        check_f072_size "$directory/bootloader_$chip"
    else
        check_size "$chip per-chip" "$directory/bootloader_$chip.bin"
    fi
    cp "$directory/bootloader_$chip.bin" "$directory/$updater.bin" "$artifacts/"
}

provision() {
    local stem="$1" suffix="$2" board="$3"
    shift 3
    python3 tools/provision.py "$artifacts/$stem.bin" -o "$artifacts/${stem}_${suffix}.bin" --board "$board" "$@"
}

record_build stm32h503 stm32h503_bl_updater -DAFFINE_BUILD_STM32H503=ON
python3 tools/check_stm32h503_updater.py "$per_chip/stm32h503" linnea
provision bootloader_stm32h503 linnea linnea
if python3 tools/provision.py "$artifacts/bootloader_stm32h503.bin" --board keychip \
    -o "$per_chip/stm32h503/must-refuse-keychip.bin"; then
    echo "Default H503 image accepted Keychip provisioning" >&2; exit 1
fi

record_build stm32g431 g431_bl_updater -DAFFINE_BUILD_STM32G431=ON
python3 tools/check_stm32_updater.py "$per_chip/stm32g431" stm32g431
provision bootloader_stm32g431 mai mai

record_build stm32f072 stm32f072_bl_updater -DAFFINE_BUILD_STM32F072=ON
python3 tools/check_stm32_updater.py "$per_chip/stm32f072" stm32f072 --board monica --transport dual
ninja -C "$per_chip/stm32f072" stm32f072_lite_r1_migration
python3 tools/check_stm32_updater.py "$per_chip/stm32f072" lite-migration
cp "$per_chip/stm32f072/stm32f072_lite_r1_migration.bin" "$artifacts/"
for board in monica monica_lite_r1; do
    for transport in usb uart dual; do
        provision bootloader_stm32f072 "${board}_${transport}" "$board" --transport "$transport"
    done
done

record_build at32f405 at32f405_bl_updater -DAFFINE_BUILD_AT32F405=ON "-DAFFINE_AT32_SDK_DIR=$AFFINE_AT32_SDK_DIR"
python3 tools/check_at32f405_updater.py "$per_chip/at32f405" otgfs1
for usb in otgfs1 otghs; do provision bootloader_at32f405 "$usb" "$usb"; done

dir="$per_chip/ch32v203"
cmake -S . -B "$dir" -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/riscv-none-elf-gcc.cmake \
    -DAFFINE_BUILD_CH32V203=ON "-DAFFINE_CH32_SDK_DIR=$AFFINE_CH32_SDK_DIR"
cmake --build "$dir" --target ch32v203_bl_updater
check_size "CH32 merged per-chip" "$dir/bootloader_ch32v203.bin" 23500 23500
check_size "CH32 merged updater" "$dir/ch32v203_bl_updater.bin" 31744 31744
python3 tools/check_ch32.py "$dir"
python3 tools/check_ch32_updater.py "$dir" merged
cp "$dir"/{bootloader_ch32v203,ch32v203_bl_updater}.bin "$artifacts/"
for usb in usbd usbfs; do provision bootloader_ch32v203 "${usb}_ref" "$usb"; done

dir="$per_chip/ch32v203-f8"
cmake -S . -B "$dir" -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/riscv-none-elf-gcc.cmake \
    -DAFFINE_BUILD_CH32V203=ON -DAFFINE_CH32_F8=ON "-DAFFINE_CH32_SDK_DIR=$AFFINE_CH32_SDK_DIR"
cmake --build "$dir" --target ch32v203_f8_bl_updater
check_size "CH32 F8 per-chip" "$dir/bootloader_ch32v203.bin" 23552 23552
python3 tools/check_ch32.py "$dir"
python3 tools/check_ch32_updater.py "$dir" usbd
cp "$dir/bootloader_ch32v203.bin" "$artifacts/bootloader_ch32v203_f8.bin"
cp "$dir/ch32v203_f8_bl_updater.bin" "$artifacts/"
for board in monica_lite_v2 monica_std_v2; do provision bootloader_ch32v203_f8 "$board" "$board"; done

dir="$per_chip/rp2350"
cmake -S targets/rp2350 -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
    "-DPICO_SDK_PATH=$PICO_SDK_PATH" "-Dpicotool_DIR=$picotool_DIR"
cmake --build "$dir" --target rp2350_bl_updater rp2350_test_app
check_size "RP2350 per-chip" "$dir/bootloader_rp2350.bin" 28672 27648
python3 tools/check_rp2350.py "$dir"
python3 tools/check_rp2350_updater.py "$dir" pico2
cp "$dir"/bootloader_rp2350.{bin,uf2} "$dir"/blupdater/rp2350_bl_updater.{bin,uf2} \
    "$dir"/test_app/rp2350_test_app.{bin,uf2} "$artifacts/"
for board in pico2 rp2354; do
    provision bootloader_rp2350 "$board" "$board" --uf2 "$artifacts/bootloader_rp2350.uf2"
done
