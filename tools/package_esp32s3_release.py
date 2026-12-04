"""Package the checked ESP32-S3 factory flash set without changing IDF paths."""

import json
import pathlib
import shutil
import sys
import zipfile


def main():
    build, dist = map(pathlib.Path, sys.argv[1:])
    flash_files = {
        "0x0": "bootloader/bootloader.bin",
        "0x8000": "partition_table/partition-table.bin",
        "0xd000": "ota_data_initial.bin",
        "0x10000": "affine_esp32s3_agent.bin",
    }
    agent = build / "agent"
    configuration = json.loads((agent / "flasher_args.json").read_text(encoding="utf-8"))
    if configuration["flash_files"] != flash_files:
        raise ValueError("unexpected ESP32-S3 factory flash recipe")
    factory = dist / "esp32s3"
    with zipfile.ZipFile(dist / "esp32s3_factory.zip", "w", compression=zipfile.ZIP_DEFLATED) as bundle:
        for relative in [*flash_files.values(), "flasher_args.json"]:
            destination = factory / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(agent / relative, destination)
            entry = zipfile.ZipInfo(relative, (1980, 1, 1, 0, 0, 0))
            bundle.writestr(entry, destination.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)
    for suffix in ("bin", "elf", "map"):
        name = f"affine_esp32s3_bl_updater.{suffix}"
        shutil.copyfile(build / "blupdater" / name, dist / name)
    shutil.copyfile(build / "agent-logcdc/affine_esp32s3_agent.bin", dist / "affine_esp32s3_agent_logcdc.bin")


if __name__ == "__main__":
    main()
