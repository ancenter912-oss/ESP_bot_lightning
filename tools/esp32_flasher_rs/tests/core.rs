use std::cell::Cell;
use std::collections::HashMap;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{mpsc, OnceLock};
use std::time::Duration;

use esp32_flasher::config::*;
use esp32_flasher::crypto::{
    board_tags, image_chip_id, validate_image, verify_image_set, verify_signature, Trust,
    VerifyError,
};
use esp32_flasher::flasher::{boot_hint, check_chip, run_parallel, same_chip_note, Event};
use esp32_flasher::github::{fetch_firmware, Fetch, FirmwareError, Request, Source};
use esp32_flasher::i18n::{guide_steps, guide_text, trf, Key, Lang};
use esp32_flasher::ports::{score_port, sort_ports, PortEntry};
use esp32_flasher::serial_proto::*;
use rsa::pkcs1v15::SigningKey;
use rsa::pkcs8::{EncodePublicKey, LineEnding};
use rsa::signature::{SignatureEncoding, Signer};
use rsa::RsaPrivateKey;
use sha2::Sha256;

const VERSION: &str = "1.2.3";

struct Fixture {
    pem: String,
    app: Vec<u8>,
    merged: Vec<u8>,
    signature: Vec<u8>,
}

fn signing_key() -> &'static RsaPrivateKey {
    static KEY: OnceLock<RsaPrivateKey> = OnceLock::new();
    KEY.get_or_init(|| RsaPrivateKey::new(&mut rand::thread_rng(), 2048).unwrap())
}

fn put_header(image: &mut [u8], offset: usize, board: Board) {
    image[offset] = ESP_IMAGE_MAGIC;
    let id = offset + IMAGE_CHIP_ID_OFFSET;
    image[id..id + 2].copy_from_slice(&board.chip_id().to_le_bytes());
}

const TAG_AT: usize = 0x1F2E0;

fn own_tags(board: Board) -> Vec<&'static str> {
    if board.requires_board_tag() {
        vec![board.key()]
    } else {
        Vec::new()
    }
}

fn images(board: Board, tags: &[&str]) -> (Vec<u8>, Vec<u8>) {
    let mut app = vec![0x11; TAG_AT + 0x100];
    put_header(&mut app, 0, board);
    let mut at = TAG_AT;
    for tag in tags {
        let bytes = format!("LSBOARD={tag};\0\0\0\0").into_bytes();
        app[at..at + bytes.len()].copy_from_slice(&bytes);
        at += bytes.len();
    }
    let mut merged = vec![0xFF; APP_OFFSET];
    put_header(&mut merged, board.bootloader_offset(), board);
    merged.extend_from_slice(&app);
    (app, merged)
}

fn make_fixture(board: Board) -> Fixture {
    let key = signing_key().clone();
    let pem = key
        .to_public_key()
        .to_public_key_pem(LineEnding::LF)
        .unwrap();
    let (app, merged) = images(board, &own_tags(board));
    let mut message = format!("{VERSION}\n").into_bytes();
    message.extend_from_slice(&app);
    let signature = SigningKey::<Sha256>::new(key).sign(&message).to_vec();
    Fixture {
        pem,
        app,
        merged,
        signature,
    }
}

fn fixture() -> &'static Fixture {
    static FIXTURE: OnceLock<Fixture> = OnceLock::new();
    FIXTURE.get_or_init(|| make_fixture(Board::DEFAULT))
}

fn trust(fx: &Fixture) -> Trust<'_> {
    Trust {
        public_key_pem: &fx.pem,
        allow_unsigned: false,
    }
}

#[test]
fn signature_accepts_valid_and_rejects_tampered() {
    let fx = fixture();
    assert_eq!(fx.signature.len(), 256);
    let check =
        |app: &[u8], ver: &str, sig: &[u8]| verify_signature(app, ver, sig, &fx.pem, Lang::En);
    assert!(check(&fx.app, VERSION, &fx.signature).is_ok());
    let mut tampered = fx.app.clone();
    *tampered.last_mut().unwrap() ^= 1;
    assert!(check(&tampered, VERSION, &fx.signature).is_err());
    assert!(check(&fx.app, "1.2.4", &fx.signature).is_err());
    assert!(check(&fx.app, VERSION, &fx.signature[..255]).is_err());
    assert!(check(&fx.app, VERSION, &[0; 256]).is_err());
    assert!(verify_signature(
        &fx.app,
        VERSION,
        &fx.signature,
        OTA_PUBLIC_KEY_PEM,
        Lang::En
    )
    .is_err());
}

#[test]
fn embedded_key_matches_python_flasher_and_parses() {
    use rsa::pkcs8::DecodePublicKey;
    assert!(rsa::RsaPublicKey::from_public_key_pem(OTA_PUBLIC_KEY_PEM).is_ok());
    let python =
        std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../esp_flasher.py"))
            .unwrap()
            .replace("\r\n", "\n");
    assert!(python.contains(OTA_PUBLIC_KEY_PEM));
}

#[cfg(not(feature = "c6"))]
#[test]
fn repository_firmware_passes_with_embedded_key() {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../esp32");
    for dir in [root.clone(), root.join("beta")] {
        for keep in [false, true] {
            let request = Request {
                board: Board::Esp32,
                keep_config: keep,
                trust: Trust {
                    public_key_pem: OTA_PUBLIC_KEY_PEM,
                    allow_unsigned: false,
                },
                local_dirs: vec![dir.clone()],
                lang: Lang::En,
            };
            let fw = fetch_firmware(&Files::offline(), &request, &|_| {}, &|_| {}).unwrap();
            assert_eq!(fw.source, Source::Local);
        }
    }
}

#[test]
fn image_set_rejects_bad_headers_sizes_and_app_mismatch() {
    let fx = fixture();
    let check = |data: &[u8], keep: bool| {
        verify_image_set(
            data,
            &fx.app,
            VERSION,
            &fx.signature,
            keep,
            Board::DEFAULT,
            &trust(fx),
            Lang::En,
        )
    };
    assert!(check(&fx.merged, false).is_ok());
    assert!(check(&fx.app, true).is_ok());
    let mut mismatch = fx.merged.clone();
    mismatch[APP_OFFSET + 100] ^= 1;
    assert!(matches!(
        check(&mismatch, false),
        Err(VerifyError::Signature(_))
    ));
    for offset in [BOOTLOADER_OFFSET, APP_OFFSET] {
        let mut bad = fx.merged.clone();
        bad[offset] = 0;
        assert!(matches!(check(&bad, false), Err(VerifyError::Image(_))));
    }
    assert!(check(&fx.app, false).is_err());
    assert!(check(&fx.merged, true).is_err());
    assert!(check(&[], true).is_err());
    assert!(check(&fx.app[..1024], true).is_err());
    let truncated = &fx.merged[..fx.merged.len() - 1];
    assert!(check(truncated, false).is_err());
}

#[test]
fn unsigned_is_rejected_unless_explicitly_allowed() {
    let fx = fixture();
    let strict = verify_image_set(
        &fx.app,
        &fx.app,
        VERSION,
        &[],
        true,
        Board::DEFAULT,
        &trust(fx),
        Lang::En,
    );
    assert!(matches!(strict, Err(VerifyError::Signature(_))));
    let relaxed = Trust {
        public_key_pem: &fx.pem,
        allow_unsigned: true,
    };
    assert!(verify_image_set(
        &fx.app,
        &fx.app,
        VERSION,
        &[],
        true,
        Board::DEFAULT,
        &relaxed,
        Lang::En
    )
    .is_ok());
}

struct Files {
    files: HashMap<&'static str, Vec<u8>>,
    calls: AtomicUsize,
    fail_after_versions: Option<usize>,
    versions: AtomicUsize,
}

impl Files {
    fn offline() -> Self {
        Files {
            files: HashMap::new(),
            calls: AtomicUsize::new(0),
            fail_after_versions: None,
            versions: AtomicUsize::new(0),
        }
    }

    fn github(fx: &Fixture) -> Self {
        let mut server = Files::offline();
        server
            .files
            .insert(VERSION_NAME, format!("{VERSION}\n").into_bytes());
        server.files.insert(APP_BIN_NAME, fx.app.clone());
        server.files.insert(MERGED_BIN_NAME, fx.merged.clone());
        server.files.insert(SIGNATURE_NAME, fx.signature.clone());
        server
    }

    fn tampered(fx: &Fixture) -> Self {
        let mut server = Files::github(fx);
        *server
            .files
            .get_mut(APP_BIN_NAME)
            .unwrap()
            .last_mut()
            .unwrap() ^= 1;
        server
    }
}

impl Fetch for Files {
    fn get(&self, url: &str, max_bytes: u64, _: Duration) -> Result<Vec<u8>, String> {
        self.calls.fetch_add(1, Ordering::SeqCst);
        if url == REPO_COMMIT_API {
            return if self.files.is_empty() {
                Err("offline".into())
            } else {
                Ok(format!("{{\"sha\": \"{}\"}}", "a".repeat(40)).into_bytes())
            };
        }
        let name = url.rsplit('/').next().unwrap();
        if name == VERSION_NAME {
            let seen = self.versions.fetch_add(1, Ordering::SeqCst);
            if self.fail_after_versions.is_some_and(|n| seen >= n) {
                return Err("network down".into());
            }
        }
        let body = self.files.get(name).ok_or("offline")?;
        assert!(url.contains(&"a".repeat(40)), "{url}");
        assert!(body.len() as u64 <= max_bytes);
        Ok(body.clone())
    }
}

fn local_dir(name: &str, files: &[(&str, &[u8])]) -> PathBuf {
    let dir = Path::new(env!("CARGO_TARGET_TMPDIR")).join(name);
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    for (file, body) in files {
        std::fs::write(dir.join(file), body).unwrap();
    }
    dir
}

fn signed_local(name: &str, fx: &Fixture) -> PathBuf {
    local_dir(
        name,
        &[
            (APP_BIN_NAME, &fx.app),
            (MERGED_BIN_NAME, &fx.merged),
            (SIGNATURE_NAME, &fx.signature),
            (VERSION_NAME, b"1.2.3\n"),
        ],
    )
}

fn fetch(
    server: &Files,
    fx: &Fixture,
    keep: bool,
    dir: Option<PathBuf>,
) -> Result<Source, FirmwareError> {
    let request = Request {
        board: Board::DEFAULT,
        keep_config: keep,
        trust: trust(fx),
        local_dirs: dir.into_iter().collect(),
        lang: Lang::En,
    };
    let slept = Cell::new(0);
    let result = fetch_firmware(server, &request, &|_| slept.set(slept.get() + 1), &|_| {});
    assert!(slept.get() <= 1);
    result.map(|fw| fw.source)
}

#[test]
fn github_download_succeeds_in_both_modes() {
    let fx = fixture();
    for keep in [false, true] {
        assert_eq!(
            fetch(&Files::github(fx), fx, keep, None),
            Ok(Source::GitHub)
        );
    }
}

#[test]
fn signature_failure_never_falls_back() {
    let fx = fixture();
    let dir = signed_local("no_fallback", fx);
    for keep in [false, true] {
        let result = fetch(&Files::tampered(fx), fx, keep, Some(dir.clone()));
        assert!(
            matches!(result, Err(FirmwareError::SecurityStop(_))),
            "{result:?}"
        );
    }
    let mut flaky = Files::tampered(fx);
    flaky.fail_after_versions = Some(1);
    let result = fetch(&flaky, fx, true, Some(dir.clone()));
    assert!(
        matches!(result, Err(FirmwareError::SecurityStop(_))),
        "{result:?}"
    );
    let mut unsigned = Files::github(fx);
    unsigned.files.remove(SIGNATURE_NAME);
    let result = fetch(&unsigned, fx, true, Some(dir));
    assert!(
        matches!(result, Err(FirmwareError::SecurityStop(_))),
        "{result:?}"
    );
}

#[test]
fn network_failure_uses_only_a_valid_local_copy() {
    let fx = fixture();
    let good = signed_local("offline_good", fx);
    assert_eq!(
        fetch(&Files::offline(), fx, false, Some(good)),
        Ok(Source::Local)
    );
    let unsigned = local_dir(
        "offline_unsigned",
        &[(APP_BIN_NAME, &fx.app), (VERSION_NAME, b"1.2.3\n")],
    );
    let result = fetch(&Files::offline(), fx, true, Some(unsigned));
    assert!(matches!(result, Err(FirmwareError::SecurityStop(_))));
    let result = fetch(&Files::offline(), fx, true, None);
    assert!(matches!(result, Err(FirmwareError::Unavailable(_))));
}

#[test]
fn local_downgrade_is_refused() {
    let fx = fixture();
    let mut server = Files::github(fx);
    server.files.insert(VERSION_NAME, b"9.9.9\n".to_vec());
    server.files.remove(APP_BIN_NAME);
    let result = fetch(&server, fx, true, Some(signed_local("downgrade", fx)));
    assert!(matches!(&result, Err(FirmwareError::SecurityStop(m)) if m.contains("9.9.9")));
}

#[test]
fn port_scoring_and_order() {
    assert!(
        score_port(
            "COM4",
            "USB-SERIAL CH340",
            "USB VID:PID=1A86:7523",
            Some(0x1A86)
        ) >= 80
    );
    assert!(
        score_port(
            "COM5",
            "Silicon Labs CP2102",
            "USB VID:PID=10C4:EA60",
            Some(0x10C4)
        ) >= 80
    );
    assert!(
        score_port(
            "COM1",
            "Standard Serial over Bluetooth link",
            "BTHENUM",
            None
        ) < 0
    );
    assert_eq!(score_port("COM2", "", "", None), 0);
    let entry = |name: &str, score| PortEntry {
        name: name.into(),
        description: String::new(),
        score,
    };
    let mut ports = vec![
        entry("COM1", -40),
        entry("COM9", 90),
        entry("COM3", 90),
        entry("COM2", 0),
    ];
    sort_ports(&mut ports);
    let names: Vec<_> = ports.iter().map(|p| p.name.as_str()).collect();
    assert_eq!(names, ["COM3", "COM9", "COM2", "COM1"]);
}

#[test]
fn setup_commands_and_injection() {
    let build = |s: &str, v: &str, c: &str| build_setup_commands(s, v, c, Lang::En);
    assert_eq!(build("", "", "").unwrap(), Vec::<String>::new());
    assert_eq!(
        build(" https://bot.example.com/ ", " Село ", "beta").unwrap(),
        [
            "SERVER https://bot.example.com",
            "VILLAGE Село",
            "CHANNEL beta"
        ]
    );
    for server in [
        "http://bot.example.com",
        "https://bot.example.com/api",
        "https://a.b",
        "https://bot.example.com\nCHANNEL beta",
        "https://bot.example.com\r",
        "https://bot example.com",
    ] {
        assert!(build(server, "", "").is_err(), "{server:?}");
    }
    assert!(build(&format!("https://{}", "a".repeat(88)), "", "").is_err());
    for village in [
        "a\rb",
        "a\nSERVER x",
        "a\0",
        "a\tb",
        "name\n",
        "a\u{2028}b",
        "a\u{1b}[2J",
    ] {
        assert!(build("", village, "").is_err(), "{village:?}");
    }
    assert!(build("", &"я".repeat(23), "").is_ok());
    assert!(build("", &"я".repeat(24), "").is_err());
    for channel in ["dev", "beta\n", "BETA"] {
        assert!(build("", "", channel).is_err(), "{channel:?}");
    }
}

#[test]
fn status_parser() {
    let status = parse_status(b"noise\r\nfw_version: 2.0.17\r\nsensor_id: abc-1\r\n");
    assert!(status.responded);
    assert_eq!(
        (status.fw_version.as_str(), status.sensor_id.as_str()),
        ("2.0.17", "abc-1")
    );
    assert!(!parse_status(b"fw_version: 2.0").responded);
    assert!(!parse_status(&[0xFF, 0xFE, 0x00]).responded);
    let hostile = parse_status(b"fw_version: \x1b[31m9\x07\n");
    assert_eq!(hostile.fw_version, "[31m9");
}

#[test]
fn cfg_ok_matcher() {
    let cmd = "CHANNEL beta";
    assert!(cfg_ok(b"x\r\n[CFG] OK CHANNEL beta\r\n", cmd));
    assert!(cfg_ok(b"[CFG] OK CHANNEL beta\n", cmd));
    assert!(!cfg_ok(b"[CFG] OK CHANNEL beta", cmd));
    assert!(!cfg_ok(b"[CFG] OK CHANNEL betaX\n", cmd));
    assert!(!cfg_ok(b"[CFG] ERR CHANNEL beta\n", cmd));
    assert!(!cfg_ok(b"", cmd));
}

#[derive(Default)]
struct FakeLink {
    pending: Vec<u8>,
    rts: Vec<bool>,
    echo: bool,
}

impl SerialLink for FakeLink {
    fn send(&mut self, data: &[u8]) -> io::Result<()> {
        if data == b"STATUS\n" {
            self.pending = b"fw_version: 2.0.17\nsensor_id: s1\n".to_vec();
        } else if self.echo {
            self.pending = b"[CFG] OK ".to_vec();
            self.pending.extend_from_slice(data);
        }
        Ok(())
    }

    fn receive(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        if self.pending.is_empty() {
            return Err(io::ErrorKind::TimedOut.into());
        }
        let count = self.pending.len().min(buffer.len()).min(7);
        buffer[..count].copy_from_slice(&self.pending[..count]);
        self.pending.drain(..count);
        Ok(count)
    }

    fn clear_input(&mut self) -> io::Result<()> {
        self.pending.clear();
        Ok(())
    }

    fn set_rts(&mut self, level: bool) -> io::Result<()> {
        self.rts.push(level);
        Ok(())
    }
}

fn quick() -> Timing {
    Timing {
        reset_pulse: Duration::from_millis(1),
        send_interval: Duration::from_millis(5),
        provision_timeout: Duration::from_millis(100),
        status_wait: Duration::from_millis(5),
        status_timeout: Duration::from_millis(100),
    }
}

#[test]
fn provisioning_and_status_over_fake_link() {
    let commands =
        build_setup_commands("https://bot.example.com", "Село", "stable", Lang::En).unwrap();
    let mut link = FakeLink {
        echo: true,
        ..Default::default()
    };
    provision(&mut link, &commands, &quick(), Lang::En, &|_| {}).unwrap();
    assert_eq!(link.rts, [true, false]);
    assert_eq!(read_status(&mut link, &quick()).unwrap().sensor_id, "s1");
    let mut silent = FakeLink::default();
    let error = provision(&mut silent, &commands, &quick(), Lang::En, &|_| {}).unwrap_err();
    assert!(error.contains("SERVER https://bot.example.com"));
}

#[test]
fn parallel_runner_isolates_failures_and_respects_limit() {
    let ports: Vec<String> = ["COM1", "COM2", "COM3", "BAD", "CRASH", "com1", ""]
        .map(String::from)
        .into();
    let (now, peak) = (AtomicUsize::new(0), AtomicUsize::new(0));
    let (sender, receiver) = mpsc::channel();
    run_parallel(&ports, 2, Lang::En, sender, |port, log| {
        peak.fetch_max(now.fetch_add(1, Ordering::SeqCst) + 1, Ordering::SeqCst);
        std::thread::sleep(Duration::from_millis(20));
        now.fetch_sub(1, Ordering::SeqCst);
        log(format!("job {port}"));
        match port {
            "BAD" => Err("boom".into()),
            "CRASH" => panic!("test panic"),
            _ => Ok(BootStatus::default()),
        }
    });
    let mut done = HashMap::new();
    for event in receiver {
        match event {
            Event::Done(port, result) => assert!(done.insert(port, result.is_ok()).is_none()),
            Event::Log(port, line) => assert_eq!(line, format!("job {port}")),
            Event::Start(_) => {}
        }
    }
    assert_eq!(done.len(), 5);
    assert_eq!(done.values().filter(|ok| **ok).count(), 3);
    assert_eq!(peak.load(Ordering::SeqCst), 2);
}

fn placeholders(text: &str) -> Vec<&str> {
    let mut names: Vec<&str> = text
        .split('{')
        .skip(1)
        .filter_map(|part| part.split_once('}').map(|p| p.0))
        .collect();
    names.sort_unstable();
    names
}

#[test]
fn i18n_parity() {
    for key in Key::ALL {
        let (en, uk) = (key.text(Lang::En), key.text(Lang::Uk));
        assert!(!en.is_empty() && !uk.is_empty(), "{key:?}");
        assert_eq!(placeholders(en), placeholders(uk), "{key:?}");
    }
    assert_eq!(guide_steps(Lang::En).len(), guide_steps(Lang::Uk).len());
    assert!(guide_text(Lang::En).contains("Approve"));
    assert!(guide_text(Lang::Uk).contains("Схвалити"));
    let line = trf(
        Lang::En,
        Key::Downloading,
        &[("name", "{ver}"), ("ver", "1")],
    );
    assert_eq!(line, "Downloading {ver} v1...");
}

#[test]
fn saved_language_parser() {
    use esp32_flasher::config::parse_saved_lang;
    assert_eq!(parse_saved_lang("{\"lang\": \"uk\"}"), Some(Lang::Uk));
    assert_eq!(parse_saved_lang("{\"lang\":\"xx\"}"), None);
    assert_eq!(parse_saved_lang("garbage"), None);
}

#[test]
fn board_keys_dirs_offsets_and_chip_ids() {
    let c3 = Board::from_key("esp32c3").unwrap();
    assert_eq!(c3, Board::Esp32c3);
    assert_eq!(
        (c3.dir(), c3.chip_id(), c3.bootloader_offset()),
        ("esp32c3", 5, 0x0)
    );
    let xiao = Board::from_key(" ESP32C6XIAO ").unwrap();
    assert_eq!(xiao, Board::Esp32c6Xiao);
    assert_eq!(
        (xiao.dir(), xiao.chip_id(), xiao.bootloader_offset()),
        ("esp32c6xiao", 13, 0x0)
    );
    assert_eq!(
        (
            Board::Esp32.dir(),
            Board::Esp32.chip_id(),
            Board::Esp32.bootloader_offset()
        ),
        ("esp32", 0, 0x1000)
    );
    assert_eq!(Board::Esp32c6DevKit.chip_id(), xiao.chip_id());
    assert_eq!(Board::ALL[0], Board::DEFAULT);
    assert_eq!(BOOTLOADER_OFFSET, Board::DEFAULT.bootloader_offset());
    assert!(Board::ALL.contains(&Board::Esp32c3) && Board::ALL.contains(&Board::Esp32c6Xiao));
    assert_eq!(Board::from_key("esp32c6x"), None);
    assert_eq!(Board::from_key(""), None);
    for board in Board::ALL {
        assert_eq!(Board::from_key(board.key()), Some(board));
        assert!(Board::keys().contains(board.key()));
        assert!(board.native_usb() == (board.bootloader_offset() == 0));
    }
    assert!(guide_text(Lang::En).contains("XIAO ESP32-C6 (esp32c6xiao)"));
    assert!(guide_text(Lang::Uk).contains("ESP32-C3 Super Mini (esp32c3)"));
    assert!(!guide_text(Lang::En).contains("{boards}"));
}

#[cfg(feature = "app")]
#[test]
fn cli_board_flag() {
    use esp32_flasher::cli::parse_args;
    let args = |list: &[&str]| list.iter().map(|a| a.to_string()).collect::<Vec<_>>();
    assert_eq!(parse_args(&args(&[])).unwrap().board, Board::DEFAULT);
    let options = parse_args(&args(&["--cli", "--board", "esp32c3", "--port", "COM5"])).unwrap();
    assert_eq!(options.board, Board::Esp32c3);
    assert_eq!(options.ports, vec!["COM5".to_string()]);
    let options = parse_args(&args(&["--board", "esp32c6xiao"])).unwrap();
    assert_eq!(options.board, Board::Esp32c6Xiao);
    let error = parse_args(&args(&["--board", "esp32s3"])).unwrap_err();
    assert!(
        error.contains("esp32c3") && error.contains("esp32c6xiao"),
        "{error}"
    );
    assert!(parse_args(&args(&["--board"])).is_err());
}

#[test]
fn detected_chip_must_match_selected_board() {
    assert!(check_chip(Board::Esp32c3, "esp32c3", "COM5", Lang::En).is_ok());
    assert!(check_chip(Board::Esp32c6Xiao, "esp32c6", "COM5", Lang::En).is_ok());
    assert!(check_chip(Board::Esp32, "esp32", "COM5", Lang::En).is_ok());
    assert!(Board::Esp32c3.accepts_chip("ESP32-C3"));
    assert!(!Board::Esp32c6Xiao.accepts_chip("esp32c61"));
    let en = check_chip(Board::Esp32c3, "esp32c6", "COM5", Lang::En).unwrap_err();
    for part in [
        "COM5",
        "ESP32-C3 Super Mini",
        "esp32c6",
        "nothing was written",
    ] {
        assert!(en.contains(part), "{en}");
    }
    let uk = check_chip(Board::Esp32c6Xiao, "esp32c3", "COM7", Lang::Uk).unwrap_err();
    for part in ["COM7", "XIAO ESP32-C6", "esp32c3", "нічого не записано"] {
        assert!(uk.contains(part), "{uk}");
    }
    for (board, found) in [
        (Board::Esp32, "esp32c3"),
        (Board::Esp32c3, "esp32"),
        (Board::Esp32c6Xiao, "esp32"),
        (Board::Esp32c3, ""),
    ] {
        assert!(
            check_chip(board, found, "COM1", Lang::En).is_err(),
            "{board:?} {found}"
        );
    }
    assert!(boot_hint(Board::Esp32c3, Lang::En).contains("plug USB back in"));
    assert!(boot_hint(Board::Esp32, Lang::En).contains("press Flash and release BOOT"));
}

#[test]
fn image_chip_id_and_bootloader_offset_follow_board() {
    let boards = [Board::Esp32, Board::Esp32c3, Board::Esp32c6Xiao];
    for board in boards {
        let fx = make_fixture(board);
        assert_eq!(image_chip_id(&fx.app, 0), Some(board.chip_id()));
        assert_eq!(
            image_chip_id(&fx.merged, board.bootloader_offset()),
            Some(board.chip_id())
        );
        let check = |data: &[u8], keep: bool, target: Board| {
            verify_image_set(
                data,
                &fx.app,
                VERSION,
                &fx.signature,
                keep,
                target,
                &trust(&fx),
                Lang::En,
            )
        };
        assert!(check(&fx.merged, false, board).is_ok(), "{board:?}");
        assert!(check(&fx.app, true, board).is_ok(), "{board:?}");
        for other in boards.into_iter().filter(|o| *o != board) {
            assert!(
                matches!(check(&fx.merged, false, other), Err(VerifyError::Image(_))),
                "{board:?} merged accepted as {other:?}"
            );
            let result = check(&fx.app, true, other);
            assert!(
                matches!(&result, Err(VerifyError::Image(m)) if m.contains(other.chip_name())),
                "{board:?} app accepted as {other:?}: {result:?}"
            );
        }
    }
    let xiao = make_fixture(Board::Esp32c6Xiao);
    for keep in [false, true] {
        let data = if keep { &xiao.app } else { &xiao.merged };
        let result = validate_image(data, keep, Board::Esp32c6DevKit, Lang::En);
        assert!(
            matches!(&result, Err(VerifyError::Image(m)) if m.contains("LSBOARD=esp32c6xiao;")),
            "{result:?}"
        );
    }
    let c3 = make_fixture(Board::Esp32c3);
    let mut moved = vec![0xFF; 0x1000];
    moved.extend_from_slice(&c3.merged[..APP_OFFSET - 0x1000]);
    moved.extend_from_slice(&c3.app);
    assert!(validate_image(&moved, false, Board::Esp32c3, Lang::En).is_err());
    assert_eq!(image_chip_id(&[0xE9; 13], 0), None);
}

struct Recorder {
    inner: Files,
    urls: std::sync::Mutex<Vec<String>>,
}

impl Fetch for Recorder {
    fn get(&self, url: &str, max_bytes: u64, timeout: Duration) -> Result<Vec<u8>, String> {
        self.urls.lock().unwrap().push(url.to_string());
        self.inner.get(url, max_bytes, timeout)
    }
}

#[test]
fn firmware_is_fetched_from_the_selected_board_folder() {
    let fx = make_fixture(Board::Esp32c3);
    for keep in [false, true] {
        let server = Recorder {
            inner: Files::github(&fx),
            urls: std::sync::Mutex::new(Vec::new()),
        };
        let request = Request {
            board: Board::Esp32c3,
            keep_config: keep,
            trust: trust(&fx),
            local_dirs: Vec::new(),
            lang: Lang::En,
        };
        let firmware = fetch_firmware(&server, &request, &|_| {}, &|_| {}).unwrap();
        assert_eq!(firmware.source, Source::GitHub);
        let urls = server.urls.lock().unwrap();
        let files: Vec<&String> = urls.iter().filter(|u| *u != REPO_COMMIT_API).collect();
        assert!(!files.is_empty());
        for url in files {
            assert!(url.contains("/esp32c3/"), "{url}");
        }
    }
    let request = Request {
        board: Board::Esp32c6Xiao,
        keep_config: false,
        trust: trust(&fx),
        local_dirs: Vec::new(),
        lang: Lang::En,
    };
    let result = fetch_firmware(&Files::offline(), &request, &|_| {}, &|_| {});
    assert!(
        matches!(&result, Err(FirmwareError::Unavailable(m))
            if m.contains("XIAO ESP32-C6") && m.contains("esp32c6xiao/firmware.merged.bin")),
        "{result:?}"
    );
    let request = Request {
        board: Board::Esp32c6Xiao,
        keep_config: true,
        trust: trust(&fx),
        local_dirs: Vec::new(),
        lang: Lang::En,
    };
    let result = fetch_firmware(&Files::github(&fx), &request, &|_| {}, &|_| {});
    assert!(
        matches!(&result, Err(FirmwareError::Unavailable(_))),
        "a C3 image must not be accepted for XIAO: {result:?}"
    );
}

#[test]
fn board_tag_rules_for_every_board() {
    let all = [
        Board::Esp32,
        Board::Esp32c6DevKit,
        Board::Esp32c3,
        Board::Esp32c6Xiao,
    ];
    for board in all {
        let other = if board == Board::Esp32c3 {
            "esp32c6xiao"
        } else {
            "esp32c3"
        };
        let own = board.key();
        let cases: [(&[&str], bool); 5] = [
            (&[own], true),
            (&[], !board.requires_board_tag()),
            (&[other], false),
            (&[own, other], false),
            (&[own, own], true),
        ];
        for (tags, expected) in cases {
            let (app, merged) = images(board, tags);
            for (data, keep) in [(&app, true), (&merged, false)] {
                let result = validate_image(data, keep, board, Lang::En);
                assert_eq!(
                    result.is_ok(),
                    expected,
                    "{board:?} {tags:?} keep={keep} {result:?}"
                );
                if let Err(VerifyError::Image(message)) = &result {
                    let expected = if board.requires_board_tag() {
                        board.board_tag()
                    } else {
                        format!("LSBOARD={other};")
                    };
                    assert!(message.contains(&expected), "{message}");
                    assert!(message.contains("Nothing was written"), "{message}");
                }
            }
        }
    }
    let (app, _) = images(Board::Esp32c3, &[]);
    let uk = validate_image(&app, true, Board::Esp32c3, Lang::Uk).unwrap_err();
    assert!(uk.message().contains("LSBOARD=esp32c3;"), "{uk:?}");
    let (app, _) = images(Board::Esp32c6Xiao, &["esp32c3"]);
    let uk = validate_image(&app, true, Board::Esp32c6Xiao, Lang::Uk).unwrap_err();
    assert!(uk.message().contains("іншої плати"), "{uk:?}");
}

#[test]
fn board_tag_scanner_matches_the_ci_format() {
    let data = b"xxLSBOARD=esp32c3;\0\0LSBOARD=esp32c6xiao;LSBOARD=;LSBOARD=bad-\0LSBOARD=esp32c3;LSBOARD=open";
    assert_eq!(board_tags(data), vec!["esp32c3", "esp32c6xiao"]);
    assert!(board_tags(b"LSBOARD").is_empty());
    assert!(board_tags(b"").is_empty());
    let long = format!("LSBOARD={};", "a".repeat(64));
    assert!(board_tags(long.as_bytes()).is_empty());
    assert_eq!(Board::Esp32c3.board_tag(), "LSBOARD=esp32c3;");
}

#[test]
fn esp32c6_detection_always_warns_about_xiao_and_devkit() {
    for lang in Lang::ALL {
        let note = same_chip_note("esp32c6", lang).unwrap();
        assert!(
            note.contains("XIAO ESP32-C6") && note.contains("DevKitC-1"),
            "{note}"
        );
    }
    assert!(same_chip_note("esp32c6", Lang::En)
        .unwrap()
        .contains("cannot tell"));
    assert!(same_chip_note("esp32c3", Lang::En).is_none());
    assert!(same_chip_note("esp32", Lang::En).is_none());
    assert!(same_chip_note("esp32c61", Lang::En).is_none());
}
