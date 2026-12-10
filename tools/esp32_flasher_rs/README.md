# LightBotESP32Flasher (Rust)

Single-binary flasher for **ESP32** only (DOIT DevKit V1 / ESP-WROOM-32). Rust port of `tools/esp_flasher.py`.

## Build (Windows, GNU toolchain)

Requirements: `rustup` with `stable-x86_64-pc-windows-gnu`, and a MinGW-w64 binutils set
(`dlltool.exe` together with `as.exe`, for example from w64devkit or MSYS2) in `PATH`.
The MSVC toolchain with Visual Studio Build Tools works too.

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
```

`--help` lists every flag. `--self-test` checks the built-in key and a bundled `esp32\` folder without hardware.

## Safety rules

- The chip is detected before anything is erased or written; only ESP32 is accepted.
- Firmware must carry a valid RSA signature (`--allow-unsigned` is for development only).
- A signature failure stops the run; the bundled copy is never used after it.
- The bundled `esp32\` copy (next to the `.exe`, one level up, or in the current folder) is used only
  when GitHub cannot be reached, and never if it is older than the version seen on GitHub.

## Known limitation (same as the Python flasher)

"Keep settings" writes the application to the first OTA slot (`0x10000`). A board that already updated
itself over the air may be booting from the second slot and would keep running the old firmware.
Use a clean flash in that case.

## ESP32-C6 variant

```
cargo build --release --features c6
```

Accepts only ESP32-C6 and reads firmware from the `esp32c6\` folder next to the `.exe`.
No signed C6 firmware is published, so a locally built image needs `--allow-unsigned`.
