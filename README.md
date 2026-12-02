# ESP_bot_lightning — датчики наличия 220 В (Коротич)

Прошивки, Pull-OTA и инструменты прошивки, диагностики и автотеста для датчиков света, работающих с `@KorotychLightbot` (`https://korotych-power-bot.onrender.com/api/meter`) и, по желанию, с личным Telegram-ботом.

| Платформа | Статус | Плата | Версия прошивки | Папка |
| :--- | :--- | :--- | :--- | :--- |
| **ESP32** | **Основная** | 30-pin ESP32 DOIT DevKit V1 (`ESP-WROOM-32`) | `v2.0.0` | `esp32/` |
| ESP8266 | Legacy (поддерживается) | LoLin NodeMCU v3 (ESP-12E) / Wemos D1 Mini | `v1.0.15` | `esp8266/` |

> **Важно до слияния в `main`:** новая прошивка попадает сначала в канал `beta`. Pull-OTA, веб-прошивальщик и скачивание прошивки программой берут файлы из ветки `main`. `esp32/firmware.bin`, `esp32/firmware.merged.bin` и релиз `flasher-latest` создаёт CI **только на `main`**. Из ветки `feature/**` файлы доступны лишь как артефакты GitHub Actions (см. [«Прошивка до релиза в `main`»](#прошивка-до-релиза-в-main)).

---

## Структура репозитория

```text
esp32/
├── korotych_esp32_opto/
│   ├── korotych_esp32_opto.ino     # Прошивка ESP32 v2.0.0
│   ├── secrets.h.example           # Шаблон токена и OTA URL (скопировать в secrets.h)
│   └── secrets.h                   # Локальные секреты (не коммитить!)
├── version.txt                     # Версия для Pull-OTA ESP32
├── firmware.bin                    # Только приложение, 0x10000 (публикует CI в main)
└── firmware.merged.bin             # Полный образ, 0x0 (публикует CI в main)
esp8266/
├── korotych_esp8266_opto/
│   ├── korotych_esp8266_opto.ino   # Legacy-прошивка ESP8266
│   └── secrets.h.example
├── version.txt                     # Версия для Pull-OTA ESP8266
└── firmware.bin                    # Бинарник для Pull-OTA развёрнутых NodeMCU
docs/
├── index.html                      # Веб-прошивальщик (esp-web-tools, выбор ESP32 / ESP8266)
├── manifest-esp32.json
├── manifest-esp8266.json
└── manifest.json
tools/
├── esp_flasher.py                  # Прошивальщик GUI/CLI (ESP32 / ESP8266)
├── flash_esp.bat                   # Запуск прошивальщика на Windows
├── esp_auto_tester.py              # 7-шаговый автотест по USB + HTTP + отчёт в Telegram
├── run_test.bat                    # Запуск автотестера в 1 клик
├── esp_log_grabber.py              # Выгрузка логов LittleFS по USB
└── tester_secrets.json.example     # Шаблон токена бота отчётов
.github/workflows/
├── build-esp32.yml                 # Сборка ESP32, merged-образ, публикация OTA в main
├── build-esp8266.yml               # Сборка ESP8266, публикация OTA в main
└── build-flasher-exe.yml           # Сборка LightBotESPFlasher.exe, релиз flasher-latest
.agents/                            # Схемы, HTML/MD-гайды, наборы для передачи, HANDOFF.md
```

## Документация ESP32

| Файл | Для чего |
| :--- | :--- |
| [`ESP32_Wiring_Diagram.svg`](.agents/ESP32_Wiring_Diagram.svg) | Схема подключения со всеми 30 пинами |
| [`ESP32_Wiring_Guide.html`](.agents/ESP32_Wiring_Guide.html) | Монтаж, пайка / Dupont, электробезопасность |
| [`ESP32_NoSolder_Dummy_Guide.html`](.agents/ESP32_NoSolder_Dummy_Guide.html) | Первый запуск без пайки для новичка |
| [`ESP32_Test_Guide.md`](.agents/ESP32_Test_Guide.md) / [`.html`](.agents/ESP32_Test_Guide.html) | Ручная проверка и диагностика |
| [`ESP32_AutoTester_Guide.md`](.agents/ESP32_AutoTester_Guide.md) / [`.html`](.agents/ESP32_AutoTester_Guide.html) | Автотест с ПК |
| [`Инструкция_прошивки_ESP32.html`](.agents/Korotych_ESP32_Flasher_Kit/Инструкция_прошивки_ESP32.html) | Инструкция для конечного пользователя |

HTML и SVG открываются локально в браузере.

> Папка `.agents/` указана в `.gitignore`, поэтому эти файлы существуют только в локальной копии: на GitHub ссылки на них не откроются. Передавайте их отдельно. `ESP32_Wiring_Guide.html` берёт схему из соседнего SVG — отправляйте оба файла вместе.

---

## Подключение ESP32 (30-pin DOIT DevKit V1)

Положите плату **антенной вверх, Micro-USB вниз**. Кнопка **`EN`** слева от USB, **`BOOT`** справа. Синий светодиод — на `D2` (`GPIO2`). USB-UART обычно `CP2102`, `CH340` или `CH9102`.

| № сверху | Левый ряд | Правый ряд |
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
| 11 | `D14` | **`D4`** — кнопка портала (опц.) |
| 12 | `D12` | `D2` — синий LED |
| 13 | **`D13`** — вход 220 В | `D15` |
| 14 | **`GND`** | `GND` |
| 15 | `VIN` (5 В) | **`3V3`** |

| Сигнал в прошивке | GPIO | Пин | Режим |
| :--- | :--- | :--- | :--- |
| `PIN_OPTO` — выход оптопары | `GPIO13` | `D13` | `INPUT_PULLUP`, активный `LOW` |
| `PIN_RESET_CFG` — портал Wi-Fi | `GPIO4` | `D4` | `INPUT_PULLUP`, активный `LOW`, удержание ≥ 5 сек |
| `PIN_BOOT_BTN` — то же самое | `GPIO0` | кнопка `BOOT` | удержание ≥ 5 сек на работающей плате |
| `PIN_LED` — индикатор | `GPIO2` | `D2` (на плате) | активный `HIGH`: горит при 220 В, мигает при OTA, 3 вспышки при старте портала |

### Тест без пайки: `D13` + `GND`

На **левом** ряду `D13` (3-й снизу) и `GND` (2-й снизу, прямо над `VIN`) стоят вплотную, а `3V3` находится на другой стороне платы (правый нижний угол).

1. Замкните `D13 ↔ GND` на 4+ сек → LED горит, статус **«220 В ЕСТЬ»**.
2. Разомкните на 11+ сек → LED гаснет, **«220 В НЕТ»**.
3. Размыкание короче 10 сек статус менять не должно: пропадание 50 Гц должно длиться 10 сек, а появление 3 сек. Такие короткие провалы пишутся в `/diag.log` как `Glitch` и уходят в бот полями `glitch_count` и `last_glitch_ms`.
4. После «220 В НЕТ» датчик минуту повторяет отчёт каждые 10 сек, чтобы бот быстро набрал подряд идущие OFF-отчёты.

> **Никогда не замыкайте `3V3 ↔ GND` и `VIN ↔ GND`.** `VIN` стоит сразу под `GND`: надёжнее надеть перемычку Dupont «мама-мама» точно на `D13` и `GND`, чем касаться пинцетом.

### Модуль оптопары 220 В (`PC817` / `LTV-814`)

| Модуль | Куда |
| :--- | :--- |
| `L` / `N` (высоковольтная сторона) | розетка **до ИБП** роутера |
| `OUT` (коллектор / `S`) | `D13` |
| `GND` | `GND` (левый ряд, под `D13`) |
| `VCC` (если есть на выходной стороне) | `3V3` (правый нижний пин), **не 5 В** |

- **Питание ESP32:** `5 В` от ИБП роутера по Micro-USB **или** `VIN` + `GND` (что-то одно).
- Выход модуля должен **притягивать `D13` к `GND`** при наличии 220 В.
- Используйте только готовый модуль с изоляцией. Микросхему `PC817` нельзя подключать к 220 В напрямую.
- ⚠ **Сторона `L/N` смертельно опасна.** Не прикасайтесь к ней при включённой вилке, монтируйте только в закрытом диэлектрическом корпусе.

---

## Прошивка

### 1. Из браузера (Web Serial)

`docs/index.html` на базе `esp-web-tools`; адрес после включения GitHub Pages: `https://ancenter912-oss.github.io/ESP_bot_lightning/`. Chrome или Edge на ПК → вкладка **ESP32** или **ESP8266** → «Прошить из браузера» → выбрать COM-порт.

Это режим **чистой установки**: образ ESP32 `firmware.merged.bin` пишется с `0x0` и перекрывает область NVS, где лежат настройки Wi-Fi. Для обновления с сохранением Wi-Fi используйте программу.

### 2. Программа для Windows

[`LightBotESPFlasher.exe`](https://github.com/ancenter912-oss/ESP_bot_lightning/releases/download/flasher-latest/LightBotESPFlasher.exe) (Python не нужен) или из репозитория:

```powershell
tools\flash_esp.bat
tools\flash_esp.bat --cli --board esp32 --port COM5
tools\flash_esp.bat --cli --board esp32 --port COM5 --keep-config
python tools/esp_flasher.py --board esp32
```

**Несколько плат через USB-хаб (параллельно).** В программе: подключите платы в хаб → «Прошить все USB-платы» (или выделите строки в таблице → «Прошить выделенные»). Галочка «Автоматически прошивать каждую новую плату» включает конвейер: каждая воткнутая плата прошивается сразу, не дожидаясь остальных. Поле «Одновременно прошивать до N плат» ограничивает нагрузку на хаб (по умолчанию 8). Статус каждой платы — в колонке «Статус», строки журнала помечены `[COMx]`.

```powershell
tools\flash_esp.bat --cli --board esp32 --all
tools\flash_esp.bat --cli --board esp8266 --port COM4 COM5 COM6 --max-parallel 3
```

Каждая плата шьётся в отдельном процессе, поэтому ошибка одной не останавливает остальные; код выхода CLI — `1`, если упала хотя бы одна. Если хаб без внешнего питания и платы отваливаются на записи — уменьшите `--max-parallel` или `--baud 230400`.

| Режим ESP32 | Что делает | Файл и адрес |
| :--- | :--- | :--- |
| Чистая прошивка (по умолчанию) | `erase-flash` + запись | `esp32/firmware.merged.bin` → `0x0` |
| «Сохранить настройки Wi-Fi и Telegram» | без стирания, Wi-Fi и LittleFS остаются | `esp32/firmware.bin` → `0x10000` |

Программа сначала скачивает прошивку из `main`, а если это не удалось — берёт локальный файл из папки `esp32/`.

> **Кнопка `BOOT`:** если запись зависла на `Connecting...`, удерживайте `BOOT` 1–2 сек и отпустите, когда начнётся стирание или запись.

> **После обновления с сохранением настроек проверьте `fw_version` командой `STATUS`.** Если плата раньше обновлялась по OTA, она может загружаться из второго OTA-раздела, и запись в `0x10000` не сменит версию (сценарий на железе не проверен). В этом случае сделайте чистую прошивку.

Драйверы: [CP210x](https://www.silabs.com/developers/usb-to-uart-bridge-vcp-drivers) · [CH340](https://www.wch-ic.com/downloads/CH341SER_EXE.html) · [CH9102](https://www.wch-ic.com/downloads/CH343SER_EXE.html). Нужен USB-кабель **с линиями данных**.

### Какая прошивка попадает на плату и как она проверяется

Подробная инструкция по программе: [`tools/README.md`](tools/README.md).

- Программа и `--cli` всегда берут самую свежую прошивку с GitHub: сначала узнают SHA последнего коммита `main`, затем скачивают `version.txt`, `firmware.bin` и `firmware.bin.sig` из этого коммита, так что файлы всегда согласованы.
- Перед прошивкой проверяется подпись `firmware.bin.sig` (публичный ключ встроен в программу). Подделанный или повреждённый образ не прошивается.
- В `.exe` встроена базовая прошивка, она нужна только без интернета. После запуска плата сама обновится по воздуху (OTA).
- Свою непрошитую CI-сборку можно прошить только с флагом `--allow-unsigned` (для разработчика).
- Пошаговая инструкция: кнопка в окне программы, `python tools/esp_flasher.py --guide` и блок на веб-странице.
- Ключ подписи создаётся один раз командой `python tools/ota_keys.py setup`; приватный ключ хранится вне репозитория и в секрете `OTA_SIGNING_KEY`.

### Прошивка до релиза в `main`

1. Отправьте ветку в GitHub и дождитесь workflow **Build ESP32 Firmware**.
2. Скачайте артефакт `esp32-firmware-bin`.
3. Положите файлы в `esp32/` под новыми именами:
   - `korotych_esp32_opto.ino.merged.bin` → `firmware.merged.bin`
   - `korotych_esp32_opto.ino.bin` → `firmware.bin`
4. Запустите `tools\flash_esp.bat --cli --board esp32 --port COM5`. Скачивание из `main` завершится ошибкой, и программа возьмёт локальный файл. Проверьте это по строке `Используется локальная прошивка`.

### 3. Arduino IDE 2.x

1. Скопируйте `esp32/korotych_esp32_opto/secrets.h.example` → `secrets.h`.
2. Additional boards manager URL: `https://espressif.github.io/arduino-esp32/package_esp32_index.json`.

| Параметр | Значение |
| :--- | :--- |
| Core | `esp32@2.0.17` |
| Board | `DOIT ESP32 DEVKIT V1` (или `ESP32 Dev Module`) |
| Partition Scheme | `Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS)` |
| Библиотеки | `WiFiManager@2.0.17`, `ArduinoJson@7.3.0` |

Если в меню платы `DOIT ESP32 DEVKIT V1` нет выбора Partition Scheme, выберите `ESP32 Dev Module`. Разметку не меняйте: от неё зависят OTA и LittleFS.

---

## Первичная настройка: Captive Portal

1. Новая (чистая) плата поднимает сеть **`Korotych-Light-Setup`** (таймаут 300 сек, затем перезагрузка). ESP8266: первый пароль сети — `adminadmin`, при настройке нужно задать свой (от 8 символов); полный сброс возвращает `adminadmin`. ESP32 пока использует `PORTAL_PASSWORD` из секрета репозитория.
2. Подключитесь с телефона; если страница не открылась — `http://192.168.4.1`.
3. **Configure WiFi** → сеть **2.4 ГГц** → пароль.
4. Заполните поля:
   - улица / точка датчика;
   - токен личного бота и Chat ID (по желанию);
   - токен посёлка `X-Meter-Token` (по желанию).
5. **Save**.

Без токена посёлка датчик раз в 90 сек запрашивает сопряжение (`/api/sensor/pair`) и получает токен после одобрения администратором в `@KorotychLightbot`.

**Открыть портал повторно:** на работающей плате удерживайте `BOOT` или замкните `D4 ↔ GND` на 5 сек и отпустите. Кнопку или перемычку нужно отпустить после 5–15 сек; отпускание после 15 сек делает полный сброс (Wi-Fi, токены, ключ, адрес бота). Замкнутый при старте `D4` тоже открывает портал. Не держите `BOOT` в момент подачи питания — это режим загрузчика. Если Wi-Fi уже сохранён, а роутер недоступен при старте, плата не открывает портал, а переподключается сама.

---

## Диагностика

| Канал | Команды |
| :--- | :--- |
| HTTP (та же сеть) | `http://<IP>/status` — сводка, `http://<IP>/diag` — файл `<sensor_id>_diag.txt`, `http://<IP>/clear` — очистка |
| Serial `115200` | `STATUS`, `DUMP`, `CLEAR`, `REBOOT`, `SERVER <https://…\|default>`, `VILLAGE <название>`, `CHANNEL beta\|stable` |
| USB в файл | `python tools/esp_log_grabber.py --port COM5` (`--live` — непрерывная запись) |

Логи хранятся в LittleFS: `/diag.log` + `/diag.prev.log`, по 32 КБ.

| Норма памяти ESP32 | PASS | FAIL |
| :--- | :--- | :--- |
| `heap_now` | ≥ 100 КБ | < 50 КБ |
| `max_block_now` (`max_alloc`) | ≥ 60 КБ | < 32 КБ |
| `frag_now` | ≤ 25% | > 45% |

Между PASS и FAIL — `WARN`. Это пороги автотестера; на реальной плате `v2.0.0` они пока не откалиброваны.

**Pull-OTA:** проверка через 60 сек после старта, затем каждые 6 часов, а также по запросу сервера. Источник — `main/<платформа>/version.txt` и `firmware.bin`; устанавливается только более новая версия. CI на `main` публикует сборку в `<платформа>/beta/`; в основной канал её переносит ручной workflow «Promote beta firmware to stable». ESP32 откатывается, если новая прошивка не смогла связаться с сервером обновлений.

**Software WDT:** перезагрузка при свободной куче < 32 000 Б, при отсутствии Wi-Fi 5 минут или без успешной отправки в посёлок 10 минут (при подключённом Wi-Fi и настроенном токене).

## Автотестер

```powershell
tools\run_test.bat
python tools/esp_auto_tester.py --board esp32 --port COM5 --cycles 5
python tools/esp_auto_tester.py --self-test
```

Тестер проводит 7 шагов: связь и память, HTTP, появление и пропадание 220 В, фильтр помех, стресс-тест, `DUMP`. На ESP32 все замыкания — `D13 ↔ GND`. Для отправки отчёта в `@korotych_dev_bot` скопируйте `tools/tester_secrets.json.example` → `tools/tester_secrets.json`. Подробнее — в [гайде](.agents/ESP32_AutoTester_Guide.md).

---

## ESP8266 (legacy)

Папка `esp8266/` остаётся **активной для Pull-OTA уже установленных датчиков NodeMCU**. Не удаляйте и не перемещайте `esp8266/firmware.bin` и `esp8266/version.txt`. `tools/` и `docs/` поддерживают обе платформы.

| Сигнал | NodeMCU / D1 Mini |
| :--- | :--- |
| Выход оптопары | `D5` (`GPIO14`), активный `LOW` |
| Портал Wi-Fi | `D6` (`GPIO12`) или `FLASH`: отпустить после 5 сек; после 15 сек — полный сброс |
| LED | `D4` (`GPIO2`), активный `LOW` |
| Тест без пайки (NodeMCU v3) | `D5` ↔ `G` — 8-й и 7-й сверху в правом ряду; не задевайте `3V` |

- Прошивка: `tools\flash_esp.bat --cli --board esp8266 --port COM4` или веб-прошивальщик (вкладка ESP8266). Файл `esp8266/firmware.bin` → `0x0`.
- Arduino IDE: `esp8266@3.1.2`, `NodeMCU 1.0 (ESP-12E Module)`, `4MB (FS:1MB OTA:~1019KB)`.
- Тест: `python tools/esp_auto_tester.py --board esp8266`.
- Гайды: `.agents/ESP8266_*`.

Прошивки ESP32 и ESP8266 **не взаимозаменяемы**.
