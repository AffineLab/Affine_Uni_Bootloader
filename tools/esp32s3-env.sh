#!/usr/bin/env bash
# Source from the repository root in an IDF v6.1.1 environment.
: "${IDF_PATH:?Set IDF_PATH to ESP-IDF v6.1.1}"
case "$OSTYPE" in
    msys*|cygwin*) : "${IDF_PYTHON_ENV_PATH:?Activate ESP-IDF with export.ps1 before running Bash}" ;;
    *)
        if [ "${AFFINE_IDF_PREACTIVATED:-0}" != 1 ]; then
            # shellcheck disable=SC1091
            . "${IDF_PATH}/export.sh"
        fi
        ;;
esac

idf_path() {
    case "$OSTYPE" in
        msys*|cygwin*) cygpath -am "$1" ;;
        *) realpath -m "$1" ;;
    esac
}

idf() (
    local interpreter=python
    if [ -n "${IDF_PYTHON_ENV_PATH:-}" ]; then
        case "$OSTYPE" in
            msys*|cygwin*) interpreter="${IDF_PYTHON_ENV_PATH}/Scripts/python.exe" ;;
            *) interpreter="${IDF_PYTHON_ENV_PATH}/bin/python" ;;
        esac
    fi
    case "$OSTYPE" in
        msys*|cygwin*)
            # Git Bash injects MSYSTEM into native children. Clear it in the
            # installed Windows interpreter before IDF checks its environment.
            "$interpreter" -c 'import os, pathlib, runpy, sys; os.environ.pop("MSYSTEM", None); sys.argv.pop(0); sys.path.insert(0, str(pathlib.Path(sys.argv[0]).parent)); runpy.run_path(sys.argv[0], run_name="__main__")' "${IDF_PATH}/tools/idf.py" "$@"
            ;;
        *) "$interpreter" "${IDF_PATH}/tools/idf.py" "$@" ;;
    esac
)
