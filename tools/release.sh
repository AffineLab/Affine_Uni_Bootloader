#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

BUILD_ROOT="${BUILD_ROOT:-build-release}"
DIST_DIR="${DIST_DIR:-dist/release}"
RELEASE_VERSION="${AFFINE_RELEASE_VERSION:-${GITHUB_REF_NAME:-local}}"
BOOTLOADER_SIZE_LIMIT=24576
BOOTLOADER_SIZE_WARN=23552
PRODUCTION_REQUIRE_ANTI_ROLLBACK="${AFFINE_RELEASE_PRODUCTION_REQUIRE_ANTI_ROLLBACK:-0}"

cmake_common=(
    -G Ninja
    -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi-gcc.cmake
)

bool_value() {
    case "${1:-}" in
        1|ON|on|TRUE|true|YES|yes) echo 1 ;;
        *) echo 0 ;;
    esac
}

source tools/ci-common.sh

write_secret_file() {
    local value="$1"
    local path="$2"

    umask 077
    printf '%s\n' "${value}" > "${path}"
}

extract_public_key() {
    local input_path="$1"
    local output_path="$2"

    if openssl rsa -pubin -in "${input_path}" -pubout -out "${output_path}" >/dev/null 2>&1; then
        return 0
    fi

    openssl rsa -in "${input_path}" -pubout -out "${output_path}" >/dev/null 2>&1
}

prepare_production_keys() {
    local key_dir="${BUILD_ROOT}/keys"
    local input_key_path="${AFFINE_BOOT_RELEASE_PUBLIC_KEY_FILE:-}"
    local public_key_path="${key_dir}/production_public_key.pem"
    local generated_header="${key_dir}/boot_keys_release.h"
    local aes_key="${AFFINE_BOOT_RELEASE_AES128_KEY_HEX:-}"

    mkdir -p "${key_dir}"

    if [ -z "${input_key_path}" ]; then
        if [ -z "${AFFINE_BOOT_RELEASE_PUBLIC_KEY_PEM:-}" ]; then
            echo "AFFINE_BOOT_RELEASE_PUBLIC_KEY_FILE or AFFINE_BOOT_RELEASE_PUBLIC_KEY_PEM is required for production builds" >&2
            return 1
        fi
        input_key_path="${key_dir}/release_public_key_input.pem"
        write_secret_file "${AFFINE_BOOT_RELEASE_PUBLIC_KEY_PEM}" "${input_key_path}"
    fi

    if [ -z "${aes_key}" ]; then
        echo "AFFINE_BOOT_RELEASE_AES128_KEY_HEX is required for production builds" >&2
        return 1
    fi

    extract_public_key "${input_key_path}" "${public_key_path}"
    python3 tools/generate_boot_keys_header.py \
        --public-key "${public_key_path}" \
        --aes-key-hex "${aes_key}" \
        --out "${generated_header}"

    cp "${public_key_path}" "${DIST_DIR}/production_public_key.pem"
    printf '%s\n' "${generated_header}"
}

build_production() {
    local target="$1"
    local cmake_flag="$2"
    local stem="bootloader_$target" build_dir="$BUILD_ROOT/$target-production"
    local production="${stem}_production" board transport
    local require_anti
    require_anti="$(bool_value "$PRODUCTION_REQUIRE_ANTI_ROLLBACK")"
    if [ "$target" = stm32h503 ]; then require_anti=1; fi
    shift 2
    cmake -S . -B "$build_dir" "${cmake_common[@]}" "${cmake_flag}=ON" \
        -DAFFINE_BOOT_ALLOW_UNSIGNED_UPDATES=OFF -DAFFINE_BOOT_REQUIRE_SIGNED_UPDATES=ON \
        -DAFFINE_BOOT_ALLOW_OPTIONAL_ANTI_ROLLBACK=ON \
        "-DAFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED=$require_anti" \
        -DAFFINE_BOOT_PRESERVE_SECURITY_STATE_ON_CLEAR_METADATA=1 \
        "-DAFFINE_BOOT_KEYS_HEADER=$production_key_header"
    ninja -C "$build_dir" "$stem"
    copy_firmware "$build_dir" "$stem" "$production" bin elf map
    if [ "$target" = stm32f072 ]; then
        check_f072_size "$build_dir/$stem"
        for board in "$@"; do
            for transport in usb uart dual; do
                python3 tools/provision.py "$DIST_DIR/$production.bin" --board "$board" \
                    --transport "$transport" -o "$DIST_DIR/${production}_${board}_${transport}.bin"
            done
        done
    else
        check_size "$target production" "$DIST_DIR/$production.bin"
        for board in "$@"; do
            python3 tools/provision.py "$DIST_DIR/$production.bin" --board "$board" \
                -o "$DIST_DIR/${production}_${board}.bin"
        done
    fi
}

copy_firmware() {
    local source="$1" stem="$2" destination="$3"
    shift 3
    local kind
    for kind in "$@"; do
        cp "${source}/${stem}.${kind}" "${DIST_DIR}/${destination}.${kind}"
    done
}

package_updaters() {
    local firmware="$BUILD_ROOT/firmware"
    local idf_root="$BUILD_ROOT/idf"
    BUILD_ROOT="$firmware" bash tools/ci.sh --build-only
    local per_chip="$firmware/per-chip" dir file
    for file in "$per_chip/artifacts/"*; do
        case "${file##*/}" in
            rp2350_test_app.*) continue ;;
        esac
        cp "$file" "$DIST_DIR/"
    done
    for dir in "$per_chip"/{stm32f072,stm32g431,stm32h503,at32f405,ch32v203,ch32v203-f8,rp2350}; do
        for file in "$dir"/*.{elf,map} "$dir"/blupdater/*.{elf,map}; do
            [ -f "$file" ] || continue
            case "${dir##*/}/${file##*/}" in
                ch32v203-f8/bootloader_ch32v203.*) cp "$file" "$DIST_DIR/bootloader_ch32v203_f8.${file##*.}" ;;
                *) cp "$file" "$DIST_DIR/" ;;
            esac
        done
    done
    if [ "${AFFINE_ESP32S3_DOCKER:-0}" = 1 ]; then
        local relative
        relative="$(realpath -m "$idf_root")"
        relative="${relative#"$ROOT_DIR/"}"
        mkdir -p "$idf_root/component-cache"
        docker run --rm --user "$(id -u):$(id -g)" -v "$ROOT_DIR:/repo" -w /repo \
            -e "BUILD_ROOT=$relative" -e "IDF_COMPONENT_CACHE_PATH=/repo/$relative/component-cache" \
            espressif/idf:v6.1.1 bash tools/ci_esp32s3.sh --build-only
    else
        BUILD_ROOT="$idf_root" bash tools/ci_esp32s3.sh --build-only
    fi
    python3 tools/package_esp32s3_release.py "$idf_root/esp32s3" "$DIST_DIR"
}

write_release_metadata() {
    local commit
    commit="$(git rev-parse --short=12 HEAD 2>/dev/null || printf unknown)"
    python3 tools/write_release_manifest.py "$DIST_DIR" "$RELEASE_VERSION" "$commit" \
        "$(bool_value "$PRODUCTION_REQUIRE_ANTI_ROLLBACK")"
}

for dir in "$BUILD_ROOT" "$DIST_DIR"; do
    case "$(realpath -m "$dir")" in
        "$ROOT_DIR/"*) ;;
        *) echo "Release build and distribution directories must be inside the repository" >&2; exit 2 ;;
    esac
done
if [ "${AFFINE_ESP32S3_DOCKER:-0}" != 1 ] && [ -z "${IDF_PATH:-}" ]; then
    echo "Activate ESP-IDF v6.1.1 or set AFFINE_ESP32S3_DOCKER=1" >&2
    exit 2
fi
rm -rf "${BUILD_ROOT}" "${DIST_DIR}"
mkdir -p "${BUILD_ROOT}" "${DIST_DIR}"

production_key_header="$(prepare_production_keys)"

build_production stm32f072 -DAFFINE_BUILD_STM32F072 monica monica_lite_r1
build_production stm32g431 -DAFFINE_BUILD_STM32G431 mai
build_production stm32h503 -DAFFINE_BUILD_STM32H503 linnea keychip

package_updaters
write_release_metadata
(
    cd "${DIST_DIR}"
    sha256sum --check --quiet SHA256SUMS.txt
)

echo "Release artifacts written to ${DIST_DIR}"
