# LightBotESPFlasher

**English** · [Українська](README.uk.md)

A tool for flashing power sensors onto ESP8266 (NodeMCU v3 / D1 Mini) and ESP32 (DOIT DevKit V1) boards over USB. It always installs the latest signed stable firmware from this repository.

Download for Windows: https://github.com/ancenter912-oss/ESP_bot_lightning/releases/download/flasher-latest/LightBotESPFlasher.exe

No install needed to flash from a browser (Chrome or Edge): the `docs/index.html` page (web flasher) describes the same steps.

> The interface is available in English and Ukrainian. Choose the language in the top-right corner of the window (**Language**) or start with `--lang en|uk`. The choice is remembered; on first start the program uses Ukrainian on a Ukrainian or Russian Windows and English otherwise.

## Quick start

1. Connect the board with a USB cable that carries data (not charge-only). If the board does not show up as a COM port, install the CH340 (WCH) or CP210x (Silicon Labs) driver.
2. Close any serial monitor and the Arduino IDE: they hold the COM port.
3. Run `LightBotESPFlasher.exe` (a single portable file, no installation). Choose the board: ESP8266 or ESP32. Before erasing, the flasher reads the chip on every COM port and stops that port if the connected board differs from the selected one, so a wrong choice writes nothing.
4. Choose the mode (see below) and press **Flash all USB boards**. You can connect several boards through a USB hub and flash them all at once.
5. Wait for the "done" status and the firmware version in the log. Do not unplug the cable earlier.
6. Then set up the board: Wi-Fi and bot connection (see [After flashing](#after-flashing)).

The **Step-by-step guide** button shows the same steps. In a console: `python tools/esp_flasher.py --guide`.

## Flashing modes

| Mode | When to choose | What happens |
|------|----------------|--------------|
| Clean (default) | A new board or one with unknown firmware | Flash is erased and the firmware is installed from scratch. Wi-Fi, the sensor's personal key and tokens are lost. |
| **Keep Wi-Fi and Telegram settings** | The board already works for you and only needs a new version | Erase is skipped; Wi-Fi and the sensor's personal key stay. On ESP32 only the application is written. |
| **Erase selected boards (wipe flash)** button | Hand the board over, start from zero, or remove your Wi-Fi from it | After confirmation the whole flash is erased and nothing is written: firmware, Wi-Fi, keys and tokens are gone. Flash the board again to use it. |

In clean mode ESP32 gets the merged image `firmware.merged.bin` (bootloader, partition table, application).

If ESP32 is stuck at `Connecting...`: hold `BOOT`, press flash, and release `BOOT` once writing starts.

## Where the firmware comes from and how it is verified

1. The program resolves the SHA of the latest `main` commit and downloads `version.txt`, `firmware.bin` and `firmware.bin.sig` from that same commit. The files are always consistent, and the GitHub cache cannot serve an old version.
2. The `firmware.bin.sig` signature is checked (RSA-2048, SHA-256 over the string `<version>\n` plus the image). The public key is built into the program. A tampered or corrupted image is never flashed. For ESP32 it also checks that the merged image contains exactly the signed application.
3. If GitHub is unreachable or the signature does not match, the baseline firmware bundled in the `.exe` is used (also signature-checked). It may be older; after boot the board updates itself over the air (OTA).
4. The bundled firmware stays current automatically: the `.exe` is rebuilt after every firmware publish to `main` and after every beta-to-stable promote.
5. The program installs the stable channel. The **Test board: receive updates from the beta channel** checkbox or `--channel beta` moves the board to beta over-the-air updates.

Flashing your own unsigned build (for example from a feature-branch CI run) is possible only in developer mode with `--allow-unsigned`.

## Command line

```
python tools/esp_flasher.py --cli --board esp8266 --port COM4
python tools/esp_flasher.py --cli --board esp32 --all --max-parallel 4
python tools/esp_flasher.py --cli --board esp8266 --port COM4 --keep-config
python tools/esp_flasher.py --guide --lang uk
python tools/esp_flasher.py --self-test
```

| Flag | Purpose |
|------|---------|
| `--cli` | No window. Ports are detected automatically unless `--port` is given |
| `--board esp32\|esp8266` | Board (default `esp32`) |
| `--port COM4 [COM5 ...]` | One or more ports, flashed in parallel |
| `--all` | Flash every detected USB board |
| `--max-parallel N` | How many boards at once (default 8) |
| `--keep-config` | Do not erase flash, keep Wi-Fi and the key |
| `--erase-only` | Only wipe the whole flash, write nothing (cannot be combined with `--keep-config`) |
| `--baud N` | Speed (default 460800) |
| `--server https://...` | Bot address stored on the board (default: the shared bot). Changing it clears the token, personal key and portal password |
| `--village "Name"` | Village label stored on the board |
| `--channel beta\|stable` | Over-the-air update channel |
| `--guide` | Print the step-by-step guide |
| `--allow-unsigned` | Developer only: flash an image without a signature |
| `--lang en\|uk` | Interface, log and guide language (remembered for the next start) |
| `--self-test` | Checks without a board (EN/UK strings, signatures, formats, parallel flashing) |

Requires Python 3.11+ and the `esptool`, `pyserial`, `cryptography` packages.

## After flashing

1. A new board opens the `Light-Sensor-Setup` Wi-Fi network. Connect from a phone, choose your home Wi-Fi, enter its password and the street (required, without a house number).
2. Leave the token fields empty: an empty field means "keep", a `-` clears the value. ESP8266: the initial access point password is `adminadmin`, and the portal requires you to set your own (8+ characters). ESP32 uses the password pushed by the bot, otherwise `PORTAL_PASSWORD` from the repository secret or `secrets.h`.
3. The sensor requests a connection to the shared bot by itself. The admin receives "New sensor requests connection" and has to press "Approve".
4. Check: in the bot open Admin → Sensors; the sensor must be online. Without soldering you can short `D5` and `G` (ESP8266) or `D13` and `GND` (ESP32): the bot shows "power on".
5. From then on the firmware updates itself over the air (OTA, signed images).

If the sensor does not come online after a clean flash, it has a new personal key while the bot remembers the old one. In the bot open Admin → Sensors, press 🔑 next to that sensor (reset personal key), then reboot the board.

## Button reset and recovery without a cable

| Action with `FLASH` (ESP8266) / `BOOT` (ESP32) | Result |
|---|---|
| Hold 5 s and release (LED blinks twice) | Opens the config portal, everything is kept |
| Hold 15 s and release (LED blinks fast) | Factory reset: Wi-Fi, tokens, personal key, bot address, portal password |
| Hold longer than 30 s | Nothing: treated as a stuck contact |

After a factory reset the sensor reaches the bot with a new key: the admin has to press "Accept new key". After the shared token changes, the bot sends "Sensor asks to re-issue the shared token".

The ESP8266 portal password is set by the owner; the bot neither receives nor changes it. A forgotten password can only be recovered with a factory reset (back to `adminadmin`).

## Update channels

A build on `main` is published to the `beta` channel only (`esp8266/beta/`, `esp32/beta/`). Boards on `stable` get it after a manual run of the "Promote beta firmware to stable" workflow. Order: move a test board to beta (`--channel beta` or the `CHANNEL beta` serial command), wait for the update, check it, then promote.

ESP32 rolls back to the previous firmware if the new one cannot reach the update server or reboots before doing so. ESP8266 has no automatic rollback.

## Troubleshooting

| Symptom | What to do |
|---------|------------|
| Board is not listed | Another USB cable (with data), CH340/CP210x driver, another USB port |
| "Port busy" or access denied | Close the serial monitor, Arduino IDE and other flashers |
| `Connecting...` never passes (ESP32) | Hold `BOOT`, release once writing starts |
| "Firmware signature mismatch" | Files on GitHub were being updated during the download: retry in a minute. If it repeats, do not flash: the image is corrupted or tampered with |
| "Could not download from GitHub" | No internet: the bundled firmware will be used |
| After flashing the LED blinks and the board is offline | Connect to `Light-Sensor-Setup` and enter Wi-Fi again |

## For developers

- Building the `.exe` and publishing the `flasher-latest` release: `.github/workflows/build-flasher-exe.yml` (runs on changes to `tools/esp_flasher.py` and after the firmware build and "Promote beta firmware to stable" workflows on `main`).
- The signing key is created once: `python tools/ota_keys.py setup`. The private key is kept outside the repository (`~/.korotych-ota/`) and in the GitHub secret `OTA_SIGNING_KEY`. The script writes the public key into `ota_public.pem`, both `ota_pubkey.h` files and this flasher. Keep a copy of the private key: without it sensors can only be updated by cable.
- CI on `main` refuses to publish firmware without the `OTA_SIGNING_KEY` secret.
- UI strings live in `STRINGS` and `FLASH_GUIDE_STEPS` in `esp_flasher.py`; `--self-test` fails if a key or a `{placeholder}` is missing in one of the languages.
- Other tools: `esp_auto_tester.py` (auto-test, `run_test.bat`) and `esp_log_grabber.py` (logs over USB) — see the [root README](../README.md#auto-tester).
