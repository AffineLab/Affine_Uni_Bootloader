#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
cd "${ROOT_DIR}"
case "${1:-}" in
    "") build_only=0 ;;
    --build-only) build_only=1 ;;
    *) echo "Usage: tools/ci_esp32s3.sh [--build-only]" >&2; exit 2 ;;
esac
# shellcheck source=tools/esp32s3-env.sh
source tools/esp32s3-env.sh

root="${BUILD_ROOT:-build-ci}/esp32s3"
mkdir -p "$root"
T="$(idf_path targets/esp32s3)"
B="$(idf_path "$root")"
agent="$B/agent/affine_esp32s3_agent.bin"
updater="$B/blupdater/affine_esp32s3_bl_updater.bin"

idf -C "$T/agent" -B "$B/agent" -D "SDKCONFIG=$B/agent/sdkconfig" build size
idf -C "$T/blupdater" -B "$B/blupdater" -D "SDKCONFIG=$B/blupdater/sdkconfig" \
    -D "AFFINE_ESP32S3_AGENT_BIN=$agent" build size
python3 tools/check_esp32s3_updater.py "$B/blupdater" "$agent"
if grep -q 'CONFIG_AFFINE_AGENT_LOG_CDC 1' "$B/agent/config/sdkconfig.h"; then
    echo "release firmware has the test-only log CDC enabled" >&2
    exit 1
fi
python3 - "$agent" "$updater" <<'PY'
import pathlib
import sys

for path, limit in zip(map(pathlib.Path, sys.argv[1:]), (0x100000, 0x400000)):
    length = path.stat().st_size
    print(f"{path.name}: {length} bytes / {limit} bytes; {limit - length} bytes free")
    if length <= 0 or length > limit:
        raise SystemExit(f"{path.name} exceeds its partition or is empty")
PY
if [ "$build_only" = 1 ]; then exit 0; fi

idf -C "$T/test_app" -B "$B/test_app" -D "SDKCONFIG=$B/test_app/sdkconfig" build size
idf -C "$T/agent" -B "$B/agent-logcdc" -D "SDKCONFIG=$B/agent-logcdc/sdkconfig" \
    -D "SDKCONFIG_DEFAULTS=$T/sdkconfig.defaults;$T/agent/sdkconfig.defaults;$T/agent/sdkconfig.logcdc" build
grep -q '^CONFIG_AFFINE_AGENT_LOG_CDC=y' "$B/agent-logcdc/sdkconfig"
idf -C "$T/test_app" -B "$B/test-app-crash" -D "SDKCONFIG=$B/test-app-crash/sdkconfig" \
    -D "SDKCONFIG_DEFAULTS=$T/sdkconfig.defaults;$T/test_app/sdkconfig.crash" build
grep -q '^CONFIG_AFFINE_TEST_CRASH=y' "$B/test-app-crash/sdkconfig"
python3 - "$B/test_app/affine_esp32s3_test_app.bin" <<'PY'
import pathlib
import sys

size = pathlib.Path(sys.argv[1]).stat().st_size
print(f"ESP32-S3 test app: {size} bytes / 4194304 bytes; {4194304 - size} bytes free")
if not 0 < size <= 4194304:
    raise SystemExit("test app does not fit ota_0")
PY

SMOKE_DIR="${BUILD_ROOT:-build-ci}/esp32s3-manifest-smoke"
mkdir -p "${SMOKE_DIR}"
KEY_PATH="${SMOKE_DIR}/manifest-test-rsa.pem"
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out "${KEY_PATH}" >/dev/null 2>&1
IMAGE_PATH="$B/test_app/affine_esp32s3_test_app.bin"

# Offline packaging checks only: COM0 is a placeholder; --dry-run opens no port.
python3 tools/boot_test.py COM0 flash "${IMAGE_PATH}" --dry-run \
    --target-id 0x45533353 --manifest-key "${KEY_PATH}" \
    --manifest-out "${SMOKE_DIR}/signed.manifest"
python3 tools/boot_test.py COM0 flash "${IMAGE_PATH}" --dry-run \
    --target-id 0x45533353 --manifest-key "${KEY_PATH}" --anti-rollback \
    --manifest-out "${SMOKE_DIR}/signed-anti-rollback.manifest"
python3 tools/boot_test.py COM0 flash "${IMAGE_PATH}" --dry-run \
    --target-id 0x45533353 --manifest-key "${KEY_PATH}" --encrypted --anti-rollback \
    --manifest-nonce 000102030405060708090A0B0C0D0E0F \
    --manifest-out "${SMOKE_DIR}/signed-encrypted-anti-rollback.manifest"
