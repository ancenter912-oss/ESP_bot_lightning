#[cfg(feature = "app")]
fn main() -> std::process::ExitCode {
    esp32_flasher::cli::run(std::env::args().skip(1).collect())
}

#[cfg(not(feature = "app"))]
fn main() {
    eprintln!("built without the \"app\" feature");
}
