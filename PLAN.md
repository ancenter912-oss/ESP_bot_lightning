# PLAN: Датчик «свет есть/нет» + PZEM-004T v3 на ESP32-C3 Super Mini и XIAO ESP32-C6

## Цель
Одна прошивка `3.0.x` для двух плат: Tenstar ROBOT ESP32-C3 Super Mini и Seeed XIAO ESP32-C6.
- Оптопара определяет, есть ли свет.
- PZEM-004T v3 по UART (Modbus-RTU, 9600 бод) измеряет сеть.
- OTA с подписью обязательна.
- Нужны схемы распиновки и пайки, а также прошивальщик: Rust `.exe` и веб-версия.

## Решения (утверждены пользователем 2026-12-17)
- **Пересмотр 2026-12-17 (только PZEM + питание TTL от 3V3):** оптопара полностью убрана из `esp32cx` (`PIN_OPTO` удалён). Наличие света и телеметрия определяются только по PZEM-004T v3 (`pzem_ok` + `V >= 80 В` 3 с подряд на включение; молчание ≥ 3 чтений или `V < 80 В` 10 с подряд на выключение; `PZEM_SILENT_POLL_MS = 2000`, `SENSOR_SOURCE = "ESP32-PZEM"`). Пин `5V` у PZEM запитывается напрямую от `3V3` платы — делитель `R1/R2` убран (у PZEM внутренний pull-up 1 кОм на TX и светодиод через `R8 = 1 кОм` на RX), линии TX/RX идут напрямую на 3,3 В; при молчании конкретного экземпляра на 3,3 В — мод `R8` (1 кОм параллельно поверх `R8` или замена на 470–510 Ом). Старые прошивки (`esp32/`, `esp8266/`, `esp32c6/`) не трогаем.
- Датчик напряжения: PZEM-004T v3 вместо ZMPT101B. Скетч на ZMPT101B (`esp32c6/light_sensor_esp32c6_opto/`) не трогаем.
- Телеметрия: всё, что отдаёт PZEM: напряжение, ток, мощность, энергия, частота, коэффициент мощности.
- Основа: новая ветка `feature/c3-xiao-pzem` от `feature/esp32c6-sensor` (`75bcde0`), в неё сразу вливается свежий `main`. Один скетч `esp32cx/light_sensor_esp32cx_pzem/`, распиновка в `board_pins.h`.
- Ключи плат: `esp32c3` и `esp32c6xiao`. У каждой платы свои OTA-пути (`esp32c3/`, `esp32c6xiao/`), свой манифест и своя строка `board` в payload. Захардкоженное `doc["board"] = "esp32"` убрать.
- Версии: `FW_VERSION` начинается с `3.0.0`, нумерация общая для обеих плат.
- Питание:
  - Основное: USB-зарядка 5 В → USB-C платы.
  - PZEM: VCC от пина `5V` платы. Сигнал PZEM TX идёт на RX платы через делитель, ESP TX на PZEM RX подключается напрямую.
  - Резерв: павербанк или мини-UPS на 5 В, на схеме показан пунктиром как вариант.
- Прошивальщик: Rust (`tools/esp32_flasher_rs`) и веб (`docs/`). Плату пользователь выбирает вручную. Тип чипа (C3 или C6) проверяется перед записью.
- Старый `PLAN.md` (миграция на ESP32 и Handoff) полностью заменяется этим планом, история остаётся в git.

## Найдено при разведке (2026-12-17)
- В `feature/esp32c6-sensor` нет 8 коммитов из `main`, среди них `05610b5`, `aeb65f8` (исправления по ревью, возврат публичного OTA с GitHub) и `ae90907` (`tools/build_local.py`). Поэтому в I0 сначала влить `main`. Ожидается конфликт в `promote-firmware.yml`.
- Адрес OTA берётся из `secrets.h`. В `main` это `raw.githubusercontent.com/.../main/<board>/...`, то есть прямой GitHub. Значит, `ALLOWED_BOARDS` в `korotych-power-bot/app/ota_proxy.py:12` OTA не блокирует; это нужно только для приватного режима через прокси.
- Сервер: `korotych-power-bot/api/schemas.py` `TelemetrySample {t:int, v:float 0..400}`, Pydantic по умолчанию отбрасывает лишние поля молча. Новые поля сэмпла (`i`, `p`, `e`, `f`, `pf`) безопасны для текущего сервера, но не сохраняются, пока его не доработают (I7).
- CLI Antigravity не установлен (`%LOCALAPPDATA%\agy\bin\agy.exe` отсутствует), есть только IDE. Итерации делает Claude.
- Тулчейн `C:\Users\POUL\esp-build` отсутствует.

## Факты о платах (сверить с первоисточниками в I0, до этого [НЕ ПРОВЕРЕНО])
- XIAO ESP32-C6:
  - D0..D10 = GPIO0, 1, 2, 21, 22, 23, 16, 17, 19, 20, 18.
  - UART: D6 = GPIO16 (TX), D7 = GPIO17 (RX).
  - User LED на GPIO15, горит при низком уровне.
  - RF-переключатель: GPIO3 `WIFI_ENABLE`, GPIO14 `WIFI_ANT_CONFIG`.
  - BOOT на GPIO9.
- ESP32-C3 Super Mini:
  - Выведены GPIO0–10, 20, 21.
  - LED на GPIO8, горит при низком уровне.
  - BOOT на GPIO9. GPIO2, 8 и 9 — strapping, под оптопару и UART их не брать.
  - USB — встроенный USB-Serial-JTAG.
  - Известная проблема: Wi-Fi нестабилен на полной мощности передатчика.
- PZEM-004T v3:
  - TTL-сторона питается от 5 В, выход TX подтянут к 5 В.
  - Делитель 1 кОм / 2 кОм (номиналы проверить на стенде).
  - При пропаже сети PZEM молчит.
- Флеш у обеих плат 4 МБ. Схема разделов обязана сохранить два OTA-слота.

## Iterations

### [x] I0 — Ветка, слияние с main, тулчейн, факты о платах (opus)
Scope Lock: `PLAN.md` (заменяется этим файлом), `.github/workflows/promote-firmware.yml` (только разрешение конфликта слияния), `esp32cx/docs/board_facts.md` (новый); вне репозитория — `C:\Users\POUL\esp-build\`.
Gate:
- `git branch --show-current` = `feature/c3-xiao-pzem`.
- `git merge-base --is-ancestor main HEAD` и `... 75bcde0 HEAD`: оба exit 0.
- `arduino-cli core list` показывает `esp32:esp32 3.3.13`; `arduino-cli lib list` показывает `PZEM-004T-v30` с закреплённой версией.
- grep `boards.txt` подтверждает FQBN C3 (`CDCOnBoot=cdc`) и `XIAO_ESP32C6`, а также наличие у обеих схемы разделов с двумя OTA-слотами.
- grep `variants/XIAO_ESP32C6/` показывает, управляет ли ядро GPIO3/GPIO14 само (`initVariant`).
- В `board_facts.md` у каждого пина указан URL первоисточника.
Steps:
1. `git status`: неотслеживаемые `tomzn_tob9_vap/` и `ota_public — копия.pem` переключение не затрагивает.
2. `git checkout -b feature/c3-xiao-pzem feature/esp32c6-sensor`, `git merge main`, разрешить конфликты.
3. Заменить `PLAN.md` содержимым этого файла и удалить `PLAN_C3_XIAO.md`.
4. Восстановить `C:\Users\POUL\esp-build` (arduino-cli, core 3.3.13, библиотека `PZEM-004T-v30` от mandulaj), только из официальных индексов. Путь и FQBN сверить с `tools/build_local.py`.
5. Собрать факты в `board_facts.md`. Расхождения с разделом «Факты» вынести пользователю.
Budget: M
Evidence (2026-12-17):
- Ветка `feature/c3-xiao-pzem`; `merge-base --is-ancestor` main и 75bcde0 → exit 0. `git merge main` прошёл без конфликтов, `promote-firmware.yml` не менялся.
- Тулчейн: `C:\Users\POUL\esp-build\bin\arduino-cli.exe` 1.6.0 (sha256 сверен), конфиг `C:\Users\POUL\esp-build\arduino-cli.yaml`. `core list` → esp32:esp32 3.3.13. `lib list` → `PZEM004Tv30` 1.2.1 (так называется в индексе, автор mandulaj).
- ~~Разделы `default` (app 1 310 720 байт)~~ — образ 3.0.0 не помещается (C3 106%, XIAO 105%). **Решение пользователя 2026-12-17: `min_spiffs` для обеих плат.**
- FQBN C3: `esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs`.
- FQBN XIAO: `esp32:esp32:XIAO_ESP32C6:CDCOnBoot=cdc` + `--build-property build.partitions=min_spiffs --build-property upload.maximum_size=1966080` (в меню XIAO нет `min_spiffs`). Без этого override первая прошивка по кабелю запишет `default`, и через OTA таблицу разделов уже не поменять — только перешивка по USB. Override обязателен в CI, `build_local.py` и манифестах прошивальщиков (I3–I5).
- Разделы `min_spiffs`: app0 `0x10000`, app1 `0x1F0000`, оба по 0x1E0000 = 1 966 080 байт; LittleFS 128 КБ.
- Ядро XIAO само ставит GPIO3=LOW (RF вкл.) и GPIO14=LOW (встроенная антенна) в `variant.cpp` `initVariant()` до `setup()`. В I1 пункт 3 сводится к необязательному переключению на внешнюю антенну.
- Расхождения с «Фактами» (подробно в `esp32cx/docs/board_facts.md`): полярность светодиодов обеих плат не подтверждена; список выведенных GPIO у C3 и BOOT=GPIO9 подтверждены только картинкой и esptool docs; нестабильность Wi-Fi C3 без первоисточника; GPIO8 на C3 должен быть HIGH только в режиме загрузчика; 5 В PZEM питает только оптопары TTL.
- Для I3, `tools/build_local.py`: arduino-cli ищется только в PATH и `C:\Program Files\Arduino CLI\`; `compile` вызывается без `--config-file`; `find_boot_app0` смотрит только в `%LOCALAPPDATA%\Arduino15`; в `BOARDS` нет C3/C6; merge-bin захардкожен `--chip esp32` и загрузчик по 0x1000 (у C3/C6 0x0); ядро esp8266 не установлено. Обход без правки: `ARDUINO_CONFIG_FILE=C:\Users\POUL\esp-build\arduino-cli.yaml` и `esp-build\bin` в PATH.
- NOT VERIFIED: тестовая компиляция (будет в I1), PDF-даташиты Espressif (взяты HTML-страницы), номиналы делителя PZEM (нужен стенд). Ревью не требуется: изменён только документ.

### [x] I1 — Скетч на две платы и распиновка (opus)
Scope Lock: `esp32cx/light_sensor_esp32cx_pzem/{light_sensor_esp32cx_pzem.ino, board_pins.h, ota_pubkey.h, tls_roots.h, secrets.h.example}` (новые), `.gitignore`.
Gate:
- `arduino-cli compile` для обеих FQBN, exit 0. Размер образа меньше OTA-слота (цифры в отчёте).
- grep `analogReadMilliVolts|ZMPT|PIN_VOLTAGE` = 0.
- grep `doc\["board"\]` даёт только `BOARD_ID`.
- `secrets.h.example` указывает OTA на `.../main/esp32c3/` и `.../main/esp32c6xiao/`.
Steps:
1. Взять C6-скетч после слияния с `main` и удалить ZMPT101B.
2. `board_pins.h`: ветки по `CONFIG_IDF_TARGET_ESP32C3` и `ARDUINO_XIAO_ESP32C6`; `BOARD_ID`, `PIN_OPTO`, `PIN_PZEM_RX`, `PIN_PZEM_TX`, `PIN_LED`, `LED_ACTIVE_LOW`.
3. XIAO: инициализировать RF-переключатель, только если этого не делает ядро. Выбор антенны вынести в настраиваемую константу.
4. C3: мощность передатчика Wi-Fi вынести в настраиваемую константу (стартовое значение `WIFI_POWER_8_5dBm`).
5. Указать `FW_VERSION "3.0.0"`.
Budget: L
Evidence (2026-12-17):
- Компиляция с FQBN `min_spiffs` из I0: C3 exit 0, 1 401 489 / 1 966 080 байт (71%); XIAO exit 0, 1 376 589 / 1 966 080 байт (70%). В `partitions.csv` сборок по два слота 0x1E0000.
- grep `analogReadMilliVolts|ZMPT|PIN_VOLTAGE` = 0. `doc["board"]` = `BOARD_ID`, одна строка. `secrets.h.example`: OTA `.../main/esp32c3/` и `.../main/esp32c6xiao/`. `secrets.h` игнорируется (`.gitignore:2`).
- `board_pins.h`:
  - C3: `PIN_OPTO=10`, `PIN_PZEM_RX=20`, `PIN_PZEM_TX=21`, `PIN_RESET_CFG=7`, `PIN_LED=8`, `LED_ACTIVE_LOW=true`, `WIFI_TX_POWER_LIMIT=true`, `WIFI_TX_POWER=WIFI_POWER_8_5dBm`.
  - XIAO: `PIN_OPTO=23` (D5), `PIN_PZEM_RX=17` (D7), `PIN_PZEM_TX=16` (D6), `PIN_RESET_CFG=22` (D4), `PIN_LED=15`, `LED_ACTIVE_LOW=true`, `WIFI_EXTERNAL_ANTENNA=false`.
  - Внешняя кнопка сброса Wi-Fi на C3 GPIO7 и XIAO D4 утверждена пользователем; BOOT, удержанный 5 с, тоже работает.
- `g_mainsVolts = 0` до I2: тревога, телеметрия и live-сообщение при нуле выходят раньше.
- Для I2: консоль и panic IDF идут в UART0 (C3: TX GPIO21; XIAO: GPIO16/17 — стандартные пины UART0). PZEM подключать только через `HardwareSerial(1)` на этих пинах, никогда через `Serial0`.
- `.gitignore`: исключения `*.bin` для `esp32c3/` и `esp32c6xiao/`, чтобы OTA-workflow могли добавлять образы.
- Вне репозитория в `esp-build` поставлены ArduinoJson 7.3.0 и WiFiManager 2.0.17 (те же версии, что в CI).
- Review (reviewer, opus): Blocker 0. Major 1 — схема разделов в плане, исправлено в Evidence I0. Minor 2 — комментарий про UART и `.gitignore`, исправлены. После исправления C3 пересобран, exit 0.
- NOT VERIFIED: железо (полярность LED, мощность Wi-Fi C3 8.5 dBm, внешняя антенна XIAO, выбранные пины); XIAO не пересобран после правки комментариев.

### [x] I2 — PZEM-004T v3 и телеметрия [REVIEW] (opus)
Scope Lock: `esp32cx/light_sensor_esp32cx_pzem/light_sensor_esp32cx_pzem.ino`, `board_pins.h`.
Gate:
- Обе FQBN компилируются, exit 0.
- Расчёт худшего случая payload (120 сэмплов со всеми полями) укладывается в буфер; цифры в отчёте.
- Сэмпл: `{t, v, i, p, e, f, pf}`. Поля `t` и `v` совпадают со схемой сервера `TelemetrySample` (`v` в пределах 0..400).
- `review` без Blocker/Major.
Steps:
1. Работа с PZEM через `HardwareSerial(1)` на пинах из `board_pins.h`. Интервал опроса и таймаут — настраиваемые константы.
2. Если PZEM молчит, сэмпл не добавляется, а в meter-payload уходит `pzem_ok:false`. Состояние света определяется только оптопарой.
3. Показать значения PZEM на диагностической странице платы.
Budget: L
Evidence (2026-12-17):
- Компиляция `min_spiffs` (FQBN из I0): C3 exit 0, 1 424 407 / 1 966 080 (72%); XIAO exit 0, 1 402 175 / 1 966 080 (71%).
- PZEM: `new PZEM004Tv30(Serial1, PIN_PZEM_RX, PIN_PZEM_TX)` в `setup()`. `pollPzem()` сначала вычищает `Serial1`, потом запрашивает `voltage()` (одно чтение Modbus на опрос, остальные геттеры берут кэш библиотеки 200 мс). При первом NAN опрос прерывается. Каждое значение проходит `isfinite`, `v` ограничено 0..400, энергия в кВт·ч.
- Молчание PZEM считается по числу неудачных чтений подряд, а не по времени. Сэмпл `{t,v,i,p,e,f,pf}` (ino:2125–2131) пишется только при свежем ответе. При молчании в meter-payload уходит `pzem_ok:false`, а `mainsVolts()` = 0. Свет определяет только оптопара.
- Изменение поведения: во время отключения на графике сервера разрыв, а не точки v=0.
- Худший случай payload: 120 сэмплов = 9 912 Б, верхняя граница 11 592 Б. Лимит сервера 32 768 Б (`korotych-power-bot/api/app.py:205`), `max_length=120` (`api/schemas.py:256`).
- Буферы: `METER_PAYLOAD_BYTES` 512→640 (худший случай 508 Б), `STATUS_SUMMARY_BYTES` 1024→1280 (худший 1 237 Б).
- Inspector: `PZEM_POLL_MS=1000`, `PZEM_SILENT_POLL_MS=5000`, `PZEM_SILENT_FAILS=3`, `PZEM_MAX_AMPS=100`, `PZEM_MAX_WATTS=23000`, `PZEM_MAX_KWH=999999`, `PZEM_MAX_HZ=99.9`, `PZEM_MAX_PF=1.0` (ino:65–72). `READ_TIMEOUT` 100 мс зашит в библиотеку: молчащий PZEM блокирует `loop()` на 100 мс раз в 5 с.
- `/status`: строки `pzem_ok` (давность ответа, счётчики ok/fail) и `pzem_last` (V, A, W, kWh, Hz, pf).
- Review (reviewer, opus):
  - Раунд 1: Major — не очищался буфер `Serial1`, и один мусорный байт навсегда сдвигал кадры. Исправлено в ino:2039.
  - Раунд 2: Blocker 0, Major 0, Minor 0.
- Для I7: `/api/meter` разбирается как dict, `pzem_ok` безопасен. Сервер уже принимает `voltage` в `/api/meter` (`app.py:486`), прошивка его не шлёт.
- NOT VERIFIED: железо (ответы PZEM, делитель, UART1 на 20/21 и 16/17, восстановление после помех); куча на устройстве (`JsonDocument` около 14–15 КБ плюс строка до 11.6 КБ); сохранение новых полей сервером.

### [x] I3 — OTA: сборка в CI, подпись, промоут [REVIEW] (opus)
Scope Lock: `.github/workflows/build-esp32cx.yml` (новый), `.github/workflows/promote-firmware.yml`, `esp32c3/beta/version.txt`, `esp32c6xiao/beta/version.txt` (новые), `tools/build_local.py`, `tools/ota_keys.py`.
Gate:
- `yaml.safe_load` проходит для обоих workflow.
- `build_local.py` собирает и подписывает обе платы, `ota_keys.py` проверяет подпись (verify OK).
- Образ для другой платы отклоняется: проверка chip id в заголовке ESP-IDF и разные OTA-пути по `BOARD_ID`. Подтверждается чтением кода, на железе [НЕ ПРОВЕРЕНО].
- `review` без Blocker/Major.
Steps:
1. Workflow с matrix из двух FQBN по образцу `build-esp32c6.yml`, публикация в `esp32c3/beta/` и `esp32c6xiao/beta/`.
2. Добавить ключи плат в `promote-firmware.yml`.
3. Подпись тем же ключом. Секреты в репозиторий не попадают.
Budget: M
Evidence (2026-12-17):
- `build-esp32cx.yml`:
  - matrix из `esp32c3` и `esp32c6xiao`, FQBN `min_spiffs` из I0; у XIAO override;
  - ядро 3.3.13, библиотеки `PZEM004Tv30@1.2.1`, ArduinoJson 7.3.0, WiFiManager 2.0.17;
  - в CI проверяется: chip_id (5 у C3, 13 у C6), загрузчик по 0x0, два слота по 1 966 080;
  - один publish-job подписывает обе платы и делает один коммит `[skip ci]`; ключ удаляется через `trap EXIT`, файл создаётся с `umask 077`.
- `promote-firmware.yml`: в options и case добавлены `esp32c3` и `esp32c6xiao`, манифесты под проверкой `-f`. `esp32c3/beta/version.txt` и `esp32c6xiao/beta/version.txt` содержат `3.0.0`.
- `tools/build_local.py`:
  - версия ядра закреплена за платой: esp32 2.0.17, esp8266 3.1.2, C3/XIAO 3.3.13; без нужной версии сборка отказывает;
  - `all --publish` с пропущенной платой завершается с ошибкой;
  - arduino-cli ищется в PATH, затем в `esp-build\bin`, затем в Program Files; передаётся `--config-file`;
  - merge-bin своя для каждого чипа: esp32 по 0x1000, C3/C6 по 0x0;
  - chip_id проверяется до подписи; флаг `--sign` подписывает без публикации;
  - перед сборкой удаляются старые выходные файлы; локальный `secrets.h` возвращается байт в байт в `finally`.
- `tools/ota_keys.py`: `esp32cx/.../ota_pubkey.h` добавлен в HEADERS; новая подкоманда `verify <dir...>`.
- Gate:
  - py_compile — exit 0; `yaml.safe_load` обоих workflow — exit 0 (PyYAML из чужого venv через PYTHONPATH).
  - `build_local.py --board esp32c3 --sign` — exit 0, 1 424 560 Б; `--board esp32c6xiao --sign` — exit 0, 1 402 288 Б; openssl «Verified OK»; `ota_keys.py verify` — OK для обеих.
  - Подпись от другой платы даёт INVALID; `--board esp32` отказывает, потому что нет ядра 2.0.17.
- Ключ подписи: существующий `%USERPROFILE%\.korotych-ota\ota_signing_private.pem`. Его публичная часть совпадает с `ota_pubkey.h`. Новый ключ не создавался.
- Защита от прошивки чужой платой:
  - Пара C3↔C6 отсекается проверкой IDF «mismatch chip ID» в `esp_ota_set_boot_partition` (по строке в `libbootloader_support.a`).
  - **C6 DevKit (`esp32c6/`) и XIAO (`esp32c6xiao/`)**: chip_id у обеих 13, подпись к плате не привязана, их разделяет только путь OTA. Если файл ошибочно положить не в ту папку, плата примет чужой скетч, и вернуть её можно только по USB.
  - Предложение (отдельная задача): проверять в скетче `board` из `version.txt` или манифеста до `Update.begin`.
- `merged` (исправлено после ревью ветки): CI и `build_local` теперь публикуют один и тот же образ от arduino-cli, дополненный до 4 МБ (побайтно совпадает). Прошивка им кабелем с 0x0 затирает NVS (Wi-Fi) в любом варианте, дополненный ещё app1, LittleFS и coredump. Git растёт примерно на размер app: дополнение 0xFF сжимается zlib. Для I4/I5: после прошивки кабелем плата заново проходит настройку Wi-Fi.
- Ревью всей ветки I0–I3 (reviewer, opus): Blocker 0, Major 0, Minor 4. Все исправлены:
  - Метка `LSBOARD=<BOARD_ID>;` (`g_boardTag` в `board_pins.h`). При OTA метка ищется потоком; если её нет, `Update.abort()` и код -8. CI и `build_local` проверяют метку до подписи. В байтах C3 и XIAO метки разные, по одной.
  - `build_local`: для C3/XIAO берётся `merged` от arduino-cli; `all` пропускает платы без ядра и падает, только если не собрано ничего.
  - publish в CI: `concurrency: ota-publish-esp32cx`, `git checkout -B main origin/main` перед копированием.
  - Сборки после правок: C3 1 424 711 Б (72%), XIAO 1 402 483 Б (71%), подписи OK. Повторное ревью исправлений не проводилось: пользователь просил быстрее.
  - Ограничение: защита односторонняя. XIAO отклоняет образ DevKit, а `esp32c6/` (DevKit) образ XIAO примет. Отклонённый образ (-7/-8) скачивается заново на каждой проверке OTA.
- Review (reviewer, opus):
  - Раунд 1: Major — ядро не было закреплено за платой; Minor ×5.
  - Раунд 2: Major 0; Minor `secrets.h` исправлен. Отложены: дополнение `merged` (I5) и пара C6↔XIAO.
- NOT VERIFIED: запуск workflow в Actions (секрет есть только на main); OTA на железе; отказ чужого образа на устройстве.

### [x] I4 — Rust-прошивальщик (opus)
Scope Lock: `tools/esp32_flasher_rs/src/{cli,config,flasher,gui,i18n,github,crypto,serial_proto}.rs`, `tools/esp32_flasher_rs/tests/core.rs`, `tools/esp32_flasher_rs/README.md`; вне репозитория — Rust-тулчейн (rustup gnu + w64devkit) в профиле пользователя.
Решения пользователя (2026-12-17):
- Rust на машине отсутствует; пользователь разрешил поставить всё нужное (rustup `stable-x86_64-pc-windows-gnu` с static.rust-lang.org и w64devkit с официального релиза GitHub).
- `serial_proto.rs` добавлен в Scope Lock 2026-12-17 для исправления Minor 3 ревью (пользователь: «исправляй»).
- `crypto.rs` добавлен в Scope Lock: `validate_image` (`crypto.rs:51`, `BOOTLOADER_OFFSET` = 0x1000) получает офсет загрузчика по выбранной плате (C3/XIAO 0x0).
- Новые тексты только en + uk (`Lang::Ru` не добавляется; «ru/uk» в шаге 2 читать как en/uk).
- Выбор платы: enum в `config.rs`, CLI `--board <esp32|esp32c3|esp32c6xiao>` по умолчанию `esp32`, в GUI выпадающий список; две проверки — реальный чип через espflash до стирания и chip_id в заголовке образа (ESP32 0, C3 5, C6 13).
Gate:
- `cargo test`: все тесты зелёные, есть новые тесты на выбор платы и сверку chip id.
- `cargo build --release`, exit 0.
Steps:
1. Новые цели: «C3 Super Mini» → `esp32c3`, «XIAO ESP32-C6» → `esp32c6xiao`, выбор вручную в GUI и CLI.
2. Если выбранная плата не совпадает с реальным чипом, запись не начинается, выводится понятный текст (ru/uk).
3. Подсказка по режиму загрузки: зажать BOOT и подключить USB.
Budget: M
Evidence (2026-12-17, executor opus):
- Тулчейн: rustc/cargo 1.100.1 `stable-x86_64-pc-windows-gnu` (уже был установлен, rustup ничего не менял); w64devkit 2.12.1 в `C:\Users\POUL\w64devkit` (sha256 сверен). В PATH пользователя добавлены `C:\Users\POUL\.cargo\bin` и `C:\Users\POUL\w64devkit\rust-binutils` (только `as.exe`, `dlltool.exe`). Весь `w64devkit\bin` в PATH класть нельзя: его gcc подменяет линкер, ошибка `cannot find -lgcc_eh`.
- `config.rs`: enum плат `esp32` / `esp32c3` / `esp32c6xiao` (с feature `c6` вместо `esp32` — `esp32c6` DevKit); у каждой папка, chip_id 0/5/13, офсет загрузчика 0x1000/0x0; `BOARD_DIR` удалён.
- `crypto.rs`: офсет загрузчика по плате; chip_id проверяется в `firmware.bin` и в `merged` (у загрузчика и у app). `validate_image` идёт до ветки `allow_unsigned`.
- `flasher.rs`: `connect()` передаёт target в espflash 4.7 (`ChipMismatch` до создания Flasher), затем `check_chip`; `erase_flash` только после (`flasher.rs:164-212`). Подсказка BOOT для плат с родным USB.
- `github.rs`: загрузка из `<board>/`; при отсутствии — ошибка с именем платы и папки. `cli.rs`: `--board <esp32|esp32c3|esp32c6xiao>` (по умолчанию `esp32`, с `c6` — `esp32c6`), `--self-test` по всем платам. `gui.rs`: список «Плата», подсказки «BOOT + USB, чистая прошивка стирает Wi-Fi» и «XIAO и DevKit не различаются». `i18n.rs`: en + uk.
- Gate: `cargo test` 22/22 (5 новых: плата, `--board`, проверка чипа, chip_id + офсет, папка); `--features c6` 21/21; `--no-default-features` 21/21; `cargo build --release` exit 0; `cargo fmt --check` и `clippy --all-targets -D warnings` (default, c6, no-default) чисто. `--self-test` на реальных подписанных 3.0.0 из `build/esp32c3`, `build/esp32c6xiao` — OK; с переставленными папками — отказ «chip id 13 at 0x0; … needs ESP32-C3 (chip id 5)».
- Review (reviewer, opus):
  - Раунд 1: Blocker 0, Major 0, Minor 3: метка `LSBOARD=` не проверялась (`crypto.rs`); `BoardSameChip` только в GUI; ESP32-центричные тексты i18n/README.
  - Исправление (executor opus, по «исправляй» пользователя): `crypto.rs:62-116` `board_tags`/`check_board_tag` — скан `LSBOARD=[A-Za-z0-9_]+;` (набор различных меток, как CI и `build_local.py`) в `firmware.bin` и в `merged` от 0x10000; C3/XIAO требуют ровно свою метку (`ImageTagMissing`/`ImageTagWrong`), `esp32`/`esp32c6` принимают без метки, чужую отклоняют (`ImageTagForeign`); своя дважды принимается. `config.rs`: `BOARD_TAG_PREFIX="LSBOARD="`, `MAX_BOARD_TAG_LEN=32`, `requires_board_tag`. `flasher.rs:33-37` `same_chip_note` — предупреждение XIAO/DevKitC-1 в журнал (CLI и GUI) при каждом ESP32-C6. `i18n.rs`: `SetupFailed` «ESP32 2.0.7+ или C3/XIAO 3.0.0+», встроенный USB C3/C6 в `CliNoUsb`/`PortsOther`/шаге 1. `serial_proto.rs` не менялся.
  - Gate исправлений: `cargo test` 25/25, `c6` 24/24, `--no-default-features` 24/24; clippy и fmt чисто; release (и `c6`) exit 0. `--self-test` реальных 3.0.0 OK; c6-сборка с образом XIAO в `esp32c6/` отказывает по метке; XIAO с подменённой меткой — «needs LSBOARD=esp32c6xiao;».
  - Раунд 2: Blocker 0, Major 0, Minor 0. Метка на стыке 0x10000 обхода не даёт: на 0x10000 заголовок app, а `merged[0x10000..]` обязан совпадать с подписанным `firmware.bin`.
- Пробел тестов: фикстуры берут chip_id из той же таблицы `Board`; таблица сверена с бинарниками (C3 `05 00`, XIAO `0d 00` на смещении 12; ESP32 0).
- До promote в `esp32c3/`, `esp32c6xiao/` нет stable-прошивки → «No … firmware: GitHub has none in the esp32c3/ folder».
- NOT VISUALLY VERIFIED: окно GUI. NOT VERIFIED: отказ espflash при чужом чипе; прошивка на C3 Super Mini.
- Железо XIAO ESP32-C6 (COM5, 2026-12-17): `LightBotESP32Flasher.exe --board esp32c6xiao --cli --port COM5` из `build/` — OK (1/1): чип `ESP32-C6FH4`, стирание, запись 4 МБ `firmware.merged.bin` (`v3.0.0`, подпись + `chip_id` + `LSBOARD=esp32c6xiao;` OK), верификация, переоткрытие нативного USB-Serial/JTAG после HardReset (2,5 с), ответ платы `fw=3.0.0 id=esp_fffe41`.

### [x] I5 — Веб-прошивальщик (main session, визуально) (opus)
Принято пользователем 2026-12-17 («ок, дальше I6»), коммит `5dae8cb`.
Scope Lock: `docs/index.html`, `docs/manifest-esp32c3.json`, `docs/manifest-esp32c6xiao.json` (новые).
Gate:
- `json.load` проходит для обоих манифестов, `chipFamily` = `ESP32-C3` / `ESP32-C6`.
- Версия esp-web-tools в `docs/vendor` поддерживает C3 и C6 (grep).
- Свежий скриншот: выбор платы виден, подставляется нужный манифест.
- Живой веб-прошивальщик появится только после merge в `main` (GitHub Pages), до этого [НЕ ПРОВЕРЕНО].
Budget: S
Evidence (2026-12-17, main session opus):
- `docs/manifest-esp32c3.json`, `docs/manifest-esp32c6xiao.json`: `chipFamily` `ESP32-C3` / `ESP32-C6`, `version` 3.0.0, `new_install_prompt_erase: true`, одна часть `https://raw.githubusercontent.com/ancenter912-oss/ESP_bot_lightning/main/<board>/firmware.merged.bin` с `offset` 0. `json.load` — OK; структура как у `manifest-esp32.json`, перезапись `version` в `promote-firmware.yml:56` совместима. До первого promote URL дают 404 (ожидаемо).
- `docs/vendor/esp-web-tools-10.5.2`: есть модули `esp32c3`, `esp32c6`; `CHIP_NAME` совпадает (ревьюер).
- `docs/index.html`: вкладки `esp32c3` («ESP32-C3 / Super Mini + PZEM-004T») и `esp32c6xiao` («XIAO ESP32-C6 / Seeed Studio + PZEM-004T»); подсказки `hint-esp32c3` (4 абзаца) и `hint-esp32c6xiao` (5); i18n-ключи `cxPort`, `cxBoot`, `cxErase`, `c3Test` (GPIO10 + GND), `xiaoSameChip`, `xiaoTest` (D5 + GND) в en и uk; общий гайд дополнен C3/XIAO (встроенный USB без драйвера, BOOT при подключении USB, проверка пинов).
- Функционально (localhost, JS): каждая вкладка ставит свой манифест, свою подсказку и подпись кнопки; бейдж C3/XIAO v3.0.0, ESP32 v2.0.5, ESP8266 v1.0.32; `esp-web-install-button` зарегистрирован.
- Визуально: headless Chrome 1100 px (`scratchpad/cap.mjs`), vision-inspector (sonnet): uk C3, uk XIAO, en XIAO — вкладки 2×2 равного размера, подсвечена только выбранная, тексты без обрезки, смешения языков нет. Дефектов 0.
- Review (reviewer, opus): Blocker 0, Major 0, Minor 1 — `cxErase` утверждал, что Wi-Fi стирает только чистая прошивка, а 4 МБ `merged` с 0x0 стирает NVS всегда (0x9000..0xE000 = 0xFF). Исправлено здесь (2 строки текста): «любая прошивка из браузера стирает Wi-Fi и личный ключ; сохранить — программой Windows с „Keep settings“». JS парсится (`node new Function`).
- NOT VISUALLY VERIFIED: абзац `cxErase` после исправления текста (только длиннее, вёрстка та же). NOT VERIFIED: живая страница (GitHub Pages после merge и promote), выход из загрузчика после ручного BOOT на железе.

### [x] I6 — Схемы распиновки и пайки (main session, визуально) (opus + antigravity)
Коммит `b1f07cf`.
Scope Lock: `esp32cx/wiring_c3_supermini.svg`, `esp32cx/wiring_xiao_c6.svg`, `esp32cx/assembly.html` (новые).
Gate:
- `xml.etree` парсит оба SVG.
- Скрипт сверяет GPIO в SVG с `board_pins.h`: 0 расхождений.
- Свежий скриншот каждой схемы сравнён с распиновкой из `board_facts.md`.
Steps:
1. На каждой схеме:
   - USB-зарядка 5 В → USB-C;
   - пин `5V` → PZEM VCC, GND общий;
   - PZEM TX → делитель → RX платы, TX платы → PZEM RX;
   - оптопара → `PIN_OPTO`;
   - токовый трансформатор PZEM;
   - павербанк или мини-UPS на 5 В пунктиром.
2. `assembly.html` по образцу `esp32c6/assembly.html`: порядок пайки, проверка мультиметром без сети, предупреждения о 230 В. Отдельно отметить, что без UPS при пропаже сети плата сама теряет питание и сервер видит тишину.
Budget: M
Evidence (2026-12-17):
- XML/GPIO gate: `xml.etree` парсит оба SVG; сверка `data-gpio` против `board_pins.h` (6 пинов C3, 6 пинов XIAO, 8 ячеек в `assembly.html`) — 0 расхождений.
- Review (Claude reviewer opus): Blocker 0, Major 1, Minor 7. Все исправлены:
  - Major: раздел «Первая проверка без 220 В» перенесён после «Настройки Wi-Fi» с предупреждением о 10-минутном стартовом портале `Light-Sensor-Setup`;
  - Minor ×7: точные названия элементов GUI и ограничение Keep settings после OTA; разделены поведения `.exe` и веб-прошивальщика до promote, уточнён `--channel beta`; на C3 SVG пады подписаны `21/TX` и `20/RX`; точные строки `STATUS` (`ON`/`OFF`, `true`/`false`); пароль портала по 5 с BOOT из Serial; нижняя граница делителя (~2,5 В) и вариант 10/20 кОм; в раздел 12 добавлена проверка `5V` на C3.
- Визуально (свежий рендер Chrome headless `c3_v3.png`, `xiao_v3.png`, `assembly_v3.png` после правок): наложений и обрезок нет, `на плате: 21/TX`, `20/RX` и правая колонка `x=990` выровнены чисто, распиновка XIAO (вид сверху, USB вверх) и C3 совпадают с `board_facts.md` и `board_pins.h`.

### [x] I7 — Контракт для сервера (antigravity)
Scope Lock: `esp32cx/SERVER_CONTRACT.md` (новый).
Gate: точные правки `korotych-power-bot` с файлами и строками:
- `api/schemas.py` `TelemetrySample`: `i`, `p`, `e`, `f`, `pf` с типами, единицами и пределами;
- хранение и график;
- `app/ota_promote.py:14` `BOARDS`;
- `app/ota_proxy.py:12` `ALLOWED_BOARDS` (для приватного OTA).
Steps: описать контракт и предложить пользователю отдельную сессию в `korotych-power-bot`.
Budget: S
Evidence (2026-12-17):
- Создан `esp32cx/SERVER_CONTRACT.md`, все пути и номера строк сверены по локальному `../korotych-power-bot`:
  - `api/schemas.py:250-257` (`TelemetrySample`, `Optional[float]` с `allow_inf_nan=False`, пределы из `ino:61,68-72`);
  - `app/repos/telemetry.py:9,54-107` (мультиметрическая БД без миграции, точность округления по метрикам, ΔкВт·ч для `energy`) и `app/household_iot.py:50-94`;
  - `api/routes_household.py:489-526`, `web/src/types/household.ts:91-120`, `web/src/lib/householdApi.ts`, `web/src/features/client/household/{VoltageCard,VoltageChart}.tsx`;
  - `app/ota_promote.py:14,20` (`BOARDS`, `BOARD_TITLES`) и `app/ota_proxy.py:12` (`ALLOWED_BOARDS`).
  - Раздел 4 содержит план отдельной сессии в `korotych-power-bot`.

## Verification Gate (финальный)
- `git diff --stat main...HEAD` только в пределах Scope Lock. `tomzn_tob9_vap/`, `ota_public — копия.pem` и `dist/*.exe` не коммитятся.
- Обе FQBN компилируются; подписи проверены `ota_keys.py`; `cargo test` зелёный; JSON и YAML парсятся.
- Проверено на железе (2026-12-17):
  - прошивка XIAO ESP32-C6 на `COM5` (`ESP32-C6FH4`, 4 МБ `firmware.merged.bin` `v3.0.0`, `LightBotESP32Flasher.exe --board esp32c6xiao --cli --port COM5`), HardReset + ответ `fw=3.0.0 id=esp_fffe41`.
- [НЕ ПРОВЕРЕНО до стенда]:
  - прошивка на реальной C3 Super Mini;
  - живое OTA;
  - показания PZEM, уровень TX и номиналы делителя 1 кОм / 2 кОм;
  - полярность LED обеих плат и выход 5 В на паде `5V` у C3;
  - стабильность Wi-Fi на C3;
  - внешняя антенна XIAO;
  - сохранение новых полей сервером (отдельная сессия в `korotych-power-bot`).

## Handoff
- Current State: I0–I7 `[x]`. Ветка `feature/c3-xiao-pzem` переведена на «только PZEM + 3V3 без делителя» (оптопара и `R1/R2` убраны из кода, схем SVG, `assembly.html`, `docs/index.html`, `SERVER_CONTRACT.md`). Обе платы пересобраны и подписаны (`esp32c3` 1 424 117 Б / 72%, `esp32c6xiao` 1 401 913 Б / 71%, `ota_keys.py verify` OK). XIAO ESP32-C6 на `COM5` перепрошита свежим PZEM-only образом `v3.0.0` (4 МБ `merged`, `HardReset` + ответ `fw=3.0.0 id=esp_fffe41`, `OK 1/1`).
- Modified Files: `esp32cx/light_sensor_esp32cx_pzem/{light_sensor_esp32cx_pzem.ino,board_pins.h}`, `esp32cx/{wiring_c3_supermini.svg,wiring_xiao_c6.svg,assembly.html,SERVER_CONTRACT.md}`, `docs/index.html`, `PLAN.md`.
- Exact Next Step: (1) при готовности слить ветку `feature/c3-xiao-pzem` в `main` (`//` или PR), запустить Actions сборку + promote в `esp32c3/` и `esp32c6xiao/`; (2) отдельная сессия в `../korotych-power-bot` по `esp32cx/SERVER_CONTRACT.md`; (3) стендовая проверка PZEM-004T v3 от 3,3 В (при необходимости мод `R8`), полярности LED и C3 Super Mini.
