#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

BUILD_ROOT="${BUILD_ROOT:-build-release}"
DIST_DIR="${DIST_DIR:-dist/release}"
RELEASE_VERSION="${AFFINE_RELEASE_VERSION:-${GITHUB_REF_NAME:-local}}"
BOOTLOADER_SIZE_LIMIT="${BOOTLOADER_SIZE_LIMIT:-24576}"
BOOTLOADER_SIZE_WARN="${BOOTLOADER_SIZE_WARN:-22528}"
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

check_size() {
    local label="$1"
    local path="$2"
    local size

    size="$(stat -c '%s' "${path}")"
    echo "${label} size: ${size} bytes"

    if [ "${size}" -gt "${BOOTLOADER_SIZE_LIMIT}" ]; then
        echo "${label} exceeds ${BOOTLOADER_SIZE_LIMIT} byte bootloader limit" >&2
        return 1
    fi

    if [ "${size}" -gt "${BOOTLOADER_SIZE_WARN}" ]; then
        echo "${label} is above warning threshold ${BOOTLOADER_SIZE_WARN} bytes" >&2
    fi
}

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

build_target_variant() {
    local target="$1"
    local cmake_flag="$2"
    local ninja_target="$3"
    local variant="$4"
    local allow_unsigned="$5"
    local require_signed="$6"
    local allow_optional_anti="$7"
    local require_anti="$8"
    local key_header="${9:-}"
    local build_dir="${BUILD_ROOT}/${target}-${variant}"
    local output_base="bootloader_${target}_${variant}"

    local cmake_args=(
        "${cmake_common[@]}"
        "${cmake_flag}=ON"
        -DAFFINE_BOOT_ALLOW_UNSIGNED_UPDATES="${allow_unsigned}"
        -DAFFINE_BOOT_REQUIRE_SIGNED_UPDATES="${require_signed}"
        -DAFFINE_BOOT_ALLOW_OPTIONAL_ANTI_ROLLBACK="${allow_optional_anti}"
        -DAFFINE_BOOT_REQUIRE_ANTI_ROLLBACK_FOR_SIGNED="${require_anti}"
        -DAFFINE_BOOT_PRESERVE_SECURITY_STATE_ON_CLEAR_METADATA=1
    )

    if [ -n "${key_header}" ]; then
        cmake_args+=(-DAFFINE_BOOT_KEYS_HEADER="${key_header}")
    fi

    cmake -S . -B "${build_dir}" "${cmake_args[@]}"
    ninja -C "${build_dir}" "${ninja_target}"

    cp "${build_dir}/${ninja_target}.bin" "${DIST_DIR}/${output_base}.bin"
    cp "${build_dir}/${ninja_target}.elf" "${DIST_DIR}/${output_base}.elf"
    cp "${build_dir}/${ninja_target}.map" "${DIST_DIR}/${output_base}.map"
    check_size "${target}-${variant}" "${DIST_DIR}/${output_base}.bin"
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
    local esp="${AFFINE_ESP32S3_BUILD_ROOT:-}"
    BUILD_ROOT="$firmware" bash tools/ci.sh --build-only
    copy_firmware "$firmware/stm32g431" g431_bl_updater g431_bl_updater bin elf map
    copy_firmware "$firmware/stm32h503" stm32h503_bl_updater stm32h503_bl_updater bin elf map
    copy_firmware "$firmware/stm32h503-keychip" bootloader_stm32h503 bootloader_stm32h503_keychip bin elf map
    copy_firmware "$firmware/stm32h503-keychip" stm32h503_bl_updater_keychip stm32h503_bl_updater_keychip bin elf map

    local board transport variant dir updater
    for transport in usb uart dual; do
        for board in monica monica_lite_r1; do
            if [ "$board" = monica_lite_r1 ]; then
                dir="$firmware/stm32f072-monica-lite-r1-$transport"
                copy_firmware "$dir" bootloader_stm32f072_stamped "bootloader_stm32f072_${board}_${transport}_stamped" bin
                copy_firmware "$dir" bootloader_stm32f072 "bootloader_stm32f072_${board}_${transport}" elf map
            else
                dir="$firmware/stm32f072"
                if [ "$transport" != usb ]; then dir+="-$transport"; fi
                copy_firmware "$dir" bootloader_stm32f072 "bootloader_stm32f072_${board}_${transport}" bin elf map
            fi
            updater="stm32f072_bl_updater_${board}_${transport}"
            copy_firmware "$dir" "$updater" "$updater" bin elf map
        done
    done
    for variant in otgfs1 otghs; do
        copy_firmware "$firmware/at32f405-$variant" bootloader_at32f405 "bootloader_at32f405_$variant" bin elf map
        updater="at32f405_bl_updater_$variant"
        copy_firmware "$firmware/at32f405-$variant" "$updater" "$updater" bin elf map
    done
    for variant in usbd usbfs; do
        copy_firmware "$firmware/ch32v203-$variant" bootloader_ch32v203 "bootloader_ch32v203_$variant" bin elf map
        updater="ch32v203_bl_updater_$variant"
        copy_firmware "$firmware/ch32v203-$variant" "$updater" "$updater" bin elf map
    done
    for board in pico2 rp2354; do
        copy_firmware "$firmware/rp2350-$board" bootloader_rp2350 "bootloader_rp2350_$board" bin uf2 elf
        updater="rp2350_bl_updater_$board"
        copy_firmware "$firmware/rp2350-$board/blupdater" "$updater" "$updater" bin uf2 elf
    done
    if [ -z "$esp" ]; then
        BUILD_ROOT="$BUILD_ROOT/idf" bash tools/ci_esp32s3.sh --build-only
        esp="$BUILD_ROOT/idf/esp32s3"
    fi
    python3 tools/check_esp32s3_updater.py "$esp/blupdater" "$esp/agent/affine_esp32s3_agent.bin"
    python3 tools/package_esp32s3_release.py "$esp" "$DIST_DIR"
}

write_release_metadata() {
    local commit
    commit="$(git rev-parse --short=12 HEAD 2>/dev/null || printf unknown)"

    python3 - "${DIST_DIR}" "${RELEASE_VERSION}" "${commit}" "${PRODUCTION_REQUIRE_ANTI_ROLLBACK}" <<'PY'
import hashlib
import json
import pathlib
import re
import sys

dist = pathlib.Path(sys.argv[1])
version = sys.argv[2]
commit = sys.argv[3]
production_require_anti = sys.argv[4] not in ("0", "OFF", "off", "false", "FALSE", "")
protocol_text = pathlib.Path("include/boot_protocol.h").read_text(encoding="utf-8")
match = re.search(r"#define\s+BOOT_PROTOCOL_VERSION\s+(0x[0-9A-Fa-f]+|\d+)", protocol_text)
protocol_version = match.group(1) if match else "unknown"

artifacts = []
target_identity = {
    "stm32f072": {
        "board": "Monica_NFC",
        "usb_pid": "0x52B2",
        "target_id": "0x46303732",
        "board_id": "0x4D4F4E43",
        "flash_layout_id": "0x46303741",
    },
    "stm32g431": {
        "board": "Mai",
        "usb_pid": "0x52B0",
        "target_id": "0x47343331",
        "board_id": "0x4D414931",
        "flash_layout_id": "0x47343341",
    },
    "stm32h503": {
        "board": "LinneaPro",
        "usb_pid": "0x52B1",
        "target_id": "0x48353033",
        "board_id": "0x4C504835",
        "flash_layout_id": "0x48353041",
    },
}
for path in sorted(dist.rglob("*")):
    if not path.is_file() or path.name == "production_public_key.pem":
        continue
    data = path.read_bytes()
    match = re.match(r"bootloader_(stm32f072|stm32g431|stm32h503)_(unsigned|production)\.(bin|elf|map)$", path.name)
    if not match:
        artifacts.append({
            "file": path.relative_to(dist).as_posix(),
            "kind": path.suffix.lstrip("."),
            "bytes": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
        })
        continue
    target, variant, kind = match.groups()
    policy = {
        "allow_unsigned_updates": variant == "unsigned",
        "require_signed_updates": variant == "production",
        "allow_optional_anti_rollback": True,
        "require_anti_rollback_for_signed": production_require_anti if variant == "production" else False,
    }
    artifacts.append({
        "file": path.name,
        "target": target,
        "variant": variant,
        "kind": kind,
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "identity": target_identity[target],
        "policy": policy,
    })

public_key = dist / "production_public_key.pem"
manifest = {
    "release": version,
    "source_commit": commit,
    "protocol_version": protocol_version,
    "bootloader_size_limit": 24576,
    "production_public_key": {
        "file": public_key.name,
        "bytes": public_key.stat().st_size,
        "sha256": hashlib.sha256(public_key.read_bytes()).hexdigest(),
    },
    "artifacts": artifacts,
}
(dist / "RELEASE_MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
(dist / "SHA256SUMS.txt").write_text(
    "".join(f"{entry['sha256']}  {entry['file']}\n" for entry in
            [*artifacts, manifest["production_public_key"]]), encoding="utf-8", newline="\n")

rows = [
    "| Target | Variant | BIN | Size | SHA-256 |",
    "| --- | --- | --- | ---: | --- |",
]
for item in artifacts:
    if item["kind"] != "bin" or "target" not in item:
        continue
    rows.append(
        f"| `{item['target']}` | `{item['variant']}` | `{item['file']}` | "
        f"{item['bytes']} | `{item['sha256']}` |"
    )

identity_rows = [
    "| Target | Board | USB PID | Target ID | Board ID | Flash Layout ID |",
    "| --- | --- | --- | --- | --- | --- |",
]
for target, identity in target_identity.items():
    identity_rows.append(
        f"| `{target}` | `{identity['board']}` | `{identity['usb_pid']}` | "
        f"`{identity['target_id']}` | `{identity['board_id']}` | `{identity['flash_layout_id']}` |"
    )

notes = f"""# Affine Uni Bootloader {version}

Source commit: `{commit}`

Protocol version: `{protocol_version}`

Production public key: `{public_key.name}`

## Bootloader Binaries

{chr(10).join(rows)}

## Variants

- `unsigned`: allows unsigned updates and signed manifest updates. Use for development, bring-up, and recovery-friendly deployments.
- `production`: requires signed manifest updates and rejects unsigned committed applications. Anti-rollback is {"required for every signed update" if production_require_anti else "available when requested by the signed manifest"}.

## Bootloader updater applications

Select the exact board, layout and transport. The supplied updaters carry the
default-policy bootloaders. For a production installation, build a capsule with
the intended production policy and keys before distribution.

The ESP32-S3 factory set is in `esp32s3/` and `esp32s3_factory.zip`. Its IDF
offsets and file paths are in `flasher_args.json`. Install the ESP32-S3 updater
BIN through Uni at `ota_0`; its IDF build's factory flash recipe is for build
validation only.

## Device Identity

USB product string: `Affine Uni Bootloader`

{chr(10).join(identity_rows)}

## Flash Layout

- STM32F072 bootloader: `0x08000000`-`0x08005FFF`; app slot starts at `0x08006000`.
- STM32G431 bootloader: `0x08000000`-`0x08005FFF`; app slot starts at `0x08006000`.
- STM32H503 bootloader: `0x08000000`-`0x08005FFF`; app slot starts at `0x08006000`.

See `RELEASE_MANIFEST.json` and `SHA256SUMS.txt` for machine-readable metadata.
"""
(dist / "RELEASE_NOTES.md").write_text(notes, encoding="utf-8")
PY
}

for dir in "$BUILD_ROOT" "$DIST_DIR"; do
    case "$(realpath -m "$dir")" in
        "$ROOT_DIR/"*) ;;
        *) echo "Release build and distribution directories must be inside the repository" >&2; exit 2 ;;
    esac
done
if [ -z "${AFFINE_ESP32S3_BUILD_ROOT:-}" ] && [ -z "${IDF_PATH:-}" ]; then
    echo "Set IDF_PATH to ESP-IDF v6.1.1 or supply AFFINE_ESP32S3_BUILD_ROOT from tools/ci_esp32s3.sh" >&2
    exit 2
fi
if [ -n "${AFFINE_ESP32S3_BUILD_ROOT:-}" ]; then
    case "$(realpath -m "$AFFINE_ESP32S3_BUILD_ROOT")/" in
        "$(realpath -m "$BUILD_ROOT")/"*|"$(realpath -m "$DIST_DIR")/"*)
            echo "Put the prebuilt ESP32-S3 inputs outside BUILD_ROOT and DIST_DIR" >&2
            exit 2
            ;;
    esac
fi
rm -rf "${BUILD_ROOT}" "${DIST_DIR}"
mkdir -p "${BUILD_ROOT}" "${DIST_DIR}"

production_key_header="$(prepare_production_keys)"

build_target_variant stm32f072 -DAFFINE_BUILD_STM32F072 bootloader_stm32f072 unsigned 1 0 1 0
build_target_variant stm32g431 -DAFFINE_BUILD_STM32G431 bootloader_stm32g431 unsigned 1 0 1 0
build_target_variant stm32h503 -DAFFINE_BUILD_STM32H503 bootloader_stm32h503 unsigned 1 0 1 0

build_target_variant stm32f072 -DAFFINE_BUILD_STM32F072 bootloader_stm32f072 production 0 1 1 "$(bool_value "${PRODUCTION_REQUIRE_ANTI_ROLLBACK}")" "${production_key_header}"
build_target_variant stm32g431 -DAFFINE_BUILD_STM32G431 bootloader_stm32g431 production 0 1 1 "$(bool_value "${PRODUCTION_REQUIRE_ANTI_ROLLBACK}")" "${production_key_header}"
build_target_variant stm32h503 -DAFFINE_BUILD_STM32H503 bootloader_stm32h503 production 0 1 1 "$(bool_value "${PRODUCTION_REQUIRE_ANTI_ROLLBACK}")" "${production_key_header}"

package_updaters
write_release_metadata
(
    cd "${DIST_DIR}"
    sha256sum --check --quiet SHA256SUMS.txt
)

echo "Release artifacts written to ${DIST_DIR}"
