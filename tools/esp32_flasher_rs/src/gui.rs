use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::sync::mpsc::{self, Receiver, Sender};
use std::time::{Duration, Instant};

use eframe::egui;

use crate::cli::Options;
use crate::config::*;
use crate::crypto::Trust;
use crate::flasher::{flash_board, run_parallel, Event, FlashPlan};
use crate::github::{
    fetch_firmware, fetch_remote_version, read_local_version, resolve_raw_base, HttpFetch, Request,
};
use crate::i18n::{guide_text, tr, trf, Key, Lang};
use crate::ports::{list_ports, PortEntry};
use crate::serial_proto::build_setup_commands;

const WINDOW_SIZE: [f32; 2] = [760.0, 820.0];
const MIN_WINDOW_SIZE: [f32; 2] = [640.0, 600.0];
const PORT_REFRESH: Duration = Duration::from_secs(2);
const REPAINT_INTERVAL: Duration = Duration::from_millis(150);
const LOG_LIMIT: usize = 2000;
const PORT_LIST_HEIGHT: f32 = 130.0;
const COLOR_OK: egui::Color32 = egui::Color32::from_rgb(0x2E, 0x9E, 0x5B);
const COLOR_ERROR: egui::Color32 = egui::Color32::from_rgb(0xD6, 0x45, 0x45);
const COLOR_BUSY: egui::Color32 = egui::Color32::from_rgb(0x3B, 0x82, 0xC4);
const COLOR_HINT: egui::Color32 = egui::Color32::from_rgb(0xC4, 0x8A, 0x1E);

enum Message {
    Version(Board, bool, VersionInfo),
    Log(String),
    Job(Event),
    BatchDone(Result<(String, &'static str), String>),
}

enum VersionInfo {
    Remote(String),
    Offline(String),
    Unreachable,
}

enum PortState {
    Queued,
    Flashing,
    Ok(String),
    Failed(String),
}

enum Banner {
    Idle,
    Flashing(Vec<String>),
    Error(String),
    Done {
        version: String,
        source: &'static str,
        keep_config: bool,
        count: usize,
    },
    Partial {
        ok: usize,
        bad: usize,
    },
}

struct App {
    lang: Lang,
    board: Board,
    allow_unsigned: bool,
    baud: u32,
    max_parallel: usize,
    keep_config: bool,
    auto_flash: bool,
    server: String,
    village: String,
    channel: &'static str,
    ports: Vec<PortEntry>,
    selected: BTreeSet<String>,
    states: BTreeMap<String, PortState>,
    known: Option<BTreeSet<String>>,
    waiting: BTreeSet<String>,
    batch: Vec<String>,
    log: VecDeque<String>,
    version: Option<VersionInfo>,
    banner: Banner,
    show_guide: bool,
    last_refresh: Instant,
    sender: Sender<Message>,
    receiver: Receiver<Message>,
}

pub fn run(options: Options, lang: Lang) -> Result<(), String> {
    let native = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size(WINDOW_SIZE)
            .with_min_inner_size(MIN_WINDOW_SIZE),
        ..Default::default()
    };
    eframe::run_native(
        SETTINGS_DIR_NAME,
        native,
        Box::new(move |_| Ok(Box::new(App::new(options, lang)))),
    )
    .map_err(|e| e.to_string())
}

impl App {
    fn new(options: Options, lang: Lang) -> Self {
        let (sender, receiver) = mpsc::channel();
        let channel = match options.channel.as_str() {
            "beta" => "beta",
            "stable" => "stable",
            _ => "",
        };
        let mut app = App {
            lang,
            board: options.board,
            allow_unsigned: options.allow_unsigned,
            baud: options.baud,
            max_parallel: options.max_parallel,
            keep_config: options.keep_config,
            auto_flash: false,
            server: options.server,
            village: options.village,
            channel,
            ports: Vec::new(),
            selected: BTreeSet::new(),
            states: BTreeMap::new(),
            known: None,
            waiting: BTreeSet::new(),
            batch: Vec::new(),
            log: VecDeque::new(),
            version: None,
            banner: Banner::Idle,
            show_guide: false,
            last_refresh: Instant::now(),
            sender,
            receiver,
        };
        app.refresh_ports();
        app.check_version();
        app
    }

    fn busy(&self) -> bool {
        !self.batch.is_empty()
    }

    fn append_log(&mut self, line: String) {
        self.log.push_back(line);
        while self.log.len() > LOG_LIMIT {
            self.log.pop_front();
        }
    }

    fn check_version(&mut self) {
        self.version = None;
        let sender = self.sender.clone();
        let keep = self.keep_config;
        let board = self.board;
        std::thread::spawn(move || {
            let base = resolve_raw_base(&HttpFetch, board);
            let info = match fetch_remote_version(&HttpFetch, &base) {
                Ok(version) => VersionInfo::Remote(version),
                Err(_) => read_local_version(&local_firmware_dirs(board), keep)
                    .map_or(VersionInfo::Unreachable, VersionInfo::Offline),
            };
            let _ = sender.send(Message::Version(board, keep, info));
        });
    }

    fn refresh_ports(&mut self) {
        self.last_refresh = Instant::now();
        self.ports = list_ports();
        let present: BTreeSet<String> = self.ports.iter().map(|p| p.name.clone()).collect();
        self.selected.retain(|p| present.contains(p));
        let batch = &self.batch;
        self.states
            .retain(|p, _| present.contains(p) || batch.contains(p));
        if let Some(known) = &self.known {
            if self.auto_flash {
                for port in self.ports.iter().filter(|p| p.score > 0) {
                    if !known.contains(&port.name) && !self.batch.contains(&port.name) {
                        self.waiting.insert(port.name.clone());
                    }
                }
            }
        }
        self.waiting.retain(|p| present.contains(p));
        self.known = Some(present);
        if !self.auto_flash {
            self.waiting.clear();
        } else if !self.busy() && !self.waiting.is_empty() {
            let ports: Vec<String> = std::mem::take(&mut self.waiting).into_iter().collect();
            self.start_batch(ports);
        }
    }

    fn start_batch(&mut self, ports: Vec<String>) {
        if self.busy() {
            return;
        }
        if ports.is_empty() {
            self.banner = Banner::Error(tr(self.lang, Key::NoFreePorts));
            return;
        }
        let lang = self.lang;
        let setup = match build_setup_commands(&self.server, &self.village, self.channel, lang) {
            Ok(setup) => setup,
            Err(error) => {
                self.banner = Banner::Error(error);
                return;
            }
        };
        for port in &ports {
            self.states.insert(port.clone(), PortState::Queued);
        }
        self.batch = ports.clone();
        self.banner = Banner::Flashing(ports.clone());

        let sender = self.sender.clone();
        let board = self.board;
        let (keep_config, baud, max_parallel, allow_unsigned) = (
            self.keep_config,
            self.baud,
            self.max_parallel,
            self.allow_unsigned,
        );
        std::thread::spawn(move || {
            let request = Request {
                board,
                keep_config,
                trust: Trust {
                    public_key_pem: OTA_PUBLIC_KEY_PEM,
                    allow_unsigned,
                },
                local_dirs: local_firmware_dirs(board),
                lang,
            };
            let log = |m: String| {
                let _ = sender.send(Message::Log(m));
            };
            let outcome = match fetch_firmware(&HttpFetch, &request, &std::thread::sleep, &log) {
                Ok(firmware) => {
                    let plan = FlashPlan {
                        board,
                        data: &firmware.data,
                        keep_config,
                        baud,
                        setup: &setup,
                        lang,
                    };
                    let (events, incoming) = mpsc::channel();
                    std::thread::scope(|scope| {
                        let forward = sender.clone();
                        scope.spawn(move || {
                            for event in incoming {
                                let _ = forward.send(Message::Job(event));
                            }
                        });
                        run_parallel(&ports, max_parallel, lang, events, |port, log| {
                            flash_board(port, &plan, log)
                        });
                    });
                    Ok((firmware.version.clone(), firmware.source.label()))
                }
                Err(error) => Err(error.to_string()),
            };
            let _ = sender.send(Message::BatchDone(outcome));
        });
    }

    fn handle_messages(&mut self) {
        while let Ok(message) = self.receiver.try_recv() {
            match message {
                Message::Version(board, keep, info) => {
                    if board == self.board && keep == self.keep_config {
                        self.version = Some(info);
                    }
                }
                Message::Log(line) => self.append_log(line),
                Message::Job(event) => self.handle_event(event),
                Message::BatchDone(outcome) => self.finish_batch(outcome),
            }
        }
    }

    fn handle_event(&mut self, event: Event) {
        let lang = self.lang;
        match event {
            Event::Start(port) => {
                self.append_log(format!("[{port}] {}", tr(lang, Key::LogStarted)));
                self.states.insert(port, PortState::Flashing);
            }
            Event::Log(port, line) => self.append_log(format!("[{port}] {line}")),
            Event::Done(port, Ok(status)) => {
                self.append_log(format!("[{port}] {}", tr(lang, Key::LogSuccess)));
                if status.responded {
                    self.append_log(trf(
                        lang,
                        Key::CliOkResponded,
                        &[
                            ("port", &port),
                            ("fw", &status.fw_version),
                            ("sensor_id", &status.sensor_id),
                        ],
                    ));
                }
                self.states.insert(port, PortState::Ok(status.fw_version));
            }
            Event::Done(port, Err(error)) => {
                let line = trf(lang, Key::LogError, &[("error", &error)]);
                self.append_log(format!("[{port}] {line}"));
                let first = error.lines().next().unwrap_or_default().to_string();
                self.states.insert(port, PortState::Failed(first));
            }
        }
    }

    fn finish_batch(&mut self, outcome: Result<(String, &'static str), String>) {
        let ports = std::mem::take(&mut self.batch);
        match outcome {
            Err(error) => {
                for port in &ports {
                    self.states
                        .insert(port.clone(), PortState::Failed(error.clone()));
                }
                self.append_log(trf(self.lang, Key::LogError, &[("error", &error)]));
                self.waiting.clear();
                self.banner = Banner::Error(error);
            }
            Ok((version, source)) => {
                let ok = ports
                    .iter()
                    .filter(|p| matches!(self.states.get(*p), Some(PortState::Ok(_))))
                    .count();
                self.append_log(trf(
                    self.lang,
                    Key::SummaryLog,
                    &[("ok", &ok.to_string()), ("total", &ports.len().to_string())],
                ));
                self.banner = if ok == ports.len() {
                    Banner::Done {
                        version,
                        source,
                        keep_config: self.keep_config,
                        count: ok,
                    }
                } else {
                    Banner::Partial {
                        ok,
                        bad: ports.len() - ok,
                    }
                };
            }
        }
    }

    fn header(&mut self, ui: &mut egui::Ui) {
        let busy = self.busy();
        ui.horizontal(|ui| {
            ui.heading(SETTINGS_DIR_NAME);
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                let before = self.lang;
                ui.add_enabled_ui(!busy, |ui| {
                    egui::ComboBox::from_id_salt("lang")
                        .selected_text(self.lang.label())
                        .show_ui(ui, |ui| {
                            for lang in Lang::ALL {
                                ui.selectable_value(&mut self.lang, lang, lang.label());
                            }
                        });
                });
                ui.label(tr(self.lang, Key::Language));
                if self.lang != before {
                    save_lang(self.lang);
                }
                if ui.button(tr(self.lang, Key::GuideButton)).clicked() {
                    self.show_guide = true;
                }
            });
        });
        let lang = self.lang;
        let board = [("board", self.board.label())];
        ui.label(match &self.version {
            None => trf(lang, Key::VersionChecking, &board),
            Some(VersionInfo::Remote(v)) => trf(lang, Key::VersionRemote, &[board[0], ("ver", v)]),
            Some(VersionInfo::Offline(v)) => {
                trf(lang, Key::VersionOffline, &[board[0], ("ver", v)])
            }
            Some(VersionInfo::Unreachable) => trf(lang, Key::VersionUnreachable, &board),
        });
        if self.allow_unsigned {
            ui.colored_label(COLOR_ERROR, "--allow-unsigned");
        }
    }

    fn board_picker(&mut self, ui: &mut egui::Ui) {
        let lang = self.lang;
        let busy = self.busy();
        let before = self.board;
        ui.separator();
        ui.horizontal(|ui| {
            ui.strong(tr(lang, Key::BoardCaption));
            ui.add_enabled_ui(!busy, |ui| {
                egui::ComboBox::from_id_salt("board")
                    .selected_text(self.board.label())
                    .show_ui(ui, |ui| {
                        for board in Board::ALL {
                            let text = format!("{} ({})", board.label(), board.chip_name());
                            ui.selectable_value(&mut self.board, board, text);
                        }
                    });
            });
        });
        if self.board.native_usb() {
            ui.colored_label(COLOR_HINT, tr(lang, Key::BoardUsbHint));
        }
        if self.board.chip_name() == "ESP32-C6" {
            ui.colored_label(COLOR_HINT, tr(lang, Key::BoardSameChip));
        }
        if self.board != before {
            self.check_version();
        }
    }

    fn port_list(&mut self, ui: &mut egui::Ui) {
        let lang = self.lang;
        let busy = self.busy();
        ui.separator();
        ui.strong(tr(lang, Key::PortsBox));
        egui::ScrollArea::vertical()
            .id_salt("ports")
            .max_height(PORT_LIST_HEIGHT)
            .auto_shrink([false, false])
            .show(ui, |ui| {
                egui::Grid::new("port_grid")
                    .num_columns(3)
                    .striped(true)
                    .show(ui, |ui| {
                        ui.label(tr(lang, Key::ColPort));
                        ui.label(tr(lang, Key::ColDevice));
                        ui.label(tr(lang, Key::ColStatus));
                        ui.end_row();
                        for port in &self.ports {
                            let mut checked = self.selected.contains(&port.name);
                            let toggled = ui
                                .add_enabled(!busy, egui::Checkbox::new(&mut checked, &port.name))
                                .changed();
                            if toggled && checked {
                                self.selected.insert(port.name.clone());
                            } else if toggled {
                                self.selected.remove(&port.name);
                            }
                            ui.label(&port.description);
                            match self.states.get(&port.name) {
                                None => ui.label(""),
                                Some(PortState::Queued) => {
                                    ui.colored_label(COLOR_BUSY, tr(lang, Key::StatusQueued))
                                }
                                Some(PortState::Flashing) => {
                                    ui.colored_label(COLOR_BUSY, tr(lang, Key::StatusFlashing))
                                }
                                Some(PortState::Ok(fw)) if fw.is_empty() => {
                                    ui.colored_label(COLOR_OK, "OK")
                                }
                                Some(PortState::Ok(fw)) => {
                                    ui.colored_label(COLOR_OK, format!("OK v{fw}"))
                                }
                                Some(PortState::Failed(e)) => ui.colored_label(
                                    COLOR_ERROR,
                                    trf(lang, Key::StatusError, &[("error", e)]),
                                ),
                            };
                            ui.end_row();
                        }
                    });
            });
        let usb: Vec<&str> = self
            .ports
            .iter()
            .filter(|p| p.score > 0)
            .map(|p| p.name.as_str())
            .collect();
        let summary = if !usb.is_empty() {
            trf(
                lang,
                Key::PortsFound,
                &[
                    ("count", &usb.len().to_string()),
                    ("ports", &usb.join(", ")),
                ],
            )
        } else if self.ports.is_empty() {
            tr(lang, Key::PortsNone)
        } else {
            tr(lang, Key::PortsOther)
        };
        ui.horizontal(|ui| {
            if ui.button(tr(lang, Key::Refresh)).clicked() {
                self.refresh_ports();
            }
            ui.label(summary);
        });
    }

    fn settings(&mut self, ui: &mut egui::Ui) {
        let lang = self.lang;
        let busy = self.busy();
        ui.separator();
        ui.strong(tr(lang, Key::ModeBox));
        let keep_before = self.keep_config;
        ui.add_enabled_ui(!busy, |ui| {
            ui.radio_value(&mut self.keep_config, false, tr(lang, Key::CleanMode));
            ui.radio_value(&mut self.keep_config, true, tr(lang, Key::KeepConfig));
            ui.checkbox(&mut self.auto_flash, tr(lang, Key::AutoFlash));
            egui::Grid::new("provision").num_columns(2).show(ui, |ui| {
                ui.label(tr(lang, Key::ServerCaption));
                ui.text_edit_singleline(&mut self.server);
                ui.end_row();
                ui.label(tr(lang, Key::VillageCaption));
                ui.text_edit_singleline(&mut self.village);
                ui.end_row();
                ui.label(tr(lang, Key::ChannelCaption));
                ui.horizontal(|ui| {
                    ui.radio_value(&mut self.channel, "", tr(lang, Key::ChannelDefault));
                    ui.radio_value(&mut self.channel, "stable", "stable");
                    ui.radio_value(&mut self.channel, "beta", "beta");
                });
                ui.end_row();
                ui.label(tr(lang, Key::Parallel));
                ui.add(egui::DragValue::new(&mut self.max_parallel).range(1..=MAX_PARALLEL_LIMIT));
                ui.end_row();
            });
        });
        if self.keep_config != keep_before {
            self.check_version();
        }
        ui.separator();
        ui.horizontal(|ui| {
            let all = egui::Button::new(tr(lang, Key::FlashAll));
            if ui.add_enabled(!busy, all).clicked() {
                let usb = self
                    .ports
                    .iter()
                    .filter(|p| p.score > 0)
                    .map(|p| p.name.clone())
                    .collect();
                self.start_batch(usb);
            }
            let some = egui::Button::new(tr(lang, Key::FlashSelected));
            if ui.add_enabled(!busy, some).clicked() {
                self.start_batch(self.selected.iter().cloned().collect());
            }
            if self.busy() {
                ui.spinner();
            }
        });
    }

    fn banner_and_log(&mut self, ui: &mut egui::Ui) {
        let lang = self.lang;
        let (color, text) = match &self.banner {
            Banner::Idle => (COLOR_BUSY, tr(lang, Key::IdleBanner)),
            Banner::Flashing(ports) => (
                COLOR_BUSY,
                trf(
                    lang,
                    Key::FlashingBanner,
                    &[
                        ("count", &ports.len().to_string()),
                        ("ports", &ports.join(", ")),
                    ],
                ),
            ),
            Banner::Error(error) => (COLOR_ERROR, error.clone()),
            Banner::Done {
                version,
                source,
                keep_config,
                count,
            } => {
                let tail = tr(
                    lang,
                    if *keep_config {
                        Key::DoneKeep
                    } else {
                        Key::DoneClean
                    },
                );
                (
                    COLOR_OK,
                    trf(
                        lang,
                        Key::DoneBanner,
                        &[
                            ("ver", version),
                            ("src", source),
                            ("count", &count.to_string()),
                            ("tail", &tail),
                        ],
                    ),
                )
            }
            Banner::Partial { ok, bad } => (
                COLOR_ERROR,
                trf(
                    lang,
                    Key::PartialBanner,
                    &[("ok", &ok.to_string()), ("bad", &bad.to_string())],
                ),
            ),
        };
        ui.colored_label(color, egui::RichText::new(text).strong());
        ui.separator();
        ui.strong(tr(lang, Key::LogBox));
        egui::ScrollArea::vertical()
            .id_salt("log")
            .auto_shrink([false, false])
            .stick_to_bottom(true)
            .show(ui, |ui| {
                for line in &self.log {
                    ui.monospace(line);
                }
            });
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        self.handle_messages();
        if self.busy() && ui.ctx().input(|i| i.viewport().close_requested()) {
            ui.ctx()
                .send_viewport_cmd(egui::ViewportCommand::CancelClose);
        }
        if self.last_refresh.elapsed() >= PORT_REFRESH {
            self.refresh_ports();
        }
        egui::CentralPanel::default().show(ui, |ui| {
            self.header(ui);
            self.board_picker(ui);
            self.port_list(ui);
            self.settings(ui);
            self.banner_and_log(ui);
        });
        let lang = self.lang;
        egui::Window::new(tr(lang, Key::GuideTitle))
            .open(&mut self.show_guide)
            .default_size([600.0, 520.0])
            .vscroll(true)
            .show(ui.ctx(), |ui| {
                ui.label(guide_text(lang));
            });
        ui.ctx().request_repaint_after(REPAINT_INTERVAL);
    }
}
