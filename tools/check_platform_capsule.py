"""Checks that a linked capsule binds the expected flash image and identity."""

import hashlib
import re
import struct
import zlib

from embed_updater_image import require


def check_capsule(raw, payload, replacement, identity, geometry, current=None):
    fields = struct.unpack("<10I32s2I32sI", raw)
    require(fields[:2] == (0x55424641, 2) and zlib.crc32(raw[:-4] + bytes(4)) == fields[-1], "capsule header")
    require(fields[2:9] == (*identity, *geometry, len(replacement)), "capsule identity/geometry")
    require(payload == replacement + b"\xff" * (geometry[0] - len(replacement)), "capsule source content")
    require((zlib.crc32(payload), hashlib.sha256(payload).digest()) == fields[9:11], "capsule CRC/SHA")
    fingerprint = (len(current), zlib.crc32(current), hashlib.sha256(current).digest()) if current else (0, 0, bytes(32))
    require(fields[11:14] == fingerprint, "strict fingerprint")


def cache_values(directory, prefix):
    return dict(re.findall(r"^(" + prefix + r"[A-Z0-9_]+):[^=]+=([^\r\n]*)$",
                           (directory / "CMakeCache.txt").read_text(encoding="utf-8"), re.M))


def check_linked_capsule(binary, symbols, base, replacement, identity, geometry, current=None):
    header, payload = (symbols[name] - base for name in ("g_updater_header", "g_updater_image"))
    check_capsule(binary[header:header + 116], binary[payload:payload + geometry[0]],
                  replacement, identity, geometry, current)
