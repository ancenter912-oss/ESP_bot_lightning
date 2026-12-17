# LightBotESP32Flasher (Rust)

Single-binary flasher. Rust port of `tools/esp_flasher.py`. The board is chosen by hand:

| `--board` | Board | Chip (chip id) | Bootloader in `firmware.merged.bin` | Firmware folder |
|---|---|---|---|---|
| `esp32` (default) | DOIT DevKit V1 / ESP-WROOM-32 | ESP32 (0) | 0x1000 | `esp32/` |
| `esp32c3` | ESP32-C3 Super Mini | ESP32-C3 (5) | 0x0 | `esp32c3/` |
| `esp32c6xiao` | Seeed XIAO ESP32-C6 | ESP32-C6 (13) | 0x0 | `esp32c6xiao/` |

In the window the board is picked from the "Board" list.

## Build (Windows, GNU toolchain)

Requirements: `rustup` with `stable-x86_64-pc-windows-gnu`, and a MinGW-w64 binutils set
(`dlltool.exe` together with `as.exe`, for example from w64devkit or MSYS2) in `PATH`.
The MSVC toolchain with Visual Studio Build Tools works too.
Put only `dlltool.exe` and `as.exe` on `PATH`, not the whole w64devkit `bin`: its `x86_64-w64-mingw32-gcc`
would replace Rust's bundled linker and the link fails with `cannot find -lgcc_eh`.

```powershell
cargo fmt --check
cargo clippy --all-targets -- -D warnings
cargo test
cargo build --release
```

Result: `target\release\LightBotESP32Flasher.exe`.

Without MinGW binutils only the core logic can be tested: `cargo test --no-default-features`.

## Usage

Run without arguments to open the window. Headless:

```powershell
LightBotESP32Flasher.exe --cli --all
LightBotESP32Flasher.exe --cli --port COM3 COM4 --keep-config
LightBotESP32Flasher.exe --cli --port COM3 --server https://svitlo.lightbot.dev --village "Name" --channel beta
LightBotESP32Flasher.exe --cli --board esp32c3 --port COM5
LightBotESP32Flasher.exe --cli --board esp32c6xiao --all
```

`--help` lists every flag. `--self-test` checks the built-in key and the bundled folder of every board (`esp32\`, `esp32c3\`,
`esp32c6xiao\`; `esp32c6\` in the `c6` build) without hardware.

## Safety rules

- The chip is detected before anything is erased or written; it must match the selected board, otherwise
  nothing is written and the log names the selected board and the chip that was found.
- The image header chip id (offset 12) must match the board, in `firmware.bin` and in both the bootloader and
  the application of `firmware.merged.bin`.
- The board tag `LSBOARD=<key>;` in the application (`firmware.bin` and the application part of
  `firmware.merged.bin`): `esp32c3` and `esp32c6xiao` images must carry their own tag and no other;
  `esp32` and `esp32c6` images may have no tag, but a tag of another board is refused.
- XIAO ESP32-C6 and ESP32-C6 DevKitC-1 have the same chip (id 13): the chip check cannot tell the connected
  boards apart (the log says so for every ESP32-C6). The tag check only guarantees that the file matches the
  selected board, so pick the board carefully.
- Firmware must carry a valid RSA signature (`--allow-unsigned` is for development only).
- A signature failure stops the run; the bundled copy is never used after it.
- The bundled copy (`esp32\`, `esp32c3\` or `esp32c6xiao\` next to the `.exe`, one level up, or in the
  current folder) is used only when GitHub cannot be reached, and never if it is older than the version
  seen on GitHub.

## ESP32-C3 Super Mini and XIAO ESP32-C6

- Firmware is taken from the stable folders `esp32c3/` and `esp32c6xiao/`. Until a beta build is promoted
  there, flashing stops with "No ... firmware ... may not be published yet".
- Boot mode: if the board is not found, unplug USB, hold BOOT, plug USB back in, release BOOT, press Flash.
- A clean flash writes the full 4 MB `firmware.merged.bin` from 0x0 and erases NVS: the board loses its Wi-Fi
  settings and opens the Light-Sensor-Setup access point again.

## Known limitation (same as the Python flasher)

"Keep settings" writes the application to the first OTA slot (`0x10000`). A board that already updated
itself over the air may be booting from the second slot and would keep running the old firmware.
Use a clean flash in that case.

## ESP32-C6 DevKitC-1 variant

```
cargo build --release --features c6
```

Replaces the `esp32` board with `esp32c6` (ESP32-C6 DevKitC-1, firmware from the `esp32c6\` folder) as the
default; `esp32c3` and `esp32c6xiao` stay available.
No signed DevKitC-1 firmware is published, so a locally built image needs `--allow-unsigned`.
