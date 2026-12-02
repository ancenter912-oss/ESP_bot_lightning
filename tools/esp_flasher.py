from __future__ import annotations

import argparse
import functools
import io
import json
import multiprocessing
import queue
import re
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
BOARD_UI_LABELS = {
    "esp32": "ESP32 (по умолчанию)",
    "esp8266": "ESP8266 (NodeMCU / D1 Mini)",
}
BOARD_UI_HINTS = {
    "esp32": "30-pin DOIT DevKit V1 / ESP-WROOM-32. Если прошивка не стартует — удерживайте кнопку BOOT.",
    "esp8266": "LoLin NodeMCU v3 / Wemos D1 Mini.",
}
ESP32_BOOT_HINT = (
    "Подсказка для ESP32: зажмите кнопку BOOT на плате, нажмите «Прошить» "
    "и отпустите BOOT после начала стирания/записи."
)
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
FLASH_GUIDE_STEPS = (
    ('Подготовьте кабель и компьютер',
     'Нужен USB-кабель, который передаёт данные (не только зарядку). Если плата не видна как COM-порт, установите драйвер CH340 или CP210x. Закройте монитор порта, Arduino IDE и другие программы, которые держат COM-порт.'),
    ('Выберите плату',
     'ESP8266 — LoLin NodeMCU v3 или Wemos D1 Mini. ESP32 — DOIT DevKit V1 (30 pin). Платформа выбирается кнопками вверху окна.'),
    ('Выберите режим прошивки',
     'Новая или «чужая» плата: оставьте галочку «Сохранить настройки» выключенной, память будет очищена. Плата уже работает в сети: включите «Сохранить настройки Wi-Fi и Telegram», тогда Wi-Fi и личный ключ датчика останутся.'),
    ('Подключите плату и нажмите «Прошить»',
     'Плата появится в списке портов. Нажмите «Прошить все USB-платы» или выделите нужную и нажмите «Прошить выделенные». ESP32: если застряло на Connecting, зажмите кнопку BOOT и отпустите после начала записи.'),
    ('Дождитесь окончания',
     'Не отключайте кабель, пока статус не станет «готово» и в журнале не появится версия прошивки. Обычно это меньше минуты.'),
    ('Первый запуск: Wi-Fi платы',
     'Новая плата откроет точку доступа Korotych-Light-Setup. Подключитесь к ней с телефона, выберите домашний Wi-Fi, введите пароль и название точки (например, улица). Поля токенов оставьте пустыми: пустое поле значит «не менять», символ «-» удаляет значение.'),
    ('Подключение к боту',
     'Датчик сам запросит подключение к общему боту. Администратор получит сообщение «Новый датчик просит подключение» и должен нажать «Одобрить».'),
    ('Если датчик не появился онлайн',
     'После чистой прошивки у датчика новый личный ключ. Если бот его не принимает, в боте откройте Админка, Датчики и нажмите кнопку 🔑 у этого датчика (сброс личного ключа), затем перезагрузите плату.'),
    ('Проверьте работу',
     'В боте: Админка, Датчики. Датчик должен быть онлайн. Проверка без пайки: ESP8266 замкните D5 и G, ESP32 замкните D13 и GND, в боте появится «свет есть».'),
    ('Дальше обновления по воздуху',
     'Новые версии устанавливаются сами (OTA), прошивка подписана. Кабель нужен только если автообновление не проходит или плата сброшена.'),
)
JOB_EXIT_GRACE_SEC = 1.0


def guide_text() -> str:
    return "\n".join(f"{i}. {title}\n   {body}" for i, (title, body) in enumerate(FLASH_GUIDE_STEPS, 1))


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
        raise ValueError(f"Файл прошивки слишком мал ({len(data)} байт, нужно не меньше {min_size})")
    if is_merged:
        for offset, part in ((ESP32_BOOTLOADER_OFFSET, "загрузчика"), (ESP32_APP_OFFSET, "приложения")):
            if data[offset] != ESP_IMAGE_MAGIC:
                raise ValueError(
                    f"Некорректный объединённый образ ESP32: заголовок {part} по адресу 0x{offset:X} "
                    f"равен 0x{data[offset]:02X}, ожидается 0xE9 (нужен файл firmware.merged.bin)"
                )
    elif data[0] != ESP_IMAGE_MAGIC:
        raise ValueError(
            f"Некорректный заголовок {board.upper()} (0x{data[0]:02X}, ожидается 0xE9, нужен файл firmware.bin)"
        )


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
        raise ValueError("Не установлен модуль cryptography: подпись прошивки проверить нельзя") from exc
    key_pem = (pem or OTA_PUBLIC_KEY_PEM).strip()
    if not key_pem:
        raise ValueError("В установщик не встроен публичный ключ подписи прошивок")
    public_key = serialization.load_pem_public_key(key_pem.encode("utf-8"))
    try:
        public_key.verify(signature, f"{version}\n".encode("utf-8") + app, padding.PKCS1v15(), hashes.SHA256())
    except InvalidSignature as exc:
        raise ValueError("Подпись прошивки не совпала: файл повреждён или подделан") from exc


def _verify_image_set(
    data: bytes, app: bytes, version: str, signature: bytes, board: str, keep_config: bool
) -> None:
    _validate_firmware_bytes(data, board, keep_config)
    if ALLOW_UNSIGNED:
        return
    if not signature:
        raise ValueError(f"нет файла подписи {SIGNATURE_NAME}")
    verify_firmware_signature(app, version, signature)
    if board == "esp32" and not keep_config and data[ESP32_APP_OFFSET:ESP32_APP_OFFSET + len(app)] != app:
        raise ValueError("объединённый образ ESP32 не содержит подписанное приложение")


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

    for attempt in (1, 2):
        try:
            _emit(log_cb, f"Проверка актуальной версии {board.upper()} на GitHub...")
            raw_base = resolve_raw_base(board)
            ver = fetch_remote_version(board, timeout=10.0, base=raw_base)
            _emit(log_cb, f"Скачивание {bin_name} v{ver}...")
            data = _download_bytes(f"{raw_base}/{bin_name}", timeout=60.0)
            app = _download_bytes(f"{raw_base}/{APP_BIN_NAME}", timeout=60.0) if is_merged else data
            try:
                signature = _download_bytes(f"{raw_base}/{SIGNATURE_NAME}", timeout=20.0)
            except (urllib.error.URLError, TimeoutError, OSError):
                signature = b""
            _verify_image_set(data, app, ver, signature, board, keep_config)
            target_bin.write_bytes(data)
            _emit(log_cb, f"Прошивка v{ver} загружена с GitHub, подпись проверена ({len(data)} байт).")
            return target_bin, ver, "GitHub"
        except (urllib.error.URLError, TimeoutError, OSError, ValueError) as exc:
            if attempt == 1 and isinstance(exc, ValueError):
                _emit(log_cb, f"Файлы на GitHub ещё обновляются ({exc}). Повтор через 3 с...")
                time.sleep(3.0)
                continue
            _emit(log_cb, f"Не удалось загрузить с GitHub ({exc}). Пробуем встроенную копию...")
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
            _verify_image_set(data, app, ver, signature, board, keep_config)
            target_bin.write_bytes(data)
            _emit(
                log_cb,
                f"Используется встроенная прошивка v{ver} ({len(data)} байт). Она может быть старше версии на GitHub; "
                "после запуска плата сама обновится по воздуху.",
            )
            return target_bin, ver, "Local"

    raise RuntimeError(
        f"Не удалось скачать прошивку с GitHub, и встроенная копия "
        f"{BOARD_PROFILES[board]['local_dir']}/{bin_name} не найдена."
    )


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
                raise RuntimeError(f"esptool завершился с кодом {code}") from exc
    finally:
        capture.flush()
        sys.stdout = old_stdout
        sys.stderr = old_stderr


def flash_firmware(
    port: str,
    bin_path: Path,
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    baud: int = 460800,
    log_cb: Optional[Callable[[str], None]] = None,
) -> None:
    if not port:
        raise ValueError("Не выбран COM-порт")
    if not bin_path.is_file():
        raise FileNotFoundError(f"Файл прошивки не найден: {bin_path}")

    base_args = ["--chip", BOARD_PROFILES[board]["chip"], "--port", port, "--baud", str(baud)]
    offset = firmware_offset(board, keep_config)

    try:
        if not keep_config:
            _emit(log_cb, f"Очистка памяти платы на {port} (erase-flash)...")
            run_esptool_args(base_args + ["erase-flash"], log_cb=log_cb)

        _emit(log_cb, f"Запись прошивки на {port} ({offset}, baud={baud})...")
        run_esptool_args(base_args + ["write-flash", "-z", offset, str(bin_path)], log_cb=log_cb)
    except Exception as exc:
        if board != "esp32":
            raise
        raise RuntimeError(f"{exc}\n{ESP32_BOOT_HINT}") from exc


def verify_boot_status(
    port: str,
    timeout_sec: float = 10.0,
    log_cb: Optional[Callable[[str], None]] = None,
) -> dict:
    _emit(log_cb, "Ожидание перезагрузки платы (2.5 с)...")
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
        _emit(log_cb, f"Проверка STATUS пропущена ({exc}).")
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
            raise ValueError("Адрес бота: нужен вид https://имя-сервиса.onrender.com без пути")
        commands.append(f"SERVER {server}")
    if village:
        if len(village.encode("utf-8")) > 47 or not village.isprintable():
            raise ValueError("Название посёлка слишком длинное (до 23 русских букв)")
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
                _emit(log_cb, f"Настройка принята: {pending.pop(0)}")
                received = b""
    finally:
        if ser.is_open:
            ser.close()
    if pending:
        raise RuntimeError(
            f"Плата не подтвердила настройку «{pending[0]}». Нужна прошивка 1.0.25 (ESP8266) или 2.0.7 (ESP32) и новее."
        )


def _flash_job_worker(
    port: str, bin_path: str, board: str, keep_config: bool, baud: int, events, setup: tuple = ()
) -> None:
    def log(msg: str) -> None:
        events.put(("log", port, msg))

    try:
        flash_firmware(port, Path(bin_path), board=board, keep_config=keep_config, baud=baud, log_cb=log)
        if setup:
            provision_board(port, list(setup), log_cb=log)
        status = verify_boot_status(port, log_cb=log)
        events.put(("done", port, True, "", status))
    except Exception as exc:
        events.put(("done", port, False, str(exc), {}))


def _start_process_job(
    port: str, bin_path: Path, board: str, keep_config: bool, baud: int, events, setup: tuple = ()
):
    ctx = multiprocessing.get_context("spawn")
    proc = ctx.Process(
        target=_flash_job_worker,
        args=(port, str(bin_path), board, keep_config, baud, events, setup),
        daemon=True,
    )
    proc.start()
    return proc


def flash_many(
    ports: list[str],
    bin_path: Path,
    board: str = DEFAULT_BOARD,
    keep_config: bool = False,
    baud: int = 460800,
    max_parallel: int = DEFAULT_MAX_PARALLEL,
    on_event: Optional[Callable[[tuple], None]] = None,
    start_job: Optional[Callable] = None,
    setup: tuple = (),
) -> dict[str, dict]:
    if start_job is None:
        events = multiprocessing.get_context("spawn").Queue()
        starter = functools.partial(_start_process_job, setup=tuple(setup))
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
                results[port] = {"ok": False, "error": f"Не удалось запустить прошивку: {exc}", "status": {}}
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
                    finish(port, False, f"Процесс прошивки завершился аварийно (код {code})", {})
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
    from tkinter import ttk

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
            self.board_hint_var = tk.StringVar(value=BOARD_UI_HINTS[initial_board])
            self.version_var = tk.StringVar(value="Актуальная прошивка: проверка GitHub...")
            self.port_status_var = tk.StringVar(value="Поиск USB-портов плат...")
            self.keep_config_var = tk.BooleanVar(value=False)
            self.auto_flash_var = tk.BooleanVar(value=False)
            self.server_var = tk.StringVar(value="")
            self.village_var = tk.StringVar(value="")
            self.beta_var = tk.BooleanVar(value=False)
            self.max_parallel_var = tk.IntVar(value=max(1, int(max_parallel)))
            self.banner_var = tk.StringVar(value=self._idle_banner_text())

            self._build_ui()
            self._start_version_check()
            self._poll_queue()
            self._poll_ports()

        def _idle_banner_text(self) -> str:
            return (
                f"Подключите одну или несколько плат {self.board_var.get().upper()} через USB-хаб "
                "и нажмите «Прошить все USB-платы»."
            )

        def _build_ui(self) -> None:
            pad = {"padx": 14, "pady": 6}
            top = ttk.Frame(self)
            top.pack(fill="x", **pad)
            ttk.Label(top, text="LightBotESPFlasher", font=("Segoe UI", 14, "bold")).pack(anchor="w")
            ttk.Label(top, textvariable=self.version_var, font=("Segoe UI", 10)).pack(anchor="w", pady=(2, 0))
            ttk.Button(top, text="Пошаговая инструкция", command=self._show_guide).pack(anchor="e")

            board_box = ttk.LabelFrame(self, text="Платформа")
            board_box.pack(fill="x", **pad)
            board_row = ttk.Frame(board_box)
            board_row.pack(fill="x", padx=10, pady=(6, 2))
            self.board_buttons = []
            for key, label in BOARD_UI_LABELS.items():
                btn = ttk.Radiobutton(
                    board_row,
                    text=label,
                    value=key,
                    variable=self.board_var,
                    command=self._on_board_change,
                )
                btn.pack(side="left", padx=(0, 18))
                self.board_buttons.append(btn)
            ttk.Label(board_box, textvariable=self.board_hint_var, font=("Segoe UI", 9)).pack(
                anchor="w", padx=10, pady=(0, 6)
            )

            port_box = ttk.LabelFrame(self, text="Платы (USB) — выделите нужные или прошейте все")
            port_box.pack(fill="x", **pad)
            tree_row = ttk.Frame(port_box)
            tree_row.pack(fill="x", padx=10, pady=(8, 4))
            self.port_tree = ttk.Treeview(
                tree_row, columns=("port", "desc", "status"), show="headings", height=6, selectmode="extended"
            )
            self.port_tree.heading("port", text="Порт")
            self.port_tree.heading("desc", text="Устройство")
            self.port_tree.heading("status", text="Статус")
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
            ttk.Button(info_row, text="Обновить", command=self._refresh_ports_once).pack(side="right")

            opts = ttk.LabelFrame(self, text="Режим прошивки")
            opts.pack(fill="x", **pad)
            self.keep_config_chk = ttk.Checkbutton(
                opts,
                text="Сохранить настройки Wi-Fi и Telegram (не стирать память)",
                variable=self.keep_config_var,
                command=self._start_version_check,
            )
            self.keep_config_chk.pack(anchor="w", padx=10, pady=(6, 2))
            ttk.Checkbutton(
                opts,
                text="Автоматически прошивать каждую новую подключённую плату (конвейер)",
                variable=self.auto_flash_var,
            ).pack(anchor="w", padx=10, pady=(2, 2))
            for caption, variable in (
                ("Адрес бота (пусто = бот Коротича)", self.server_var),
                ("Посёлок (метка платы, по желанию)", self.village_var),
            ):
                field_row = ttk.Frame(opts)
                field_row.pack(fill="x", padx=10, pady=(2, 2))
                ttk.Label(field_row, text=caption, width=36).pack(side="left")
                ttk.Entry(field_row, textvariable=variable).pack(side="left", fill="x", expand=True)
            ttk.Checkbutton(
                opts,
                text="Тестовая плата: получать обновления из канала beta",
                variable=self.beta_var,
            ).pack(anchor="w", padx=10, pady=(2, 2))
            par_row = ttk.Frame(opts)
            par_row.pack(anchor="w", padx=10, pady=(2, 8))
            ttk.Label(par_row, text="Одновременно прошивать до").pack(side="left")
            ttk.Spinbox(par_row, from_=1, to=32, width=4, textvariable=self.max_parallel_var).pack(
                side="left", padx=6
            )
            ttk.Label(par_row, text="плат").pack(side="left")

            act = ttk.Frame(self)
            act.pack(fill="x", **pad)
            self.flash_all_btn = ttk.Button(act, text="Прошить все USB-платы", command=self._on_flash_all_click)
            self.flash_all_btn.pack(side="left", fill="x", expand=True, ipady=8)
            self.flash_sel_btn = ttk.Button(act, text="Прошить выделенные", command=self._on_flash_selected_click)
            self.flash_sel_btn.pack(side="left", fill="x", expand=True, ipady=8, padx=(8, 0))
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

            log_frame = ttk.LabelFrame(self, text="Журнал прошивки")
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
            win.title("Пошаговая инструкция по прошивке")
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

        def _on_board_change(self) -> None:
            self.board_hint_var.set(BOARD_UI_HINTS[self.board_var.get()])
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
            short = board.upper()
            self.version_var.set(f"Актуальная прошивка {short}: проверка GitHub...")

            def worker() -> None:
                try:
                    ver = fetch_remote_version(board, timeout=8.0, base=resolve_raw_base(board))
                    text = f"Актуальная прошивка {short} на GitHub: v{ver}"
                except Exception:
                    fb = get_local_fallback_dir(board, keep_config)
                    if fb is not None and (fb / "version.txt").is_file():
                        lv = (fb / "version.txt").read_text(encoding="utf-8", errors="replace").strip()
                        text = f"Офлайн-режим: локальная прошивка {short} v{lv}"
                    else:
                        text = f"GitHub недоступен для {short} (проверьте интернет перед прошивкой)"
                self._queue.put(("version", (board, keep_config, text)))

            threading.Thread(target=worker, daemon=True).start()

        def _status_tag(self, port: str) -> str:
            text = self._port_status.get(port, "")
            if port in self._active_ports:
                return "busy"
            if text.startswith("OK"):
                return "ok"
            if text.startswith("Ошибка"):
                return "err"
            info = self._ports_data.get(port)
            if info is not None and info["score"] <= 0:
                return "other"
            return ""

        def _render_port_row(self, port: str) -> None:
            info = self._ports_data.get(port, {"description": "(отключена)"})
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
                self.port_status_var.set(f"Найдено USB-плат: {len(usb_devs)} ({', '.join(usb_devs)})")
            elif ports:
                self.port_status_var.set("Есть COM-порты, но не похоже на CH340/CP2102/CH9102")
            else:
                self.port_status_var.set(
                    f"Подключите платы {self.board_var.get().upper()} по USB (драйвер CH340/CP2102/CH9102)..."
                )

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

        def _start_batch(self, ports: list[str]) -> None:
            board = self.board_var.get()
            ports = sorted({p for p in ports if p and p not in self._active_ports})
            if not ports:
                if not self._active_ports:
                    self._set_banner(
                        f"Не найдено свободных COM-портов. Подключите {board.upper()} по USB и попробуйте снова.",
                        "err",
                    )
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
                self._port_status[port] = "В очереди"
                self._render_port_row(port)
            self._update_busy_state()
            self._set_banner(
                f"Идёт прошивка {board.upper()} на {len(ports)} плат(е/ах): {', '.join(ports)}. Не отключайте USB.",
                "info",
            )
            self._append_log(
                f"=== Старт прошивки {BOARD_PROFILES[board]['name']} на {', '.join(ports)} "
                f"(erase_all={not keep_config}, параллельно до {limit}) ==="
            )

            def log(msg: str) -> None:
                self._queue.put(("log", msg))

            def on_event(ev: tuple) -> None:
                self._queue.put(("job", ev))

            def worker() -> None:
                ver, src = "", ""
                results: dict[str, dict] = {}
                try:
                    with tempfile.TemporaryDirectory(prefix="korotych_esp_") as tmp:
                        bin_path, ver, src = fetch_latest_firmware(
                            Path(tmp), board=board, keep_config=keep_config, log_cb=log
                        )
                        results = flash_many(
                            ports,
                            bin_path,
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
                self._queue.put(("batch_done", (ports, results, ver, src, keep_config)))

            threading.Thread(target=worker, daemon=True).start()

        def _handle_job_event(self, ev: tuple) -> None:
            kind, port = ev[0], ev[1]
            if kind == "start":
                self._port_status[port] = "Прошивка..."
                self._append_log(f"[{port}] старт")
            elif kind == "log":
                self._append_log(f"[{port}] {ev[2]}")
                return
            elif kind == "done":
                _, _, ok, error, status = ev
                self._active_ports.discard(port)
                if ok:
                    fw = status.get("fw_version") if status else ""
                    self._port_status[port] = f"OK{' v' + fw if fw else ''}"
                    self._append_log(f"[{port}] === УСПЕШНО ===")
                else:
                    first_line = (error or "неизвестная ошибка").splitlines()[0]
                    self._port_status[port] = f"Ошибка: {first_line}"
                    self._append_log(f"[{port}] === ОШИБКА: {error} ===")
            self._render_port_row(port)

        def _handle_batch_done(self, payload: tuple) -> None:
            ports, results, ver, src, keep_config = payload
            self._batch_count = max(0, self._batch_count - 1)
            for port in ports:
                self._active_ports.discard(port)
                self._render_port_row(port)
            self._update_busy_state()
            ok_ports = [p for p in ports if results.get(p, {}).get("ok")]
            bad_ports = [p for p in ports if p not in ok_ports]
            if self._active_ports:
                busy_txt = f" Ещё прошиваются: {', '.join(sorted(self._active_ports))}."
            else:
                busy_txt = ""
            if not bad_ports:
                tail = (
                    "настройки Wi-Fi сохранены."
                    if keep_config
                    else "Подключитесь с телефона к Wi-Fi «Korotych-Light-Setup» и одобрите датчики в боте."
                )
                self._set_banner(f"ГОТОВО! v{ver} ({src}) прошита на {len(ok_ports)} плат(ы): {tail}{busy_txt}", "ok")
            else:
                self._set_banner(
                    f"Успешно: {len(ok_ports)}, ошибки: {len(bad_ports)} ({', '.join(bad_ports)}). "
                    f"Подробности в журнале.{busy_txt}",
                    "err",
                )
            self._append_log(f"=== Итог: OK {len(ok_ports)}/{len(ports)} ===")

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
) -> int:
    print(f"[INFO] Платформа: {BOARD_PROFILES[board]['name']}")
    ports = [p for p in (ports or []) if p]
    if not ports:
        detected = detect_esp_ports()
        if not detected:
            print(f"[ERROR] COM-порты не найдены. Подключите плату {board.upper()} по USB.")
            return 1
        if flash_all:
            ports = [p["device"] for p in detected if p["score"] > 0]
            if not ports:
                print("[ERROR] USB-платы (CH340/CP2102/CH9102) не найдены.")
                return 1
            print(f"[INFO] Найдено USB-плат: {len(ports)} ({', '.join(ports)})")
        else:
            ports = [detected[0]["device"]]
            print(f"[INFO] Выбран порт: {ports[0]} ({detected[0]['description']})")

    def on_event(ev: tuple) -> None:
        kind, port = ev[0], ev[1]
        if kind == "start":
            print(f"[{port}] старт", flush=True)
        elif kind == "log":
            print(f"[{port}] {ev[2]}", flush=True)

    try:
        with tempfile.TemporaryDirectory(prefix="korotych_esp_") as tmp:
            bin_path, ver, src = fetch_latest_firmware(Path(tmp), board=board, keep_config=keep_config)
            results = flash_many(
                ports,
                bin_path,
                board=board,
                keep_config=keep_config,
                baud=baud,
                max_parallel=max_parallel,
                on_event=on_event,
                setup=setup,
            )
    except Exception as exc:
        print(f"[ERROR] {exc}")
        return 1

    failed = 0
    print(f"=== Итог (v{ver}, {src}) ===")
    for port in ports:
        res = results.get(port, {"ok": False, "error": "нет результата", "status": {}})
        status = res["status"]
        if not res["ok"]:
            failed += 1
            print(f"[ERROR] {port}: {res['error']}")
        elif status.get("responded"):
            print(f"[OK] {port}: плата ответила fw={status['fw_version']} id={status['sensor_id']}")
        else:
            print(f"[OK] {port}: прошито (новая плата откроет Wi-Fi Korotych-Light-Setup)")
    print(f"[INFO] Успешно {len(ports) - failed}/{len(ports)}")
    return 0 if failed == 0 else 1


def run_self_test() -> int:
    from unittest import mock

    guide = guide_text()
    assert len(FLASH_GUIDE_STEPS) >= 8 and "Korotych-Light-Setup" in guide and "Одобрить" in guide
    assert all(f"{i}. " in guide for i in range(1, len(FLASH_GUIDE_STEPS) + 1))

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

    with tempfile.TemporaryDirectory(prefix="korotych_sigtest_") as sig_tmp:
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
            except ValueError:
                pass
            (unsigned_dir / "firmware.bin.sig").write_bytes(signature)
            out, ver, src = fetch_latest_firmware(sig_path / "signed_out", board="esp8266", local_fallback_dir=unsigned_dir)
            assert src == "Local" and ver == sig_ver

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

    with tempfile.TemporaryDirectory(prefix="korotych_selftest_") as tmp:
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
            with mock.patch.object(esptool, "main", side_effect=record_call):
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
            assert (ESP32_BOOT_HINT in message) == (board == "esp32"), message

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
        assert not multi["COM_CRASH"]["ok"] and "аварийно" in multi["COM_CRASH"]["error"]
        assert peak["max"] == 2, peak
        assert sum(1 for ev in seen if ev[0] == "done") == 5
        assert ("log", "COM2", "fake write") in seen

        real = flash_many(["COM_KOROTYCH_NOPE_1", "COM_KOROTYCH_NOPE_2"], dummy_bin, board="esp8266", keep_config=True)
        assert set(real) == {"COM_KOROTYCH_NOPE_1", "COM_KOROTYCH_NOPE_2"}, real
        assert not any(r["ok"] for r in real.values()), real
        assert all("аварийно" not in r["error"] for r in real.values()), real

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

    print("[SELF-TEST] PASS: port scoring, ESP32/ESP8266 validation, fallback, flash args, parallel multi-port flashing and esptool capture verified.")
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
        "--board", choices=["esp32", "esp8266"], default=DEFAULT_BOARD, help="Target board (default: esp32)"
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
    parser.add_argument("--baud", type=int, default=460800, help="Flash baud rate (default: 460800)")
    parser.add_argument("--server", default="", help="Bot address stored on the board, e.g. https://name.onrender.com")
    parser.add_argument("--village", default="", help="Village label stored on the board")
    parser.add_argument("--channel", choices=["beta", "stable"], default="", help="OTA update channel of the board")
    args = parser.parse_args()
    if args.allow_unsigned:
        globals()["ALLOW_UNSIGNED"] = True

    if args.guide:
        print(guide_text())
        return 0
    if args.self_test:
        return run_self_test()
    if args.cli:
        try:
            setup = tuple(build_setup_commands(args.server, args.village, args.channel))
        except ValueError as exc:
            print(f"[ERROR] {exc}")
            return 1
        return run_cli_flash(args.port, args.keep_config, args.baud, args.board, args.all, args.max_parallel, setup)

    app_cls = _build_gui_class(args.board, args.max_parallel, args.baud)
    app = app_cls()
    app.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
