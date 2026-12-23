#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <Update.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <WiFiManager.h>
#include <PZEM004Tv30.h>
#include <esp_system.h>
#include <esp_sleep.h>
#include <esp_ota_ops.h>
#include <Preferences.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <rom/rtc.h>
#if __has_include(<esp_mac.h>)
#include <esp_mac.h>
#endif

#include "board_pins.h"
#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Missing secrets.h! Copy secrets.h.example to secrets.h and set VILLAGE_TOKEN and OTA URLs."
#endif
#include "tls_roots.h"
#include "ota_pubkey.h"

// ============================================================================
// Firmware & Backend Constants (updated via OTA, hidden from end-user UI)
// ============================================================================
static const char* FW_VERSION = "3.1.0";
static const char* DEFAULT_SERVER = "https://svitlo.lightbot.dev";  // replaced per board over serial
static const char* SENSOR_SOURCE = "ESP32-PZEM";
static const char* SENSOR_SOURCE_CAP = "ESP32-Cap";  // no PZEM, supercapacitor backup: reports the loss of its 5 V supply

// ============================================================================
// Polarity (pins per board in board_pins.h)
// ============================================================================
static const uint8_t RESET_ACTIVE_LEVEL = LOW;

static const char* TIME_ZONE = "EET-2EEST,M3.5.0/3,M10.5.0/4";
static const uint16_t DEFAULT_TG_LIVE_SEC = 20;
static const uint16_t TG_LIVE_MIN_SEC = 10;
static const uint16_t TG_LIVE_MAX_SEC = 3600;
static const uint32_t TG_LIVE_RETRY_MS = 60000;
static const uint16_t DEFAULT_VOLTS_LOW = 190;
static const uint16_t DEFAULT_VOLTS_HIGH = 250;
static const float VOLTS_ALARM_HYSTERESIS = 5.0f;
static const uint32_t VOLTS_ALARM_CONFIRM_MS = 10000;
static const uint32_t TELEMETRY_SAMPLE_MS = 1000;
static const uint8_t TELEMETRY_CAPACITY = 120;
static const uint16_t TELEMETRY_DEFAULT_SEC = 30;
static const uint16_t TELEMETRY_MIN_SEC = 5;
static const uint16_t TELEMETRY_MAX_SEC = 300;
static const uint32_t TELEMETRY_UNCLAIMED_RETRY_MS = 60000;
static const uint32_t TELEMETRY_DENIED_RETRY_MS = 600000UL;
static const float TELEMETRY_MAX_VOLTS = 400.0f;            // server TelemetrySample.v limit

// PZEM-004T v3 (library PZEM004Tv30 1.2.1). Mains presence and voltage/current telemetry both come
// from PZEM: when 220 V is lost, the meter loses supply and stops answering (100 ms library READ_TIMEOUT).
static const uint32_t PZEM_POLL_MS = 1000;                 // read interval while the meter answers
static const uint32_t PZEM_SILENT_POLL_MS = 2000;          // read interval while silent (mains off -> fast recovery)
static const uint8_t PZEM_SILENT_FAILS = 3;                // failed reads in a row -> pzem_ok=false, confirms silence
static const float PZEM_MAINS_ON_VOLTS = 80.0f;            // minimum PZEM voltage treated as mains ON
static const float PZEM_MAX_AMPS = 100.0f;                 // 100 A version range
static const float PZEM_MAX_WATTS = 23000.0f;              // 230 V x 100 A
static const float PZEM_MAX_KWH = 999999.0f;               // below 1e7 so JSON never uses exponent form
static const float PZEM_MAX_HZ = 99.9f;
static const float PZEM_MAX_PF = 1.0f;
static_assert(PZEM_POLL_MS > 250, "PZEM library serves a 200 ms cached frame; faster polls read stale data");

// ============================================================================
// Timing, Watchdog & Diagnostics Constants
// ============================================================================
static const uint32_t DEBOUNCE_MS = 3000;                  // 3 sec confirmation for 220V_ON
static const uint32_t OFF_DEBOUNCE_MS = 10000;             // 10 sec of PZEM silence / low V before 220V_OFF
static const uint32_t CAP_OFF_DEBOUNCE_MS = 400;           // supercapacitor mode: the charge lasts seconds, so report at once
static const uint32_t CAP_HEARTBEAT_MS = 15000;            // half of the server's 30 sec stale limit
static const uint32_t CAP_OFF_INTERVAL_MS = 2000;          // repeat "power lost" while on the charge left
static const uint32_t CAP_OFF_RETRY_MS = 500;
static const uint32_t CAP_OFF_HTTP_TIMEOUT_MS = 3000;
static const uint32_t CAP_TLS_TIMEOUT_SEC = 20;
static const uint32_t CAP_OFF_TLS_TIMEOUT_SEC = 5;
static const uint32_t CAP_BACKUP_MS = 30000;               // keep trying this long, then sleep until 5 V is back
static const uint8_t CAP_OFF_ENOUGH = 3;                   // delivered reports after which the rest of the charge is saved
static const uint32_t CAP_SENSE_HOLD_MS = 60;              // one HIGH this recent means 5 V is there
static const uint32_t GLITCH_LOG_MIN_MS = 1000;            // log unconfirmed dropouts at least this long
static const uint32_t RESET_HOLD_MS = 5000;                // 5 sec hold to open config portal
static const uint32_t PORTAL_TIMEOUT_SEC = 300;            // 5 min portal timeout
static const uint32_t SETUP_WINDOW_MS = 600000UL;          // 10 min setup window (first power-up, bot request, offline fallback)
static const uint8_t SETUP_FALLBACK_OFFLINE_RESTARTS = 3;  // consecutive offline watchdog restarts (~5 min each) before a paired board opens the window
static const uint32_t OFFLINE_RESTART_MAGIC = 0x0FF11E5A;  // validates the RTC counter after a cold power-up
static const uint32_t FACTORY_HOLD_MS = 15000;             // 15 sec hold and release -> factory reset
static const uint32_t STUCK_HOLD_MS = 30000;               // longer than this is a stuck contact, not a person
static const uint32_t SERIAL_PROVISION_MS = 3000;          // window for the flasher to send SERVER/VILLAGE/CHANNEL

static const uint8_t AUTH_FAIL_REPAIR_COUNT = 5;
static const uint32_t HEARTBEAT_MS = 90000;                // 90 sec village heartbeat (6x margin under 600s)
static const uint32_t PAIRING_POLL_MS = 15000;              // 15 sec between pairing requests while waiting for admin approval
static const uint32_t RETRY_SEND_MS = 15000;               // 15 sec retry on network error
static const uint32_t OFF_BURST_INTERVAL_MS = 10000;       // after 220V_OFF: repeat report every 10 sec...
static const uint32_t OFF_BURST_DURATION_MS = 60000;       // ...for 60 sec, so the bot gets consecutive OFF reports fast
static const time_t TLS_MIN_VALID_EPOCH = 1750000000;      // anything earlier means the clock is not set
static const uint32_t TLS_TIME_WAIT_MS = 8000;             // wait for NTP before a certificate check
static const char* NTP_SERVER_PRIMARY = "pool.ntp.org";
static const char* NTP_SERVER_SECONDARY = "time.google.com";
static const char* TIME_FALLBACK_URL = "http://connectivitycheck.gstatic.com/generate_204";  // when NTP is blocked
static const uint32_t HTTP_TIMEOUT_MS = 10000;             // 10 sec HTTP timeout
static const size_t METER_PAYLOAD_BYTES = 640;             // worst case ~508 B (label fully escaped)
static const size_t STATUS_SUMMARY_BYTES = 1280;           // /status text; worst case ~1240 B with all counters at max

static const uint32_t MIN_FREE_HEAP_BYTES = 32000;         // Software WDT heap floor
static const uint32_t MIN_OTA_FREE_HEAP_BYTES = 60000;     // Minimum heap before starting OTA TLS
static const uint32_t VILLAGE_STALE_RESTART_MS = 600000UL; // 10 min without village OK while WiFi up
static const uint32_t WIFI_DISCONNECT_RESTART_MS = 300000UL; // 5 min without WiFi -> restart

static const uint32_t OTA_INITIAL_DELAY_MS = 60000;        // 60 sec after boot
static const uint32_t OTA_INTERVAL_MS = 21600000UL;        // 6 hours
static const uint32_t OTA_FORCE_COOLDOWN_MS = 300000UL;    // 5 min cooldown for server-triggered OTA
static const uint32_t OTA_VERIFY_DELAY_MS = 5000;          // first self-check of a freshly updated image
static const uint32_t OTA_VERIFY_RETRY_MS = 60000;         // repeat until the update server answers
static const uint32_t OTA_CONFIRM_DEADLINE_MS = 900000UL;  // 15 min without a working OTA path -> roll back
static const uint8_t OTA_MAX_ATTEMPTS = 3;                 // give up on a version that keeps rolling back

static const char* CONFIG_PATH = "/config.json";
static const char* DIAG_LOG_PATH = "/diag.log";
static const char* DIAG_PREV_PATH = "/diag.prev.log";
static const char* LOG_CURSOR_PATH = "/diag.cursor";
static const uint32_t LOG_UPLOAD_INTERVAL_MS = 300000UL;   // 5 min between uploads of new lines
static const uint32_t LOG_UPLOAD_BACKLOG_MS = 20000UL;     // 20 sec between chunks while catching up
static const uint32_t LOG_UPLOAD_TIMEOUT_MS = 5000;        // shorter than heartbeat timeout: logs are optional
static const size_t LOG_UPLOAD_CHUNK_BYTES = 1536;
static const size_t DIAG_LOG_MAX_BYTES = 32768;            // 32 KB x 2 rotating files in LittleFS
static const char* AP_NAME = "Light-Sensor-Setup";
static const uint8_t LABEL_MIN_LEN = 3;                     // shortest accepted street name (bytes)
static const uint8_t LABEL_MAX_STRIP_TOKENS = 4;           // trailing house/flat tokens removed from the street

// ============================================================================
// Dark Mobile Captive Portal CSS (Russian UI)
// ============================================================================
static const char CUSTOM_CSS[] PROGMEM = R"rawliteral(
<style>
  :root {
    --bg: #0f172a;
    --card: #1e293b;
    --input: #0b1220;
    --border: #334155;
    --text: #f1f5f9;
    --muted: #94a3b8;
    --accent: #f59e0b;
    --accent-hover: #d97706;
    --ok: #22c55e;
  }
  * { box-sizing: border-box; }
  body {
    background: var(--bg);
    color: var(--text);
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    margin: 0;
    padding: 16px;
  }
  .wrap {
    max-width: 420px;
    margin: 0 auto;
    background: var(--card);
    border: 1px solid var(--border);
    border-radius: 16px;
    padding: 20px;
    box-shadow: 0 12px 32px rgba(0, 0, 0, 0.45);
  }
  h1, h2, h3 {
    color: var(--accent);
    text-align: center;
    margin-top: 0;
  }
  .sec-title {
    margin: 18px 0 8px 0;
    padding-top: 12px;
    border-top: 1px solid var(--border);
    color: var(--accent);
    font-size: 14px;
    font-weight: 700;
    letter-spacing: 0.2px;
  }
  .hint {
    color: var(--muted);
    font-size: 12px;
    margin: 2px 0 10px 0;
    line-height: 1.4;
  }
  label {
    display: block;
    color: var(--muted);
    font-size: 13px;
    margin: 10px 0 4px 0;
  }
  input, select {
    width: 100%;
    padding: 12px;
    border-radius: 10px;
    border: 1px solid var(--border);
    background: var(--input);
    color: var(--text);
    font-size: 15px;
  }
  input:focus {
    outline: none;
    border-color: var(--accent);
  }
  button {
    width: 100%;
    padding: 13px;
    margin-top: 12px;
    border: none;
    border-radius: 10px;
    background: var(--accent);
    color: #0f172a;
    font-weight: 700;
    font-size: 15px;
    cursor: pointer;
  }
  button:hover { background: var(--accent-hover); }
  a { color: var(--accent); text-decoration: none; }
  div.msg {
    background: #172554;
    border: 1px solid #1d4ed8;
    border-radius: 10px;
    padding: 10px;
    color: #dbeafe;
  }
</style>
)rawliteral";

// ============================================================================
// Persistent User Config (LittleFS /config.json — survives OTA)
// ============================================================================
struct UserConfig {
  char sensor_label[64] = "";
  char tg_bot_token[80] = "";
  char tg_chat_id[32] = "";
  char village_token[96] = "";
  char sensor_secret[40] = "";
  char server[96] = "";           // empty = DEFAULT_SERVER
  char village[48] = "";
  char portal_password[64] = "";  // per-board, generated on first use; the bot may replace it
  char household_code[16] = "";   // cabinet code typed in the setup portal; sent until the server answers
  bool beta = false;              // beta OTA channel
  bool cap = false;               // no PZEM: a board on a supercapacitor that watches its own 5 V supply
  uint16_t tg_live_sec = DEFAULT_TG_LIVE_SEC;
  int32_t tg_live_msg_id = 0;
  uint16_t volts_low = DEFAULT_VOLTS_LOW;
  uint16_t volts_high = DEFAULT_VOLTS_HIGH;
};

UserConfig g_cfg;
char g_sensorId[16] = "";
char g_villageUrl[128] = "";
char g_villageLogUrl[128] = "";
char g_villagePairUrl[128] = "";
char g_villageClaimUrl[128] = "";
char g_villageTelemetryUrl[128] = "";
bool g_portalPwAck = false;  // tell the server the password it pushed was received
char g_otaVersionUrl[160] = "";
char g_otaBinUrl[160] = "";
uint8_t g_resetStage = 0;
bool g_shouldSaveConfig = false;
bool g_fsMounted = false;
bool g_provisioned = false;
bool g_setupWindowRequested = false;
bool g_serialPortalRequested = false;
RTC_NOINIT_ATTR uint32_t g_offlineRestartMagic;
RTC_NOINIT_ATTR uint32_t g_offlineRestartCount;

// Single reusable TLS client & lightweight diagnostic HTTP server
WiFiClientSecure g_tlsClient;
WebServer g_diagServer(80);
bool g_diagServerRunning = false;

// ============================================================================
// Runtime & Diagnostics State
// ============================================================================
bool g_mainsState = false;
bool g_candidateState = false;
uint32_t g_candidateSinceMs = 0;
bool g_capPowerSeen = false;         // supercapacitor mode: 5 V was seen since boot, so the reading can be trusted
uint32_t g_capHighMs = 0;            // millis() of the latest HIGH on the sense pin
uint8_t g_capOffDelivered = 0;       // "power lost" reports the server accepted in this outage
uint32_t g_mainsOffSinceMs = 0;      // millis() when 220V_OFF was confirmed (0 = mains ON)
uint32_t g_mainsGlitchCount = 0;     // dropouts that recovered before OFF_DEBOUNCE_MS
uint32_t g_lastGlitchMs = 0;         // duration of the latest such dropout

bool g_villagePendingSend = true;
bool g_villageLastFailed = false;
uint32_t g_lastVillageAttemptMs = 0;
uint32_t g_lastVillageSuccessMs = 0;
uint32_t g_wifiDisconnectedSinceMs = 0;

// LED patterns of the supercapacitor mode; the timer draws them, LED_STEADY leaves the pin alone
enum : uint8_t { LED_STEADY, LED_NO_WIFI, LED_NO_SERVER };
volatile uint8_t g_ledPattern = LED_STEADY;
esp_timer_handle_t g_ledTimer = nullptr;

uint32_t g_bootMs = 0;
bool g_otaInitialDone = false;
uint32_t g_lastOtaCheckMs = 0;
uint16_t g_bootTag = 0;
bool g_logUploadAllowed = false;
bool g_logUploadFailing = false;
bool g_logCursorInPrev = true;
uint32_t g_logCursorPos = 0;
uint32_t g_lastLogUploadMs = 0;
uint32_t g_logUploadWaitMs = LOG_UPLOAD_BACKLOG_MS;
bool g_otaForceRequested = false;
uint32_t g_lastForcedOtaAttemptMs = 0;

bool g_resetHolding = false;
uint32_t g_resetHoldStartMs = 0;

// Telemetry counters & last error details
char g_bootResetReason[40] = "";
char g_bootResetInfo[128] = "";
int g_lastVillageHttpCode = 0;
char g_lastVillageSslErr[64] = "";
uint32_t g_villageOkCount = 0;
uint32_t g_villageFailCount = 0;
uint8_t g_authFailCount = 0;
bool g_needRepair = false;

int g_lastTgHttpCode = 0;
char g_lastTgSslErr[64] = "";
uint32_t g_tgOkCount = 0;
uint32_t g_tgFailCount = 0;

uint32_t g_minFreeHeapSeen = 0xFFFFFFFFUL;
uint32_t g_minMaxBlockSeen = 0xFFFFFFFFUL;
uint8_t g_maxFragSeen = 0;

volatile bool g_wifiDiscPending = false;
volatile uint8_t g_lastWifiDiscReason = 0;
volatile uint32_t g_wifiDiscCount = 0;
volatile bool g_wifiGotIpPending = false;

bool g_tgLiveForce = false;
bool g_tgLiveFailing = false;
uint32_t g_tgLiveLastMs = 0;
int8_t g_voltsZone = 0;
int8_t g_voltsPendingZone = 0;
uint32_t g_voltsPendingSinceMs = 0;

// PZEM-004T v3 on Serial1 = HardwareSerial(1), remapped to PIN_PZEM_RX/TX in setup(). UART0 stays with the IDF console.
struct PzemReading {
  float v;   // V
  float i;   // A
  float p;   // W
  float e;   // kWh
  float f;   // Hz
  float pf;  // power factor
};
PZEM004Tv30* g_pzem = nullptr;
PzemReading g_pzemLast = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
uint32_t g_pzemLastOkMs = 0;   // 0 = no valid reply yet
uint32_t g_pzemLastPollMs = 0;
uint32_t g_pzemReadSeq = 0;    // increments on every valid reply
uint32_t g_pzemOkCount = 0;
uint32_t g_pzemFailCount = 0;
uint8_t g_pzemFailStreak = 0;  // failed reads since the last valid reply
bool g_pzemLastReadOk = false; // result of the latest pollPzem() call
bool g_pzemLoggedOk = false;

// The mains is the PZEM's own supply: silence or voltage below PZEM_MAINS_ON_VOLTS means mains OFF.
// Counted in failed reads, not elapsed time, so a long blocking TLS call in loop() is not taken for silence.
bool pzemOk() {
  return g_pzemLastOkMs != 0 && g_pzemFailStreak < PZEM_SILENT_FAILS;
}

bool pzemMainsRaw() {
  return g_pzemLastReadOk && g_pzemLast.v >= PZEM_MAINS_ON_VOLTS;
}

// Mains voltage from the meter; 0 = no reading (meter silent or not attached).
float mainsVolts() {
  return pzemOk() ? g_pzemLast.v : 0.0f;
}

bool readCapSupply() {
  uint32_t now = millis();
  if (digitalRead(PIN_SUPPLY_SENSE) == HIGH) {
    g_capPowerSeen = true;
    g_capHighMs = now;
    return true;
  }
  return g_capPowerSeen && (uint32_t)(now - g_capHighMs) < CAP_SENSE_HOLD_MS;
}

// Running on the charge left: every second counts, only "power lost" may be sent.
bool onBackupCharge() {
  return g_cfg.cap && g_capPowerSeen && (!g_mainsState || !g_candidateState);
}

// A supercapacitor board that has not seen 5 V since boot is either not wired or powered over USB:
// it stays silent rather than report a state it does not know.
bool mainsKnown() {
  return !g_cfg.cap || g_capPowerSeen;
}

uint32_t villageHeartbeatMs() {
  if (onBackupCharge()) return CAP_OFF_INTERVAL_MS;
  return g_cfg.cap ? CAP_HEARTBEAT_MS : HEARTBEAT_MS;
}

struct TelemetrySample {
  uint32_t t;
  float v;
  float i;
  float p;
  float e;
  float f;
  float pf;
};
TelemetrySample g_telemetry[TELEMETRY_CAPACITY];
uint32_t g_telemetryPzemSeq = 0;
uint8_t g_telemetryCount = 0;
uint32_t g_telemetryLastSampleMs = 0;
uint32_t g_telemetryLastSendMs = 0;
uint32_t g_telemetryWaitMs = TELEMETRY_DEFAULT_SEC * 1000UL;
uint32_t g_telemetryOkCount = 0;
int g_telemetryHttpCode = 0;

// ============================================================================
// Helpers & Persistent Diagnostic Logger (LittleFS rotating /diag.log)
// ============================================================================
void writeLed(bool on) {
  digitalWrite(PIN_LED, (on != LED_ACTIVE_LOW) ? HIGH : LOW);
}

void setLed(bool on) {
  g_ledPattern = LED_STEADY;
  writeLed(on);
}

// Runs from a timer, so the pattern keeps its rhythm while a send blocks loop().
void onLedTimer(void*) {
  static uint8_t lastPattern = LED_STEADY;
  static uint8_t tick = 0;
  const uint8_t pattern = g_ledPattern;
  if (pattern != lastPattern) {
    lastPattern = pattern;
    tick = 0;
  }
  if (pattern == LED_STEADY) return;
  if (pattern == LED_NO_WIFI) {
    writeLed(tick < 10);
  } else {
    writeLed(tick == 0 || tick == 3);
  }
  tick = (tick + 1) % 20;  // both patterns repeat every 2 s
}

void startLedTimer() {
  esp_timer_create_args_t args = {};
  args.callback = onLedTimer;
  args.name = "led";
  if (esp_timer_create(&args, &g_ledTimer) == ESP_OK) esp_timer_start_periodic(g_ledTimer, 100000ULL);
}

// PZEM mode: on = mains present. Supercapacitor mode: on = the server takes the reports,
// slow blinking = no Wi-Fi, double flashes = Wi-Fi without the server, off = no 5 V.
void showStatusLed() {
  if (!g_cfg.cap || !g_mainsState || onBackupCharge()) {
    setLed(g_mainsState && !onBackupCharge());
  } else if (WiFi.status() != WL_CONNECTED) {
    g_ledPattern = LED_NO_WIFI;
  } else if (!isVillageConfigured() || g_needRepair || g_villageOkCount == 0 || g_villageLastFailed) {
    g_ledPattern = LED_NO_SERVER;
  } else {
    setLed(true);
  }
}

void blinkLed(uint8_t count, uint16_t onMs, uint16_t offMs) {
  for (uint8_t i = 0; i < count; i++) {
    setLed(true);
    delay(onMs);
    setLed(false);
    delay(offMs);
    yield();
  }
  showStatusLed();
}

bool isResetCfgPressed() {
  return PIN_RESET_CFG != PIN_NONE && digitalRead(PIN_RESET_CFG) == RESET_ACTIVE_LEVEL;
}

// Only takes effect while Wi-Fi is started, so it is reapplied on every STA/AP start.
void applyWifiTxPower() {
  if (WIFI_TX_POWER_LIMIT) WiFi.setTxPower(WIFI_TX_POWER);
}

uint8_t getHeapFragPercent(uint32_t freeH, uint32_t maxB) {
  return (freeH > 0 && maxB <= freeH)
             ? static_cast<uint8_t>(100UL - (static_cast<uint64_t>(maxB) * 100ULL) / freeH)
             : 0;
}

void updateHeapStats() {
  uint32_t h = ESP.getFreeHeap();
  uint32_t b = ESP.getMaxAllocHeap();
  uint8_t f = getHeapFragPercent(h, b);
  if (h < g_minFreeHeapSeen) g_minFreeHeapSeen = h;
  if (b < g_minMaxBlockSeen) g_minMaxBlockSeen = b;
  if (f > g_maxFragSeen) g_maxFragSeen = f;
}

void saveLogCursor() {
  if (!g_fsMounted) return;
  File f = LittleFS.open(LOG_CURSOR_PATH, "w");
  if (!f) return;
  f.printf("%d %lu", g_logCursorInPrev ? 1 : 0, static_cast<unsigned long>(g_logCursorPos));
  f.close();
}

// Without a saved cursor the whole stored history is sent, oldest file first.
void loadLogCursor() {
  g_logCursorInPrev = true;
  g_logCursorPos = 0;
  if (!g_fsMounted || !LittleFS.exists(LOG_CURSOR_PATH)) return;
  File f = LittleFS.open(LOG_CURSOR_PATH, "r");
  if (!f) return;
  char buf[24];
  size_t n = f.readBytes(buf, sizeof(buf) - 1);
  buf[n] = '\0';
  f.close();
  int inPrev = 1;
  unsigned long pos = 0;
  if (sscanf(buf, "%d %lu", &inPrev, &pos) == 2) {
    g_logCursorInPrev = inPrev != 0;
    g_logCursorPos = pos;
  }
}

void resetLogCursor() {
  g_logCursorInPrev = false;
  g_logCursorPos = 0;
  saveLogCursor();
}

void diagLog(const char* tag, const char* fmt, ...) {
  updateHeapStats();

  char msg[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);

  char line[240];
  uint32_t heapNow = ESP.getFreeHeap();
  uint32_t blockNow = ESP.getMaxAllocHeap();
  uint32_t upSec = millis() / 1000UL;
  snprintf(line, sizeof(line),
           "[%lu][%s] %s #b=%04x | h=%u b=%u f=%u%% rssi=%d\n",
           static_cast<unsigned long>(upSec),
           tag,
           msg,
           static_cast<unsigned int>(g_bootTag),
           static_cast<unsigned int>(heapNow),
           static_cast<unsigned int>(blockNow),
           static_cast<unsigned int>(getHeapFragPercent(heapNow, blockNow)),
           static_cast<int>((WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0));

  Serial.print(line);

  if (!g_fsMounted) return;

  if (LittleFS.exists(DIAG_LOG_PATH)) {
    File check = LittleFS.open(DIAG_LOG_PATH, "r");
    size_t sz = check ? check.size() : 0;
    if (check) check.close();
    if (sz >= DIAG_LOG_MAX_BYTES) {
      if (LittleFS.exists(DIAG_PREV_PATH)) {
        LittleFS.remove(DIAG_PREV_PATH);
      }
      LittleFS.rename(DIAG_LOG_PATH, DIAG_PREV_PATH);
      // The current file became the previous one; an unsent older file is gone.
      if (g_logCursorInPrev) g_logCursorPos = 0;
      g_logCursorInPrev = true;
      saveLogCursor();
    }
  }

  File f = LittleFS.open(DIAG_LOG_PATH, "a");
  if (f) {
    f.print(line);
    f.close();
  }
}

time_t parseHttpDate(const char* text) {
  int day = 0, year = 0, hour = 0, minute = 0, second = 0;
  char monthName[4] = "";
  if (sscanf(text, "%*3s, %d %3s %d %d:%d:%d", &day, monthName, &year, &hour, &minute, &second) != 6) return 0;
  if (year < 2025 || year > 2037 || day < 1 || day > 31 ||
      hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) return 0;
  const char* months = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* found = strstr(months, monthName);
  if (!found || strlen(monthName) != 3 || ((found - months) % 3) != 0) return 0;
  int month = static_cast<int>(found - months) / 3 + 1;
  int y = year - (month <= 2 ? 1 : 0);
  int era = y / 400;
  int yoe = y - era * 400;
  int doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = static_cast<long>(era) * 146097L + doe - 719468L;
  return static_cast<time_t>(days) * 86400 + hour * 3600 + minute * 60 + second;
}

// Without a valid clock mbedTLS cannot check notBefore/notAfter, so TLS is only used once the clock is set.
bool syncClockFromHttp() {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClient plain;
  HTTPClient http;
  http.setTimeout(5000);
  if (!http.begin(plain, TIME_FALLBACK_URL)) return false;
  const char* wanted[] = {"Date"};
  http.collectHeaders(wanted, 1);
  int code = http.GET();
  time_t now = code > 0 ? parseHttpDate(http.header("Date").c_str()) : 0;
  http.end();
  static constexpr time_t TLS_MAX_VALID_EPOCH = 2100000000L;
  if (now < TLS_MIN_VALID_EPOCH || now > TLS_MAX_VALID_EPOCH) return false;
  timeval tv = {now, 0};
  settimeofday(&tv, nullptr);
  diagLog("TIME", "NTP silent -> clock taken from HTTP Date");
  return true;
}

bool waitForClock() {
  static uint32_t lastSyncFailMs = 0;
  if (time(nullptr) >= TLS_MIN_VALID_EPOCH) {
    lastSyncFailMs = 0;
    return true;
  }
  if (lastSyncFailMs != 0 && (uint32_t)(millis() - lastSyncFailMs) < 60000UL) {
    return false;
  }
  uint32_t startMs = millis();
  while (time(nullptr) < TLS_MIN_VALID_EPOCH) {
    if ((uint32_t)(millis() - startMs) >= TLS_TIME_WAIT_MS) {
      if (syncClockFromHttp()) {
        lastSyncFailMs = 0;
        return true;
      }
      uint32_t nowMs = millis();
      lastSyncFailMs = nowMs ? nowMs : 1;
      return false;
    }
    delay(100);
  }
  lastSyncFailMs = 0;
  return true;
}

void prepareTlsClient(const char* rootsPem) {
  g_tlsClient.stop();
  waitForClock();  // if still unset the handshake fails closed on the certificate dates
  g_tlsClient.setCACert(rootsPem);
}

// GitHub stays unpinned on purpose: images are RSA-signed, the requests carry no secrets,
// and this is the way to deliver new roots if a pinned one is replaced.
void prepareOtaTlsClient() {
  g_tlsClient.stop();
  g_tlsClient.setInsecure();
}

void captureTlsError(char* dst, size_t dstSize) {
  if (!dst || dstSize == 0) return;
  dst[0] = '\0';
  int sslCode = g_tlsClient.lastError(dst, dstSize);
  if (sslCode == 0) {
    dst[0] = '\0';
  }
}

void releaseTlsClient() {
  g_tlsClient.stop();
  yield();
}

void escapeHtmlToBuf(const char* src, char* dst, size_t dstSize) {
  if (!dst || dstSize == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }

  size_t out = 0;
  for (size_t i = 0; src[i] != '\0'; i++) {
    const char* rep = nullptr;
    size_t repLen = 1;
    if (src[i] == '&') {
      rep = "&amp;";
      repLen = 5;
    } else if (src[i] == '<') {
      rep = "&lt;";
      repLen = 4;
    } else if (src[i] == '>') {
      rep = "&gt;";
      repLen = 4;
    } else if (src[i] == '"') {
      rep = "&quot;";
      repLen = 6;
    } else if (src[i] == '\'') {
      rep = "&#39;";
      repLen = 5;
    }

    if (out + repLen >= dstSize) {
      break;
    }
    if (rep) {
      memcpy(dst + out, rep, repLen);
      out += repLen;
    } else {
      dst[out++] = src[i];
    }
  }
  dst[out] = '\0';
}

void trimInPlace(char* s) {
  if (!s) return;
  size_t start = 0;
  while (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n') {
    start++;
  }
  size_t len = strlen(s + start);
  if (start > 0) {
    memmove(s, s + start, len + 1);
  }
  while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
    s[--len] = '\0';
  }
}

bool isTelegramConfigured() {
  return strlen(g_cfg.tg_bot_token) >= 20 && strlen(g_cfg.tg_chat_id) >= 3;
}

const char* activeVillageToken() {
  if (strlen(g_cfg.village_token) > 0) {
    return g_cfg.village_token;
  }
  if (g_cfg.server[0] == '\0' &&
      VILLAGE_TOKEN != nullptr &&
      VILLAGE_TOKEN[0] != '\0' &&
      strcmp(VILLAGE_TOKEN, "REPLACE_WITH_SENSOR_PUSH_TOKEN") != 0) {
    return VILLAGE_TOKEN;
  }
  return "";
}

bool isVillageConfigured() {
  return activeVillageToken()[0] != '\0';
}

bool isValidSemver(const char* v) {
  if (!v || v[0] == '\0') return false;
  int parts = 0;
  const char* p = v;
  while (*p != '\0') {
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
      ++digits;
      ++p;
    }
    if (digits == 0 || digits > 4) return false;
    ++parts;
    if (*p == '\0') break;
    if (*p != '.' || parts >= 3) return false;
    ++p;
  }
  return parts == 3;
}

bool isNewerVersion(const char* remote, const char* current) {
  int rMaj = 0, rMin = 0, rPat = 0;
  int cMaj = 0, cMin = 0, cPat = 0;
  if (sscanf(remote, "%d.%d.%d", &rMaj, &rMin, &rPat) < 2) {
    return false;
  }
  if (sscanf(current, "%d.%d.%d", &cMaj, &cMin, &cPat) < 2) {
    return false;
  }
  if (rMaj != cMaj) return rMaj > cMaj;
  if (rMin != cMin) return rMin > cMin;
  return rPat > cPat;
}

const char* activeSensorLabel() {
  return strlen(g_cfg.sensor_label) > 0 ? g_cfg.sensor_label : g_sensorId;
}

const char* resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:   return "Power On";
    case ESP_RST_EXT:       return "External System";
    case ESP_RST_SW:        return "Software Restart";
    case ESP_RST_PANIC:     return "Exception/Panic";
    case ESP_RST_INT_WDT:   return "Interrupt WDT";
    case ESP_RST_TASK_WDT:  return "Task WDT";
    case ESP_RST_WDT:       return "Other WDT";
    case ESP_RST_DEEPSLEEP: return "Deep Sleep";
    case ESP_RST_BROWNOUT:  return "Brownout";
    case ESP_RST_SDIO:      return "SDIO";
    default:                return "Unknown";
  }
}

bool isAbnormalReset() {
  return strstr(g_bootResetReason, "Power On") == nullptr &&
         strstr(g_bootResetReason, "External System") == nullptr &&
         strstr(g_bootResetReason, "Software Restart") == nullptr;
}

// ============================================================================
// Diagnostic Status Summary, HTTP Server (/status, /diag, /clear) & Serial CLI
// ============================================================================
void formatStatusSummary(char* buf, size_t bufSize) {
  updateHeapStats();
  uint32_t heapNow = ESP.getFreeHeap();
  uint32_t blockNow = ESP.getMaxAllocHeap();
  long pzemAgeSec = g_pzemLastOkMs == 0 ? -1L : static_cast<long>((uint32_t)(millis() - g_pzemLastOkMs) / 1000UL);
  snprintf(buf, bufSize,
           "=== Light Sensor ESP32 Diagnostics ===\n"
           "fw_version: %s\n"
           "board: %s\n"
           "sensor_id: %s\n"
           "sensor_label: %s\n"
           "uptime_sec: %lu\n"
           "mains_220v: %s\n"
           "mode: %s\n"
           "mains_volts: %.0f V\n"
           "pzem_ok: %s (last_reply=%ld s ago, reads ok=%lu fail=%lu)\n"
           "pzem_last: %.1f V | %.3f A | %.1f W | %.3f kWh | %.1f Hz | pf %.2f\n"
           "home_telemetry: ok=%lu last_http=%d buffered=%u\n"
           "wifi_status: %d (ip=%s, rssi=%d dBm, disc=%lu, last_disc_reason=%u)\n"
           "heap_now: %u B (min_seen=%u B)\n"
           "max_block_now: %u B (min_seen=%u B)\n"
           "frag_now: %u%% (max_seen=%u%%)\n"
           "reset_reason: %s\n"
           "reset_info: %s\n"
           "village: ok=%lu fail=%lu last_http=%d ssl_err='%s'\n"
           "telegram: configured=%s ok=%lu fail=%lu last_http=%d ssl_err='%s'\n"
           "endpoints: /status | /diag (download full log) | /clear\n",
           FW_VERSION,
           BOARD_NAME,
           g_sensorId,
           activeSensorLabel(),
           static_cast<unsigned long>(millis() / 1000UL),
           !mainsKnown() ? "UNKNOWN" : g_mainsState ? "ON" : "OFF",
           g_cfg.cap ? "cap (supercapacitor)" : "pzem",
           mainsVolts(),
           pzemOk() ? "true" : "false",
           pzemAgeSec,
           static_cast<unsigned long>(g_pzemOkCount),
           static_cast<unsigned long>(g_pzemFailCount),
           g_pzemLast.v,
           g_pzemLast.i,
           g_pzemLast.p,
           g_pzemLast.e,
           g_pzemLast.f,
           g_pzemLast.pf,
           static_cast<unsigned long>(g_telemetryOkCount),
           g_telemetryHttpCode,
           static_cast<unsigned int>(g_telemetryCount),
           static_cast<int>(WiFi.status()),
           WiFi.localIP().toString().c_str(),
           static_cast<int>((WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0),
           static_cast<unsigned long>(g_wifiDiscCount),
           static_cast<unsigned int>(g_lastWifiDiscReason),
           static_cast<unsigned int>(heapNow),
           static_cast<unsigned int>((g_minFreeHeapSeen == 0xFFFFFFFFUL) ? heapNow : g_minFreeHeapSeen),
           static_cast<unsigned int>(blockNow),
           static_cast<unsigned int>((g_minMaxBlockSeen == 0xFFFFFFFFUL) ? blockNow : g_minMaxBlockSeen),
           static_cast<unsigned int>(getHeapFragPercent(heapNow, blockNow)),
           static_cast<unsigned int>(g_maxFragSeen),
           g_bootResetReason,
           g_bootResetInfo,
           static_cast<unsigned long>(g_villageOkCount),
           static_cast<unsigned long>(g_villageFailCount),
           g_lastVillageHttpCode,
           g_lastVillageSslErr,
           isTelegramConfigured() ? "yes" : "no",
           static_cast<unsigned long>(g_tgOkCount),
           static_cast<unsigned long>(g_tgFailCount),
           g_lastTgHttpCode,
           g_lastTgSslErr);
}

void streamFileToSerial(const char* path) {
  if (!g_fsMounted || !LittleFS.exists(path)) return;
  File f = LittleFS.open(path, "r");
  if (!f) return;
  char chunk[129];
  while (f.available()) {
    size_t n = f.readBytes(chunk, sizeof(chunk) - 1);
    chunk[n] = '\0';
    Serial.print(chunk);
    yield();
  }
  f.close();
}

void dumpDiagnosticsToSerial() {
  char summary[STATUS_SUMMARY_BYTES];
  formatStatusSummary(summary, sizeof(summary));
  Serial.println(F("----- BEGIN ESP32 DIAG DUMP -----"));
  Serial.print(summary);
  Serial.println(F("--- PERSISTED LOGS ---"));
  streamFileToSerial(DIAG_PREV_PATH);
  streamFileToSerial(DIAG_LOG_PATH);
  Serial.println(F("----- END ESP32 DIAG DUMP -----"));
}

void streamFileToHttp(const char* path) {
  if (!g_fsMounted || !LittleFS.exists(path)) return;
  File f = LittleFS.open(path, "r");
  if (!f) return;
  char chunk[257];
  while (f.available()) {
    size_t n = f.readBytes(chunk, sizeof(chunk) - 1);
    chunk[n] = '\0';
    g_diagServer.sendContent(chunk);
    yield();
  }
  f.close();
}

// /diag and /clear need "Authorization: Bearer <sensor_secret>"; no secret on the device -> always denied.
bool diagRequestAuthorized() {
  const size_t want = strlen(g_cfg.sensor_secret);
  if (want < 16) return false;
  String h = g_diagServer.header("Authorization");
  if (!h.startsWith("Bearer ")) return false;
  const char* got = h.c_str() + 7;
  size_t gotLen = strlen(got);
  uint8_t diff = (gotLen == want) ? 0 : 1;
  for (size_t i = 0; i < want; i++) diff |= static_cast<uint8_t>(g_cfg.sensor_secret[i] ^ (i < gotLen ? got[i] : 0));
  return diff == 0;
}

bool requireDiagAuth() {
  if (diagRequestAuthorized()) return true;
  g_diagServer.sendHeader("WWW-Authenticate", "Bearer");
  g_diagServer.send(401, "text/plain; charset=utf-8", "unauthorized\n");
  return false;
}

// The LAN status page reveals the sensor id and counters, so only the bearer holder gets it.
void handleHttpStatus() {
  if (!diagRequestAuthorized()) {
    char brief[48];
    snprintf(brief, sizeof(brief), "ok fw=v%s\n", FW_VERSION);
    g_diagServer.send(200, "text/plain; charset=utf-8", brief);
    return;
  }
  char summary[STATUS_SUMMARY_BYTES];
  formatStatusSummary(summary, sizeof(summary));
  g_diagServer.send(200, "text/plain; charset=utf-8", summary);
}

void handleHttpDiagDownload() {
  if (!requireDiagAuth()) return;
  char disp[64];
  snprintf(disp, sizeof(disp), "attachment; filename=\"%s_diag.txt\"", g_sensorId);
  g_diagServer.sendHeader("Content-Disposition", disp);
  g_diagServer.setContentLength(CONTENT_LENGTH_UNKNOWN);
  g_diagServer.send(200, "text/plain; charset=utf-8", "");

  char summary[STATUS_SUMMARY_BYTES];
  formatStatusSummary(summary, sizeof(summary));
  g_diagServer.sendContent(summary);
  g_diagServer.sendContent("\n--- PERSISTED LOGS ---\n");
  streamFileToHttp(DIAG_PREV_PATH);
  streamFileToHttp(DIAG_LOG_PATH);
  g_diagServer.sendContent("");
}

void handleHttpClearLogs() {
  if (!requireDiagAuth()) return;
  if (g_fsMounted) {
    LittleFS.remove(DIAG_PREV_PATH);
    LittleFS.remove(DIAG_LOG_PATH);
  }
  resetLogCursor();
  diagLog("DIAG", "Logs cleared via HTTP");
  g_diagServer.send(200, "text/plain; charset=utf-8", "OK: diagnostic logs cleared\n");
}

// Claim code for binding the board to a household in the cabinet. Shown on /claim behind the portal password.
static const uint32_t CLAIM_CACHE_MS = 600000;
char g_claimCode[16] = "";
uint32_t g_claimFetchedMs = 0;

// Returns the HTTP code, or a negative value when the request could not be made.
int fetchClaimCode() {
  if (WiFi.status() != WL_CONNECTED || g_cfg.village_token[0] == '\0' || g_cfg.sensor_secret[0] == '\0') return -1;
  if (ESP.getFreeHeap() < MIN_FREE_HEAP_BYTES) return -2;

  prepareTlsClient(RENDER_ROOTS_PEM);
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setReuse(false);
  if (!http.begin(g_tlsClient, g_villageClaimUrl)) {
    releaseTlsClient();
    return -3;
  }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Meter-Token", activeVillageToken());
  http.addHeader("X-Sensor-Token", g_cfg.sensor_secret);

  JsonDocument doc;
  doc["sensor_id"] = g_sensorId;
  char body[96];
  size_t len = serializeJson(doc, body, sizeof(body));
  int code = http.POST(reinterpret_cast<uint8_t*>(body), len);
  if (code == HTTP_CODE_OK) {
    JsonDocument respDoc;
    if (!deserializeJson(respDoc, http.getString())) {
      const char* c = respDoc["code"] | "";
      if (c[0] != '\0' && strlen(c) < sizeof(g_claimCode)) {
        strlcpy(g_claimCode, c, sizeof(g_claimCode));
        g_claimFetchedMs = millis();
        if (g_claimFetchedMs == 0) g_claimFetchedMs = 1;
      }
    }
  }
  diagLog("CLAIM", "HTTP %d", code);
  http.end();
  releaseTlsClient();
  return code;
}

void handleHttpClaim() {
  if (!g_diagServer.authenticate("board", portalPassword())) {
    g_diagServer.requestAuthentication(BASIC_AUTH, "board");
    return;
  }
  g_diagServer.sendHeader("Cache-Control", "no-store");
  const bool cached = g_claimCode[0] != '\0' && g_claimFetchedMs != 0 &&
                      (uint32_t)(millis() - g_claimFetchedMs) < CLAIM_CACHE_MS;
  int code = 200;
  if (!cached) {
    g_claimCode[0] = '\0';
    code = fetchClaimCode();
  }
  char out[320];
  if (g_claimCode[0] != '\0') {
    snprintf(out, sizeof(out), "ID датчика: %s\nКод привязки: %s\nКод действует 15 минут. Введите их в кабинете: Мой дом, Датчик.\n",
             g_sensorId, g_claimCode);
    g_diagServer.send(200, "text/plain; charset=utf-8", out);
  } else if (code == 409) {
    g_diagServer.send(200, "text/plain; charset=utf-8", "Датчик уже привязан к дому или ещё не известен серверу.\n");
  } else {
    snprintf(out, sizeof(out), "Код сейчас недоступен (ошибка %d). Датчик должен быть подключён к серверу. Повторите позже.\n", code);
    g_diagServer.send(503, "text/plain; charset=utf-8", out);
  }
}

void startDiagServer() {
  if (g_diagServerRunning) return;
  static bool routesRegistered = false;
  if (!routesRegistered) {
    g_diagServer.on("/", HTTP_GET, handleHttpStatus);
    g_diagServer.on("/status", HTTP_GET, handleHttpStatus);
    g_diagServer.on("/diag", HTTP_GET, handleHttpDiagDownload);
    g_diagServer.on("/clear", HTTP_POST, handleHttpClearLogs);
    g_diagServer.on("/claim", HTTP_GET, handleHttpClaim);
    routesRegistered = true;
  }
  static const char* kDiagHeaders[] = {"Authorization"};
  g_diagServer.collectHeaders(kDiagHeaders, 1);
  g_diagServer.begin();
  g_diagServerRunning = true;
}

void stopDiagServer() {
  if (!g_diagServerRunning) return;
  g_diagServer.stop();
  g_diagServerRunning = false;
  yield();
}

void factoryReset();
void saveProvisionedFlag(bool provisioned);

void handleSerialCommands() {
  static char cmdBuf[128];
  static size_t cmdLen = 0;

  while (Serial.available()) {
    char c = static_cast<char>(Serial.read());
    if (c == '\r' || c == '\n') {
      if (cmdLen > 0) {
        cmdBuf[cmdLen] = '\0';
        cmdLen = 0;
        trimInPlace(cmdBuf);

        if (strcasecmp(cmdBuf, "DUMP") == 0) {
          dumpDiagnosticsToSerial();
        } else if (strcasecmp(cmdBuf, "STATUS") == 0) {
          char summary[STATUS_SUMMARY_BYTES];
          formatStatusSummary(summary, sizeof(summary));
          Serial.print(summary);
        } else if (strcasecmp(cmdBuf, "CLEAR") == 0) {
          if (g_fsMounted) {
            LittleFS.remove(DIAG_PREV_PATH);
            LittleFS.remove(DIAG_LOG_PATH);
          }
          resetLogCursor();
          diagLog("DIAG", "Logs cleared via Serial");
        } else if (strcasecmp(cmdBuf, "REBOOT") == 0) {
          diagLog("SYS", "Manual reboot via Serial");
          Serial.flush();
          delay(150);
          ESP.restart();
        } else if (strcasecmp(cmdBuf, "PORTAL") == 0) {
          diagLog("CFG", "Config portal requested via Serial");
          g_serialPortalRequested = true;
        } else if (strcasecmp(cmdBuf, "RESET_WIFI") == 0) {
          diagLog("CFG", "Wi-Fi reset via Serial -> reopening setup portal");
          g_provisioned = false;
          saveProvisionedFlag(false);
          WiFi.disconnect(true, true);
          Serial.flush();
          delay(200);
          ESP.restart();
        } else if (strcasecmp(cmdBuf, "FACTORY_RESET") == 0) {
          factoryReset();
        } else {
          handleProvisionCommand(cmdBuf);
        }
      }
    } else if (cmdLen < sizeof(cmdBuf) - 1) {
      cmdBuf[cmdLen++] = c;
    }
  }
}

void flushWifiEvents() {
  if (g_wifiDiscPending) {
    g_wifiDiscPending = false;
    diagLog("WIFI", "Disconnected reason=%u count=%lu",
            static_cast<unsigned int>(g_lastWifiDiscReason),
            static_cast<unsigned long>(g_wifiDiscCount));
  }
  if (g_wifiGotIpPending) {
    g_wifiGotIpPending = false;
    WiFi.setSleep(false);
    diagLog("WIFI", "GotIP=%s", WiFi.localIP().toString().c_str());
  }
}

// ============================================================================
// LittleFS Config Storage
// ============================================================================
bool mountFilesystem() {
  if (g_fsMounted) return true;
  if (!LittleFS.begin(true)) {
    Serial.println(F("[FS] Format/mount failed"));
    return false;
  }
  g_fsMounted = true;
  return true;
}

bool loadConfig() {
  if (!mountFilesystem()) {
    return false;
  }

  if (!LittleFS.exists(CONFIG_PATH)) {
    Serial.println(F("[FS] /config.json not found, using defaults"));
    return false;
  }

  File file = LittleFS.open(CONFIG_PATH, "r");
  if (!file) {
    Serial.println(F("[FS] Failed to open /config.json"));
    return false;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, file);
  file.close();

  if (err) {
    Serial.printf("[FS] JSON parse error: %s\n", err.c_str());
    return false;
  }

  strlcpy(g_cfg.sensor_label, doc["sensor_label"] | "", sizeof(g_cfg.sensor_label));
  strlcpy(g_cfg.tg_bot_token, doc["tg_bot_token"] | "", sizeof(g_cfg.tg_bot_token));
  strlcpy(g_cfg.tg_chat_id, doc["tg_chat_id"] | "", sizeof(g_cfg.tg_chat_id));
  strlcpy(g_cfg.village_token, doc["village_token"] | "", sizeof(g_cfg.village_token));
  strlcpy(g_cfg.sensor_secret, doc["sensor_secret"] | "", sizeof(g_cfg.sensor_secret));
  strlcpy(g_cfg.server, doc["server"] | "", sizeof(g_cfg.server));
  strlcpy(g_cfg.village, doc["village"] | "", sizeof(g_cfg.village));
  strlcpy(g_cfg.portal_password, doc["portal_password"] | "", sizeof(g_cfg.portal_password));
  strlcpy(g_cfg.household_code, doc["household_code"] | "", sizeof(g_cfg.household_code));
  g_cfg.beta = doc["beta"] | false;
  g_cfg.cap = PIN_SUPPLY_SENSE != PIN_NONE && (doc["cap"] | false);
  g_cfg.tg_live_sec = doc["tg_live_sec"] | DEFAULT_TG_LIVE_SEC;
  g_cfg.tg_live_msg_id = doc["tg_live_msg_id"] | 0;
  g_cfg.volts_low = doc["volts_low"] | DEFAULT_VOLTS_LOW;
  g_cfg.volts_high = doc["volts_high"] | DEFAULT_VOLTS_HIGH;

  Serial.printf("[FS] Loaded config: label='%s', tg=%s, village=%s\n",
                g_cfg.sensor_label,
                isTelegramConfigured() ? "enabled" : "disabled",
                isVillageConfigured() ? "enabled" : "disabled");
  return true;
}

bool saveConfig() {
  if (!mountFilesystem()) return false;

  JsonDocument doc;
  doc["sensor_label"] = g_cfg.sensor_label;
  doc["tg_bot_token"] = g_cfg.tg_bot_token;
  doc["tg_chat_id"] = g_cfg.tg_chat_id;
  doc["village_token"] = g_cfg.village_token;
  doc["sensor_secret"] = g_cfg.sensor_secret;
  doc["server"] = g_cfg.server;
  doc["village"] = g_cfg.village;
  doc["portal_password"] = g_cfg.portal_password;
  doc["household_code"] = g_cfg.household_code;
  doc["beta"] = g_cfg.beta;
  doc["cap"] = g_cfg.cap;
  doc["tg_live_sec"] = g_cfg.tg_live_sec;
  doc["tg_live_msg_id"] = g_cfg.tg_live_msg_id;
  doc["volts_low"] = g_cfg.volts_low;
  doc["volts_high"] = g_cfg.volts_high;

  static const char* CONFIG_TMP_PATH = "/config.tmp";
  File file = LittleFS.open(CONFIG_TMP_PATH, "w");
  if (!file) {
    Serial.println(F("[FS] Failed to open /config.tmp for writing"));
    return false;
  }

  if (serializeJson(doc, file) == 0) {
    Serial.println(F("[FS] Failed to serialize config"));
    file.close();
    LittleFS.remove(CONFIG_TMP_PATH);
    return false;
  }

  file.close();
  if (!LittleFS.rename(CONFIG_TMP_PATH, CONFIG_PATH)) {
    Serial.println(F("[FS] Failed to rename /config.tmp"));
    LittleFS.remove(CONFIG_TMP_PATH);
    return false;
  }
  Serial.println(F("[FS] Saved /config.json"));
  return true;
}

// ============================================================================
// Server selection, OTA channel, provisioning and factory reset
// ============================================================================
void buildOtaUrl(char* dst, size_t size, const char* base) {
  const char* slash = strrchr(base, '/');
  if (!g_cfg.beta || !slash) {
    strlcpy(dst, base, size);
    return;
  }
  snprintf(dst, size, "%.*s/beta%s", static_cast<int>(slash - base), base, slash);
}

void applyEndpoints() {
  const char* server = g_cfg.server[0] ? g_cfg.server : DEFAULT_SERVER;
  snprintf(g_villageUrl, sizeof(g_villageUrl), "%s/api/meter", server);
  snprintf(g_villageLogUrl, sizeof(g_villageLogUrl), "%s/api/sensor-log", server);
  snprintf(g_villagePairUrl, sizeof(g_villagePairUrl), "%s/api/sensor/pair", server);
  snprintf(g_villageClaimUrl, sizeof(g_villageClaimUrl), "%s/api/sensor/claim-code", server);
  snprintf(g_villageTelemetryUrl, sizeof(g_villageTelemetryUrl), "%s/api/sensor/telemetry", server);
  buildOtaUrl(g_otaVersionUrl, sizeof(g_otaVersionUrl), OTA_VERSION_URL);
  buildOtaUrl(g_otaBinUrl, sizeof(g_otaBinUrl), OTA_BIN_URL);
}

bool isValidServerUrl(const char* url) {
  size_t len = strlen(url);
  if (strncmp(url, "https://", 8) != 0 || len < 12 || len >= sizeof(g_cfg.server)) return false;
  for (const char* p = url + 8; *p; p++) {
    if (!isalnum(static_cast<unsigned char>(*p)) && *p != '.' && *p != '-' && *p != ':') return false;
  }
  return true;
}

// Tokens and keys belong to one bot: moving a board to another server must not leak them there.
bool setServer(const char* value) {
  char url[sizeof(g_cfg.server) + 1] = "";
  if (strcasecmp(value, "default") != 0) {
    strlcpy(url, value, sizeof(url));
    size_t len = strlen(url);
    while (len > 0 && url[len - 1] == '/') url[--len] = '\0';
    if (!isValidServerUrl(url)) return false;
    if (strcmp(url, DEFAULT_SERVER) == 0) url[0] = '\0';
  }
  if (strcmp(url, g_cfg.server) == 0) return true;
  strlcpy(g_cfg.server, url, sizeof(g_cfg.server));
  g_cfg.village_token[0] = '\0';
  g_cfg.sensor_secret[0] = '\0';
  g_cfg.portal_password[0] = '\0';
  g_cfg.household_code[0] = '\0';
  g_needRepair = false;
  ensureSensorSecret();
  applyEndpoints();
  return saveConfig();
}

bool setTelegramToken(const char* value) {
  size_t len = strlen(value);
  if (len < 20 || len >= sizeof(g_cfg.tg_bot_token) || !strchr(value, ':')) return false;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = static_cast<unsigned char>(value[i]);
    if (!isalnum(c) && c != ':' && c != '_' && c != '-') return false;
  }
  strlcpy(g_cfg.tg_bot_token, value, sizeof(g_cfg.tg_bot_token));
  g_cfg.tg_live_msg_id = 0;
  return true;
}

bool setTelegramChat(const char* value) {
  if (strcmp(value, "-") == 0) {
    g_cfg.tg_chat_id[0] = '\0';
    g_cfg.tg_live_msg_id = 0;
    return true;
  }
  size_t len = strlen(value);
  if (len < 3 || len >= sizeof(g_cfg.tg_chat_id)) return false;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = static_cast<unsigned char>(value[i]);
    if (!isalnum(c) && c != '_' && !(i == 0 && (c == '-' || c == '@'))) return false;
  }
  if (strcmp(value, g_cfg.tg_chat_id) != 0) g_cfg.tg_live_msg_id = 0;
  strlcpy(g_cfg.tg_chat_id, value, sizeof(g_cfg.tg_chat_id));
  return true;
}

// Returns false when this board has no supply sense pin.
bool setCapMode(bool cap) {
  if (cap && PIN_SUPPLY_SENSE == PIN_NONE) return false;
  if (g_cfg.cap == cap) return true;
  g_cfg.cap = cap;
  g_capPowerSeen = false;  // the first sight of 5 V sends the state
  g_capOffDelivered = 0;
  g_telemetryCount = 0;
  g_candidateState = g_mainsState;
  g_candidateSinceMs = millis();
  diagLog("CFG", "Mode -> %s", cap ? "cap (supercapacitor)" : "pzem");
  return true;
}

void handleProvisionCommand(const char* cmd) {
  if (strncasecmp(cmd, "SERVER ", 7) == 0) {
    bool ok = setServer(cmd + 7);
    Serial.printf("[CFG] %s SERVER %s\n", ok ? "OK" : "ERR", g_cfg.server[0] ? g_cfg.server : DEFAULT_SERVER);
  } else if (strncasecmp(cmd, "VILLAGE ", 8) == 0) {
    strlcpy(g_cfg.village, cmd + 8, sizeof(g_cfg.village));
    bool ok = saveConfig();
    Serial.printf("[CFG] %s VILLAGE %s\n", ok ? "OK" : "ERR", g_cfg.village);
  } else if (strcasecmp(cmd, "CHANNEL beta") == 0 || strcasecmp(cmd, "CHANNEL stable") == 0) {
    g_cfg.beta = strcasecmp(cmd, "CHANNEL beta") == 0;
    applyEndpoints();
    bool ok = saveConfig();
    Serial.printf("[CFG] %s CHANNEL %s\n", ok ? "OK" : "ERR", g_cfg.beta ? "beta" : "stable");
  } else if (strcasecmp(cmd, "MODE cap") == 0 || strcasecmp(cmd, "MODE pzem") == 0) {
    bool ok = setCapMode(strcasecmp(cmd, "MODE cap") == 0) && saveConfig();
    Serial.printf("[CFG] %s MODE %s\n", ok ? "OK" : "ERR", g_cfg.cap ? "cap" : "pzem");
  } else if (strncasecmp(cmd, "TGBOT ", 6) == 0) {
    bool ok = setTelegramToken(cmd + 6) && saveConfig();
    Serial.printf("[CFG] %s TGBOT\n", ok ? "OK" : "ERR");
  } else if (strncasecmp(cmd, "TGCHAT ", 7) == 0) {
    bool ok = setTelegramChat(cmd + 7) && saveConfig();
    Serial.printf("[CFG] %s TGCHAT\n", ok ? "OK" : "ERR");
  } else if (strncasecmp(cmd, "VLIVE ", 6) == 0) {
    int seconds = atoi(cmd + 6);
    bool ok = seconds == 0 || (seconds >= TG_LIVE_MIN_SEC && seconds <= TG_LIVE_MAX_SEC);
    if (ok) {
      g_cfg.tg_live_sec = static_cast<uint16_t>(seconds);
      ok = saveConfig();
    }
    Serial.printf("[CFG] %s VLIVE %u\n", ok ? "OK" : "ERR", static_cast<unsigned int>(g_cfg.tg_live_sec));
  } else if (strncasecmp(cmd, "VLIMITS ", 8) == 0) {
    int low = -1;
    int high = -1;
    bool ok = sscanf(cmd + 8, "%d %d", &low, &high) == 2 &&
              ((low == 0 && high == 0) || (low >= 100 && high <= 280 && high - low >= 20));
    if (ok) {
      g_cfg.volts_low = static_cast<uint16_t>(low);
      g_cfg.volts_high = static_cast<uint16_t>(high);
      ok = saveConfig();
    }
    Serial.printf("[CFG] %s VLIMITS %u %u\n", ok ? "OK" : "ERR",
                  static_cast<unsigned int>(g_cfg.volts_low), static_cast<unsigned int>(g_cfg.volts_high));
  }
}

static const char PORTAL_PASSWORD_ALPHABET[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no look-alike characters
static const size_t PORTAL_PASSWORD_LEN = 12;

bool isWeakPortalPassword(const char* value) {
  static const char* const kWeak[] = {"adminadmin", "password", "12345678", "123456789", "qwertyui", "00000000"};
  for (const char* weak : kWeak) {
    if (strcasecmp(value, weak) == 0) return true;
  }
  size_t len = strlen(value);
  for (size_t i = 1; i < len; i++) {
    if (value[i] != value[0]) return false;
  }
  return true;
}

// The setup access point never uses a password that ships inside the firmware: every board draws its own on first use.
void ensurePortalPassword() {
  size_t len = strlen(g_cfg.portal_password);
  if (len >= 8 && !isWeakPortalPassword(g_cfg.portal_password)) return;
  const size_t alphabetLen = sizeof(PORTAL_PASSWORD_ALPHABET) - 1;
  for (size_t i = 0; i < PORTAL_PASSWORD_LEN; i++) {
    g_cfg.portal_password[i] = PORTAL_PASSWORD_ALPHABET[esp_random() % alphabetLen];
  }
  g_cfg.portal_password[PORTAL_PASSWORD_LEN] = '\0';
  saveConfig();
  diagLog("CFG", "Generated a per-board setup Wi-Fi password");
}

// Cabinet code typed by the owner in the setup portal; the server binds the board to the household with it.
void setHouseCodeFromForm(const char* value) {
  char buf[sizeof(g_cfg.household_code)];
  size_t out = 0;
  for (size_t i = 0; value[i] != '\0' && out + 1 < sizeof(buf); ++i) {
    unsigned char c = static_cast<unsigned char>(value[i]);
    if (isalnum(c)) buf[out++] = static_cast<char>(toupper(c));
  }
  buf[out] = '\0';
  if (out == 0) return;
  strlcpy(g_cfg.household_code, buf, sizeof(g_cfg.household_code));
  diagLog("CFG", "Household code set in the setup portal");
}

// Password typed by the owner in the setup portal; empty keeps the current one.
bool setPortalPasswordFromForm(const char* value) {
  size_t len = strlen(value);
  if (len == 0) return true;
  if (len < 8 || len >= sizeof(g_cfg.portal_password) || isWeakPortalPassword(value)) return false;
  strlcpy(g_cfg.portal_password, value, sizeof(g_cfg.portal_password));
  saveConfig();
  diagLog("CFG", "Portal password set in the setup portal");
  return true;
}

void applyPortalPassword(const char* value) {
  size_t len = strlen(value);
  if (len < 8 || len >= sizeof(g_cfg.portal_password) || strcmp(value, g_cfg.portal_password) == 0 || isWeakPortalPassword(value)) return;
  strlcpy(g_cfg.portal_password, value, sizeof(g_cfg.portal_password));
  saveConfig();
  diagLog("CFG", "Portal password updated by the bot");
}

void factoryReset() {
  diagLog("CFG", "Factory reset: Wi-Fi, tokens, keys and settings are erased");
  stopDiagServer();
  releaseTlsClient();
  LittleFS.format();
  Preferences prefs;
  if (prefs.begin("ota", false)) {
    prefs.clear();
    prefs.end();
  }
  if (prefs.begin("setup", false)) {
    prefs.clear();
    prefs.end();
  }
  WiFi.disconnect(true, true);
  Serial.flush();
  delay(500);
  ESP.restart();
}

// Returns 1 for "open the portal", 2 for "factory reset". Acts on release, so a stuck contact never wipes the board.
uint8_t pollResetButton() {
  bool pressed = isResetCfgPressed() ||
                 (digitalRead(PIN_BOOT_BTN) == RESET_ACTIVE_LEVEL);
  uint32_t now = millis();
  if (pressed) {
    if (!g_resetHolding) {
      g_resetHolding = true;
      g_resetStage = 0;
      g_resetHoldStartMs = now;
      Serial.println(F("[CFG] Reset button pressed..."));
      return 0;
    }
    uint32_t held = now - g_resetHoldStartMs;
    if (g_resetStage == 0 && held >= RESET_HOLD_MS) {
      g_resetStage = 1;
      Serial.println(F("[CFG] Release now to open the config portal"));
      blinkLed(2, 200, 200);
    } else if (g_resetStage == 1 && held >= FACTORY_HOLD_MS) {
      g_resetStage = 2;
      Serial.println(F("[CFG] Release now for a factory reset"));
      blinkLed(12, 60, 60);
    }
    return 0;
  }
  if (!g_resetHolding) return 0;
  g_resetHolding = false;
  showStatusLed();
  uint32_t held = now - g_resetHoldStartMs;
  if (held >= STUCK_HOLD_MS || held < RESET_HOLD_MS) return 0;
  return held >= FACTORY_HOLD_MS ? 2 : 1;
}

// ============================================================================
// WiFiManager Captive Portal
// ============================================================================
void onSaveConfigCallback() {
  g_shouldSaveConfig = true;
}

void applySecretField(char* dst, size_t dstSize, const char* value) {
  if (!value || value[0] == '\0') return;
  if (strcmp(value, "-") == 0) {
    dst[0] = '\0';
    return;
  }
  size_t out = 0;
  for (size_t i = 0; value[i] != '\0' && out + 1 < dstSize; ++i) {
    unsigned char c = static_cast<unsigned char>(value[i]);
    if (c <= 0x20 || c >= 0x7F) continue;
    dst[out++] = static_cast<char>(c);
  }
  dst[out] = '\0';
}

static const char* const LABEL_HOUSE_WORDS[] = {
    "д", "д.", "Д", "Д.", "дом", "Дом", "буд", "буд.", "будинок", "№",
    "кв", "кв.", "корп", "корп.", "к.", "стр.", "литера"};

static bool isLabelSeparator(char c) {
  return c == ' ' || c == ',' || c == '\t' || c == ';';
}

static void trimLabelEnds(char* s) {
  size_t n = strlen(s);
  while (n > 0 && (isLabelSeparator(s[n - 1]) || s[n - 1] == '-' || s[n - 1] == '/')) s[--n] = '\0';
  size_t lead = 0;
  while (s[lead] != '\0' && isLabelSeparator(s[lead])) ++lead;
  if (lead > 0) memmove(s, s + lead, strlen(s + lead) + 1);
}

static bool isHouseWord(const char* tok) {
  for (const char* w : LABEL_HOUSE_WORDS) {
    if (strcmp(tok, w) == 0) return true;
  }
  return false;
}

// Keeps only the street: trailing house number, flat and building tokens are dropped for privacy.
bool applySensorLabel(const char* value) {
  char buf[sizeof(g_cfg.sensor_label)];
  size_t out = 0;
  if (value) {
    for (size_t i = 0; value[i] != '\0' && out + 1 < sizeof(buf); ++i) {
      char c = value[i];
      if (c == '<' || c == '>' || c == '"' || c == '\'' || static_cast<unsigned char>(c) < 0x20) continue;
      buf[out++] = c;
    }
  }
  buf[out] = '\0';
  trimLabelEnds(buf);
  for (uint8_t pass = 0; pass < LABEL_MAX_STRIP_TOKENS; ++pass) {
    size_t n = strlen(buf);
    size_t start = n;
    while (start > 0 && !isLabelSeparator(buf[start - 1])) --start;
    if (start == 0) break;
    const char* tok = buf + start;
    if (strpbrk(tok, "0123456789") == nullptr && !isHouseWord(tok)) break;
    buf[start] = '\0';
    trimLabelEnds(buf);
  }
  if (strlen(buf) < LABEL_MIN_LEN) return false;
  if (value && strcmp(buf, value) != 0) diagLog("CFG", "Sensor label trimmed to street: '%s'", buf);
  strlcpy(g_cfg.sensor_label, buf, sizeof(g_cfg.sensor_label));
  return true;
}

const char* portalPassword() {
  ensurePortalPassword();
  return g_cfg.portal_password;
}

uint32_t offlineRestartCount() {
  return g_offlineRestartMagic == OFFLINE_RESTART_MAGIC ? g_offlineRestartCount : 0;
}

void setOfflineRestartCount(uint32_t n) {
  g_offlineRestartMagic = OFFLINE_RESTART_MAGIC;
  g_offlineRestartCount = n;
}

bool consumeOfflineFallback() {
  if (offlineRestartCount() < SETUP_FALLBACK_OFFLINE_RESTARTS) return false;
  setOfflineRestartCount(0);
  return true;
}

void saveProvisionedFlag(bool value) {
  Preferences prefs;
  if (prefs.begin("setup", false)) {
    prefs.putBool("prov", value);
    prefs.end();
  }
}

// First boot of this firmware on a board that was already set up keeps it provisioned: no start window, no start password.
void loadProvisionedFlag() {
  bool known = false;
  Preferences prefs;
  if (prefs.begin("setup", false)) {
    known = prefs.isKey("prov");
    if (known) g_provisioned = prefs.getBool("prov", false);
    prefs.end();
  }
  if (known) return;
  wifi_config_t conf = {};
  bool hasSsid = (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK) && (conf.sta.ssid[0] != '\0');
  g_provisioned = hasSsid || g_cfg.village_token[0] != '\0';
  saveProvisionedFlag(g_provisioned);
  diagLog("CFG", "Provisioned flag initialised: %d", g_provisioned ? 1 : 0);
}

void markProvisioned() {
  if (g_provisioned) return;
  g_provisioned = true;
  saveProvisionedFlag(true);
  diagLog("CFG", "Board paired: the start password is no longer accepted");
}

const char* portalApPassword() {
  return g_provisioned ? portalPassword() : "";
}

uint32_t defaultPortalTimeoutSec() {
  return g_provisioned ? PORTAL_TIMEOUT_SEC : SETUP_WINDOW_MS / 1000UL;
}

void runConfigPortal(bool forcePortal, uint32_t timeoutSec) {
  stopDiagServer();
  releaseTlsClient();

  wifi_config_t conf = {};
  bool hasSavedSsid = (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK) && (conf.sta.ssid[0] != '\0');

  if (!forcePortal && hasSavedSsid) {
    char savedSsid[sizeof(conf.sta.ssid) + 1] = "";
    memcpy(savedSsid, conf.sta.ssid, sizeof(conf.sta.ssid));
    diagLog("WIFI", "Connecting to saved SSID=%s", savedSsid);
    WiFi.setAutoReconnect(true);
    WiFi.setSleep(false);
    WiFi.begin();
    uint32_t startMs = millis();
    while ((WiFi.status() != WL_CONNECTED && (uint32_t)(millis() - startMs) < 25000UL) ||
           (g_resetHolding && (uint32_t)(millis() - g_resetHoldStartMs) < STUCK_HOLD_MS)) {
      uint8_t action = pollResetButton();
      if (action == 2) factoryReset();
      if (action == 1) {
        forcePortal = true;
        diagLog("CFG", "Button released during boot connect -> opening config portal");
        break;
      }
      delay(100);
      yield();
    }
    if (!forcePortal && WiFi.status() != WL_CONNECTED && g_provisioned && consumeOfflineFallback()) {
      forcePortal = true;
      timeoutSec = SETUP_WINDOW_MS / 1000UL;
      diagLog("CFG", "Offline for several restarts -> opening the setup window");
    }
    if (!forcePortal) {
      uint32_t now = millis();
      g_lastVillageSuccessMs = now;
      if (WiFi.status() == WL_CONNECTED) {
        g_wifiDisconnectedSinceMs = 0;
        diagLog("WIFI", "Connected IP=%s", WiFi.localIP().toString().c_str());
      } else {
        g_wifiDisconnectedSinceMs = now ? now : 1;
        diagLog("WIFI", "Router unreachable at boot -> AutoReconnect active");
      }
      startDiagServer();
      return;
    }
  }

  WiFiManager wm;
  g_shouldSaveConfig = false;

  wm.setSaveConfigCallback(onSaveConfigCallback);
  wm.setSaveParamsCallback(onSaveConfigCallback);
  wm.setBreakAfterConfig(true);
  wm.setConfigPortalTimeout(timeoutSec);
  wm.setConnectTimeout(25);
  wm.setTitle("⚡ Пеленгатор света");
  wm.setCustomHeadElement(CUSTOM_CSS);
  wm.setShowInfoUpdate(false);
  // Registered before the library routes, so they win: no firmware upload or erase through the portal.
  wm.setWebServerCallback([&wm]() {
    auto deny = [&wm]() { wm.server->send(403, "text/plain", "forbidden"); };
    auto denyUpload = []() {};
    wm.server->on("/update", HTTP_ANY, deny, denyUpload);
    wm.server->on("/u", HTTP_ANY, deny, denyUpload);
    wm.server->on("/erase", HTTP_ANY, deny);
  });

  char escapedHeaderLabel[128];
  escapeHtmlToBuf(g_cfg.sensor_label[0] ? g_cfg.sensor_label : "не указана",
                  escapedHeaderLabel, sizeof(escapedHeaderLabel));
  char headerHtml[384];
  snprintf(headerHtml, sizeof(headerHtml),
           "<div class='hint'>ID датчика: <b>%s</b> · Прошивка: <b>v%s</b><br>Улица сейчас: <b>%s</b></div>",
           g_sensorId, FW_VERSION, escapedHeaderLabel);
  WiFiManagerParameter pHeader(headerHtml);

  WiFiManagerParameter pSec1(
      "<div class='sec-title'>1. Расположение датчика</div>"
      "<div class='hint'>Обязательно. Только улица или ориентир, <b>без номера дома</b>: "
      "так администратор видит, где стоит датчик. Номер дома, если введён, удаляется автоматически.</div>");
  char labelNotice[200] = "";
  WiFiManagerParameter pLabelNotice(labelNotice);
  WiFiManagerParameter pLabel(
      "sensor_label",
      "Улица (например: ул. Центральная)",
      g_cfg.sensor_label,
      sizeof(g_cfg.sensor_label) - 1,
      "required minlength='3' placeholder='ул. Центральная' autocomplete='off'");

  wm.addParameter(&pHeader);
  wm.addParameter(&pSec1);
  wm.addParameter(&pLabelNotice);
  wm.addParameter(&pLabel);
  WiFiManagerParameter pBoardPw(
      "board_pw",
      "Пароль настройки платы (от 8 символов, пусто = не менять)",
      "",
      63,
      "type='password' minlength='8' autocomplete='new-password'");
  wm.addParameter(&pBoardPw);
  WiFiManagerParameter pHouseCode(
      "house_code",
      "Код дома из кабинета (необязательно)",
      "",
      15,
      "autocapitalize='characters' autocomplete='off'");
  wm.addParameter(&pHouseCode);
  char capAttrs[40];
  strlcpy(capAttrs, g_cfg.cap ? "type='checkbox' checked" : "type='checkbox'", sizeof(capAttrs));
  WiFiManagerParameter pCap("cap", "Плата с ионистором (без PZEM, сама сообщает о пропаже 5 В, контакт 3)", "1", 1,
                            capAttrs, WFM_LABEL_AFTER);
  if (PIN_SUPPLY_SENSE != PIN_NONE) wm.addParameter(&pCap);
  WiFiManagerParameter pTgSection(
      "<div class='sec-title'>2. Напряжение в Telegram (необязательно)</div>"
      "<div class='hint'>Токен своего бота из @BotFather и ваш chat ID. Перед этим нажмите Start в своём боте. "
      "Пустое поле = не менять, «-» в chat ID = отключить.</div>");
  WiFiManagerParameter pTgToken("tg_token", "Токен бота", "", sizeof(g_cfg.tg_bot_token) - 1,
                                "type='password' autocomplete='off'");
  WiFiManagerParameter pTgChat("tg_chat", "Chat ID", g_cfg.tg_chat_id, sizeof(g_cfg.tg_chat_id) - 1,
                               "autocomplete='off'");
  wm.addParameter(&pTgSection);
  wm.addParameter(&pTgToken);
  wm.addParameter(&pTgChat);

  blinkLed(3, 120, 120);

  bool connected = false;
  while (true) {
    g_shouldSaveConfig = false;
    Serial.printf("[PORTAL] Wi-Fi '%s' password: %s\n", AP_NAME, portalApPassword()[0] ? portalApPassword() : "(open)");
    if (forcePortal) {
      diagLog("WIFI", "Starting forced config portal");
      connected = wm.startConfigPortal(AP_NAME, portalApPassword());
    } else {
      Serial.println(F("[WiFi] Running autoConnect..."));
      connected = wm.autoConnect(AP_NAME, portalApPassword());
    }
    if (!g_shouldSaveConfig) break;

    bool labelOk = applySensorLabel(pLabel.getValue());
    pLabel.setValue(g_cfg.sensor_label, sizeof(g_cfg.sensor_label) - 1);
    bool pwOk = setPortalPasswordFromForm(pBoardPw.getValue());
    setHouseCodeFromForm(pHouseCode.getValue());
    if (PIN_SUPPLY_SENSE != PIN_NONE) {
      setCapMode(strcmp(pCap.getValue(), "1") == 0);
      strlcpy(capAttrs, g_cfg.cap ? "type='checkbox' checked" : "type='checkbox'", sizeof(capAttrs));
      pCap.setValue("1", 1);
    }
    if (pTgToken.getValue()[0] != '\0' && !setTelegramToken(pTgToken.getValue())) {
      diagLog("CFG", "Telegram token rejected: wrong format");
    }
    if (pTgChat.getValue()[0] != '\0' && !setTelegramChat(pTgChat.getValue())) {
      diagLog("CFG", "Telegram chat ID rejected: wrong format");
    }
    saveConfig();
    if (labelOk && pwOk) break;
    if (labelOk) {
      strlcpy(labelNotice,
              "<div class='hint'><b>Пароль не сохранён:</b> от 8 символов, не из одинаковых.</div>",
              sizeof(labelNotice));
      forcePortal = true;
      continue;
    }

    diagLog("CFG", "Sensor label missing -> portal stays open");
    strlcpy(labelNotice,
            "<div class='hint'><b>Улица не сохранена:</b> укажите название улицы (от 3 символов), "
            "без номера дома.</div>",
            sizeof(labelNotice));
    forcePortal = true;
  }

  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);

  if (!connected && !g_provisioned) {
    diagLog("WIFI", "Setup window closed without Wi-Fi; a power cycle opens it again");
    WiFi.mode(WIFI_STA);
    g_lastVillageSuccessMs = millis();
    return;
  }

  if (!connected) {
    diagLog("WIFI", "Portal timeout/not connected -> reboot");
    Serial.flush();
    delay(1500);
    ESP.restart();
  }

  g_lastVillageSuccessMs = millis();
  g_wifiDisconnectedSinceMs = 0;
  startDiagServer();

  diagLog("WIFI", "Connected IP=%s", WiFi.localIP().toString().c_str());
}

// ============================================================================
// Channel 1: Village Bot API (POST /api/meter)
// ============================================================================
void ensureSensorSecret() {
  if (strlen(g_cfg.sensor_secret) == 32) return;
  uint32_t r0 = esp_random(), r1 = esp_random(), r2 = esp_random(), r3 = esp_random();
  snprintf(g_cfg.sensor_secret, sizeof(g_cfg.sensor_secret), "%08lx%08lx%08lx%08lx",
           static_cast<unsigned long>(r0), static_cast<unsigned long>(r1),
           static_cast<unsigned long>(r2), static_cast<unsigned long>(r3));
  saveConfig();
  diagLog("PAIR", "Generated personal sensor key");
}

bool sendToVillageBot(bool online) {
  if (!isVillageConfigured()) {
    g_lastVillageSuccessMs = millis();
    return true;
  }
  if (WiFi.status() != WL_CONNECTED) {
    g_villageFailCount++;
    g_lastVillageHttpCode = -100;
    strlcpy(g_lastVillageSslErr, "wifi_disconnected", sizeof(g_lastVillageSslErr));
    diagLog("VLG", "Skip send: WiFi down");
    return false;
  }

  prepareTlsClient(RENDER_ROOTS_PEM);

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setReuse(false);
  if (g_cfg.cap) {
    g_tlsClient.setHandshakeTimeout(online ? CAP_TLS_TIMEOUT_SEC : CAP_OFF_TLS_TIMEOUT_SEC);
    if (!online) {
      http.setTimeout(CAP_OFF_HTTP_TIMEOUT_MS);
      http.setConnectTimeout(CAP_OFF_HTTP_TIMEOUT_MS);
    }
  }

  if (!http.begin(g_tlsClient, g_villageUrl)) {
    g_villageFailCount++;
    g_lastVillageHttpCode = -101;
    strlcpy(g_lastVillageSslErr, "http_begin_failed", sizeof(g_lastVillageSslErr));
    releaseTlsClient();
    diagLog("VLG", "http.begin failed");
    return false;
  }

  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Meter-Token", activeVillageToken());
  if (g_cfg.sensor_secret[0] != '\0') http.addHeader("X-Sensor-Token", g_cfg.sensor_secret);

  JsonDocument doc;
  doc["online"] = online;
  doc["sensor_id"] = g_sensorId;
  doc["sensor_label"] = activeSensorLabel();
  doc["source"] = g_cfg.cap ? SENSOR_SOURCE_CAP : SENSOR_SOURCE;
  doc["fw_version"] = FW_VERSION;
  doc["glitch_count"] = g_mainsGlitchCount;
  doc["last_glitch_ms"] = g_lastGlitchMs;
  doc["board"] = BOARD_ID;
  doc["ota_channel"] = g_cfg.beta ? "beta" : "stable";
  doc["uptime_sec"] = static_cast<uint32_t>(esp_timer_get_time() / 1000000ULL);
  doc["reset_reason"] = g_bootResetReason;
  if (!g_cfg.cap) doc["pzem_ok"] = pzemOk();
  const bool sendPwAck = g_portalPwAck;
  if (sendPwAck) doc["portal_pw_ack"] = true;
  if (g_cfg.household_code[0] != '\0') doc["household_code"] = g_cfg.household_code;

  static char payload[METER_PAYLOAD_BYTES];
  size_t len = serializeJson(doc, payload, sizeof(payload));

  int code = http.POST(reinterpret_cast<uint8_t*>(payload), len);
  String respBody;
  if (code <= 0) {
    captureTlsError(g_lastVillageSslErr, sizeof(g_lastVillageSslErr));
  } else {
    g_lastVillageSslErr[0] = '\0';
    if (code >= 200 && code < 300) {
      respBody = http.getString();
    }
  }
  http.end();
  releaseTlsClient();

  g_lastVillageHttpCode = code;
  bool ok = (code >= 200 && code < 300);
  if (ok && sendPwAck) g_portalPwAck = false;
  if (ok) {
    g_villageOkCount++;
    g_authFailCount = 0;
    g_lastVillageSuccessMs = millis();
    diagLog("VLG", "POST on=%d -> %d (ok=%lu)", online ? 1 : 0, code, static_cast<unsigned long>(g_villageOkCount));
    markProvisioned();
    if (g_cfg.cap && !online) {
      if (g_capOffDelivered < 255) g_capOffDelivered++;
      WiFi.setSleep(true);  // the news is out: stretch the charge left for the repeats
    }

    if (respBody.length() > 0 && respBody.length() < 1024) {
      JsonDocument respDoc;
      if (!deserializeJson(respDoc, respBody)) {
        const char* otaVer = respDoc["ota_version"] | "";
        bool otaForce = respDoc["ota_force"] | false;
        g_logUploadAllowed = respDoc["log_upload"] | false;
        const char* pushedPw = respDoc["portal_password"] | "";
        if (pushedPw[0] != '\0') {
          applyPortalPassword(pushedPw);
          g_portalPwAck = true;
        }
        const char* houseVerdict = respDoc["household_code"] | "";
        if (houseVerdict[0] != '\0' && strcmp(houseVerdict, "retry") != 0) {
          g_cfg.household_code[0] = '\0';
          saveConfig();
          diagLog("CFG", "Household code result: %s", houseVerdict);
          g_telemetryLastSendMs = 0;
        }
        if (respDoc["setup_window"] | false) g_setupWindowRequested = true;
        if ((otaVer[0] != '\0' && isNewerVersion(otaVer, FW_VERSION)) || otaForce) {
          g_otaForceRequested = true;
          diagLog("OTA", "Server requested OTA (remote=%s force=%d)", otaVer, otaForce ? 1 : 0);
        }
      }
    }
  } else {
    g_villageFailCount++;
    if (code == 401) {
      if (++g_authFailCount >= AUTH_FAIL_REPAIR_COUNT) {
        g_needRepair = true;
        g_authFailCount = 0;
        diagLog("PAIR", "Repeated 401 -> requesting pairing again");
      }
    } else {
      g_authFailCount = 0;
    }
    diagLog("VLG", "FAIL on=%d -> %d ssl='%s' (fail=%lu)",
            online ? 1 : 0, code, g_lastVillageSslErr, static_cast<unsigned long>(g_villageFailCount));
  }
  return ok;
}

// ============================================================================
// Diagnostic log upload (POST /api/sensor-log), only when the server asks for it
// ============================================================================
static char g_logChunk[LOG_UPLOAD_CHUNK_BYTES + 1];

// Fills g_logChunk from the cursor without committing it. Routine heartbeat lines are skipped.
size_t readLogChunk(bool& inPrev, uint32_t& pos, bool& hasMore) {
  size_t len = 0;
  hasMore = false;
  g_logChunk[0] = '\0';
  while (true) {
    const char* path = inPrev ? DIAG_PREV_PATH : DIAG_LOG_PATH;
    File f;
    if (LittleFS.exists(path)) f = LittleFS.open(path, "r");
    size_t size = f ? f.size() : 0;
    if (pos > size) pos = 0;
    if (f && pos < size) {
      f.seek(pos);
      char line[240];
      while (f.available()) {
        size_t n = f.readBytesUntil('\n', line, sizeof(line) - 1);
        line[n] = '\0';
        if (n > 0 && strstr(line, "[VLG] POST on=") == nullptr) {
          if (len + n + 1 > LOG_UPLOAD_CHUNK_BYTES) {
            hasMore = true;
            f.close();
            return len;
          }
          memcpy(g_logChunk + len, line, n);
          len += n;
          g_logChunk[len++] = '\n';
          g_logChunk[len] = '\0';
        }
        pos = f.position();
        yield();
      }
    }
    if (f) f.close();
    if (!inPrev) return len;
    inPrev = false;
    pos = 0;
  }
}

bool postLogChunk() {
  prepareTlsClient(RENDER_ROOTS_PEM);
  HTTPClient http;
  http.setTimeout(LOG_UPLOAD_TIMEOUT_MS);
  http.setReuse(false);
  if (!http.begin(g_tlsClient, g_villageLogUrl)) {
    releaseTlsClient();
    return false;
  }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Meter-Token", activeVillageToken());
  if (g_cfg.sensor_secret[0] != '\0') http.addHeader("X-Sensor-Token", g_cfg.sensor_secret);

  char bootTag[5];
  snprintf(bootTag, sizeof(bootTag), "%04x", static_cast<unsigned int>(g_bootTag));
  String payload;
  {
    JsonDocument doc;
    doc["sensor_id"] = g_sensorId;
    doc["boot"] = bootTag;
    doc["uptime_sec"] = static_cast<uint32_t>(millis() / 1000UL);
    doc["lines"] = static_cast<const char*>(g_logChunk);
    serializeJson(doc, payload);
  }

  int code = http.POST(payload);
  http.end();
  releaseTlsClient();
  if (code >= 200 && code < 300) return true;
  if (!g_logUploadFailing) {
    diagLog("LOGUP", "FAIL -> %d", code);
  }
  return false;
}

void maybeUploadLogs() {
  if (!mainsKnown() || onBackupCharge()) return;
  if (!g_fsMounted || !g_logUploadAllowed || !isVillageConfigured()) return;
  if (g_villageLastFailed || g_villagePendingSend || g_candidateState != g_mainsState) return;
  uint32_t now = millis();
  if ((uint32_t)(now - g_lastLogUploadMs) < g_logUploadWaitMs) return;
  if (!g_mainsState && g_mainsOffSinceMs != 0 &&
      (uint32_t)(now - g_mainsOffSinceMs) < OFF_BURST_DURATION_MS) return;
  // Never let an upload push back the next heartbeat.
  if ((uint32_t)(now - g_lastVillageAttemptMs) >= villageHeartbeatMs() - LOG_UPLOAD_TIMEOUT_MS * 2) return;
  if (WiFi.status() != WL_CONNECTED || ESP.getFreeHeap() < MIN_OTA_FREE_HEAP_BYTES) return;

  g_lastLogUploadMs = now;
  bool inPrev = g_logCursorInPrev;
  uint32_t pos = g_logCursorPos;
  bool hasMore = false;
  if (readLogChunk(inPrev, pos, hasMore) == 0) {
    g_logCursorInPrev = inPrev;
    g_logCursorPos = pos;
    g_logUploadWaitMs = LOG_UPLOAD_INTERVAL_MS;
    return;
  }

  bool ok = postLogChunk();
  g_logUploadFailing = !ok;
  if (ok) {
    g_logCursorInPrev = inPrev;
    g_logCursorPos = pos;
    saveLogCursor();
  }
  g_logUploadWaitMs = (ok && hasMore) ? LOG_UPLOAD_BACKLOG_MS : LOG_UPLOAD_INTERVAL_MS;
}

// Rounds to the meter resolution and bounds the value, so JSON never gets NAN/Inf or an exponent.
float pzemField(float x, float scale, float maxValue) {
  if (!isfinite(x)) return 0.0f;
  return constrain(roundf(x * scale) / scale, 0.0f, maxValue);
}

void pollPzem(bool force = false) {
  if (g_pzem == nullptr || g_cfg.cap) return;
  uint32_t now = millis();
  uint32_t wait = pzemOk() ? PZEM_POLL_MS : PZEM_SILENT_POLL_MS;
  if (!force && g_pzemLastPollMs != 0 && (uint32_t)(now - g_pzemLastPollMs) < wait) return;
  g_pzemLastPollMs = now ? now : 1;

  // voltage() runs the Modbus read; the other getters return the same frame from the library cache.
  // After a failed read that cache still holds the previous frame, so the first NAN ends the poll.
  // The library reads exactly 25 bytes after its request; stray bytes (power-up noise, a late partial reply)
  // would shift every later frame and fail CRC forever. Drop them first; bounded by the UART RX buffer.
  for (int n = Serial1.available(); n > 0; n--) Serial1.read();

  PzemReading r = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  r.v = g_pzem->voltage();
  bool ok = isfinite(r.v);
  if (ok) {
    r.i = g_pzem->current();
    r.p = g_pzem->power();
    r.e = g_pzem->energy();
    r.f = g_pzem->frequency();
    r.pf = g_pzem->pf();
    ok = isfinite(r.i) && isfinite(r.p) && isfinite(r.e) && isfinite(r.f) && isfinite(r.pf);
  }

  if (ok) {
    r.v = pzemField(r.v, 10.0f, TELEMETRY_MAX_VOLTS);
    r.i = pzemField(r.i, 1000.0f, PZEM_MAX_AMPS);
    r.p = pzemField(r.p, 10.0f, PZEM_MAX_WATTS);
    r.e = pzemField(r.e, 1000.0f, PZEM_MAX_KWH);
    r.f = pzemField(r.f, 10.0f, PZEM_MAX_HZ);
    r.pf = pzemField(r.pf, 100.0f, PZEM_MAX_PF);
    g_pzemLast = r;
    g_pzemLastOkMs = millis();
    if (g_pzemLastOkMs == 0) g_pzemLastOkMs = 1;
    g_pzemReadSeq++;
    g_pzemOkCount++;
    g_pzemFailStreak = 0;
    g_pzemLastReadOk = true;
  } else {
    g_pzemFailCount++;
    if (g_pzemFailStreak < 255) g_pzemFailStreak++;
    g_pzemLastReadOk = false;
  }

  bool okNow = pzemOk();
  if (okNow != g_pzemLoggedOk) {
    g_pzemLoggedOk = okNow;
    if (okNow) {
      diagLog("PZEM", "Reply %.1fV %.3fA %.1fW %.1fHz", g_pzemLast.v, g_pzemLast.i, g_pzemLast.p, g_pzemLast.f);
    } else {
      diagLog("PZEM", "Silent: %u failed reads in a row", static_cast<unsigned int>(g_pzemFailStreak));
    }
  }
}

// One sample per new PZEM reply. A silent PZEM (mains off) adds nothing.
void sampleTelemetry() {
  uint32_t now = millis();
  if (g_telemetryLastSampleMs != 0 && (uint32_t)(now - g_telemetryLastSampleMs) < TELEMETRY_SAMPLE_MS) return;
  time_t epoch = time(nullptr);
  if (epoch < TLS_MIN_VALID_EPOCH) return;
  if (!pzemOk() || g_pzemReadSeq == g_telemetryPzemSeq) return;
  g_telemetryLastSampleMs = now ? now : 1;
  g_telemetryPzemSeq = g_pzemReadSeq;
  if (g_telemetryCount > 0 && g_telemetry[g_telemetryCount - 1].t == static_cast<uint32_t>(epoch)) return;
  if (g_telemetryCount == TELEMETRY_CAPACITY) {
    g_telemetryCount--;
    memmove(g_telemetry, g_telemetry + 1, g_telemetryCount * sizeof(g_telemetry[0]));
  }
  TelemetrySample& s = g_telemetry[g_telemetryCount];
  s.t = static_cast<uint32_t>(epoch);
  s.v = g_pzemLast.v;
  s.i = g_pzemLast.i;
  s.p = g_pzemLast.p;
  s.e = g_pzemLast.e;
  s.f = g_pzemLast.f;
  s.pf = g_pzemLast.pf;
  g_telemetryCount++;
}

int postTelemetry(uint32_t* nextIntervalSec) {
  prepareTlsClient(RENDER_ROOTS_PEM);
  HTTPClient http;
  http.setTimeout(LOG_UPLOAD_TIMEOUT_MS);
  http.setReuse(false);
  if (!http.begin(g_tlsClient, g_villageTelemetryUrl)) {
    releaseTlsClient();
    return -101;
  }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Meter-Token", activeVillageToken());
  http.addHeader("X-Sensor-Token", g_cfg.sensor_secret);

  String payload;
  {
    JsonDocument doc;
    doc["sensor_id"] = g_sensorId;
    doc["fw_version"] = FW_VERSION;
    JsonArray samples = doc["samples"].to<JsonArray>();
    for (uint8_t n = 0; n < g_telemetryCount; n++) {
      const TelemetrySample& s = g_telemetry[n];
      JsonObject sample = samples.add<JsonObject>();
      sample["t"] = s.t;
      sample["v"] = s.v;
      sample["i"] = s.i;
      sample["p"] = s.p;
      sample["e"] = s.e;
      sample["f"] = s.f;
      sample["pf"] = s.pf;
    }
    if (doc.overflowed() || !payload.reserve(measureJson(doc) + 1)) {
      http.end();
      releaseTlsClient();
      return -102;
    }
    serializeJson(doc, payload);
  }

  int code = http.POST(payload);
  if (code == HTTP_CODE_OK) {
    JsonDocument response;
    if (!deserializeJson(response, http.getString())) {
      *nextIntervalSec = response["next_interval_sec"] | TELEMETRY_DEFAULT_SEC;
    }
  }
  http.end();
  releaseTlsClient();
  return code;
}

void maybeSendTelemetry() {
  if (g_telemetryCount == 0 || !isVillageConfigured() || g_needRepair || g_cfg.sensor_secret[0] == '\0') return;
  if (g_villageOkCount == 0 || g_villageLastFailed || g_villagePendingSend || g_candidateState != g_mainsState) return;
  uint32_t now = millis();
  if (g_telemetryLastSendMs != 0 && (uint32_t)(now - g_telemetryLastSendMs) < g_telemetryWaitMs) return;
  if (!g_mainsState && g_mainsOffSinceMs != 0 &&
      (uint32_t)(now - g_mainsOffSinceMs) < OFF_BURST_DURATION_MS) return;
  if ((uint32_t)(now - g_lastVillageAttemptMs) >= HEARTBEAT_MS - LOG_UPLOAD_TIMEOUT_MS * 2) return;
  if (WiFi.status() != WL_CONNECTED || ESP.getFreeHeap() < MIN_OTA_FREE_HEAP_BYTES) return;

  uint32_t nextIntervalSec = TELEMETRY_DEFAULT_SEC;
  int code = postTelemetry(&nextIntervalSec);
  g_telemetryLastSendMs = millis();
  if (g_telemetryLastSendMs == 0) g_telemetryLastSendMs = 1;
  g_telemetryWaitMs = TELEMETRY_DEFAULT_SEC * 1000UL;
  if (code == HTTP_CODE_OK) {
    g_telemetryOkCount++;
    g_telemetryCount = 0;
    g_telemetryWaitMs = constrain(nextIntervalSec, TELEMETRY_MIN_SEC, TELEMETRY_MAX_SEC) * 1000UL;
  } else if (code == 409 || code == 422) {
    g_telemetryCount = 0;
    g_telemetryWaitMs = TELEMETRY_UNCLAIMED_RETRY_MS;
  } else if (code == 401 || code == 403 || code == 404 || code == 503) {
    g_telemetryCount = 0;
    g_telemetryWaitMs = TELEMETRY_DENIED_RETRY_MS;
  }
  if (code != g_telemetryHttpCode) diagLog("TELE", "telemetry upload -> %d", code);
  g_telemetryHttpCode = code;
}

bool requestVillagePairing() {
  if (WiFi.status() != WL_CONNECTED) return false;
  if (ESP.getFreeHeap() < MIN_FREE_HEAP_BYTES) return false;

  prepareTlsClient(RENDER_ROOTS_PEM);
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setReuse(false);

  if (!http.begin(g_tlsClient, g_villagePairUrl)) {
    releaseTlsClient();
    return false;
  }

  http.addHeader("Content-Type", "application/json");
  JsonDocument doc;
  doc["sensor_id"] = g_sensorId;
  doc["sensor_label"] = activeSensorLabel();
  doc["fw_version"] = FW_VERSION;
  doc["pair_nonce"] = g_cfg.sensor_secret;

  char body[256];
  size_t len = serializeJson(doc, body, sizeof(body));
  int code = http.POST(reinterpret_cast<uint8_t*>(body), len);

  bool paired = false;
  if (code == HTTP_CODE_OK) {
    String resp = http.getString();
    JsonDocument respDoc;
    if (!deserializeJson(respDoc, resp)) {
      const char* tok = respDoc["village_token"] | "";
      if (tok[0] != '\0' && strlen(tok) < sizeof(g_cfg.village_token)) {
        strlcpy(g_cfg.village_token, tok, sizeof(g_cfg.village_token));
        saveConfig();
        paired = true;
        g_needRepair = false;
        g_authFailCount = 0;
        markProvisioned();
        diagLog("PAIR", "Token received and saved to /config.json");
      }
    }
  } else {
    diagLog("PAIR", "HTTP %d", code);
  }

  http.end();
  releaseTlsClient();
  return paired;
}

// ============================================================================
// Channel 2: Personal Telegram Bot (optional: events, live voltage, voltage alarm)
// ============================================================================
bool telegramRequest(const char* method, const char* htmlText, int32_t editMessageId, bool silent,
                     int32_t* sentMessageId) {
  if (!isTelegramConfigured() || !htmlText || htmlText[0] == '\0') {
    return true;
  }
  if (WiFi.status() != WL_CONNECTED) {
    g_tgFailCount++;
    g_lastTgHttpCode = -100;
    strlcpy(g_lastTgSslErr, "wifi_disconnected", sizeof(g_lastTgSslErr));
    diagLog("TG", "Skip send: WiFi down");
    return false;
  }

  prepareTlsClient(TELEGRAM_ROOTS_PEM);

  char url[180];
  snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/%s", g_cfg.tg_bot_token, method);

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setReuse(false);

  if (!http.begin(g_tlsClient, url)) {
    g_tgFailCount++;
    g_lastTgHttpCode = -101;
    strlcpy(g_lastTgSslErr, "http_begin_failed", sizeof(g_lastTgSslErr));
    releaseTlsClient();
    diagLog("TG", "http.begin failed");
    return false;
  }

  http.addHeader("Content-Type", "application/json");

  JsonDocument doc;
  doc["chat_id"] = g_cfg.tg_chat_id;
  doc["text"] = htmlText;
  doc["parse_mode"] = "HTML";
  doc["disable_web_page_preview"] = true;
  if (editMessageId != 0) doc["message_id"] = editMessageId;
  if (silent) doc["disable_notification"] = true;

  char payload[768];
  size_t len = serializeJson(doc, payload, sizeof(payload));
  if (len == 0 || len >= sizeof(payload) - 1) {
    http.end();
    releaseTlsClient();
    g_tgFailCount++;
    g_lastTgHttpCode = -102;
    strlcpy(g_lastTgSslErr, "payload_overflow", sizeof(g_lastTgSslErr));
    diagLog("TG", "Payload overflow");
    return false;
  }

  int code = http.POST(reinterpret_cast<uint8_t*>(payload), len);
  if (code <= 0) {
    captureTlsError(g_lastTgSslErr, sizeof(g_lastTgSslErr));
  } else {
    g_lastTgSslErr[0] = '\0';
  }
  if (sentMessageId && code >= 200 && code < 300) {
    JsonDocument filter;
    filter["result"]["message_id"] = true;
    JsonDocument response;
    if (!deserializeJson(response, http.getString(), DeserializationOption::Filter(filter))) {
      *sentMessageId = response["result"]["message_id"] | 0;
    }
  }
  http.end();
  releaseTlsClient();

  g_lastTgHttpCode = code;
  bool ok = (code >= 200 && code < 300);
  if (ok) {
    g_tgOkCount++;
    if (!silent) diagLog("TG", "%s -> %d", method, code);
  } else {
    g_tgFailCount++;
    if (!silent || !g_tgLiveFailing) diagLog("TG", "%s FAIL -> %d ssl='%s'", method, code, g_lastTgSslErr);
  }
  return ok;
}

bool sendTelegramMessage(const char* htmlText) {
  return telegramRequest("sendMessage", htmlText, 0, false, nullptr);
}

void notifyPersonalBoot(bool online) {
  if (!isTelegramConfigured()) return;

  char escapedLabel[128];
  escapeHtmlToBuf(activeSensorLabel(), escapedLabel, sizeof(escapedLabel));

  char resetLine[128] = "";
  if (isAbnormalReset()) {
    char escReason[64];
    escapeHtmlToBuf(g_bootResetReason, escReason, sizeof(escReason));
    snprintf(resetLine, sizeof(resetLine), "\n⚠️ Причина рестарта: <code>%s</code>", escReason);
  }

  char msg[480];
  snprintf(msg, sizeof(msg),
           "🔌 <b>Датчик запущен</b>\n"
           "📍 Точка: <b>%s</b> (<code>%s</code>)\n"
           "⚡ Сеть 220 В: <b>%s</b>\n"
           "📶 Wi-Fi RSSI: %d dBm\n"
           "📦 Прошивка: <code>v%s</code>\n"
           "🩺 Логи (в локальной сети): http://%s/diag%s",
           escapedLabel,
           g_sensorId,
           online ? "ЕСТЬ" : "НЕТ",
           static_cast<int>(WiFi.RSSI()),
           FW_VERSION,
           WiFi.localIP().toString().c_str(),
           resetLine);

  sendTelegramMessage(msg);
}

void notifyPersonalStatusChange(bool online) {
  if (!isTelegramConfigured()) return;
  g_tgLiveForce = true;

  char escapedLabel[128];
  escapeHtmlToBuf(activeSensorLabel(), escapedLabel, sizeof(escapedLabel));

  char msg[320];
  snprintf(msg, sizeof(msg),
           "%s\n📍 Точка: <b>%s</b> (<code>%s</code>)",
           online ? "⚡ <b>Свет ПОЯВИЛСЯ</b>" : "🌑 <b>Свет ПРОПАЛ</b>",
           escapedLabel,
           g_sensorId);

  sendTelegramMessage(msg);
}

// ============================================================================
// Live voltage message and voltage alarm
// ============================================================================
void formatTelegramLive(char* msg, size_t size) {
  char escapedLabel[128];
  escapeHtmlToBuf(activeSensorLabel(), escapedLabel, sizeof(escapedLabel));

  char clockText[12] = "--:--:--";
  time_t now = time(nullptr);
  if (now >= TLS_MIN_VALID_EPOCH) {
    struct tm local;
    localtime_r(&now, &local);
    strftime(clockText, sizeof(clockText), "%H:%M:%S", &local);
  }

  float volts = mainsVolts();
  char voltsLine[128];
  if (!g_mainsState) {
    snprintf(voltsLine, sizeof(voltsLine), "🌑 <b>Сети нет</b>");
  } else if (g_cfg.cap) {
    snprintf(voltsLine, sizeof(voltsLine), "⚡ <b>Сеть есть</b>");
  } else if (volts <= 0.0f) {
    snprintf(voltsLine, sizeof(voltsLine), "⚡ Сеть есть, вольтметр не даёт сигнала");
  } else {
    const char* mark = g_voltsZone < 0 ? " ⚠️ низкое" : (g_voltsZone > 0 ? " ⚠️ высокое" : "");
    snprintf(voltsLine, sizeof(voltsLine), "⚡ Напряжение: <b>%.0f В</b>%s", volts, mark);
  }

  snprintf(msg, size, "%s\n📍 %s\n🕒 %s", voltsLine, escapedLabel, clockText);
}

void updateTelegramLive() {
  if (!mainsKnown() || onBackupCharge()) return;
  if (g_cfg.tg_live_sec == 0 || !isTelegramConfigured() || WiFi.status() != WL_CONNECTED) return;
  uint32_t interval = g_tgLiveFailing ? TG_LIVE_RETRY_MS : g_cfg.tg_live_sec * 1000UL;
  bool forced = g_tgLiveForce && !g_tgLiveFailing;
  if (!forced && g_tgLiveLastMs != 0 && (uint32_t)(millis() - g_tgLiveLastMs) < interval) return;
  if (ESP.getFreeHeap() < MIN_OTA_FREE_HEAP_BYTES) return;

  char msg[384];
  formatTelegramLive(msg, sizeof(msg));

  bool ok = false;
  if (g_cfg.tg_live_msg_id != 0) {
    ok = telegramRequest("editMessageText", msg, g_cfg.tg_live_msg_id, true, nullptr);
    if (!ok && g_lastTgHttpCode == 400) g_cfg.tg_live_msg_id = 0;
  }
  if (!ok && g_cfg.tg_live_msg_id == 0) {
    int32_t sentId = 0;
    ok = telegramRequest("sendMessage", msg, 0, true, &sentId);
    if (ok && sentId != 0) {
      g_cfg.tg_live_msg_id = sentId;
      saveConfig();
    }
  }

  g_tgLiveFailing = !ok;
  g_tgLiveForce = false;
  g_tgLiveLastMs = millis();
  if (g_tgLiveLastMs == 0) g_tgLiveLastMs = 1;
}

void checkVoltageAlarm() {
  if (!g_mainsState || g_cfg.volts_high <= g_cfg.volts_low) {
    g_voltsZone = 0;
    g_voltsPendingZone = 0;
    return;
  }
  float volts = mainsVolts();
  if (volts <= 0.0f) {
    g_voltsPendingZone = g_voltsZone;
    return;
  }

  int8_t zone = g_voltsZone;
  if (volts < g_cfg.volts_low) {
    zone = -1;
  } else if (volts > g_cfg.volts_high) {
    zone = 1;
  } else if (volts >= g_cfg.volts_low + VOLTS_ALARM_HYSTERESIS && volts <= g_cfg.volts_high - VOLTS_ALARM_HYSTERESIS) {
    zone = 0;
  }

  if (zone == g_voltsZone) {
    g_voltsPendingZone = zone;
    return;
  }
  if (zone != g_voltsPendingZone) {
    g_voltsPendingZone = zone;
    g_voltsPendingSinceMs = millis();
    return;
  }
  if ((uint32_t)(millis() - g_voltsPendingSinceMs) < VOLTS_ALARM_CONFIRM_MS) return;

  g_voltsZone = zone;
  g_tgLiveForce = true;
  diagLog("VOLT", "zone=%d volts=%.0f", static_cast<int>(zone), volts);
  if (!isTelegramConfigured()) return;

  char escapedLabel[128];
  escapeHtmlToBuf(activeSensorLabel(), escapedLabel, sizeof(escapedLabel));
  const char* title = zone < 0 ? "⚠️ <b>Напряжение НИЗКОЕ</b>"
                               : (zone > 0 ? "⚠️ <b>Напряжение ВЫСОКОЕ</b>" : "✅ <b>Напряжение в норме</b>");
  char msg[320];
  snprintf(msg, sizeof(msg), "%s: %.0f В\n📍 %s", title, volts, escapedLabel);
  sendTelegramMessage(msg);
}

// ============================================================================
// Pull-OTA Update from GitHub (streamed via Update)
// ============================================================================
void onOtaProgress(int cur, int total) {
  static uint32_t lastToggle = 0;
  static bool ledState = false;
  uint32_t now = millis();
  if ((uint32_t)(now - lastToggle) >= 120) {
    lastToggle = now;
    ledState = !ledState;
    setLed(ledState);
  }
  (void)cur;
  (void)total;
}

static const size_t OTA_SIG_LEN = 256;

bool fetchOtaSignature(uint8_t* sig) {
  char url[176];
  snprintf(url, sizeof(url), "%s.sig", g_otaBinUrl);
  prepareOtaTlsClient();
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.useHTTP10(true);
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  bool ok = false;
  int code = 0;
  if (http.begin(g_tlsClient, url)) {
    code = http.GET();
    if (code == HTTP_CODE_OK) {
      WiFiClient* s = http.getStreamPtr();
      if (s) {
        s->setTimeout(5000);
        ok = s->readBytes(sig, OTA_SIG_LEN) == OTA_SIG_LEN;
      }
    }
    http.end();
  }
  releaseTlsClient();
  if (!ok) diagLog("OTA", "Signature download failed (HTTP %d)", code);
  return ok;
}

bool bytesContainBoardTag(const uint8_t* data, size_t len) {
  for (size_t i = 0; i + BOARD_TAG_LEN <= len; i++) {
    if (data[i] == static_cast<uint8_t>(g_boardTag[0]) && memcmp(data + i, g_boardTag, BOARD_TAG_LEN) == 0) return true;
  }
  return false;
}

bool verifyOtaSignature(const uint8_t* hash32, const uint8_t* sig) {
  if (OTA_PUBKEY_PEM[0] == '\0') return false;
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  bool ok = mbedtls_pk_parse_public_key(&pk, reinterpret_cast<const unsigned char*>(OTA_PUBKEY_PEM), strlen(OTA_PUBKEY_PEM) + 1) == 0 &&
            mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash32, 32, sig, OTA_SIG_LEN) == 0;
  mbedtls_pk_free(&pk);
  return ok;
}

// Keep a new image unconfirmed until it proves it can fetch the next update; any reset before that restores the old one.
extern "C" bool verifyRollbackLater() {
  return true;
}

bool g_otaPendingVerify = false;

void detectPendingImage() {
  esp_ota_img_states_t state;
  g_otaPendingVerify = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
                       state == ESP_OTA_IMG_PENDING_VERIFY;
}

void confirmRunningImage() {
  if (!g_otaPendingVerify) return;
  if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) return;
  g_otaPendingVerify = false;
  Preferences prefs;
  if (prefs.begin("ota", false)) {
    prefs.clear();
    prefs.end();
  }
  diagLog("OTA", "Image v%s confirmed", FW_VERSION);
}

uint8_t otaAttempts(const char* version) {
  Preferences prefs;
  if (!prefs.begin("ota", false)) return 0;
  uint8_t n = prefs.getString("ver", "") == version ? prefs.getUChar("n", 0) : 0;
  prefs.end();
  return n;
}

void rememberOtaAttempt(const char* version) {
  uint8_t n = otaAttempts(version);
  Preferences prefs;
  if (!prefs.begin("ota", false)) return;
  prefs.putString("ver", version);
  prefs.putUChar("n", n + 1);
  prefs.end();
}

void checkAndApplyOta() {
  if (WiFi.status() != WL_CONNECTED) {
    diagLog("OTA", "Skip: WiFi down");
    return;
  }

  stopDiagServer();
  releaseTlsClient();

  uint32_t freeHeap = ESP.getFreeHeap();
  diagLog("OTA", "Check v%s", FW_VERSION);

  if (freeHeap < MIN_OTA_FREE_HEAP_BYTES) {
    diagLog("OTA", "Skip: low heap (%u < %u)",
            static_cast<unsigned int>(freeHeap), static_cast<unsigned int>(MIN_OTA_FREE_HEAP_BYTES));
    startDiagServer();
    return;
  }

  prepareOtaTlsClient();

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.useHTTP10(true);
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  if (!http.begin(g_tlsClient, g_otaVersionUrl)) {
    diagLog("OTA", "Version http.begin failed");
    releaseTlsClient();
    startDiagServer();
    return;
  }

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    char sslErr[64] = "";
    if (code <= 0) captureTlsError(sslErr, sizeof(sslErr));
    http.end();
    releaseTlsClient();
    diagLog("OTA", "Version HTTP %d ssl='%s'", code, sslErr);
    startDiagServer();
    return;
  }

  char remoteVer[32] = "";
  WiFiClient* stream = http.getStreamPtr();
  if (stream) {
    size_t idx = 0;
    uint32_t readStart = millis();
    while ((http.connected() || stream->available()) &&
           idx < sizeof(remoteVer) - 1 &&
           (uint32_t)(millis() - readStart) < 3000) {
      while (stream->available() && idx < sizeof(remoteVer) - 1) {
        remoteVer[idx++] = static_cast<char>(stream->read());
      }
      delay(1);
      yield();
    }
    remoteVer[idx] = '\0';
  }
  http.end();
  releaseTlsClient();

  trimInPlace(remoteVer);

  if (!isValidSemver(remoteVer)) {
    diagLog("OTA", "Invalid version='%s'", remoteVer);
    startDiagServer();
    return;
  }

  confirmRunningImage();

  if (!isNewerVersion(remoteVer, FW_VERSION)) {
    diagLog("OTA", "Up to date (local=v%s, remote=v%s)", FW_VERSION, remoteVer);
    startDiagServer();
    return;
  }

  diagLog("OTA", "New version v%s -> v%s", FW_VERSION, remoteVer);
  if (otaAttempts(remoteVer) >= OTA_MAX_ATTEMPTS) {
    diagLog("OTA", "Skip v%s: it was rolled back %u times", remoteVer, static_cast<unsigned int>(OTA_MAX_ATTEMPTS));
    startDiagServer();
    return;
  }

  releaseTlsClient();

  freeHeap = ESP.getFreeHeap();
  if (freeHeap < MIN_OTA_FREE_HEAP_BYTES) {
    diagLog("OTA", "Abort download: low heap (%u)", static_cast<unsigned int>(freeHeap));
    startDiagServer();
    return;
  }

  uint8_t otaSig[OTA_SIG_LEN];
  if (OTA_PUBKEY_PEM[0] == '\0') {
    diagLog("OTA", "Refused: no OTA public key in firmware");
    startDiagServer();
    return;
  }
  if (!fetchOtaSignature(otaSig)) {
    startDiagServer();
    return;
  }

  WiFi.setSleep(false);
  prepareOtaTlsClient();

  int errCode = 0;
  char errMsg[96] = "";
  bool otaOk = false;

  mbedtls_md_context_t otaMd;
  mbedtls_md_init(&otaMd);
  mbedtls_md_setup(&otaMd, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
  mbedtls_md_starts(&otaMd);
  mbedtls_md_update(&otaMd, reinterpret_cast<const unsigned char*>(remoteVer), strlen(remoteVer));
  mbedtls_md_update(&otaMd, reinterpret_cast<const unsigned char*>("\n"), 1);

  HTTPClient otaHttp;
  otaHttp.setTimeout(30000);
  otaHttp.useHTTP10(true);
  otaHttp.setReuse(false);
  otaHttp.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  if (!otaHttp.begin(g_tlsClient, g_otaBinUrl)) {
    errCode = -1;
    strlcpy(errMsg, "http.begin failed", sizeof(errMsg));
  } else {
    int code = otaHttp.GET();
    if (code != HTTP_CODE_OK) {
      errCode = code;
      snprintf(errMsg, sizeof(errMsg), "HTTP %d", code);
    } else {
      int total = otaHttp.getSize();
      if (total <= 0 || !Update.begin(static_cast<size_t>(total), U_FLASH)) {
        errCode = -2;
        snprintf(errMsg, sizeof(errMsg), "Update.begin failed (%d)", total);
      } else {
        WiFiClient* binStream = otaHttp.getStreamPtr();
        static constexpr int OTA_CHUNK = 1024;
        static constexpr size_t TAG_KEEP = BOARD_TAG_LEN - 1;
        uint8_t buf[TAG_KEEP + OTA_CHUNK];
        uint8_t* chunk = buf + TAG_KEEP;
        size_t tagCarry = 0;
        bool tagFound = false;
        int written = 0;
        uint32_t lastByteMs = millis();

        if (!binStream) {
          errCode = -5;
          strlcpy(errMsg, "Null stream", sizeof(errMsg));
        }

        while (binStream && written < total) {
          delay(1);
          yield();
          int avail = binStream->available();
          if (avail > 0) {
            int toRead = (avail > OTA_CHUNK) ? OTA_CHUNK : avail;
            if (toRead > total - written) toRead = total - written;
            int n = binStream->read(chunk, toRead);
            if (n > 0) {
              if (Update.write(chunk, n) != static_cast<size_t>(n)) {
                errCode = -3;
                strlcpy(errMsg, "Flash write error", sizeof(errMsg));
                break;
              }
              mbedtls_md_update(&otaMd, chunk, n);
              if (!tagFound) {
                uint8_t* scan = chunk - tagCarry;
                size_t scanLen = tagCarry + static_cast<size_t>(n);
                tagFound = bytesContainBoardTag(scan, scanLen);
                size_t keep = (scanLen < TAG_KEEP) ? scanLen : TAG_KEEP;
                memmove(chunk - keep, scan + scanLen - keep, keep);
                tagCarry = keep;
              }
              written += n;
              lastByteMs = millis();
              onOtaProgress(written, total);
              continue;
            }
          }
          if (!otaHttp.connected() && binStream->available() == 0) {
            errCode = -5;
            strlcpy(errMsg, "Connection lost mid-stream", sizeof(errMsg));
            break;
          }
          if ((uint32_t)(millis() - lastByteMs) >= 30000) {
            errCode = 6;
            strlcpy(errMsg, "Stream Read Timeout (30s)", sizeof(errMsg));
            break;
          }
          delay(2);
        }

        bool sigOk = false;
        if (errCode == 0 && written == total) {
          uint8_t digest[32];
          mbedtls_md_finish(&otaMd, digest);
          sigOk = verifyOtaSignature(digest, otaSig);
          if (!sigOk) {
            errCode = -7;
            strlcpy(errMsg, "Signature invalid", sizeof(errMsg));
          } else if (!tagFound) {
            errCode = -8;
            snprintf(errMsg, sizeof(errMsg), "Image is not for this board (no %s)", g_boardTag);
            diagLog("OTA", "Refused v%s: image has no %s marker", remoteVer, g_boardTag);
          }
        }
        if (sigOk && tagFound && Update.end(true)) {
          otaOk = true;
        } else if (errCode == 0) {
          errCode = -4;
          snprintf(errMsg, sizeof(errMsg), "Update.end failed (%d/%d)", written, total);
        }
        if (!otaOk) {
          Update.abort();
        }
      }
    }
    otaHttp.end();
  }

  mbedtls_md_free(&otaMd);
  releaseTlsClient();
  WiFi.setSleep(false);

  if (otaOk) {
    diagLog("OTA", "Update v%s OK -> rebooting", remoteVer);
    rememberOtaAttempt(remoteVer);
    Serial.flush();
    delay(500);
    ESP.restart();
    return;
  }

  if (errCode != 0) {
    char escapedErr[128];
    escapeHtmlToBuf(errMsg, escapedErr, sizeof(escapedErr));

    diagLog("OTA", "Update failed (%d): %s", errCode, escapedErr);
    showStatusLed();

    if (isTelegramConfigured()) {
      char msg[320];
      snprintf(msg, sizeof(msg),
               "⚠️ <b>Ошибка OTA-обновления</b>\n"
               "Код: <code>%d</code>\n%s",
               errCode, escapedErr);
      sendTelegramMessage(msg);
    }
  }

  startDiagServer();
}

// ============================================================================
// Software Watchdog (Heap & Village Delivery Health)
// ============================================================================
void checkSystemHealth() {
  if (onBackupCharge()) return;  // a restart would burn the charge left; it lasts 30 sec at most
  if (g_otaPendingVerify && millis() >= OTA_CONFIRM_DEADLINE_MS) {
    diagLog("OTA", "Image not confirmed in time -> restart to roll back");
    Serial.flush();
    delay(200);
    ESP.restart();
  }
  updateHeapStats();
  uint32_t freeHeap = ESP.getFreeHeap();

  if (freeHeap < MIN_FREE_HEAP_BYTES) {
    diagLog("WDT", "Low heap (%u < %u) -> restart",
            static_cast<unsigned int>(freeHeap), static_cast<unsigned int>(MIN_FREE_HEAP_BYTES));
    Serial.flush();
    delay(200);
    ESP.restart();
  }

  if (WiFi.status() == WL_CONNECTED) {
    g_wifiDisconnectedSinceMs = 0;
    if (offlineRestartCount() != 0) setOfflineRestartCount(0);
  } else {
    uint32_t now = millis();
    if (g_wifiDisconnectedSinceMs == 0) {
      g_wifiDisconnectedSinceMs = now ? now : 1;
    } else if (g_provisioned && (uint32_t)(now - g_wifiDisconnectedSinceMs) >= WIFI_DISCONNECT_RESTART_MS) {
      setOfflineRestartCount(offlineRestartCount() + 1);
      diagLog("WDT", "WiFi disconnected for %lu ms -> restart",
              static_cast<unsigned long>((uint32_t)(now - g_wifiDisconnectedSinceMs)));
      Serial.flush();
      delay(200);
      ESP.restart();
    }
  }

  if (isVillageConfigured() && !g_needRepair && g_lastVillageHttpCode != 403 && WiFi.status() == WL_CONNECTED) {
    uint32_t sinceOk = (uint32_t)(millis() - g_lastVillageSuccessMs);
    if (sinceOk >= VILLAGE_STALE_RESTART_MS) {
      diagLog("WDT", "No village OK for %lu ms -> restart", static_cast<unsigned long>(sinceOk));
      Serial.flush();
      delay(200);
      ESP.restart();
    }
  }
}

// ============================================================================
// Reset button: hold 5 sec and release -> portal, hold 15 sec and release -> factory reset
// ============================================================================
void handleResetButton() {
  uint8_t action = pollResetButton();
  if (action == 2) {
    factoryReset();
  } else if (action == 1) {
    diagLog("CFG", "5s hold -> opening config portal");
    runConfigPortal(true, defaultPortalTimeoutSec());
    g_villagePendingSend = true;
  }
}

// ============================================================================
// Setup & Main Loop
// ============================================================================
void handleSetupWindowRequest() {
  if (g_serialPortalRequested) {
    g_serialPortalRequested = false;
    runConfigPortal(true, SETUP_WINDOW_MS / 1000UL);
    g_villagePendingSend = true;
    return;
  }
  if (!g_setupWindowRequested) return;
  g_setupWindowRequested = false;
  if (!g_provisioned) return;
  diagLog("CFG", "Setup window requested from the bot -> opening config portal");
  runConfigPortal(true, SETUP_WINDOW_MS / 1000UL);
  g_villagePendingSend = true;
}

// Deep sleep keeps the charge for the next outage and ends in a clean boot when 5 V returns.
// Without it the board would run down into a brown-out restart loop.
void enterBackupSleep(const char* why) {
#if defined(CONFIG_IDF_TARGET_ESP32C3)
  diagLog("CAP", "Sleep until 5 V is back: %s", why);
  stopDiagServer();
  releaseTlsClient();
  if (g_ledTimer != nullptr) esp_timer_stop(g_ledTimer);
  setLed(false);
  WiFi.mode(WIFI_OFF);
  Serial.flush();
  if (digitalRead(PIN_SUPPLY_SENSE) == HIGH) ESP.restart();
  esp_deep_sleep_enable_gpio_wakeup(1ULL << PIN_SUPPLY_SENSE, ESP_GPIO_WAKEUP_GPIO_HIGH);
  esp_deep_sleep_start();
#else
  (void)why;
#endif
}

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println();
  Serial.printf("\n=== Light Sensor ESP32 v%s (%s) ===\n", FW_VERSION, BOARD_NAME);

  if (PIN_RESET_CFG != PIN_NONE) pinMode(PIN_RESET_CFG, INPUT_PULLUP);
  pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
  if (PIN_SUPPLY_SENSE != PIN_NONE) pinMode(PIN_SUPPLY_SENSE, INPUT);  // external divider, no pull-up
  pinMode(PIN_LED, OUTPUT);
  setLed(false);
  startLedTimer();
  // Built here, not as a global: the constructor calls Serial1.begin(9600, SERIAL_8N1, rx, tx).
  g_pzem = new PZEM004Tv30(Serial1, PIN_PZEM_RX, PIN_PZEM_TX);
#if defined(ARDUINO_XIAO_ESP32C6)
  if (WIFI_EXTERNAL_ANTENNA) digitalWrite(WIFI_ANT_CONFIG, HIGH);
#endif

  uint8_t mac[6] = {0};
  esp_efuse_mac_get_default(mac);
  snprintf(g_sensorId, sizeof(g_sensorId), "esp_%02x%02x%02x", mac[3], mac[4], mac[5]);

  esp_reset_reason_t resetReason = esp_reset_reason();
  strlcpy(g_bootResetReason, resetReasonName(resetReason), sizeof(g_bootResetReason));
  snprintf(g_bootResetInfo, sizeof(g_bootResetInfo), "rst=%d cpu0=%d",
           static_cast<int>(resetReason),
           static_cast<int>(rtc_get_reset_reason(0)));

  g_bootTag = static_cast<uint16_t>(esp_random());
  loadConfig();
  ensureSensorSecret();
  applyEndpoints();
  loadLogCursor();
  diagLog("BOOT", "v%s id=%s reason='%s' info='%s'",
          FW_VERSION, g_sensorId, g_bootResetReason, g_bootResetInfo);
  if (g_cfg.cap && (resetReason == ESP_RST_BROWNOUT || resetReason == ESP_RST_DEEPSLEEP) &&
      digitalRead(PIN_SUPPLY_SENSE) == LOW) {
    enterBackupSleep("booted without 5 V");
  }
  detectPendingImage();
  if (g_otaPendingVerify) diagLog("OTA", "New image awaits confirmation");
  diagLog("CFG", "server=%s village='%s' channel=%s", g_cfg.server[0] ? g_cfg.server : DEFAULT_SERVER,
          g_cfg.village, g_cfg.beta ? "beta" : "stable");

  WiFi.onEvent([](arduino_event_id_t event, arduino_event_info_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      g_lastWifiDiscReason = info.wifi_sta_disconnected.reason;
      g_wifiDiscCount = g_wifiDiscCount + 1;
      g_wifiDiscPending = true;
    } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      g_wifiGotIpPending = true;
    } else if (event == ARDUINO_EVENT_WIFI_STA_START || event == ARDUINO_EVENT_WIFI_AP_START) {
      applyWifiTxPower();
    }
  });

  WiFi.mode(WIFI_STA);
  applyWifiTxPower();
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);
  loadProvisionedFlag();

  bool forcePortalOnBoot = isResetCfgPressed();
  if (forcePortalOnBoot) {
    diagLog("CFG", "Reset pin LOW at boot -> forcing portal");
  }
  uint32_t provisionStartMs = millis();
  while ((uint32_t)(millis() - provisionStartMs) < SERIAL_PROVISION_MS) {
    handleSerialCommands();
    delay(10);
  }
  runConfigPortal(forcePortalOnBoot, defaultPortalTimeoutSec());
  configTzTime(TIME_ZONE, NTP_SERVER_PRIMARY, NTP_SERVER_SECONDARY);

  // Initial mains measurement from PZEM (one retry after 250 ms clears any boot-time UART noise)
  pollPzem(true);
  if (!g_pzemLastReadOk) {
    delay(250);
    pollPzem(true);
  }
  g_mainsState = g_cfg.cap ? readCapSupply() : pzemMainsRaw();
  g_candidateState = g_mainsState;
  g_candidateSinceMs = millis();
  g_mainsOffSinceMs = g_mainsState ? 0 : (g_candidateSinceMs == 0 ? 1 : g_candidateSinceMs);
  showStatusLed();

  diagLog("MAINS", "Initial=%s volts=%.0f", !mainsKnown() ? "UNKNOWN (no 5 V on the sense pin)" : g_mainsState ? "220V_ON" : "220V_OFF", mainsVolts());

  // Initial notifications
  g_lastVillageSuccessMs = millis();
  if (mainsKnown()) {
    g_villageLastFailed = !sendToVillageBot(g_mainsState);
    g_villagePendingSend = false;
    g_lastVillageAttemptMs = millis();
    // 5 V may have gone during the first send: then the news comes before the greeting.
    if (!g_cfg.cap || digitalRead(PIN_SUPPLY_SENSE) == HIGH) notifyPersonalBoot(g_mainsState);
  }

  g_bootMs = millis();
  g_otaInitialDone = false;
  g_lastOtaCheckMs = g_bootMs;
}

void loop() {
  handleSerialCommands();
  flushWifiEvents();
  if (g_diagServerRunning) {
    g_diagServer.handleClient();
  }
  handleResetButton();
  handleSetupWindowRequest();
  checkSystemHealth();

  // 1. Poll PZEM-004T v3 and debounce mains state (3 sec ON / 10 sec OFF)
  pollPzem();
  const bool wasKnown = mainsKnown();
  bool rawMains = g_cfg.cap ? readCapSupply() : pzemMainsRaw();
  bool offConfirmedByReads = g_cfg.cap || (g_pzemFailStreak >= PZEM_SILENT_FAILS) ||
                             (g_pzemLastReadOk && g_pzemLast.v < PZEM_MAINS_ON_VOLTS);
  uint32_t now = millis();

  if (!wasKnown && mainsKnown()) {
    // First sight of 5 V since boot: there is no earlier state to debounce against.
    g_mainsState = g_candidateState = true;
    g_mainsOffSinceMs = 0;
    g_candidateSinceMs = now;
    g_villagePendingSend = true;
    showStatusLed();
    diagLog("MAINS", "5 V seen on the sense pin -> 220V_ON");
  }

  if (!mainsKnown()) {
    // Nothing to debounce: the board does not know its supply yet.
  } else if (rawMains != g_candidateState) {
    // A dropout that never reached OFF_DEBOUNCE_MS: count and log it so periodic glitches can be traced.
    if (rawMains && g_mainsState && !g_candidateState) {
      uint32_t lostMs = (uint32_t)(now - g_candidateSinceMs);
      if (lostMs >= GLITCH_LOG_MIN_MS) {
        g_mainsGlitchCount++;
        g_lastGlitchMs = lostMs;
        diagLog("MAINS", "Glitch: no PZEM mains for %lu ms (ignored, n=%lu)",
                static_cast<unsigned long>(lostMs), static_cast<unsigned long>(g_mainsGlitchCount));
      }
    }
    g_candidateState = rawMains;
    g_candidateSinceMs = now;
  } else if (g_candidateState != g_mainsState &&
             (uint32_t)(now - g_candidateSinceMs) >= (g_candidateState ? DEBOUNCE_MS : g_cfg.cap ? CAP_OFF_DEBOUNCE_MS : OFF_DEBOUNCE_MS) &&
             (g_candidateState || offConfirmedByReads)) {
    if (g_candidateState && g_mainsOffSinceMs != 0) {
      diagLog("MAINS", "OFF lasted %lu s", static_cast<unsigned long>((uint32_t)(now - g_mainsOffSinceMs) / 1000UL));
    }
    g_mainsState = g_candidateState;
    g_mainsOffSinceMs = g_mainsState ? 0 : (now == 0 ? 1 : now);
    showStatusLed();
    diagLog("MAINS", "Change -> %s volts=%.0f", g_mainsState ? "220V_ON" : "220V_OFF", mainsVolts());

    g_villagePendingSend = true;
    if (g_cfg.cap && g_mainsState) WiFi.setSleep(false);
    g_capOffDelivered = 0;
    // On the last charge the bot comes first: a separate Telegram connection could use it all up.
    if (!onBackupCharge()) notifyPersonalStatusChange(g_mainsState);
  }

  if (g_cfg.cap && g_capPowerSeen && !g_mainsState && !g_candidateState) {
    const bool delivered = g_capOffDelivered >= CAP_OFF_ENOUGH;
    if (delivered || (uint32_t)(millis() - g_mainsOffSinceMs) >= CAP_BACKUP_MS) {
      enterBackupSleep(delivered ? "outage reported" : "backup time is over");
    }
  }

  // 2. Village bot immediate send / retry (15s, backoff 90s on 401/403/429) / heartbeat (90s)
  if (isVillageConfigured() && !g_needRepair && !mainsKnown()) {
    g_lastVillageSuccessMs = millis();
  } else if (isVillageConfigured() && !g_needRepair) {
    now = millis();
    bool rateOrAuthErr = (g_lastVillageHttpCode == 401 || g_lastVillageHttpCode == 403 || g_lastVillageHttpCode == 429);
    uint32_t interval = (g_villageLastFailed && !rateOrAuthErr) ? (onBackupCharge() ? CAP_OFF_RETRY_MS : RETRY_SEND_MS) : villageHeartbeatMs();
    if (!g_cfg.cap && !g_villageLastFailed && !g_mainsState && g_mainsOffSinceMs != 0 &&
        (uint32_t)(now - g_mainsOffSinceMs) < OFF_BURST_DURATION_MS) {
      interval = OFF_BURST_INTERVAL_MS;
    }
    // 5 V has just gone and is not confirmed lost yet: a routine "power on" now would only delay the last report.
    const bool confirmingLoss = g_cfg.cap && g_mainsState && !g_candidateState;
    // Without Wi-Fi an attempt only wears the flash with log lines; auto-reconnect is already at work.
    const bool waitForWifi = onBackupCharge() && WiFi.status() != WL_CONNECTED;
    if (!confirmingLoss && !waitForWifi &&
        (g_villagePendingSend || (uint32_t)(now - g_lastVillageAttemptMs) >= interval)) {
      bool ok = sendToVillageBot(g_mainsState);
      g_villageLastFailed = !ok;
      g_villagePendingSend = false;
      g_lastVillageAttemptMs = millis();
    }
  } else if (!onBackupCharge()) {
    g_villagePendingSend = false;
    now = millis();
    if ((uint32_t)(now - g_lastVillageAttemptMs) >= PAIRING_POLL_MS) {
      g_lastVillageAttemptMs = now;
      if (requestVillagePairing()) {
        g_villagePendingSend = true;
      }
    }
  }

  maybeUploadLogs();
  sampleTelemetry();
  maybeSendTelemetry();
  checkVoltageAlarm();
  updateTelegramLive();

  // 3. Pull-OTA check (server-forced via /api/meter, or 60s after boot, then every 6 hours)
  now = millis();
  if (onBackupCharge()) {
    // An update must not start on the charge left.
  } else if (g_otaForceRequested) {
    g_otaForceRequested = false;
    if (g_lastForcedOtaAttemptMs == 0 || (uint32_t)(now - g_lastForcedOtaAttemptMs) >= OTA_FORCE_COOLDOWN_MS) {
      g_otaInitialDone = true;
      g_lastOtaCheckMs = now;
      g_lastForcedOtaAttemptMs = now;
      checkAndApplyOta();
    }
  } else if (!g_otaInitialDone &&
             (uint32_t)(now - g_bootMs) >= (g_otaPendingVerify ? OTA_VERIFY_DELAY_MS : OTA_INITIAL_DELAY_MS)) {
    g_otaInitialDone = true;
    g_lastOtaCheckMs = now;
    checkAndApplyOta();
  } else if (g_otaInitialDone &&
             (uint32_t)(now - g_lastOtaCheckMs) >= (g_otaPendingVerify ? OTA_VERIFY_RETRY_MS : OTA_INTERVAL_MS)) {
    g_lastOtaCheckMs = now;
    checkAndApplyOta();
  }

  if (g_cfg.cap) showStatusLed();
  delay(2);  // loop() no longer paced by blocking sampling; keep it from spinning
  yield();
}
