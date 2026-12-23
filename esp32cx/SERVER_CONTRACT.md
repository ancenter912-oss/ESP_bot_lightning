# Контракт прошивки `3.0.x` (`esp32c3` / `esp32c6xiao` + PZEM-004T v3) для `korotych-power-bot`

Документ фиксирует точный формат payload прошивки `esp32cx/light_sensor_esp32cx_pzem/light_sensor_esp32cx_pzem.ino` (`FW_VERSION = "3.0.0"`) и список правок в репозитории `korotych-power-bot` с файлами и строками (сверено по локальной копии `../korotych-power-bot` 2026-12-17).

## 1. Совместимость с текущим сервером (без правок)

- `POST /api/sensor/telemetry`: Pydantic по умолчанию отбрасывает лишние поля сэмпла (`i`, `p`, `e`, `f`, `pf`) без ошибки; напряжение `v` сохраняется как раньше.
- `POST /api/meter`: тело разбирается как `dict`; новые значения `board` (`"esp32c3"`, `"esp32c6xiao"`) и поле `pzem_ok: bool` сервер не ломают. Прошивка 3.0.x **не шлёт** `voltage` в `/api/meter` (только в `/api/sensor/telemetry`).
- Изменение поведения графика при пропаже сети: при молчании PZEM (`pzem_ok: false`) прошивка **не добавляет** сэмплы с `v = 0` — на графике образуется разрыв. Наличие света определяется только по PZEM (`pzem_ok == true` и `v >= 80 В` 3 с подряд на включение; молчание ≥ 3 чтений или `v < 80 В` 10 с подряд на выключение).
- Максимальный размер тела `/api/sensor/telemetry` (120 сэмплов со всеми 7 полями): худший расчётный ~9 912 Б (верхняя граница 11 592 Б), укладывается в текущий лимит сервера `max_bytes: int = 32768` (`api/app.py:205`) и `max_length=120` (`api/schemas.py:256`).

## 2. Что отправляет прошивка 3.0.x

### 2.1. `POST /api/sensor/telemetry` (`light_sensor_esp32cx_pzem.ino:2122-2136`)

```json
{
  "sensor_id": "esp_fffe41",
  "fw_version": "3.0.0",
  "samples": [
    { "t": 1765980000, "v": 228.4, "i": 1.352, "p": 304.2, "e": 12.456, "f": 50.0, "pf": 0.98 }
  ]
}
```

| Поле | Тип | Единица | Пределы в прошивке (`ino:61, 68-72`) | Примечание |
|---|---|---|---|---|
| `t` | `int` | Unix sec | `>= 0` | Время снятия сэмпла |
| `v` | `float` | В (V) | `0.0 .. 400.0` | Обязательно (`TELEMETRY_MAX_VOLTS`) |
| `i` | `float` (optional) | А (A) | `0.0 .. 100.0` | Ток (`PZEM_MAX_AMPS`), версия 100 A CT |
| `p` | `float` (optional) | Вт (W) | `0.0 .. 23000.0` | Активная мощность (`PZEM_MAX_WATTS`) |
| `e` | `float` (optional) | кВт·ч (kWh) | `0.0 .. 999999.0` | Накопленный счётчик энергии (`PZEM_MAX_KWH`, ниже `1e7`, чтобы JSON не переходил в экспоненциальную запись) |
| `f` | `float` (optional) | Гц (Hz) | `0.0 .. 99.9` | Частота сети (`PZEM_MAX_HZ`) |
| `pf` | `float` (optional) | безразмерный | `0.0 .. 1.0` | Коэффициент мощности (`PZEM_MAX_PF`) |

Все поля `i`, `p`, `e`, `f`, `pf` должны оставаться `Optional[float] = None`, чтобы старые платы (ZMPT101B / ESP32 2.x, отправляющие только `{t, v}`) не отвалились по 422.

### 2.2. `POST /api/meter` (`light_sensor_esp32cx_pzem.ino:1834, 1838`)

- `"board"`: `"esp32c3"` или `"esp32c6xiao"` (раньше было `"esp32"` / `"esp8266"` / `"esp32c6"`).
- `"source"`: `"ESP32-PZEM"`; `"ESP32-Cap"` у платы C3 в режиме с ионистором (`MODE cap`), с версии 3.1.0.
- `"pzem_ok"`: `bool` (`true`, если PZEM отвечает; `false`, если 3 чтения подряд вернули `NAN`, например при пропаже 220 В). В режиме с ионистором поле не отправляется: PZEM там нет.
- `"fw_version"`: `"3.0.0"` и выше.

## 3. Точные правки в `korotych-power-bot`

### 3.1. Схема запроса: `api/schemas.py:250-257`

В `TelemetrySample` (`api/schemas.py:250-252`) добавить 5 опциональных полей с `allow_inf_nan=False`:

```python
class TelemetrySample(BaseModel):
    t: int = Field(..., ge=0)
    v: float = Field(..., ge=0, le=400, allow_inf_nan=False)
    i: Optional[float] = Field(default=None, ge=0, le=100, allow_inf_nan=False)
    p: Optional[float] = Field(default=None, ge=0, le=23000, allow_inf_nan=False)
    e: Optional[float] = Field(default=None, ge=0, le=999999, allow_inf_nan=False)
    f: Optional[float] = Field(default=None, ge=0, le=99.9, allow_inf_nan=False)
    pf: Optional[float] = Field(default=None, ge=0, le=1.0, allow_inf_nan=False)
```

### 3.2. Хранение и агрегация: `app/repos/telemetry.py` и `app/household_iot.py`

Таблицы `sensor_telemetry (sensor_id, ts, metric, value)` и `sensor_telemetry_5m (sensor_id, metric, bucket_ts, v_avg, v_min, v_max, n)` уже мультиметрические — **миграция БД не требуется**.

1. `app/repos/telemetry.py:9` — добавить константы метрик рядом с `METRIC_VOLTAGE = "voltage"`:
   - `METRIC_CURRENT = "current"`
   - `METRIC_POWER = "power"`
   - `METRIC_ENERGY = "energy"`
   - `METRIC_FREQUENCY = "frequency"`
   - `METRIC_PF = "pf"`
   - кортеж/словарь допустимых метрик и точность округления (см. ниже).
2. `app/repos/telemetry.py:54-73` (`telemetry_series`):
   - Сейчас значения округляются жёстко до 1 знака (`round(..., 1)` на строках 68–70). Для `current` (0.001 А), `energy` (0.001 кВт·ч) и `pf` (0.01) округление до 1 знака съест точность.
   - Передавать точность по метрике: `voltage`/`power`/`frequency` → `1`, `pf` → `2`, `current`/`energy` → `3`.
   - Замечание по `energy`: `e` — монотонно растущий счётчик кВт·ч. Среднее `AVG(value)` в 5-минутном бакете для счётчика подходит как мгновенный уровень, а для расчёта потребления за период (ΔкВт·ч) нужна разница `max - min` (или `last - first`) по окну с учётом возможного сброса счётчика (`resetEnergy()`).
3. `app/repos/telemetry.py:75-107` (`compact_telemetry`):
   - Уже группирует по `(sensor_id, metric, bucket)` — все новые метрики автоматически сворачиваются в 5-минутные бакеты и чистятся через 24 ч / 30 дн.
   - Учесть рост строк в `sensor_telemetry` в 6× (6 метрик вместо 1 на сэмпл); при 1 сэмпле / 5 с в live-режиме ~100 тыс. строк/сутки на датчик — проверить время окна компактизации.
4. `app/household_iot.py:50-94` (`handle_telemetry`, `_store_and_publish`):
   - После фильтрации `body.samples` по окну `[now - SAMPLE_MAX_AGE_SEC, now + SAMPLE_MAX_AHEAD_SEC]` (`app/household_iot.py:59-61`) сохранить все присутствующие не-`None` метрики через `rt.st.add_telemetry(sid, metric, metric_points)`.
   - Тревоги напряжения (`process_samples`, строка 77) оставить только на `METRIC_VOLTAGE`.
   - В `telemetry.updated` (`app/household_iot.py:83-93`) при наличии добавить последние значения `i`, `p`, `e`, `f`, `pf` в payload SSE/WS-события (для обратной совместимости оставить `ts`, `v`, `status`, `live` неизменными).

### 3.3. API выдачи и график на фронтенде

1. `api/routes_household.py:489-526` (`build_telemetry_view`, `GET /telemetry`):
   - Добавить опциональный query-параметр `metric` (`voltage | current | power | energy | frequency | pf`, по умолчанию `voltage`) — тогда старые клиенты продолжат получать `series` по напряжению без слома контракта.
   - В объект `current` (`api/routes_household.py:502`) при наличии свежих данных добавить опциональные поля `i`, `p`, `e`, `f`, `pf` (из `latest_telemetry` по соответствующим метрикам), чтобы карточка дома могла показать текущую мощность/ток/частоту одним запросом.
2. Фронтенд `web/src/`:
   - `web/src/types/household.ts:91-120` — расширить `TelemetryResponse` (опциональные поля в `current` и параметр `metric`).
   - `web/src/lib/householdApi.ts` — пробросить `metric` в `GET /api/household/telemetry`.
   - `web/src/features/client/household/VoltageCard.tsx`, `VoltageChart.tsx` — отобразить текущие `W` / `A` / `Hz` / `pf` / `kWh` (только если пришли от PZEM; скрывать для плат со старым ZMPT101B) и переключатель метрики на графике.
   - При отрисовке `VoltageChart.tsx` учесть разрывы (gap) между точками во время отключения света: прошивка 3.0.x не шлёт `v = 0` при молчании PZEM.

### 3.4. Авто-промоут OTA: `app/ota_promote.py:14, 20`

Добавить новые ключи плат:

```python
BOARDS = ("esp32", "esp8266", "esp32c3", "esp32c6xiao")
```

и человекочитаемые названия в `BOARD_TITLES` (`app/ota_promote.py:20`):

```python
BOARD_TITLES = {
    "esp32": "ESP32",
    "esp8266": "ESP8266",
    "esp32c3": "ESP32-C3 Super Mini",
    "esp32c6xiao": "XIAO ESP32-C6",
}
```

Workflow `promote-firmware.yml` в `ESP_bot_lightning` уже принимает `esp32c3` и `esp32c6xiao` в `inputs.board` (выполнен в I3), поэтому `dispatch_promote_sync` (`app/ota_promote.py:47-50`) заработает без дополнительных правок.

### 3.5. Приватный OTA-прокси: `app/ota_proxy.py:12`

Если будет включён приватный OTA через сервер вместо прямого GitHub raw:

```python
ALLOWED_BOARDS = frozenset({"esp32", "esp8266", "esp32c6", "esp32c3", "esp32c6xiao"})
```

`FIRMWARE_MAX_BYTES = 2 * 1024 * 1024` (`app/ota_proxy.py:21`) уже достаточен: образы 3.0.0 занимают ~1,42 МБ (C3) и ~1,40 МБ (XIAO), слот `min_spiffs` = 1 966 080 Б (< 2 МБ).

## 4. Предлагаемый план отдельной сессии в `korotych-power-bot`

1. Расширить `TelemetrySample`, `app/repos/telemetry.py`, `app/household_iot.py` и `api/routes_household.py`, добавить unit/API-тесты (включая старый payload только с `{t, v}` и новый с полным набором PZEM).
2. Добавить `"esp32c3"` и `"esp32c6xiao"` в `app/ota_promote.py` и `app/ota_proxy.py` + тесты.
3. Обновить карточку/график в `web/src/features/client/household/` и проверить визуально на mock/живом датчике.
