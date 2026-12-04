# Shared by CI and release after changing to the repository root.

boot_target_id() {
    python3 -c 'import sys; sys.path.insert(0, "tools"); from boot_ids import target_id; print(target_id(sys.argv[1]))' "$1"
}

check_f072_size() {
    local stem="$1"
    check_size STM32F072 "${stem}.bin" 24576 24576
    python3 tools/check_f072_size.py "${stem}.elf"
}

check_size() {
    local label="$1" path="$2"
    local limit="${3:-${BOOTLOADER_SIZE_LIMIT}}" warn="${4:-${BOOTLOADER_SIZE_WARN}}"
    local size
    size="$(stat -c '%s' "${path}")"
    echo "${label} size: ${size} bytes"
    if [ "${size}" -gt "${limit}" ]; then
        echo "${label} exceeds ${limit} byte bootloader limit" >&2
        return 1
    fi
    if [ "${size}" -gt "${warn}" ]; then
        echo "${label} is above warning threshold ${warn} bytes" >&2
    fi
}

manifest_smoke() {
    local image="$1" target="$2" output="$3"
    local key="${output}/manifest-test-rsa.pem"
    mkdir -p "${output}"
    openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out "${key}" >/dev/null 2>&1

    # --dry-run keeps COM0 a placeholder and opens no port.
    local flash=(python3 tools/boot_test.py COM0 flash "${image}" --dry-run --target-id "${target}" --manifest-key "${key}")
    "${flash[@]}" --manifest-out "${output}/signed.manifest"
    "${flash[@]}" --anti-rollback --manifest-out "${output}/signed-anti-rollback.manifest"
    "${flash[@]}" --encrypted --anti-rollback --manifest-nonce 000102030405060708090A0B0C0D0E0F \
        --manifest-out "${output}/signed-encrypted-anti-rollback.manifest"
}
