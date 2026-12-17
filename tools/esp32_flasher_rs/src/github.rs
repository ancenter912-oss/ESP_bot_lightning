use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::Duration;

use crate::config::*;
use crate::crypto::{verify_image_set, Trust, VerifyError};
use crate::i18n::{trf, Key, Lang};

pub const RETRY_DELAY: Duration = Duration::from_secs(3);

pub trait Fetch {
    fn get(&self, url: &str, max_bytes: u64, timeout: Duration) -> Result<Vec<u8>, String>;
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Source {
    GitHub,
    Local,
}

impl Source {
    pub fn label(self) -> &'static str {
        match self {
            Source::GitHub => "GitHub",
            Source::Local => "Local",
        }
    }
}

#[derive(Debug)]
pub struct Firmware {
    pub data: Vec<u8>,
    pub version: String,
    pub source: Source,
}

#[derive(Debug, PartialEq, Eq)]
pub enum FirmwareError {
    SecurityStop(String),
    Unavailable(String),
}

impl std::fmt::Display for FirmwareError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            FirmwareError::SecurityStop(m) | FirmwareError::Unavailable(m) => f.write_str(m),
        }
    }
}

pub struct Request<'a> {
    pub board: Board,
    pub keep_config: bool,
    pub trust: Trust<'a>,
    pub local_dirs: Vec<PathBuf>,
    pub lang: Lang,
}

pub fn bin_name(keep_config: bool) -> &'static str {
    if keep_config {
        APP_BIN_NAME
    } else {
        MERGED_BIN_NAME
    }
}

fn parse_commit_sha(json: &str) -> Option<&str> {
    let rest = json.split_once("\"sha\"")?.1;
    let value = rest
        .trim_start()
        .strip_prefix(':')?
        .trim_start()
        .strip_prefix('"')?;
    let sha = value.split_once('"')?.0;
    let is_sha = sha.len() == 40 && sha.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'));
    is_sha.then_some(sha)
}

pub fn resolve_raw_base(fetcher: &dyn Fetch, board: Board) -> String {
    let dir = board.dir();
    let fallback = format!("{REPO_RAW_ROOT}/{dir}");
    let Ok(body) = fetcher.get(REPO_COMMIT_API, MAX_API_BYTES, Duration::from_secs(6)) else {
        return fallback;
    };
    let text = String::from_utf8_lossy(&body);
    match (parse_commit_sha(&text), REPO_RAW_ROOT.rsplit_once('/')) {
        (Some(sha), Some((root, _))) => format!("{root}/{sha}/{dir}"),
        _ => fallback,
    }
}

fn parse_triplet(text: &str) -> Option<&str> {
    let bytes = text.as_bytes();
    let digits = |mut i: usize| {
        let start = i;
        while bytes.get(i).is_some_and(u8::is_ascii_digit) {
            i += 1;
        }
        (i > start).then_some(i)
    };
    (0..bytes.len()).find_map(|start| {
        let mut end = digits(start)?;
        for _ in 0..2 {
            if bytes.get(end) != Some(&b'.') {
                return None;
            }
            end = digits(end + 1)?;
        }
        text.get(start..end)
    })
}

pub fn parse_version(raw: &str) -> String {
    let raw = raw.trim();
    match parse_triplet(raw) {
        Some(v) => v.to_string(),
        None => raw.chars().filter(|c| !c.is_control()).take(24).collect(),
    }
}

fn version_numbers(text: &str) -> Option<Vec<u64>> {
    let start = text.find(|c: char| c.is_ascii_digit())?;
    let tail = text.get(start..)?;
    let end = tail
        .find(|c: char| !(c.is_ascii_digit() || c == '.'))
        .unwrap_or(tail.len());
    tail.get(..end)?
        .split('.')
        .filter(|p| !p.is_empty())
        .map(|p| p.parse().ok())
        .collect()
}

pub fn fetch_remote_version(fetcher: &dyn Fetch, base: &str) -> Result<String, String> {
    let body = fetcher.get(
        &format!("{base}/{VERSION_NAME}"),
        MAX_TEXT_BYTES,
        Duration::from_secs(10),
    )?;
    Ok(parse_version(&String::from_utf8_lossy(&body)))
}

pub fn read_local_version(dirs: &[PathBuf], keep_config: bool) -> Option<String> {
    let dir = dirs
        .iter()
        .find(|d| d.join(bin_name(keep_config)).is_file())?;
    let raw = read_capped(&dir.join(VERSION_NAME), MAX_TEXT_BYTES)?;
    Some(parse_version(&String::from_utf8_lossy(&raw)))
}

fn read_capped(path: &Path, max_bytes: u64) -> Option<Vec<u8>> {
    let file = File::open(path).ok()?;
    let mut data = Vec::new();
    file.take(max_bytes.saturating_add(1))
        .read_to_end(&mut data)
        .ok()?;
    (data.len() as u64 <= max_bytes).then_some(data)
}

enum Attempt {
    Network(String),
    Invalid(VerifyError),
}

fn download(
    fetcher: &dyn Fetch,
    request: &Request<'_>,
    remote_version: &mut Option<String>,
    log: &dyn Fn(String),
) -> Result<Firmware, Attempt> {
    let lang = request.lang;
    let keep = request.keep_config;
    let name = bin_name(keep);
    log(trf(
        lang,
        Key::CheckVersion,
        &[("board", request.board.label())],
    ));
    let base = resolve_raw_base(fetcher, request.board);
    let version = fetch_remote_version(fetcher, &base).map_err(Attempt::Network)?;
    *remote_version = Some(version.clone());
    log(trf(
        lang,
        Key::Downloading,
        &[("name", name), ("ver", &version)],
    ));
    let get_bin = |file: &str| {
        fetcher
            .get(
                &format!("{base}/{file}"),
                MAX_BIN_BYTES,
                Duration::from_secs(60),
            )
            .map_err(Attempt::Network)
    };
    let data = get_bin(name)?;
    let app = if keep {
        None
    } else {
        Some(get_bin(APP_BIN_NAME)?)
    };
    let signature = fetcher
        .get(
            &format!("{base}/{SIGNATURE_NAME}"),
            MAX_TEXT_BYTES,
            Duration::from_secs(20),
        )
        .unwrap_or_default();
    verify_image_set(
        &data,
        app.as_deref().unwrap_or(&data),
        &version,
        &signature,
        keep,
        request.board,
        &request.trust,
        lang,
    )
    .map_err(Attempt::Invalid)?;
    Ok(Firmware {
        data,
        version,
        source: Source::GitHub,
    })
}

fn success_message(request: &Request<'_>, firmware: &Firmware, signed_key: Key) -> String {
    let key = if request.trust.allow_unsigned {
        Key::DownloadedUnsigned
    } else {
        signed_key
    };
    trf(
        request.lang,
        key,
        &[
            ("ver", &firmware.version),
            ("size", &firmware.data.len().to_string()),
        ],
    )
}

fn security_stop(lang: Lang, reason: &str) -> FirmwareError {
    FirmwareError::SecurityStop(trf(lang, Key::SigHardStop, &[("error", reason)]))
}

pub fn fetch_firmware(
    fetcher: &dyn Fetch,
    request: &Request<'_>,
    sleep: &dyn Fn(Duration),
    log: &dyn Fn(String),
) -> Result<Firmware, FirmwareError> {
    let lang = request.lang;
    let mut remote_version = None;
    let mut signature_failure: Option<String> = None;
    for attempt in 1..=2 {
        let error = match download(fetcher, request, &mut remote_version, log) {
            Ok(firmware) => {
                log(success_message(request, &firmware, Key::Downloaded));
                return Ok(firmware);
            }
            Err(Attempt::Invalid(error)) => {
                if let VerifyError::Signature(m) = &error {
                    signature_failure = Some(m.clone());
                }
                if attempt == 1 {
                    log(trf(
                        lang,
                        Key::GithubUpdating,
                        &[("error", error.message())],
                    ));
                    sleep(RETRY_DELAY);
                    continue;
                }
                error.message().to_string()
            }
            Err(Attempt::Network(error)) => error,
        };
        if let Some(reason) = &signature_failure {
            return Err(security_stop(lang, reason));
        }
        log(trf(lang, Key::GithubFailed, &[("error", &error)]));
        break;
    }
    if let Some(reason) = &signature_failure {
        return Err(security_stop(lang, reason));
    }
    load_local(request, remote_version.as_deref(), log)
}

fn load_local(
    request: &Request<'_>,
    remote_version: Option<&str>,
    log: &dyn Fn(String),
) -> Result<Firmware, FirmwareError> {
    let lang = request.lang;
    let keep = request.keep_config;
    let name = bin_name(keep);
    let unavailable = || {
        FirmwareError::Unavailable(trf(
            lang,
            Key::NoFirmware,
            &[
                ("board", request.board.label()),
                ("dir", request.board.dir()),
                ("path", &format!("{}/{name}", request.board.dir())),
            ],
        ))
    };
    let dir = request
        .local_dirs
        .iter()
        .find(|d| d.join(name).is_file())
        .ok_or_else(unavailable)?;
    let data = read_capped(&dir.join(name), MAX_BIN_BYTES).ok_or_else(unavailable)?;
    let app = if keep {
        None
    } else {
        read_capped(&dir.join(APP_BIN_NAME), MAX_BIN_BYTES)
    };
    let signature = read_capped(&dir.join(SIGNATURE_NAME), MAX_TEXT_BYTES).unwrap_or_default();
    let version = read_capped(&dir.join(VERSION_NAME), MAX_TEXT_BYTES)
        .map(|raw| String::from_utf8_lossy(&raw).trim().to_string())
        .filter(|v| !v.is_empty())
        .unwrap_or_else(|| "local".to_string());
    if let Some(remote) = remote_version {
        if let Some(remote_numbers) = version_numbers(remote) {
            if version_numbers(&version).is_none_or(|local| local < remote_numbers) {
                return Err(FirmwareError::SecurityStop(trf(
                    lang,
                    Key::LocalDowngrade,
                    &[("local", &version), ("remote", remote)],
                )));
            }
        }
    }
    verify_image_set(
        &data,
        app.as_deref().unwrap_or(&data),
        &version,
        &signature,
        keep,
        request.board,
        &request.trust,
        lang,
    )
    .map_err(|e| match e {
        VerifyError::Signature(m) => security_stop(lang, &m),
        VerifyError::Image(m) => FirmwareError::Unavailable(m),
    })?;
    let firmware = Firmware {
        data,
        version,
        source: Source::Local,
    };
    log(success_message(request, &firmware, Key::UsingBundled));
    Ok(firmware)
}

#[cfg(feature = "app")]
pub struct HttpFetch;

#[cfg(feature = "app")]
impl Fetch for HttpFetch {
    fn get(&self, url: &str, max_bytes: u64, timeout: Duration) -> Result<Vec<u8>, String> {
        use ureq::tls::{RootCerts, TlsConfig, TlsProvider};

        let tls = TlsConfig::builder()
            .provider(TlsProvider::NativeTls)
            .root_certs(RootCerts::PlatformVerifier)
            .build();
        let agent: ureq::Agent = ureq::Agent::config_builder()
            .tls_config(tls)
            .https_only(true)
            .timeout_global(Some(timeout))
            .build()
            .into();
        let stamp = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.as_secs());
        let separator = if url.contains('?') { '&' } else { '?' };
        let mut response = agent
            .get(&format!("{url}{separator}nocache={stamp}"))
            .header("User-Agent", USER_AGENT)
            .header("Cache-Control", "no-cache")
            .call()
            .map_err(|e| e.to_string())?;
        response
            .body_mut()
            .with_config()
            .limit(max_bytes)
            .read_to_vec()
            .map_err(|e| e.to_string())
    }
}
