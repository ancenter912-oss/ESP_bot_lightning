#!/usr/bin/env python
"""Local zero-CI builder & signer for ESP32, ESP32-C3, XIAO ESP32-C6 and ESP8266 firmware."""
from __future__ import annotations

import argparse, importlib.util, os, re, shutil, struct, subprocess, sys
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parent.parent
KEY_FILE = Path.home() / ".korotych-ota" / "ota_signing_private.pem"
PUB_KEY = ROOT / "ota_public.pem"
ESP_BUILD = Path.home() / "esp-build"
ESP_BUILD_CONFIG = ESP_BUILD / "arduino-cli.yaml"
DEFAULT_DATA_DIR = Path.home() / "AppData/Local/Arduino15"
OTA_SLOT_BYTES = 1966080
FLASH_BYTES = 4 * 1024 * 1024
APP_OFFSET = 0x10000
BOARD_TAG_RE = re.compile(rb"LSBOARD=([A-Za-z0-9_]+);")
XIAO_MIN_SPIFFS = (
    "--build-property", "build.partitions=min_spiffs",
    "--build-property", f"upload.maximum_size={OTA_SLOT_BYTES}",
)


class Board(NamedTuple):
    sketch: str
    fqbn: str
    props: tuple[str, ...]
    chip: str | None
    core: str
    version: str
    tagged: bool = False
    native_merged: bool = False


BOARDS = {
    "esp32": Board("esp32/light_sensor_esp32_opto", "esp32:esp32:esp32:PartitionScheme=default", (), "esp32", "esp32:esp32", "2.0.17"),
    "esp8266": Board("esp8266/light_sensor_esp8266_opto", "esp8266:esp8266:nodemcuv2:xtal=160,eesz=4M1M", (), None, "esp8266:esp8266", "3.1.2"),
    "esp32c3": Board("esp32cx/light_sensor_esp32cx_pzem", "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs", (), "esp32c3", "esp32:esp32", "3.3.13", True, True),
    "esp32c6xiao": Board("esp32cx/light_sensor_esp32cx_pzem", "esp32:esp32:XIAO_ESP32C6:CDCOnBoot=cdc", XIAO_MIN_SPIFFS, "esp32c6", "esp32:esp32", "3.3.13", True, True),
}
STAGED_FILES = ("firmware.bin", "firmware.bin.sig", "version.txt", "firmware.merged.bin")
CHIPS = {
    "esp32": (0x0000, "0x1000", ("--flash-mode", "dio", "--flash-freq", "40m", "--flash-size", "4MB")),
    "esp32c3": (0x0005, "0x0", ("--flash-mode", "keep", "--flash-freq", "keep", "--flash-size", "keep")),
    "esp32c6": (0x000D, "0x0", ("--flash-mode", "keep", "--flash-freq", "keep", "--flash-size", "keep")),
}


def find_tool(name: str, fallbacks: tuple[str, ...]) -> str:
    found = shutil.which(name)
    if found:
        return found
    for p in fallbacks:
        if Path(p).exists():
            return p
    sys.exit(f"{name} not found in PATH or known locations")


def find_config() -> Path | None:
    env = os.environ.get("ARDUINO_CONFIG_FILE")
    if env and Path(env).exists():
        return Path(env)
    return ESP_BUILD_CONFIG if ESP_BUILD_CONFIG.exists() else None


def find_data_dir(config: Path | None) -> Path:
    if config:
        m = re.search(r"^\s*data:\s*(.+?)\s*$", config.read_text(encoding="utf-8"), re.MULTILINE)
        if m:
            return Path(m.group(1).strip("'\""))
    return DEFAULT_DATA_DIR


def core_versions(data_dir: Path, core: str) -> list[str]:
    vendor, arch = core.split(":")
    base = data_dir / "packages" / vendor / "hardware" / arch
    return sorted(p.name for p in base.iterdir() if p.is_dir()) if base.is_dir() else []


def find_boot_app0(data_dir: Path, versions: list[str]) -> Path:
    bases = []
    for d in (data_dir, DEFAULT_DATA_DIR):
        b = d / "packages/esp32/hardware/esp32"
        if b not in bases:
            bases.append(b)
    for base in bases:
        for ver in [*reversed(versions), "2.0.17"]:
            exact = base / ver / "tools/partitions/boot_app0.bin"
            if exact.exists():
                return exact
    for base in bases:
        hits = sorted(base.rglob("boot_app0.bin")) if base.is_dir() else []
        if hits:
            return hits[-1]
    sys.exit(f"boot_app0.bin not found under {', '.join(map(str, bases))}")


def find_esptool(data_dir: Path) -> list[str]:
    if importlib.util.find_spec("esptool"):
        return [sys.executable, "-m", "esptool"]
    hits = sorted((data_dir / "packages/esp32/tools/esptool_py").glob("*/esptool*"))
    hits = [h for h in hits if h.stem == "esptool"]
    if not hits:
        sys.exit(f"esptool not found: install it (pip install esptool) or the esp32 core under {data_dir}")
    return [str(hits[-1])]


def check_chip_id(bin_path: Path, chip: str) -> None:
    head = bin_path.read_bytes()[:16]
    want = CHIPS[chip][0]
    if len(head) < 14 or head[0] != 0xE9:
        sys.exit(f"{bin_path} is not an ESP image (magic byte)")
    got = struct.unpack_from("<H", head, 12)[0]
    if got != want:
        sys.exit(f"{bin_path} chip_id 0x{got:04X} != 0x{want:04X} expected for {chip}")


def check_board_tag(bin_path: Path, board: str) -> None:
    tags = sorted({t.decode("ascii") for t in BOARD_TAG_RE.findall(bin_path.read_bytes())})
    if tags != [board]:
        sys.exit(f"{bin_path} board tags {tags or 'none'}: expected exactly LSBOARD={board}; (the device rejects OTA images without it)")


def check_native_merged(merged: Path, app: Path) -> None:
    data = merged.read_bytes()
    if len(data) != FLASH_BYTES:
        sys.exit(f"{merged} is {len(data)} bytes, expected {FLASH_BYTES} (padded to 4 MB like CI)")
    app_data = app.read_bytes()
    if data[APP_OFFSET:APP_OFFSET + len(app_data)] != app_data:
        sys.exit(f"{merged} has no app image at 0x{APP_OFFSET:X}")


def sign_and_verify(openssl: str, fw_ver: str, bin_path: Path, sig_path: Path) -> None:
    if not KEY_FILE.exists():
        sys.exit(f"Missing private key: {KEY_FILE}")
    payload = f"{fw_ver}\n".encode("utf-8") + bin_path.read_bytes()
    subprocess.run([openssl, "dgst", "-sha256", "-sign", str(KEY_FILE), "-out", str(sig_path)], input=payload, check=True)
    subprocess.run([openssl, "dgst", "-sha256", "-verify", str(PUB_KEY), "-signature", str(sig_path)], input=payload, check=True)


def build_board(cli: list[str], data_dir: Path, openssl: str | None, board: str, sign: bool, channel: str | None) -> None:
    sketch_dir = ROOT / BOARDS[board].sketch
    secrets = sketch_dir / "secrets.h"
    example = (sketch_dir / "secrets.h.example").read_bytes()
    local = secrets.read_bytes() if secrets.exists() else None
    if local is None or ((sign or channel) and local != example):
        secrets.write_bytes(example)
    try:
        _build_board(cli, data_dir, openssl, board, sign, channel)
    finally:
        if local is not None and local != example and secrets.read_bytes() != local:
            secrets.write_bytes(local)
            print(f"[{board}] restored local {secrets.relative_to(ROOT)}")


def _build_board(cli: list[str], data_dir: Path, openssl: str | None, board: str, sign: bool, channel: str | None) -> None:
    cfg = BOARDS[board]
    sketch_dir = ROOT / cfg.sketch
    ino = next(sketch_dir.glob("*.ino"))
    out_dir = ROOT / "build" / board
    out_dir.mkdir(parents=True, exist_ok=True)
    native_merged = out_dir / f"{ino.name}.merged.bin"
    for name in STAGED_FILES:
        (out_dir / name).unlink(missing_ok=True)
    native_merged.unlink(missing_ok=True)
    subprocess.run([*cli, "compile", "--fqbn", cfg.fqbn, *cfg.props, "--output-dir", str(out_dir), str(sketch_dir)], check=True)
    fw_ver = re.search(r'FW_VERSION\s*=\s*"([^"]+)"', ino.read_text(encoding="utf-8")).group(1)
    bin_src = out_dir / f"{ino.name}.bin"
    print(f"[{board}] built v{fw_ver} -> {bin_src} ({bin_src.stat().st_size} bytes)")
    if cfg.chip:
        check_chip_id(bin_src, cfg.chip)
    if cfg.tagged:
        check_board_tag(bin_src, board)
    if not (sign or channel):
        return
    staged_bin = out_dir / "firmware.bin"
    shutil.copy2(bin_src, staged_bin)
    sig_tmp = out_dir / "firmware.bin.sig"
    sign_and_verify(openssl, fw_ver, staged_bin, sig_tmp)
    (out_dir / "version.txt").write_text(f"{fw_ver}\n", encoding="utf-8", newline="\n")
    merged_tmp = out_dir / "firmware.merged.bin"
    if cfg.native_merged:
        check_native_merged(native_merged, bin_src)
        shutil.copy2(native_merged, merged_tmp)
        check_chip_id(merged_tmp, cfg.chip)
    elif cfg.chip:
        _, boot_offset, flash_args = CHIPS[cfg.chip]
        subprocess.run([
            *find_esptool(data_dir), "--chip", cfg.chip, "merge-bin", "--target-offset", "0x0",
            "-o", str(merged_tmp), *flash_args,
            boot_offset, str(out_dir / f"{ino.name}.bootloader.bin"),
            "0x8000", str(out_dir / f"{ino.name}.partitions.bin"),
            "0xe000", str(find_boot_app0(data_dir, [cfg.version])), "0x10000", str(bin_src),
        ], check=True)
        check_chip_id(merged_tmp, cfg.chip)
    print(f"[{board}] signed v{fw_ver} -> {out_dir} (firmware.bin, firmware.bin.sig, version.txt{', firmware.merged.bin' if cfg.chip else ''})")
    if not channel:
        return
    dst = ROOT / board / ("beta" if channel == "beta" else "")
    dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(staged_bin, dst / "firmware.bin")
    shutil.copy2(sig_tmp, dst / "firmware.bin.sig")
    if cfg.chip:
        shutil.copy2(merged_tmp, dst / "firmware.merged.bin")
    (dst / "version.txt").write_text(f"{fw_ver}\n", encoding="utf-8", newline="\n")
    print(f"[{board}] published signed v{fw_ver} -> {dst}")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--board", choices=[*BOARDS, "all"], default="all")
    p.add_argument("--sign", action="store_true", help="sign and verify into build/<board>/ without publishing")
    p.add_argument("--publish", choices=["beta", "stable"], default=None)
    args = p.parse_args()
    exe = find_tool("arduino-cli", (str(ESP_BUILD / "bin" / "arduino-cli.exe"), r"C:\Program Files\Arduino CLI\arduino-cli.exe"))
    config = find_config()
    cli = [exe, "--config-file", str(config)] if config else [exe]
    data_dir = find_data_dir(config)
    needs_openssl = args.sign or args.publish
    openssl = find_tool("openssl", (r"C:\Program Files\Git\usr\bin\openssl.exe", r"C:\Program Files\Git\mingw64\bin\openssl.exe")) if needs_openssl else None
    selected = list(BOARDS) if args.board == "all" else [args.board]
    missing = {}
    for b in selected:
        cfg = BOARDS[b]
        if cfg.version not in core_versions(data_dir, cfg.core):
            found = ", ".join(core_versions(data_dir, cfg.core)) or "none"
            install = " ".join([*cli, "core", "install", f"{cfg.core}@{cfg.version}"])
            missing[b] = f"[{b}] needs core {cfg.core}@{cfg.version} (same as CI), installed in {data_dir}: {found}. Install: {install}" + (
                " (this replaces the installed version; for a side-by-side core point ARDUINO_CONFIG_FILE to a config with its own data dir)" if found != "none" else "")
    if missing and args.board != "all":
        sys.exit("\n".join([*missing.values(), "Refusing to build" + (" and publish" if args.publish else "") + "."]))
    built = 0
    for b in selected:
        if b in missing:
            print(f"{missing[b]}; skipped (--board all builds only boards whose core is installed)")
            continue
        print(f"[{b}] using core {BOARDS[b].core}@{BOARDS[b].version} from {data_dir}")
        build_board(cli, data_dir, openssl, b, args.sign, args.publish)
        built += 1
    if not built:
        sys.exit("Nothing was built: no required core is installed")
