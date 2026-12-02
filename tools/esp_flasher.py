from __future__ import annotations

import argparse
import functools
import io
import json
import multiprocessing
import os
import queue
import re
import string
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Callable, Optional

import esptool
import serial
from serial.tools import list_ports

DEFAULT_BOARD = "esp32"
AUTO_BOARD = "auto"
REPO_RAW_ROOT = "https://raw.githubusercontent.com/ancenter912-oss/ESP_bot_lightning/main"
REPO_COMMIT_API = "https://api.github.com/repos/ancenter912-oss/ESP_bot_lightning/commits/main"
BOARD_PROFILES = {
    "esp32": {
        "name": "ESP32 (DOIT DevKit V1 / WROOM-32)",
        "chip": "esp32",
        "raw_base": f"{REPO_RAW_ROOT}/esp32",
        "local_dir": "esp32",
        "clean_bin_name": "firmware.merged.bin",
        "keep_bin_name": "firmware.bin",
        "clean_offset": "0x0",
        "keep_offset": "0x10000",
    },
    "esp8266": {
        "name": "ESP8266 (NodeMCU v3 / D1 Mini)",
        "chip": "esp8266",
        "raw_base": f"{REPO_RAW_ROOT}/esp8266",
        "local_dir": "esp8266",
        "clean_bin_name": "firmware.bin",
        "keep_bin_name": "firmware.bin",
        "clean_offset": "0x0",
        "keep_offset": "0x0",
    },
}
LANGS = {"en": "English", "uk": "Українська"}
DEFAULT_LANG = "en"
LANG = DEFAULT_LANG
SETTINGS_DIR_NAME = "LightBotESPFlasher"
DETECT_BAUD = 115200
UNSUPPORTED_CHIP_PREFIXES = ("ESP8285",)
STRINGS: dict[str, dict[str, str]] = {
    "en": {
        "board_label_auto": "Auto (detect board)",
        "board_label_esp32": "ESP32",
        "board_hint_auto": "Detects ESP32 or ESP8266 on each port and writes the matching firmware. Mixed boards in one batch are fine.",
        "board_name_auto": "Auto-detect (ESP32 / ESP8266)",
        "board_firmware_missing": "{board} firmware is unavailable, {board} boards will be skipped: {error}",
        "no_board_firmware": "{port}: {board} firmware is unavailable; nothing was written.",
        "board_label_esp8266": "ESP8266 (NodeMCU / D1 Mini)",
        "board_hint_esp32": "30-pin DOIT DevKit V1 / ESP-WROOM-32. If flashing does not start, hold the BOOT button.",
        "board_hint_esp8266": "LoLin NodeMCU v3 / Wemos D1 Mini.",
        "detecting": "Checking which board is on {port}...",
        "detected": "{port}: found {board} ({chip})",
        "board_mismatch": "{port}: the connected board is {found}, but {selected} is selected. Switch the board choice and try again; nothing was written.",
        "board_unsupported": "{port}: chip {chip} is not supported (only ESP32 and ESP8266); nothing was written.",
        "board_unknown": "{port}: could not tell which board is connected; nothing was written.",
        "esp32_boot_hint": "ESP32 tip: hold the BOOT button on the board, press Flash and release BOOT once erasing/writing starts.",
        "fw_too_small": "Firmware file is too small ({size} bytes, at least {min_size} required)",
        "part_bootloader": "bootloader",
        "part_app": "application",
        "bad_merged": "Invalid ESP32 merged image: the {part} header at 0x{offset:X} is 0x{value:02X}, expected 0xE9 (firmware.merged.bin is required)",
        "bad_header": "Invalid {board} header (0x{value:02X}, expected 0xE9, firmware.bin is required)",
        "no_cryptography": "The cryptography module is not installed: the firmware signature cannot be checked",
        "no_pubkey": "The flasher has no built-in firmware signing public key",
        "bad_signature": "Firmware signature mismatch: the file is corrupted or tampered with",
        "no_sig_file": "missing signature file {name}",
        "merged_unsigned_app": "the ESP32 merged image does not contain the signed application",
        "check_version": "Checking the latest {board} version on GitHub...",
        "downloading": "Downloading {name} v{ver}...",
        "downloaded": "Firmware v{ver} downloaded from GitHub, signature verified ({size} bytes).",
        "github_updating": "Files on GitHub are still updating ({error}). Retrying in 3 s...",
        "github_failed": "Could not download from GitHub ({error}). Trying the bundled copy...",
        "using_bundled": "Using bundled firmware v{ver} ({size} bytes). It may be older than the version on GitHub; the board updates itself over the air after boot.",
        "no_firmware": "Could not download the firmware from GitHub, and the bundled copy {path} was not found.",
        "sig_hard_stop": "STOP: firmware signature check failed ({error}). Flashing is cancelled; the bundled copy is NOT used after a signature failure. Do not flash this firmware: download the flasher again from the official source.",
        "local_downgrade": "STOP: the bundled firmware v{local} is older than the current version v{remote} on GitHub. Downgrade is refused. Check your internet connection and try again, or download a newer flasher.",
        "esptool_exit": "esptool exited with code {code}",
        "no_port": "No COM port selected",
        "file_missing": "Firmware file not found: {path}",
        "erasing": "Erasing board flash on {port} (erase-flash)...",
        "writing": "Writing firmware to {port} ({offset}, baud={baud})...",
        "wait_reboot": "Waiting for the board to reboot (2.5 s)...",
        "status_skipped": "STATUS check skipped ({error}).",
        "bad_server": "Bot address: use the form https://service-name.onrender.com without a path",
        "bad_village": "Village name is too long (up to 47 bytes, about 23 Cyrillic letters)",
        "setup_ok": "Setting accepted: {cmd}",
        "setup_failed": "The board did not confirm the setting \"{cmd}\". Firmware 1.0.25 (ESP8266) or 2.0.7 (ESP32) or newer is required.",
        "start_failed": "Could not start flashing: {error}",
        "job_crashed": "The flashing process crashed (code {code})",
        "version_checking": "Latest firmware: checking GitHub...",
        "version_checking_board": "Latest {board} firmware: checking GitHub...",
        "version_remote": "Latest {board} firmware on GitHub: v{ver}",
        "version_offline": "Offline mode: local {board} firmware v{ver}",
        "version_unreachable": "GitHub is unreachable for {board} (check the internet before flashing)",
        "ports_searching": "Looking for board USB ports...",
        "idle_banner": "Connect one or more {board} boards through a USB hub and press \"Flash all USB boards\".",
        "guide_button": "Step-by-step guide",
        "language": "Language",
        "platform": "Platform",
        "ports_box": "Boards (USB): select some or flash all",
        "col_port": "Port",
        "col_device": "Device",
        "col_status": "Status",
        "refresh": "Refresh",
        "mode_box": "Flashing mode",
        "keep_config": "Keep Wi-Fi and Telegram settings (do not erase flash)",
        "auto_flash": "Automatically flash every newly connected board (pipeline)",
        "server_caption": "Bot address (empty = shared bot)",
        "village_caption": "Village (board label, optional)",
        "beta": "Test board: receive updates from the beta channel",
        "parallel_prefix": "Flash up to",
        "parallel_suffix": "boards at once",
        "flash_all": "Flash all USB boards",
        "flash_selected": "Flash selected",
        "erase_selected": "Erase selected boards (wipe flash)",
        "erase_none_selected": "Select the boards to erase in the list first.",
        "erase_confirm_title": "Erase boards",
        "erase_confirm": "Fully erase {count} board(s): {ports}?\n\nFirmware, Wi-Fi, Telegram settings and the sensor key will be deleted. The board will not work until it is flashed again.",
        "erase_banner": "Erasing {count} board(s): {ports}. Do not unplug USB.",
        "erase_start_log": "=== Erasing flash on {ports} ===",
        "erase_done_banner": "Erased {count} board(s): the flash is empty. Flash the firmware to use them again.{busy}",
        "cli_ok_erased": "[OK] {port}: flash erased",
        "log_box": "Flashing log",
        "guide_title": "Step-by-step flashing guide",
        "disconnected": "(disconnected)",
        "ports_found": "USB boards found: {count} ({ports})",
        "ports_other": "COM ports present, but none looks like CH340/CP2102/CH9102",
        "ports_none": "Connect {board} boards over USB (CH340/CP2102/CH9102 driver)...",
        "no_free_ports": "No free COM ports found. Connect the {board} over USB and try again.",
        "status_queued": "Queued",
        "status_flashing": "Flashing...",
        "status_error": "Error: {error}",
        "flashing_banner": "Flashing {board} on {count} board(s): {ports}. Do not unplug USB.",
        "batch_start_log": "=== Flashing {name} on {ports} (erase_all={erase}, up to {limit} in parallel) ===",
        "log_started": "started",
        "log_success": "=== SUCCESS ===",
        "log_error": "=== ERROR: {error} ===",
        "unknown_error": "unknown error",
        "still_flashing": " Still flashing: {ports}.",
        "done_keep": "Wi-Fi settings kept.",
        "done_clean": "Connect a phone to the \"Light-Sensor-Setup\" Wi-Fi and approve the sensors in the bot.",
        "done_banner": "DONE! v{ver} ({src}) flashed to {count} board(s): {tail}{busy}",
        "partial_banner": "Succeeded: {ok}, failed: {bad} ({ports}). See the log for details.{busy}",
        "summary_log": "=== Total: OK {ok}/{total} ===",
        "lang_busy": "Wait until flashing finishes before switching the language.",
        "cli_platform": "[INFO] Platform: {name}",
        "cli_no_ports": "[ERROR] No COM ports found. Connect the {board} board over USB.",
        "cli_no_usb": "[ERROR] No USB boards (CH340/CP2102/CH9102) found.",
        "cli_found": "[INFO] USB boards found: {count} ({ports})",
        "cli_selected": "[INFO] Selected port: {port} ({desc})",
        "cli_summary": "=== Summary (v{ver}, {src}) ===",
        "no_result": "no result",
        "cli_ok_responded": "[OK] {port}: board answered fw={fw} id={sensor_id}",
        "cli_ok_flashed": "[OK] {port}: flashed (a new board opens the Light-Sensor-Setup Wi-Fi)",
        "cli_total": "[INFO] Succeeded {ok}/{total}",
    },
    "uk": {
        "board_label_auto": "Авто (визначити плату)",
        "board_label_esp32": "ESP32",
        "board_hint_auto": "Визначає ESP32 чи ESP8266 на кожному порту і записує відповідну прошивку. Різні плати в одній партії — без проблем.",
        "board_name_auto": "Автовизначення (ESP32 / ESP8266)",
        "board_firmware_missing": "Прошивка {board} недоступна, плати {board} буде пропущено: {error}",
        "no_board_firmware": "{port}: прошивка {board} недоступна; нічого не записано.",
        "board_label_esp8266": "ESP8266 (NodeMCU / D1 Mini)",
        "board_hint_esp32": "30-pin DOIT DevKit V1 / ESP-WROOM-32. Якщо прошивка не стартує, утримуйте кнопку BOOT.",
        "board_hint_esp8266": "LoLin NodeMCU v3 / Wemos D1 Mini.",
        "detecting": "Перевіряю, яка плата на {port}...",
        "detected": "{port}: знайдено {board} ({chip})",
        "board_mismatch": "{port}: підключена плата {found}, а вибрано {selected}. Змініть вибір плати і спробуйте ще раз; нічого не записано.",
        "board_unsupported": "{port}: чип {chip} не підтримується (лише ESP32 і ESP8266); нічого не записано.",
        "board_unknown": "{port}: не вдалося визначити, яка плата підключена; нічого не записано.",
        "esp32_boot_hint": "Підказка для ESP32: затисніть кнопку BOOT на платі, натисніть «Прошити» і відпустіть BOOT після початку стирання/запису.",
        "fw_too_small": "Файл прошивки замалий ({size} байт, потрібно щонайменше {min_size})",
        "part_bootloader": "завантажувача",
        "part_app": "застосунку",
        "bad_merged": "Некоректний об'єднаний образ ESP32: заголовок {part} за адресою 0x{offset:X} дорівнює 0x{value:02X}, очікується 0xE9 (потрібен файл firmware.merged.bin)",
        "bad_header": "Некоректний заголовок {board} (0x{value:02X}, очікується 0xE9, потрібен файл firmware.bin)",
        "no_cryptography": "Не встановлено модуль cryptography: перевірити підпис прошивки неможливо",
        "no_pubkey": "У прошивальник не вбудовано публічний ключ підпису прошивок",
        "bad_signature": "Підпис прошивки не збігся: файл пошкоджено або підроблено",
        "no_sig_file": "немає файлу підпису {name}",
        "merged_unsigned_app": "об'єднаний образ ESP32 не містить підписаного застосунку",
        "check_version": "Перевірка актуальної версії {board} на GitHub...",
        "downloading": "Завантаження {name} v{ver}...",
        "downloaded": "Прошивку v{ver} завантажено з GitHub, підпис перевірено ({size} байт).",
        "github_updating": "Файли на GitHub ще оновлюються ({error}). Повтор через 3 с...",
        "github_failed": "Не вдалося завантажити з GitHub ({error}). Пробуємо вбудовану копію...",
        "using_bundled": "Використовується вбудована прошивка v{ver} ({size} байт). Вона може бути старішою за версію на GitHub; після запуску плата сама оновиться по повітрю.",
        "no_firmware": "Не вдалося завантажити прошивку з GitHub, а вбудовану копію {path} не знайдено.",
        "sig_hard_stop": "СТОП: перевірка підпису прошивки не пройшла ({error}). Прошивку скасовано; вбудовану копію після збою підпису НЕ використовуємо. Не прошивайте цей файл: завантажте прошивальник знову з офіційного джерела.",
        "local_downgrade": "СТОП: вбудована прошивка v{local} старіша за актуальну v{remote} на GitHub. Пониження версії заборонено. Перевірте інтернет і повторіть спробу або завантажте новіший прошивальник.",
        "esptool_exit": "esptool завершився з кодом {code}",
        "no_port": "Не вибрано COM-порт",
        "file_missing": "Файл прошивки не знайдено: {path}",
        "erasing": "Очищення пам'яті плати на {port} (erase-flash)...",
        "writing": "Запис прошивки на {port} ({offset}, baud={baud})...",
        "wait_reboot": "Очікування перезавантаження плати (2,5 с)...",
        "status_skipped": "Перевірку STATUS пропущено ({error}).",
        "bad_server": "Адреса бота: потрібен вигляд https://назва-сервісу.onrender.com без шляху",
        "bad_village": "Назва селища задовга (до 47 байт, приблизно 23 літери кирилицею)",
        "setup_ok": "Налаштування прийнято: {cmd}",
        "setup_failed": "Плата не підтвердила налаштування «{cmd}». Потрібна прошивка 1.0.25 (ESP8266) або 2.0.7 (ESP32) чи новіша.",
        "start_failed": "Не вдалося запустити прошивку: {error}",
        "job_crashed": "Процес прошивки аварійно завершився (код {code})",
        "version_checking": "Актуальна прошивка: перевірка GitHub...",
        "version_checking_board": "Актуальна прошивка {board}: перевірка GitHub...",
        "version_remote": "Актуальна прошивка {board} на GitHub: v{ver}",
        "version_offline": "Офлайн-режим: локальна прошивка {board} v{ver}",
        "version_unreachable": "GitHub недоступний для {board} (перевірте інтернет перед прошивкою)",
        "ports_searching": "Пошук USB-портів плат...",
        "idle_banner": "Підключіть одну або кілька плат {board} через USB-хаб і натисніть «Прошити всі USB-плати».",
        "guide_button": "Покрокова інструкція",
        "language": "Мова",
        "platform": "Платформа",
        "ports_box": "Плати (USB): виділіть потрібні або прошийте всі",
        "col_port": "Порт",
        "col_device": "Пристрій",
        "col_status": "Статус",
        "refresh": "Оновити",
        "mode_box": "Режим прошивки",
        "keep_config": "Зберегти налаштування Wi-Fi і Telegram (не стирати пам'ять)",
        "auto_flash": "Автоматично прошивати кожну нову підключену плату (конвеєр)",
        "server_caption": "Адреса бота (порожньо = спільний бот)",
        "village_caption": "Селище (мітка плати, за бажанням)",
        "beta": "Тестова плата: отримувати оновлення з каналу beta",
        "parallel_prefix": "Одночасно прошивати до",
        "parallel_suffix": "плат",
        "flash_all": "Прошити всі USB-плати",
        "flash_selected": "Прошити виділені",
        "erase_selected": "Обнулити виділені плати (стерти пам'ять)",
        "erase_none_selected": "Спочатку виділіть у списку плати, які треба стерти.",
        "erase_confirm_title": "Обнулення плат",
        "erase_confirm": "Повністю стерти {count} плат(и): {ports}?\n\nПрошивку, Wi-Fi, налаштування Telegram і ключ датчика буде видалено. Плата не працюватиме, доки її не прошити знову.",
        "erase_banner": "Стирання {count} плат(и): {ports}. Не від'єднуйте USB.",
        "erase_start_log": "=== Стирання пам'яті на {ports} ===",
        "erase_done_banner": "Стерто {count} плат(и): пам'ять порожня. Прошийте плату знову, щоб нею користуватися.{busy}",
        "cli_ok_erased": "[OK] {port}: пам'ять стерто",
        "log_box": "Журнал прошивки",
        "guide_title": "Покрокова інструкція з прошивки",
        "disconnected": "(від'єднано)",
        "ports_found": "Знайдено USB-плат: {count} ({ports})",
        "ports_other": "Є COM-порти, але жоден не схожий на CH340/CP2102/CH9102",
        "ports_none": "Підключіть плати {board} по USB (драйвер CH340/CP2102/CH9102)...",
        "no_free_ports": "Вільних COM-портів не знайдено. Підключіть {board} по USB і спробуйте знову.",
        "status_queued": "У черзі",
        "status_flashing": "Прошивка...",
        "status_error": "Помилка: {error}",
        "flashing_banner": "Триває прошивка {board} на {count} плат(і/ах): {ports}. Не від'єднуйте USB.",
        "batch_start_log": "=== Старт прошивки {name} на {ports} (erase_all={erase}, паралельно до {limit}) ===",
        "log_started": "старт",
        "log_success": "=== УСПІШНО ===",
        "log_error": "=== ПОМИЛКА: {error} ===",
        "unknown_error": "невідома помилка",
        "still_flashing": " Ще прошиваються: {ports}.",
        "done_keep": "налаштування Wi-Fi збережено.",
        "done_clean": "Підключіться з телефона до Wi-Fi «Light-Sensor-Setup» і схваліть датчики в боті.",
        "done_banner": "ГОТОВО! v{ver} ({src}) прошито на {count} плат(и): {tail}{busy}",
        "partial_banner": "Успішно: {ok}, помилки: {bad} ({ports}). Подробиці в журналі.{busy}",
        "summary_log": "=== Підсумок: OK {ok}/{total} ===",
        "lang_busy": "Дочекайтеся завершення прошивки, щоб змінити мову.",
        "cli_platform": "[INFO] Платформа: {name}",
        "cli_no_ports": "[ERROR] COM-порти не знайдено. Підключіть плату {board} по USB.",
        "cli_no_usb": "[ERROR] USB-плати (CH340/CP2102/CH9102) не знайдено.",
        "cli_found": "[INFO] Знайдено USB-плат: {count} ({ports})",
        "cli_selected": "[INFO] Вибрано порт: {port} ({desc})",
        "cli_summary": "=== Підсумок (v{ver}, {src}) ===",
        "no_result": "немає результату",
        "cli_ok_responded": "[OK] {port}: плата відповіла fw={fw} id={sensor_id}",
        "cli_ok_flashed": "[OK] {port}: прошито (нова плата відкриє Wi-Fi Light-Sensor-Setup)",
        "cli_total": "[INFO] Успішно {ok}/{total}",
    },
}
FLASH_GUIDE_STEPS: dict[str, tuple[tuple[str, str], ...]] = {
    "en": (
        ("Prepare the cable and the computer",
         "Use a USB cable that carries data (not charge-only). If the board does not show up as a COM port, install the CH340 or CP210x driver. Close the serial monitor, Arduino IDE and other programs that hold the COM port."),
        ("Choose the board",
         "ESP8266: LoLin NodeMCU v3 or Wemos D1 Mini. ESP32: DOIT DevKit V1 (30 pin). The platform is selected with the buttons at the top of the window."),
        ("Choose the flashing mode",
         "A new or unknown board: leave \"Keep settings\" unchecked, the flash will be erased. A board already working on your network: check \"Keep Wi-Fi and Telegram settings\" so Wi-Fi and the sensor's personal key stay."),
        ("Connect the board and press Flash",
         "The board appears in the port list. Press \"Flash all USB boards\" or select one and press \"Flash selected\". ESP32: if it is stuck at Connecting, hold the BOOT button and release it once writing starts."),
        ("Wait until it finishes",
         "Do not unplug the cable until the status shows done and the firmware version appears in the log. It usually takes less than a minute."),
        ("First run: board Wi-Fi",
         "A new board opens the Light-Sensor-Setup access point. Connect to it from a phone (ESP8266 initial password: adminadmin), set your own setup password, choose your home Wi-Fi, enter its password and a location name (for example, a street). Leave the token fields empty: an empty field means \"keep\", a \"-\" clears the value."),
        ("Connecting to the bot",
         "The sensor requests a connection to the shared bot by itself. The admin receives \"New sensor requests connection\" and has to press \"Approve\"."),
        ("If the sensor does not come online",
         "After a clean flash the sensor has a new personal key. If the bot does not accept it, open Admin, Sensors in the bot and press the 🔑 button next to that sensor (reset personal key), then reboot the board."),
        ("Check that it works",
         "In the bot: Admin, Sensors. The sensor must be online. No-solder check: on ESP8266 short D5 and G, on ESP32 short D13 and GND; the bot shows \"power on\"."),
        ("Over-the-air updates from now on",
         "New versions install themselves (OTA), the firmware is signed. A cable is needed only if auto-update fails or the board was reset."),
    ),
    "uk": (
        ("Підготуйте кабель і комп'ютер",
         "Потрібен USB-кабель, який передає дані (не лише заряджання). Якщо плата не видна як COM-порт, встановіть драйвер CH340 або CP210x. Закрийте монітор порту, Arduino IDE та інші програми, які тримають COM-порт."),
        ("Виберіть плату",
         "ESP8266: LoLin NodeMCU v3 або Wemos D1 Mini. ESP32: DOIT DevKit V1 (30 pin). Платформа вибирається кнопками вгорі вікна."),
        ("Виберіть режим прошивки",
         "Нова або «чужа» плата: залиште галочку «Зберегти налаштування» вимкненою, пам'ять буде очищено. Плата вже працює в мережі: увімкніть «Зберегти налаштування Wi-Fi і Telegram», тоді Wi-Fi і особистий ключ датчика залишаться."),
        ("Підключіть плату і натисніть «Прошити»",
         "Плата з'явиться у списку портів. Натисніть «Прошити всі USB-плати» або виділіть потрібну і натисніть «Прошити виділені». ESP32: якщо зависло на Connecting, затисніть кнопку BOOT і відпустіть після початку запису."),
        ("Дочекайтеся завершення",
         "Не від'єднуйте кабель, поки статус не стане «готово» і в журналі не з'явиться версія прошивки. Зазвичай це менше хвилини."),
        ("Перший запуск: Wi-Fi плати",
         "Нова плата відкриє точку доступу Light-Sensor-Setup. Підключіться до неї з телефона (перший пароль ESP8266: adminadmin), задайте свій пароль налаштування, виберіть домашній Wi-Fi, введіть пароль і назву точки (наприклад, вулицю). Поля токенів залиште порожніми: порожнє поле означає «не змінювати», символ «-» видаляє значення."),
        ("Підключення до бота",
         "Датчик сам запросить підключення до спільного бота. Адміністратор отримає повідомлення «Новий датчик просить підключення» і має натиснути «Схвалити»."),
        ("Якщо датчик не з'явився онлайн",
         "Після чистої прошивки у датчика новий особистий ключ. Якщо бот його не приймає, у боті відкрийте Адмінка, Датчики і натисніть кнопку 🔑 біля цього датчика (скидання особистого ключа), потім перезавантажте плату."),
        ("Перевірте роботу",
         "У боті: Адмінка, Датчики. Датчик має бути онлайн. Перевірка без паяння: на ESP8266 замкніть D5 і G, на ESP32 замкніть D13 і GND, у боті з'явиться «світло є»."),
        ("Далі оновлення по повітрю",
         "Нові версії встановлюються самі (OTA), прошивка підписана. Кабель потрібен лише якщо автооновлення не проходить або плату скинуто."),
    ),
}


def tr(key: str, **kwargs) -> str:
    text = STRINGS.get(LANG, STRINGS[DEFAULT_LANG]).get(key) or STRINGS[DEFAULT_LANG][key]
    return text.format(**kwargs) if kwargs else text


def set_lang(lang: str) -> None:
    global LANG
    LANG = lang if lang in LANGS else DEFAULT_LANG


def detect_system_lang() -> str:
    if sys.platform == "win32":
        try:
            import ctypes

            primary = ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF
            if primary in (0x22, 0x19):
                return "uk"
        except Exception:
            pass
    try:
        import locale

        name = (locale.getlocale()[0] or "").lower()
    except Exception:
        name = ""
    if name.startswith(("uk", "ru", "ukrainian", "russian")):
        return "uk"
    return DEFAULT_LANG


def _portable_settings_path() -> Optional[Path]:
    if not getattr(sys, "frozen", False):
        return None
    return Path(sys.executable).resolve().parent / f"{SETTINGS_DIR_NAME}.settings.json"


def _appdata_settings_path() -> Path:
    base = os.environ.get("APPDATA") or str(Path.home())
    return Path(base) / SETTINGS_DIR_NAME / "settings.json"


def _settings_path() -> Path:
    portable = _portable_settings_path()
    if portable is not None and (portable.is_file() or os.access(portable.parent, os.W_OK)):
        return portable
    return _appdata_settings_path()


def load_saved_lang() -> str:
    try:
        lang = json.loads(_settings_path().read_text(encoding="utf-8")).get("lang", "")
    except Exception:
        return ""
    return lang if lang in LANGS else ""


def save_lang(lang: str) -> None:
    try:
        path = _settings_path()
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps({"lang": lang}), encoding="utf-8")
    except Exception:
        pass


def board_ui_label(board: str) -> str:
    return tr(f"board_label_{board}")


def board_ui_hint(board: str) -> str:
    return tr(f"board_hint_{board}")


def board_short(board: str) -> str:
    return " / ".join(b.upper() for b in BOARD_PROFILES) if board == AUTO_BOARD else board.upper()


def board_name(board: str) -> str:
    return tr("board_name_auto") if board == AUTO_BOARD else BOARD_PROFILES[board]["name"]


USB_UART_HINTS = (
    "ch340",
    "ch341",
    "ch9102",
    "cp210",
    "esp32",
    "ftdi",
    "usb-serial",
    "usb serial",
    "silicon labs",
    "wch",
    "uart",
    "prolific",
)
KNOWN_USB_VIDS = (0x1A86, 0x10C4, 0x0403, 0x067B, 0x303A)
MIN_FIRMWARE_BYTES = 100_000
ESP_IMAGE_MAGIC = 0xE9
ESP32_BOOTLOADER_OFFSET = 0x1000
ESP32_APP_OFFSET = 0x10000
DEFAULT_MAX_PARALLEL = 8
# OTA-PUBKEY-BEGIN
OTA_PUBLIC_KEY_PEM = """-----BEGIN PUBLIC KEY-----
MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAsVPGVQGn+rNswCnP18Q7
qr69EFU5rGs0dmusfoHFjL27wvo81SB7mQuD/osn2tezhexRl8Qz8DmYlAQIn+tg
Wh8zy5RP4sWBbBR+pob8scVsDJzqwTf9OnNDOMUFtjmfe/rv3mPIXzzH0Jy9A1Mw
LJSu5EEw/+jeHocGpSf02gp5yP8evncYrpCCsQf3KXLt9JABMzHXNobE3Fkf1mop
pGDMaPy0as1SoFVIMdIdh0WvXv27TWCQdmcVmbJfg0EY46UMWPnfSiYJU/qc2v35
kpteDHB2jz6D7wvR1i9HMlnHQ/loWFlcgxgLKCwVh85k10P5lrLBZwGymD1D/HxP
ZQIDAQAB
-----END PUBLIC KEY-----"""
# OTA-PUBKEY-END
ALLOW_UNSIGNED = False
SIGNATURE_NAME = "firmware.bin.sig"
APP_BIN_NAME = "firmware.bin"
JOB_EXIT_GRACE_SEC = 1.0


def guide_text() -> str:
    steps = FLASH_GUIDE_STEPS.get(LANG, FLASH_GUIDE_STEPS[DEFAULT_LANG])
    return "\n".join(f"{i}. {title}\n   {body}" for i, (title, body) in enumerate(steps, 1))


def _emit(log_cb: Optional[Callable[[str], None]], msg: str) -> None:
    if log_cb is not None:
        log_cb(msg)
    elif sys.stdout is not None:
        try:
            print(msg, flush=True)
        except UnicodeEncodeError:
            print(msg.encode("ascii", "replace").decode("ascii"), flush=True)


def firmware_bin_name(board: str, keep_config: bool) -> str:
    return BOARD_PROFILES[board]["keep_bin_name" if keep_config else "clean_bin_name"]


def firmware_offset(board: str, keep_config: bool) -> str:
    return BOARD_PROFILES[board]["keep_offset" if keep_config else "clean_offset"]


def get_local_fallback_dir(board: str = DEFAULT_BOARD, keep_config: bool = False) -> Optional[Path]:
    local_dir = BOARD_PROFILES[board]["local_dir"]
    bin_name = firmware_bin_name(board, keep_config)
    candidates: list[Path] = []
    meipass = getattr(sys, "_MEIPASS", None)
    if meipass:
        candidates.append(Path(meipass) / local_dir)
    exe_dir = Path(sys.executable).resolve().parent
    candidates.append(exe_dir / local_dir)
    candidates.append(exe_dir.parent / local_dir)
    script_dir = Path(__file__).resolve().parent
    candidates.append(script_dir.parent / local_dir)
    candidates.append(Path.cwd() / local_dir)
    for path in candidates:
        if (path / bin_name).is_file():
            return path
    return None


def score_serial_port(device: str, description: str, hwid: str, vid: Optional[int] = None) -> int:
    text = f"{device} {description} {hwid}".lower()
    score = 0
    if vid in KNOWN_USB_VIDS:
        score += 50
    for hint in USB_UART_HINTS:
        if hint in text:
            score += 30
            break
    if "bluetooth" in text or "bthenum" in text:
        score -= 40
    if "usb" in text:
        score += 10
    return score


def detect_esp_ports() -> list[dict]:
    found: list[dict] = []
    for p in list_ports.comports():
        device = str(getattr(p, "device", "") or "")
        desc = str(getattr(p, "description", "") or "")
        hwid = str(getattr(p, "hwid", "") or "")
        vid = getattr(p, "vid", None)
        score = score_serial_port(device, desc, hwid, vid)
        found.append(
            {
                "device": device,
                "description": desc,
                "hwid": hwid,
                "vid": vid,
                "score": score,
            }
        )
    found.sort(key=lambda item: (-item["score"], item["device"]))
    return found


def _validate_firmware_bytes(data: bytes, board: str, keep_config: bool) -> None:
    is_merged = board == "esp32" and not keep_config
    min_size = MIN_FIRMWARE_BYTES + (ESP32_APP_OFFSET if is_merged else 0)
    if len(data) < min_size:
        raise ValueError(tr("fw_too_small", size=len(data), min_size=min_size))
    if is_merged:
        for offset, part in ((ESP32_BOOTLOADER_OFFSET, "part_bootloader"), (ESP32_APP_OFFSET, "part_app")):
            if data[offset] != ESP_IMAGE_MAGIC:
                raise ValueError(tr("bad_merged", part=tr(part), offset=offset, value=data[offset]))
    elif data[0] != ESP_IMAGE_MAGIC:
        raise ValueError(tr("bad_header", board=board.upper(), value=data[0]))


def _download_bytes(url: str, timeout: float = 15.0) -> bytes:
    busted = f"{url}{'&' if '?' in url else '?'}nocache={int(time.time())}"
    req = urllib.request.Request(
        busted,
        headers={
            "User-Agent": "LightBotESPFlasher/1.0",
            "Cache-Control": "no-cache",
        },
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def resolve_raw_base(board: str = DEFAULT_BOARD, timeout: float = 6.0) -> str:
    fallback = BOARD_PROFILES[board]["raw_base"]
    try:
        sha = str(json.loads(_download_bytes(REPO_COMMIT_API, timeout=timeout).decode("utf-8")).get("sha", ""))
    except Exception:
        return fallback
    if not re.fullmatch(r"[0-9a-f]{40}", sha):
        return fallback
    root = REPO_RAW_ROOT.rsplit("/", 1)[0]
    return f"{root}/{sha}/{BOARD_PROFILES[board]['local_dir']}"


def fetch_remote_version(board: str = DEFAULT_BOARD, timeout: float = 8.0, base: Optional[str] = None) -> str:
    url = f"{base or BOARD_PROFILES[board]['raw_base']}/version.txt"
    raw = _download_bytes(url, timeout=timeout).decode("utf-8", errors="replace").strip()
    match = re.search(r"[0-9]+\.[0-9]+\.[0-9]+", raw)
    return match.group(0) if match else raw[:24]


def verify_firmware_signature(app: bytes, version: str, signature: bytes, pem: Optional[str] = None) -> None:
    try:
        from cryptography.exceptions import InvalidSignature
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import padding
    except ImportError as exc:
        raise SignatureError(tr("no_cryptography")) from exc
    key_pem = (pem or OTA_PUBLIC_KEY_PEM).strip()
    if not key_pem:
        raise SignatureError(tr("no_pubkey"))
    public_key = serialization.load_pem_public_key(key_pem.encode("utf-8"))
    try:
        public_key.verify(signature, f"{version}\n".encode("utf-8") + app, padding.PKCS1v15(), hashes.SHA256())
    except InvalidSignature as exc:
        raise SignatureError(tr("bad_signature")) from exc


class SignatureError(ValueError):
    pass


class SecurityStopError(RuntimeError):
    pass


def _version_tuple(text: str) -> Optional[tuple[int, ...]]:
    match = re.search(r"[0-9]+(?:\.[0-9]+)*", text or "")
    return tuple(int(x) for x in match.group(0).split(".")) if match else None


def _verify_image_set(
    data: bytes, app: bytes, version: str, signature: bytes, board: str, keep_config: bool
) -> None:
    _validate_firmware_bytes(data, board, keep_config)
    if ALLOW_UNSIGNED:
        return
    if not signature:
        raise SignatureError(tr("no_sig_file", name=SIGNATURE_NAME))
    verify_firmware_signature(app, version, signature)
    if board == "esp32" and not keep_config and data[ESP32_APP_OFFSET:ESP32_APP_OFFSET + len(app)] != app:
        raise SignatureError(tr("merged_unsigned_app"))


def fetch_latest_firmware(
    dest_dir: Path,
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    local_fallback_dir: Optional[Path] = None,
    log_cb: Optional[Callable[[str], None]] = None,
) -> tuple[Path, str, str]:
    dest_dir.mkdir(parents=True, exist_ok=True)
    bin_name = firmware_bin_name(board, keep_config)
    target_bin = dest_dir / bin_name
    is_merged = board == "esp32" and not keep_config

    remote_ver: Optional[str] = None
    for attempt in (1, 2):
        try:
            _emit(log_cb, tr("check_version", board=board.upper()))
            raw_base = resolve_raw_base(board)
            ver = fetch_remote_version(board, timeout=10.0, base=raw_base)
            remote_ver = ver
            _emit(log_cb, tr("downloading", name=bin_name, ver=ver))
            data = _download_bytes(f"{raw_base}/{bin_name}", timeout=60.0)
            app = _download_bytes(f"{raw_base}/{APP_BIN_NAME}", timeout=60.0) if is_merged else data
            try:
                signature = _download_bytes(f"{raw_base}/{SIGNATURE_NAME}", timeout=20.0)
            except (urllib.error.URLError, TimeoutError, OSError):
                signature = b""
            _verify_image_set(data, app, ver, signature, board, keep_config)
            target_bin.write_bytes(data)
            _emit(log_cb, tr("downloaded", ver=ver, size=len(data)))
            return target_bin, ver, "GitHub"
        except (urllib.error.URLError, TimeoutError, OSError, ValueError) as exc:
            if attempt == 1 and isinstance(exc, ValueError):
                _emit(log_cb, tr("github_updating", error=exc))
                time.sleep(3.0)
                continue
            if isinstance(exc, SignatureError):
                raise SecurityStopError(tr("sig_hard_stop", error=exc)) from exc
            _emit(log_cb, tr("github_failed", error=exc))
            break

    fallback_dir = local_fallback_dir if local_fallback_dir is not None else get_local_fallback_dir(board, keep_config)
    if fallback_dir is not None:
        local_bin = fallback_dir / bin_name
        local_ver_file = fallback_dir / "version.txt"
        if local_bin.is_file():
            data = local_bin.read_bytes()
            app = (fallback_dir / APP_BIN_NAME).read_bytes() if is_merged and (fallback_dir / APP_BIN_NAME).is_file() else data
            sig_file = fallback_dir / SIGNATURE_NAME
            signature = sig_file.read_bytes() if sig_file.is_file() else b""
            ver = "local"
            if local_ver_file.is_file():
                ver = local_ver_file.read_text(encoding="utf-8", errors="replace").strip() or "local"
            remote_t = _version_tuple(remote_ver) if remote_ver else None
            local_t = _version_tuple(ver)
            if remote_t is not None and (local_t is None or local_t < remote_t):
                raise SecurityStopError(tr("local_downgrade", local=ver, remote=remote_ver))
            try:
                _verify_image_set(data, app, ver, signature, board, keep_config)
            except SignatureError as exc:
                raise SecurityStopError(tr("sig_hard_stop", error=exc)) from exc
            target_bin.write_bytes(data)
            _emit(log_cb, tr("using_bundled", ver=ver, size=len(data)))
            return target_bin, ver, "Local"

    raise RuntimeError(tr("no_firmware", path=f"{BOARD_PROFILES[board]['local_dir']}/{bin_name}"))


def fetch_firmware_set(
    dest_dir: Path,
    keep_config: bool = False,
    log_cb: Optional[Callable[[str], None]] = None,
) -> tuple[dict[str, str], str, str]:
    bins: dict[str, str] = {}
    versions: list[str] = []
    sources: list[str] = []
    errors: list[str] = []
    for board in BOARD_PROFILES:
        try:
            path, ver, src = fetch_latest_firmware(dest_dir / board, board=board, keep_config=keep_config, log_cb=log_cb)
        except SecurityStopError:
            raise
        except Exception as exc:
            errors.append(f"{board.upper()}: {exc}")
            _emit(log_cb, tr("board_firmware_missing", board=board.upper(), error=exc))
            continue
        bins[board] = str(path)
        versions.append(f"{ver} ({board.upper()})")
        if src not in sources:
            sources.append(src)
    if not bins:
        raise RuntimeError("; ".join(errors))
    return bins, " / ".join(versions), "+".join(sources)


def prepare_firmware(
    dest_dir: Path,
    board: str,
    keep_config: bool = False,
    log_cb: Optional[Callable[[str], None]] = None,
) -> tuple[Path | dict[str, str], str, str]:
    if board == AUTO_BOARD:
        return fetch_firmware_set(dest_dir, keep_config=keep_config, log_cb=log_cb)
    return fetch_latest_firmware(dest_dir, board=board, keep_config=keep_config, log_cb=log_cb)


class _LineCaptureStream(io.TextIOBase):
    def __init__(self, log_cb: Optional[Callable[[str], None]]) -> None:
        self._log_cb = log_cb
        self._buf = ""

    def write(self, s: str) -> int:
        if not s:
            return 0
        normalized = s.replace("\r\n", "\n").replace("\r", "\n")
        self._buf += normalized
        while "\n" in self._buf:
            line, self._buf = self._buf.split("\n", 1)
            stripped = line.strip()
            if stripped:
                self._forward(stripped)
        return len(s)

    def flush(self) -> None:
        stripped = self._buf.strip()
        self._buf = ""
        if stripped:
            self._forward(stripped)

    def _forward(self, line: str) -> None:
        if self._log_cb is not None:
            self._log_cb(line)
        elif sys.__stdout__ is not None:
            print(line, file=sys.__stdout__, flush=True)

    def isatty(self) -> bool:
        return False


def run_esptool_args(args: list[str], log_cb: Optional[Callable[[str], None]] = None) -> None:
    capture = _LineCaptureStream(log_cb)
    old_stdout = sys.stdout
    old_stderr = sys.stderr
    sys.stdout = capture
    sys.stderr = capture
    try:
        try:
            esptool.main(args)
        except SystemExit as exc:
            code = exc.code
            if code not in (0, None):
                raise RuntimeError(tr("esptool_exit", code=code)) from exc
    finally:
        capture.flush()
        sys.stdout = old_stdout
        sys.stderr = old_stderr


def parse_chip_board(lines: list[str]) -> tuple[str, str]:
    family = ""
    detail = ""
    for line in lines:
        m = re.search(r"(?:Chip is|Chip type:)\s*(ESP[0-9A-Za-z-]+)", line)
        if m:
            detail = m.group(1).upper()
            break
        m = re.search(r"(?:Detecting chip type\.*|Connected to)\s*(ESP[0-9A-Za-z-]+)", line)
        if m:
            family = m.group(1).upper()
    chip = detail or family
    if not chip:
        return "", ""
    if chip.startswith(UNSUPPORTED_CHIP_PREFIXES):
        return "unsupported", chip
    if chip.startswith("ESP8266"):
        return "esp8266", chip
    if re.fullmatch(r"ESP32(-(D0|D2|U4|PICO|SOLO)[0-9A-Z-]*)?", chip):
        return "esp32", chip
    return "unsupported", chip


def detect_board(port: str, log_cb: Optional[Callable[[str], None]] = None) -> tuple[str, str]:
    _emit(log_cb, tr("detecting", port=port))
    lines: list[str] = []

    def collect(line: str) -> None:
        lines.append(line)
        _emit(log_cb, line)

    run_esptool_args(["--chip", "auto", "--port", port, "--baud", str(DETECT_BAUD), "read-mac"], log_cb=collect)
    return parse_chip_board(lines)


def resolve_board(port: str, log_cb: Optional[Callable[[str], None]] = None) -> str:
    found, chip = detect_board(port, log_cb=log_cb)
    if not found:
        raise ValueError(tr("board_unknown", port=port))
    if found == "unsupported":
        raise ValueError(tr("board_unsupported", port=port, chip=chip))
    _emit(log_cb, tr("detected", port=port, board=board_ui_label(found), chip=chip))
    return found


def ensure_board_matches(port: str, board: str, log_cb: Optional[Callable[[str], None]] = None) -> None:
    found = resolve_board(port, log_cb=log_cb)
    if found != board:
        raise ValueError(tr("board_mismatch", port=port, found=board_ui_label(found), selected=board_ui_label(board)))


def flash_firmware(
    port: str,
    bin_path: Path,
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    baud: int = 460800,
    log_cb: Optional[Callable[[str], None]] = None,
    check_board: bool = True,
) -> None:
    if not port:
        raise ValueError(tr("no_port"))
    if not bin_path.is_file():
        raise FileNotFoundError(tr("file_missing", path=bin_path))

    base_args = ["--chip", BOARD_PROFILES[board]["chip"], "--port", port, "--baud", str(baud)]
    offset = firmware_offset(board, keep_config)

    try:
        if check_board:
            ensure_board_matches(port, board, log_cb=log_cb)
        if not keep_config:
            _emit(log_cb, tr("erasing", port=port))
            run_esptool_args(base_args + ["erase-flash"], log_cb=log_cb)

        _emit(log_cb, tr("writing", port=port, offset=offset, baud=baud))
        run_esptool_args(base_args + ["write-flash", "-z", offset, str(bin_path)], log_cb=log_cb)
    except Exception as exc:
        if board != "esp32" or isinstance(exc, ValueError):
            raise
        raise RuntimeError(f"{exc}\n{tr('esp32_boot_hint')}") from exc


def erase_board(port: str, baud: int = 460800, log_cb: Optional[Callable[[str], None]] = None) -> None:
    if not port:
        raise ValueError(tr("no_port"))
    _emit(log_cb, tr("erasing", port=port))
    try:
        run_esptool_args(["--chip", "auto", "--port", port, "--baud", str(baud), "erase-flash"], log_cb=log_cb)
    except Exception as exc:
        raise RuntimeError(f"{exc}\n{tr('esp32_boot_hint')}") from exc


def verify_boot_status(
    port: str,
    timeout_sec: float = 10.0,
    log_cb: Optional[Callable[[str], None]] = None,
) -> dict:
    _emit(log_cb, tr("wait_reboot"))
    time.sleep(2.5)
    raw_chunks: list[str] = []
    fw_version = ""
    sensor_id = ""
    responded = False

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.4
    ser.dtr = False
    ser.rts = False
    try:
        ser.open()
        deadline = time.time() + timeout_sec
        attempts = 0
        while time.time() < deadline and attempts < 3:
            attempts += 1
            ser.reset_input_buffer()
            ser.write(b"STATUS\n")
            time.sleep(0.8)
            chunk = ser.read(4096).decode("utf-8", errors="replace")
            if chunk:
                raw_chunks.append(chunk)
                ver_m = re.search(r"fw_version:\s*([^\r\n]+)", chunk)
                id_m = re.search(r"sensor_id:\s*([^\r\n]+)", chunk)
                if ver_m:
                    fw_version = ver_m.group(1).strip()
                    responded = True
                if id_m:
                    sensor_id = id_m.group(1).strip()
                if responded:
                    break
    except (serial.SerialException, OSError) as exc:
        _emit(log_cb, tr("status_skipped", error=exc))
    finally:
        if ser.is_open:
            ser.close()

    return {
        "responded": responded,
        "fw_version": fw_version,
        "sensor_id": sensor_id,
        "raw": "".join(raw_chunks),
    }


def build_setup_commands(server: str = "", village: str = "", channel: str = "") -> list[str]:
    commands: list[str] = []
    server = (server or "").strip().rstrip("/")
    village = (village or "").strip()
    if server:
        if len(server) > 95 or not re.fullmatch(r"https://[A-Za-z0-9.:-]{4,}", server):
            raise ValueError(tr("bad_server"))
        commands.append(f"SERVER {server}")
    if village:
        if len(village.encode("utf-8")) > 47 or not village.isprintable():
            raise ValueError(tr("bad_village"))
        commands.append(f"VILLAGE {village}")
    if channel:
        commands.append(f"CHANNEL {channel}")
    return commands


def provision_board(
    port: str,
    commands: list[str],
    timeout_sec: float = 25.0,
    log_cb: Optional[Callable[[str], None]] = None,
) -> None:
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.1
    ser.dtr = False
    ser.rts = False
    pending = list(commands)
    try:
        ser.open()
        # Reset the board so the commands land in its boot-time provisioning window.
        ser.rts = True
        time.sleep(0.2)
        ser.rts = False
        deadline = time.time() + timeout_sec
        received = b""
        while pending and time.time() < deadline:
            ser.write((pending[0] + "\n").encode("utf-8"))
            time.sleep(0.4)
            received = (received + ser.read(4096))[-8192:]
            expected = f"[CFG] OK {pending[0]}".encode("utf-8")
            if expected + b"\r" in received or expected + b"\n" in received:
                _emit(log_cb, tr("setup_ok", cmd=pending.pop(0)))
                received = b""
    finally:
        if ser.is_open:
            ser.close()
    if pending:
        raise RuntimeError(tr("setup_failed", cmd=pending[0]))


def _flash_job_worker(
    port: str, bin_path: str | dict[str, str], board: str, keep_config: bool, baud: int, events, setup: tuple = (),
    lang: str = DEFAULT_LANG, erase_only: bool = False,
) -> None:
    set_lang(lang)

    def log(msg: str) -> None:
        events.put(("log", port, msg))

    try:
        if erase_only:
            erase_board(port, baud=baud, log_cb=log)
            events.put(("done", port, True, "", {}))
            return
        if board == AUTO_BOARD:
            board = resolve_board(port, log_cb=log)
            path = bin_path.get(board, "") if isinstance(bin_path, dict) else ""
            if not path:
                raise ValueError(tr("no_board_firmware", port=port, board=board_ui_label(board)))
            flash_firmware(port, Path(path), board=board, keep_config=keep_config, baud=baud, log_cb=log, check_board=False)
        else:
            flash_firmware(port, Path(bin_path), board=board, keep_config=keep_config, baud=baud, log_cb=log)
        if setup:
            provision_board(port, list(setup), log_cb=log)
        status = verify_boot_status(port, log_cb=log)
        events.put(("done", port, True, "", status))
    except Exception as exc:
        events.put(("done", port, False, str(exc), {}))


def _start_process_job(
    port: str, bin_path: Path, board: str, keep_config: bool, baud: int, events, setup: tuple = (),
    erase_only: bool = False,
):
    ctx = multiprocessing.get_context("spawn")
    proc = ctx.Process(
        target=_flash_job_worker,
        args=(
            port, bin_path if isinstance(bin_path, dict) else str(bin_path), board, keep_config, baud, events, setup,
            LANG, erase_only,
        ),
        daemon=True,
    )
    proc.start()
    return proc


def flash_many(
    ports: list[str],
    bin_path: Path | dict[str, str],
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    baud: int = 460800,
    max_parallel: int = DEFAULT_MAX_PARALLEL,
    on_event: Optional[Callable[[tuple], None]] = None,
    start_job: Optional[Callable] = None,
    setup: tuple = (),
    erase_only: bool = False,
) -> dict[str, dict]:
    if start_job is None:
        events = multiprocessing.get_context("spawn").Queue()
        starter = functools.partial(_start_process_job, setup=tuple(setup), erase_only=erase_only)
    else:
        events = queue.Queue()
        starter = start_job

    def notify(ev: tuple) -> None:
        if on_event is not None:
            on_event(ev)

    pending = list(dict.fromkeys(p for p in ports if p))
    running: dict[str, object] = {}
    dead_since: dict[str, float] = {}
    results: dict[str, dict] = {}
    limit = max(1, int(max_parallel))

    def finish(port: str, ok: bool, error: str, status: dict) -> None:
        job = running.pop(port, None)
        dead_since.pop(port, None)
        if job is not None and hasattr(job, "join"):
            job.join(timeout=2.0)
        results[port] = {"ok": ok, "error": error, "status": status or {}}
        notify(("done", port, ok, error, status or {}))

    while pending or running:
        while pending and len(running) < limit:
            port = pending.pop(0)
            notify(("start", port))
            try:
                running[port] = starter(port, bin_path, board, keep_config, baud, events)
            except Exception as exc:
                results[port] = {"ok": False, "error": tr("start_failed", error=exc), "status": {}}
                notify(("done", port, False, results[port]["error"], {}))
        if not running:
            continue
        try:
            ev = events.get(timeout=0.2)
        except queue.Empty:
            now = time.time()
            for port, job in list(running.items()):
                if job.is_alive():
                    continue
                first_dead = dead_since.setdefault(port, now)
                if now - first_dead >= JOB_EXIT_GRACE_SEC:
                    code = getattr(job, "exitcode", None)
                    finish(port, False, tr("job_crashed", code=code), {})
            continue
        kind, port = ev[0], ev[1]
        if kind == "log":
            notify(ev)
        elif kind == "done" and port in running:
            _, _, ok, error, status = ev
            finish(port, ok, error, status)
    return results


def _build_gui_class(initial_board: str = DEFAULT_BOARD, max_parallel: int = DEFAULT_MAX_PARALLEL, baud: int = 460800):
    import tkinter as tk
    from tkinter import messagebox, ttk

    class EspFlasherApp(tk.Tk):
        def __init__(self) -> None:
            super().__init__()
            self.title("LightBotESPFlasher")
            self.geometry("760x760")
            self.minsize(680, 640)
            self._queue: queue.Queue[tuple[str, object]] = queue.Queue()
            self._known_ports: set[str] = set()
            self._ports_data: dict[str, dict] = {}
            self._port_status: dict[str, str] = {}
            self._active_ports: set[str] = set()
            self._batch_count = 0
            self._initial_scan_done = False

            self.board_var = tk.StringVar(value=initial_board)
            self.board_hint_var = tk.StringVar(value=board_ui_hint(initial_board))
            self.version_var = tk.StringVar(value=tr("version_checking"))
            self.port_status_var = tk.StringVar(value=tr("ports_searching"))
            self.lang_var = tk.StringVar(value=LANGS[LANG])
            self.keep_config_var = tk.BooleanVar(value=False)
            self.auto_flash_var = tk.BooleanVar(value=False)
            self.server_var = tk.StringVar(value="")
            self.village_var = tk.StringVar(value="")
            self.beta_var = tk.BooleanVar(value=False)
            self.max_parallel_var = tk.IntVar(value=max(1, int(max_parallel)))
            self.banner_var = tk.StringVar(value=self._idle_banner_text())

            self._build_ui()
            self._fit_height()
            self._start_version_check()
            self._poll_queue()
            self._poll_ports()

        def _fit_height(self) -> None:
            self.update_idletasks()
            height = min(max(760, self.winfo_reqheight()), self.winfo_screenheight() - 120)
            self.geometry(f"{max(760, self.winfo_width())}x{height}")

        def _idle_banner_text(self) -> str:
            return tr("idle_banner", board=board_short(self.board_var.get()))

        def _build_ui(self) -> None:
            pad = {"padx": 14, "pady": 6}
            top = ttk.Frame(self)
            top.pack(fill="x", **pad)
            title_row = ttk.Frame(top)
            title_row.pack(fill="x")
            ttk.Label(title_row, text="LightBotESPFlasher", font=("Segoe UI", 14, "bold")).pack(side="left")
            self.lang_combo = ttk.Combobox(
                title_row, textvariable=self.lang_var, values=list(LANGS.values()), state="readonly", width=12
            )
            self.lang_combo.pack(side="right")
            self.lang_combo.bind("<<ComboboxSelected>>", self._on_lang_change)
            ttk.Label(title_row, text=tr("language")).pack(side="right", padx=(0, 6))
            ttk.Label(top, textvariable=self.version_var, font=("Segoe UI", 10)).pack(anchor="w", pady=(2, 0))
            ttk.Button(top, text=tr("guide_button"), command=self._show_guide).pack(anchor="e")

            board_box = ttk.LabelFrame(self, text=tr("platform"))
            board_box.pack(fill="x", **pad)
            board_row = ttk.Frame(board_box)
            board_row.pack(fill="x", padx=10, pady=(6, 2))
            self.board_buttons = []
            for key in (AUTO_BOARD, *BOARD_PROFILES):
                btn = ttk.Radiobutton(
                    board_row,
                    text=board_ui_label(key),
                    value=key,
                    variable=self.board_var,
                    command=self._on_board_change,
                )
                btn.pack(side="left", padx=(0, 18))
                self.board_buttons.append(btn)
            ttk.Label(board_box, textvariable=self.board_hint_var, font=("Segoe UI", 9)).pack(
                anchor="w", padx=10, pady=(0, 6)
            )

            port_box = ttk.LabelFrame(self, text=tr("ports_box"))
            port_box.pack(fill="x", **pad)
            tree_row = ttk.Frame(port_box)
            tree_row.pack(fill="x", padx=10, pady=(8, 4))
            self.port_tree = ttk.Treeview(
                tree_row, columns=("port", "desc", "status"), show="headings", height=6, selectmode="extended"
            )
            self.port_tree.heading("port", text=tr("col_port"))
            self.port_tree.heading("desc", text=tr("col_device"))
            self.port_tree.heading("status", text=tr("col_status"))
            self.port_tree.column("port", width=80, stretch=False)
            self.port_tree.column("desc", width=300)
            self.port_tree.column("status", width=240)
            self.port_tree.tag_configure("ok", foreground="#14532D")
            self.port_tree.tag_configure("err", foreground="#7F1D1D")
            self.port_tree.tag_configure("busy", foreground="#1E3A5F")
            self.port_tree.tag_configure("other", foreground="#888888")
            tree_scroll = ttk.Scrollbar(tree_row, command=self.port_tree.yview)
            self.port_tree.configure(yscrollcommand=tree_scroll.set)
            tree_scroll.pack(side="right", fill="y")
            self.port_tree.pack(side="left", fill="x", expand=True)
            info_row = ttk.Frame(port_box)
            info_row.pack(fill="x", padx=10, pady=(0, 8))
            self.port_status_lbl = ttk.Label(info_row, textvariable=self.port_status_var, font=("Segoe UI", 9))
            self.port_status_lbl.pack(side="left")
            ttk.Button(info_row, text=tr("refresh"), command=self._refresh_ports_once).pack(side="right")

            opts = ttk.LabelFrame(self, text=tr("mode_box"))
            opts.pack(fill="x", **pad)
            self.keep_config_chk = ttk.Checkbutton(
                opts,
                text=tr("keep_config"),
                variable=self.keep_config_var,
                command=self._start_version_check,
            )
            self.keep_config_chk.pack(anchor="w", padx=10, pady=(6, 2))
            ttk.Checkbutton(
                opts,
                text=tr("auto_flash"),
                variable=self.auto_flash_var,
            ).pack(anchor="w", padx=10, pady=(2, 2))
            fields = ((tr("server_caption"), self.server_var), (tr("village_caption"), self.village_var))
            caption_width = max(len(caption) for caption, _ in fields) + 2
            for caption, variable in fields:
                field_row = ttk.Frame(opts)
                field_row.pack(fill="x", padx=10, pady=(2, 2))
                ttk.Label(field_row, text=caption, width=caption_width).pack(side="left")
                ttk.Entry(field_row, textvariable=variable).pack(side="left", fill="x", expand=True)
            ttk.Checkbutton(
                opts,
                text=tr("beta"),
                variable=self.beta_var,
            ).pack(anchor="w", padx=10, pady=(2, 2))
            par_row = ttk.Frame(opts)
            par_row.pack(anchor="w", padx=10, pady=(2, 8))
            ttk.Label(par_row, text=tr("parallel_prefix")).pack(side="left")
            ttk.Spinbox(par_row, from_=1, to=32, width=4, textvariable=self.max_parallel_var).pack(
                side="left", padx=6
            )
            ttk.Label(par_row, text=tr("parallel_suffix")).pack(side="left")

            act = ttk.Frame(self)
            act.pack(fill="x", **pad)
            self.flash_all_btn = ttk.Button(act, text=tr("flash_all"), command=self._on_flash_all_click)
            self.flash_all_btn.pack(side="left", fill="x", expand=True, ipady=8)
            self.flash_sel_btn = ttk.Button(act, text=tr("flash_selected"), command=self._on_flash_selected_click)
            self.flash_sel_btn.pack(side="left", fill="x", expand=True, ipady=8, padx=(8, 0))
            erase_row = ttk.Frame(self)
            erase_row.pack(fill="x", padx=14, pady=(0, 6))
            self.erase_btn = ttk.Button(erase_row, text=tr("erase_selected"), command=self._on_erase_selected_click)
            self.erase_btn.pack(fill="x", ipady=4)
            prog = ttk.Frame(self)
            prog.pack(fill="x", padx=14)
            self.progress = ttk.Progressbar(prog, mode="indeterminate")
            self.progress.pack(fill="x")

            self.banner_lbl = tk.Label(
                self,
                textvariable=self.banner_var,
                font=("Segoe UI", 10, "bold"),
                bg="#EEF4FF",
                fg="#1E3A5F",
                padx=10,
                pady=8,
                anchor="w",
                justify="left",
                wraplength=700,
            )
            self.banner_lbl.pack(fill="x", padx=14, pady=6)

            log_frame = ttk.LabelFrame(self, text=tr("log_box"))
            log_frame.pack(fill="both", expand=True, padx=14, pady=(2, 12))
            self.log_text = tk.Text(
                log_frame,
                height=10,
                state="disabled",
                font=("Consolas", 9),
                wrap="word",
            )
            scroll = ttk.Scrollbar(log_frame, command=self.log_text.yview)
            self.log_text.configure(yscrollcommand=scroll.set)
            scroll.pack(side="right", fill="y")
            self.log_text.pack(side="left", fill="both", expand=True, padx=4, pady=4)

        def _show_guide(self) -> None:
            win = tk.Toplevel(self)
            win.title(tr("guide_title"))
            win.geometry("640x560")
            frame = ttk.Frame(win)
            frame.pack(fill="both", expand=True, padx=10, pady=10)
            text = tk.Text(frame, wrap="word", font=("Segoe UI", 10), padx=8, pady=8)
            scroll = ttk.Scrollbar(frame, command=text.yview)
            text.configure(yscrollcommand=scroll.set)
            scroll.pack(side="right", fill="y")
            text.pack(side="left", fill="both", expand=True)
            text.insert("1.0", guide_text())
            text.configure(state="disabled")

        def _on_lang_change(self, _event=None) -> None:
            lang = next((code for code, name in LANGS.items() if name == self.lang_var.get()), DEFAULT_LANG)
            if lang == LANG:
                return
            if self._active_ports or self._batch_count > 0:
                self.lang_var.set(LANGS[LANG])
                self._set_banner(tr("lang_busy"), "err")
                return
            set_lang(lang)
            save_lang(lang)
            log_content = self.log_text.get("1.0", "end-1c")
            for child in self.winfo_children():
                child.destroy()
            self._port_status.clear()
            self.board_hint_var.set(board_ui_hint(self.board_var.get()))
            self.port_status_var.set(tr("ports_searching"))
            self.banner_var.set(self._idle_banner_text())
            self._build_ui()
            if log_content:
                self._append_log(log_content)
            self._start_version_check()
            self._refresh_ports_once()

        def _on_board_change(self) -> None:
            self.board_hint_var.set(board_ui_hint(self.board_var.get()))
            self._set_banner(self._idle_banner_text(), "info")
            self._start_version_check()
            self._refresh_ports_once()

        def _append_log(self, msg: str) -> None:
            self.log_text.configure(state="normal")
            self.log_text.insert("end", msg + "\n")
            self.log_text.see("end")
            self.log_text.configure(state="disabled")

        def _set_banner(self, text: str, kind: str = "info") -> None:
            palette = {
                "info": ("#EEF4FF", "#1E3A5F"),
                "ok": ("#E7F8ED", "#14532D"),
                "err": ("#FDECEC", "#7F1D1D"),
            }
            bg, fg = palette.get(kind, palette["info"])
            self.banner_var.set(text)
            self.banner_lbl.configure(bg=bg, fg=fg)

        def _start_version_check(self) -> None:
            board = self.board_var.get()
            keep_config = self.keep_config_var.get()
            targets = list(BOARD_PROFILES) if board == AUTO_BOARD else [board]
            self.version_var.set(tr("version_checking_board", board=board_short(board)))

            def check(target: str) -> str:
                short = target.upper()
                try:
                    ver = fetch_remote_version(target, timeout=8.0, base=resolve_raw_base(target))
                    return tr("version_remote", board=short, ver=ver)
                except Exception:
                    fb = get_local_fallback_dir(target, keep_config)
                    if fb is not None and (fb / "version.txt").is_file():
                        lv = (fb / "version.txt").read_text(encoding="utf-8", errors="replace").strip()
                        return tr("version_offline", board=short, ver=lv)
                    return tr("version_unreachable", board=short)

            def worker() -> None:
                text = "\n".join(check(target) for target in targets)
                self._queue.put(("version", (board, keep_config, text)))

            threading.Thread(target=worker, daemon=True).start()

        def _status_tag(self, port: str) -> str:
            text = self._port_status.get(port, "")
            if port in self._active_ports:
                return "busy"
            if text.startswith("OK"):
                return "ok"
            if text.startswith(tr("status_error", error="")):
                return "err"
            info = self._ports_data.get(port)
            if info is not None and info["score"] <= 0:
                return "other"
            return ""

        def _render_port_row(self, port: str) -> None:
            info = self._ports_data.get(port, {"description": tr("disconnected")})
            values = (port, info["description"], self._port_status.get(port, ""))
            tag = self._status_tag(port)
            if self.port_tree.exists(port):
                self.port_tree.item(port, values=values, tags=(tag,) if tag else ())
            else:
                self.port_tree.insert("", "end", iid=port, values=values, tags=(tag,) if tag else ())

        def _refresh_ports_once(self) -> None:
            ports = detect_esp_ports()
            self._ports_data = {p["device"]: p for p in ports}
            current_devs = set(self._ports_data)
            usb_devs = [p["device"] for p in ports if p["score"] > 0]
            new_usb_devs = [d for d in usb_devs if d not in self._known_ports]

            shown = current_devs | self._active_ports
            for iid in self.port_tree.get_children():
                if iid not in shown:
                    self.port_tree.delete(iid)
                    self._port_status.pop(iid, None)
            for p in ports:
                self._render_port_row(p["device"])
            for port in self._active_ports - current_devs:
                self._render_port_row(port)

            if usb_devs:
                self.port_status_var.set(tr("ports_found", count=len(usb_devs), ports=", ".join(usb_devs)))
            elif ports:
                self.port_status_var.set(tr("ports_other"))
            else:
                self.port_status_var.set(tr("ports_none", board=board_short(self.board_var.get())))

            self._known_ports = current_devs
            if self._initial_scan_done and self.auto_flash_var.get() and new_usb_devs:
                self._start_batch(new_usb_devs)
            self._initial_scan_done = True

        def _poll_ports(self) -> None:
            self._refresh_ports_once()
            self.after(2000, self._poll_ports)

        def _update_busy_state(self) -> None:
            busy = bool(self._active_ports) or self._batch_count > 0
            state = "disabled" if busy else "normal"
            self.keep_config_chk.configure(state=state)
            self.lang_combo.configure(state="disabled" if busy else "readonly")
            for btn in self.board_buttons:
                btn.configure(state=state)
            if busy:
                self.progress.start(12)
            else:
                self.progress.stop()

        def _on_flash_all_click(self) -> None:
            ports = [d for d, p in self._ports_data.items() if p["score"] > 0]
            if not ports:
                ports = list(self._ports_data)
            self._start_batch(ports)

        def _on_flash_selected_click(self) -> None:
            self._start_batch(list(self.port_tree.selection()))

        def _on_erase_selected_click(self) -> None:
            ports = sorted({p for p in self.port_tree.selection() if p and p not in self._active_ports})
            if not ports:
                self._set_banner(tr("erase_none_selected"), "err")
                return
            joined = ", ".join(ports)
            if not messagebox.askyesno(
                tr("erase_confirm_title"), tr("erase_confirm", count=len(ports), ports=joined),
                icon="warning", default="no", parent=self,
            ):
                return
            try:
                limit = max(1, int(self.max_parallel_var.get()))
            except (tk.TclError, ValueError):
                limit = DEFAULT_MAX_PARALLEL
            self._active_ports.update(ports)
            self._batch_count += 1
            for port in ports:
                self._port_status[port] = tr("status_queued")
                self._render_port_row(port)
            self._update_busy_state()
            self._set_banner(tr("erase_banner", count=len(ports), ports=joined), "info")
            self._append_log(tr("erase_start_log", ports=joined))

            def on_event(ev: tuple) -> None:
                self._queue.put(("job", ev))

            def worker() -> None:
                results: dict[str, dict] = {}
                try:
                    results = flash_many(
                        ports, "", board=AUTO_BOARD, baud=baud, max_parallel=limit, on_event=on_event, erase_only=True
                    )
                except Exception as exc:
                    for port in ports:
                        if port not in results:
                            results[port] = {"ok": False, "error": str(exc), "status": {}}
                            on_event(("done", port, False, str(exc), {}))
                self._queue.put(("batch_done", (ports, results, "", "", False, True)))

            threading.Thread(target=worker, daemon=True).start()

        def _start_batch(self, ports: list[str]) -> None:
            board = self.board_var.get()
            ports = sorted({p for p in ports if p and p not in self._active_ports})
            if not ports:
                if not self._active_ports:
                    self._set_banner(tr("no_free_ports", board=board_short(board)), "err")
                return
            keep_config = self.keep_config_var.get()
            try:
                setup = tuple(build_setup_commands(
                    self.server_var.get(), self.village_var.get(), "beta" if self.beta_var.get() else ""
                ))
            except ValueError as exc:
                self._set_banner(str(exc), "err")
                return
            try:
                limit = max(1, int(self.max_parallel_var.get()))
            except (tk.TclError, ValueError):
                limit = DEFAULT_MAX_PARALLEL
            self._active_ports.update(ports)
            self._batch_count += 1
            for port in ports:
                self._port_status[port] = tr("status_queued")
                self._render_port_row(port)
            self._update_busy_state()
            self._set_banner(
                tr("flashing_banner", board=board_short(board), count=len(ports), ports=", ".join(ports)), "info"
            )
            self._append_log(
                tr(
                    "batch_start_log",
                    name=board_name(board),
                    ports=", ".join(ports),
                    erase=not keep_config,
                    limit=limit,
                )
            )

            def log(msg: str) -> None:
                self._queue.put(("log", msg))

            def on_event(ev: tuple) -> None:
                self._queue.put(("job", ev))

            def worker() -> None:
                ver, src = "", ""
                results: dict[str, dict] = {}
                try:
                    with tempfile.TemporaryDirectory(prefix="light_sensor_esp_") as tmp:
                        firmware, ver, src = prepare_firmware(
                            Path(tmp), board, keep_config=keep_config, log_cb=log
                        )
                        results = flash_many(
                            ports,
                            firmware,
                            board=board,
                            keep_config=keep_config,
                            baud=baud,
                            max_parallel=limit,
                            on_event=on_event,
                            setup=setup,
                        )
                except Exception as exc:
                    for port in ports:
                        if port not in results:
                            results[port] = {"ok": False, "error": str(exc), "status": {}}
                            on_event(("done", port, False, str(exc), {}))
                self._queue.put(("batch_done", (ports, results, ver, src, keep_config, False)))

            threading.Thread(target=worker, daemon=True).start()

        def _handle_job_event(self, ev: tuple) -> None:
            kind, port = ev[0], ev[1]
            if kind == "start":
                self._port_status[port] = tr("status_flashing")
                self._append_log(f"[{port}] {tr('log_started')}")
            elif kind == "log":
                self._append_log(f"[{port}] {ev[2]}")
                return
            elif kind == "done":
                _, _, ok, error, status = ev
                self._active_ports.discard(port)
                if ok:
                    fw = status.get("fw_version") if status else ""
                    self._port_status[port] = f"OK{' v' + fw if fw else ''}"
                    self._append_log(f"[{port}] {tr('log_success')}")
                else:
                    first_line = (error or tr("unknown_error")).splitlines()[0]
                    self._port_status[port] = tr("status_error", error=first_line)
                    self._append_log(f"[{port}] {tr('log_error', error=error)}")
            self._render_port_row(port)

        def _handle_batch_done(self, payload: tuple) -> None:
            ports, results, ver, src, keep_config, erased = payload
            self._batch_count = max(0, self._batch_count - 1)
            for port in ports:
                self._active_ports.discard(port)
                self._render_port_row(port)
            self._update_busy_state()
            ok_ports = [p for p in ports if results.get(p, {}).get("ok")]
            bad_ports = [p for p in ports if p not in ok_ports]
            if self._active_ports:
                busy_txt = tr("still_flashing", ports=", ".join(sorted(self._active_ports)))
            else:
                busy_txt = ""
            if not bad_ports and erased:
                self._set_banner(tr("erase_done_banner", count=len(ok_ports), busy=busy_txt), "ok")
            elif not bad_ports:
                tail = tr("done_keep") if keep_config else tr("done_clean")
                self._set_banner(
                    tr("done_banner", ver=ver, src=src, count=len(ok_ports), tail=tail, busy=busy_txt), "ok"
                )
            else:
                self._set_banner(
                    tr("partial_banner", ok=len(ok_ports), bad=len(bad_ports), ports=", ".join(bad_ports), busy=busy_txt),
                    "err",
                )
            self._append_log(tr("summary_log", ok=len(ok_ports), total=len(ports)))

        def _poll_queue(self) -> None:
            try:
                while True:
                    kind, payload = self._queue.get_nowait()
                    if kind == "log":
                        self._append_log(str(payload))
                    elif kind == "version":
                        board, keep_config, text = payload
                        if board == self.board_var.get() and keep_config == self.keep_config_var.get():
                            self.version_var.set(text)
                    elif kind == "job":
                        self._handle_job_event(payload)
                    elif kind == "batch_done":
                        self._handle_batch_done(payload)
            except queue.Empty:
                pass
            self.after(100, self._poll_queue)

    return EspFlasherApp


def run_cli_flash(
    ports: Optional[list[str]],
    keep_config: bool,
    baud: int,
    board: str = DEFAULT_BOARD,
    flash_all: bool = False,
    max_parallel: int = DEFAULT_MAX_PARALLEL,
    setup: tuple = (),
    erase_only: bool = False,
) -> int:
    print(tr("cli_platform", name=board_name(board)))
    ports = [p for p in (ports or []) if p]
    if not ports:
        detected = detect_esp_ports()
        if not detected:
            print(tr("cli_no_ports", board=board_short(board)))
            return 1
        if flash_all:
            ports = [p["device"] for p in detected if p["score"] > 0]
            if not ports:
                print(tr("cli_no_usb"))
                return 1
            print(tr("cli_found", count=len(ports), ports=", ".join(ports)))
        else:
            ports = [detected[0]["device"]]
            print(tr("cli_selected", port=ports[0], desc=detected[0]["description"]))

    def on_event(ev: tuple) -> None:
        kind, port = ev[0], ev[1]
        if kind == "start":
            print(f"[{port}] {tr('log_started')}", flush=True)
        elif kind == "log":
            print(f"[{port}] {ev[2]}", flush=True)

    try:
        with tempfile.TemporaryDirectory(prefix="light_sensor_esp_") as tmp:
            if erase_only:
                firmware, ver, src = "", "", ""
            else:
                firmware, ver, src = prepare_firmware(Path(tmp), board, keep_config=keep_config)
            results = flash_many(
                ports,
                firmware,
                board=board,
                keep_config=keep_config,
                baud=baud,
                max_parallel=max_parallel,
                on_event=on_event,
                setup=setup,
                erase_only=erase_only,
            )
    except Exception as exc:
        print(f"[ERROR] {exc}")
        return 1

    failed = 0
    if not erase_only:
        print(tr("cli_summary", ver=ver, src=src))
    for port in ports:
        res = results.get(port, {"ok": False, "error": tr("no_result"), "status": {}})
        status = res["status"]
        if not res["ok"]:
            failed += 1
            print(f"[ERROR] {port}: {res['error']}")
        elif erase_only:
            print(tr("cli_ok_erased", port=port))
        elif status.get("responded"):
            print(tr("cli_ok_responded", port=port, fw=status["fw_version"], sensor_id=status["sensor_id"]))
        else:
            print(tr("cli_ok_flashed", port=port))
    print(tr("cli_total", ok=len(ports) - failed, total=len(ports)))
    return 0 if failed == 0 else 1


def run_self_test() -> int:
    from unittest import mock

    saved_lang = LANG
    fmt = string.Formatter()

    def placeholders(text: str) -> set:
        return {field for _, field, _, _ in fmt.parse(text) if field}

    assert set(STRINGS) == set(LANGS) == set(FLASH_GUIDE_STEPS)
    for lang in LANGS:
        missing = set(STRINGS[DEFAULT_LANG]) ^ set(STRINGS[lang])
        assert not missing, (lang, missing)
        for key, text in STRINGS[DEFAULT_LANG].items():
            assert placeholders(text) == placeholders(STRINGS[lang][key]), (lang, key)
        assert len(FLASH_GUIDE_STEPS[lang]) == len(FLASH_GUIDE_STEPS[DEFAULT_LANG])
    for lang, approve in (("en", "Approve"), ("uk", "Схвалити")):
        set_lang(lang)
        guide = guide_text()
        assert "Light-Sensor-Setup" in guide and approve in guide, lang
        assert all(f"{i}. " in guide for i in range(1, len(FLASH_GUIDE_STEPS[lang]) + 1))
        assert tr("bad_merged", part=tr("part_app"), offset=0x10000, value=0).count("0x10000") == 1
    assert detect_system_lang() in LANGS
    set_lang("xx")
    assert LANG == DEFAULT_LANG
    set_lang("en")

    assert score_serial_port("COM4", "USB-SERIAL CH340 (COM4)", "USB VID:PID=1A86:7523", 0x1A86) >= 80
    assert score_serial_port("COM5", "Silicon Labs CP2102 USB to UART Bridge", "USB VID:PID=10C4:EA60", 0x10C4) >= 80
    assert score_serial_port("COM6", "USB-Enhanced-SERIAL CH9102 (COM6)", "USB VID:PID=1A86:55D4", 0x1A86) >= 80
    assert score_serial_port("COM7", "ESP32 USB JTAG", "USB VID:PID=303A:1001", 0x303A) >= 80
    assert score_serial_port("COM1", "Standard Serial over Bluetooth link", "BTHENUM", None) < 0

    logs: list[str] = []
    calls: list[list[str]] = []

    def record_call(args: list[str]) -> None:
        calls.append(list(args))
        print("Hash of data verified.")

    def make_blob(size: int, magic_offsets: tuple[int, ...]) -> bytes:
        blob = bytearray(b"\xff" * size)
        for offset in magic_offsets:
            blob[offset] = ESP_IMAGE_MAGIC
        return bytes(blob)

    from cryptography.hazmat.primitives import hashes as _hashes, serialization as _ser
    from cryptography.hazmat.primitives.asymmetric import padding as _pad, rsa as _rsa

    test_key = _rsa.generate_private_key(public_exponent=65537, key_size=2048)
    test_pem = test_key.public_key().public_bytes(_ser.Encoding.PEM, _ser.PublicFormat.SubjectPublicKeyInfo).decode()
    sig_app = bytes([ESP_IMAGE_MAGIC]) + b"\x11" * (MIN_FIRMWARE_BYTES + 32)
    sig_ver = "1.2.3"
    signature = test_key.sign(f"{sig_ver}\n".encode() + sig_app, _pad.PKCS1v15(), _hashes.SHA256())
    assert len(signature) == 256
    verify_firmware_signature(sig_app, sig_ver, signature, pem=test_pem)
    for bad_app, bad_ver in ((sig_app[:-1] + b"\x00", sig_ver), (sig_app, "1.2.4")):
        try:
            verify_firmware_signature(bad_app, bad_ver, signature, pem=test_pem)
            raise AssertionError("tampered image or wrong version was accepted")
        except ValueError:
            pass

    sig_merged = bytearray(b"\xff" * (ESP32_APP_OFFSET + len(sig_app)))
    sig_merged[ESP32_BOOTLOADER_OFFSET] = ESP_IMAGE_MAGIC
    sig_merged[ESP32_APP_OFFSET:] = sig_app

    def fake_download(url: str, timeout: float = 15.0) -> bytes:
        if "api.github.com" in url:
            return json.dumps({"sha": "a" * 40}).encode()
        assert "/" + "a" * 40 + "/" in url or "api.github.com" in url, url
        name = url.rsplit("/", 1)[-1]
        files = {"version.txt": (sig_ver + "\n").encode(), "firmware.bin": sig_app, "firmware.bin.sig": signature,
                 "firmware.merged.bin": bytes(sig_merged)}
        return files[name]

    with tempfile.TemporaryDirectory(prefix="light_sensor_sigtest_") as sig_tmp:
        sig_path = Path(sig_tmp)
        with mock.patch.object(sys.modules[__name__], "OTA_PUBLIC_KEY_PEM", test_pem), \
                mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=fake_download):
            for board, keep in (("esp8266", False), ("esp32", True), ("esp32", False)):
                out, ver, src = fetch_latest_firmware(sig_path / f"{board}{keep}", board=board, keep_config=keep)
                assert src == "GitHub" and ver == sig_ver and out.is_file()

        def tampered_download(url: str, timeout: float = 15.0) -> bytes:
            data = fake_download(url, timeout)
            return data[:-1] + b"\x00" if url.endswith("firmware.bin") else data

        with mock.patch.object(sys.modules[__name__], "OTA_PUBLIC_KEY_PEM", test_pem), \
                mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=tampered_download), \
                mock.patch.object(sys.modules[__name__], "get_local_fallback_dir", return_value=None), \
                mock.patch.object(time, "sleep", lambda _s: None):
            try:
                fetch_latest_firmware(sig_path / "tampered", board="esp8266")
                raise AssertionError("tampered download was flashed")
            except RuntimeError:
                pass

        unsigned_dir = sig_path / "unsigned"
        unsigned_dir.mkdir()
        (unsigned_dir / "firmware.bin").write_bytes(sig_app)
        (unsigned_dir / "version.txt").write_text(sig_ver + "\n", encoding="utf-8")
        with mock.patch.object(sys.modules[__name__], "OTA_PUBLIC_KEY_PEM", test_pem), \
                mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=OSError("offline")):
            try:
                fetch_latest_firmware(sig_path / "unsigned_out", board="esp8266", local_fallback_dir=unsigned_dir)
                raise AssertionError("unsigned local image was accepted")
            except RuntimeError:
                pass
            (unsigned_dir / "firmware.bin.sig").write_bytes(signature)
            out, ver, src = fetch_latest_firmware(sig_path / "signed_out", board="esp8266", local_fallback_dir=unsigned_dir)
            assert src == "Local" and ver == sig_ver

        with mock.patch.object(sys.modules[__name__], "OTA_PUBLIC_KEY_PEM", test_pem), \
                mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=tampered_download), \
                mock.patch.object(time, "sleep", lambda _s: None):
            try:
                fetch_latest_firmware(sig_path / "tampered_with_local", board="esp8266", local_fallback_dir=unsigned_dir)
                raise AssertionError("bundled copy used after GitHub signature failure")
            except SecurityStopError:
                pass
            assert not (sig_path / "tampered_with_local" / "firmware.bin").exists()

        def newer_remote_offline_bin(url: str, timeout: float = 15.0) -> bytes:
            if url.endswith("version.txt"):
                return b"9.9.9\n"
            if "api.github.com" in url:
                return fake_download(url, timeout)
            raise OSError("bin unavailable")

        with mock.patch.object(sys.modules[__name__], "OTA_PUBLIC_KEY_PEM", test_pem), \
                mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=newer_remote_offline_bin):
            try:
                fetch_latest_firmware(sig_path / "downgrade", board="esp8266", local_fallback_dir=unsigned_dir)
                raise AssertionError("local downgrade was accepted")
            except SecurityStopError as exc:
                assert "9.9.9" in str(exc)

        with mock.patch.object(sys.modules[__name__], "OTA_PUBLIC_KEY_PEM", test_pem), \
                mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=tampered_download), \
                mock.patch.object(sys.modules[__name__], "get_local_fallback_dir", return_value=None), \
                mock.patch.object(time, "sleep", lambda _s: None):
            try:
                fetch_firmware_set(sig_path / "auto_set")
                raise AssertionError("auto mode swallowed a security stop")
            except SecurityStopError:
                pass

    app_blob = make_blob(MIN_FIRMWARE_BYTES + 16, (0,))
    merged_blob = make_blob(
        ESP32_APP_OFFSET + MIN_FIRMWARE_BYTES + 16, (ESP32_BOOTLOADER_OFFSET, ESP32_APP_OFFSET)
    )
    cases = (
        ("esp32", False, "firmware.merged.bin", merged_blob, "0x0"),
        ("esp32", True, "firmware.bin", app_blob, "0x10000"),
        ("esp8266", False, "firmware.bin", app_blob, "0x0"),
        ("esp8266", True, "firmware.bin", app_blob, "0x0"),
    )

    with tempfile.TemporaryDirectory(prefix="light_sensor_selftest_") as tmp:
        tmp_path = Path(tmp)
        for index, (board, keep_config, bin_name, blob, offset) in enumerate(cases):
            fb_dir = tmp_path / f"fallback{index}"
            fb_dir.mkdir()
            (fb_dir / bin_name).write_bytes(blob)
            (fb_dir / "version.txt").write_text("1.0.99\n", encoding="utf-8")

            with mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=OSError("offline")), mock.patch.object(sys.modules[__name__], "ALLOW_UNSIGNED", True):
                bin_path, ver, src = fetch_latest_firmware(
                    tmp_path / f"out{index}",
                    board=board,
                    keep_config=keep_config,
                    local_fallback_dir=fb_dir,
                    log_cb=logs.append,
                )
            assert bin_path.is_file() and bin_path.name == bin_name
            assert ver == "1.0.99" and src == "Local"

            calls.clear()
            with mock.patch.object(esptool, "main", side_effect=record_call), mock.patch.object(
                sys.modules[__name__], "detect_board", return_value=(board, board.upper())
            ):
                flash_firmware("COM9", bin_path, board=board, keep_config=keep_config, log_cb=logs.append)
            base = ["--chip", board, "--port", "COM9", "--baud", "460800"]
            expected = [base + ["write-flash", "-z", offset, str(bin_path)]]
            if not keep_config:
                expected.insert(0, base + ["erase-flash"])
            assert calls == expected, calls

        invalid = (
            ("esp32", False, merged_blob[:ESP32_BOOTLOADER_OFFSET] + b"\x00" + merged_blob[ESP32_BOOTLOADER_OFFSET + 1:]),
            ("esp32", False, merged_blob[:ESP32_APP_OFFSET] + b"\x00" + merged_blob[ESP32_APP_OFFSET + 1:]),
            ("esp32", False, app_blob),
            ("esp32", True, merged_blob),
            ("esp8266", False, b"\x00" * (MIN_FIRMWARE_BYTES + 16)),
            ("esp8266", False, app_blob[:1024]),
        )
        for board, keep_config, blob in invalid:
            rejected = False
            try:
                _validate_firmware_bytes(blob, board, keep_config)
            except ValueError:
                rejected = True
            assert rejected, (board, keep_config, len(blob))

        bad_dir = tmp_path / "bad"
        bad_dir.mkdir()
        (bad_dir / "firmware.merged.bin").write_bytes(b"\x00" * len(merged_blob))
        failed = False
        with mock.patch.object(sys.modules[__name__], "_download_bytes", side_effect=OSError("offline")), mock.patch.object(sys.modules[__name__], "ALLOW_UNSIGNED", True):
            try:
                fetch_latest_firmware(tmp_path / "out_bad", local_fallback_dir=bad_dir, log_cb=logs.append)
            except ValueError:
                failed = True
        assert failed

        dummy_bin = tmp_path / "dummy.bin"
        dummy_bin.write_bytes(app_blob)

        def fake_fail(args: list[str]) -> None:
            raise SystemExit(2)

        for board in BOARD_PROFILES:
            message = ""
            with mock.patch.object(esptool, "main", side_effect=fake_fail):
                try:
                    flash_firmware("COM9", dummy_bin, board=board, log_cb=logs.append)
                except RuntimeError as exc:
                    message = str(exc)
            assert message
            assert (tr("esp32_boot_hint") in message) == (board == "esp32"), message

        peak = {"now": 0, "max": 0}
        peak_lock = threading.Lock()

        def fake_start(port, bin_path, board, keep_config, baud, events):
            def run() -> None:
                with peak_lock:
                    peak["now"] += 1
                    peak["max"] = max(peak["max"], peak["now"])
                time.sleep(0.1)
                with peak_lock:
                    peak["now"] -= 1
                if port == "COM_CRASH":
                    return
                events.put(("log", port, "fake write"))
                ok = port != "COM_BAD"
                events.put(("done", port, ok, "" if ok else "boom", {"fw_version": "9.9.9"} if ok else {}))

            job = threading.Thread(target=run, daemon=True)
            job.start()
            return job

        seen: list[tuple] = []
        multi = flash_many(
            ["COM1", "COM2", "COM3", "COM_BAD", "COM_CRASH", "COM1"],
            dummy_bin,
            max_parallel=2,
            on_event=seen.append,
            start_job=fake_start,
        )
        assert set(multi) == {"COM1", "COM2", "COM3", "COM_BAD", "COM_CRASH"}, multi
        assert all(multi[p]["ok"] for p in ("COM1", "COM2", "COM3")), multi
        assert multi["COM_BAD"]["error"] == "boom"
        assert not multi["COM_CRASH"]["ok"] and "crashed" in multi["COM_CRASH"]["error"]
        assert peak["max"] == 2, peak
        assert sum(1 for ev in seen if ev[0] == "done") == 5
        assert ("log", "COM2", "fake write") in seen

        real = flash_many(["COM_FAKE_NOPE_1", "COM_FAKE_NOPE_2"], dummy_bin, board="esp8266", keep_config=True)
        assert set(real) == {"COM_FAKE_NOPE_1", "COM_FAKE_NOPE_2"}, real
        assert not any(r["ok"] for r in real.values()), real
        assert all("crashed" not in r["error"] for r in real.values()), real

    v4 = ["Detecting chip type... ESP32", "Chip is ESP32-D0WD-V3 (revision v3.1)"]
    v5 = ["Connecting....", "Connected to ESP32 on COM5:", "Chip type:          ESP32-D0WD-V3 (revision v3.1)"]
    assert parse_chip_board(v4) == ("esp32", "ESP32-D0WD-V3")
    assert parse_chip_board(v5) == ("esp32", "ESP32-D0WD-V3")
    v5_8285 = ["Connected to ESP8266 on COM7:", "Chip type:          ESP8285N08"]
    assert parse_chip_board(v5_8285) == ("unsupported", "ESP8285N08")
    assert parse_chip_board(["Detecting chip type... ESP8266", "Chip is ESP8285H16"])[0] == "unsupported"
    assert parse_chip_board(["Connected to ESP8266 on COM7:", "Chip type:          ESP8266EX"]) == ("esp8266", "ESP8266EX")
    assert parse_chip_board(["Connected to ESP8266 on COM7:"]) == ("esp8266", "ESP8266")
    assert parse_chip_board(["Detecting chip type... ESP8266", "Chip is ESP8266EX"]) == ("esp8266", "ESP8266EX")
    assert parse_chip_board(["Detecting chip type... ESP32-S3"])[0] == "unsupported"
    assert parse_chip_board(["Connecting......"]) == ("", "")
    for found, selected, should_fail in (("esp8266", "esp32", True), ("esp32", "esp32", False), ("", "esp8266", True)):
        with mock.patch.object(sys.modules[__name__], "detect_board", return_value=(found, found.upper())):
            failed = False
            try:
                ensure_board_matches("COM9", selected, log_cb=logs.append)
            except ValueError as exc:
                failed = True
                assert "COM9" in str(exc)
            assert failed == should_fail, (found, selected)
    with mock.patch.object(sys.modules[__name__], "detect_board", return_value=("esp8266", "ESP8266EX")), mock.patch.object(
        esptool, "main", side_effect=record_call
    ):
        calls.clear()
        try:
            flash_firmware("COM9", Path(__file__), board="esp32", log_cb=logs.append)
        except ValueError:
            pass
        assert calls == [], calls

    assert board_short(AUTO_BOARD) == "ESP32 / ESP8266" and board_short("esp8266") == "ESP8266"
    assert board_name("esp32") == BOARD_PROFILES["esp32"]["name"]
    assert board_ui_label(AUTO_BOARD) and board_ui_hint(AUTO_BOARD) and board_name(AUTO_BOARD)

    def run_auto_job(detected: tuple[str, str], bins: dict[str, str]) -> tuple:
        events_q: queue.Queue = queue.Queue()
        calls.clear()
        boot = {"responded": True, "fw_version": "1.0.29", "sensor_id": "s"}
        with mock.patch.object(sys.modules[__name__], "detect_board", return_value=detected), \
                mock.patch.object(esptool, "main", side_effect=record_call), \
                mock.patch.object(sys.modules[__name__], "verify_boot_status", return_value=boot):
            _flash_job_worker("COM9", bins, AUTO_BOARD, False, 460800, events_q)
        while True:
            ev = events_q.get_nowait()
            if ev[0] == "done":
                return ev

    ev = run_auto_job(("esp8266", "ESP8266EX"), {"esp32": "missing.bin", "esp8266": __file__})
    assert ev[2] is True, ev
    base8266 = ["--chip", "esp8266", "--port", "COM9", "--baud", "460800"]
    assert calls == [base8266 + ["erase-flash"], base8266 + ["write-flash", "-z", "0x0", __file__]], calls
    ev = run_auto_job(("esp32", "ESP32-D0WD-V3"), {"esp8266": __file__})
    assert ev[2] is False and "COM9" in ev[3] and calls == [], ev
    ev = run_auto_job(("unsupported", "ESP32-S3"), {"esp32": __file__, "esp8266": __file__})
    assert ev[2] is False and "ESP32-S3" in ev[3] and calls == [], ev
    erase_q: queue.Queue = queue.Queue()
    calls.clear()
    with mock.patch.object(esptool, "main", side_effect=record_call):
        _flash_job_worker("COM9", "", AUTO_BOARD, False, 460800, erase_q, ("CHANNEL beta",), "en", True)
    erase_events = []
    while not erase_q.empty():
        erase_events.append(erase_q.get_nowait())
    assert calls == [["--chip", "auto", "--port", "COM9", "--baud", "460800", "erase-flash"]], calls
    assert erase_events[-1] == ("done", "COM9", True, "", {}), erase_events
    set_lang("en")

    def half_offline_fetch(dest_dir, board=DEFAULT_BOARD, keep_config=False, local_fallback_dir=None, log_cb=None):
        if board == "esp8266":
            raise RuntimeError("offline")
        return Path(__file__), "2.0.9", "GitHub"

    with mock.patch.object(sys.modules[__name__], "fetch_latest_firmware", side_effect=half_offline_fetch):
        bins, ver, src = prepare_firmware(Path(tempfile.gettempdir()), AUTO_BOARD, log_cb=logs.append)
    assert bins == {"esp32": str(Path(__file__))} and ver == "2.0.9 (ESP32)" and src == "GitHub", (bins, ver, src)
    with mock.patch.object(sys.modules[__name__], "fetch_latest_firmware", side_effect=RuntimeError("offline")):
        try:
            prepare_firmware(Path(tempfile.gettempdir()), AUTO_BOARD)
            raise AssertionError("auto mode without any firmware did not fail")
        except RuntimeError as exc:
            assert "ESP32" in str(exc) and "ESP8266" in str(exc), exc

    captured: list[str] = []
    with mock.patch.object(esptool, "main", side_effect=record_call):
        run_esptool_args(["version"], log_cb=captured.append)
    assert any("Hash of data verified." in line for line in captured)

    assert build_setup_commands() == []
    assert build_setup_commands("https://bot.example.com/", "Село", "beta") == [
        "SERVER https://bot.example.com", "VILLAGE Село", "CHANNEL beta"
    ]
    for bad in ("http://bot.example.com", "https://bot.example.com/api"):
        try:
            build_setup_commands(bad)
        except ValueError:
            continue
        raise AssertionError(f"accepted bad server {bad}")

    class FakeSerial:
        def __init__(self):
            self.is_open = False
            self.reply = b""

        def open(self):
            self.is_open = True

        def close(self):
            self.is_open = False

        def write(self, data):
            self.reply = b"noise\r\n[CFG] OK " + data.strip() + b"\r\n"

        def read(self, _size):
            out, self.reply = self.reply, b""
            return out

    with mock.patch.object(serial, "Serial", FakeSerial):
        provision_board("COM9", build_setup_commands("https://bot.example.com", "Село"), timeout_sec=5)

    set_lang(saved_lang)
    print("[SELF-TEST] PASS: EN/UK strings, port scoring, ESP32/ESP8266 validation, auto board detection, fallback, flash args, parallel multi-port flashing and esptool capture verified.")
    return 0


def main() -> int:
    multiprocessing.freeze_support()
    for stream in (sys.stdout, sys.stderr):
        if stream is not None and hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description="LightBotESPFlasher (ESP32 / ESP8266)")
    parser.add_argument("--self-test", action="store_true", help="Run unit self-tests without hardware")
    parser.add_argument("--cli", action="store_true", help="Run headless CLI flashing")
    parser.add_argument("--guide", action="store_true", help="Print the step-by-step flashing guide and exit")
    parser.add_argument("--allow-unsigned", action="store_true", help="Developer only: flash images without a valid signature")
    parser.add_argument(
        "--board", choices=[AUTO_BOARD, *BOARD_PROFILES], default=AUTO_BOARD,
        help="Target board; auto detects ESP32 or ESP8266 on each port (default: auto)",
    )
    parser.add_argument(
        "--port", nargs="+", help="One or more COM ports flashed in parallel (auto-detected if omitted)"
    )
    parser.add_argument("--all", action="store_true", help="CLI: flash every detected USB board in parallel")
    parser.add_argument(
        "--max-parallel",
        type=int,
        default=DEFAULT_MAX_PARALLEL,
        help=f"Max boards flashed at once (default: {DEFAULT_MAX_PARALLEL})",
    )
    parser.add_argument("--keep-config", action="store_true", help="Do not erase flash before writing")
    parser.add_argument(
        "--erase-only", action="store_true",
        help="CLI: only wipe the whole flash (firmware, Wi-Fi, keys); nothing is written",
    )
    parser.add_argument("--baud", type=int, default=460800, help="Flash baud rate (default: 460800)")
    parser.add_argument("--server", default="", help="Bot address stored on the board, e.g. https://name.onrender.com")
    parser.add_argument("--village", default="", help="Village label stored on the board")
    parser.add_argument("--channel", choices=["beta", "stable"], default="", help="OTA update channel of the board")
    parser.add_argument(
        "--lang", choices=list(LANGS), default="",
        help="Interface language: en or uk (default: last choice, otherwise the system language)",
    )
    args = parser.parse_args()
    if args.lang:
        set_lang(args.lang)
        save_lang(args.lang)
    else:
        set_lang(load_saved_lang() or detect_system_lang())
    if args.allow_unsigned:
        globals()["ALLOW_UNSIGNED"] = True

    if args.guide:
        print(guide_text())
        return 0
    if args.self_test:
        return run_self_test()
    if args.cli:
        if args.erase_only and args.keep_config:
            print("[ERROR] --erase-only and --keep-config cannot be combined")
            return 1
        try:
            setup = tuple(build_setup_commands(args.server, args.village, args.channel))
        except ValueError as exc:
            print(f"[ERROR] {exc}")
            return 1
        return run_cli_flash(
            args.port, args.keep_config, args.baud, args.board, args.all, args.max_parallel, setup, args.erase_only
        )

    app_cls = _build_gui_class(args.board, args.max_parallel, args.baud)
    app = app_cls()
    app.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
