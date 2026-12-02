# PLAN: Миграция на ESP32 (Dual-Board: ESP32 + ESP8266)

## Scope Lock (общий)
- Вся генерация кода, CI-конфигов, веб-прошивальщика, Python-утилит, SVG-схемы и гайдов выполняется через `claude_bridge.py --mode edit --model sonnet`.
- Контур `esp8266/` сохраняется для Pull-OTA работающих датчиков.

## Iterations
- [x] **Итерация 1 — Прошивка ESP32 и `.gitignore`**
  - Scope Lock: `.gitignore`, `esp32/korotych_esp32_opto/korotych_esp32_opto.ino`, `esp32/korotych_esp32_opto/secrets.h.example`, `esp32/version.txt`
  - Gate: `BOM=False` (48317 байт), `0` совпадений по ESP8266-символам (`ESP8266|BearSSL|getChipId|...`), `esp32/version.txt == '2.0.0\n'`; компиляция в CI `[НЕ ПРОВЕРЕНО]`.
- [x] **Итерация 2 — CI/CD Workflows и Dual-Board Web Flasher (`docs/`)**
  - Scope Lock: `.github/workflows/build-esp32.yml`, `.github/workflows/build-esp8266.yml`, `.github/workflows/build-flasher-exe.yml`, `docs/index.html`, `docs/manifest.json`, `docs/manifest-esp32.json`, `docs/manifest-esp8266.json`
  - Gate: `json.load` успешен для `manifest-esp32.json` (`2.0.0`), `manifest-esp8266.json` (`1.0.15`), `manifest.json` (`2.0.0`); `yaml.safe_load` успешен для всех 3 workflow; прогон CI и отображение в браузере `[НЕ ПРОВЕРЕНО]`.
- [x] **Итерация 3 — Dual-Board Python-утилиты (`tools/`)**
  - Scope Lock: `tools/esp_flasher.py`, `tools/flash_esp.bat`, `tools/esp_auto_tester.py`, `tools/run_test.bat`, `tools/esp_log_grabber.py`
  - Gate: `python -m py_compile` (exit 0) и `--self-test` на `esp_flasher.py`, `esp_auto_tester.py`, `esp_log_grabber.py` -> `PASS`.
- [x] **Итерация 4 — Документация, 30-pin ESP32 SVG-схема и гайды (`README.md`, `.agents/`)**
  - Scope Lock: `README.md`, `.agents/ESP32_Wiring_Diagram.svg`, `.agents/ESP32_Wiring_Guide.html`, `.agents/ESP32_NoSolder_Dummy_Guide.html`, `.agents/ESP32_Test_Guide.md`, `.agents/ESP32_Test_Guide.html`, `.agents/ESP32_AutoTester_Guide.md`, `.agents/ESP32_AutoTester_Guide.html`, `.agents/Korotych_ESP32_Flasher_Kit/Инструкция_прошивки_ESP32.html`, `.agents/HANDOFF.md`
  - Gate: `xml.etree.ElementTree.parse` -> `{http://www.w3.org/2000/svg}svg`; все 6 HTML в UTF-8 непустые и содержат `D13`; утилиты синхронизированы в `.agents/Korotych_ESP32_Flasher_Kit/`; отрисовка и ссылки в браузере `[НЕ ПРОВЕРЕНО]`.

## Verification Gate (финальный)
- `git status --short` и `git diff --stat` в рамках Scope Lock.
- Все `--self-test` и синтаксические/XML/JSON проверки пройдены после финальной правки.
- Сборка `.ino` в CI (`esp32:esp32:esp32`) и физическая прошивка по `COM5` — не выполняются локально без `arduino-cli`/согласия пользователя (отмечаются как `[НЕ ПРОВЕРЕНО]`).

## Handoff
### Current State (2026-12-02)
- Repos: `C:\Antigravity_project\ESP_bot_lightning` (firmware/tools) and `C:\Antigravity_project\korotych-power-bot` (bot server, Render free, SQLite ephemeral, backup via Telegram).
- Merged to ESP `main`: PR #6 (unbrand Korotych → "Light Sensor", AP `Light-Sensor-Setup`, sketch dirs `light_sensor_esp32_opto` / `light_sensor_esp8266_opto`, required street field + house-number stripping, flasher board detection, portable settings), PR #7 (flasher rejects ESP8285). Beta: ESP32 2.0.8, ESP8266 1.0.28. Stable not promoted yet.
- In progress (committed locally, NOT pushed, NOT compiled): branch `feature/ota-auto-promote` in BOTH repos.
  - ESP `07f8b6d`: meter payload adds `board`, `ota_channel`, `uptime_sec` (esp_timer_get_time / micros64), `reset_reason` (`g_bootResetReason`); `static char payload[512]`; `#include <esp_timer.h>`; `promote-firmware.yml` input `expected_version` (fails if beta/version.txt differs); FW ESP32 2.0.9, ESP8266 1.0.29.
  - Bot `4003155`: `app/ota_promote.py` (OtaPromoter, build_promoter, dispatch_promote_sync, handle_promote_decision), hook `_note_ota_promote` in `app/webhook.py::_handle_meter` after `journal.note_sensor_report`, `rt.ota_promoter` built in `app/handlers.py` after `app.bot_data["rt"] = rt`, `AppRuntime.ota_promoter` in `app/services.py`, tests `tests/test_ota_promote.py`.
### Modified Files (feature/ota-auto-promote)
- ESP: `esp32/light_sensor_esp32_opto/light_sensor_esp32_opto.ino`, `esp8266/light_sensor_esp8266_opto/light_sensor_esp8266_opto.ino`, `.github/workflows/promote-firmware.yml`.
- Bot: `app/ota_promote.py` (new), `app/config.py`, `app/handlers.py`, `app/services.py`, `app/webhook.py`, `render.yaml`, `tests/test_ota_promote.py` (new).
### Env & Schema
- Env: `GITHUB_PROMOTE_TOKEN` (fine-grained PAT, repo ESP_bot_lightning, Actions RW; absent → feature off), `OTA_PROMOTE_ENABLED`=true, `OTA_PROMOTE_REPO`=ancenter912-oss/ESP_bot_lightning, `OTA_PROMOTE_MIN_SENSORS`=1, `OTA_PROMOTE_SOAK_HOURS`=48, `OTA_PROMOTE_MAX_GAP_SEC`=300, `OTA_PROMOTE_RETRY_SEC`=3600. Versions TTL reuses `ESP_OTA_CHECK_TTL_SEC`.
- SQLite: no new tables; JSON in `bot_state` key `ota_promote_state` = {board: {version, sensors{sid:{start,last_seen,label,uptime}}, failed, promoted_at, retry_at}}. Lost on Render redeploy (soak restarts).
- No new deps.
### Key Decisions & Dead Ends
- Rule (user choice): ≥1 sensor on current beta (beta > stable), online 48 h, no gap > 300 s → dispatch `promote-firmware.yml` with `{board, expected_version}`; notify admins via `safe_send_message`.
- Crash reasons block the version: ESP32 `Exception/Panic|Interrupt WDT|Task WDT|Other WDT`; ESP8266 `Exception|Hardware Watchdog|Software Watchdog`. Power On/Brownout/Software Restart are not crashes. Crash ignored once `promoted_at` set.
- Tracking continues during pending/retry (bug fixed: early return lost last_seen → soak reset).
- Bot baseline: 2 tests fail on clean `main` too (`test_runtime_backup_restores_gav_and_announces_missed_schedule_change`, `test_kooz_drives_gav_and_broadcasts_once`) — not ours.
- External names kept: `korotych-power-bot.onrender.com`, `@KorotychLightbot`, `@korotych_dev_bot`, `~/.korotych-ota`.
- Known gap: bot `esp_ota_version_url` checks only esp8266 stable (pre-existing).
- No local arduino-cli/g++: firmware compiles only in CI (push to `feature/**`).
### Exact Next Step
- DONE: ESP PR #8 pushed, CI compile ESP32/ESP8266 4/4 pass. Bot PR #12 pushed, pytest 11/11; soak default changed to 24 h (`app/config.py`, `render.yaml`).
- MERGED 2026-12-02: ESP PR #8 (`ffa2949`, CI published beta ESP32 2.0.9 / ESP8266 1.0.29; stable still 2.0.5 / 1.0.27), bot PR #12 (`31f7461`). User set `GITHUB_PROMOTE_TOKEN` + `OTA_PROMOTE_SOAK_HOURS=24` on Render. `/health` = 200, deployed commit NOT VERIFIED.
1. Keep one test board per type on `--channel beta`; after ~24 h check admin notification + `promote-firmware.yml` run in Actions. Test guide: `.agents/OTA_AutoPromote_Test_Guide.html`.
- Branch `feature/flasher-auto-board`: `tools/esp_flasher.py` `--board auto` (default; GUI "Auto" radio): per-port `resolve_board` inside the worker process, `prepare_firmware`/`fetch_firmware_set` download both boards' firmware (one board unavailable → only its ports fail with `no_board_firmware`). Self-test PASS; real `resolve_board('COM4')` → esp8266; GUI checked by screenshot. NOT VERIFIED: real flash in auto mode, EXE build. Gotcha: `detect_board(log_cb=None)` recurses (`_emit` prints into the esptool capture stream) — always pass a log_cb.
- Scope Lock: files listed in Modified Files only. NOT VERIFIED: firmware compile, real GitHub dispatch, end-to-end on hardware.

## Audit fixes (feature/audit-fixes)

- [x] E1 CI, commit 9af8be4. Verified: YAML parses (PyYAML safe_load, 4 files); SHAs from git ls-remote; versions from pip index. NOT VERIFIED: real workflow runs on GitHub. Owner: create environment `ota-signing` (Settings > Environments), add required reviewers; builds on feature branches will also wait for approval. ESP8266 PORTAL_PASSWORD check skipped (sketch does not use it at build time).
- [x] E2 Flasher, commit 69a0ac9. Verified: py_compile, `--self-test` PASS, manual downgrade-refusal check offline. NOT VERIFIED: real flashing, flash_esp.bat run, EXE build.
- [x] E3 Web flasher, commit fb46bb8. esp-web-tools 10.5.2 + SRI on entry module only (its dynamic imports are not covered by SRI). Manifests unchanged: they point to stable (esp32 2.0.5, esp8266 1.0.27) on mutable `main` raw URLs and are rewritten by promote-firmware.yml. NOT VERIFIED: browser load of the page with SRI.
- E1 follow-up d5d7731: `environment: ota-signing` removed from signing jobs (user: no environment for now, may return later). SHA/pip pins kept.
- [ ] Double-check fixes (uncommitted): `SecurityStopError(RuntimeError)` for `sig_hard_stop`/`local_downgrade`, re-raised by `fetch_firmware_set` (auto mode); `--self-test` covers GitHub bad signature with valid local copy, local downgrade vs remote 9.9.9, auto-mode re-raise; `flash_esp.bat` checks `serial.__version__ == '3.5'`; esp-web-tools 10.5.2 vendored to `docs/vendor/esp-web-tools-10.5.2/` (24 js + LICENSE, Apache-2.0, ~609 KB, no runtime CDN URLs), `docs/index.html` loads it same-origin, SRI/unpkg removed. Verified: py_compile, `--self-test` PASS. NOT VERIFIED: browser load on GitHub Pages, `flash_esp.bat` run.
