"""Common Cortex-M updater ELF, capsule and SRAM busy-code inspection."""
import hashlib
import pathlib
import re
import runpy
import shutil
import struct
import subprocess
import zlib


def require(ok, message):
    if not ok:
        raise ValueError(message)


def check(directory, target, variant):
    directory = pathlib.Path(directory)
    module = runpy.run_path(str(pathlib.Path(__file__).with_name("embed_updater_image.py")))
    at32 = target == "at32f405"
    name = f"at32f405_bl_updater_{variant}" if at32 else "stm32h503_bl_updater" + ("_keychip" if variant == "keychip" else "")
    stem = directory / name
    data, header, entries, loads = module["arm_elf"](stem.with_suffix(".elf"))
    symbols = {name: entry[0] for name, entry in entries.items()}
    binary = stem.with_suffix(".bin").read_bytes()
    request = 0x20019700 if at32 else 0x20007F00
    limit = 233472 if at32 else 40960 if variant == "keychip" else 90112
    require(0 < len(binary) <= limit and len(binary) % 16 == 0, "slot/write alignment")
    require(symbols["updater_vectors"] == 0x08006000, "app vector base")
    sp, reset, nmi = struct.unpack_from("<3I", binary)
    require(sp == request == symbols["_estack"] == symbols["__boot_request"], "stack/request reservation")
    require(reset == header[4] == symbols["Reset_Handler"] and reset & 1, "entry/reset vector")
    require(symbols["__updater_image_size"] == len(binary), "BIN extent")
    for ph in loads:
        offset = ph[3] - 0x08006000
        require(0 <= offset < offset + ph[4] <= len(binary), "load outside app")
        require(data[ph[1]:ph[1] + ph[4]] == binary[offset:offset + ph[4]], "ELF/BIN load mismatch")
    lo, hi = symbols["__ram_flash_start"], symbols["__ram_flash_end"]
    require(0x20000000 <= symbols["_sdata"] <= lo < hi <= symbols["_edata"], "RAM worker not copied")
    require(0x08006000 <= symbols["_sidata"] < symbols["__updater_load_end"], "RAM worker LMA")
    require(symbols["_ebss"] <= symbols["__stack_bottom"] == request - 4096, "stack overlaps data")
    require(symbols["ram_vectors"] % 512 == 0 and hi <= symbols["ram_vectors"] and
            symbols["ram_vectors"] + 512 <= symbols["_ebss"], "SRAM vector table")
    busy = ("flash_wait", "flash_open", "updater_watchdog", "updater_erase", "updater_program",
            "updater_lock", "NMI_Handler", "fault_halt")
    for function in busy:
        require(lo <= (symbols[function] & ~1) < hi, f"busy/ECC callee outside SRAM: {function}")
    require(nmi == symbols["NMI_Handler"], "NMI vector does not use SRAM handler")
    forbidden = ("HAL_FLASH_", "FLASH_OB", "flash_usd_", "flash_epp_", "flash_fap_", "flash_otp_")
    require(not any(name.startswith(forbidden) for name in symbols), "option/OTP/protection or broad HAL flash code linked")
    objdump = shutil.which("arm-none-eabi-objdump")
    require(objdump is not None, "arm-none-eabi-objdump is required for RAM closure check")
    disassembly = subprocess.check_output([objdump, "-d", str(stem.with_suffix(".elf"))], text=True)
    for line in disassembly.splitlines():
        insn = re.match(r"\s*([0-9a-f]+):\s+(?:[0-9a-f]{4}\s+)+([a-z.]+)\s+(.*)", line)
        if not insn or not lo <= int(insn[1], 16) < hi:
            continue
        mnemonic, operand = insn[2].split(".")[0], insn[3]
        if mnemonic.startswith("b") and mnemonic not in ("bic", "bics", "bfi", "bfc", "bkpt"):
            direct = re.match(r"([0-9a-f]+)\s+<", operand)
            if direct:
                require(lo <= int(direct[1], 16) < hi, f"SRAM branch leaves SRAM: {line.strip()}")
            else:
                require(mnemonic == "bx" and operand == "lr", f"unresolved SRAM branch: {line.strip()}")
    # Reset must actually install ram_vectors in VTOR, not merely allocate it.
    reset_body = re.search(r"<Reset_Handler>:(.*?)(?=\n[0-9a-f]+ <|\Z)", disassembly, re.S)
    body = reset_body[1] if reset_body is not None else ""
    vtor_store = "e000ed08" in body or ("e000ed00" in body and
                 re.search(r"str\s+r\d+, \[r\d+, #8\]", body) is not None)
    require(vtor_store and f"{symbols['ram_vectors']:08x}" in body,
            "startup does not install SRAM VTOR")
    boot_name = "bootloader_at32f405" if at32 else "bootloader_stm32h503"
    boot, identity, geometry = module["inspect_arm"](directory / (boot_name + ".bin"),
                                                   directory / (boot_name + ".elf"), target)
    offset = symbols["g_updater_header"] - 0x08006000
    raw = binary[offset:offset + 116]
    fields = struct.unpack("<10I32s2I32sI", raw)
    require(fields[:2] == (0x55424641, 2) and zlib.crc32(raw[:-4] + bytes(4)) == fields[-1], "capsule header CRC/ABI")
    require(fields[2:6] == identity and fields[6:9] == (*geometry, len(boot)), "capsule IDs/geometry")
    require(identity[3] == (2 if variant == "otghs" else 1), "USB variant")
    if not at32:
        require((identity[2] == 0x48354B43) == (variant == "keychip"), "H503 layout/name")
    offset = symbols["g_updater_image"] - 0x08006000
    payload = binary[offset:offset + 24576]
    require(payload == boot + b"\xff" * (24576 - len(boot)), "embedded boot image")
    require(zlib.crc32(payload) == fields[9] and hashlib.sha256(payload).digest() == fields[10], "capsule CRC/SHA")
    prefix = "AFFINE_AT32_UPDATER" if at32 else "AFFINE_H503_UPDATER"
    cache = dict(re.findall(r"^(" + prefix + r"_CURRENT_(?:BIN|ELF)):FILEPATH=(.*)$",
                            (directory / "CMakeCache.txt").read_text(encoding="utf-8"), re.M))
    current_bin, current_elf = (cache.get(prefix + "_CURRENT_" + suffix, "") for suffix in ("BIN", "ELF"))
    require(bool(current_bin) == bool(current_elf), "incomplete strict configuration")
    if current_bin:
        current, current_ids, current_geometry = module["inspect_arm"](pathlib.Path(current_bin), pathlib.Path(current_elf), target)
        require((current_ids, current_geometry) == (identity, geometry), "strict reference identity")
        require(fields[11:14] == (len(current), zlib.crc32(current), hashlib.sha256(current).digest()), "strict reference fingerprint")
    else:
        require(fields[11:14] == (0, 0, bytes(32)), "default must omit old-image fingerprint")
    print(f"PASS {name}: BIN={len(binary)}, headroom={limit-len(binary)}, "
          f"RAM busy/NMI closure={lo:#x}..{hi:#x}, SRAM vectors={symbols['ram_vectors']:#x}, "
          f"capsule CRC/SHA/IDs/layout/variant, {'strict' if current_bin else 'default'}")
