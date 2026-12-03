# Affine Uni Bootloader

Update Affine boards over USB CDC or, on STM32F072, UART. The shared core checks image integrity and supports signed manifests, encrypted streaming, and rollback protection. The target ports define flash, transport, and application handoff.

## Targets

| Target | Boards | USB PID | Application slot |
| --- | --- | --- | ---: |
| [STM32F072](targets/stm32f072/PORTING.md) | Monica, Monica Lite R1 | `0x52B2` | 102 KiB |
| [STM32G431](targets/stm32g431/PORTING.md) | Mai / Curva | `0x52B0` | 92 KiB |
| [STM32H503](targets/stm32h503/PORTING.md) | Linnea, Keychip | `0x52B1` | 88 / 40 KiB |
| [AT32F405](targets/at32f405/PORTING.md) | Reference, OTGFS1 or OTGHS | `0x52B3` | 228 KiB |
| [CH32V203](targets/ch32v203/PORTING.md) | C8, USBD or USBFS | `0x52B5` | 32 KiB |
| [RP2350 / RP2354](targets/rp2350/PORTING.md) | Pico 2, RP2354 | `0x52B4` | 2008 KiB |
| [ESP32-S3](targets/esp32s3/PORTING.md) | WeAct N16R8 | `0x52B6` | 4 MiB |

The USB VID is `0xAFF1`. The target notes record proposed identities, flash addresses, link and reset requirements, and recovery procedures. Target, board, and layout IDs are defined in [boot_target_ids.h](include/boot_target_ids.h). The [F401 layout template](targets/stm32f401/board_config.h) and [minimal platform stub](targets/stub/boot_platform_stub.c) are available for bring-up.

## Build and release

Use CMake, Ninja, Python 3, and the target toolchain. The G431 example assumes Arm GNU is on `PATH`. Set `AFFINE_ARM_NONE_EABI_TOOLCHAIN_ROOT` to use a toolchain elsewhere.

```sh
cmake -S . -B build-g431 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi-gcc.cmake -DAFFINE_BUILD_STM32G431=ON
cmake --build build-g431 --target bootloader_stm32g431 g431_bl_updater
```

Use separate build directories for variants. The target notes describe the board and transport options, pinned SDKs, and explicit updater targets. STM32 HAL and USB middleware subsets are vendored under [third_party/](third_party/).

`tools/release.sh` packages the bootloaders and updater applications into `dist/release/`. Activate ESP-IDF v6.1.1 or point `AFFINE_ESP32S3_BUILD_ROOT` at the `esp32s3` output directory from `tools/ci_esp32s3.sh`. The ESP32-S3 factory recipe and images are also available in `esp32s3_factory.zip`.

## Flashing

`tools/boot_test.py` uses Python 3 with pyserial and uses OpenSSL for signing.

```sh
py tools/boot_test.py COM3 flash app.bin --app-jump --run --wait-app
py tools/boot_test.py COM10 flash app.bin --manifest-key key.pem --manifest-key-id 2 --run
py tools/boot_test.py COM10 probe
py tools/boot_test.py COM7 flash app.bin --transport uart --wait-hello 10 --run
```

Run `py tools/boot_test.py --help` for the complete command list. Use `flash --dry-run --manifest-out` to create a manifest without a board. The tool speaks protocol 1.6 and can also flash 1.5.

A host sends one request at a time and retries with the same sequence. The bootloader resynchronizes on `AFFB` and deduplicates completed DATA and COMMIT requests. An update sends BEGIN, SET_MANIFEST for signed images, DATA in order, and COMMIT. Signed updates check the manifest before erasing. See [boot_protocol.h](include/boot_protocol.h) for the wire format.

Unsigned updates are allowed by default. Production builds need their own `AFFINE_BOOT_KEYS_HEADER` and appropriate [update policy](include/boot_policy.h). Use `--encrypted` for AES-128-CTR streaming and `--anti-rollback` to enforce a stored version floor for that update. See the target notes for application linking and one-shot bootloader requests.

## Tests

- `python3 tests/host/run.py` runs host simulations and fake-flash tests.
- `bash tools/ci.sh` builds and inspects the Arm and RISC-V targets and runs the host suite.
- `bash tools/ci_esp32s3.sh` builds and inspects the ESP32-S3 projects and checks offline manifests.

## License

[Apache License 2.0](LICENSE). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the vendored dependencies.
