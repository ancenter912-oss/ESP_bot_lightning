use std::collections::VecDeque;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::mpsc::Sender;
use std::sync::{Mutex, PoisonError};

use crate::config::MAX_PARALLEL_LIMIT;
use crate::i18n::{tr, Key, Lang};
use crate::serial_proto::BootStatus;

#[derive(Debug)]
pub enum Event {
    Start(String),
    Log(String, String),
    Done(String, Result<BootStatus, String>),
}

pub fn unique_ports(ports: &[String]) -> Vec<String> {
    let mut unique: Vec<String> = Vec::new();
    for port in ports.iter().map(|p| p.trim()).filter(|p| !p.is_empty()) {
        if !unique.iter().any(|u| u.eq_ignore_ascii_case(port)) {
            unique.push(port.to_string());
        }
    }
    unique
}

pub fn run_parallel<J>(
    ports: &[String],
    max_parallel: usize,
    lang: Lang,
    events: Sender<Event>,
    job: J,
) where
    J: Fn(&str, &dyn Fn(String)) -> Result<BootStatus, String> + Sync,
{
    let ports = unique_ports(ports);
    let workers = max_parallel.clamp(1, MAX_PARALLEL_LIMIT).min(ports.len());
    let queue = Mutex::new(VecDeque::from(ports));
    std::thread::scope(|scope| {
        for _ in 0..workers {
            let events = events.clone();
            let queue = &queue;
            let job = &job;
            scope.spawn(move || loop {
                let next = queue
                    .lock()
                    .unwrap_or_else(PoisonError::into_inner)
                    .pop_front();
                let Some(port) = next else { break };
                let _ = events.send(Event::Start(port.clone()));
                let log = |message: String| {
                    let _ = events.send(Event::Log(port.clone(), message));
                };
                let result = catch_unwind(AssertUnwindSafe(|| job(&port, &log)))
                    .unwrap_or_else(|_| Err(tr(lang, Key::JobCrashed)));
                let _ = events.send(Event::Done(port, result));
            });
        }
    });
}

#[cfg(feature = "app")]
mod hardware {
    use std::time::Duration;

    use espflash::connection::{Connection, ResetAfterOperation, ResetBeforeOperation};
    use espflash::flasher::Flasher;
    use espflash::target::{Chip, ProgressCallbacks};
    use serialport::{FlowControl, SerialPortType, UsbPortInfo};

    use crate::config::{APP_OFFSET, DETECT_BAUD};
    use crate::i18n::{tr, trf, Key, Lang};
    use crate::serial_proto::{provision_board, verify_boot_status, BootStatus};

    #[cfg(not(feature = "c6"))]
    const TARGET_CHIP: Chip = Chip::Esp32;
    #[cfg(not(feature = "c6"))]
    const TARGET_NAME: &str = "ESP32";
    #[cfg(feature = "c6")]
    const TARGET_CHIP: Chip = Chip::Esp32c6;
    #[cfg(feature = "c6")]
    const TARGET_NAME: &str = "ESP32-C6";

    pub struct FlashPlan<'a> {
        pub data: &'a [u8],
        pub keep_config: bool,
        pub baud: u32,
        pub setup: &'a [String],
        pub lang: Lang,
    }

    struct Progress<'a> {
        total: usize,
        next_percent: usize,
        lang: Lang,
        log: &'a dyn Fn(String),
    }

    impl ProgressCallbacks for Progress<'_> {
        fn init(&mut self, _addr: u32, total: usize) {
            self.total = total;
            self.next_percent = 0;
        }

        fn update(&mut self, current: usize) {
            let percent = current.saturating_mul(100) / self.total.max(1);
            if percent >= self.next_percent {
                let text = percent.min(100).to_string();
                (self.log)(trf(self.lang, Key::Progress, &[("percent", &text)]));
                self.next_percent = percent + 10;
            }
        }

        fn verifying(&mut self) {
            (self.log)(tr(self.lang, Key::Verifying));
        }

        fn finish(&mut self, _skipped: bool) {}
    }

    fn usb_info(port: &str) -> UsbPortInfo {
        serialport::available_ports()
            .unwrap_or_default()
            .into_iter()
            .find(|p| p.port_name.eq_ignore_ascii_case(port))
            .and_then(|p| match p.port_type {
                SerialPortType::UsbPort(info) => Some(info),
                _ => None,
            })
            .unwrap_or(UsbPortInfo {
                vid: 0,
                pid: 0,
                serial_number: None,
                manufacturer: None,
                product: None,
            })
    }

    fn connect(port: &str, plan: &FlashPlan<'_>, log: &dyn Fn(String)) -> Result<Flasher, String> {
        let lang = plan.lang;
        let failed = |key: Key, error: String| trf(lang, key, &[("port", port), ("error", &error)]);
        let with_hint = |message: String| format!("{message}\n{}", tr(lang, Key::BootHint));
        log(trf(lang, Key::Detecting, &[("port", port)]));
        let serial = serialport::new(port, DETECT_BAUD)
            .flow_control(FlowControl::None)
            .timeout(Duration::from_secs(3))
            .open_native()
            .map_err(|e| with_hint(failed(Key::ConnectFailed, e.to_string())))?;
        let connection = Connection::new(
            serial,
            usb_info(port),
            ResetAfterOperation::HardReset,
            ResetBeforeOperation::DefaultReset,
            DETECT_BAUD,
        );
        let flasher = Flasher::connect(
            connection,
            true,
            true,
            false,
            Some(TARGET_CHIP),
            Some(plan.baud),
        )
        .map_err(|e| match e {
            espflash::Error::ChipMismatch(_, found) => failed(Key::NotEsp32, found),
            espflash::Error::ChipDetectError(found) => failed(Key::NotEsp32, found),
            other => with_hint(failed(Key::ConnectFailed, other.to_string())),
        })?;
        if flasher.chip() != TARGET_CHIP {
            return Err(failed(Key::NotEsp32, flasher.chip().to_string()));
        }
        log(trf(
            lang,
            Key::Detected,
            &[("port", port), ("chip", TARGET_NAME)],
        ));
        Ok(flasher)
    }

    fn write(port: &str, plan: &FlashPlan<'_>, log: &dyn Fn(String)) -> Result<(), String> {
        let lang = plan.lang;
        let mut flasher = connect(port, plan, log)?;
        let offset = if plan.keep_config { APP_OFFSET } else { 0 };
        let offset = u32::try_from(offset).map_err(|e| e.to_string())?;
        let hint = |e: espflash::Error| format!("{e}\n{}", tr(lang, Key::BootHint));
        if !plan.keep_config {
            log(trf(lang, Key::Erasing, &[("port", port)]));
            flasher.erase_flash().map_err(hint)?;
        }
        log(trf(
            lang,
            Key::Writing,
            &[
                ("port", port),
                ("offset", &format!("0x{offset:X}")),
                ("baud", &plan.baud.to_string()),
            ],
        ));
        let mut progress = Progress {
            total: 0,
            next_percent: 0,
            lang,
            log,
        };
        flasher
            .write_bin_to_flash(offset, plan.data, &mut progress)
            .map_err(hint)?;
        let chip = flasher.chip();
        flasher.connection().reset_after(true, chip).map_err(hint)?;
        Ok(())
    }

    pub fn flash_board(
        port: &str,
        plan: &FlashPlan<'_>,
        log: &dyn Fn(String),
    ) -> Result<BootStatus, String> {
        write(port, plan, log)?;
        if !plan.setup.is_empty() {
            provision_board(port, plan.setup, plan.lang, log)?;
        }
        Ok(verify_boot_status(port, plan.lang, log))
    }
}

#[cfg(feature = "app")]
pub use hardware::{flash_board, FlashPlan};
