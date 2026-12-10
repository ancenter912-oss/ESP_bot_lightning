#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Lang {
    En,
    Uk,
}

impl Lang {
    pub const ALL: [Lang; 2] = [Lang::En, Lang::Uk];

    pub fn code(self) -> &'static str {
        match self {
            Lang::En => "en",
            Lang::Uk => "uk",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Lang::En => "English",
            Lang::Uk => "Українська",
        }
    }

    pub fn from_code(code: &str) -> Option<Lang> {
        Lang::ALL.into_iter().find(|l| l.code() == code)
    }
}

macro_rules! strings {
    ($($key:ident => $en:expr, $uk:expr;)*) => {
        #[derive(Clone, Copy, Debug, PartialEq, Eq)]
        pub enum Key { $($key),* }

        impl Key {
            pub const ALL: &'static [Key] = &[$(Key::$key),*];

            pub fn text(self, lang: Lang) -> &'static str {
                match (self, lang) {
                    $((Key::$key, Lang::En) => $en, (Key::$key, Lang::Uk) => $uk,)*
                }
            }
        }
    };
}

strings! {
    BootHint => "ESP32 tip: hold the BOOT button on the board, press Flash and release BOOT once erasing/writing starts.",
        "Підказка для ESP32: затисніть кнопку BOOT на платі, натисніть «Прошити» і відпустіть BOOT після початку стирання/запису.";
    Detecting => "Checking which board is on {port}...", "Перевіряю, яка плата на {port}...";
    Detected => "{port}: found {chip}", "{port}: знайдено {chip}";
    NotEsp32 => "{port}: this is not a supported ESP32 board ({error}); nothing was written.",
        "{port}: це не підтримувана плата ESP32 ({error}); нічого не записано.";
    ConnectFailed => "{port}: could not connect to the board ({error}); nothing was written.",
        "{port}: не вдалося підключитися до плати ({error}); нічого не записано.";
    FwTooSmall => "Firmware file is too small ({size} bytes, at least {min_size} required)",
        "Файл прошивки замалий ({size} байт, потрібно щонайменше {min_size})";
    BadMerged => "Invalid ESP32 merged image: the header at {offset} is not 0xE9 (firmware.merged.bin is required)",
        "Некоректний об'єднаний образ ESP32: заголовок за адресою {offset} не 0xE9 (потрібен файл firmware.merged.bin)";
    BadHeader => "Invalid ESP32 header (expected 0xE9, firmware.bin is required)",
        "Некоректний заголовок ESP32 (очікується 0xE9, потрібен файл firmware.bin)";
    NoPubkey => "The built-in firmware signing public key is unusable",
        "Вбудований публічний ключ підпису прошивок непридатний";
    BadSignature => "Firmware signature mismatch: the file is corrupted or tampered with",
        "Підпис прошивки не збігся: файл пошкоджено або підроблено";
    NoSigFile => "missing signature file firmware.bin.sig", "немає файлу підпису firmware.bin.sig";
    MergedUnsignedApp => "the ESP32 merged image does not contain the signed application",
        "об'єднаний образ ESP32 не містить підписаного застосунку";
    CheckVersion => "Checking the latest ESP32 version on GitHub...", "Перевірка актуальної версії ESP32 на GitHub...";
    Downloading => "Downloading {name} v{ver}...", "Завантаження {name} v{ver}...";
    Downloaded => "Firmware v{ver} downloaded from GitHub, signature verified ({size} bytes).",
        "Прошивку v{ver} завантажено з GitHub, підпис перевірено ({size} байт).";
    DownloadedUnsigned => "WARNING: --allow-unsigned, firmware v{ver} was NOT signature-checked ({size} bytes).",
        "УВАГА: --allow-unsigned, підпис прошивки v{ver} НЕ перевірявся ({size} байт).";
    GithubUpdating => "Files on GitHub are still updating ({error}). Retrying in 3 s...",
        "Файли на GitHub ще оновлюються ({error}). Повтор через 3 с...";
    GithubFailed => "Could not download from GitHub ({error}). Trying the bundled copy...",
        "Не вдалося завантажити з GitHub ({error}). Пробуємо вбудовану копію...";
    UsingBundled => "Using bundled firmware v{ver} ({size} bytes). It may be older than the version on GitHub; the board updates itself over the air after boot.",
        "Використовується вбудована прошивка v{ver} ({size} байт). Вона може бути старішою за версію на GitHub; після запуску плата сама оновиться по повітрю.";
    NoFirmware => "Could not download the firmware from GitHub, and the bundled copy {path} was not found or is invalid.",
        "Не вдалося завантажити прошивку з GitHub, а вбудовану копію {path} не знайдено або вона некоректна.";
    SigHardStop => "STOP: firmware signature check failed ({error}). Flashing is cancelled; the bundled copy is NOT used after a signature failure. Do not flash this firmware: download the flasher again from the official source.",
        "СТОП: перевірка підпису прошивки не пройшла ({error}). Прошивку скасовано; вбудовану копію після збою підпису НЕ використовуємо. Не прошивайте цей файл: завантажте прошивальник знову з офіційного джерела.";
    LocalDowngrade => "STOP: the bundled firmware v{local} is older than the current version v{remote} on GitHub. Downgrade is refused. Check your internet connection and try again, or download a newer flasher.",
        "СТОП: вбудована прошивка v{local} старіша за актуальну v{remote} на GitHub. Пониження версії заборонено. Перевірте інтернет і повторіть спробу або завантажте новіший прошивальник.";
    Erasing => "Erasing board flash on {port}...", "Очищення пам'яті плати на {port}...";
    Writing => "Writing firmware to {port} ({offset}, baud={baud})...", "Запис прошивки на {port} ({offset}, baud={baud})...";
    Progress => "{percent}% written", "записано {percent}%";
    Verifying => "Verifying written data...", "Перевірка записаних даних...";
    WaitReboot => "Waiting for the board to reboot (2.5 s)...", "Очікування перезавантаження плати (2,5 с)...";
    StatusSkipped => "STATUS check skipped ({error}).", "Перевірку STATUS пропущено ({error}).";
    BadServer => "Bot address: use the form https://svitlo.lightbot.dev without a path",
        "Адреса бота: потрібен вигляд https://svitlo.lightbot.dev без шляху";
    BadVillage => "Village name is too long (up to 47 bytes, about 23 Cyrillic letters) or has control characters",
        "Назва селища задовга (до 47 байт, приблизно 23 літери кирилицею) або містить службові символи";
    BadChannel => "Channel must be stable or beta", "Канал має бути stable або beta";
    SetupOk => "Setting accepted: {cmd}", "Налаштування прийнято: {cmd}";
    SetupFailed => "The board did not confirm the setting \"{cmd}\". Firmware 2.0.7 (ESP32) or newer is required.",
        "Плата не підтвердила налаштування «{cmd}». Потрібна прошивка 2.0.7 (ESP32) чи новіша.";
    JobCrashed => "The flashing thread crashed", "Потік прошивки аварійно завершився";
    VersionChecking => "Latest ESP32 firmware: checking GitHub...", "Актуальна прошивка ESP32: перевірка GitHub...";
    VersionRemote => "Latest ESP32 firmware on GitHub: v{ver}", "Актуальна прошивка ESP32 на GitHub: v{ver}";
    VersionOffline => "Offline mode: local ESP32 firmware v{ver}", "Офлайн-режим: локальна прошивка ESP32 v{ver}";
    VersionUnreachable => "GitHub is unreachable (check the internet before flashing)",
        "GitHub недоступний (перевірте інтернет перед прошивкою)";
    IdleBanner => "Connect one or more ESP32 boards through a USB hub and press \"Flash all USB boards\".",
        "Підключіть одну або кілька плат ESP32 через USB-хаб і натисніть «Прошити всі USB-плати».";
    GuideButton => "Step-by-step guide", "Покрокова інструкція";
    Language => "Language", "Мова";
    PortsBox => "Boards (USB): select some or flash all", "Плати (USB): виберіть потрібні або прошийте всі";
    ColPort => "Port", "Порт";
    ColDevice => "Device", "Пристрій";
    ColStatus => "Status", "Статус";
    Refresh => "Refresh", "Оновити";
    ModeBox => "Flashing mode", "Режим прошивки";
    CleanMode => "Clean flash (erase everything)", "Чиста прошивка (стерти все)";
    KeepConfig => "Keep Wi-Fi and Telegram settings (do not erase flash)", "Зберегти налаштування Wi-Fi і Telegram (не стирати пам'ять)";
    AutoFlash => "Automatically flash every newly connected board (pipeline)", "Автоматично прошивати кожну нову підключену плату (конвеєр)";
    ServerCaption => "Bot address (empty = shared bot)", "Адреса бота (порожньо = спільний бот)";
    VillageCaption => "Village (board label, optional)", "Селище (мітка плати, за бажанням)";
    ChannelCaption => "Update channel", "Канал оновлень";
    ChannelDefault => "do not change", "не змінювати";
    Parallel => "Boards flashed at once", "Одночасно прошивати плат";
    FlashAll => "Flash all USB boards", "Прошити всі USB-плати";
    FlashSelected => "Flash selected", "Прошити вибрані";
    LogBox => "Flashing log", "Журнал прошивки";
    GuideTitle => "Step-by-step flashing guide", "Покрокова інструкція з прошивки";
    PortsFound => "USB boards found: {count} ({ports})", "Знайдено USB-плат: {count} ({ports})";
    PortsOther => "COM ports present, but none looks like CH340/CP2102/CH9102", "Є COM-порти, але жоден не схожий на CH340/CP2102/CH9102";
    PortsNone => "Connect ESP32 boards over USB (CH340/CP2102/CH9102 driver)...", "Підключіть плати ESP32 по USB (драйвер CH340/CP2102/CH9102)...";
    NoFreePorts => "No free COM ports found. Connect the ESP32 over USB and try again.", "Вільних COM-портів не знайдено. Підключіть ESP32 по USB і спробуйте знову.";
    StatusQueued => "Queued", "У черзі";
    StatusFlashing => "Flashing...", "Прошивка...";
    StatusError => "Error: {error}", "Помилка: {error}";
    FlashingBanner => "Flashing {count} board(s): {ports}. Do not unplug USB.", "Триває прошивка плат ({count}): {ports}. Не від'єднуйте USB.";
    LogStarted => "started", "старт";
    LogSuccess => "=== SUCCESS ===", "=== УСПІШНО ===";
    LogError => "=== ERROR: {error} ===", "=== ПОМИЛКА: {error} ===";
    DoneKeep => "Wi-Fi settings kept.", "налаштування Wi-Fi збережено.";
    DoneClean => "Connect a phone to the \"Light-Sensor-Setup\" Wi-Fi and approve the sensors in the bot.",
        "Підключіться з телефона до Wi-Fi «Light-Sensor-Setup» і схваліть датчики в боті.";
    DoneBanner => "DONE! v{ver} ({src}) flashed to {count} board(s): {tail}", "ГОТОВО! v{ver} ({src}) прошито на плат: {count}. {tail}";
    PartialBanner => "Succeeded: {ok}, failed: {bad}. See the log for details.", "Успішно: {ok}, помилки: {bad}. Подробиці в журналі.";
    SummaryLog => "=== Total: OK {ok}/{total} ===", "=== Підсумок: OK {ok}/{total} ===";
    CliNoPorts => "[ERROR] No COM ports found. Connect the ESP32 board over USB.", "[ERROR] COM-порти не знайдено. Підключіть плату ESP32 по USB.";
    CliNoUsb => "[ERROR] No USB boards (CH340/CP2102/CH9102) found.", "[ERROR] USB-плати (CH340/CP2102/CH9102) не знайдено.";
    CliFound => "[INFO] USB boards found: {count} ({ports})", "[INFO] Знайдено USB-плат: {count} ({ports})";
    CliSelected => "[INFO] Selected port: {port} ({desc})", "[INFO] Вибрано порт: {port} ({desc})";
    CliSummary => "=== Summary (v{ver}, {src}) ===", "=== Підсумок (v{ver}, {src}) ===";
    CliOkResponded => "[OK] {port}: board answered fw={fw} id={sensor_id}", "[OK] {port}: плата відповіла fw={fw} id={sensor_id}";
    CliOkFlashed => "[OK] {port}: flashed (a new board opens the Light-Sensor-Setup Wi-Fi)", "[OK] {port}: прошито (нова плата відкриє Wi-Fi Light-Sensor-Setup)";
}

fn board_text(text: &str) -> String {
    if cfg!(feature = "c6") {
        text.replace("DOIT DevKit V1 (30 pin) / ESP-WROOM-32", "DevKitC-1")
            .replace("ESP32", "ESP32-C6")
    } else {
        text.to_string()
    }
}

pub fn tr(lang: Lang, key: Key) -> String {
    board_text(key.text(lang))
}

pub fn trf(lang: Lang, key: Key, args: &[(&str, &str)]) -> String {
    let template = board_text(key.text(lang));
    let mut rest = template.as_str();
    let mut out = String::with_capacity(rest.len());
    while let Some((head, tail)) = rest.split_once('{') {
        out.push_str(head);
        let Some((name, after)) = tail.split_once('}') else {
            out.push('{');
            rest = tail;
            continue;
        };
        match args.iter().find(|(n, _)| *n == name) {
            Some((_, value)) => out.push_str(value),
            None => {
                out.push('{');
                out.push_str(name);
                out.push('}');
            }
        }
        rest = after;
    }
    out.push_str(rest);
    out
}

const GUIDE_EN: &[(&str, &str)] = &[
    ("Prepare the cable and the computer", "Use a USB cable that carries data (not charge-only). If the board does not show up as a COM port, install the CH340 or CP210x driver. Close the serial monitor, Arduino IDE and other programs that hold the COM port."),
    ("Check the board", "This flasher supports only ESP32: DOIT DevKit V1 (30 pin) / ESP-WROOM-32. Other chips are rejected before anything is written."),
    ("Choose the flashing mode", "A new or unknown board: use \"Clean flash\", the flash will be erased. A board already working on your network: choose \"Keep Wi-Fi and Telegram settings\" so Wi-Fi and the sensor's personal key stay."),
    ("Connect the board and press Flash", "The board appears in the port list. Press \"Flash all USB boards\" or tick one and press \"Flash selected\". If it is stuck at Connecting, hold the BOOT button and release it once writing starts."),
    ("Wait until it finishes", "Do not unplug the cable until the status shows done and the firmware version appears in the log. It usually takes less than a minute."),
    ("First run: board Wi-Fi", "A new board opens the Light-Sensor-Setup access point. Connect to it from a phone (the password is unique per board and is printed to the serial console as [PORTAL] Wi-Fi ... password), choose your home Wi-Fi, enter its password and a location name (for example, a street). Leave the token fields empty: an empty field means \"keep\", a \"-\" clears the value."),
    ("Connecting to the bot", "The sensor requests a connection to the shared bot by itself. The admin receives \"New sensor requests connection\" and has to press \"Approve\"."),
    ("If the sensor does not come online", "After a clean flash the sensor has a new personal key. If the bot does not accept it, open Admin, Sensors in the bot and press the 🔑 button next to that sensor (reset personal key), then reboot the board."),
    ("Check that it works", "In the bot: Admin, Sensors. The sensor must be online. No-solder check: short D13 and GND; the bot shows \"power on\"."),
    ("Over-the-air updates from now on", "New versions install themselves (OTA), the firmware is signed. A cable is needed only if auto-update fails or the board was reset."),
];

const GUIDE_UK: &[(&str, &str)] = &[
    ("Підготуйте кабель і комп'ютер", "Потрібен USB-кабель, який передає дані (не лише заряджання). Якщо плата не видна як COM-порт, встановіть драйвер CH340 або CP210x. Закрийте монітор порту, Arduino IDE та інші програми, які тримають COM-порт."),
    ("Перевірте плату", "Цей прошивальник підтримує лише ESP32: DOIT DevKit V1 (30 pin) / ESP-WROOM-32. Інші чипи відхиляються ще до запису."),
    ("Виберіть режим прошивки", "Нова або «чужа» плата: виберіть «Чиста прошивка», пам'ять буде очищено. Плата вже працює в мережі: виберіть «Зберегти налаштування Wi-Fi і Telegram», тоді Wi-Fi і особистий ключ датчика залишаться."),
    ("Підключіть плату і натисніть «Прошити»", "Плата з'явиться у списку портів. Натисніть «Прошити всі USB-плати» або позначте потрібну і натисніть «Прошити вибрані». Якщо зависло на Connecting, затисніть кнопку BOOT і відпустіть після початку запису."),
    ("Дочекайтеся завершення", "Не від'єднуйте кабель, поки статус не стане «готово» і в журналі не з'явиться версія прошивки. Зазвичай це менше хвилини."),
    ("Перший запуск: Wi-Fi плати", "Нова плата відкриє точку доступу Light-Sensor-Setup. Підключіться до неї з телефона (пароль унікальний для кожної плати й виводиться в серійну консоль як [PORTAL] Wi-Fi ... password), виберіть домашній Wi-Fi, введіть пароль і назву точки (наприклад, вулицю). Поля токенів залиште порожніми: порожнє поле означає «не змінювати», символ «-» видаляє значення."),
    ("Підключення до бота", "Датчик сам запросить підключення до спільного бота. Адміністратор отримає повідомлення «Новий датчик просить підключення» і має натиснути «Схвалити»."),
    ("Якщо датчик не з'явився онлайн", "Після чистої прошивки у датчика новий особистий ключ. Якщо бот його не приймає, у боті відкрийте Адмінка, Датчики і натисніть кнопку 🔑 біля цього датчика (скидання особистого ключа), потім перезавантажте плату."),
    ("Перевірте роботу", "У боті: Адмінка, Датчики. Датчик має бути онлайн. Перевірка без паяння: замкніть D13 і GND, у боті з'явиться «світло є»."),
    ("Далі оновлення по повітрю", "Нові версії встановлюються самі (OTA), прошивка підписана. Кабель потрібен лише якщо автооновлення не проходить або плату скинуто."),
];

pub fn guide_steps(lang: Lang) -> &'static [(&'static str, &'static str)] {
    match lang {
        Lang::En => GUIDE_EN,
        Lang::Uk => GUIDE_UK,
    }
}

pub fn guide_text(lang: Lang) -> String {
    guide_steps(lang)
        .iter()
        .enumerate()
        .map(|(i, (title, body))| board_text(&format!("{}. {title}\n   {body}", i + 1)))
        .collect::<Vec<_>>()
        .join("\n")
}
