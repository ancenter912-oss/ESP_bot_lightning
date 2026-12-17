use std::fs;
use std::path::{Path, PathBuf};

use crate::i18n::Lang;

pub const REPO_RAW_ROOT: &str =
    "https://raw.githubusercontent.com/ancenter912-oss/ESP_bot_lightning/main";
pub const REPO_COMMIT_API: &str =
    "https://api.github.com/repos/ancenter912-oss/ESP_bot_lightning/commits/main";
pub const USER_AGENT: &str = "LightBotESPFlasher/2.0-rs";
pub const SETTINGS_DIR_NAME: &str = "LightBotESPFlasher";

pub const APP_BIN_NAME: &str = "firmware.bin";
pub const MERGED_BIN_NAME: &str = "firmware.merged.bin";
pub const SIGNATURE_NAME: &str = "firmware.bin.sig";
pub const VERSION_NAME: &str = "version.txt";

pub const MAX_BIN_BYTES: u64 = 16 * 1024 * 1024;
pub const MAX_TEXT_BYTES: u64 = 4 * 1024;
pub const MAX_API_BYTES: u64 = 1024 * 1024;

pub const MIN_FIRMWARE_BYTES: usize = 100_000;
pub const ESP_IMAGE_MAGIC: u8 = 0xE9;
pub const IMAGE_CHIP_ID_OFFSET: usize = 12;
pub const BOARD_TAG_PREFIX: &[u8] = b"LSBOARD=";
pub const BOARD_TAG_END: u8 = b';';
pub const MAX_BOARD_TAG_LEN: usize = 32;
pub const BOOTLOADER_OFFSET: usize = Board::DEFAULT.bootloader_offset();
pub const APP_OFFSET: usize = 0x10000;

pub const DETECT_BAUD: u32 = 115_200;
pub const DEFAULT_FLASH_BAUD: u32 = 460_800;
pub const MAX_FLASH_BAUD: u32 = 2_000_000;
pub const DEFAULT_MAX_PARALLEL: usize = 8;
pub const MAX_PARALLEL_LIMIT: usize = 32;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Board {
    Esp32,
    Esp32c6DevKit,
    Esp32c3,
    Esp32c6Xiao,
}

impl Board {
    #[cfg(not(feature = "c6"))]
    pub const DEFAULT: Board = Board::Esp32;
    #[cfg(feature = "c6")]
    pub const DEFAULT: Board = Board::Esp32c6DevKit;
    pub const ALL: [Board; 3] = [Board::DEFAULT, Board::Esp32c3, Board::Esp32c6Xiao];

    pub const fn key(self) -> &'static str {
        match self {
            Board::Esp32 => "esp32",
            Board::Esp32c6DevKit => "esp32c6",
            Board::Esp32c3 => "esp32c3",
            Board::Esp32c6Xiao => "esp32c6xiao",
        }
    }

    pub const fn dir(self) -> &'static str {
        self.key()
    }

    pub const fn label(self) -> &'static str {
        match self {
            Board::Esp32 => "ESP32 DOIT DevKit V1",
            Board::Esp32c6DevKit => "ESP32-C6 DevKitC-1",
            Board::Esp32c3 => "ESP32-C3 Super Mini",
            Board::Esp32c6Xiao => "XIAO ESP32-C6",
        }
    }

    pub const fn chip_name(self) -> &'static str {
        match self {
            Board::Esp32 => "ESP32",
            Board::Esp32c6DevKit | Board::Esp32c6Xiao => "ESP32-C6",
            Board::Esp32c3 => "ESP32-C3",
        }
    }

    pub const fn chip_id(self) -> u16 {
        match self {
            Board::Esp32 => 0,
            Board::Esp32c3 => 5,
            Board::Esp32c6DevKit | Board::Esp32c6Xiao => 13,
        }
    }

    pub const fn bootloader_offset(self) -> usize {
        match self {
            Board::Esp32 => 0x1000,
            Board::Esp32c6DevKit | Board::Esp32c3 | Board::Esp32c6Xiao => 0x0,
        }
    }

    pub const fn requires_board_tag(self) -> bool {
        matches!(self, Board::Esp32c3 | Board::Esp32c6Xiao)
    }

    pub fn board_tag(self) -> String {
        format!("LSBOARD={};", self.key())
    }

    pub const fn native_usb(self) -> bool {
        !matches!(self, Board::Esp32)
    }

    pub fn from_key(key: &str) -> Option<Board> {
        let key = key.trim().to_ascii_lowercase();
        Board::ALL.into_iter().find(|b| b.key() == key)
    }

    pub fn keys() -> String {
        Board::ALL.map(Board::key).join(", ")
    }

    pub fn accepts_chip(self, detected: &str) -> bool {
        let normalized: String = detected
            .chars()
            .filter(char::is_ascii_alphanumeric)
            .collect::<String>()
            .to_ascii_lowercase();
        let expected: String = self
            .chip_name()
            .chars()
            .filter(char::is_ascii_alphanumeric)
            .collect::<String>()
            .to_ascii_lowercase();
        normalized == expected
    }
}

// OTA-PUBKEY-BEGIN
pub const OTA_PUBLIC_KEY_PEM: &str = "-----BEGIN PUBLIC KEY-----
MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAsVPGVQGn+rNswCnP18Q7
qr69EFU5rGs0dmusfoHFjL27wvo81SB7mQuD/osn2tezhexRl8Qz8DmYlAQIn+tg
Wh8zy5RP4sWBbBR+pob8scVsDJzqwTf9OnNDOMUFtjmfe/rv3mPIXzzH0Jy9A1Mw
LJSu5EEw/+jeHocGpSf02gp5yP8evncYrpCCsQf3KXLt9JABMzHXNobE3Fkf1mop
pGDMaPy0as1SoFVIMdIdh0WvXv27TWCQdmcVmbJfg0EY46UMWPnfSiYJU/qc2v35
kpteDHB2jz6D7wvR1i9HMlnHQ/loWFlcgxgLKCwVh85k10P5lrLBZwGymD1D/HxP
ZQIDAQAB
-----END PUBLIC KEY-----";
// OTA-PUBKEY-END

fn portable_settings_path() -> Option<PathBuf> {
    let exe = std::env::current_exe().ok()?;
    Some(
        exe.parent()?
            .join(format!("{SETTINGS_DIR_NAME}.settings.json")),
    )
}

fn appdata_settings_path() -> Option<PathBuf> {
    let base = std::env::var_os("APPDATA").or_else(|| std::env::var_os("USERPROFILE"))?;
    Some(
        PathBuf::from(base)
            .join(SETTINGS_DIR_NAME)
            .join("settings.json"),
    )
}

pub fn parse_saved_lang(json: &str) -> Option<Lang> {
    let rest = json.split_once("\"lang\"")?.1;
    let value = rest.trim_start().strip_prefix(':')?.trim_start();
    Lang::from_code(value.strip_prefix('"')?.split_once('"')?.0)
}

fn read_lang(path: &Path) -> Option<Lang> {
    let meta = fs::metadata(path).ok()?;
    if !meta.is_file() || meta.len() > MAX_TEXT_BYTES {
        return None;
    }
    parse_saved_lang(&fs::read_to_string(path).ok()?)
}

pub fn load_saved_lang() -> Option<Lang> {
    portable_settings_path()
        .and_then(|p| read_lang(&p))
        .or_else(|| appdata_settings_path().and_then(|p| read_lang(&p)))
}

pub fn save_lang(lang: Lang) {
    let json = format!("{{\"lang\": \"{}\"}}", lang.code());
    if let Some(path) = portable_settings_path() {
        if fs::write(path, &json).is_ok() {
            return;
        }
    }
    if let Some(path) = appdata_settings_path() {
        if let Some(parent) = path.parent() {
            let _ = fs::create_dir_all(parent);
        }
        let _ = fs::write(path, json);
    }
}

#[cfg(windows)]
pub fn system_lang() -> Lang {
    #[link(name = "kernel32")]
    extern "system" {
        fn GetUserDefaultUILanguage() -> u16;
    }
    // SAFETY: the function takes no arguments and has no preconditions.
    let primary = unsafe { GetUserDefaultUILanguage() } & 0x3FF;
    if primary == 0x22 || primary == 0x19 {
        Lang::Uk
    } else {
        Lang::En
    }
}

#[cfg(not(windows))]
pub fn system_lang() -> Lang {
    let name = std::env::var("LANG").unwrap_or_default().to_lowercase();
    if name.starts_with("uk") || name.starts_with("ru") {
        Lang::Uk
    } else {
        Lang::En
    }
}

pub fn local_firmware_dirs(board: Board) -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Ok(exe) = std::env::current_exe() {
        if let Some(exe_dir) = exe.parent() {
            dirs.push(exe_dir.join(board.dir()));
            if let Some(up) = exe_dir.parent() {
                dirs.push(up.join(board.dir()));
            }
        }
    }
    if let Ok(cwd) = std::env::current_dir() {
        dirs.push(cwd.join(board.dir()));
    }
    dirs
}
