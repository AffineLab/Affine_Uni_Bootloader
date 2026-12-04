#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
cd "${ROOT_DIR}"
case "${1:-}" in
    "") build_only=0 ;;
    --build-only) build_only=1 ;;
    *) echo "Usage: tools/ci_esp32s3.sh [--build-only]" >&2; exit 2 ;;
esac
source tools/esp32s3-env.sh
source tools/ci-common.sh

root="${BUILD_ROOT:-build-ci}/esp32s3"
mkdir -p "$root"
T="$(idf_path targets/esp32s3)"
B="$(idf_path "$root")"
agent="$B/agent/affine_esp32s3_agent.bin"
updater="$B/blupdater/affine_esp32s3_bl_updater.bin"

build_project() {
    local project="$1" build="$2"
    shift 2
    idf -C "$T/$project" -B "$B/$build" -D "SDKCONFIG=$B/$build/sdkconfig" "$@"
}

check_partition_size() {
    local image="$1" limit="$2" label="$3"
    local size
    size="$(stat -c '%s' "$image")"
    echo "$label: $size bytes / $limit bytes; $((limit - size)) bytes free"
    if [ "$size" -le 0 ] || [ "$size" -gt "$limit" ]; then
        echo "$label does not fit its partition" >&2
        return 1
    fi
}

build_project agent agent build size
build_project blupdater blupdater -D "AFFINE_ESP32S3_AGENT_BIN=$agent" build size
python3 tools/check_esp32s3_updater.py "$B/blupdater" "$agent"
if grep -q 'CONFIG_AFFINE_AGENT_LOG_CDC 1' "$B/agent/config/sdkconfig.h"; then
    echo "release firmware has the test-only log CDC enabled" >&2
    exit 1
fi
check_partition_size "$agent" 1048576 affine_esp32s3_agent.bin
check_partition_size "$updater" 4194304 affine_esp32s3_bl_updater.bin
build_project agent agent-logcdc \
    -D "SDKCONFIG_DEFAULTS=$T/sdkconfig.defaults;$T/agent/sdkconfig.defaults;$T/agent/sdkconfig.logcdc" build
grep -q '^CONFIG_AFFINE_AGENT_LOG_CDC=y' "$B/agent-logcdc/sdkconfig"
check_partition_size "$B/agent-logcdc/affine_esp32s3_agent.bin" 1048576 affine_esp32s3_agent_logcdc.bin
if [ "$build_only" = 1 ]; then exit 0; fi

build_project test_app test_app build size
build_project test_app test-app-crash \
    -D "SDKCONFIG_DEFAULTS=$T/sdkconfig.defaults;$T/test_app/sdkconfig.crash" build
grep -q '^CONFIG_AFFINE_TEST_CRASH=y' "$B/test-app-crash/sdkconfig"
test_app="$B/test_app/affine_esp32s3_test_app.bin"
check_partition_size "$test_app" 4194304 "ESP32-S3 test app"
manifest_smoke "$test_app" "$(boot_target_id esp32s3)" "${BUILD_ROOT:-build-ci}/esp32s3-manifest-smoke"
