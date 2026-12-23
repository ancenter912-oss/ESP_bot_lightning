#pragma once

#include <Arduino.h>
#include <WiFi.h>

// Per-board pins and tunables. Pin facts and sources: esp32cx/docs/board_facts.md.
// BOARD_ID is a string literal: it selects the OTA folder in secrets.h and goes to the server as "board".

static const int8_t PIN_NONE = -1;

#if defined(CONFIG_IDF_TARGET_ESP32C3)
// ============================================================================
// Tenstar ROBOT ESP32-C3 Super Mini (FQBN esp32:esp32:esp32c3:CDCOnBoot=cdc)
// Strapping GPIO2/8/9 are not used for inputs or UART. GPIO12-17 are flash, GPIO18/19 are USB.
// Mains presence and electrical telemetry both come from PZEM-004T v3 on GPIO20/21 (silkscreen RX/TX,
// UART0 default pads). Serial is USB CDC, but the IDF console and panic output still use UART0
// (CONFIG_ESP_CONSOLE_UART_NUM=0, TX GPIO21): PZEM must use HardwareSerial(1) remapped to these pins,
// never Serial0. ROM boot log and panic text reach PZEM RX at 115200; PZEM drops them as bad frames.
// ============================================================================
#define BOARD_ID "esp32c3"
static const char* BOARD_NAME = "ESP32-C3 Super Mini";

static const uint8_t PIN_PZEM_RX = 20;            // board RX <- PZEM TX (direct at 3.3V; PZEM 5V pad fed from 3V3)
static const uint8_t PIN_PZEM_TX = 21;            // board TX -> PZEM RX (direct at 3.3V)
static const int8_t PIN_RESET_CFG = 7;            // optional external button to GND; PIN_NONE = BOOT button only
static const uint8_t PIN_BOOT_BTN = 9;
static const int8_t PIN_SUPPLY_SENSE = 3;         // supercapacitor mode: charger 5 V through 10k/15k, HIGH = power; GPIO0-5 wake deep sleep

static const uint8_t PIN_LED = 8;                 // plain blue LED; LED_BUILTIN of the generic esp32c3 is an RGB pin
static const bool LED_ACTIVE_LOW = true;          // polarity not confirmed on hardware

static const bool WIFI_TX_POWER_LIMIT = true;
static const wifi_power_t WIFI_TX_POWER = WIFI_POWER_8_5dBm;

static const bool WIFI_EXTERNAL_ANTENNA = false;  // no antenna switch on this board

#elif defined(ARDUINO_XIAO_ESP32C6)
// ============================================================================
// Seeed XIAO ESP32-C6 (FQBN esp32:esp32:XIAO_ESP32C6:CDCOnBoot=cdc)
// D-pins: D0..D10 = GPIO0, 1, 2, 21, 22, 23, 16, 17, 19, 20, 18. No strapping pin is on the header.
// Mains presence and electrical telemetry both come from PZEM-004T v3 on D7/D6 = GPIO17/16 (UART0 default pads):
// use HardwareSerial(1) remapped to them, never Serial0.
// The core initVariant() powers the RF switch (GPIO3 LOW) and selects the ceramic antenna (GPIO14 LOW) before setup().
// ============================================================================
#define BOARD_ID "esp32c6xiao"
static const char* BOARD_NAME = "XIAO ESP32-C6";

static const uint8_t PIN_PZEM_RX = 17;            // D7, board RX <- PZEM TX (direct at 3.3V; PZEM 5V pad fed from 3V3)
static const uint8_t PIN_PZEM_TX = 16;            // D6, board TX -> PZEM RX (direct at 3.3V)
static const int8_t PIN_RESET_CFG = 22;           // D4, optional external button to GND; PIN_NONE = BOOT button only
static const uint8_t PIN_BOOT_BTN = 9;
static const int8_t PIN_SUPPLY_SENSE = PIN_NONE;  // no supercapacitor mode on this board

static const uint8_t PIN_LED = 15;                // user LED
static const bool LED_ACTIVE_LOW = true;          // polarity not confirmed on hardware

static const bool WIFI_TX_POWER_LIMIT = false;
static const wifi_power_t WIFI_TX_POWER = WIFI_POWER_19_5dBm;

static const bool WIFI_EXTERNAL_ANTENNA = false;  // true = U.FL connector (GPIO14 HIGH), false = ceramic antenna

#else
#error "Unsupported board: build for esp32:esp32:esp32c3 (C3 Super Mini) or esp32:esp32:XIAO_ESP32C6"
#endif

#define BOARD_TAG "LSBOARD=" BOARD_ID ";"
__attribute__((used)) static const char g_boardTag[] = BOARD_TAG;
static constexpr size_t BOARD_TAG_LEN = sizeof(BOARD_TAG) - 1;
