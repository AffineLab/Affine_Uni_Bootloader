"""Record the shipped policy, provisioning state and hashes."""

import hashlib
import json
import pathlib
import re
import sys
import zlib

from provision import CHIPS, RECORD, TRANSPORT, placeholder, record_offset
from boot_ids import identity, target_id, wildcard


def describe_bootloader(path, data, require_anti):
    chip = next((name for name in CHIPS if path.stem.startswith(f"bootloader_{name}")), None)
    if chip is None:
        return {}
    production = path.stem.removeprefix(f"bootloader_{chip}").startswith("_production")
    entry = {
        "target": chip,
        "policy": {
            "allow_unsigned_updates": not production,
            "require_signed_updates": production,
            "allow_optional_anti_rollback": True,
            "require_anti_rollback_for_signed": production and (require_anti or chip == "stm32h503"),
        },
    }
    if path.suffix == ".bin":
        target, _ = CHIPS[chip]
        offset = record_offset(data, chip, allow_stamped=True)
        raw = data[offset:offset + RECORD.size]
        entry["target_id"] = f"0x{target:08X}"
        entry["provisioned"] = raw not in (placeholder(target), placeholder(target, f8=True))
        if entry["provisioned"]:
            magic, version, size, board, revision, layout, transport, usb, uart, clock, gpio, reserved, crc = RECORD.unpack(raw)
            if (magic, version, size, reserved, crc) != (0x31445242, 1, RECORD.size, b"\xff" * 34, zlib.crc32(raw[:-4])):
                raise ValueError(f"{path.name}: invalid board record")
            entry["board_record"] = {
                "board_id": f"0x{board:08X}", "revision": revision, "layout_id": f"0x{layout:08X}",
                "transport": next(name for name, index in TRANSPORT.items() if index == transport),
                "usb_peripheral": usb, "uart_pins": uart, "clock": clock, "request_gpio": gpio,
            }
    return entry


def write_manifest(dist, version, commit, require_anti):
    protocol_text = pathlib.Path("include/boot_protocol.h").read_text(encoding="utf-8")
    protocol = re.search(r"#define\s+BOOT_PROTOCOL_VERSION\s+(0x[0-9A-Fa-f]+|\d+)", protocol_text)[1]
    artifacts = []
    for path in sorted(dist.rglob("*")):
        if not path.is_file() or path.name == "production_public_key.pem":
            continue
        data = path.read_bytes()
        entry = {"file": path.relative_to(dist).as_posix(), "kind": path.suffix.lstrip("."),
                 "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        if path.parent == dist:
            entry.update(describe_bootloader(path, data, require_anti))
            if path.name == "stm32f072_lite_r1_migration.bin":
                entry.update(role="legacy_lite_r1_rom_dfu_migration", application_board_id=f"0x{identity('monica_lite_r1', True)[1]:08X}",
                             application_layout_id=f"0x{identity('monica_lite_r1', True)[2]:08X}")
            elif path.suffix == ".bin" and ("_bl_updater" in path.stem or path.stem.endswith("_test_app")):
                family = next((chip for chip in (*CHIPS, "esp32s3") if chip in path.stem), "stm32g431")
                entry["application_board_id"] = f"0x{wildcard(target_id(family)):08X}"
            elif path.name == "affine_esp32s3_agent_logcdc.bin":
                entry["role"] = "diagnostic_factory_agent"
        artifacts.append(entry)

    key = dist / "production_public_key.pem"
    key_info = {"file": key.name, "bytes": key.stat().st_size, "sha256": hashlib.sha256(key.read_bytes()).hexdigest()}
    manifest = {"release": version, "source_commit": commit, "protocol_version": protocol,
                "bootloader_size_limit": 24576, "rp2350_bootloader_size_limit": 28672,
                "production_public_key": key_info, "artifacts": artifacts}
    (dist / "RELEASE_MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (dist / "SHA256SUMS.txt").write_text(
        "".join(f"{entry['sha256']}  {entry['file']}\n" for entry in [*artifacts, key_info]),
        encoding="utf-8", newline="\n")

    notes = f"""# Affine Uni Bootloader {version}

Source commit `{commit}`. Protocol version `{protocol}`.

Factory installation uses a board-stamped BIN or UF2. Generic per-chip BINs
need a board record from `tools/provision.py`. CH32V203 C8 uses a common image
for USBD and USBFS with a controller-specific board stamp. The F8 layout uses
a separate USBD image for Monica Lite V2 and Monica Std V2. The manifest
lists each stamped BIN's board and layout.

Bootloaders use numeric target, board and layout IDs and enumerate as
`AFF1:52BF`. Install a migration updater with the IDs reported by the old
bootloader. After migration, the old application metadata is rejected and the
bootloader waits for a fresh application install. Probe again, then reflash the
application with the new IDs and regenerate its signed manifest if required.
The old security state is ignored. The next successful application install
rebuilds it from a rollback floor of zero. Signed production installations
lose the previous rollback protection during this transition.

STM32 production images enforce signed updates with `production_public_key.pem`.
Anti-rollback is {"required for every signed update" if require_anti else "available when requested by the manifest"}.
The supplied updater capsules carry the default policy. Build a capsule with
the intended policy and keys before updating production installations.
H503 Keychip requires the production factory image with reviewed keys and
mandatory anti-rollback. The application updater refuses the Keychip layout.

Monica Lite R1 uses `stm32f072_lite_r1_migration.bin` to enter ROM DFU on
supported stamped legacy guards. Install the matching provisioned BIN through
DFU. See `targets/stm32f072/PORTING.md` for the factory and migration steps.

The ESP32-S3 factory set in `esp32s3_factory.zip` uses the normal agent.
The log-CDC agent is a separate diagnostic image. Install the ESP32-S3
updater through Uni at `ota_0`.

See `RELEASE_MANIFEST.json` and `SHA256SUMS.txt` for all names and hashes.
"""
    (dist / "RELEASE_NOTES.md").write_text(notes, encoding="utf-8")


if __name__ == "__main__":
    dist, version, commit, require_anti = sys.argv[1:]
    write_manifest(pathlib.Path(dist), version, commit, require_anti == "1")
