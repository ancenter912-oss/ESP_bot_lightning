# Факты о платах (сверено 2026-12-17, итерация I0)

`<core>` = `C:\Users\POUL\esp-build\data\packages\esp32\hardware\esp32\3.3.13` (arduino-esp32 3.3.13 из официального индекса Espressif).
`<lib>` = `C:\Users\POUL\esp-build\user\libraries\PZEM004Tv30` (PZEM004Tv30 1.2.1, mandulaj).
Статусы: **OK** — подтверждено первоисточником; **ЧАСТИЧНО** — подтверждено косвенно; **[НЕ ПРОВЕРЕНО]** — первоисточник молчит, проверить на стенде.

## Источники
- [S1] Seeed wiki, XIAO ESP32C6 Getting Started: https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/
- [S2] Seeed wiki, XIAO ESP32C6 Pin Multiplexing: https://wiki.seeedstudio.com/xiao_pin_multiplexing_esp32c6/
- [V6] `<core>/variants/XIAO_ESP32C6/pins_arduino.h`, `<core>/variants/XIAO_ESP32C6/variant.cpp`
- [V3n] `<core>/variants/nologo_esp32c3_super_mini/pins_arduino.h`
- [V3g] `<core>/variants/esp32c3/pins_arduino.h`
- [BT] `<core>/boards.txt`, `<core>/tools/partitions/default.csv`, `<core>/tools/partitions/min_spiffs.csv`
- [N1] nologo, ESP32C3 SuperMini (кит.): https://www.nologo.tech/product/esp32/esp32c3/esp32c3supermini/esp32C3SuperMini.html
- [N2] nologo, ESP32C3 SuperMini WiFi: https://www.nologo.tech/product/esp32/esp32c3/esp32c3supermini/esp32C3SuperMiniWifi.html
- [E3g] ESP-IDF GPIO, ESP32-C3: https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-reference/peripherals/gpio.html
- [E6g] ESP-IDF GPIO, ESP32-C6: https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/api-reference/peripherals/gpio.html
- [E3b] esptool Boot Mode Selection, ESP32-C3: https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/boot-mode-selection.html
- [E6b] esptool Boot Mode Selection, ESP32-C6: https://docs.espressif.com/projects/esptool/en/latest/esp32c6/advanced-topics/boot-mode-selection.html
- [E3h] Hardware Design Guidelines, ESP32-C3, Strapping Pins: https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32c3/schematic-checklist.html
- [E6h] Hardware Design Guidelines, ESP32-C6, Strapping Pins: https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32c6/schematic-checklist.html
- [P1] PZEM-004T-v30 README: https://github.com/mandulaj/PZEM-004T-v30 ; теги: https://github.com/mandulaj/PZEM-004T-v30/tags
- [P2] `<lib>/src/PZEM004Tv30.h`, `<lib>/src/PZEM004Tv30.cpp`

PDF-даташиты Espressif (`documentation.espressif.com/esp32-c3_datasheet_en.pdf`, `..._c6_...`) скачаны, но текст из них не извлечён (нет PDF-рендера). Вместо них использованы HTML-страницы Espressif [E3*]/[E6*].

## Seeed XIAO ESP32-C6

| Пин платы | GPIO | Функция | Статус | Источник |
|---|---|---|---|---|
| D0 / A0 | 0 | GPIO, ADC1_CH0, LP_GPIO0 | OK | [S1] Pin Map; [V6] `D0=0`, `A0=0`; [E6g] |
| D1 / A1 | 1 | GPIO, ADC1_CH1, LP_GPIO1 | OK | [S1]; [V6] `D1=1`, `A1=1`; [E6g] |
| D2 / A2 | 2 | GPIO, ADC1_CH2, LP_GPIO2 | OK | [S1]; [V6] `D2=2`, `A2=2`; [E6g] |
| D3 | 21 | GPIO; `SS` в ядре | OK | [S1]; [V6] `D3=21`, `SS=21` |
| D4 | 22 | SDA | OK | [S1]; [S2]; [V6] `SDA=22` |
| D5 | 23 | SCL | OK | [S1]; [S2]; [V6] `SCL=23` |
| D6 | 16 | UART0 TX (`TX`) | OK | [S1] «D6 TX GPIO16»; [S2] UART0 на D7/D6; [V6] `TX=16` |
| D7 | 17 | UART0 RX (`RX`) | OK | [S1] «D7 RX GPIO17»; [V6] `RX=17` |
| D8 | 19 | SCK | OK | [S1]; [V6] `SCK=19` |
| D9 | 20 | MISO | OK | [S1]; [V6] `MISO=20` |
| D10 | 18 | MOSI | OK | [S1]; [V6] `MOSI=18` |
| User LED | 15 | `LED_BUILTIN=15` | OK (пин) | [S1] «Light GPIO15 User Light»; [V6] |
| User LED, уровень | — | горит при LOW | [НЕ ПРОВЕРЕНО] | [S1]/[S2] уровень не указывают |
| RF switch power | 3 | `WIFI_ENABLE`, LOW = RF-переключатель включён | OK | [S1] раздел RF Switch; [V6] `WIFI_ENABLE=3` |
| RF antenna select | 14 | `WIFI_ANT_CONFIG`, LOW = керамическая антенна, HIGH = U.FL | OK | [S1]; [V6] `WIFI_ANT_CONFIG=14` |
| BOOT | 9 | кнопка BOOT, strapping (LOW при сбросе = загрузчик) | OK | [S1] «Boot GPIO9»; [E6b] |
| RESET | EN / CHIP_PU | кнопка Reset | OK | [S1] |
| 5V | VBUS | выход 5 В от USB; при питании от АКБ напряжения нет; вход только через диод | OK | [S1] «5V VBUS»; [S2] |
| 3V3 | 3V3_OUT | выход стабилизатора, до 700 мА | OK | [S2] |
| Flash | — | 4 МБ | OK | [S1] спецификация; [BT] `XIAO_ESP32C6.build.flash_size=4MB` |
| USB | GPIO12/13 | встроенный USB-Serial-JTAG, на гребёнку не выведены | OK | [E6g] «USB-JTAG»; [BT] `build.cdc_on_boot=1` |

Ядро и RF-переключатель: `<core>/variants/XIAO_ESP32C6/variant.cpp` содержит `initVariant()`. Она ставит GPIO3 в OUTPUT LOW и GPIO14 в OUTPUT LOW, то есть встроенная антенна включается до `setup()`. Цепочка вызовов: `<core>/cores/esp32/main.cpp:126` `app_main()` → `initArduino()` (`<core>/cores/esp32/esp32-hal-misc.c:311`) → `initVariant()` (`esp32-hal-misc.c:363`); `setup()` вызывается позже из `loopTask` (`main.cpp:69`). Скетчу трогать GPIO3/14 не нужно. Внешняя антенна: `digitalWrite(WIFI_ANT_CONFIG, HIGH)` в `setup()`.

Strapping ESP32-C6: GPIO8, GPIO9, GPIO15, MTMS, MTDI [E6h]. MTMS/MTDI — JTAG-пины, по таблице [S1] JTAG занимает GPIO4–7. Ни один strapping-пин не выведен на D0–D10 XIAO (D-пины: 0, 1, 2, 16–23). GPIO15 занят светодиодом, GPIO9 — кнопкой BOOT.

## ESP32-C3 Super Mini (Tenstar / generic, оригинал nologo)

| Пин | GPIO | Функция | Статус | Источник |
|---|---|---|---|---|
| Чип / flash | — | ESP32-C3FN4, встроенная flash 4 МБ | OK | [N1] «ESP32C3FN4», «内置4Mflash» |
| GPIO 12–17 | 12–17 | SPI flash, не использовать | OK | [E3g] «SPI0/1» |
| USB | 18/19 | встроенный USB-Serial-JTAG, на гребёнку не выведены | OK | [E3g] «USB-JTAG»; [N1] Q3/Q4: включить USB CDC On Boot |
| Выведенные GPIO | 0–10, 20, 21 | — | [НЕ ПРОВЕРЕНО] | [N1] в тексте только «11xGPIO(PWM)», распиновка — картинка |
| A0–A5 | 0–5 | ADC (GPIO0–4 = ADC1, GPIO5 = ADC2) | OK | [V3n]; [E3g] |
| UART0 TX / RX | 21 / 20 | `TX=21`, `RX=20` | OK | [V3n]; [V3g] |
| SDA / SCL | 8 / 9 | по умолчанию в ядре (оба strapping!) | OK | [V3n] |
| SCK/MISO/MOSI/SS | 4/5/6/7 | SPI в ядре | OK | [V3n] |
| LED | 8 | синий LED, `LED_BUILTIN=8` в варианте nologo | OK (пин) | [N1] «GPIO8»; [V3n] |
| LED, уровень | — | горит при LOW | [НЕ ПРОВЕРЕНО] | [N1] противоречит сам себе (Blink: LOW = вкл; WiFi-пример: HIGH = вкл) |
| BOOT | 9 | кнопка BOOT | ЧАСТИЧНО | [N1] кнопка есть, GPIO не указан; [E3b] загрузчик при GPIO9 = LOW |
| Strapping | 2, 8, 9 | GPIO9: HIGH = SPI boot, LOW = загрузчик (внутр. pull-up). GPIO8: при SPI boot любой, для загрузчика HIGH; GPIO8=0 и GPIO9=0 одновременно — недопустимо. GPIO2 режим не выбирает, pull-up рекомендован из-за помех | OK | [E3h] «GPIO2, GPIO8, and GPIO9 are strapping pins»; [E3b] |
| 5V | — | внешнее питание 3,3–6 В на пад 5V, не одновременно с USB | OK | [N1] |
| Wi-Fi на полной мощности | — | нестабилен | [НЕ ПРОВЕРЕНО] | [N1], [N2] об этом молчат |

Важно для FQBN: в универсальном `esp32c3` ([V3g]) `LED_BUILTIN = SOC_GPIO_PIN_COUNT + 8` — это виртуальный пин RGB, и `digitalWrite(LED_BUILTIN)` шлёт протокол WS2812 на GPIO8. На Super Mini обычный LED, поэтому в `board_pins.h` писать `8`, а не `LED_BUILTIN`. В ядре есть отдельная плата `nologo_esp32c3_super_mini` с `LED_BUILTIN=8` и `cdc_on_boot=1` по умолчанию.

## PZEM-004T v3 (библиотека PZEM004Tv30 1.2.1)

| Факт | Статус | Источник |
|---|---|---|
| Пин 5V TTL-стороны питает только оптопары, сам чип питается от сети 230 В | OK | [P1] «The 5V pin only powers the optocouplers» |
| 5V и GND подключать оба | OK | [P1] |
| TX подтянут к 5 В, нужен делитель для 3,3 В | [НЕ ПРОВЕРЕНО] | [P1] про уровни 3,3 В молчит; померить на стенде |
| Делитель 1 кОм / 2 кОм | [НЕ ПРОВЕРЕНО] | первоисточника нет, подобрать на стенде |
| При пропаже сети PZEM молчит | ЧАСТИЧНО | [P1]: чип питается от сети, значит без сети ответа нет. [P2]: при неудачном чтении все геттеры возвращают `NAN` |
| Скорость 9600, адрес по умолчанию 0xF8 | OK | [P2] `PZEM_BAUD_RATE 9600`, `PZEM_DEFAULT_ADDR 0xF8` |
| Конструктор ESP32 | OK | [P2] `PZEM004Tv30(HardwareSerial& port, uint8_t receivePin, uint8_t transmitPin, uint8_t addr=PZEM_DEFAULT_ADDR)`, внутри `port.begin(9600, SERIAL_8N1, rx, tx)` |
| Кэш 200 мс, таймаут чтения 100 мс (блокирующий) | OK | [P2] `UPDATE_TIME 200`, `READ_TIMEOUT 100` |
| Геттеры: `voltage()`, `current()`, `power()`, `energy()`, `frequency()`, `pf()`, `resetEnergy()` | OK | [P1]; [P2] |
| Последний тег v1.2.1 (2024-08-13) | OK | [P1] tags |

## FQBN и разделы (ядро 3.3.13)

- C3 Super Mini: `esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=default` (FlashSize 4M, FlashMode qio по умолчанию) [BT].
- Альтернатива C3: `esp32:esp32:nologo_esp32c3_super_mini:PartitionScheme=default` [BT].
- XIAO C6: `esp32:esp32:XIAO_ESP32C6:CDCOnBoot=cdc,PartitionScheme=default` [BT].
- Общая схема разделов с двумя OTA-слотами: `default` («Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS)»), `app0`/`app1` по `0x140000` = 1 310 720 байт [BT `default.csv`]. Совпадает с `upload.maximum_size=1310720` у обеих плат.
- `min_spiffs` (2 × `0x1E0000` = 1 966 080 байт) есть у `esp32c3`, но отсутствует в меню `XIAO_ESP32C6` [BT].

## Расхождения с PLAN.md «Факты о платах»
1. XIAO C6 LED «горит при низком уровне»: первоисточник уровень не указывает, [НЕ ПРОВЕРЕНО].
2. XIAO C6 RF-переключатель: ядро само включает его в `initVariant()` (GPIO3 = LOW, GPIO14 = LOW). В плане это не отражено.
3. C3 Super Mini «выведены GPIO0–10, 20, 21»: текст nologo пишет только «11xGPIO», список не подтверждён.
4. C3 Super Mini LED «горит при низком уровне»: nologo противоречит сам себе, [НЕ ПРОВЕРЕНО].
5. C3 Super Mini «BOOT на GPIO9»: GPIO на странице платы не указан, вывод сделан по [E3b].
6. C3 Super Mini «Wi-Fi нестабилен на полной мощности»: первоисточника нет.
7. PZEM «TTL-сторона питается от 5 В»: не расхождение, а уточнение. По [P1] 5V питает оптопары (это и есть TTL-сторона), а сам измеритель питается от сети 230 В. Это подтверждает и пункт «без сети молчит».
8. PZEM «выход TX подтянут к 5 В» и делитель 1 кОм / 2 кОм: первоисточника нет.
9. C3 FQBN `esp32c3`: `LED_BUILTIN` там RGB-пин, не GPIO8 (см. выше).
