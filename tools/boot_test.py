#!/usr/bin/env python3
"""Minimal host-side test tool for the Affine USB-CDC bootloader."""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import secrets
import struct
import subprocess
import sys
import tempfile
import time
import zlib

serial = None
list_ports = None


def require_pyserial() -> None:
    global serial, list_ports

    if serial is not None and list_ports is not None:
        return

    try:
        import serial as serial_module
        from serial.tools import list_ports as list_ports_module
    except ModuleNotFoundError as exc:  # pragma: no cover - operator guidance
        raise SystemExit(
            "pyserial is required for serial I/O. Install it with: py -m pip install pyserial"
        ) from exc

    serial = serial_module
    list_ports = list_ports_module


BOOT_FRAME_MAGIC = 0x42464641
BOOT_PROTOCOL_VERSION = 0x00010006
# Boards in the field still run this one; flashing it takes the same frames.
MIN_FLASH_PROTOCOL_VERSION = 0x00010005

BOOT_OP_HELLO = 0x0001
BOOT_OP_BEGIN = 0x0002
BOOT_OP_DATA = 0x0003
BOOT_OP_COMMIT = 0x0004
BOOT_OP_ABORT = 0x0005
BOOT_OP_GET_STATUS = 0x0006
BOOT_OP_BOOT_APP = 0x0007
BOOT_OP_GET_DIAG = 0x0008
BOOT_OP_GET_METADATA = 0x0009
BOOT_OP_CLEAR_METADATA = 0x000A
BOOT_OP_REBOOT = 0x000B
BOOT_OP_VERIFY_IMAGE = 0x000C
BOOT_OP_SET_MANIFEST = 0x000D

# Longest a bootloader may take over one signature check (seconds).
SIGNATURE_CHECK_TIMEOUT = 45.0
BOOT_OP_GET_DEVICE_INFO = 0x000E
BOOT_OP_RESPONSE = 0x8000

BOOT_FRAME_MAX_PAYLOAD = 512
BOOT_MANIFEST_MAGIC = 0x4D464641
BOOT_MANIFEST_VERSION = 3
BOOT_MANIFEST_SIZE = 364
BOOT_MANIFEST_NONCE_OFFSET = 72
BOOT_DATA_PREFIX_SIZE = 8
BOOT_DEFAULT_WRITE_ALIGN = 8
BOOT_DEFAULT_BEGIN_TIMEOUT = 6.0
BOOT_FLAG_VERIFY_SIGNATURE = 1 << 0
BOOT_FLAG_ENCRYPTED_IMAGE = 1 << 1
BOOT_FLAG_ANTI_ROLLBACK = 1 << 2
BOOT_DEV_AES128_KEY = bytes.fromhex("fbe7832d34ef7c5406de5f8329515ab9")
BOOT_CAP_BOARD_RECORD = 1 << 30
BOOT_CAP_UNPROVISIONED = 1 << 31

BOOT_CAP_NAMES = {
    0: "VERIFY_SIGNATURE",
    1: "ENCRYPTED_STREAM",
    2: "ANTI_ROLLBACK",
    3: "UNSIGNED_UPDATES",
    30: "SCOPED_BOARD_WILDCARD",
    31: "UNPROVISIONED",
}

BOOT_FLAG_NAMES = {
    0: "VERIFY_SIGNATURE",
    1: "ENCRYPTED_IMAGE",
    2: "ANTI_ROLLBACK",
}

APP_CMD_JUMP_TO_BOOTLOADER = 0x25
from boot_ids import (USB_VID as DEFAULT_USB_VID, USB_PID, BOOTLOADER_PIDS,
                      LEGACY_PIDS, TARGET_CHIPS, DEFAULTS, PRESETS,
                      app_role, identity, wildcard, wildcard_sequence)

DEFAULT_APP_PIDS = (0x52A5, 0x52A6)  # Mai controller role 1P / 2P

_WRITE_ALIGNMENT = (8, 16, 2, 4, 4, 2, 4)
TARGET_DEFAULTS = {}
for _preset, _alignment in zip(DEFAULTS, _WRITE_ALIGNMENT):
    _chip = PRESETS[_preset][0]
    for _legacy in (False, True):
        _target, _board, _layout = identity(_preset, _legacy)
        TARGET_DEFAULTS[_target] = {"name": f"{_chip}/{_preset}", "board_id": _board,
                                    "flash_layout_id": _layout, "write_align": _alignment}
        if _chip in ("esp32s3", "rp2350"):
            TARGET_DEFAULTS[_target]["begin_timeout"] = 60.0 if _chip == "esp32s3" else 12.0

BOOT_STATUS_NAMES = {
    0: "IDLE",
    1: "READY",
    2: "RECEIVING",
    3: "COMMITTED",
    4: "ERROR",
    5: "ERASING",
    6: "VERIFYING",
}

BOOT_OPERATION_NAMES = {
    0: "NONE",
    1: "ERASE_APP",
    2: "ERASE_METADATA",
    3: "WRITE_DATA",
    4: "VERIFY_IMAGE",
    5: "STORE_METADATA",
    6: "CLEAR_METADATA",
    7: "REBOOT",
    8: "BOOT_APP",
}

BOOT_ERROR_NAMES = {
    0: "NONE",
    1: "BAD_MAGIC",
    2: "BAD_HEADER_CRC",
    3: "BAD_PAYLOAD_CRC",
    4: "UNSUPPORTED_OPCODE",
    5: "BAD_STATE",
    6: "BAD_TARGET",
    7: "RANGE",
    8: "ALIGNMENT",
    9: "FLASH",
    10: "IMAGE_TOO_LARGE",
    11: "IMAGE_CRC",
    12: "NO_VALID_APP",
    13: "MANIFEST",
    14: "SIGNATURE",
    15: "ROLLBACK",
    16: "DECRYPTION",
    17: "UPGRADE_PATH",
    18: "FRAME_TIMEOUT",
}


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def format_hex(data: bytes) -> str:
    return " ".join(f"{byte:02X}" for byte in data)


def format_bit_names(value: int, names: dict[int, str]) -> str:
    active = [name for bit, name in names.items() if (value & (1 << bit)) != 0]
    return "|".join(active) if active else "none"


def build_frame(opcode: int, sequence: int, payload: bytes = b"") -> bytes:
    header_without_crc = struct.pack(
        "<IHHII",
        BOOT_FRAME_MAGIC,
        opcode,
        sequence,
        len(payload),
        crc32(payload),
    )
    return header_without_crc + struct.pack("<I", crc32(header_without_crc)) + payload


def build_app_command(command: int, payload: bytes = b"") -> bytes:
    frame = bytes([0xFF, command & 0xFF, len(payload) & 0xFF]) + payload
    checksum = sum(frame) & 0xFF
    return frame + bytes([checksum])


def parse_hex_bytes(value: str, expected_size: int) -> bytes:
    text = value.strip().replace(":", "").replace(" ", "")
    data = bytes.fromhex(text)
    if len(data) != expected_size:
        raise argparse.ArgumentTypeError(f"expected {expected_size} bytes, got {len(data)}")
    return data


def sign_manifest_payload(signed_region: bytes, private_key: pathlib.Path) -> bytes:
    with tempfile.TemporaryDirectory() as tmpdir:
        region_path = pathlib.Path(tmpdir) / "manifest-signed-region.bin"
        sig_path = pathlib.Path(tmpdir) / "manifest.sig"
        region_path.write_bytes(signed_region)
        subprocess.run(
            [
                "openssl",
                "dgst",
                "-sha256",
                "-sign",
                str(private_key),
                "-out",
                str(sig_path),
                str(region_path),
            ],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        signature = sig_path.read_bytes()
    if len(signature) != 256:
        raise RuntimeError(f"unexpected RSA-2048 signature length: {len(signature)}")
    return signature


def build_signed_manifest(
    target_id: int,
    board_id: int,
    flash_layout_id: int,
    image: bytes,
    image_crc: int,
    version: int,
    flags: int,
    security_version: int,
    min_source_version: int,
    key_id: int,
    nonce: bytes,
    private_key: pathlib.Path,
) -> bytes:
    signed_region = struct.pack(
        "<10I32s16s5I",
        BOOT_MANIFEST_MAGIC,
        BOOT_MANIFEST_VERSION,
        target_id,
        board_id,
        flash_layout_id,
        len(image),
        image_crc,
        version,
        flags,
        key_id,
        hashlib.sha256(image).digest(),
        nonce,
        security_version,
        min_source_version,
        0,
        0,
        0,
    )
    signature = sign_manifest_payload(signed_region, private_key)
    manifest = signed_region + signature
    if len(manifest) != BOOT_MANIFEST_SIZE:
        raise RuntimeError(f"internal manifest size mismatch: {len(manifest)}")
    return manifest


def parse_manifest_header(manifest: bytes) -> dict[str, int]:
    if len(manifest) != BOOT_MANIFEST_SIZE:
        raise RuntimeError(f"manifest size mismatch: {len(manifest)}")
    (
        magic,
        manifest_version,
        target_id,
        board_id,
        flash_layout_id,
        image_size,
        image_crc32,
        firmware_version,
        flags,
        key_id,
    ) = struct.unpack_from("<10I", manifest, 0)
    security_version, min_source_version = struct.unpack_from("<2I", manifest, 88)
    return {
        "magic": magic,
        "manifest_version": manifest_version,
        "target_id": target_id,
        "board_id": board_id,
        "flash_layout_id": flash_layout_id,
        "image_size": image_size,
        "image_crc32": image_crc32,
        "firmware_version": firmware_version,
        "flags": flags,
        "key_id": key_id,
        "security_version": security_version,
        "min_source_version": min_source_version,
    }


def aes128_ctr_crypt(data: bytes, key: bytes, nonce: bytes) -> bytes:
    with tempfile.TemporaryDirectory() as tmpdir:
        in_path = pathlib.Path(tmpdir) / "plain.bin"
        out_path = pathlib.Path(tmpdir) / "cipher.bin"
        in_path.write_bytes(data)
        subprocess.run(
            [
                "openssl",
                "enc",
                "-aes-128-ctr",
                "-K",
                key.hex(),
                "-iv",
                nonce.hex(),
                "-nopad",
                "-in",
                str(in_path),
                "-out",
                str(out_path),
            ],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        return out_path.read_bytes()


def read_exact(port: serial.Serial, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        chunk = port.read(size - len(data))
        if not chunk:
            raise TimeoutError(f"timed out waiting for {size} bytes, got {len(data)}")
        data.extend(chunk)
    return bytes(data)


def read_frame(
    port: serial.Serial,
    deadline: float | None = None,
) -> tuple[tuple[int, int, int, int, int, int], bytes, bytes]:
    """Reads one frame, skipping anything in front of it.

    Over a UART an answer can follow stray bytes (line noise, a glitch while
    the pins come up): look for the frame magic byte by byte, and treat a
    header whose CRC does not check out as a false start one byte later. A
    frame with a damaged payload raises ValueError. deadline (time.monotonic())
    bounds the whole search, with port.timeout only how long one read blocks;
    without it the first read that times out ends the search.
    """
    magic_bytes = struct.pack("<I", BOOT_FRAME_MAGIC)
    buf = bytearray()
    skipped = 0

    def need(size: int) -> None:
        while len(buf) < size:
            if deadline is not None and time.monotonic() >= deadline:
                raise TimeoutError(f"timed out waiting for a frame, got {len(buf)} bytes")
            chunk = port.read(size - len(buf))
            if not chunk:
                if deadline is None:
                    raise TimeoutError(f"timed out waiting for {size} bytes, got {len(buf)}")
                continue
            buf.extend(chunk)

    while True:
        need(4)
        if bytes(buf[:4]) != magic_bytes:
            del buf[0]
            skipped += 1
            continue
        need(20)
        header = bytes(buf[:20])
        fields = struct.unpack("<IHHIII", header)
        _, _, _, payload_len, payload_crc, header_crc = fields
        if crc32(header[:16]) != header_crc or payload_len > BOOT_FRAME_MAX_PAYLOAD:
            del buf[0]
            skipped += 1
            continue
        need(20 + payload_len)
        payload = bytes(buf[20:20 + payload_len])
        if skipped:
            print(f"skipped {skipped} stray bytes before the frame", file=sys.stderr)
        if crc32(payload) != payload_crc:
            raise ValueError("bad payload crc")
        return fields, payload, header + payload


def response_allowance(port: serial.Serial, tx_size: int) -> float:
    """Seconds a request and the longest answer spend on a UART (10 bits a byte).

    Added to every response timeout: about 70 ms at 115200 for a full DATA
    frame. USB CDC gets the same, as the port carries the nominal --baud
    there too; harmless, if more than it needs.
    """
    baud = getattr(port, "baudrate", 0) or 0
    return ((tx_size + 20 + BOOT_FRAME_MAX_PAYLOAD) * 10.0 / baud) if baud > 0 else 0.0


def open_serial_port(
    port_name: str,
    baud: int,
    timeout: float,
    open_retries: int,
    retry_interval: float,
) -> serial.Serial:
    require_pyserial()
    last_error: Exception | None = None
    for attempt in range(1, open_retries + 1):
        try:
            if "://" in port_name:
                # A pyserial URL: socket://host:port for a network serial
                # bridge, rfc2217://host:port, ...
                return serial.serial_for_url(
                    port_name,
                    baudrate=baud,
                    timeout=timeout,
                    write_timeout=timeout,
                )
            return serial.Serial(
                port_name,
                baud,
                timeout=timeout,
                write_timeout=timeout,
            )
        except serial.SerialException as exc:
            last_error = exc
            if attempt < open_retries:
                time.sleep(retry_interval)
                continue
            break

    raise RuntimeError(f"failed to open {port_name}: {last_error}") from last_error


def parse_int_auto(value: str) -> int:
    return int(value, 0)


def describe_port(port_info: object) -> str:
    vid = getattr(port_info, "vid", None)
    pid = getattr(port_info, "pid", None)
    serial_number = getattr(port_info, "serial_number", None)
    identity = []

    if vid is not None and pid is not None:
        identity.append(f"VID:PID={vid:04X}:{pid:04X}")
    if serial_number:
        identity.append(f"SER={serial_number}")

    suffix = f" ({', '.join(identity)})" if identity else ""
    return f"{port_info.device}{suffix}"


def find_port_info(port_name: str) -> object | None:
    require_pyserial()
    normalized = port_name.lower()
    for port_info in list_ports.comports():
        if port_info.device.lower() == normalized:
            return port_info
    return None


def port_matches(
    port_info: object,
    vid: int | None,
    pid: int | tuple[int, ...] | None,
    serial_number: str | None,
) -> bool:
    if vid is not None and getattr(port_info, "vid", None) != vid:
        return False
    if pid is not None and getattr(port_info, "pid", None) not in (pid if isinstance(pid, tuple) else (pid,)):
        return False
    if serial_number:
        port_serial = getattr(port_info, "serial_number", None)
        if port_serial is None or port_serial.lower() != serial_number.lower():
            return False
    return True


def wait_for_usb_port(
    vid: int | None,
    pid: int | tuple[int, ...] | None,
    serial_number: str | None,
    timeout: float,
    label: str,
    expected_target: int | None = None,
) -> object:
    require_pyserial()
    deadline = time.monotonic() + timeout
    last_seen = "none"

    while time.monotonic() < deadline:
        ports = list(list_ports.comports())
        matches = [port_info for port_info in ports if port_matches(port_info, vid, pid, serial_number)]
        if expected_target is not None:
            matches = [port for port in matches if probe_chip(port.device, expected_target)]
        if len(matches) == 1:
            port_info = matches[0]
            print(f"{label} port: {describe_port(port_info)}")
            return port_info
        if ports:
            last_seen = ", ".join(describe_port(port_info) for port_info in ports)
        time.sleep(0.1)

    raise RuntimeError(f"timed out waiting for {label} USB port, last seen: {last_seen}")


def probe_chip(device: str, expected: int) -> bool:
    try:
        with open_serial_port(device, 115200, 0.4, 1, 0.1) as port:
            return same_chip(expected, connected_chip(port))
    except (RuntimeError, OSError, ValueError):
        return False


def connected_chip(port: serial.Serial) -> int:
    _, payload = send_frame_and_read(port, BOOT_OP_GET_DEVICE_INFO, 0x7FFE, b"", 1, 0.1)
    return parse_device_info_fields(payload)[1]


def wait_after_reboot(
    vid: int | None,
    bootloader_pid: int | tuple[int, ...] | None,
    app_pid: int | tuple[int, ...] | None,
    serial_number: str | None,
    timeout: float,
    expected_target: int | None = None,
) -> None:
    """Reports where a reboot ended up: the application, or the bootloader if it stays there.

    The bootloader enumerates first and hands over to a valid application after
    its auto-boot window, so seeing it means nothing until the timeout has passed.
    """
    deadline = time.monotonic() + timeout
    while True:
        ports = list(list_ports.comports())
        apps = [port for port in ports if port_matches(port, vid, app_pid, serial_number)]
        if len(apps) == 1:
            print(f"application port: {describe_port(apps[0])}")
            return
        if time.monotonic() >= deadline:
            break
        time.sleep(0.1)

    bootloaders = [port for port in ports if port_matches(port, vid, bootloader_pid, serial_number)]
    if expected_target is not None:
        bootloaders = [port for port in bootloaders if probe_chip(port.device, expected_target)]
    if len(bootloaders) != 1:
        raise RuntimeError(f"no unique USB port came back within {timeout:g} s of the reboot")
    print(f"bootloader port: {describe_port(bootloaders[0])} (stayed in the bootloader)")


def resolve_wait_serial(port_name: str, explicit_serial: str | None) -> str | None:
    if explicit_serial:
        return explicit_serial

    port_info = find_port_info(port_name)
    if port_info is None:
        return None

    return getattr(port_info, "serial_number", None)


def parse_hello_fields(payload: bytes) -> tuple[int, int, int, int, int, int, int]:
    if len(payload) != 28:
        raise ValueError(f"unexpected HELLO payload length: {len(payload)}")
    return struct.unpack("<7I", payload)


def parse_status_fields(payload: bytes) -> tuple[int, int, int, int, int, int, int, int]:
    if len(payload) == 20:
        status, last_error, written_size, expected_size, running_crc32 = struct.unpack("<5I", payload)
        return status, last_error, written_size, expected_size, running_crc32, 0, 0, 0

    if len(payload) != 32:
        raise ValueError(f"unexpected STATUS payload length: {len(payload)}")
    return struct.unpack("<8I", payload)


def decode_hello(payload: bytes) -> str:
    protocol_version, target_id, flash_size, app_base, slot_size, max_chunk_size, capabilities = parse_hello_fields(
        payload
    )
    return (
        f"protocol=0x{protocol_version:08X}, "
        f"target=0x{target_id:08X}, "
        f"flash_size={flash_size}, "
        f"app_base=0x{app_base:08X}, "
        f"slot_size=0x{slot_size:08X}, "
        f"max_chunk_size={max_chunk_size}, "
        f"capabilities=0x{capabilities:08X}({format_bit_names(capabilities, BOOT_CAP_NAMES)})"
    )


def parse_device_info_fields(payload: bytes) -> tuple[int, int, int, int, int, int, int, int, int, int, int, int, int, int]:
    if len(payload) != 56:
        raise ValueError(f"unexpected DEVICE_INFO payload length: {len(payload)}")
    return struct.unpack("<14I", payload)


def decode_device_info(payload: bytes) -> str:
    (
        protocol_version,
        target_id,
        board_id,
        board_revision,
        flash_layout_id,
        flash_base,
        flash_size,
        app_base,
        metadata_base,
        metadata_size,
        erase_size,
        write_size,
        max_chunk_size,
        capabilities,
    ) = parse_device_info_fields(payload)
    return (
        f"protocol=0x{protocol_version:08X}, "
        f"target=0x{target_id:08X}, "
        f"board=0x{board_id:08X}, "
        f"board_revision={board_revision}, "
        f"layout=0x{flash_layout_id:08X}, "
        f"flash_base=0x{flash_base:08X}, "
        f"flash_size={flash_size}, "
        f"app_base=0x{app_base:08X}, "
        f"metadata_base=0x{metadata_base:08X}, "
        f"metadata_size=0x{metadata_size:08X}, "
        f"erase_size={erase_size}, "
        f"write_size={write_size}, "
        f"max_chunk_size={max_chunk_size}, "
        f"capabilities=0x{capabilities:08X}({format_bit_names(capabilities, BOOT_CAP_NAMES)})"
    )


def decode_status(payload: bytes) -> str:
    (
        status,
        last_error,
        written_size,
        expected_size,
        running_crc32,
        operation,
        operation_progress,
        operation_total,
    ) = parse_status_fields(payload)
    return (
        f"status={status}({BOOT_STATUS_NAMES.get(status, 'UNKNOWN')}), "
        f"last_error={last_error}({BOOT_ERROR_NAMES.get(last_error, 'UNKNOWN')}), "
        f"written_size={written_size}, "
        f"expected_size={expected_size}, "
        f"running_crc32=0x{running_crc32:08X}, "
        f"operation={operation}({BOOT_OPERATION_NAMES.get(operation, 'UNKNOWN')}), "
        f"operation_progress={operation_progress}/{operation_total}"
    )


def decode_metadata(payload: bytes) -> str:
    if len(payload) == 420:
        fields = struct.unpack("<21I32s16s256s8I", payload)
        (
            valid,
            copy_count,
            selected_copy,
            app_valid,
            security_state_valid,
            magic,
            target_id,
            board_id,
            flash_layout_id,
            version,
            image_size,
            image_crc32,
            app_base,
            flags,
            metadata_crc32,
            key_id,
            security_version,
            min_source_version,
            *rest,
        ) = fields
        image_sha256, nonce, signature = rest[3:6]
        security_fields = rest[6:]
        selected = "none" if selected_copy == 0xFFFFFFFF else str(selected_copy)

        return (
            f"valid={valid}, "
            f"copy_count={copy_count}, "
            f"selected_copy={selected}, "
            f"app_vector_valid={app_valid}, "
            f"security_state_valid={security_state_valid}, "
            f"magic=0x{magic:08X}, "
            f"target=0x{target_id:08X}, "
            f"board=0x{board_id:08X}, "
            f"layout=0x{flash_layout_id:08X}, "
            f"version={version}, "
            f"security_version={security_version}, "
            f"min_source_version={min_source_version}, "
            f"image_size={image_size}, "
            f"image_crc32=0x{image_crc32:08X}, "
            f"app_base=0x{app_base:08X}, "
            f"flags=0x{flags:08X}({format_bit_names(flags, BOOT_FLAG_NAMES)}), "
            f"metadata_crc32=0x{metadata_crc32:08X}, "
            f"key_id={key_id}, "
            f"image_sha256={image_sha256.hex()}, "
            f"nonce={nonce.hex()}, "
            f"signature_present={any(signature)}, "
            f"security_magic=0x{security_fields[0]:08X}, "
            f"rollback_floor={security_fields[5]}"
        )

    if len(payload) == 80:
        fields = struct.unpack("<20I", payload)
        valid, copy_count, selected_copy, app_valid = fields[:4]
        (
            magic,
            target_id,
            version,
            image_size,
            image_crc32,
            app_base,
            flags,
            metadata_crc32,
            *reserved,
        ) = fields[4:]
        selected = "none" if selected_copy == 0xFFFFFFFF else str(selected_copy)

        return (
            f"valid={valid}, "
            f"copy_count={copy_count}, "
            f"selected_copy={selected}, "
            f"app_vector_valid={app_valid}, "
            f"magic=0x{magic:08X}, "
            f"target=0x{target_id:08X}, "
            f"version={version}, "
            f"image_size={image_size}, "
            f"image_crc32=0x{image_crc32:08X}, "
            f"app_base=0x{app_base:08X}, "
            f"flags=0x{flags:08X}({format_bit_names(flags, BOOT_FLAG_NAMES)}), "
            f"metadata_crc32=0x{metadata_crc32:08X}"
        )

    if len(payload) == 368:
        (
            valid,
            copy_count,
            selected_copy,
            app_valid,
            magic,
            target_id,
            board_id,
            flash_layout_id,
            version,
            image_size,
            image_crc32,
            app_base,
            flags,
            metadata_crc32,
            key_id,
            reserved0,
            image_sha256,
            nonce,
            signature,
        ) = struct.unpack("<16I32s16s256s", payload)
        selected = "none" if selected_copy == 0xFFFFFFFF else str(selected_copy)

        return (
            f"valid={valid}, "
            f"copy_count={copy_count}, "
            f"selected_copy={selected}, "
            f"app_vector_valid={app_valid}, "
            f"magic=0x{magic:08X}, "
            f"target=0x{target_id:08X}, "
            f"board=0x{board_id:08X}, "
            f"layout=0x{flash_layout_id:08X}, "
            f"version={version}, "
            f"image_size={image_size}, "
            f"image_crc32=0x{image_crc32:08X}, "
            f"app_base=0x{app_base:08X}, "
            f"flags=0x{flags:08X}({format_bit_names(flags, BOOT_FLAG_NAMES)}), "
            f"metadata_crc32=0x{metadata_crc32:08X}, "
            f"key_id={key_id}, "
            f"image_sha256={image_sha256.hex()}, "
            f"nonce={nonce.hex()}, "
            f"signature_present={int(any(signature))}"
        )

    if len(payload) != 404:
        return f"unexpected METADATA payload length: {len(payload)}"

    (
        valid,
        copy_count,
        selected_copy,
        app_valid,
        security_state_valid,
        magic,
        target_id,
        board_id,
        flash_layout_id,
        version,
        image_size,
        image_crc32,
        app_base,
        flags,
        metadata_crc32,
        key_id,
        reserved0,
        image_sha256,
        nonce,
        signature,
        state_magic,
        state_format_version,
        state_target_id,
        state_board_id,
        state_flash_layout_id,
        rollback_floor_version,
        state_flags,
        state_crc32,
    ) = struct.unpack("<17I32s16s256s8I", payload)
    selected = "none" if selected_copy == 0xFFFFFFFF else str(selected_copy)

    return (
        f"valid={valid}, "
        f"copy_count={copy_count}, "
        f"selected_copy={selected}, "
        f"app_vector_valid={app_valid}, "
        f"security_state_valid={security_state_valid}, "
        f"magic=0x{magic:08X}, "
        f"target=0x{target_id:08X}, "
        f"board=0x{board_id:08X}, "
        f"layout=0x{flash_layout_id:08X}, "
        f"version={version}, "
        f"image_size={image_size}, "
        f"image_crc32=0x{image_crc32:08X}, "
        f"app_base=0x{app_base:08X}, "
        f"flags=0x{flags:08X}({format_bit_names(flags, BOOT_FLAG_NAMES)}), "
        f"metadata_crc32=0x{metadata_crc32:08X}, "
        f"key_id={key_id}, "
        f"image_sha256={image_sha256.hex()}, "
        f"nonce={nonce.hex()}, "
        f"signature_present={int(any(signature))}, "
        f"security_state_target=0x{state_target_id:08X}, "
        f"security_state_board=0x{state_board_id:08X}, "
        f"security_state_layout=0x{state_flash_layout_id:08X}, "
        f"rollback_floor_version={rollback_floor_version}, "
        f"security_state_flags=0x{state_flags:08X}, "
        f"security_state_crc32=0x{state_crc32:08X}"
    )


def decode_verify_image(payload: bytes) -> str:
    if len(payload) != 36:
        return f"unexpected VERIFY_IMAGE payload length: {len(payload)}"

    (
        result_error,
        metadata_valid,
        vector_valid,
        image_crc_valid,
        security_valid,
        image_size,
        expected_crc32,
        calculated_crc32,
        app_base,
    ) = struct.unpack("<9I", payload)

    return (
        f"result_error={result_error}({BOOT_ERROR_NAMES.get(result_error, 'UNKNOWN')}), "
        f"metadata_valid={metadata_valid}, "
        f"vector_valid={vector_valid}, "
        f"image_crc_valid={image_crc_valid}, "
        f"security_valid={security_valid}, "
        f"image_size={image_size}, "
        f"expected_crc32=0x{expected_crc32:08X}, "
        f"calculated_crc32=0x{calculated_crc32:08X}, "
        f"app_base=0x{app_base:08X}"
    )


def decode_diag(payload: bytes) -> str:
    if len(payload) == 52:
        (
            rx_callback_count,
            rx_byte_count,
            rx_last_len,
            rx_fifo_overflow_count,
            tx_enqueue_count,
            tx_start_count,
            tx_complete_count,
            tx_busy_reject_count,
            tx_queue_drop_count,
            tx_last_len,
            last_rx_tick_ms,
            last_tx_start_tick_ms,
            last_tx_complete_tick_ms,
        ) = struct.unpack("<13I", payload)

        return (
            f"rx_callback_count={rx_callback_count}, "
            f"rx_byte_count={rx_byte_count}, "
            f"rx_last_len={rx_last_len}, "
            f"rx_fifo_overflow_count={rx_fifo_overflow_count}, "
            f"tx_enqueue_count={tx_enqueue_count}, "
            f"tx_start_count={tx_start_count}, "
            f"tx_complete_count={tx_complete_count}, "
            f"tx_busy_reject_count={tx_busy_reject_count}, "
            f"tx_queue_drop_count={tx_queue_drop_count}, "
            f"tx_last_len={tx_last_len}, "
            f"last_rx_tick_ms={last_rx_tick_ms}, "
            f"last_tx_start_tick_ms={last_tx_start_tick_ms}, "
            f"last_tx_complete_tick_ms={last_tx_complete_tick_ms}"
        )

    if len(payload) == 72:
        (
            rx_callback_count,
            rx_byte_count,
            rx_last_len,
            rx_fifo_overflow_count,
            tx_enqueue_count,
            tx_start_count,
            tx_complete_count,
            tx_busy_reject_count,
            tx_queue_drop_count,
            tx_last_len,
            last_rx_tick_ms,
            last_tx_start_tick_ms,
            last_tx_complete_tick_ms,
            frame_ok_count,
            decode_error_count,
            last_decoded_opcode,
            last_decoded_sequence,
            last_decode_error,
        ) = struct.unpack("<18I", payload)

        return (
            f"rx_callback_count={rx_callback_count}, "
            f"rx_byte_count={rx_byte_count}, "
            f"rx_last_len={rx_last_len}, "
            f"rx_fifo_overflow_count={rx_fifo_overflow_count}, "
            f"tx_enqueue_count={tx_enqueue_count}, "
            f"tx_start_count={tx_start_count}, "
            f"tx_complete_count={tx_complete_count}, "
            f"tx_busy_reject_count={tx_busy_reject_count}, "
            f"tx_queue_drop_count={tx_queue_drop_count}, "
            f"tx_last_len={tx_last_len}, "
            f"last_rx_tick_ms={last_rx_tick_ms}, "
            f"last_tx_start_tick_ms={last_tx_start_tick_ms}, "
            f"last_tx_complete_tick_ms={last_tx_complete_tick_ms}, "
            f"frame_ok_count={frame_ok_count}, "
            f"decode_error_count={decode_error_count}, "
            f"last_decoded_opcode=0x{last_decoded_opcode:04X}, "
            f"last_decoded_sequence={last_decoded_sequence}, "
            f"last_decode_error={last_decode_error}({BOOT_ERROR_NAMES.get(last_decode_error, 'UNKNOWN')})"
        )

    return f"unexpected DIAG payload length: {len(payload)}"


def send_frame_and_read(
    port: serial.Serial,
    opcode: int,
    sequence: int,
    payload: bytes,
    retries: int,
    retry_interval: float,
    label: str | None = None,
    clear_input: bool = True,
    response_timeout: float | None = None,
) -> tuple[tuple[int, int, int, int, int, int], bytes]:
    tx_frame = build_frame(opcode, sequence, payload)
    expected_opcode = opcode | BOOT_OP_RESPONSE
    tag = label or f"opcode=0x{opcode:04X}"
    # The deadline bounds the wait; port.timeout is left alone. pyserial
    # reconfigures the port on every assignment, which on Windows usbser is a
    # few CDC control transfers: about 26 ms on a full-speed device, so setting
    # and restoring it around each DATA frame cost 20x the transfer itself.
    wait = (response_timeout if response_timeout is not None else (port.timeout or 1.0)) + response_allowance(
        port, len(tx_frame)
    )

    for attempt in range(1, retries + 1):
        if clear_input:
            port.reset_input_buffer()

        mismatch: str | None = None
        try:
            print(f"{tag} Tx[{attempt}/{retries}]: {format_hex(tx_frame)}")
            port.write(tx_frame)
            port.flush()
            deadline = time.monotonic() + wait
            while True:
                header, rx_payload, rx_frame = read_frame(port, deadline)
                _, rx_opcode, rx_sequence, _, _, _ = header
                print(f"{tag} Rx[{attempt}/{retries}]: {format_hex(rx_frame)}")
                if rx_opcode == expected_opcode and rx_sequence == sequence:
                    return header, rx_payload
                # A late answer to an earlier request: keep listening.
                mismatch = (
                    f"{tag} unexpected opcode 0x{rx_opcode:04X}/sequence {rx_sequence}, "
                    f"expected 0x{expected_opcode:04X}/{sequence}"
                )
                print(mismatch, file=sys.stderr)
        except (TimeoutError, ValueError) as exc:
            # A damaged answer is as good as a lost one: send the same frame
            # again (the bootloader answers a repeated DATA/COMMIT without
            # running it twice).
            print(f"{tag} no usable answer on attempt {attempt}: {exc}", file=sys.stderr)
            if attempt < retries:
                time.sleep(retry_interval)
                continue
            if mismatch is not None:
                raise RuntimeError(mismatch) from exc
            if isinstance(exc, ValueError):
                raise TimeoutError(str(exc)) from exc
            raise

    raise RuntimeError(f"{tag} exhausted retries")


def send_simple_app_jump(port: serial.Serial, retries: int, retry_interval: float) -> None:
    frame = build_app_command(APP_CMD_JUMP_TO_BOOTLOADER)
    ack = build_app_command(APP_CMD_JUMP_TO_BOOTLOADER, b"\x01")
    disconnect_markers = (
        "device does not recognize the command",
        "device attached to the system is not functioning",
        "clearcommerror failed",
    )

    for attempt in range(1, retries + 1):
        port.reset_input_buffer()
        print(f"app-jump Tx[{attempt}/{retries}]: {format_hex(frame)}")
        port.write(frame)
        port.flush()
        deadline = time.monotonic() + max(float(port.timeout or 0.0), 0.5)
        reply = bytearray()
        while time.monotonic() < deadline:
            # Only what has arrived: a blocking read for more than the ack is
            # still waiting when the board resets, and may lose it to the error.
            try:
                waiting = port.in_waiting
                chunk = port.read(waiting) if waiting else b""
            except serial.SerialException as exc:
                message = str(exc).lower()
                if any(marker in message for marker in disconnect_markers):
                    got = f", got {format_hex(reply)}" if reply else ""
                    print(
                        f"app-jump Rx[{attempt}/{retries}]: no ack (older firmware or port closed){got}; "
                        "device disconnected during jump, assuming success"
                    )
                    return
                raise
            if chunk:
                reply.extend(chunk)
                if ack in reply:
                    print(f"app-jump Rx[{attempt}/{retries}]: {format_hex(ack)} (ack received)")
                    return
                continue
            time.sleep(0.005)
        if attempt < retries:
            time.sleep(retry_interval)
            continue
        raise RuntimeError(
            f"app-jump failed, got {format_hex(reply) if reply else 'no response'}"
        )


def wait_for_bootloader_hello(port: serial.Serial, seconds: float, interval: float = 0.05) -> None:
    """Sends HELLO every interval until the bootloader answers.

    For a UART board without a BOOT-REQUEST line: start this, then reset the
    board. The first HELLO inside the bootloader's auto-boot window keeps it
    in the bootloader (any valid frame does).
    """
    frame = build_frame(BOOT_OP_HELLO, 0, b"")
    deadline = time.monotonic() + seconds
    previous_timeout = port.timeout
    attempts = 0

    print(f"sending HELLO for up to {seconds:g} s, reset the board now")
    port.timeout = interval
    try:
        while time.monotonic() < deadline:
            port.reset_input_buffer()
            port.write(frame)
            port.flush()
            attempts += 1
            try:
                header, payload, _ = read_frame(port, time.monotonic() + interval + response_allowance(port, len(frame)))
            except (TimeoutError, ValueError):
                continue
            if header[1] == (BOOT_OP_HELLO | BOOT_OP_RESPONSE):
                print(f"bootloader answered HELLO #{attempts}: {decode_hello(payload)}")
                return
    finally:
        port.timeout = previous_timeout

    raise RuntimeError(f"no answer to HELLO within {seconds:g} s ({attempts} sent)")


def best_effort_abort(port: serial.Serial, sequence: int, retries: int, retry_interval: float) -> None:
    try:
        send_frame_and_read(
            port,
            BOOT_OP_ABORT,
            sequence,
            b"",
            retries,
            retry_interval,
            label="ABORT",
        )
    except Exception:
        pass


def reconnect_after_exception(
    port: serial.Serial,
    open_retries: int,
    retry_interval: float,
) -> serial.Serial:
    port_name = port.port
    baud = port.baudrate
    timeout = port.timeout if port.timeout is not None else 1.0

    try:
        port.close()
    except Exception:
        pass

    time.sleep(retry_interval)
    reopened = open_serial_port(port_name, baud, timeout, open_retries, retry_interval)
    time.sleep(0.2)
    reopened.reset_input_buffer()
    return reopened


def target_default_write_align(target_id: int) -> int:
    return TARGET_DEFAULTS.get(target_id, {}).get("write_align", BOOT_DEFAULT_WRITE_ALIGN)


def target_default_begin_timeout(target_id: int) -> float:
    return float(TARGET_DEFAULTS.get(target_id, {}).get("begin_timeout", BOOT_DEFAULT_BEGIN_TIMEOUT))


def target_default_board_id(target_id: int) -> int | None:
    value = TARGET_DEFAULTS.get(target_id, {}).get("board_id")
    return int(value) if value is not None else None


def target_default_flash_layout_id(target_id: int) -> int | None:
    value = TARGET_DEFAULTS.get(target_id, {}).get("flash_layout_id")
    return int(value) if value is not None else None


def matching_bootloader_pids(target_id: int | None) -> tuple[int, ...]:
    chip = TARGET_CHIPS.get(target_id)
    if chip == "ch32v203":
        return USB_PID, LEGACY_PIDS[chip], LEGACY_PIDS["stm32f072"]  # F8 Monica shared the F072 PID.
    return BOOTLOADER_PIDS if chip is None else (USB_PID, LEGACY_PIDS[chip])


def same_chip(expected: int, actual: int) -> bool:
    return expected == actual or (expected in TARGET_CHIPS and TARGET_CHIPS[expected] == TARGET_CHIPS.get(actual))


def flash_board_id(target: int, installed: int, requested: int | None, capabilities: int) -> int:
    if requested in (None, installed):
        return installed
    if requested == wildcard(target):
        return requested if capabilities & BOOT_CAP_BOARD_RECORD and requested >> 16 == target else installed
    raise RuntimeError(f"device board mismatch: expected=0x{requested:08X}, device=0x{installed:08X}")


def check_wildcard_role(image: bytes, target: int, board: int) -> None:
    if wildcard_sequence(board) and (board != wildcard(target) or board >> 16 != target or not app_role(image, target)):
        raise RuntimeError("scoped board wildcard requires an updater or test image for this numeric target")



def load_image_bytes(path: pathlib.Path, pad_byte: int, write_align: int) -> tuple[bytes, int]:
    if path.suffix.lower() != ".bin":
        raise ValueError("only .bin images are supported right now")

    if write_align <= 0:
        raise ValueError("write alignment must be positive")

    image = path.read_bytes()
    if not image:
        raise ValueError("image file is empty")

    original_size = len(image)
    remainder = len(image) % write_align
    if remainder != 0:
        image += bytes([pad_byte & 0xFF]) * (write_align - remainder)

    return image, original_size


def flash_image(
    port: serial.Serial,
    image_path: pathlib.Path,
    version: int,
    flags: int,
    security_version: int,
    min_source_version: int,
    retries: int,
    retry_interval: float,
    open_retries: int,
    run_after: bool,
    pad_byte: int,
    write_align: int,
    begin_timeout: float,
    commit_timeout: float,
    manifest_path: pathlib.Path | None,
    manifest_key: pathlib.Path | None,
    manifest_key_id: int,
    manifest_nonce: bytes,
    manifest_out: pathlib.Path | None,
    encrypt_key: bytes | None,
    expected_board_id: int | None,
    expected_flash_layout_id: int | None,
    pre_encrypted: bool = False,
    expected_target: int | None = None,
) -> int:
    sequence = 1

    _, hello_payload = send_frame_and_read(
        port,
        BOOT_OP_HELLO,
        sequence,
        b"",
        retries,
        retry_interval,
        label="HELLO",
    )
    protocol_version, target_id, _, app_base, slot_size, max_chunk_size, _ = parse_hello_fields(hello_payload)
    sequence += 1
    if not MIN_FLASH_PROTOCOL_VERSION <= protocol_version <= BOOT_PROTOCOL_VERSION:
        raise RuntimeError(
            f"protocol mismatch: device=0x{protocol_version:08X}, "
            f"host supports 0x{MIN_FLASH_PROTOCOL_VERSION:08X} to 0x{BOOT_PROTOCOL_VERSION:08X}"
        )
    if protocol_version < 0x00010006 and (
        (flags & BOOT_FLAG_VERIFY_SIGNATURE) != 0 or manifest_path is not None or manifest_key is not None
    ):
        print(
            f"warning: bootloader 0x{protocol_version:08X} erases the application at BEGIN, "
            "before it checks the signature: a refused manifest leaves no application",
            file=sys.stderr,
        )

    _, device_info_payload = send_frame_and_read(
        port,
        BOOT_OP_GET_DEVICE_INFO,
        sequence,
        b"",
        retries,
        retry_interval,
        label="DEVICE_INFO",
    )
    (
        device_protocol_version,
        info_target_id,
        board_id,
        board_revision,
        flash_layout_id,
        _flash_base,
        _flash_size,
        info_app_base,
        _metadata_base,
        _metadata_size,
        _erase_size,
        info_write_size,
        info_max_chunk_size,
        capabilities,
    ) = parse_device_info_fields(device_info_payload)
    sequence += 1

    if capabilities & BOOT_CAP_UNPROVISIONED:
        raise RuntimeError("bootloader is unprovisioned; install a board-stamped bootloader image")

    if device_protocol_version != protocol_version:
        raise RuntimeError(
            f"device info protocol mismatch: hello=0x{protocol_version:08X}, "
            f"device-info=0x{device_protocol_version:08X}"
        )
    if expected_target is not None and not same_chip(expected_target, info_target_id):
        raise RuntimeError(f"requested chip {expected_target:#x}, device reports {info_target_id:#x}")
    if info_target_id != target_id:
        raise RuntimeError(
            f"device info target mismatch: hello=0x{target_id:08X}, "
            f"device-info=0x{info_target_id:08X}"
        )
    if info_app_base != app_base:
        raise RuntimeError(
            f"device info app base mismatch: hello=0x{app_base:08X}, "
            f"device-info=0x{info_app_base:08X}"
        )
    if info_max_chunk_size != max_chunk_size:
        raise RuntimeError(
            f"device info max chunk mismatch: hello={max_chunk_size}, "
            f"device-info={info_max_chunk_size}"
        )
    if expected_flash_layout_id is not None and expected_flash_layout_id != flash_layout_id:
        raise RuntimeError(
            f"device flash layout mismatch: expected=0x{expected_flash_layout_id:08X}, "
            f"device=0x{flash_layout_id:08X}"
        )

    image_board_id = flash_board_id(target_id, board_id, expected_board_id, capabilities)
    if write_align == 0:
        write_align = info_write_size or target_default_write_align(target_id)
    if begin_timeout <= 0:
        begin_timeout = target_default_begin_timeout(target_id)
    image, original_size = load_image_bytes(image_path, pad_byte, write_align)
    if manifest_key is not None:
        flags |= BOOT_FLAG_VERIFY_SIGNATURE
    if (flags & BOOT_FLAG_ENCRYPTED_IMAGE) != 0:
        flags |= BOOT_FLAG_VERIFY_SIGNATURE
        if manifest_nonce == bytes(16) and manifest_path is None:
            manifest_nonce = secrets.token_bytes(16)
    if (flags & BOOT_FLAG_ANTI_ROLLBACK) != 0:
        flags |= BOOT_FLAG_VERIFY_SIGNATURE

    if len(image) > slot_size:
        raise RuntimeError(
            f"image too large: padded_size={len(image)} slot_size={slot_size}"
        )

    usable_chunk = min(max_chunk_size, BOOT_FRAME_MAX_PAYLOAD - BOOT_DATA_PREFIX_SIZE)
    usable_chunk -= usable_chunk % write_align
    if usable_chunk == 0:
        raise RuntimeError("device reported unusable max_chunk_size")

    image_crc = crc32(image)
    manifest_payload: bytes | None = None
    upload_image = image
    if pre_encrypted and manifest_path is None:
        raise RuntimeError("--pre-encrypted needs the --manifest that was made with the image")
    if manifest_path is not None:
        manifest_payload = manifest_path.read_bytes()
        manifest_info = parse_manifest_header(manifest_payload)
        if pre_encrypted:
            # The file is ciphertext: the plaintext CRC and the version can only
            # come from the signed manifest. The bootloader checks both.
            image_crc = manifest_info["image_crc32"]
            version = manifest_info["firmware_version"]
        if manifest_info["magic"] != BOOT_MANIFEST_MAGIC:
            raise RuntimeError("manifest magic mismatch")
        if manifest_info["manifest_version"] != BOOT_MANIFEST_VERSION:
            raise RuntimeError("manifest version mismatch")
        if manifest_info["target_id"] != target_id:
            raise RuntimeError(
                f"manifest target mismatch: manifest=0x{manifest_info['target_id']:08X}, "
                f"device=0x{target_id:08X}"
            )
        manifest_board = manifest_info["board_id"]
        if manifest_board != board_id and flash_board_id(target_id, board_id, manifest_board, capabilities) != manifest_board:
            raise RuntimeError(
                f"manifest board mismatch: manifest=0x{manifest_info['board_id']:08X}, "
                f"device=0x{board_id:08X}"
            )
        image_board_id = manifest_board
        if manifest_info["flash_layout_id"] != flash_layout_id:
            raise RuntimeError(
                f"manifest flash layout mismatch: manifest=0x{manifest_info['flash_layout_id']:08X}, "
                f"device=0x{flash_layout_id:08X}"
            )
        if manifest_info["image_size"] != len(image):
            raise RuntimeError(
                f"manifest image size mismatch: manifest={manifest_info['image_size']}, "
                f"image={len(image)}"
            )
        if manifest_info["image_crc32"] != image_crc:
            raise RuntimeError(
                f"manifest image CRC mismatch: manifest=0x{manifest_info['image_crc32']:08X}, "
                f"image=0x{image_crc:08X}"
            )
        if manifest_info["firmware_version"] != version:
            raise RuntimeError(
                f"manifest version mismatch: manifest={manifest_info['firmware_version']}, "
                f"requested={version}"
            )
        manifest_flags = manifest_info["flags"]
        if (manifest_flags & BOOT_FLAG_VERIFY_SIGNATURE) == 0:
            raise RuntimeError("manifest must set BOOT_FLAG_VERIFY_SIGNATURE")
        if flags not in (0, manifest_flags):
            raise RuntimeError(
                f"manifest flags mismatch: manifest=0x{manifest_flags:08X}, requested=0x{flags:08X}"
            )
        flags = manifest_flags
        manifest_nonce = manifest_payload[BOOT_MANIFEST_NONCE_OFFSET:BOOT_MANIFEST_NONCE_OFFSET + 16]
    elif manifest_key is not None:
        check_wildcard_role(image, target_id, image_board_id)
        manifest_payload = build_signed_manifest(
            target_id,
            image_board_id,
            flash_layout_id,
            image,
            image_crc,
            version,
            flags,
            security_version,
            min_source_version,
            manifest_key_id,
            manifest_nonce,
            manifest_key,
        )
        if manifest_out is not None:
            manifest_out.write_bytes(manifest_payload)

    if (flags & BOOT_FLAG_ENCRYPTED_IMAGE) != 0:
        if manifest_payload is None:
            raise RuntimeError("--manifest or --manifest-key is required for encrypted updates")
        if not pre_encrypted:
            upload_image = aes128_ctr_crypt(image, encrypt_key or BOOT_DEV_AES128_KEY, manifest_nonce)

    print(
        f"image={image_path.name}, original_size={original_size}, padded_size={len(image)}, "
        f"crc32=0x{image_crc:08X}, app_base=0x{app_base:08X}, "
        f"target=0x{target_id:08X}, board=0x{board_id:08X}, "
        f"board_revision={board_revision}, layout=0x{flash_layout_id:08X}, "
        f"write_align={write_align}, chunk={usable_chunk}"
    )

    if manifest_payload is not None:
        _minfo = parse_manifest_header(manifest_payload)
        begin_security_version = _minfo["security_version"]
        begin_min_source_version = _minfo["min_source_version"]
    else:
        begin_security_version = security_version
        begin_min_source_version = min_source_version

    if not pre_encrypted:
        check_wildcard_role(image, target_id, image_board_id)
    begin_payload = struct.pack(
        "<9I",
        target_id,
        image_board_id,
        flash_layout_id,
        len(image),
        image_crc,
        version,
        flags,
        begin_security_version,
        begin_min_source_version,
    )
    try:
        _, begin_rsp = send_frame_and_read(
            port,
            BOOT_OP_BEGIN,
            sequence,
            begin_payload,
            retries,
            retry_interval,
            label="BEGIN",
            response_timeout=begin_timeout,
        )
    except (TimeoutError, serial.SerialException, OSError) as exc:
        print(f"BEGIN response unavailable: {exc}; reconnecting to verify state", file=sys.stderr)
        port = reconnect_after_exception(port, open_retries, retry_interval)
        _, status_payload = send_frame_and_read(
            port,
            BOOT_OP_GET_STATUS,
            0x7FFE,
            b"",
            retries,
            retry_interval,
            label="STATUS-RECOVER",
        )
        status, last_error, written_size, expected_size, _, _, _, _ = parse_status_fields(status_payload)
        print(decode_status(status_payload))
        if status != 2 or last_error != 0 or written_size != 0 or expected_size != len(image):
            raise RuntimeError("BEGIN failed and bootloader did not enter RECEIVING state") from exc
        begin_rsp = status_payload
    sequence += 1
    status, last_error, _, expected_size, _, _, _, _ = parse_status_fields(begin_rsp)
    if last_error != 0:
        raise RuntimeError(f"BEGIN failed: {decode_status(begin_rsp)}")
    print(decode_status(begin_rsp))

    if (flags & BOOT_FLAG_VERIFY_SIGNATURE) != 0:
        if manifest_payload is None:
            raise RuntimeError("--manifest or --manifest-key is required when signature verification is enabled")
        _, manifest_rsp = send_frame_and_read(
            port,
            BOOT_OP_SET_MANIFEST,
            sequence,
            manifest_payload,
            retries,
            retry_interval,
            label="SET_MANIFEST",
            # The bootloader checks the RSA signature, then erases the
            # application pages (a signed BEGIN erases nothing), before it
            # answers; a Cortex-M0 takes seconds over the signature.
            response_timeout=max(commit_timeout, SIGNATURE_CHECK_TIMEOUT),
        )
        sequence += 1
        status, last_error, _, _, _, _, _, _ = parse_status_fields(manifest_rsp)
        if last_error != 0:
            raise RuntimeError(f"SET_MANIFEST failed: {decode_status(manifest_rsp)}")
        print(decode_status(manifest_rsp))

    total_chunks = (len(upload_image) + usable_chunk - 1) // usable_chunk
    for index, offset in enumerate(range(0, len(upload_image), usable_chunk), start=1):
        chunk = upload_image[offset: offset + usable_chunk]
        payload = struct.pack("<II", offset, len(chunk)) + chunk
        _, data_rsp = send_frame_and_read(
            port,
            BOOT_OP_DATA,
            sequence,
            payload,
            retries,
            retry_interval,
            label=f"DATA {index}/{total_chunks}",
        )
        sequence += 1

        status, last_error, written_size, _, running_crc32, _, _, _ = parse_status_fields(data_rsp)
        if last_error != 0:
            raise RuntimeError(
                f"DATA failed at offset 0x{offset:08X}: {decode_status(data_rsp)}"
            )
        print(
            f"progress={written_size}/{expected_size} "
            f"({written_size * 100 // expected_size}%), running_crc32=0x{running_crc32:08X}"
        )

    commit_payload = struct.pack("<2I", len(image), image_crc)
    try:
        _, commit_rsp = send_frame_and_read(
            port,
            BOOT_OP_COMMIT,
            sequence,
            commit_payload,
            retries,
            retry_interval,
            label="COMMIT",
            response_timeout=max(commit_timeout, SIGNATURE_CHECK_TIMEOUT) if (flags & BOOT_FLAG_VERIFY_SIGNATURE) != 0
            else commit_timeout,
        )
    except (TimeoutError, serial.SerialException, OSError) as exc:
        print(f"COMMIT response unavailable: {exc}; reconnecting to verify state", file=sys.stderr)
        port = reconnect_after_exception(port, open_retries, retry_interval)
        _, status_payload = send_frame_and_read(
            port,
            BOOT_OP_GET_STATUS,
            0x7FFD,
            b"",
            retries,
            retry_interval,
            label="STATUS-COMMIT-RECOVER",
        )
        status, last_error, written_size, expected_size, running_crc32, _, _, _ = parse_status_fields(status_payload)
        print(decode_status(status_payload))
        if (
            status != 3
            or last_error != 0
            or written_size != len(image)
            or expected_size != len(image)
            or running_crc32 != image_crc
        ):
            raise RuntimeError("COMMIT failed and bootloader did not report COMMITTED state") from exc
        commit_rsp = status_payload
    sequence += 1
    status, last_error, written_size, expected_size, running_crc32, _, _, _ = parse_status_fields(commit_rsp)
    if last_error != 0 or status != 3:
        raise RuntimeError(f"COMMIT failed: {decode_status(commit_rsp)}")
    print(decode_status(commit_rsp))

    if run_after:
        try:
            _, boot_rsp = send_frame_and_read(
                port,
                BOOT_OP_BOOT_APP,
                sequence,
                b"",
                retries,
                retry_interval,
                label="BOOT_APP",
            )
            print(decode_status(boot_rsp))
        except (TimeoutError, serial.SerialException, OSError) as exc:
            print(f"BOOT_APP jump requested; device disconnected/re-enumerating: {exc}", file=sys.stderr)

    return 0


def send_command(
    port: serial.Serial | None,
    opcode: int,
    sequence: int,
    payload: bytes,
    dry_run: bool,
    retries: int,
    retry_interval: float,
) -> int:
    tx_frame = build_frame(opcode, sequence, payload)

    if dry_run:
        print(f"Tx: {format_hex(tx_frame)}")
        return 0

    assert port is not None
    expected_opcode = opcode | BOOT_OP_RESPONSE

    for attempt in range(1, retries + 1):
        port.reset_input_buffer()
        print(f"Tx[{attempt}/{retries}]: {format_hex(tx_frame)}")
        port.write(tx_frame)
        port.flush()

        try:
            wait = (port.timeout or 1.0) + response_allowance(port, len(tx_frame))
            # The deadline also ends a resync over a line that never goes
            # quiet, e.g. an application printing on the same USART.
            header, rx_payload, rx_frame = read_frame(port, time.monotonic() + wait)
        except (TimeoutError, ValueError) as exc:
            print(f"no usable answer on attempt {attempt}: {exc}", file=sys.stderr)
            if attempt < retries:
                time.sleep(retry_interval)
                continue
            return 1

        _, rx_opcode, rx_sequence, _, _, _ = header
        print(f"Rx[{attempt}/{retries}]: {format_hex(rx_frame)}")
        print(f"opcode=0x{rx_opcode:04X}, sequence={rx_sequence}")

        if rx_opcode != expected_opcode:
            print(f"unexpected opcode: expected 0x{expected_opcode:04X}", file=sys.stderr)
            if attempt < retries:
                time.sleep(retry_interval)
                continue
            return 1

        if opcode == BOOT_OP_HELLO:
            print(decode_hello(rx_payload))
        elif opcode == BOOT_OP_GET_DEVICE_INFO:
            print(decode_device_info(rx_payload))
        elif opcode == BOOT_OP_GET_STATUS:
            print(decode_status(rx_payload))
        elif opcode == BOOT_OP_GET_DIAG:
            print(decode_diag(rx_payload))
        elif opcode == BOOT_OP_GET_METADATA:
            print(decode_metadata(rx_payload))
        elif opcode == BOOT_OP_VERIFY_IMAGE:
            print(decode_verify_image(rx_payload))
        elif opcode in (BOOT_OP_CLEAR_METADATA, BOOT_OP_REBOOT, BOOT_OP_BOOT_APP, BOOT_OP_SET_MANIFEST):
            print(decode_status(rx_payload))
        else:
            print(f"payload_len={len(rx_payload)}")

        return 0

    return 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Affine bootloader smoke test and flashing tool (USB CDC or UART)")
    parser.add_argument(
        "port",
        help="serial port, for example COM5; with --transport uart also a pyserial URL such as socket://host:port",
    )
    parser.add_argument(
        "command",
        choices=[
            "hello",
            "status",
            "device-info",
            "diag",
            "metadata",
            "clear-metadata",
            "reboot",
            "verify-image",
            "probe",
            "flash",
            "app-jump",
        ],
        help="command to send",
    )
    parser.add_argument("image", nargs="?", help="application .bin image path for flash")
    parser.add_argument(
        "--transport",
        choices=["usb", "uart"],
        default="usb",
        help="usb: the bootloader's own USB CDC port, which re-enumerates on every reset; "
        "uart: a serial line (USB-UART adapter, a master's bridge) that stays put",
    )
    parser.add_argument("--baud", type=int, default=115200, help="UART baud rate (ignored by USB CDC)")
    parser.add_argument(
        "--wait-hello",
        type=float,
        metavar="SECONDS",
        help="uart: send HELLO until the bootloader answers (reset the board meanwhile), then run the command",
    )
    parser.add_argument("--timeout", type=float, default=1.0, help="read timeout in seconds")
    parser.add_argument("--interval", type=float, default=0.1, help="delay between probe commands")
    parser.add_argument(
        "--retries",
        type=int,
        default=None,
        help="tries for each command (default: 1 over usb, 5 over uart)",
    )
    parser.add_argument("--retry-interval", type=float, default=0.1, help="delay between retries")
    parser.add_argument("--open-retries", type=int, default=10, help="serial open retry count")
    parser.add_argument("--version", type=lambda value: int(value, 0), default=1, help="firmware version for BEGIN")
    parser.add_argument("--security-version", type=lambda value: int(value, 0), default=0, help="security version (SVN) driving anti-rollback; manifest v3")
    parser.add_argument("--min-source-version", type=lambda value: int(value, 0), default=0, help="minimum installed FEATURE version required before this image may apply (staged upgrade path); manifest v3")
    parser.add_argument("--target-id", type=lambda value: int(value, 0), help="target chip ID for USB discovery or offline manifest generation")
    parser.add_argument("--board-id", type=lambda value: int(value, 0),
                        help="expected or offline board ID ((chip << 16) | 0xffff is scoped to updater/test images)")
    parser.add_argument("--flash-layout-id", type=lambda value: int(value, 0), help="expected or offline flash layout ID")
    parser.add_argument("--flags", type=lambda value: int(value, 0), default=0, help="security flags for BEGIN")
    parser.add_argument("--manifest", type=pathlib.Path, help="prebuilt signed manifest to send before DATA")
    parser.add_argument("--manifest-key", type=pathlib.Path, help="RSA-2048 private key used to sign a manifest")
    parser.add_argument("--manifest-out", type=pathlib.Path, help="write the generated manifest to this path")
    parser.add_argument("--manifest-key-id", type=lambda value: int(value, 0), default=0, help="manifest signing key identifier")
    parser.add_argument(
        "--manifest-nonce",
        type=lambda value: parse_hex_bytes(value, 16),
        default=bytes(16),
        help="16-byte manifest encryption nonce as hex",
    )
    parser.add_argument(
        "--encrypted",
        action="store_true",
        help="encrypt the transmitted stream with AES-128 CTR and require a signed manifest",
    )
    parser.add_argument(
        "--anti-rollback",
        action="store_true",
        help="request anti-rollback for a signed manifest update",
    )
    parser.add_argument(
        "--encrypt-key",
        type=lambda value: parse_hex_bytes(value, 16),
        help="16-byte AES-128 CTR key as hex; defaults to the development key embedded in boot_keys.h",
    )
    parser.add_argument("--pad-byte", type=lambda value: int(value, 0), default=0xFF, help="padding byte for flash alignment")
    parser.add_argument("--write-align", type=lambda value: int(value, 0), default=0, help="override flash write alignment; 0 auto-detects known targets")
    parser.add_argument("--begin-timeout", type=float, default=0.0, help="response timeout for BEGIN in seconds; 0 uses the target's default (6 s, RP2350 12 s)")
    parser.add_argument("--commit-timeout", type=float, default=3.0, help="response timeout for COMMIT in seconds")
    parser.add_argument(
        "--encrypted-out",
        type=pathlib.Path,
        help="with --dry-run --encrypted: write the encrypted image here, for flashing later with --pre-encrypted",
    )
    parser.add_argument(
        "--pre-encrypted",
        action="store_true",
        help="the image file is already encrypted (made with --encrypted-out); needs its --manifest, no keys",
    )
    parser.add_argument("--run", action="store_true", help="boot the application after COMMIT")
    parser.add_argument("--app-jump", action="store_true", help="send Mai app command 0x25 to reboot into bootloader before flashing")
    parser.add_argument("--reconnect-delay", type=float, default=1.2, help="delay after app-jump reset before reopening the bootloader port")
    parser.add_argument("--wait-timeout", type=float, default=8.0, help="USB re-enumeration wait timeout in seconds")
    parser.add_argument("--usb-serial", help="USB serial number to match while waiting for re-enumeration")
    parser.add_argument("--usb-vid", type=parse_int_auto, default=DEFAULT_USB_VID, help="USB VID used for wait matching")
    parser.add_argument(
        "--bootloader-pid",
        type=parse_int_auto,
        help="bootloader USB PID override; by default matches the shared PID and applicable legacy PIDs",
    )
    parser.add_argument(
        "--app-pid",
        type=parse_int_auto,
        default=DEFAULT_APP_PIDS,
        help="application USB PID used for wait matching (default: either Mai role, 0x52A5 or 0x52A6)",
    )
    parser.add_argument(
        "--no-wait-bootloader",
        dest="wait_bootloader",
        action="store_false",
        default=True,
        help="do not wait for the COM port to come back after app-jump or reboot",
    )
    parser.add_argument("--wait-app", action="store_true", help="wait for the application COM port after --run")
    parser.add_argument("--dry-run", action="store_true", help="build and print frames without opening the port")
    args = parser.parse_args()

    uart = args.transport == "uart"
    if args.retries is None:
        args.retries = 5 if uart else 1
    if args.wait_hello is not None and not uart:
        parser.error("--wait-hello needs --transport uart (a USB port only appears once the bootloader runs)")
    if uart and args.app_jump:
        parser.error("--app-jump is the Mai application's USB command; over a UART reset the board or use --wait-hello")

    if args.bootloader_pid is None:
        args.bootloader_pid = matching_bootloader_pids(args.target_id)

    commands = []
    if args.command == "hello":
        commands.append((BOOT_OP_HELLO, 1, b""))
    elif args.command == "status":
        commands.append((BOOT_OP_GET_STATUS, 2, b""))
    elif args.command == "device-info":
        commands.append((BOOT_OP_GET_DEVICE_INFO, 2, b""))
    elif args.command == "diag":
        commands.append((BOOT_OP_GET_DIAG, 3, b""))
    elif args.command == "metadata":
        commands.append((BOOT_OP_GET_METADATA, 4, b""))
    elif args.command == "clear-metadata":
        commands.append((BOOT_OP_CLEAR_METADATA, 5, b""))
    elif args.command == "reboot":
        commands.append((BOOT_OP_REBOOT, 6, b""))
    elif args.command == "verify-image":
        commands.append((BOOT_OP_VERIFY_IMAGE, 7, b""))
    elif args.command == "probe":
        commands.append((BOOT_OP_HELLO, 1, b""))
        commands.append((BOOT_OP_GET_DEVICE_INFO, 2, b""))
        commands.append((BOOT_OP_GET_STATUS, 3, b""))
        commands.append((BOOT_OP_GET_METADATA, 4, b""))
    elif args.command == "app-jump":
        pass
    else:
        if not args.image:
            parser.error("flash command requires an application .bin path")

    if args.dry_run:
        if args.command == "flash":
            image_path = pathlib.Path(args.image)
            write_align = args.write_align or target_default_write_align(args.target_id or 0)
            image, original_size = load_image_bytes(image_path, args.pad_byte, write_align)
            dry_flags = args.flags | (BOOT_FLAG_VERIFY_SIGNATURE if args.manifest_key else 0)
            if args.manifest:
                manifest_info = parse_manifest_header(args.manifest.read_bytes())
                dry_flags = manifest_info["flags"]
            if args.encrypted:
                dry_flags |= BOOT_FLAG_ENCRYPTED_IMAGE
                dry_flags |= BOOT_FLAG_VERIFY_SIGNATURE
                if args.manifest_nonce == bytes(16):
                    args.manifest_nonce = secrets.token_bytes(16)
            if args.anti_rollback:
                dry_flags |= BOOT_FLAG_ANTI_ROLLBACK
                dry_flags |= BOOT_FLAG_VERIFY_SIGNATURE
            if args.manifest_key and args.manifest_out:
                if args.target_id is None:
                    parser.error("--target-id is required with --dry-run --manifest-key --manifest-out")
                board_id = args.board_id
                if board_id is None:
                    board_id = target_default_board_id(args.target_id)
                if board_id is None:
                    parser.error("--board-id is required for unknown --target-id")
                flash_layout_id = args.flash_layout_id
                if flash_layout_id is None:
                    flash_layout_id = target_default_flash_layout_id(args.target_id)
                if flash_layout_id is None:
                    parser.error("--flash-layout-id is required for unknown --target-id")
                try:
                    check_wildcard_role(image, args.target_id, board_id)
                except RuntimeError as exc:
                    parser.error(str(exc))
                manifest = build_signed_manifest(
                    args.target_id,
                    board_id,
                    flash_layout_id,
                    image,
                    crc32(image),
                    args.version,
                    dry_flags,
                    args.security_version,
                    args.min_source_version,
                    args.manifest_key_id,
                    args.manifest_nonce,
                    args.manifest_key,
                )
                args.manifest_out.write_bytes(manifest)
            if args.encrypted_out is not None:
                if not args.encrypted:
                    parser.error("--encrypted-out needs --encrypted")
                args.encrypted_out.write_bytes(
                    aes128_ctr_crypt(image, args.encrypt_key or BOOT_DEV_AES128_KEY, args.manifest_nonce)
                )
            print(
                f"flash image={image_path}, original_size={original_size}, "
                f"padded_size={len(image)}, write_align={write_align}, "
                f"crc32=0x{crc32(image):08X}, flags=0x{dry_flags:08X}, "
                f"target=0x{args.target_id or 0:08X}, "
                f"board=0x{(args.board_id if args.board_id is not None else target_default_board_id(args.target_id or 0) or 0):08X}, "
                f"layout=0x{(args.flash_layout_id if args.flash_layout_id is not None else target_default_flash_layout_id(args.target_id or 0) or 0):08X}, "
                f"sha256={hashlib.sha256(image).hexdigest()}"
            )
            return 0
        if args.command == "app-jump":
            print(f"Tx: {format_hex(build_app_command(APP_CMD_JUMP_TO_BOOTLOADER))}")
            return 0
        for opcode, sequence, payload in commands:
            result = send_command(
                None,
                opcode,
                sequence,
                payload,
                True,
                args.retries,
                args.retry_interval,
            )
            if result != 0:
                return result
        return 0

    # A UART stays the same port across resets: nothing re-enumerates, so
    # there is nothing to wait for.
    device_serial = None if uart else resolve_wait_serial(args.port, args.usb_serial)

    if args.command == "flash" and args.app_jump:
        with open_serial_port(
            args.port,
            args.baud,
            args.timeout,
            args.open_retries,
            args.retry_interval,
        ) as port:
            time.sleep(0.2)
            send_simple_app_jump(port, args.retries, args.retry_interval)
        if args.wait_bootloader:
            bootloader_port = wait_for_usb_port(
                args.usb_vid,
                args.bootloader_pid,
                device_serial,
                args.wait_timeout,
                "bootloader",
                args.target_id,
            )
            args.port = bootloader_port.device
        else:
            time.sleep(args.reconnect_delay)

    with open_serial_port(
        args.port,
        args.baud,
        args.timeout,
        args.open_retries,
        args.retry_interval,
    ) as port:
        time.sleep(0.2)
        port.reset_input_buffer()

        if args.wait_hello is not None and args.command != "app-jump":
            try:
                wait_for_bootloader_hello(port, args.wait_hello)
            except RuntimeError as exc:
                print(exc, file=sys.stderr)
                return 1

        if args.command == "app-jump":
            send_simple_app_jump(port, args.retries, args.retry_interval)
            if args.wait_bootloader and not uart:
                port.close()
                wait_for_usb_port(
                    args.usb_vid,
                    args.bootloader_pid,
                    device_serial,
                    args.wait_timeout,
                    "bootloader",
                    args.target_id,
                )
            return 0

        if args.command == "flash":
            flash_flags = args.flags
            if args.encrypted:
                flash_flags |= BOOT_FLAG_ENCRYPTED_IMAGE
            if args.anti_rollback:
                flash_flags |= BOOT_FLAG_ANTI_ROLLBACK
            try:
                result = flash_image(
                    port,
                    pathlib.Path(args.image),
                    args.version,
                    flash_flags,
                    args.security_version,
                    args.min_source_version,
                    args.retries,
                    args.retry_interval,
                    args.open_retries,
                    args.run,
                    args.pad_byte,
                    args.write_align,
                    args.begin_timeout,
                    args.commit_timeout,
                    args.manifest,
                    args.manifest_key,
                    args.manifest_key_id,
                    args.manifest_nonce,
                    args.manifest_out,
                    args.encrypt_key,
                    args.board_id,
                    args.flash_layout_id,
                    pre_encrypted=args.pre_encrypted,
                    expected_target=args.target_id,
                )
                if result == 0 and args.run and args.wait_app and uart:
                    print("--wait-app: no USB port to wait for over a UART", file=sys.stderr)
                elif result == 0 and args.run and args.wait_app:
                    port.close()
                    wait_for_usb_port(
                        args.usb_vid,
                        args.app_pid,
                        device_serial,
                        args.wait_timeout,
                        "application",
                    )
                return result
            except Exception as exc:
                best_effort_abort(port, 0x7FFF, args.retries, args.retry_interval)
                print(f"flash failed: {exc}", file=sys.stderr)
                return 1

        for index, (opcode, sequence, payload) in enumerate(commands):
            wait_reboot = opcode == BOOT_OP_REBOOT and args.wait_bootloader and not uart
            expected_target = args.target_id
            if wait_reboot and expected_target is None:
                try:
                    expected_target = connected_chip(port)
                except (RuntimeError, OSError, ValueError):
                    pass
            result = send_command(
                port,
                opcode,
                sequence,
                payload,
                False,
                args.retries,
                args.retry_interval,
            )
            if result != 0:
                return result

            if wait_reboot:
                port.close()
                time.sleep(args.reconnect_delay)
                wait_after_reboot(
                    args.usb_vid,
                    args.bootloader_pid,
                    args.app_pid,
                    device_serial,
                    args.wait_timeout,
                    expected_target,
                )
                return 0

            if index + 1 < len(commands):
                time.sleep(args.interval)

    return 0


if __name__ == "__main__":
    sys.exit(main())
