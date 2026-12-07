pub mod config;
pub mod crypto;
pub mod flasher;
pub mod github;
pub mod i18n;
pub mod ports;
pub mod serial_proto;

#[cfg(feature = "app")]
pub mod cli;
#[cfg(feature = "app")]
pub mod gui;
