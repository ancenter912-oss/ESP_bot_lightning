# ESP_bot_lightning — 220 V mains presence sensors

**English** · [Українська](README.uk.md)

Firmware, signed Pull-OTA, and flashing, diagnostics and auto-test tools for power sensors that report to `@KorotychLightbot` (`https://svitlo.lightbot.dev/api/meter`) and, optionally, to a personal Telegram bot.

| Platform | Status | Board | Stable | Beta | Folder |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **ESP32** | **Primary** | 30-pin ESP32 DOIT DevKit V1 (`ESP-WROOM-32`) | `v2.0.5` | `v2.0.7` | `esp32/` |
| ESP8266 | Legacy (supported) | LoLin NodeMCU v3 (ESP-12E) / Wemos D1 Mini | `v1.0.27` | `v1.0.27` | `esp8266/` |

> **Release flow:** every push to `main` builds and signs the firmware and publishes it to the `beta` channel (`<platform>/beta/`). Boards on the `stable` channel, the web flasher and the Windows flasher only get it after the manual **Promote beta firmware to stable** workflow. Builds from `feature/**`, `fix/**` and `feat/**` branches are available only as GitHub Actions artifacts (see [Flashing a build before release](#flashing-a-build-before-release)).

---

## Repository layout

```text
esp32/
├── light_sensor_esp32_opto/
│   ├── light_sensor_esp32_opto.ino     # ESP32 firmware (FW_VERSION)
│   ├── ota_pubkey.h                # Public key for OTA signature checks
│   ├── tls_roots.h                 # Pinned root certificates (Render, Telegram)
│   ├── secrets.h.example           # Template for local secrets (copy to secrets.h)
│   └── secrets.h                   # Local secrets (never commit!)
├── version.txt                     # Stable channel version
├── firmware.bin / .sig             # Stable app image (0x10000) + RSA signature
├── firmware.merged.bin             # Stable full image (0x0)
└── beta/                           # Beta channel: same file set, published by CI
esp8266/
├── light_sensor_esp8266_opto/
│   ├── light_sensor_esp8266_opto.ino   # ESP8266 firmware
│   ├── ota_pubkey.h
│   ├── tls_roots.h
│   └── secrets.h.example
├── version.txt                     # Stable channel version
├── firmware.bin / .sig             # Stable image (0x0) + RSA signature
└── beta/                           # Beta channel
docs/
├── index.html                      # Web flasher (esp-web-tools, ESP32 / ESP8266 tabs)
├── manifest-esp32.json             # Updated on promote to stable
├── manifest-esp8266.json
└── manifest.json
tools/
├── esp_flasher.py                  # LightBotESPFlasher, GUI/CLI (ESP32 / ESP8266)
├── flash_esp.bat                   # Windows launcher for the flasher
├── esp_auto_tester.py              # 7-step USB + HTTP auto-test with a Telegram report
├── run_test.bat                    # One-click auto-test launcher
├── esp_log_grabber.py              # Pull LittleFS logs over USB
├── ota_keys.py                     # One-time OTA signing key setup
└── tester_secrets.json.example     # Template for the report bot token
.github/workflows/
├── build-esp32.yml                 # Build ESP32, merged image, sign, publish to beta
├── build-esp8266.yml               # Build ESP8266, sign, publish to beta
├── promote-firmware.yml            # Manual: verify beta signature, copy to stable, update manifests
└── build-flasher-exe.yml           # Build LightBotESPFlasher.exe, release flasher-latest
ota_public.pem                      # OTA signing public key
.agents/                            # Local only (git-ignored): diagrams, HTML/MD guides, kits
```

## ESP32 documentation

| File | Purpose |
| :--- | :--- |
| [`ESP32_Wiring_Diagram.svg`](.agents/ESP32_Wiring_Diagram.svg) | Wiring diagram with all 30 pins |
| [`ESP32_Wiring_Guide.html`](.agents/ESP32_Wiring_Guide.html) | Mounting, soldering / Dupont, electrical safety |
| [`ESP32_NoSolder_Dummy_Guide.html`](.agents/ESP32_NoSolder_Dummy_Guide.html) | First run without soldering, for beginners |
| [`ESP32_Test_Guide.md`](.agents/ESP32_Test_Guide.md) / [`.html`](.agents/ESP32_Test_Guide.html) | Manual checks and diagnostics |
| [`ESP32_AutoTester_Guide.md`](.agents/ESP32_AutoTester_Guide.md) / [`.html`](.agents/ESP32_AutoTester_Guide.html) | Auto-test from a PC |
| [`Инструкция_прошивки_ESP32.html`](.agents/Korotych_ESP32_Flasher_Kit/Инструкция_прошивки_ESP32.html) | End-user flashing guide (Russian) |

> `.agents/` is listed in `.gitignore`, so these files exist only in the local copy and the links do not open on GitHub. Share them separately. `ESP32_Wiring_Guide.html` loads the diagram from the SVG next to it, so send both files together.

---

## ESP32 wiring (30-pin DOIT DevKit V1)

Place the board **antenna up, Micro-USB down**. The **`EN`** button is left of the USB port, **`BOOT`** is right of it. The blue LED is on `D2` (`GPIO2`). The USB-UART chip is usually `CP2102`, `CH340` or `CH9102`.

| # from top | Left row | Right row |
| :---: | :--- | :--- |
| 1 | `EN` | `D23` |
| 2 | `VP` | `D22` |
| 3 | `VN` | `TX0` |
| 4 | `D34` | `RX0` |
| 5 | `D35` | `D21` |
| 6 | `D32` | `D19` |
| 7 | `D33` | `D18` |
| 8 | `D25` | `D5` |
| 9 | `D26` | `TX2` |
| 10 | `D27` | `RX2` |
| 11 | `D14` | **`D4`** — portal button (optional) |
| 12 | `D12` | `D2` — blue LED |
| 13 | **`D13`** — 220 V input | `D15` |
| 14 | **`GND`** | `GND` |
| 15 | `VIN` (5 V) | **`3V3`** |

| Firmware signal | GPIO | Pin | Mode |
| :--- | :--- | :--- | :--- |
| `PIN_OPTO` — optocoupler output | `GPIO13` | `D13` | `INPUT_PULLUP`, active `LOW` |
| `PIN_RESET_CFG` — Wi-Fi portal | `GPIO4` | `D4` | `INPUT_PULLUP`, active `LOW`, hold 5 s |
| `PIN_BOOT_BTN` — same function | `GPIO0` | `BOOT` button | hold 5 s on a running board |
| `PIN_LED` — indicator | `GPIO2` | `D2` (on board) | active `HIGH`: on with 220 V, blinks during OTA, 3 flashes when the portal starts |

### No-solder test: `D13` + `GND`

On the **left** row, `D13` (3rd from the bottom) and `GND` (2nd from the bottom, directly above `VIN`) are adjacent; `3V3` is on the other side of the board (bottom-right corner).

1. Short `D13 ↔ GND` for 4+ s → LED on, status **"220 V ON"**.
2. Open it for 11+ s → LED off, **"220 V OFF"**.
3. Openings shorter than 10 s must not change the status: loss of 50 Hz must last 10 s, return 3 s. Such short dropouts are written to `/diag.log` as `Glitch` and sent to the bot as `glitch_count` and `last_glitch_ms`.
4. After "220 V OFF" the sensor repeats the report every 10 s for one minute so the bot quickly collects consecutive OFF reports.

> **Never short `3V3 ↔ GND` or `VIN ↔ GND`.** `VIN` sits right below `GND`: a female-female Dupont jumper placed exactly on `D13` and `GND` is safer than tweezers.

### 220 V optocoupler module (`PC817` / `LTV-814`)

| Module | Connect to |
| :--- | :--- |
| `L` / `N` (high-voltage side) | outlet **upstream of the router's UPS** |
| `OUT` (collector / `S`) | `D13` |
| `GND` | `GND` (left row, below `D13`) |
| `VCC` (if present on the output side) | `3V3` (bottom-right pin), **not 5 V** |

- **ESP32 power:** `5 V` from the router's UPS via Micro-USB **or** `VIN` + `GND` (one of the two).
- The module output must **pull `D13` to `GND`** while 220 V is present.
- Use only a ready-made isolated module. Never connect a bare `PC817` chip to 220 V.
- ⚠ **The `L/N` side is lethal.** Do not touch it while plugged in; mount only in a closed insulating enclosure.

---

## Flashing

### 1. From the browser (Web Serial)

`docs/index.html` uses `esp-web-tools`; with GitHub Pages enabled it is served at `https://ancenter912-oss.github.io/ESP_bot_lightning/`. Chrome or Edge on a PC → **ESP32** or **ESP8266** tab → "Flash from the browser" → pick the COM port. The page installs the **stable** version listed in `docs/manifest-*.json`. The page is in English and Ukrainian (EN / УКР switch at the top, or `?lang=en` / `?lang=uk`); the default follows the browser language.

This is a **clean install**: the ESP32 image `firmware.merged.bin` is written at `0x0` and overwrites NVS, where Wi-Fi settings live. To update while keeping Wi-Fi, use the Windows flasher.

### 2. Windows flasher (LightBotESPFlasher)

[`LightBotESPFlasher.exe`](https://github.com/ancenter912-oss/ESP_bot_lightning/releases/download/flasher-latest/LightBotESPFlasher.exe) (no Python needed), or from the repository:

```powershell
tools\flash_esp.bat
tools\flash_esp.bat --cli --port COM5
tools\flash_esp.bat --cli --port COM5 --keep-config
python tools/esp_flasher.py --board esp32
python tools/esp_flasher.py --lang uk
```

The board type is detected on each port automatically (`--board auto`, the default; **Auto** in the GUI), so ESP32 and ESP8266 boards can be mixed in one batch. `--board esp32|esp8266` forces one type and refuses a port with a different chip; ESP8285 and other chips are always refused.

The interface is in English and Ukrainian: pick the language in the top-right corner of the window or pass `--lang en|uk`. The choice is remembered in `LightBotESPFlasher.settings.json` next to the exe (portable: nothing is installed; `%APPDATA%` is used only if the exe folder is read-only); on first start the flasher uses Ukrainian on a Ukrainian or Russian Windows and English otherwise. `flash_esp.bat` installs `pyserial`, `cryptography` and `esptool` if they are missing.

**Several boards through a USB hub (in parallel).** In the GUI: plug the boards into the hub → "Flash all USB boards" (or select rows → "Flash selected"). The "Automatically flash every new board" checkbox enables a pipeline: each plugged-in board is flashed right away. "Flash up to N boards at once" limits the load on the hub (default 8). Each board's status is shown in the "Status" column; log lines are tagged `[COMx]`.

```powershell
tools\flash_esp.bat --cli --all
tools\flash_esp.bat --cli --board esp8266 --port COM4 COM5 COM6 --max-parallel 3
```

Each board is flashed in its own process, so one failure does not stop the others; the CLI exits with `1` if at least one board failed. If an unpowered hub drops boards during writing, lower `--max-parallel` or use `--baud 230400`.

| ESP32 mode | What it does | File and offset |
| :--- | :--- | :--- |
| Clean flash (default) | `erase-flash` + write | `esp32/firmware.merged.bin` → `0x0` |
| "Keep Wi-Fi and Telegram settings" | no erase, Wi-Fi and LittleFS stay | `esp32/firmware.bin` → `0x10000` |

> **`BOOT` button:** if writing hangs at `Connecting...`, hold `BOOT` for 1–2 s and release when erasing or writing starts.

> **After a keep-settings update, check `fw_version` with the `STATUS` command.** If the board was previously updated over the air, it may boot from the second OTA partition, and writing to `0x10000` will not change the version (not verified on hardware). In that case do a clean flash.

Drivers: [CP210x](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers) · [CH340](https://www.wch-ic.com/downloads/CH341SER_EXE.html) · [CH9102](https://www.wch-ic.com/downloads/CH343SER_EXE.html). Use a USB cable **with data lines**.

### Which firmware gets flashed and how it is verified

Full flasher guide: [`tools/README.md`](tools/README.md).

- The GUI and `--cli` always take the latest stable firmware from GitHub: they resolve the SHA of the latest `main` commit, then download `version.txt`, `firmware.bin` and `firmware.bin.sig` from that exact commit, so the files are always consistent.
- The `firmware.bin.sig` signature (RSA-2048, SHA-256 over `<version>\n` + image) is checked before flashing; the public key is built into the flasher. A tampered or corrupted image is never flashed.
- The `.exe` bundles a baseline firmware used only when GitHub is unreachable. After boot the board updates itself over the air (OTA). The `.exe` is rebuilt after every firmware publish and promote.
- The flasher can store the bot address, village label and OTA channel on the board (`--server`, `--village`, `--channel`), sent over serial in the first 3 s after boot.
- The signing key is created once with `python tools/ota_keys.py setup`; the private key is kept outside the repository and in the `OTA_SIGNING_KEY` secret.

### Flashing a build before release

1. Push the branch to GitHub and wait for **Build ESP32 Firmware** (or **Build ESP8266 Firmware**).
2. Download the `esp32-firmware-bin` (or `esp8266-firmware-bin`) artifact.
3. Flash it directly with `esptool` (the flasher always prefers the signed stable build from `main`):

```powershell
python -m esptool --chip esp32 --port COM5 write_flash 0x0 light_sensor_esp32_opto.ino.merged.bin
python -m esptool --chip esp8266 --port COM4 write_flash 0x0 light_sensor_esp8266_opto.ino.bin
```

Alternatively, merge into `main` and move a test board to the beta channel (`CHANNEL beta` over serial, or `--channel beta` in the flasher): it receives the signed beta build over the air.

### 3. Arduino IDE 2.x

1. Copy `esp32/light_sensor_esp32_opto/secrets.h.example` → `secrets.h`.
2. Additional boards manager URL: `https://espressif.github.io/arduino-esp32/package_esp32_index.json`.

| Setting | Value |
| :--- | :--- |
| Core | `esp32@2.0.17` |
| Board | `DOIT ESP32 DEVKIT V1` (or `ESP32 Dev Module`) |
| Partition Scheme | `Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS)` |
| Libraries | `WiFiManager@2.0.17`, `ArduinoJson@7.3.0` |

If the `DOIT ESP32 DEVKIT V1` board menu has no Partition Scheme option, choose `ESP32 Dev Module`. Do not change the partition layout: OTA and LittleFS depend on it.

---

## First setup: captive portal

1. A new (clean) board starts the **`Light-Sensor-Setup`** access point for **10 minutes** after every power-up, until it is paired with the bot. The access point has **no password** on a new board: enter the board password in the setup form (8+ characters, optional) so later setups are protected.
   - After 10 minutes the access point closes. Unplug and plug the board again to reopen it.
   - Once the board is paired and has a password, the setup access point is protected by it. If it is forgotten, the household owner resets it in the cabinet (My home, Sensor) or the admin in the bot; the new password reaches the board on its next contact with the server.
   - To open the setup access point on a paired board: press "open setup window" in the sensor card (10 minutes), or hold the board button for 5 s. A paired board that has had no Wi-Fi for about 15 minutes (for example after a router change) opens the window once by itself, with the board password.
   - A factory reset returns the board to the open setup access point.
2. Connect from a phone; if the page does not open, go to `http://192.168.4.1`.
3. **Configure WiFi** → a **2.4 GHz** network → password.
4. Fill in the field:
   - **street (required)**, without a house number: the firmware strips a trailing house or flat number, so the admin sees only the street. The field is shown again, prefilled, every time the portal is reopened;
5. **Save**.

Without a village token the sensor requests pairing (`/api/sensor/pair`) every 90 s and receives a token once an admin approves it in `@KorotychLightbot`.

**Buttons (`BOOT` on ESP32 / `FLASH` on ESP8266, or `D4 ↔ GND` / `D6 ↔ GND`) on a running board:**

| Hold and release | Result |
| :--- | :--- |
| 5–15 s (LED blinks twice) | Opens the config portal, everything is kept |
| 15–30 s (LED blinks fast) | Factory reset: Wi-Fi, tokens, personal key, bot address, portal password |
| over 30 s | Ignored as a stuck contact |

A shorted `D4` at boot also opens the portal. Do not hold `BOOT` while applying power — that enters the bootloader. If Wi-Fi is saved but the router is unreachable at boot, the board reconnects by itself instead of opening the portal. After a factory reset the sensor reaches the bot with a new key: the admin has to press "Accept new key".

---

## Network and security

- **Heartbeat:** ESP32 reports every 90 s, ESP8266 every 10 s (keeps it inside the bot's 30 s staleness limit). An ESP8266 in bare mode (no optocoupler) reports every 2.5 s over one kept-open TLS connection, which closes before any other TLS work; its routine reports do not go to `/diag.log`. On a network error ESP32 retries after 15 s, ESP8266 after 5 s; pairing requests and `401/403/429` responses back off for 90 s.
- **TLS:** requests to Render (bot) and Telegram verify pinned root certificates (`tls_roots.h`). ESP8266 takes time from NTP, falling back to the HTTP `Date` header when NTP is blocked. OTA downloads from GitHub are not pinned; they are protected by the image signature instead.
- **Signed OTA:** each `firmware.bin` has a `firmware.bin.sig`; the board checks it with `ota_pubkey.h` before applying an update. CI refuses to publish without the `OTA_SIGNING_KEY` secret.
- **OTA threat model:** GitHub is reached without certificate pinning (`setInsecure()`), so authenticity rests only on the RSA-2048 signature over `<version>\n<firmware>`. The signature is verified over the whole image before it is activated (ESP32 before `Update.end(true)`, ESP8266 the same; a bad image is discarded). The version is part of the signed message and must be newer than the running `FW_VERSION`, so replaying an older signed image is refused. What is not covered: a man-in-the-middle can still block updates, and there is a single public key without revocation, so a leaked signing key cannot be withdrawn from boards already in the field.
- **OTA key rotation (manual procedure):** 1) create a new pair with `tools/ota_keys.py setup`; 2) publish a release signed with the OLD key whose `ota_pubkey.h` already contains the NEW public key; 3) wait until the fleet reports that release; 4) move the `OTA_SIGNING_KEY` secret to the new private key; 5) retire the old key. Accepting two public keys at once and reporting failed OTA attempts to the bot are not implemented.
- **ESP8266 portal hardening:** firmware upload, update and erase routes (`/update`, `/u`, `/erase`) are blocked in the config portal.

## Diagnostics

| Channel | Commands |
| :--- | :--- |
| HTTP (same network) | `http://<IP>/status` — summary, `http://<IP>/diag` — `<sensor_id>_diag.txt` file, `POST http://<IP>/clear` — clear logs |
| Serial `115200` | `STATUS`, `DUMP`, `CLEAR`, `REBOOT`, `SERVER <https://…\|default>`, `VILLAGE <name>`, `CHANNEL beta\|stable` |
| USB to file | `python tools/esp_log_grabber.py --port COM5` (`--live` for continuous capture) |

Logs are kept in LittleFS as `/diag.log` + `/diag.prev.log` (32 KB each on ESP32, 24 KB on ESP8266). New log lines are uploaded to the bot every 5 minutes.

| ESP32 memory norm | PASS | FAIL |
| :--- | :--- | :--- |
| `heap_now` | ≥ 100 KB | < 50 KB |
| `max_block_now` (`max_alloc`) | ≥ 60 KB | < 32 KB |
| `frag_now` | ≤ 25% | > 45% |

Between PASS and FAIL is `WARN`. These are auto-tester thresholds; they are not yet calibrated on real ESP32 hardware.

**Pull-OTA:** first check 60 s after boot, then every 6 hours, and on server request (5 min cooldown). The source is `main/<platform>/version.txt` + `firmware.bin` + `firmware.bin.sig` (or `main/<platform>/beta/` for boards on the beta channel); only a newer, correctly signed version is installed.

**ESP32 rollback:** a freshly updated image must reach the update server within 15 minutes, otherwise the board rolls back to the previous firmware; a version that keeps rolling back is skipped after 3 attempts. ESP8266 has no automatic rollback.

**Software WDT:** reboot when free heap drops below 32 000 B (ESP32) / 12 000 B (ESP8266), after 5 minutes without Wi-Fi, or after 10 minutes without a successful village report (with Wi-Fi up and a token configured).

## Update channels

CI on `main` publishes each build to `<platform>/beta/` only. Boards on `stable` get it after a manual run of **Promote beta firmware to stable**, which re-verifies the beta signature, copies the files to the stable folder and updates `docs/manifest-*.json`. Order: switch a test board to beta, wait for the update, check it, then promote.

## Auto-tester

```powershell
tools\run_test.bat
python tools/esp_auto_tester.py --board esp32 --port COM5 --cycles 5
python tools/esp_auto_tester.py --self-test
```

The tester runs 7 steps: connectivity and memory, HTTP, 220 V appearing and disappearing, glitch filter, stress test, `DUMP`. On ESP32 all shorts are `D13 ↔ GND`. To send the report to `@korotych_dev_bot`, copy `tools/tester_secrets.json.example` → `tools/tester_secrets.json`. More in the [guide](.agents/ESP32_AutoTester_Guide.md) (local only).

---

## ESP8266 (legacy)

`esp8266/` stays **active for Pull-OTA of already deployed NodeMCU sensors**. Do not delete or move `esp8266/firmware.bin`, `esp8266/firmware.bin.sig`, `esp8266/version.txt` or `esp8266/beta/`. `tools/` and `docs/` support both platforms.

| Signal | NodeMCU / D1 Mini |
| :--- | :--- |
| Optocoupler output | `D5` (`GPIO14`), active `LOW` |
| Wi-Fi portal | `D6` (`GPIO12`) or `FLASH`: release after 5 s; after 15 s — factory reset |
| LED | `D4` (`GPIO2`), active `LOW`; in bare mode steady while reports reach the server, blinking (0.5 s) when they do not |
| Supercapacitor mode (`MODE cap` or the portal checkbox) | `D5` reads the charger's 5 V through a 10 kΩ / 15 kΩ divider, `HIGH` = power is there. After 0.4 s without it the board sends "power lost" every 2 s until the charge runs out. It reports nothing until it has seen 5 V once since boot |
| No-solder test (NodeMCU v3) | `D5` ↔ `G` — 8th and 7th from the top on the right row; do not touch `3V` |

- Flashing: `tools\flash_esp.bat --cli --board esp8266 --port COM4` or the web flasher (ESP8266 tab). File `esp8266/firmware.bin` → `0x0`.
- Arduino IDE: `esp8266@3.1.2`, `NodeMCU 1.0 (ESP-12E Module)`, `4MB (FS:1MB OTA:~1019KB)`.
- Test: `python tools/esp_auto_tester.py --board esp8266`.
- Guides: `.agents/ESP8266_*` (local only).

ESP32 and ESP8266 firmware are **not interchangeable**.
