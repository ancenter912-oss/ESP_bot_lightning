# ESP_bot_lightning — ESP8266-пеленгаторы света (Коротич)

Отдельный репозиторий прошивки, Pull-OTA и инструментов диагностики/автотестирования для датчиков наличия 220 В на базе **LoLin NodeMCU v3 (ESP-12E, CH340G)** и **Wemos D1 Mini** для интеграции с `@KorotychLightbot` (`https://korotych-power-bot.onrender.com/api/meter`) и опциональным личным Telegram-ботом.

## Структура проекта

```text
esp8266/
├── korotych_esp8266_opto/
│   ├── korotych_esp8266_opto.ino   # Прошивка v1.0.3 (Anti-Hang + LittleFS диагностика + Pull-OTA)
│   ├── secrets.h.example           # Шаблон токена и OTA URL (скопировать в secrets.h)
│   └── secrets.h                   # Локальные секреты (в .gitignore, не коммитить!)
├── version.txt                     # Текущая версия прошивки для Pull-OTA
└── firmware.bin                    # Скомпилированный бинарник для Pull-OTA (добавляется при релизе)
tools/
├── esp_auto_tester.py              # Пошаговый автотестер платы по USB + HTTP + отправка отчёта в Telegram
├── esp_log_grabber.py              # Выгрузка сохранённого дампа LittleFS по USB
├── run_test.bat                    # 1-клик запуск автотестера на Windows
└── tester_secrets.json.example     # Шаблон токена бота отчётов (@korotych_dev_bot)
```

## Подключение железа (`LoLin NodeMCU v3` / `Wemos D1 Mini`)

- **Питание ESP8266:** от ИБП роутера (`5 В` по Micro-USB или `VIN` + `G`).
- **Модуль оптопары 220 В (`PC817` / `LTV-814`):** вход `L/N` — в розетку **до ИБП**.
- **Тест без пайки на `LoLin NodeMCU v3`:** на правом ряду (антенна сверху, USB снизу) пины **`G` (7-й сверху)** и **`D5` (8-й сверху)** стоят рядом — замкнуть их на 4 сек = «220 В ЕСТЬ». Не замыкайте `3V` (6-й сверху) на `G`.

| Сигнал | Пин ESP8266 | Маркировка на плате | Режим |
| :--- | :--- | :--- | :--- |
| Выход оптопары (220 В) | `GPIO14` | `D5` | `INPUT_PULLUP` (активный `LOW`) |
| Кнопка сброса / портала Wi-Fi | `GPIO12` или `GPIO0` | `D6` или встроенная кнопка `FLASH` | `INPUT_PULLUP` (удержание ≥ 5 сек → портал) |
| Индикатор 220 В / OTA | `GPIO2` | `D4` (синий LED на ESP-12E) | Горит при 220 В (`LOW`), мигает при OTA |

## Сборка и прошивка

- **Готовый `.ino.bin` (без Arduino IDE):** скачайте артефакт `esp8266-firmware-bin` из GitHub Actions и прошейте по адресу `0x0` через **WebSerial ESPTool** (Chrome/Edge) или **NodeMCU PyFlasher** (`115200`, `DIO`, `Erase flash: yes`).
- **Из исходников в Arduino IDE 2.x:**
  1. Скопируйте `esp8266/korotych_esp8266_opto/secrets.h.example` → `secrets.h`.
  2. Установите ядро `esp8266@3.1.2`, библиотеки `WiFiManager@2.0.17` и `ArduinoJson@7.3.0`.
  3. **Board:** `NodeMCU 1.0 (ESP-12E Module)` (или `LOLIN(WEMOS) D1 R2 & mini`), **Flash Size:** `4MB (FS:1MB OTA:~1019KB)`.

## Первичная настройка, диагностика и автотест

1. Подключитесь с телефона к Wi-Fi **`Korotych-Light-Setup`** (`http://192.168.4.1`, таймаут 300 сек), выберите роутер **2.4 ГГц**, введите точку и (опционально) токен/Chat ID личного Telegram-бота.
2. **Локальная диагностика:** `http://<IP>/status` (сводка), `http://<IP>/diag` (скачать файл `<sensor_id>_diag.txt`), `http://<IP>/clear`.
3. **USB Serial CLI (`115200` baud):** команды `STATUS`, `DUMP`, `CLEAR`, `REBOOT`.
4. **Автотест с ПК:** запустите `tools\run_test.bat` (или `python tools/esp_auto_tester.py --port COM3 --cycles 5`). Для автоотправки отчёта в Telegram скопируйте `tools/tester_secrets.json.example` → `tools/tester_secrets.json`.
