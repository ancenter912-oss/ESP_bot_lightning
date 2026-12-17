use std::process::ExitCode;
use std::sync::mpsc;

use crate::config::*;
use crate::crypto::Trust;
use crate::flasher::{flash_board, run_parallel, unique_ports, Event, FlashPlan};
use crate::github::{fetch_firmware, HttpFetch, Request};
use crate::i18n::{guide_text, tr, trf, Key, Lang};
use crate::ports::list_ports;
use crate::serial_proto::build_setup_commands;

const USAGE: &str = "  --board <KEY>            board type, chosen by hand (keys below)
  --cli                    headless flashing (without it the window opens)
  --port <PORTS...>        one or more COM ports flashed in parallel
  --all                    flash every detected USB board
  --max-parallel <N>       boards flashed at once (default 8)
  --keep-config            do not erase flash, write only the application
  --baud <N>               flash baud rate (default 460800)
  --server <URL>           bot address stored on the board
  --village <NAME>         village label stored on the board
  --channel <stable|beta>  OTA update channel of the board
  --lang <en|uk>           interface language
  --guide                  print the step-by-step guide
  --allow-unsigned         developer only: skip the signature check
  --self-test              offline check of the built-in key and bundled firmware";

#[derive(Clone, Debug)]
pub struct Options {
    pub board: Board,
    pub cli: bool,
    pub ports: Vec<String>,
    pub all: bool,
    pub max_parallel: usize,
    pub keep_config: bool,
    pub baud: u32,
    pub server: String,
    pub village: String,
    pub channel: String,
    pub lang: Option<Lang>,
    pub guide: bool,
    pub allow_unsigned: bool,
    pub self_test: bool,
    pub help: bool,
}

pub fn parse_args(args: &[String]) -> Result<Options, String> {
    let mut options = Options {
        board: Board::DEFAULT,
        cli: false,
        ports: Vec::new(),
        all: false,
        max_parallel: DEFAULT_MAX_PARALLEL,
        keep_config: false,
        baud: DEFAULT_FLASH_BAUD,
        server: String::new(),
        village: String::new(),
        channel: String::new(),
        lang: None,
        guide: false,
        allow_unsigned: false,
        self_test: false,
        help: false,
    };
    let mut rest = args.iter().peekable();
    while let Some(flag) = rest.next() {
        let mut value = || {
            rest.next()
                .cloned()
                .ok_or_else(|| format!("{flag} needs a value"))
        };
        match flag.as_str() {
            "--cli" => options.cli = true,
            "--all" => options.all = true,
            "--keep-config" => options.keep_config = true,
            "--guide" => options.guide = true,
            "--allow-unsigned" => options.allow_unsigned = true,
            "--self-test" => options.self_test = true,
            "--help" | "-h" => options.help = true,
            "--board" => {
                let key = value()?;
                options.board = Board::from_key(&key)
                    .ok_or_else(|| format!("--board must be one of: {}", Board::keys()))?;
            }
            "--server" => options.server = value()?,
            "--village" => options.village = value()?,
            "--channel" => {
                options.channel = value()?;
                if !matches!(options.channel.as_str(), "stable" | "beta") {
                    return Err("--channel must be stable or beta".to_string());
                }
            }
            "--lang" => {
                let code = value()?;
                options.lang = Some(
                    Lang::from_code(&code).ok_or_else(|| "--lang must be en or uk".to_string())?,
                );
            }
            "--baud" => {
                options.baud = value()?
                    .parse()
                    .ok()
                    .filter(|b| (DETECT_BAUD..=MAX_FLASH_BAUD).contains(b))
                    .ok_or_else(|| "--baud must be 115200..2000000".to_string())?;
            }
            "--max-parallel" => {
                options.max_parallel = value()?
                    .parse::<usize>()
                    .map_err(|_| "--max-parallel must be a number".to_string())?
                    .clamp(1, MAX_PARALLEL_LIMIT);
            }
            "--port" => {
                let before = options.ports.len();
                while let Some(port) = rest.next_if(|a| !a.starts_with("--")) {
                    options.ports.push(port.clone());
                }
                if options.ports.len() == before {
                    return Err("--port needs a value".to_string());
                }
            }
            other => return Err(format!("unknown argument: {other}")),
        }
    }
    Ok(options)
}

pub fn run(args: Vec<String>) -> ExitCode {
    let options = match parse_args(&args) {
        Ok(options) => options,
        Err(error) => {
            eprintln!("[ERROR] {error}\n{USAGE}\n{}", board_list());
            return ExitCode::from(2);
        }
    };
    if let Some(lang) = options.lang {
        save_lang(lang);
    }
    let lang = options
        .lang
        .or_else(load_saved_lang)
        .unwrap_or_else(system_lang);
    if options.help {
        println!("{SETTINGS_DIR_NAME}\n{USAGE}\n{}", board_list());
        ExitCode::SUCCESS
    } else if options.guide {
        println!("{}", guide_text(lang));
        ExitCode::SUCCESS
    } else if options.self_test {
        self_test()
    } else if options.cli {
        run_flash(&options, lang)
    } else {
        detach_own_console();
        match crate::gui::run(options, lang) {
            Ok(()) => ExitCode::SUCCESS,
            Err(error) => {
                eprintln!("[ERROR] {error}");
                ExitCode::FAILURE
            }
        }
    }
}

pub fn board_list() -> String {
    let mut lines = vec!["boards (--board):".to_string()];
    for board in Board::ALL {
        let default = if board == Board::DEFAULT {
            ", default"
        } else {
            ""
        };
        lines.push(format!(
            "  {:<24} {} ({}{default})",
            board.key(),
            board.label(),
            board.chip_name()
        ));
    }
    lines.join("\n")
}

#[cfg(windows)]
fn detach_own_console() {
    #[link(name = "kernel32")]
    extern "system" {
        fn GetConsoleProcessList(list: *mut u32, count: u32) -> u32;
        fn FreeConsole() -> i32;
    }
    let mut list = [0u32; 2];
    // SAFETY: the pointer and length describe the local array.
    let attached = unsafe { GetConsoleProcessList(list.as_mut_ptr(), 2) };
    if attached == 1 {
        // SAFETY: FreeConsole has no preconditions.
        unsafe { FreeConsole() };
    }
}

#[cfg(not(windows))]
fn detach_own_console() {}

fn self_test() -> ExitCode {
    let key_ok = {
        use rsa::pkcs8::DecodePublicKey;
        rsa::RsaPublicKey::from_public_key_pem(OTA_PUBLIC_KEY_PEM).is_ok()
    };
    println!(
        "built-in public key: {}",
        if key_ok { "OK" } else { "FAIL" }
    );
    let mut passed = key_ok;
    for (board, keep_config) in Board::ALL.into_iter().flat_map(|b| [(b, false), (b, true)]) {
        let request = Request {
            board,
            keep_config,
            trust: Trust {
                public_key_pem: OTA_PUBLIC_KEY_PEM,
                allow_unsigned: false,
            },
            local_dirs: local_firmware_dirs(board),
            lang: Lang::En,
        };
        let board = board.key();
        let result = fetch_firmware(&Offline, &request, &|_| {}, &|_| {});
        match result {
            Ok(fw) => println!(
                "bundled {board} firmware (keep_config={keep_config}): OK v{}",
                fw.version
            ),
            Err(crate::github::FirmwareError::Unavailable(e)) => {
                println!("bundled {board} firmware (keep_config={keep_config}): skipped, {e}")
            }
            Err(e) => {
                println!("bundled {board} firmware (keep_config={keep_config}): FAIL, {e}");
                passed = false;
            }
        }
    }
    println!("[SELF-TEST] {}", if passed { "PASS" } else { "FAIL" });
    if passed {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

struct Offline;

impl crate::github::Fetch for Offline {
    fn get(&self, _: &str, _: u64, _: std::time::Duration) -> Result<Vec<u8>, String> {
        Err("offline self-test".to_string())
    }
}

fn run_flash(options: &Options, lang: Lang) -> ExitCode {
    let setup =
        match build_setup_commands(&options.server, &options.village, &options.channel, lang) {
            Ok(setup) => setup,
            Err(error) => {
                println!("[ERROR] {error}");
                return ExitCode::FAILURE;
            }
        };
    let mut ports = unique_ports(&options.ports);
    if ports.is_empty() {
        let detected = list_ports();
        let Some(best) = detected.first() else {
            println!("{}", tr(lang, Key::CliNoPorts));
            return ExitCode::FAILURE;
        };
        if options.all {
            ports = detected
                .iter()
                .filter(|p| p.score > 0)
                .map(|p| p.name.clone())
                .collect();
            if ports.is_empty() {
                println!("{}", tr(lang, Key::CliNoUsb));
                return ExitCode::FAILURE;
            }
            println!(
                "{}",
                trf(
                    lang,
                    Key::CliFound,
                    &[
                        ("count", &ports.len().to_string()),
                        ("ports", &ports.join(", "))
                    ]
                )
            );
        } else if best.score > 0 {
            ports = vec![best.name.clone()];
            println!(
                "{}",
                trf(
                    lang,
                    Key::CliSelected,
                    &[("port", &best.name), ("desc", &best.description)]
                )
            );
        } else {
            println!("{}", tr(lang, Key::CliNoUsb));
            return ExitCode::FAILURE;
        }
    }

    println!("[INFO] {} ({})", options.board.label(), options.board.key());
    let request = Request {
        board: options.board,
        keep_config: options.keep_config,
        trust: Trust {
            public_key_pem: OTA_PUBLIC_KEY_PEM,
            allow_unsigned: options.allow_unsigned,
        },
        local_dirs: local_firmware_dirs(options.board),
        lang,
    };
    let firmware = match fetch_firmware(&HttpFetch, &request, &std::thread::sleep, &|m| {
        println!("{m}")
    }) {
        Ok(firmware) => firmware,
        Err(error) => {
            println!("[ERROR] {error}");
            return ExitCode::FAILURE;
        }
    };

    let plan = FlashPlan {
        board: options.board,
        data: &firmware.data,
        keep_config: options.keep_config,
        baud: options.baud,
        setup: &setup,
        lang,
    };
    let (sender, receiver) = mpsc::channel();
    let results = std::thread::scope(|scope| {
        let printer = scope.spawn(move || {
            let mut results = Vec::new();
            for event in receiver {
                match event {
                    Event::Start(port) => println!("[{port}] {}", tr(lang, Key::LogStarted)),
                    Event::Log(port, message) => println!("[{port}] {message}"),
                    Event::Done(port, result) => results.push((port, result)),
                }
            }
            results
        });
        run_parallel(&ports, options.max_parallel, lang, sender, |port, log| {
            flash_board(port, &plan, log)
        });
        printer.join().unwrap_or_default()
    });

    println!(
        "{}",
        trf(
            lang,
            Key::CliSummary,
            &[("ver", &firmware.version), ("src", firmware.source.label())]
        )
    );
    let mut succeeded = 0;
    for (port, result) in &results {
        match result {
            Ok(status) => {
                succeeded += 1;
                let line = if status.responded {
                    trf(
                        lang,
                        Key::CliOkResponded,
                        &[
                            ("port", port),
                            ("fw", &status.fw_version),
                            ("sensor_id", &status.sensor_id),
                        ],
                    )
                } else {
                    trf(lang, Key::CliOkFlashed, &[("port", port)])
                };
                println!("{line}");
            }
            Err(error) => println!("[ERROR] {port}: {error}"),
        }
    }
    println!(
        "{}",
        trf(
            lang,
            Key::SummaryLog,
            &[
                ("ok", &succeeded.to_string()),
                ("total", &ports.len().to_string())
            ]
        )
    );
    if succeeded == ports.len() {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}
