use crate::config::Board;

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
    BootHintUsb => "{board} tip: if the board is not found, unplug USB, hold the BOOT button, plug USB back in, release BOOT and press Flash.",
        "Підказка для {board}: якщо плату не знайдено, від'єднайте USB, затисніть кнопку BOOT, знову підключіть USB, відпустіть BOOT і натисніть «Прошити».";
    Detecting => "Checking which board is on {port}...", "Перевіряю, яка плата на {port}...";
    Detected => "{port}: found {chip}", "{port}: знайдено {chip}";
    NotEsp32 => "{port}: this is not a supported board ({error}); nothing was written.",
        "{port}: це не підтримувана плата ({error}); нічого не записано.";
    WrongChip => "{port}: the selected board is {board} ({chip}), but the connected chip is {found}; nothing was written. Choose the right board in the list and try again.",
        "{port}: вибрано плату {board} ({chip}), а підключено чип {found}; нічого не записано. Виберіть правильну плату у списку і повторіть.";
    ConnectFailed => "{port}: could not connect to the board ({error}); nothing was written.",
        "{port}: не вдалося підключитися до плати ({error}); нічого не записано.";
    FwTooSmall => "Firmware file is too small ({size} bytes, at least {min_size} required)",
        "Файл прошивки замалий ({size} байт, потрібно щонайменше {min_size})";
    BadMerged => "Invalid merged image: the header at {offset} is not 0xE9 (firmware.merged.bin is required)",
        "Некоректний об'єднаний образ: заголовок за адресою {offset} не 0xE9 (потрібен файл firmware.merged.bin)";
    BadHeader => "Invalid firmware header (expected 0xE9, firmware.bin is required)",
        "Некоректний заголовок прошивки (очікується 0xE9, потрібен файл firmware.bin)";
    ImageWrongChip => "The firmware file is built for another chip (chip id {found} at {offset}); {board} needs {chip} (chip id {expected}). Nothing was written.",
        "Файл прошивки зібрано для іншого чипа (chip id {found} за адресою {offset}); для {board} потрібен {chip} (chip id {expected}). Нічого не записано.";
    NoPubkey => "The built-in firmware signing public key is unusable",
        "Вбудований публічний ключ підпису прошивок непридатний";
    BadSignature => "Firmware signature mismatch: the file is corrupted or tampered with",
        "Підпис прошивки не збігся: файл пошкоджено або підроблено";
    NoSigFile => "missing signature file firmware.bin.sig", "немає файлу підпису firmware.bin.sig";
    MergedUnsignedApp => "the merged image does not contain the signed application",
        "об'єднаний образ не містить підписаного застосунку";
    CheckVersion => "Checking the latest {board} version on GitHub...", "Перевірка актуальної версії {board} на GitHub...";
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
    NoFirmware => "No {board} firmware: GitHub has none in the {dir}/ folder or is unreachable, and the bundled copy {path} was not found or is invalid. Firmware for this board may not be published yet.",
        "Немає прошивки для {board}: на GitHub у папці {dir}/ її немає або GitHub недоступний, а вбудовану копію {path} не знайдено або вона некоректна. Можливо, прошивку для цієї плати ще не опубліковано.";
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
    SetupFailed => "The board did not confirm the setting \"{cmd}\". Setup over USB needs firmware ESP32 2.0.7+ or C3 Super Mini / XIAO ESP32-C6 3.0.0+.",
        "Плата не підтвердила налаштування «{cmd}». Для налаштування по USB потрібна прошивка ESP32 2.0.7+ або C3 Super Mini / XIAO ESP32-C6 3.0.0+.";
    JobCrashed => "The flashing thread crashed", "Потік прошивки аварійно завершився";
    VersionChecking => "Latest {board} firmware: checking GitHub...", "Актуальна прошивка {board}: перевірка GitHub...";
    VersionRemote => "Latest {board} firmware on GitHub: v{ver}", "Актуальна прошивка {board} на GitHub: v{ver}";
    VersionOffline => "Offline mode: local {board} firmware v{ver}", "Офлайн-режим: локальна прошивка {board} v{ver}";
    VersionUnreachable => "{board} firmware not found on GitHub (no internet, or not published yet for this board)",
        "Прошивку {board} на GitHub не знайдено (немає інтернету або для цієї плати її ще не опубліковано)";
    IdleBanner => "Choose the board type, connect one or more boards through a USB hub and press \"Flash all USB boards\".",
        "Виберіть тип плати, підключіть одну або кілька плат через USB-хаб і натисніть «Прошити всі USB-плати».";
    ImageTagWrong => "The firmware file is for another board (board tag {found}); the selected board {board} needs {tag}. Nothing was written.",
        "Файл прошивки призначено для іншої плати (мітка плати {found}); для вибраної плати {board} потрібна {tag}. Нічого не записано.";
    ImageTagForeign => "The firmware file is for another board (board tag {found}); {board} firmware carries no such tag. Nothing was written.",
        "Файл прошивки призначено для іншої плати (мітка плати {found}); прошивка {board} такої мітки не має. Нічого не записано.";
    ImageTagMissing => "The firmware file has no board tag {tag}, so it is not built for {board}. Nothing was written.",
        "У файлі прошивки немає мітки плати {tag}, тож його зібрано не для {board}. Нічого не записано.";
    BoardCaption => "Board", "Плата";
    BoardUsbHint => "Not detected? Unplug USB, hold BOOT, plug USB in, release BOOT. A clean flash erases Wi-Fi settings: the board then opens the Light-Sensor-Setup Wi-Fi again.",
        "Не знаходиться? Від'єднайте USB, затисніть BOOT, підключіть USB, відпустіть BOOT. Чиста прошивка стирає налаштування Wi-Fi: після неї плата знову відкриє Wi-Fi Light-Sensor-Setup.";
    BoardSameChip => "The chip check cannot tell XIAO ESP32-C6 from ESP32-C6 DevKitC-1: both are ESP32-C6. The board tag check only guarantees that the firmware file matches the selected board, not the connected one. Make sure the selected board is the one you connected.",
        "Перевірка чипа не відрізнить XIAO ESP32-C6 від ESP32-C6 DevKitC-1: в обох ESP32-C6. Перевірка мітки плати гарантує лише, що файл прошивки відповідає вибраній платі, а не підключеній. Переконайтеся, що вибрано саме ту плату, яку підключено.";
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
    PortsOther => "COM ports present, but none looks like a board (CH340/CP2102/CH9102 adapter or built-in ESP32-C3/C6 USB)", "Є COM-порти, але жоден не схожий на плату (адаптер CH340/CP2102/CH9102 або вбудований USB ESP32-C3/C6)";
    PortsNone => "Connect the boards over USB (ESP32: CH340/CP2102/CH9102 driver; C3/XIAO: built-in USB)...", "Підключіть плати по USB (ESP32: драйвер CH340/CP2102/CH9102; C3/XIAO: вбудований USB)...";
    NoFreePorts => "No free COM ports found. Connect the board over USB and try again.", "Вільних COM-портів не знайдено. Підключіть плату по USB і спробуйте знову.";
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
    CliNoPorts => "[ERROR] No COM ports found. Connect the board over USB.", "[ERROR] COM-порти не знайдено. Підключіть плату по USB.";
    CliNoUsb => "[ERROR] No USB boards found (CH340/CP2102/CH9102 adapter or built-in ESP32-C3/C6 USB).", "[ERROR] USB-плати не знайдено (адаптер CH340/CP2102/CH9102 або вбудований USB ESP32-C3/C6).";
    CliFound => "[INFO] USB boards found: {count} ({ports})", "[INFO] Знайдено USB-плат: {count} ({ports})";
    CliSelected => "[INFO] Selected port: {port} ({desc})", "[INFO] Вибрано порт: {port} ({desc})";
    CliSummary => "=== Summary (v{ver}, {src}) ===", "=== Підсумок (v{ver}, {src}) ===";
    CliOkResponded => "[OK] {port}: board answered fw={fw} id={sensor_id}", "[OK] {port}: плата відповіла fw={fw} id={sensor_id}";
    CliOkFlashed => "[OK] {port}: flashed (a new board opens the Light-Sensor-Setup Wi-Fi)", "[OK] {port}: прошито (нова плата відкриє Wi-Fi Light-Sensor-Setup)";
}

pub fn tr(lang: Lang, key: Key) -> String {
    key.text(lang).to_string()
}

pub fn trf(lang: Lang, key: Key, args: &[(&str, &str)]) -> String {
    let mut rest = key.text(lang);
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
    ("Prepare the cable and the computer", "Use a USB cable that carries data (not charge-only). If the board does not show up as a COM port: ESP32 needs the CH340 or CP210x driver; C3 Super Mini and XIAO use built-in USB and need no extra driver on Windows 10/11, but if no port appears, unplug USB, hold BOOT and plug USB back in. Close the serial monitor, Arduino IDE and other programs that hold the COM port."),
    ("Choose the board", "Pick the board type in the list (--board in the command line): {boards}. The chip is checked before anything is written; a wrong chip is rejected. XIAO ESP32-C6 and ESP32-C6 DevKitC-1 have the same chip, so the check cannot tell them apart: pick the board carefully."),
    ("Choose the flashing mode", "A new or unknown board: use \"Clean flash\", the flash will be erased. A board already working on your network: choose \"Keep Wi-Fi and Telegram settings\" so Wi-Fi and the sensor's personal key stay."),
    ("Connect the board and press Flash", "The board appears in the port list. Press \"Flash all USB boards\" or tick one and press \"Flash selected\". If it is stuck at Connecting: ESP32 - hold the BOOT button and release it once writing starts; C3 Super Mini and XIAO - unplug USB, hold BOOT, plug USB back in, release BOOT and press Flash again."),
    ("Wait until it finishes", "Do not unplug the cable until the status shows done and the firmware version appears in the log. It usually takes less than a minute."),
    ("First run: board Wi-Fi", "A clean flash erases the Wi-Fi settings, so the board goes through Wi-Fi setup again. A new board opens the Light-Sensor-Setup access point. Connect to it from a phone (the password is unique per board and is printed to the serial console as [PORTAL] Wi-Fi ... password), choose your home Wi-Fi, enter its password and a location name (for example, a street). Leave the token fields empty: an empty field means \"keep\", a \"-\" clears the value."),
    ("Connecting to the bot", "The sensor requests a connection to the shared bot by itself. The admin receives \"New sensor requests connection\" and has to press \"Approve\"."),
    ("If the sensor does not come online", "After a clean flash the sensor has a new personal key. If the bot does not accept it, open Admin, Sensors in the bot and press the 🔑 button next to that sensor (reset personal key), then reboot the board."),
    ("Check that it works", "In the bot: Admin, Sensors. The sensor must be online. No-solder check: short the optocoupler pin and GND (ESP32: D13, C3 Super Mini: GPIO10, XIAO: D5); the bot shows \"power on\"."),
    ("Over-the-air updates from now on", "New versions install themselves (OTA), the firmware is signed. A cable is needed only if auto-update fails or the board was reset."),
];

const GUIDE_UK: &[(&str, &str)] = &[
    ("Підготуйте кабель і комп'ютер", "Потрібен USB-кабель, який передає дані (не лише заряджання). Якщо плата не видна як COM-порт: для ESP32 потрібен драйвер CH340 або CP210x; C3 Super Mini і XIAO мають вбудований USB і в Windows 10/11 окремого драйвера не потребують, але якщо порт не з'явився, від'єднайте USB, затисніть BOOT і знову підключіть USB. Закрийте монітор порту, Arduino IDE та інші програми, які тримають COM-порт."),
    ("Виберіть плату", "Виберіть тип плати у списку (--board у командному рядку): {boards}. Чип перевіряється ще до запису; чужий чип відхиляється. У XIAO ESP32-C6 і ESP32-C6 DevKitC-1 однаковий чип, тому перевірка їх не розрізнить: вибирайте плату уважно."),
    ("Виберіть режим прошивки", "Нова або «чужа» плата: виберіть «Чиста прошивка», пам'ять буде очищено. Плата вже працює в мережі: виберіть «Зберегти налаштування Wi-Fi і Telegram», тоді Wi-Fi і особистий ключ датчика залишаться."),
    ("Підключіть плату і натисніть «Прошити»", "Плата з'явиться у списку портів. Натисніть «Прошити всі USB-плати» або позначте потрібну і натисніть «Прошити вибрані». Якщо зависло на Connecting: ESP32 - затисніть кнопку BOOT і відпустіть після початку запису; C3 Super Mini і XIAO - від'єднайте USB, затисніть BOOT, знову підключіть USB, відпустіть BOOT і ще раз натисніть «Прошити»."),
    ("Дочекайтеся завершення", "Не від'єднуйте кабель, поки статус не стане «готово» і в журналі не з'явиться версія прошивки. Зазвичай це менше хвилини."),
    ("Перший запуск: Wi-Fi плати", "Чиста прошивка стирає налаштування Wi-Fi, тому плата знову проходить налаштування Wi-Fi. Нова плата відкриє точку доступу Light-Sensor-Setup. Підключіться до неї з телефона (пароль унікальний для кожної плати й виводиться в серійну консоль як [PORTAL] Wi-Fi ... password), виберіть домашній Wi-Fi, введіть пароль і назву точки (наприклад, вулицю). Поля токенів залиште порожніми: порожнє поле означає «не змінювати», символ «-» видаляє значення."),
    ("Підключення до бота", "Датчик сам запросить підключення до спільного бота. Адміністратор отримає повідомлення «Новий датчик просить підключення» і має натиснути «Схвалити»."),
    ("Якщо датчик не з'явився онлайн", "Після чистої прошивки у датчика новий особистий ключ. Якщо бот його не приймає, у боті відкрийте Адмінка, Датчики і натисніть кнопку 🔑 біля цього датчика (скидання особистого ключа), потім перезавантажте плату."),
    ("Перевірте роботу", "У боті: Адмінка, Датчики. Датчик має бути онлайн. Перевірка без паяння: замкніть пін оптопари і GND (ESP32: D13, C3 Super Mini: GPIO10, XIAO: D5), у боті з'явиться «світло є»."),
    ("Далі оновлення по повітрю", "Нові версії встановлюються самі (OTA), прошивка підписана. Кабель потрібен лише якщо автооновлення не проходить або плату скинуто."),
];

pub fn guide_steps(lang: Lang) -> &'static [(&'static str, &'static str)] {
    match lang {
        Lang::En => GUIDE_EN,
        Lang::Uk => GUIDE_UK,
    }
}

pub fn guide_text(lang: Lang) -> String {
    let boards = Board::ALL
        .map(|b| format!("{} ({})", b.label(), b.key()))
        .join(", ");
    guide_steps(lang)
        .iter()
        .enumerate()
        .map(|(i, (title, body))| {
            format!("{}. {title}\n   {body}", i + 1).replace("{boards}", &boards)
        })
        .collect::<Vec<_>>()
        .join("\n")
}
