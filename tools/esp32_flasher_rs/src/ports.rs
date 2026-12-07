pub const KNOWN_USB_VIDS: [u16; 5] = [0x1A86, 0x10C4, 0x0403, 0x067B, 0x303A];
pub const USB_UART_HINTS: [&str; 12] = [
    "ch340",
    "ch341",
    "ch9102",
    "cp210",
    "esp32",
    "ftdi",
    "usb-serial",
    "usb serial",
    "silicon labs",
    "wch",
    "uart",
    "prolific",
];

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PortEntry {
    pub name: String,
    pub description: String,
    pub score: i32,
}

pub fn score_port(name: &str, description: &str, hwid: &str, vid: Option<u16>) -> i32 {
    let text = format!("{name} {description} {hwid}").to_lowercase();
    let mut score = 0;
    if vid.is_some_and(|v| KNOWN_USB_VIDS.contains(&v)) {
        score += 50;
    }
    if USB_UART_HINTS.iter().any(|hint| text.contains(hint)) {
        score += 30;
    }
    if text.contains("bluetooth") || text.contains("bthenum") {
        score -= 40;
    }
    if text.contains("usb") {
        score += 10;
    }
    score
}

pub fn sort_ports(ports: &mut [PortEntry]) {
    ports.sort_by(|a, b| b.score.cmp(&a.score).then_with(|| a.name.cmp(&b.name)));
}

#[cfg(feature = "app")]
pub fn list_ports() -> Vec<PortEntry> {
    use serialport::SerialPortType;

    let mut found: Vec<PortEntry> = serialport::available_ports()
        .unwrap_or_default()
        .into_iter()
        .map(|port| {
            let (description, hwid, vid) = match port.port_type {
                SerialPortType::UsbPort(usb) => (
                    usb.product.or(usb.manufacturer).unwrap_or_default(),
                    format!("USB VID:PID={:04X}:{:04X}", usb.vid, usb.pid),
                    Some(usb.vid),
                ),
                SerialPortType::BluetoothPort => {
                    ("Bluetooth".to_string(), "BTHENUM".to_string(), None)
                }
                _ => (String::new(), String::new(), None),
            };
            let score = score_port(&port.port_name, &description, &hwid, vid);
            PortEntry {
                name: port.port_name,
                description: if description.is_empty() {
                    hwid
                } else {
                    description
                },
                score,
            }
        })
        .collect();
    sort_ports(&mut found);
    found
}
