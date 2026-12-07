use std::io;
use std::time::{Duration, Instant};

use crate::i18n::{tr, trf, Key, Lang};

const RECEIVE_LIMIT: usize = 8 * 1024;
const STATUS_ATTEMPTS: usize = 3;
const MAX_STATUS_VALUE: usize = 64;
const MAX_SERVER_BYTES: usize = 95;
const MAX_VILLAGE_BYTES: usize = 47;

pub trait SerialLink {
    fn send(&mut self, data: &[u8]) -> io::Result<()>;
    fn receive(&mut self, buffer: &mut [u8]) -> io::Result<usize>;
    fn clear_input(&mut self) -> io::Result<()>;
    fn set_rts(&mut self, level: bool) -> io::Result<()>;
}

#[derive(Clone, Copy)]
pub struct Timing {
    pub reset_pulse: Duration,
    pub send_interval: Duration,
    pub provision_timeout: Duration,
    pub status_wait: Duration,
    pub status_timeout: Duration,
}

impl Default for Timing {
    fn default() -> Self {
        Timing {
            reset_pulse: Duration::from_millis(200),
            send_interval: Duration::from_millis(400),
            provision_timeout: Duration::from_secs(25),
            status_wait: Duration::from_millis(800),
            status_timeout: Duration::from_secs(10),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct BootStatus {
    pub responded: bool,
    pub fw_version: String,
    pub sensor_id: String,
}

fn is_unprintable(c: char) -> bool {
    c.is_control()
        || (c.is_whitespace() && c != ' ')
        || matches!(c, '\u{00AD}' | '\u{200B}'..='\u{200F}' | '\u{2028}'..='\u{202E}' | '\u{2060}'..='\u{206F}' | '\u{FEFF}')
}

fn is_valid_server(server: &str) -> bool {
    server.len() <= MAX_SERVER_BYTES
        && server.strip_prefix("https://").is_some_and(|host| {
            host.len() >= 4
                && host
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'.' | b':' | b'-'))
        })
}

pub fn build_setup_commands(
    server: &str,
    village: &str,
    channel: &str,
    lang: Lang,
) -> Result<Vec<String>, String> {
    if [server, village, channel]
        .iter()
        .any(|v| v.contains(['\r', '\n', '\0']))
    {
        return Err(tr(
            lang,
            if village.contains(['\r', '\n', '\0']) {
                Key::BadVillage
            } else if server.contains(['\r', '\n', '\0']) {
                Key::BadServer
            } else {
                Key::BadChannel
            },
        ));
    }
    let server = server.trim().trim_end_matches('/');
    let village = village.trim();
    let mut commands = Vec::new();
    if !server.is_empty() {
        if !is_valid_server(server) {
            return Err(tr(lang, Key::BadServer));
        }
        commands.push(format!("SERVER {server}"));
    }
    if !village.is_empty() {
        if village.len() > MAX_VILLAGE_BYTES || village.chars().any(is_unprintable) {
            return Err(tr(lang, Key::BadVillage));
        }
        commands.push(format!("VILLAGE {village}"));
    }
    match channel {
        "" => {}
        "stable" | "beta" => commands.push(format!("CHANNEL {channel}")),
        _ => return Err(tr(lang, Key::BadChannel)),
    }
    Ok(commands)
}

fn field(text: &str, name: &str) -> Option<String> {
    text.split_inclusive(['\r', '\n'])
        .filter(|line| line.ends_with(['\r', '\n']))
        .find_map(|line| {
            let value: String = line
                .split_once(name)?
                .1
                .trim()
                .chars()
                .filter(|c| !is_unprintable(*c))
                .take(MAX_STATUS_VALUE)
                .collect();
            (!value.is_empty()).then_some(value)
        })
}

pub fn parse_status(raw: &[u8]) -> BootStatus {
    let text = String::from_utf8_lossy(raw);
    let fw_version = field(&text, "fw_version:").unwrap_or_default();
    BootStatus {
        responded: !fw_version.is_empty(),
        fw_version,
        sensor_id: field(&text, "sensor_id:").unwrap_or_default(),
    }
}

pub fn cfg_ok(received: &[u8], command: &str) -> bool {
    let expected = format!("[CFG] OK {command}").into_bytes();
    received
        .windows(expected.len().saturating_add(1))
        .any(|window| window.starts_with(&expected) && matches!(window.last(), Some(b'\r' | b'\n')))
}

fn collect_for(
    link: &mut dyn SerialLink,
    duration: Duration,
    received: &mut Vec<u8>,
) -> io::Result<()> {
    let deadline = Instant::now() + duration;
    let mut chunk = [0u8; 1024];
    loop {
        match link.receive(&mut chunk) {
            Ok(0) => std::thread::sleep(Duration::from_millis(5)),
            Ok(count) => {
                received.extend_from_slice(chunk.get(..count).unwrap_or_default());
                let excess = received.len().saturating_sub(RECEIVE_LIMIT);
                received.drain(..excess);
            }
            Err(e) if e.kind() == io::ErrorKind::TimedOut => {}
            Err(e) => return Err(e),
        }
        if Instant::now() >= deadline {
            return Ok(());
        }
    }
}

pub fn read_status(link: &mut dyn SerialLink, timing: &Timing) -> io::Result<BootStatus> {
    let deadline = Instant::now() + timing.status_timeout;
    let mut status = BootStatus::default();
    for _ in 0..STATUS_ATTEMPTS {
        if Instant::now() >= deadline {
            break;
        }
        link.clear_input()?;
        link.send(b"STATUS\n")?;
        let mut received = Vec::new();
        collect_for(link, timing.status_wait, &mut received)?;
        status = parse_status(&received);
        if status.responded {
            break;
        }
    }
    Ok(status)
}

pub fn provision(
    link: &mut dyn SerialLink,
    commands: &[String],
    timing: &Timing,
    lang: Lang,
    log: &dyn Fn(String),
) -> Result<(), String> {
    let io_error = |e: io::Error| e.to_string();
    link.set_rts(true).map_err(io_error)?;
    std::thread::sleep(timing.reset_pulse);
    link.set_rts(false).map_err(io_error)?;
    let deadline = Instant::now() + timing.provision_timeout;
    let mut received = Vec::new();
    for command in commands {
        loop {
            if Instant::now() >= deadline {
                return Err(trf(lang, Key::SetupFailed, &[("cmd", command)]));
            }
            link.send(format!("{command}\n").as_bytes())
                .map_err(io_error)?;
            collect_for(link, timing.send_interval, &mut received).map_err(io_error)?;
            if cfg_ok(&received, command) {
                log(trf(lang, Key::SetupOk, &[("cmd", command)]));
                received.clear();
                break;
            }
        }
    }
    Ok(())
}

#[cfg(feature = "app")]
pub struct PortLink(Box<dyn serialport::SerialPort>);

#[cfg(feature = "app")]
impl PortLink {
    pub fn open(port: &str) -> Result<Self, String> {
        let mut handle = serialport::new(port, crate::config::DETECT_BAUD)
            .flow_control(serialport::FlowControl::None)
            .timeout(Duration::from_millis(100))
            .dtr_on_open(false)
            .open()
            .map_err(|e| e.to_string())?;
        handle
            .write_data_terminal_ready(false)
            .and_then(|()| handle.write_request_to_send(false))
            .map_err(|e| e.to_string())?;
        Ok(PortLink(handle))
    }
}

#[cfg(feature = "app")]
impl SerialLink for PortLink {
    fn send(&mut self, data: &[u8]) -> io::Result<()> {
        io::Write::write_all(&mut self.0, data)
    }

    fn receive(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        io::Read::read(&mut self.0, buffer)
    }

    fn clear_input(&mut self) -> io::Result<()> {
        self.0
            .clear(serialport::ClearBuffer::Input)
            .map_err(io::Error::other)
    }

    fn set_rts(&mut self, level: bool) -> io::Result<()> {
        self.0
            .write_request_to_send(level)
            .map_err(io::Error::other)
    }
}

#[cfg(feature = "app")]
pub fn verify_boot_status(port: &str, lang: Lang, log: &dyn Fn(String)) -> BootStatus {
    log(tr(lang, Key::WaitReboot));
    std::thread::sleep(Duration::from_millis(2500));
    let result = PortLink::open(port)
        .and_then(|mut link| read_status(&mut link, &Timing::default()).map_err(|e| e.to_string()));
    result.unwrap_or_else(|error| {
        log(trf(lang, Key::StatusSkipped, &[("error", &error)]));
        BootStatus::default()
    })
}

#[cfg(feature = "app")]
pub fn provision_board(
    port: &str,
    commands: &[String],
    lang: Lang,
    log: &dyn Fn(String),
) -> Result<(), String> {
    let mut link = PortLink::open(port)?;
    provision(&mut link, commands, &Timing::default(), lang, log)
}
