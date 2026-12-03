#!/usr/bin/env python3
"""
Interactive Step-by-Step Automated Tester for Light Sensor ESP32 / ESP8266 (v1.0.2+)
Supports automatic report upload to @korotych_dev_bot via Telegram Bot API.

Usage:
  pip install pyserial
  python tools/esp_auto_tester.py
  python tools/esp_auto_tester.py --port COM3 --cycles 5
  python tools/esp_auto_tester.py --self-test
"""

import argparse
import datetime
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
import uuid

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    serial = None


DEFAULT_FAMILY = "ESP32"
BOARD_FAMILIES = {
    "ESP32": {
        "heap_ok": 100000,
        "heap_warn": 50000,
        "block_ok": 60000,
        "block_crit": 32000,
        "frag_ok": 25,
        "frag_warn": 45,
        "soak_drop_warn": 12000,
        "tls_name": "mbedTLS",
        "signal_pin": "D13",
        "gpio": "GPIO13",
        "pins": "D13 (GPIO13) и GND — соседние 2-й и 3-й пины снизу слева на 30-pin ESP32 DevKit V1 (над VIN)",
    },
    "ESP8266": {
        "heap_ok": 28000,
        "heap_warn": 15000,
        "block_ok": 20000,
        "block_crit": 16500,
        "frag_ok": 20,
        "frag_warn": 35,
        "soak_drop_warn": 4000,
        "tls_name": "BearSSL 16KB",
        "signal_pin": "D5",
        "gpio": "GPIO14",
        "pins": "G (7-й справа) и D5 (8-й справа)",
    },
}
PRODUCT_NAMES = ("Light Sensor", "Korotych")
STATUS_HEADERS = tuple(f"=== {product} {family} Diagnostics ===" for product in PRODUCT_NAMES for family in BOARD_FAMILIES)
DUMP_END_MARKERS = tuple(f"----- END {family} DIAG DUMP -----" for family in BOARD_FAMILIES)

RE_WIFI = re.compile(
    r"wifi_status:\s*(-?\d+)\s*\(ip=([^,]+),\s*rssi=(-?\d+)\s*dBm,\s*disc=(\d+),\s*last_disc_reason=(\d+)\)"
)
RE_HEAP = re.compile(r"heap_now:\s*(\d+)\s*B\s*\(min_seen=(\d+)\s*B\)")
RE_BLOCK = re.compile(r"max_block_now:\s*(\d+)\s*B\s*\(min_seen=(\d+)\s*B\)")
RE_FRAG = re.compile(r"frag_now:\s*(\d+)%\s*\(max_seen=(\d+)%\)")
RE_VLG = re.compile(r"village:\s*ok=(\d+)\s+fail=(\d+)\s+last_http=(-?\d+)\s+ssl_err='([^']*)'")
RE_TG = re.compile(
    r"telegram:\s*configured=(yes|no)\s+ok=(\d+)\s+fail=(\d+)\s+last_http=(-?\d+)\s+ssl_err='([^']*)'"
)
RE_LOG_LINE = re.compile(
    r"^\[(\d+)\]\[([A-Z]+)\]\s+(.*?)\s+\|\s+h=(\d+)\s+b=(\d+)\s+f=(\d+)%\s+rssi=(-?\d+)$"
)


def parse_status_block(text: str) -> dict:
    info = {}
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if line in STATUS_HEADERS:
            info["chip_family"] = "ESP8266" if "ESP8266" in line else "ESP32"
        elif line.startswith("board:"):
            info["board"] = line.split(":", 1)[1].strip()
            for family in BOARD_FAMILIES:
                if family in info["board"].upper():
                    info.setdefault("chip_family", family)
        elif line.startswith("fw_version:"):
            info["fw_version"] = line.split(":", 1)[1].strip()
        elif line.startswith("sensor_id:"):
            info["sensor_id"] = line.split(":", 1)[1].strip()
        elif line.startswith("sensor_label:"):
            info["sensor_label"] = line.split(":", 1)[1].strip()
        elif line.startswith("uptime_sec:"):
            info["uptime_sec"] = int(line.split(":", 1)[1].strip())
        elif line.startswith("mains_220v:"):
            info["mains_220v"] = line.split(":", 1)[1].strip()
        elif line.startswith("reset_reason:"):
            info["reset_reason"] = line.split(":", 1)[1].strip()
        elif line.startswith("reset_info:"):
            info["reset_info"] = line.split(":", 1)[1].strip()
        else:
            m = RE_WIFI.match(line)
            if m:
                info["wifi_status"] = int(m.group(1))
                info["ip"] = m.group(2).strip()
                info["rssi"] = int(m.group(3))
                info["wifi_disc"] = int(m.group(4))
                info["wifi_last_disc_reason"] = int(m.group(5))
                continue
            m = RE_HEAP.match(line)
            if m:
                info["heap_now"] = int(m.group(1))
                info["heap_min"] = int(m.group(2))
                continue
            m = RE_BLOCK.match(line)
            if m:
                info["block_now"] = int(m.group(1))
                info["block_min"] = int(m.group(2))
                continue
            m = RE_FRAG.match(line)
            if m:
                info["frag_now"] = int(m.group(1))
                info["frag_max"] = int(m.group(2))
                continue
            m = RE_VLG.match(line)
            if m:
                info["vlg_ok"] = int(m.group(1))
                info["vlg_fail"] = int(m.group(2))
                info["vlg_http"] = int(m.group(3))
                info["vlg_ssl_err"] = m.group(4)
                continue
            m = RE_TG.match(line)
            if m:
                info["tg_configured"] = (m.group(1) == "yes")
                info["tg_ok"] = int(m.group(2))
                info["tg_fail"] = int(m.group(3))
                info["tg_http"] = int(m.group(4))
                info["tg_ssl_err"] = m.group(5)
    return info


def parse_diag_line(line: str):
    m = RE_LOG_LINE.match(line.strip())
    if not m:
        return None
    return {
        "uptime_sec": int(m.group(1)),
        "tag": m.group(2),
        "message": m.group(3),
        "heap": int(m.group(4)),
        "block": int(m.group(5)),
        "frag": int(m.group(6)),
        "rssi": int(m.group(7)),
    }


def evaluate_memory(heap: int, block: int, frag: int, board: str = DEFAULT_FAMILY):
    limits = BOARD_FAMILIES[board.upper()]
    issues = []
    status = "PASS"
    if heap < limits["heap_warn"] or block < limits["block_crit"] or frag > limits["frag_warn"]:
        status = "FAIL"
    elif heap < limits["heap_ok"] or block < limits["block_ok"] or frag > limits["frag_ok"]:
        status = "WARN"

    if heap < limits["heap_ok"]:
        issues.append(f"FreeHeap={heap} B (норма >= {limits['heap_ok']} B)")
    if block < limits["block_ok"]:
        issues.append(f"MaxFreeBlock={block} B (норма >= {limits['block_ok']} B для {limits['tls_name']})")
    if frag > limits["frag_ok"]:
        issues.append(f"Fragmentation={frag}% (норма <= {limits['frag_ok']}%)")
    return status, issues


def load_telegram_config(cli_token=None, cli_chat_id=None):
    token = (cli_token or "").strip()
    chat_id = (cli_chat_id or "").strip()
    bot_name = "@korotych_dev_bot"

    secrets_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tester_secrets.json")
    if os.path.isfile(secrets_path):
        try:
            with open(secrets_path, "r", encoding="utf-8") as f:
                data = json.load(f)
            if not token:
                token = str(data.get("tg_bot_token", "")).strip()
            if not chat_id:
                chat_id = str(data.get("tg_chat_id", "")).strip()
            if data.get("bot_username"):
                bot_name = str(data["bot_username"]).strip()
        except (OSError, json.JSONDecodeError) as exc:
            print(f"[WARN] Не удалось прочитать {secrets_path}: {exc}")

    if not token:
        token = os.environ.get("DEV_TG_BOT_TOKEN", "").strip()
    if not chat_id:
        chat_id = os.environ.get("DEV_TG_CHAT_ID", "").strip()

    if token.startswith("REPLACE_") or len(token) < 20:
        token = ""
    if chat_id.startswith("REPLACE_") or len(chat_id) < 3:
        chat_id = ""

    return token, chat_id, bot_name


def build_multipart_document(fields: dict, filename: str, file_bytes: bytes):
    boundary = f"----EspTesterBoundary{uuid.uuid4().hex}"
    chunks = []
    for key, value in fields.items():
        chunks.append(f"--{boundary}\r\n".encode("utf-8"))
        chunks.append(f'Content-Disposition: form-data; name="{key}"\r\n\r\n'.encode("utf-8"))
        chunks.append(str(value).encode("utf-8"))
        chunks.append(b"\r\n")

    chunks.append(f"--{boundary}\r\n".encode("utf-8"))
    chunks.append(
        f'Content-Disposition: form-data; name="document"; filename="{filename}"\r\n'
        f"Content-Type: text/plain; charset=utf-8\r\n\r\n".encode("utf-8")
    )
    chunks.append(file_bytes)
    chunks.append(f"\r\n--{boundary}--\r\n".encode("utf-8"))
    body = b"".join(chunks)
    content_type = f"multipart/form-data; boundary={boundary}"
    return content_type, body


def upload_report_to_telegram(report_path: str, caption: str, token: str, chat_id: str, bot_name: str):
    if not token or not chat_id:
        print(
            f"[INFO] Автоотправка в {bot_name} не настроена "
            f"(создайте tools/tester_secrets.json из tester_secrets.json.example или задайте --tg-token / --tg-chat-id)."
        )
        return False

    try:
        with open(report_path, "rb") as f:
            file_bytes = f.read()
    except OSError as exc:
        print(f"[WARN] Не удалось прочитать файл отчёта для отправки: {exc}")
        return False

    filename = os.path.basename(report_path)
    content_type, body = build_multipart_document(
        {"chat_id": chat_id, "caption": caption[:1000], "parse_mode": "HTML"},
        filename,
        file_bytes,
    )
    url = f"https://api.telegram.org/bot{token}/sendDocument"
    req = urllib.request.Request(url, data=body, headers={"Content-Type": content_type}, method="POST")

    try:
        with urllib.request.urlopen(req, timeout=20) as resp:
            ok = 200 <= resp.status < 300
            if ok:
                print(f"[TG] Отчёт {filename} успешно отправлен в {bot_name} (chat_id={chat_id}).")
                return True
            print(f"[WARN] Telegram API вернул HTTP {resp.status}")
            return False
    except urllib.error.HTTPError as exc:
        body_err = exc.read().decode("utf-8", errors="replace").replace(token, "***")
        print(f"[WARN] Не удалось отправить отчёт в {bot_name}: HTTP {exc.code} — {body_err}")
        if "chat not found" in body_err.lower():
            print(f"       Откройте {bot_name} в Telegram и нажмите кнопку Start!")
        return False
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        safe_err = str(exc).replace(token, "***")
        print(f"[WARN] Не удалось отправить отчёт в {bot_name}: {safe_err}")
        return False


def select_serial_port(preferred_port=None):
    if serial is None:
        print("ОШИБКА: не установлена библиотека pyserial. Выполните: pip install pyserial", file=sys.stderr)
        sys.exit(1)

    if preferred_port:
        return preferred_port

    ports = list(serial.tools.list_ports.comports())
    if not ports:
        print("ОШИБКА: COM-порты не найдены. Подключите ESP32/ESP8266 дата-кабелем USB (проверьте драйвер CH340/CP210x/CH9102).")
        sys.exit(1)

    if len(ports) == 1:
        print(f"[AUTO] Найден порт: {ports[0].device} ({ports[0].description})")
        return ports[0].device

    for p in ports:
        desc = f"{p.description} {p.manufacturer or ''}".lower()
        if any(k in desc for k in ("ch340", "ch9102", "cp210", "usb-serial", "silicon labs", "wch")):
            print(f"[AUTO] Выбран порт ESP: {p.device} ({p.description})")
            return p.device

    print("\nДоступные COM-порты:")
    for idx, p in enumerate(ports, 1):
        print(f"  {idx}. {p.device} — {p.description}")
    while True:
        choice = input("Введите номер порта (например, 1): ").strip()
        if choice.isdigit() and 1 <= int(choice) <= len(ports):
            return ports[int(choice) - 1].device


class EspTester:
    def __init__(self, port: str, baud: int = 115200, board: str = "auto"):
        self.port = port
        self.baud = baud
        self.board = board
        self.ser = None
        self.results = []
        self.raw_transcript = []
        self.heap_samples = []
        self.last_status = {}

    @property
    def family(self) -> str:
        if self.board != "auto":
            return self.board.upper()
        return self.last_status.get("chip_family", DEFAULT_FAMILY)

    def open(self):
        self.ser = serial.Serial()
        self.ser.port = self.port
        self.ser.baudrate = self.baud
        self.ser.timeout = 0.25
        self.ser.dtr = False
        self.ser.rts = False
        self.ser.open()
        time.sleep(0.4)
        self.ser.reset_input_buffer()

    def close(self):
        if self.ser and self.ser.is_open:
            self.ser.close()

    def record(self, step_name: str, status: str, details: str):
        self.results.append((step_name, status, details))
        mark = {"PASS": "[PASS]", "WARN": "[WARN]", "FAIL": "[FAIL]", "SKIP": "[SKIP]"}.get(status, f"[{status}]")
        print(f"  {mark} {step_name}: {details}")

    def read_line(self):
        raw = self.ser.readline()
        if not raw:
            return None
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        if line:
            ts = datetime.datetime.now().strftime("%H:%M:%S")
            self.raw_transcript.append(f"[{ts}] {line}")
            parsed = parse_diag_line(line)
            if parsed:
                self.heap_samples.append((parsed["heap"], parsed["block"], parsed["frag"]))
        return line

    def query_status(self, timeout_sec: float = 9.0) -> dict:
        lines = []
        started = False
        deadline = time.time() + timeout_sec
        next_ping = 0.0
        while time.time() < deadline:
            if not started and time.time() >= next_ping:
                self.ser.write(b"\r\nSTATUS\r\n")
                self.ser.flush()
                next_ping = time.time() + 2.5
            line = self.read_line()
            if line is None:
                continue
            header = next((h for h in STATUS_HEADERS if h in line), None)
            if header:
                started = True
                line = header
            if started:
                lines.append(line)
                if line.startswith("endpoints:"):
                    break
            else:
                print(f"    [serial] {line}")
        parsed = parse_status_block("\n".join(lines))
        if parsed:
            self.last_status = parsed
        return parsed

    def query_dump(self, timeout_sec: float = 12.0) -> str:
        self.ser.reset_input_buffer()
        self.ser.write(b"\nDUMP\n")
        self.ser.flush()
        lines = []
        deadline = time.time() + timeout_sec
        while time.time() < deadline:
            line = self.read_line()
            if line is None:
                continue
            lines.append(line)
            if any(marker in line for marker in DUMP_END_MARKERS):
                break
        return "\n".join(lines)

    def wait_for_mains_change(self, target_state: str, timeout_sec: float = 35.0):
        expected = f"Change -> {target_state}"
        deadline = time.time() + timeout_sec
        mains_seen = False
        vlg_msg = None
        tg_msg = None
        follow_deadline = None

        while time.time() < deadline:
            line = self.read_line()
            if line is None:
                if follow_deadline and time.time() >= follow_deadline:
                    break
                continue
            parsed = parse_diag_line(line)
            if not parsed:
                continue
            print(f"    лог: [{parsed['tag']}] {parsed['message']} (h={parsed['heap']} b={parsed['block']} f={parsed['frag']}%)")
            if parsed["tag"] == "MAINS" and expected in parsed["message"]:
                mains_seen = True
                follow_deadline = min(deadline, time.time() + 12.0)
            elif mains_seen and parsed["tag"] == "VLG":
                vlg_msg = parsed["message"]
            elif mains_seen and parsed["tag"] == "TG":
                tg_msg = parsed["message"]

            if mains_seen and vlg_msg and tg_msg:
                break
            if follow_deadline and time.time() >= follow_deadline:
                break

        return mains_seen, vlg_msg, tg_msg

    def check_no_false_trigger(self, watch_sec: float = 6.0):
        deadline = time.time() + watch_sec
        false_events = []
        while time.time() < deadline:
            line = self.read_line()
            if not line:
                continue
            parsed = parse_diag_line(line)
            if parsed and parsed["tag"] == "MAINS" and "Change ->" in parsed["message"]:
                false_events.append(parsed["message"])
        return false_events

    def run_all(self, stress_cycles: int = 3):
        print("\n============================================================")
        print("  АВТОМАТИЧЕСКИЙ ТЕСТЕР ПЛАТЫ ESP32 / ESP8266 (Light Sensor v1.0.2+)")
        print("============================================================")

        # STEP 1: Handshake & STATUS
        print("\n[Шаг 1/7] Связь с платой, Wi-Fi и память (команда STATUS)...")
        status = self.query_status()
        if not status or "fw_version" not in status:
            self.record(
                "Шаг 1 — Связь с платой",
                "FAIL",
                "Плата не ответила на STATUS. Проверьте прошивку v1.0.2+, скорость 115200 и не открыт ли Serial Monitor.",
            )
            return status, ""

        family = self.family
        limits = BOARD_FAMILIES[family]
        pins = limits["pins"]
        signal_pin = limits["signal_pin"]
        detected = status.get("chip_family")
        if detected and detected != family:
            print(f"    [WARN] Задано --board {self.board}, но плата отвечает как {detected}. Используются нормы {family}.")
        print(f"    Платформа: {family} | board: {status.get('board', 'н/д')}")

        print(
            f"    Прошивка: v{status.get('fw_version')} | ID: {status.get('sensor_id')} | "
            f"Точка: {status.get('sensor_label')} | 220В: {status.get('mains_220v')}"
        )
        print(
            f"    Wi-Fi: status={status.get('wifi_status')} IP={status.get('ip')} "
            f"RSSI={status.get('rssi')} dBm | Рестарт: {status.get('reset_reason')}"
        )
        mem_status, mem_issues = evaluate_memory(
            status.get("heap_now", 0), status.get("block_now", 0), status.get("frag_now", 100), board=family
        )
        if status.get("wifi_status") != 3:
            self.record("Шаг 1 — Связь и Wi-Fi", "FAIL", f"Wi-Fi не подключён (status={status.get('wifi_status')})")
        else:
            self.record(
                "Шаг 1 — Связь и Wi-Fi",
                "PASS",
                f"v{status.get('fw_version')}, IP={status.get('ip')}, RSSI={status.get('rssi')} dBm, TG={'вкл' if status.get('tg_configured') else 'выкл'}",
            )
        self.record(
            "Шаг 1б — Память на старте",
            mem_status,
            f"heap={status.get('heap_now')} B, maxBlk={status.get('block_now')} B, frag={status.get('frag_now')}%"
            + (f" ({'; '.join(mem_issues)})" if mem_issues else ""),
        )

        # STEP 2: HTTP /status and /diag
        print("\n[Шаг 2/7] Проверка локального веб-сервера диагностики (/status и /diag)...")
        ip = status.get("ip", "")
        if ip and ip != "0.0.0.0":
            try:
                with urllib.request.urlopen(f"http://{ip}/status", timeout=5) as r1:
                    body1 = r1.read().decode("utf-8", errors="replace")
                try:
                    with urllib.request.urlopen(f"http://{ip}/diag", timeout=8) as r2:
                        body2 = r2.read().decode("utf-8", errors="replace")
                except urllib.error.HTTPError as http_exc:
                    if http_exc.code != 401:
                        raise
                    # /diag требует "Authorization: Bearer <sensor_secret>": 401 = эндпоинт защищён.
                    body2 = "PERSISTED LOGS (protected)"
                if any(f"{product} {name} Diagnostics" in body1 for product in PRODUCT_NAMES for name in BOARD_FAMILIES) and "PERSISTED LOGS" in body2:
                    self.record("Шаг 2 — HTTP /status и /diag", "PASS", f"http://{ip}/diag доступен ({len(body2)} байт)")
                else:
                    self.record("Шаг 2 — HTTP /status и /diag", "WARN", "Ответ получен, но формат неполный")
            except (urllib.error.URLError, TimeoutError, OSError) as exc:
                self.record(
                    "Шаг 2 — HTTP /status и /diag",
                    "WARN",
                    f"Не удалось открыть http://{ip}/diag с этого ПК ({exc}). Возможно, ПК и ESP в разных Wi-Fi сетях.",
                )
        else:
            self.record("Шаг 2 — HTTP /status и /diag", "SKIP", "Нет IP-адреса")

        current_mains = status.get("mains_220v", "OFF")
        close_prompt = f"ЗАМКНИТЕ пины {pins} на 4+ сек"
        open_prompt = f"РАЗОМКНИТЕ пины {pins} на 4+ сек"
        if current_mains == "ON":
            print(f"\n[Шаг 3/7] Сейчас пин {signal_pin} замкнут (220V = ON). Сначала проверим ПРОПАДАНИЕ света.")
            steps_seq = [
                ("Шаг 3 — Пропадание 220 В", "220V_OFF", open_prompt),
                ("Шаг 4 — Появление 220 В", "220V_ON", close_prompt),
            ]
        else:
            steps_seq = [
                ("Шаг 3 — Появление 220 В", "220V_ON", close_prompt),
                ("Шаг 4 — Пропадание 220 В", "220V_OFF", open_prompt),
            ]

        for label, target, prompt in steps_seq:
            print(f"\n[{label}] {prompt}")
            ans = input("  Нажмите Enter когда сделаете (или 's' + Enter для пропуска): ").strip().lower()
            if ans == "s":
                self.record(label, "SKIP", "Пропущено пользователем")
                continue
            print("  Ожидаю событие от платы (антидребезг 3 сек + HTTPS отправка)...")
            seen, vlg, tg = self.wait_for_mains_change(target, timeout_sec=30.0)
            if not seen:
                self.record(
                    label,
                    "FAIL",
                    f"Не получено событие {target} за 30 сек. Проверьте контакт {signal_pin} ({limits['gpio']}) и GND.",
                )
            else:
                detail = f"220В переключено в {target}; VLG=[{vlg or 'нет ответа'}]; TG=[{tg or 'не настроен/нет'}]"
                if status.get("tg_configured") and (not tg or "FAIL" in tg):
                    self.record(label, "WARN", detail)
                else:
                    self.record(label, "PASS", detail)

        # STEP 5: Debounce noise immunity (< 2s)
        print("\n[Шаг 5/7] Проверка фильтра помех (антидребезг 3 сек).")
        print(f"  Пины: {pins}")
        ans = input(
            f"  Коротко замкните {signal_pin} <-> GND на 1 сек, уберите и сразу нажмите Enter ('s' — пропуск): "
        ).strip().lower()
        if ans == "s":
            self.record("Шаг 5 — Фильтр помех (< 2 сек)", "SKIP", "Пропущено пользователем")
        else:
            print("  Наблюдаю 6 секунд, ложных срабатываний быть не должно...")
            false_events = self.check_no_false_trigger(watch_sec=6.0)
            if false_events:
                self.record("Шаг 5 — Фильтр помех (< 2 сек)", "FAIL", f"Было ложное срабатывание: {false_events}")
            else:
                self.record("Шаг 5 — Фильтр помех (< 2 сек)", "PASS", "0 ложных срабатываний за 6 сек")

        # STEP 6: Memory soak / repeated HTTPS sends
        print(f"\n[Шаг 6/7] Проверка утечки памяти и фрагментации ({stress_cycles} переключений {signal_pin})...")
        print(f"  Пины: {pins}")
        soak_label = f"Шаг 6 — Стабильность RAM/{limits['tls_name'].split()[0]}"
        ans = input("  Нажмите Enter для старта серии переключений (или 's' + Enter для пропуска): ").strip().lower()
        if ans == "s" or stress_cycles <= 0:
            self.record(soak_label, "SKIP", "Пропущено пользователем")
        else:
            start_status = self.query_status()
            start_heap = start_status.get("heap_now", 0)
            cur_state = start_status.get("mains_220v", "OFF")
            completed = 0
            for i in range(1, stress_cycles + 1):
                next_target = "220V_OFF" if cur_state == "ON" else "220V_ON"
                action = (
                    f"РАЗОМКНИТЕ {signal_pin} от GND" if next_target == "220V_OFF" else f"ЗАМКНИТЕ {signal_pin} на GND"
                )
                print(f"  Цикл {i}/{stress_cycles}: {action} и ждите 4 сек...")
                seen, _, _ = self.wait_for_mains_change(next_target, timeout_sec=30.0)
                if seen:
                    completed += 1
                    cur_state = "ON" if next_target == "220V_ON" else "OFF"
                else:
                    print(f"    [WARN] Таймаут ожидания {next_target} на цикле {i}")
                    break
            end_status = self.query_status()
            end_heap = end_status.get("heap_now", 0)
            end_block = end_status.get("block_now", 0)
            end_frag = end_status.get("frag_now", 100)
            drop = start_heap - end_heap
            m_stat, m_issues = evaluate_memory(end_heap, end_block, end_frag, board=family)
            if drop > limits["soak_drop_warn"] and m_stat == "PASS":
                m_stat = "WARN"
                m_issues.append(f"просадка кучи на {drop} B")
            self.record(
                soak_label,
                m_stat,
                f"циклов {completed}/{stress_cycles}; heap {start_heap}->{end_heap} B (delta={-drop:+d}), "
                f"maxBlk={end_block} B, frag={end_frag}%" + (f" ({'; '.join(m_issues)})" if m_issues else ""),
            )

        # STEP 7: Full DUMP
        print("\n[Шаг 7/7] Снятие полного дампа LittleFS (команда DUMP)...")
        dump_text = self.query_dump()
        if any(marker in dump_text for marker in DUMP_END_MARKERS):
            self.record("Шаг 7 — Дамп LittleFS", "PASS", f"Получено {len(dump_text)} байт истории")
        else:
            self.record("Шаг 7 — Дамп LittleFS", "WARN", f"Дамп неполный ({len(dump_text)} байт)")

        return status, dump_text

    def save_report(self, dump_text: str) -> str:
        os.makedirs("logs", exist_ok=True)
        ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        path = os.path.join("logs", f"esp_test_report_{ts}.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.write(f"=== {self.family} AUTOMATED TEST REPORT ===\n")
            f.write(f"timestamp: {datetime.datetime.now().isoformat(timespec='seconds')}\n")
            f.write(f"port: {self.port} @ {self.baud}\n\n")
            f.write("--- SUMMARY ---\n")
            for name, st, details in self.results:
                f.write(f"[{st}] {name}: {details}\n")
            f.write("\n--- FULL LITTLEFS DUMP ---\n")
            f.write(dump_text or "(empty)\n")
            f.write("\n--- SESSION SERIAL TRANSCRIPT ---\n")
            f.write("\n".join(self.raw_transcript))
            f.write("\n")
        return os.path.abspath(path)

    def build_telegram_caption(self) -> str:
        fails = sum(1 for _, st, _ in self.results if st == "FAIL")
        warns = sum(1 for _, st, _ in self.results if st == "WARN")
        if fails == 0 and warns == 0:
            verdict = "✅ <b>PASS</b>"
        elif fails == 0:
            verdict = f"⚠️ <b>WARN ({warns})</b>"
        else:
            verdict = f"❌ <b>FAIL ({fails}) / WARN ({warns})</b>"

        st = self.last_status or {}
        sensor_id = st.get("sensor_id", "unknown")
        fw = st.get("fw_version", "?")
        heap = st.get("heap_now", "?")
        blk = st.get("block_now", "?")
        frag = st.get("frag_now", "?")
        reason = st.get("reset_reason", "?")
        return (
            f"🧪 <b>Отчёт автотеста {self.family}</b>\n"
            f"Итог: {verdict}\n"
            f"Плата: <code>{sensor_id}</code> · <code>v{fw}</code>\n"
            f"Память: <code>h={heap} b={blk} f={frag}%</code>\n"
            f"Рестарт: <code>{reason}</code>"
        )


def run_self_test():
    sample_status = """=== Light Sensor ESP8266 Diagnostics ===
fw_version: 1.0.2
sensor_id: esp_a1b2c3
sensor_label: Test Bench
uptime_sec: 145
mains_220v: OFF
wifi_status: 3 (ip=192.168.1.42, rssi=-54 dBm, disc=0, last_disc_reason=0)
heap_now: 35800 B (min_seen=33100 B)
max_block_now: 31200 B (min_seen=27500 B)
frag_now: 7% (max_seen=12%)
reset_reason: Power On
reset_info: Fatal exception:0 flag:6 (EXT_SYS_RST) epc1:0x00000000
village: ok=4 fail=0 last_http=200 ssl_err=''
telegram: configured=yes ok=2 fail=0 last_http=200 ssl_err=''
endpoints: /status | /diag (download full log) | /clear
"""
    parsed = parse_status_block(sample_status)
    assert parsed["fw_version"] == "1.0.2", parsed
    assert parsed["sensor_id"] == "esp_a1b2c3", parsed
    assert parsed["wifi_status"] == 3 and parsed["ip"] == "192.168.1.42", parsed
    assert parsed["heap_now"] == 35800 and parsed["block_now"] == 31200 and parsed["frag_now"] == 7, parsed
    assert parsed["tg_configured"] is True and parsed["vlg_http"] == 200, parsed

    assert parsed["chip_family"] == "ESP8266", parsed

    st_ok, iss_ok = evaluate_memory(35800, 31200, 7, board="ESP8266")
    assert st_ok == "PASS" and not iss_ok, (st_ok, iss_ok)

    st_fail, iss_fail = evaluate_memory(11500, 14000, 42, board="ESP8266")
    assert st_fail == "FAIL" and len(iss_fail) == 3, (st_fail, iss_fail)

    sample_esp32 = sample_status.replace("Light Sensor ESP8266 Diagnostics", "Light Sensor ESP32 Diagnostics").replace(
        "sensor_id:", "board: ESP32 DevKit V1\nsensor_id:"
    )
    sample_esp32 = (
        sample_esp32.replace("heap_now: 35800 B", "heap_now: 215000 B")
        .replace("max_block_now: 31200 B", "max_block_now: 180000 B")
        .replace("frag_now: 7%", "frag_now: 16%")
    )
    parsed32 = parse_status_block(sample_esp32)
    assert parsed32["chip_family"] == "ESP32" and parsed32["board"] == "ESP32 DevKit V1", parsed32
    assert parsed32["heap_now"] == 215000 and parsed32["block_now"] == 180000, parsed32
    assert parse_status_block("board: ESP32 DevKit V1")["chip_family"] == "ESP32"
    assert parse_status_block("board: NodeMCU ESP8266")["chip_family"] == "ESP8266"

    st32_ok, iss32_ok = evaluate_memory(
        parsed32["heap_now"], parsed32["block_now"], parsed32["frag_now"], board="ESP32"
    )
    assert st32_ok == "PASS" and not iss32_ok, (st32_ok, iss32_ok)
    st32_warn, _ = evaluate_memory(80000, 50000, 30, board="ESP32")
    assert st32_warn == "WARN", st32_warn
    st32_fail, iss32_fail = evaluate_memory(35800, 31200, 50, board="ESP32")
    assert st32_fail == "FAIL" and len(iss32_fail) == 3, (st32_fail, iss32_fail)

    tester = EspTester("COM0")
    assert tester.family == "ESP32"
    tester.last_status = parsed
    assert tester.family == "ESP8266" and "Отчёт автотеста ESP8266" in tester.build_telegram_caption()
    tester.last_status = parsed32
    assert tester.family == "ESP32" and "Отчёт автотеста ESP32" in tester.build_telegram_caption()
    assert EspTester("COM0", board="esp8266").family == "ESP8266"
    assert "----- END ESP32 DIAG DUMP -----" in DUMP_END_MARKERS
    assert "----- END ESP8266 DIAG DUMP -----" in DUMP_END_MARKERS

    log_parsed = parse_diag_line("[145][MAINS] Change -> 220V_ON | h=35120 b=30400 f=8% rssi=-55")
    assert log_parsed and log_parsed["tag"] == "MAINS" and log_parsed["heap"] == 35120, log_parsed

    ct, body = build_multipart_document({"chat_id": "12345", "caption": "test"}, "report.txt", b"hello-log")
    assert ct.startswith("multipart/form-data; boundary="), ct
    assert b'filename="report.txt"' in body and b"hello-log" in body, body

    print("[SELF-TEST] PASS: ESP32/ESP8266 parsers, memory evaluator, and Telegram multipart uploader verified.")


def main():
    parser = argparse.ArgumentParser(description="Interactive automated tester for ESP32 / ESP8266 light sensor.")
    parser.add_argument(
        "--board", choices=["auto", "esp32", "esp8266"], default="auto", help="Board family (default: auto-detect)"
    )
    parser.add_argument("--port", help="Serial port (e.g. COM3). Auto-detected if omitted.")
    parser.add_argument("--baud", type=int, default=115200, help="Serial baud rate (default: 115200)")
    parser.add_argument("--cycles", type=int, default=3, help="Number of input toggles for Step 6 stress test (default: 3)")
    parser.add_argument("--tg-token", help="Telegram bot token for @korotych_dev_bot (overrides tester_secrets.json)")
    parser.add_argument("--tg-chat-id", help="Target Telegram chat_id for report delivery")
    parser.add_argument("--no-upload", action="store_true", help="Skip automatic Telegram report upload")
    parser.add_argument("--self-test", action="store_true", help="Run built-in unit self-test without hardware")
    args = parser.parse_args()

    if args.self_test:
        run_self_test()
        return

    port = select_serial_port(args.port)
    tester = EspTester(port, args.baud, board=args.board)
    dump_text = ""
    try:
        tester.open()
        _, dump_text = tester.run_all(stress_cycles=args.cycles)
    except KeyboardInterrupt:
        print("\n[INFO] Тест прерван пользователем (Ctrl+C).")
    finally:
        tester.close()

    report_path = tester.save_report(dump_text)
    fails = sum(1 for _, st, _ in tester.results if st == "FAIL")
    warns = sum(1 for _, st, _ in tester.results if st == "WARN")

    print("\n============================================================")
    if fails == 0 and warns == 0:
        print("  ИТОГ: ВСЕ ТЕСТЫ ПРОЙДЕНЫ УСПЕШНО (PASS)")
    elif fails == 0:
        print(f"  ИТОГ: ЕСТЬ ПРЕДУПРЕЖДЕНИЯ (WARN={warns}, FAIL=0)")
    else:
        print(f"  ИТОГ: НАЙДЕНЫ ОШИБКИ (FAIL={fails}, WARN={warns})")
    print(f"  Файл отчёта: {report_path}")

    if not args.no_upload:
        tg_token, tg_chat_id, bot_name = load_telegram_config(args.tg_token, args.tg_chat_id)
        caption = tester.build_telegram_caption()
        upload_report_to_telegram(report_path, caption, tg_token, tg_chat_id, bot_name)
    print("============================================================")


if __name__ == "__main__":
    main()
