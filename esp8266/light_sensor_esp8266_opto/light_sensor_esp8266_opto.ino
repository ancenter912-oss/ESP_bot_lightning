#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266httpUpdate.h>
#include <ESP8266WebServer.h>
#include <WiFiClientSecureBearSSL.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <WiFiManager.h>

#if __has_include("secrets.h")
#include "secrets.h"
#include "tls_roots.h"
#include <time.h>
#else
#error "Missing secrets.h! Copy secrets.h.example to secrets.h and set VILLAGE_TOKEN and OTA URLs."
#endif
#include "ota_pubkey.h"

#if F_CPU != 160000000L
#error "Build with xtal=160: at 80 MHz the TLS certificate check can outlast the software watchdog"
#endif

// ============================================================================
// Firmware & Backend Constants (updated via OTA, hidden from end-user UI)
// ============================================================================
static const char* FW_VERSION = "1.0.47";
static const char* BOARD_NAME = "LoLin NodeMCU v3 (ESP-12E)";
static const char* DEFAULT_SERVER = "https://svitlo.lightbot.dev";  // replaced per board over serial
static const char* SENSOR_SOURCE = "ESP8266-Opto";
static const char* SENSOR_SOURCE_BARE = "ESP8266-Bare";  // no optocoupler: alive and online means mains is on
static const char* SENSOR_SOURCE_CAP = "ESP8266-Cap";    // supercapacitor backup: reports the loss of its 5 V supply

// ============================================================================
// Hardware Pins & Polarity (LoLin NodeMCU v3 / Wemos D1 Mini compatible)
// ============================================================================
static const uint8_t PIN_OPTO = 14;          // D5 / GPIO14 (INPUT_PULLUP, adjacent to G on NodeMCU v3)
static const uint8_t OPTO_ACTIVE_LEVEL = LOW;

// Supercapacitor mode reads the charger's 5 V on the same pin through a 10k/15k divider: HIGH = the charger has power.

static const uint8_t PIN_RESET_CFG = 12;     // D6 / GPIO12 (INPUT_PULLUP, 5s hold -> portal)
static const uint8_t PIN_FLASH_BTN = 0;      // D3 / GPIO0  (built-in FLASH button on NodeMCU v3, 5s hold in loop -> portal)
static const uint8_t RESET_ACTIVE_LEVEL = LOW;

static const uint8_t PIN_LED = 2;            // D4 / GPIO2  (blue LED on ESP-12E module, active LOW)
static const uint8_t LED_ACTIVE_LEVEL = LOW;

// ============================================================================
// Timing, Watchdog & Diagnostics Constants
// ============================================================================
static const uint32_t SAMPLE_WINDOW_MS = 60;               // 3 periods of 50 Hz
static const uint16_t OPTO_MIN_ACTIVE_SAMPLES = 3;         // noise rejection threshold
static const uint32_t DEBOUNCE_MS = 3000;                  // 3 sec confirmation for 220V_ON
static const uint32_t OFF_DEBOUNCE_MS = 10000;             // 10 sec of no 50 Hz before 220V_OFF (filters short opto dropouts)
static const uint32_t CAP_OFF_DEBOUNCE_MS = 400;           // supercapacitor mode: the charge lasts seconds, so report at once
static const uint32_t CAP_OFF_INTERVAL_MS = 2000;          // repeat "power lost" until the charge runs out
static const uint32_t CAP_OFF_RETRY_MS = 500;
static const uint32_t CAP_OFF_HTTP_TIMEOUT_MS = 3000;
static const uint32_t GLITCH_LOG_MIN_MS = 1000;            // log unconfirmed dropouts at least this long
static const uint32_t RESET_HOLD_MS = 5000;                // 5 sec hold to open config portal
static const uint32_t PORTAL_TIMEOUT_SEC = 300;            // 5 min portal timeout
static const uint32_t SETUP_WINDOW_MS = 600000UL;          // 10 min setup window (first power-up, bot request, offline fallback)
static const uint8_t SETUP_FALLBACK_OFFLINE_RESTARTS = 3;  // consecutive offline watchdog restarts (~5 min each) before a paired board opens the window
static const uint32_t OFFLINE_RESTART_MAGIC = 0x0FF11E5A;  // validates the RTC counter after a cold power-up
static const uint32_t OFFLINE_RTC_SLOT = 65;                 // RTC user memory words 65-66: validity magic and restart count
static const uint32_t FACTORY_HOLD_MS = 15000;             // 15 sec hold and release -> factory reset
static const uint32_t STUCK_HOLD_MS = 30000;               // longer than this is a stuck contact, not a person
static const uint32_t SERIAL_PROVISION_MS = 3000;          // window for the flasher to send SERVER/VILLAGE/CHANNEL

static const uint8_t AUTH_FAIL_REPAIR_COUNT = 5;
static const uint32_t HEARTBEAT_MS = 10000;                // 10 sec village heartbeat (3x margin under the bot's 30s stale limit)
static const uint32_t LINK_HEARTBEAT_MS = 2500;
static const uint32_t LINK_LOG_UPLOAD_WINDOW_MS = 1000;
static const uint32_t LINK_OTA_WINDOW_MS = 300;
static const uint32_t LINK_MIN_FREE_HEAP_BYTES = 8000;  // an open link holds ~14.5 KB: about 11.5 KB stays free
static const uint32_t LINK_FAIL_LOG_EVERY = 60;
static const uint32_t LINK_LED_STALE_MS = 3 * LINK_HEARTBEAT_MS;  // bare mode: LED steady while the last OK is this fresh
static const uint32_t LINK_LED_BLINK_MS = 500;
static const uint32_t AUTH_BACKOFF_MS = 90000;             // 90 sec between pairing requests and after 401/403/429
static const uint32_t PAIRING_POLL_MS = 15000;              // 15 sec between pairing requests while waiting for admin approval
static const uint32_t RETRY_SEND_MS = 5000;                // 5 sec retry on network error
static const uint32_t OFF_BURST_INTERVAL_MS = 10000;       // after 220V_OFF: repeat report every 10 sec...
static const uint32_t OFF_BURST_DURATION_MS = 60000;       // ...for 60 sec, so the bot gets consecutive OFF reports fast
static const uint32_t HTTP_TIMEOUT_MS = 10000;             // 10 sec HTTP timeout

static const uint32_t MIN_FREE_HEAP_BYTES = 12000;         // Software WDT heap floor (12 KB)
static const uint32_t MIN_OTA_FREE_HEAP_BYTES = 20000;     // Minimum heap before starting OTA TLS
static const uint16_t OTA_RX_BUF_LARGE = 16384;            // TLS RX buffer for firmware download (full TLS record)
static const uint16_t OTA_RX_BUF_SMALL = 4096;             // fallback RX buffer (relies on server MFLN, slow)
static const uint32_t OTA_LARGE_RX_MIN_BLOCK = 17408;      // 16384 + 325 BearSSL RX overhead + margin, one contiguous block
static const uint32_t OTA_LARGE_RX_MIN_HEAP = 26624;       // RX block + TX + SSL context + 4 KB Update sector buffer
static const uint32_t OTA_RTC_SLOT = 64;                   // RTC user memory word; the first 32 belong to the bootloader
static const uint32_t OTA_RTC_MAGIC = 0x4F544131;          // "restarted to download an update"
static const uint32_t OTA_RTC_MAGIC_STABLE = 0x4F544153;   // same, for a manual update from the stable channel
static const uint32_t OTA_RTC_MAGIC_BETA = 0x4F544142;     // same, for a manual update from the beta channel
static const uint32_t MANUAL_OTA_COOLDOWN_MS = 60000UL;    // 1 min between manual update requests
static const uint32_t VILLAGE_STALE_RESTART_MS = 600000UL; // 10 min without village OK while WiFi up
static const uint32_t WIFI_DISCONNECT_RESTART_MS = 300000UL; // 5 min without WiFi -> restart

static const uint32_t OTA_INITIAL_DELAY_MS = 60000;        // 60 sec after boot
static const uint32_t OTA_INTERVAL_MS = 21600000UL;        // 6 hours
static const uint32_t OTA_FORCE_COOLDOWN_MS = 300000UL;    // 5 min cooldown for server-triggered OTA
static const uint32_t OTA_FAIL_RTC_SLOT = 67;
static const uint32_t OTA_FAIL_MAGIC = 0x4F544146;
static const uint32_t OTA_FAIL_BACKOFF_STREAK = 2;

static const uint32_t TLS_TIME_WAIT_MS = 8000;             // wait for NTP before a certificate check
static const time_t TLS_MIN_VALID_EPOCH = 1750000000;      // anything earlier means the clock is not set
static const char* NTP_SERVER_PRIMARY = "pool.ntp.org";
static const char* NTP_SERVER_SECONDARY = "time.google.com";
static const char* TIME_FALLBACK_URL = "http://connectivitycheck.gstatic.com/generate_204";  // when NTP is blocked

// RSA suites only: the server then sends its RSA chain. Verifying the ECDSA P-384 chain is far heavier on the ESP8266.
static const uint16_t TLS_CIPHERS[] PROGMEM = {
    BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
};

static const char* CONFIG_PATH = "/config.json";
static const char* DIAG_LOG_PATH = "/diag.log";
static const char* DIAG_PREV_PATH = "/diag.prev.log";
static const char* LOG_CURSOR_PATH = "/diag.cursor";
static const uint32_t LOG_UPLOAD_INTERVAL_MS = 300000UL;   // 5 min between uploads of new lines
static const uint32_t LOG_UPLOAD_BACKLOG_MS = 20000UL;     // 20 sec between chunks while catching up
static const uint32_t LOG_UPLOAD_TIMEOUT_MS = 5000;        // shorter than heartbeat timeout: logs are optional
static const size_t LOG_UPLOAD_CHUNK_BYTES = 1536;
static const size_t DIAG_LOG_MAX_BYTES = 24576;            // 24 KB x 2 rotating files in 1 MB LittleFS
static const char* AP_NAME = "Light-Sensor-Setup";
static const uint8_t LABEL_MIN_LEN = 3;                     // shortest accepted street name (bytes)
static const uint8_t LABEL_MAX_STRIP_TOKENS = 4;           // trailing house/flat tokens removed from the street

// ============================================================================
// Dark Mobile Captive Portal CSS (Russian UI)
// ============================================================================
static const char CUSTOM_CSS[] PROGMEM = R"rawliteral(
<style>*{box-sizing:border-box}body{background:#0f172a;color:#f1f5f9;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;margin:0;padding:16px}.wrap{max-width:420px;margin:0 auto;background:#1e293b;border:1px solid #334155;border-radius:16px;padding:20px;box-shadow:0 12px 32px rgba(0,0,0,.45)}h1,h2,h3{color:#f59e0b;text-align:center;margin-top:0}.h{color:#94a3b8;font-size:12px;margin:4px 0 10px;line-height:1.4}label{display:block;color:#94a3b8;font-size:13px;margin:10px 0 4px}input,select{width:100%;padding:12px;border-radius:10px;border:1px solid #334155;background:#0b1220;color:#f1f5f9;font-size:15px}input:focus{outline:none;border-color:#f59e0b}button{width:100%;padding:13px;margin-top:12px;border:none;border-radius:10px;background:#f59e0b;color:#0f172a;font-weight:700;font-size:15px;cursor:pointer}button:hover{background:#d97706}a,a:link,a:visited{color:#f59e0b;text-decoration:none}.q{filter:invert(.85)}div.msg{background:#172554;border:1px solid #1d4ed8;border-radius:10px;padding:10px;color:#dbeafe}</style>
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
  char portal_password[64] = "";  // per-board, generated on first use; the owner may replace it
  char household_code[16] = "";   // cabinet code typed in the setup portal; sent until the server answers
  bool beta = false;              // beta OTA channel
  bool bare = false;              // bare board without optocoupler: it reports power on while it runs
  bool cap = false;               // bare board on a supercapacitor: it also reports the loss of 5 V (implies bare)
  bool provisioned = false;       // true once the board is paired: the start password stops working
  bool provisioned_known = false; // false on a config written by an older firmware
};

UserConfig g_cfg;
char g_sensorId[16] = "";
char g_villageUrl[128] = "";
char g_villageLogUrl[128] = "";
char g_villagePairUrl[128] = "";
bool g_portalPwAck = false;  // tell the server the password it pushed was received
char g_villageClaimUrl[128] = "";
char g_otaVersionUrl[160] = "";
char g_otaBinUrl[160] = "";
uint8_t g_resetStage = 0;
bool g_shouldSaveConfig = false;
bool g_setupWindowRequested = false;
bool g_fsMounted = false;

// Single reusable BearSSL client & lightweight diagnostic HTTP server
BearSSL::WiFiClientSecure g_tlsClient;
ESP8266WebServer g_diagServer(80);
bool g_diagServerRunning = false;

// Wi-Fi event handlers (must remain global to stay subscribed)
WiFiEventHandler g_wifiDiscHandler;
WiFiEventHandler g_wifiGotIpHandler;

// ============================================================================
// Runtime & Diagnostics State
// ============================================================================
bool g_mainsState = false;
bool g_candidateState = false;
bool g_capPowerSeen = false;         // supercapacitor mode: 5 V was seen since boot, so the reading can be trusted
uint32_t g_candidateSinceMs = 0;
uint32_t g_mainsOffSinceMs = 0;      // millis() when 220V_OFF was confirmed (0 = mains ON)
uint32_t g_mainsGlitchCount = 0;     // dropouts that recovered before OFF_DEBOUNCE_MS
uint32_t g_lastGlitchMs = 0;         // duration of the latest such dropout

bool g_villagePendingSend = true;
bool g_villageLastFailed = false;
uint32_t g_lastVillageAttemptMs = 0;
uint32_t g_lastVillageSuccessMs = 0;
uint32_t g_wifiDisconnectedSinceMs = 0;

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
bool g_otaFreshBoot = false;         // this boot was requested by the updater to get an unfragmented heap
uint32_t g_lastForcedOtaAttemptMs = 0;
bool g_otaRequestLogged = false;
static const int8_t OTA_CHANNEL_CONFIGURED = -1;
static const int8_t OTA_CHANNEL_STABLE = 0;
static const int8_t OTA_CHANNEL_BETA = 1;
static const int8_t OTA_CHANNEL_NONE = -2;
int8_t g_manualOtaChannel = OTA_CHANNEL_NONE;  // set by the serial UPDATE command or POST /update
uint32_t g_lastManualOtaMs = 0;
uint32_t g_otaRestartMagic = OTA_RTC_MAGIC;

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

const char* modeName() {
  if (g_cfg.cap) return "cap (supercapacitor)";
  return g_cfg.bare ? "bare (no optocoupler)" : "opto";
}

// Supercapacitor mode, running on the charge left: every second counts, only "power lost" may be sent.
bool onBackupCharge() {
  return g_cfg.cap && g_capPowerSeen && (!g_mainsState || !g_candidateState);
}

// A board that has not seen 5 V since boot is either a brown-out restart on the last charge or is not wired:
// it stays silent rather than report a state it does not know.
bool mainsKnown() {
  return !g_cfg.cap || g_capPowerSeen;
}

// ============================================================================
// Helpers & Persistent Diagnostic Logger (LittleFS rotating /diag.log)
// ============================================================================
void setLed(bool on) {
  digitalWrite(PIN_LED, on ? LED_ACTIVE_LEVEL : !LED_ACTIVE_LEVEL);
}

void blinkLed(uint8_t count, uint16_t onMs, uint16_t offMs) {
  for (uint8_t i = 0; i < count; i++) {
    setLed(true);
    delay(onMs);
    setLed(false);
    delay(offMs);
    yield();
  }
  setLed(g_mainsState);
}

void updateHeapStats() {
  uint32_t h = ESP.getFreeHeap();
  uint32_t b = ESP.getMaxFreeBlockSize();
  uint8_t f = ESP.getHeapFragmentation();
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
  uint32_t upSec = millis() / 1000UL;
  snprintf(line, sizeof(line),
           "[%lu][%s] %s #b=%04x | h=%u b=%u f=%u%% s=%u rssi=%d\n",
           static_cast<unsigned long>(upSec),
           tag,
           msg,
           static_cast<unsigned int>(g_bootTag),
           ESP.getFreeHeap(),
           ESP.getMaxFreeBlockSize(),
           ESP.getHeapFragmentation(),
           ESP.getFreeContStack(),
           (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0);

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

// Parsed roots live only for one connection, so they do not shrink the block available to the OTA download.
BearSSL::X509List* g_tlsTrust = nullptr;

BearSSL::WiFiClientSecure g_linkClient;
BearSSL::X509List* g_linkTrust = nullptr;
HTTPClient g_linkHttp;
BearSSL::Session g_linkSession;  // lets a reconnect resume the TLS session and skip the RSA chain check
bool g_linkOpen = false;
uint32_t g_linkFailStreak = 0;
uint32_t g_linkOpenCount = 0;
uint32_t g_linkOpenFailCount = 0;
uint32_t g_linkLastHandshakeMs = 0;
uint32_t g_linkMaxHandshakeMs = 0;

void closeLinkChannel() {
  if (!g_linkOpen && !g_linkTrust) return;
  g_linkOpen = false;
  g_linkClient.stop();
  g_linkHttp.end();
  delete g_linkTrust;
  g_linkTrust = nullptr;
  yield();
}

void serialLog(const char* tag, const char* fmt, ...) {
  char msg[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  Serial.printf("[%lu][%s] %s\n", static_cast<unsigned long>(millis() / 1000UL), tag, msg);
}

void resetTlsClient(uint16_t rxBuf, uint16_t txBuf) {
  closeLinkChannel();
  g_tlsClient.stop();
  delete g_tlsTrust;
  g_tlsTrust = nullptr;
  g_tlsClient = BearSSL::WiFiClientSecure();  // drops the previous trust settings and cipher list
  g_tlsClient.setBufferSizes(rxBuf, txBuf);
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

// On false the client must not be used: it still carries the settings of the previous connection.
bool prepareTlsClient(const char* rootsPem, uint16_t rxBuf, uint16_t txBuf) {
  resetTlsClient(rxBuf, txBuf);
  if (!waitForClock()) return false;
  g_tlsTrust = new BearSSL::X509List(rootsPem);
  if (!g_tlsTrust || g_tlsTrust->getCount() == 0) return false;
  g_tlsClient.setCiphers(TLS_CIPHERS, sizeof(TLS_CIPHERS) / sizeof(TLS_CIPHERS[0]));
  g_tlsClient.setTrustAnchors(g_tlsTrust);
  g_tlsClient.setX509Time(time(nullptr));
  return true;
}

// GitHub stays unpinned on purpose: images are RSA-signed, the requests carry no secrets,
// and this is the way to deliver new roots if a pinned one is replaced.
void prepareOtaTlsClient(uint16_t rxBuf, uint16_t txBuf) {
  resetTlsClient(rxBuf, txBuf);
  g_tlsClient.setInsecure();
}

void captureTlsErrorFrom(BearSSL::WiFiClientSecure& client, char* dst, size_t dstSize) {
  if (!dst || dstSize == 0) return;
  dst[0] = '\0';
  int sslCode = client.getLastSSLError(dst, dstSize);
  if (sslCode == 0) {
    dst[0] = '\0';
  }
}

void captureTlsError(char* dst, size_t dstSize) {
  captureTlsErrorFrom(g_tlsClient, dst, dstSize);
}

bool openLinkChannel() {
  releaseTlsClient();
  g_linkClient = BearSSL::WiFiClientSecure();
  g_linkClient.setBufferSizes(1024, 512);
  g_linkClient.setSession(&g_linkSession);
  if (!waitForClock()) return false;
  g_linkTrust = new BearSSL::X509List(RENDER_ROOTS_PEM);
  if (!g_linkTrust || g_linkTrust->getCount() == 0) {
    closeLinkChannel();
    return false;
  }
  g_linkClient.setCiphers(TLS_CIPHERS, sizeof(TLS_CIPHERS) / sizeof(TLS_CIPHERS[0]));
  g_linkClient.setTrustAnchors(g_linkTrust);
  g_linkClient.setX509Time(time(nullptr));
  g_linkHttp.setReuse(true);
  g_linkHttp.setTimeout(HTTP_TIMEOUT_MS);
  g_linkOpen = true;
  return true;
}

void releaseTlsClient() {
  closeLinkChannel();
  g_tlsClient.stop();
  delete g_tlsTrust;
  g_tlsTrust = nullptr;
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

bool isAbnormalReset() {
  return strstr(g_bootResetReason, "Power On") == nullptr &&
         strstr(g_bootResetReason, "External System") == nullptr;
}

// ============================================================================
// Diagnostic Status Summary, HTTP Server (/status, /diag, /clear) & Serial CLI
// ============================================================================
void formatStatusSummary(char* buf, size_t bufSize) {
  updateHeapStats();
  snprintf(buf, bufSize,
           "=== Light Sensor ESP8266 Diagnostics ===\n"
           "fw_version: %s\n"
           "board: %s\n"
           "sensor_id: %s\n"
           "sensor_label: %s\n"
           "uptime_sec: %lu\n"
           "mains_220v: %s\n"
           "mode: %s, ota_channel: %s\n"
           "wifi_status: %d (ip=%s, rssi=%d dBm, disc=%lu, last_disc_reason=%u)\n"
           "heap_now: %u B (min_seen=%u B)\n"
           "max_block_now: %u B (min_seen=%u B)\n"
           "frag_now: %u%% (max_seen=%u%%)\n"
           "reset_reason: %s\n"
           "reset_info: %s\n"
           "village: ok=%lu fail=%lu last_http=%d ssl_err='%s'\n"
           "telegram: configured=%s ok=%lu fail=%lu last_http=%d ssl_err='%s'\n"
           "endpoints: /status | /diag (download full log) | /clear | /update\n",
           FW_VERSION,
           BOARD_NAME,
           g_sensorId,
           activeSensorLabel(),
           static_cast<unsigned long>(millis() / 1000UL),
           g_mainsState ? "ON" : "OFF",
           modeName(),
           g_cfg.beta ? "beta" : "stable",
           static_cast<int>(WiFi.status()),
           WiFi.localIP().toString().c_str(),
           (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0,
           static_cast<unsigned long>(g_wifiDiscCount),
           static_cast<unsigned int>(g_lastWifiDiscReason),
           ESP.getFreeHeap(),
           (g_minFreeHeapSeen == 0xFFFFFFFFUL) ? ESP.getFreeHeap() : g_minFreeHeapSeen,
           ESP.getMaxFreeBlockSize(),
           (g_minMaxBlockSeen == 0xFFFFFFFFUL) ? ESP.getMaxFreeBlockSize() : g_minMaxBlockSeen,
           ESP.getHeapFragmentation(),
           g_maxFragSeen,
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

void printLinkStatsToSerial() {
  if (!g_cfg.bare) return;
  Serial.printf("link: opens=%lu fails=%lu first_post_ms last=%lu max=%lu\n",
                static_cast<unsigned long>(g_linkOpenCount), static_cast<unsigned long>(g_linkOpenFailCount),
                static_cast<unsigned long>(g_linkLastHandshakeMs), static_cast<unsigned long>(g_linkMaxHandshakeMs));
}

void dumpDiagnosticsToSerial() {
  char summary[768];
  formatStatusSummary(summary, sizeof(summary));
  Serial.println(F("----- BEGIN ESP8266 DIAG DUMP -----"));
  Serial.print(summary);
  printLinkStatsToSerial();
  Serial.println(F("--- PERSISTED LOGS ---"));
  streamFileToSerial(DIAG_PREV_PATH);
  streamFileToSerial(DIAG_LOG_PATH);
  Serial.println(F("----- END ESP8266 DIAG DUMP -----"));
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
  char summary[768];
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

  char summary[768];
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
  if (WiFi.status() != WL_CONNECTED || activeVillageToken()[0] == '\0' || g_cfg.sensor_secret[0] == '\0') return -1;
  closeLinkChannel();
  if (ESP.getFreeHeap() < MIN_FREE_HEAP_BYTES) return -2;

  if (!prepareTlsClient(RENDER_ROOTS_PEM, 1024, 512)) {
    releaseTlsClient();
    return -4;
  }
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
  if (!hasValidPortalPassword()) {
    g_diagServer.send(403, "text/plain; charset=utf-8", "Задайте пароль настройки платы в портале.\n");
    return;
  }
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

// Manual update: the owner asks for the newest signed build of a channel, beta included, without switching to it.
bool requestManualOta(int8_t channel) {
  uint32_t now = millis();
  if (g_lastManualOtaMs != 0 && (uint32_t)(now - g_lastManualOtaMs) < MANUAL_OTA_COOLDOWN_MS) return false;
  g_lastManualOtaMs = now;
  g_manualOtaChannel = channel;
  diagLog("OTA", "Manual update requested (channel=%s)",
          channel == OTA_CHANNEL_BETA ? "beta" : (channel == OTA_CHANNEL_STABLE ? "stable" : "configured"));
  return true;
}

bool authenticateOwner() {
  if (!hasValidPortalPassword()) {
    g_diagServer.send(403, "text/plain; charset=utf-8", "Задайте пароль настройки платы в портале.\n");
    return false;
  }
  if (!g_diagServer.authenticate("board", portalPassword())) {
    g_diagServer.requestAuthentication(BASIC_AUTH, "board");
    return false;
  }
  return true;
}

void handleHttpUpdatePage() {
  if (!authenticateOwner()) return;
  char page[1024];
  snprintf(page, sizeof(page),
           "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width'>"
           "<title>Обновление</title></head><body style='font-family:sans-serif'>"
           "<p>Датчик %s, прошивка v%s, канал %s.</p>"
           "<p>Плата скачает самую свежую подписанную версию выбранного канала, если она новее текущей, "
           "и перезагрузится. Канал обновлений не меняется.</p>"
           "<form method='post' action='/update?channel=stable'><button>Обновить со стабильного канала</button></form><br>"
           "<form method='post' action='/update?channel=beta'><button>Обновить с тестового канала</button></form>"
           "</body></html>",
           g_sensorId, FW_VERSION, g_cfg.beta ? "тестовый" : "стабильный");
  g_diagServer.sendHeader("Cache-Control", "no-store");
  g_diagServer.send(200, "text/html; charset=utf-8", page);
}

void handleHttpUpdateStart() {
  if (!authenticateOwner()) return;
  const String ch = g_diagServer.arg("channel");
  int8_t channel = ch == "beta" ? OTA_CHANNEL_BETA : (ch == "stable" ? OTA_CHANNEL_STABLE : OTA_CHANNEL_NONE);
  if (channel == OTA_CHANNEL_NONE) {
    g_diagServer.send(400, "text/plain; charset=utf-8", "Укажите channel=stable или channel=beta.\n");
    return;
  }
  if (!requestManualOta(channel)) {
    g_diagServer.send(429, "text/plain; charset=utf-8", "Обновление уже запрошено, повторите через минуту.\n");
    return;
  }
  g_diagServer.send(202, "text/plain; charset=utf-8",
                    "Проверка обновления запущена. Если версия новее, плата обновится и перезагрузится за 1-3 минуты; "
                    "итог виден в /status и в журнале /diag.\n");
}

void startDiagServer() {
  if (g_diagServerRunning) return;
  g_diagServer.on("/", HTTP_GET, handleHttpStatus);
  g_diagServer.on("/status", HTTP_GET, handleHttpStatus);
  g_diagServer.on("/diag", HTTP_GET, handleHttpDiagDownload);
  g_diagServer.on("/clear", HTTP_POST, handleHttpClearLogs);
  g_diagServer.on("/claim", HTTP_GET, handleHttpClaim);
  g_diagServer.on("/update", HTTP_GET, handleHttpUpdatePage);
  g_diagServer.on("/update", HTTP_POST, handleHttpUpdateStart);
  g_diagServer.collectHeaders("Authorization");
  g_diagServer.begin();
  g_diagServerRunning = true;
}

void stopDiagServer() {
  if (!g_diagServerRunning) return;
  g_diagServer.stop();
  g_diagServerRunning = false;
  yield();
}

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
          char summary[768];
          formatStatusSummary(summary, sizeof(summary));
          Serial.print(summary);
          printLinkStatsToSerial();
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
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
    diagLog("WIFI", "GotIP=%s", WiFi.localIP().toString().c_str());
  }
}

// ============================================================================
// 50 Hz Mains Sampling (60 ms window = 3 full AC cycles)
// ============================================================================
// A bare board has no optocoupler: it runs only while its socket has power, so it always reports power on.
bool readMains() {
  if (!g_cfg.bare) return sampleMains50Hz();
  if (g_cfg.cap) return sampleCapSupply();
  delay(SAMPLE_WINDOW_MS);
  return true;
}

// One HIGH in the window is enough for "power is there": only a steady LOW counts as a lost supply.
bool sampleCapSupply() {
  uint32_t startMs = millis();
  bool powered = false;
  while ((uint32_t)(millis() - startMs) < SAMPLE_WINDOW_MS) {
    if (digitalRead(PIN_OPTO) == HIGH) powered = true;
    delay(1);
  }
  if (powered) g_capPowerSeen = true;
  return powered;
}

bool sampleMains50Hz() {
  uint32_t startMs = millis();
  uint32_t activeHits = 0;

  while ((uint32_t)(millis() - startMs) < SAMPLE_WINDOW_MS) {
    if (digitalRead(PIN_OPTO) == OPTO_ACTIVE_LEVEL) {
      activeHits++;
    }
    delay(1);
    yield();
  }

  return activeHits >= OPTO_MIN_ACTIVE_SAMPLES;
}

// ============================================================================
// LittleFS Config Storage
// ============================================================================
bool mountFilesystem() {
  if (g_fsMounted) return true;
  if (!LittleFS.begin()) {
    Serial.println(F("[FS] Mount failed, formatting..."));
    if (!LittleFS.format() || !LittleFS.begin()) {
      Serial.println(F("[FS] Format/mount failed"));
      return false;
    }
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
  g_cfg.cap = doc["cap"] | false;
  g_cfg.bare = g_cfg.cap || (doc["bare"] | false);
  g_cfg.provisioned_known = !doc["provisioned"].isNull();
  g_cfg.provisioned = doc["provisioned"] | false;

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
  doc["bare"] = g_cfg.bare;
  doc["cap"] = g_cfg.cap;
  doc["provisioned"] = g_cfg.provisioned;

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
  g_needRepair = false;
  ensureSensorSecret();
  applyEndpoints();
  return saveConfig();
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
  } else if (strcasecmp(cmd, "MODE bare") == 0 || strcasecmp(cmd, "MODE opto") == 0 ||
             strcasecmp(cmd, "MODE cap") == 0) {
    const bool cap = strcasecmp(cmd, "MODE cap") == 0;
    bool ok = setBoardMode(cap || strcasecmp(cmd, "MODE bare") == 0, cap);
    Serial.printf("[CFG] %s MODE %s\n", ok ? "OK" : "ERR", g_cfg.cap ? "cap" : g_cfg.bare ? "bare" : "opto");
  } else if (strcasecmp(cmd, "UPDATE") == 0 || strcasecmp(cmd, "UPDATE beta") == 0 ||
             strcasecmp(cmd, "UPDATE stable") == 0) {
    int8_t channel = strcasecmp(cmd, "UPDATE beta") == 0     ? OTA_CHANNEL_BETA
                     : strcasecmp(cmd, "UPDATE stable") == 0 ? OTA_CHANNEL_STABLE
                                                             : OTA_CHANNEL_CONFIGURED;
    bool ok = requestManualOta(channel);
    Serial.printf("[OTA] %s %s\n", ok ? "OK" : "BUSY", cmd);
  }
}

void applySensePinMode() {
  pinMode(PIN_OPTO, g_cfg.cap ? INPUT : INPUT_PULLUP);  // the pull-up would lift the divider's LOW level
}

bool setBoardMode(bool bare, bool cap) {
  bare = bare || cap;
  if (g_cfg.bare == bare && g_cfg.cap == cap) return true;
  g_cfg.bare = bare;
  g_cfg.cap = cap;
  g_capPowerSeen = false;  // the first sight of 5 V sends the state
  applySensePinMode();
  if (!bare) {
    closeLinkChannel();
    setLed(g_mainsState);
  }
  diagLog("CFG", "Mode -> %s", modeName());
  if (bare && !g_mainsState) {
    g_mainsState = true;
    g_mainsOffSinceMs = 0;
    setLed(true);
    g_villagePendingSend = true;
  }
  g_candidateState = g_mainsState;
  g_candidateSinceMs = millis();
  return saveConfig();
}

void factoryReset() {
  diagLog("CFG", "Factory reset: Wi-Fi, tokens, keys and settings are erased");
  stopDiagServer();
  releaseTlsClient();
  LittleFS.format();
  WiFi.persistent(true);
  WiFi.disconnect(true);
  ESP.eraseConfig();
  Serial.flush();
  delay(500);
  ESP.restart();
}

// Returns 1 for "open the portal", 2 for "factory reset". Acts on release, so a stuck contact never wipes the board.
uint8_t pollResetButton() {
  bool pressed = (digitalRead(PIN_RESET_CFG) == RESET_ACTIVE_LEVEL) ||
                 (digitalRead(PIN_FLASH_BTN) == RESET_ACTIVE_LEVEL);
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
  setLed(g_mainsState);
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

bool isValidOwnPortalPassword(const char* value) {
  size_t len = strlen(value);
  if (len < 8 || len >= sizeof(g_cfg.portal_password) || isWeakPortalPassword(value)) return false;
  for (size_t i = 0; i < len; i++) {
    if (value[i] < 0x20 || value[i] > 0x7E) return false;
  }
  return true;
}

const char* portalPassword() {
  return g_cfg.portal_password;
}

// The bot is the source of truth: every verified village reply carries the board's password, and it replaces the local one.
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

bool hasValidPortalPassword() {
  return isValidOwnPortalPassword(g_cfg.portal_password);
}

// Password typed by the owner in the setup portal; required when none is set yet, empty keeps existing.
bool setPortalPasswordFromForm(const char* value) {
  size_t len = strlen(value);
  if (len == 0) return hasValidPortalPassword();
  if (len < 8 || len >= sizeof(g_cfg.portal_password) || isWeakPortalPassword(value)) return false;
  strlcpy(g_cfg.portal_password, value, sizeof(g_cfg.portal_password));
  saveConfig();
  diagLog("CFG", "Portal password set in the setup portal");
  return true;
}

void applyPortalPassword(const char* value) {
  if (strcmp(value, g_cfg.portal_password) == 0 || !isValidOwnPortalPassword(value)) return;
  strlcpy(g_cfg.portal_password, value, sizeof(g_cfg.portal_password));
  saveConfig();
  diagLog("CFG", "Portal password updated by the bot");
}

uint32_t offlineRestartCount() {
  uint32_t words[2] = {0, 0};
  ESP.rtcUserMemoryRead(OFFLINE_RTC_SLOT, words, sizeof(words));
  return words[0] == OFFLINE_RESTART_MAGIC ? words[1] : 0;
}

void setOfflineRestartCount(uint32_t n) {
  uint32_t words[2] = {OFFLINE_RESTART_MAGIC, n};
  ESP.rtcUserMemoryWrite(OFFLINE_RTC_SLOT, words, sizeof(words));
}

uint32_t otaFailStreak() {
  uint32_t words[2] = {0, 0};
  ESP.rtcUserMemoryRead(OTA_FAIL_RTC_SLOT, words, sizeof(words));
  return words[0] == OTA_FAIL_MAGIC ? words[1] : 0;
}

void setOtaFailStreak(uint32_t n) {
  uint32_t words[2] = {OTA_FAIL_MAGIC, n};
  ESP.rtcUserMemoryWrite(OTA_FAIL_RTC_SLOT, words, sizeof(words));
}

bool otaBackedOff() {
  return otaFailStreak() >= OTA_FAIL_BACKOFF_STREAK;
}

bool consumeOfflineFallback() {
  if (offlineRestartCount() < SETUP_FALLBACK_OFFLINE_RESTARTS) return false;
  setOfflineRestartCount(0);
  return true;
}

// First boot of this firmware on a board that was already set up keeps it provisioned: no start window, no start password.
void loadProvisionedFlag() {
  if (g_cfg.provisioned_known) return;
  g_cfg.provisioned = WiFi.SSID().length() > 0 || g_cfg.village_token[0] != '\0';
  g_cfg.provisioned_known = true;
  saveConfig();
  diagLog("CFG", "Provisioned flag initialised: %d", g_cfg.provisioned ? 1 : 0);
}

void markProvisioned() {
  if (g_cfg.provisioned) return;
  g_cfg.provisioned = true;
  g_cfg.provisioned_known = true;
  saveConfig();
  diagLog("CFG", "Board paired: the start password is no longer accepted");
}

const char* portalApPassword() {
  return (g_cfg.provisioned && hasValidPortalPassword()) ? g_cfg.portal_password : "";
}

uint32_t defaultPortalTimeoutSec() {
  return g_cfg.provisioned ? PORTAL_TIMEOUT_SEC : SETUP_WINDOW_MS / 1000UL;
}

void runConfigPortal(bool forcePortal, uint32_t timeoutSec) {
  stopDiagServer();
  releaseTlsClient();

  if (!forcePortal && WiFi.SSID().length() > 0) {
    diagLog("WIFI", "Connecting to saved SSID=%s", WiFi.SSID().c_str());
    WiFi.persistent(false);
    WiFi.setAutoReconnect(true);
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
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
    if (!forcePortal && WiFi.status() != WL_CONNECTED && g_cfg.provisioned && consumeOfflineFallback()) {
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

  // Temporarily allow SDK to persist newly entered Wi-Fi credentials to Flash
  WiFi.persistent(true);

  String customHead = FPSTR(CUSTOM_CSS);
  WiFiManager wm;
  g_shouldSaveConfig = false;

  wm.setSaveConfigCallback(onSaveConfigCallback);
  wm.setSaveParamsCallback(onSaveConfigCallback);
  wm.setBreakAfterConfig(true);
  wm.setConfigPortalTimeout(timeoutSec);
  wm.setConnectTimeout(25);
  wm.setTitle("⚡ Пеленгатор света");
  wm.setCustomHeadElement(customHead.c_str());
  const char* menu[] = {"wifi", "exit"};
  wm.setMenu(menu, 2);
  wm.setMinimumSignalQuality(10);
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
  char headerHtml[256];
  snprintf(headerHtml, sizeof(headerHtml),
           "<div class='h'>ID: <b>%s</b> · v%s · Улица: <b>%s</b></div>",
           g_sensorId, FW_VERSION, escapedHeaderLabel);
  WiFiManagerParameter pHeader(headerHtml);

  char labelNotice[160] = "";
  WiFiManagerParameter pLabelNotice(labelNotice);
  WiFiManagerParameter pLabel(
      "sensor_label",
      "Улица (обяз., без номера дома)",
      g_cfg.sensor_label,
      sizeof(g_cfg.sensor_label) - 1,
      "required minlength='3' placeholder='ул. Центральная' autocomplete='off'");

  wm.addParameter(&pHeader);
  wm.addParameter(&pLabelNotice);
  wm.addParameter(&pLabel);
  bool pwRequired = !hasValidPortalPassword();
  WiFiManagerParameter pBoardPw(
      "board_pw",
      pwRequired ? "Пароль настройки платы (обязательно, от 8 символов)"
                 : "Пароль настройки платы (от 8 символов, пусто = не менять)",
      "",
      63,
      pwRequired ? "type='password' required minlength='8' autocomplete='new-password'"
                 : "type='password' minlength='8' autocomplete='new-password'");
  wm.addParameter(&pBoardPw);
  WiFiManagerParameter pHouseCode(
      "house_code",
      "Код дома из кабинета (необязательно)",
      "",
      15,
      "autocapitalize='characters' autocomplete='off'");
  wm.addParameter(&pHouseCode);
  char bareAttrs[40];
  strlcpy(bareAttrs, g_cfg.bare ? "type='checkbox' checked" : "type='checkbox'", sizeof(bareAttrs));
  WiFiManagerParameter pBare(
      "bare",
      "Голая плата без оптопары (молчит = света нет)",
      "1",
      1,
      bareAttrs,
      WFM_LABEL_AFTER);
  wm.addParameter(&pBare);
  char capAttrs[40];
  strlcpy(capAttrs, g_cfg.cap ? "type='checkbox' checked" : "type='checkbox'", sizeof(capAttrs));
  WiFiManagerParameter pCap(
      "cap",
      "Плата с ионистором (сама сообщает о пропаже 5 В, контакт D5)",
      "1",
      1,
      capAttrs,
      WFM_LABEL_AFTER);
  wm.addParameter(&pCap);

  blinkLed(3, 120, 120);

  wm.setConfigPortalBlocking(false);
  bool connected = false;
  while (true) {
    g_shouldSaveConfig = false;
    Serial.printf("[PORTAL] Wi-Fi '%s' password: %s\n", AP_NAME, portalApPassword()[0] ? portalApPassword() : "(open)");
    if (forcePortal) {
      diagLog("WIFI", "Starting forced config portal");
      wm.startConfigPortal(AP_NAME, portalApPassword());
    } else {
      Serial.println(F("[WiFi] Running autoConnect..."));
      connected = wm.autoConnect(AP_NAME, portalApPassword());
    }
    while (wm.getConfigPortalActive()) {
      wm.process();
      uint8_t action = pollResetButton();
      if (action == 2) factoryReset();
      ESP.wdtFeed();
      delay(10);
      yield();
    }
    if (WiFi.status() == WL_CONNECTED) connected = true;
    if (!g_shouldSaveConfig) break;

    bool labelOk = applySensorLabel(pLabel.getValue());
    pLabel.setValue(g_cfg.sensor_label, sizeof(g_cfg.sensor_label) - 1);
    bool pwOk = setPortalPasswordFromForm(pBoardPw.getValue());
    setHouseCodeFromForm(pHouseCode.getValue());
    setBoardMode(strcmp(pBare.getValue(), "1") == 0, strcmp(pCap.getValue(), "1") == 0);
    strlcpy(bareAttrs, g_cfg.bare ? "type='checkbox' checked" : "type='checkbox'", sizeof(bareAttrs));
    pBare.setValue("1", 1);
    strlcpy(capAttrs, g_cfg.cap ? "type='checkbox' checked" : "type='checkbox'", sizeof(capAttrs));
    pCap.setValue("1", 1);
    saveConfig();
    if (labelOk && pwOk) break;
    connected = false;
    if (labelOk) {
      strlcpy(labelNotice,
              "<div class='h'><b>Пароль не сохранён:</b> задайте пароль от 8 символов, не из одинаковых.</div>",
              sizeof(labelNotice));
      forcePortal = true;
      continue;
    }

    labelNotice[0] = '\0';
    diagLog("CFG", "Sensor label missing -> portal stays open");
    strlcpy(labelNotice,
            pwOk ? "<div class='h'><b>Улица не сохранена:</b> от 3 символов, без номера дома.</div>"
                 : "<div class='h'><b>Не сохранено:</b> укажите улицу (от 3 символов) и пароль (от 8 символов).</div>",
            sizeof(labelNotice));
    forcePortal = true;
  }

  // Disable Flash writes during normal runtime reconnects
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);

  if (!connected && !g_cfg.provisioned) {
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
  uint32_t r0 = ESP.random(), r1 = ESP.random(), r2 = ESP.random(), r3 = ESP.random();
  snprintf(g_cfg.sensor_secret, sizeof(g_cfg.sensor_secret), "%08lx%08lx%08lx%08lx",
           static_cast<unsigned long>(r0), static_cast<unsigned long>(r1),
           static_cast<unsigned long>(r2), static_cast<unsigned long>(r3));
  saveConfig();
  diagLog("PAIR", "Generated personal sensor key");
}

bool villageFailToFlash(bool link) {
  if (!link) return true;
  g_linkFailStreak++;
  return g_linkFailStreak == 1 || g_linkFailStreak % LINK_FAIL_LOG_EVERY == 0;
}

// Bare mode: the LED shows the link to the server, steady while reports get through, blinking otherwise.
void updateLinkLed() {
  if (!g_cfg.bare || g_resetHolding) return;
  if (onBackupCharge()) {
    setLed(false);
    return;
  }
  static uint32_t lastToggleMs = 0;
  static bool blinkOn = false;
  uint32_t now = millis();
  bool up = isVillageConfigured() && !g_needRepair && !g_villageLastFailed && g_villageOkCount > 0 &&
            (uint32_t)(now - g_lastVillageSuccessMs) < LINK_LED_STALE_MS;
  if (up) {
    setLed(true);
    return;
  }
  if ((uint32_t)(now - lastToggleMs) >= LINK_LED_BLINK_MS) {
    lastToggleMs = now;
    blinkOn = !blinkOn;
    setLed(blinkOn);
  }
}

uint32_t villageHeartbeatMs() {
  if (onBackupCharge()) return CAP_OFF_INTERVAL_MS;
  return g_cfg.bare ? LINK_HEARTBEAT_MS : HEARTBEAT_MS;
}

uint32_t villageRetryMs() {
  if (onBackupCharge()) return CAP_OFF_RETRY_MS;
  const bool firstServerError = g_cfg.bare && g_linkFailStreak == 1 && g_lastVillageHttpCode >= 500;
  return firstServerError ? 0 : RETRY_SEND_MS;
}

bool otaMayInterruptLink() {
  if (onBackupCharge()) return false;
  if (!g_cfg.bare || !isVillageConfigured() || g_needRepair || g_villageLastFailed) return true;
  return (uint32_t)(millis() - g_lastVillageAttemptMs) < LINK_OTA_WINDOW_MS;
}

bool sendToVillageBot(bool online) {
  if (!isVillageConfigured()) {
    g_lastVillageSuccessMs = millis();
    return true;
  }
  const bool link = g_cfg.bare;
  if (WiFi.status() != WL_CONNECTED) {
    if (link) closeLinkChannel();
    g_villageFailCount++;
    g_lastVillageHttpCode = -100;
    strlcpy(g_lastVillageSslErr, "wifi_disconnected", sizeof(g_lastVillageSslErr));
    (villageFailToFlash(link) ? diagLog : serialLog)("VLG", "Skip send: WiFi down");
    return false;
  }

  JsonDocument doc;
  doc["online"] = online;
  doc["sensor_id"] = g_sensorId;
  doc["sensor_label"] = activeSensorLabel();
  doc["source"] = g_cfg.cap ? SENSOR_SOURCE_CAP : g_cfg.bare ? SENSOR_SOURCE_BARE : SENSOR_SOURCE;
  doc["fw_version"] = FW_VERSION;
  doc["glitch_count"] = g_mainsGlitchCount;
  doc["last_glitch_ms"] = g_lastGlitchMs;
  doc["board"] = "esp8266";
  doc["ota_channel"] = g_cfg.beta ? "beta" : "stable";
  doc["uptime_sec"] = static_cast<uint32_t>(micros64() / 1000000ULL);
  doc["reset_reason"] = g_bootResetReason;
  const bool sendPwAck = g_portalPwAck;
  if (sendPwAck) doc["portal_pw_ack"] = true;
  if (g_cfg.household_code[0] != '\0') doc["household_code"] = g_cfg.household_code;

  static char payload[512];
  size_t len = serializeJson(doc, payload, sizeof(payload));
  if (len == 0 || len >= sizeof(payload) - 1) {
    if (link) closeLinkChannel();
    g_villageFailCount++;
    g_lastVillageHttpCode = -102;
    strlcpy(g_lastVillageSslErr, "payload_overflow", sizeof(g_lastVillageSslErr));
    diagLog("VLG", "Payload overflow");
    return false;
  }

  HTTPClient oneShot;
  HTTPClient& http = link ? g_linkHttp : oneShot;
  BearSSL::WiFiClientSecure& client = link ? g_linkClient : g_tlsClient;
  int code = 0;
  String respBody;
  for (uint8_t attempt = 0; attempt < 2; attempt++) {
    const bool reused = link && g_linkOpen && g_linkClient.connected();
    if (reused) {
      g_linkClient.setX509Time(time(nullptr));
    } else if (!(link ? openLinkChannel() : prepareTlsClient(RENDER_ROOTS_PEM, 1024, 512))) {
      g_villageFailCount++;
      g_lastVillageHttpCode = -102;
      strlcpy(g_lastVillageSslErr, "tls_setup_failed_no_ntp_time", sizeof(g_lastVillageSslErr));
      releaseTlsClient();
      (villageFailToFlash(link) ? diagLog : serialLog)("VLG", "FAIL ssl='%s'", g_lastVillageSslErr);
      return false;
    }
    if (!link) {
      http.setTimeout(HTTP_TIMEOUT_MS);
      http.setReuse(false);
    }
    if (g_cfg.cap) http.setTimeout(online ? HTTP_TIMEOUT_MS : CAP_OFF_HTTP_TIMEOUT_MS);
    if (!http.begin(client, g_villageUrl)) {
      g_villageFailCount++;
      g_lastVillageHttpCode = -101;
      strlcpy(g_lastVillageSslErr, "http_begin_failed", sizeof(g_lastVillageSslErr));
      releaseTlsClient();
      (villageFailToFlash(link) ? diagLog : serialLog)("VLG", "http.begin failed");
      return false;
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-Meter-Token", activeVillageToken());
    if (g_cfg.sensor_secret[0] != '\0') http.addHeader("X-Sensor-Token", g_cfg.sensor_secret);

    const uint32_t postStartMs = millis();
    code = http.POST(reinterpret_cast<uint8_t*>(payload), len);
    if (link && !reused) {
      const uint32_t tookMs = millis() - postStartMs;
      if (code > 0) {
        g_linkOpenCount++;
        g_linkLastHandshakeMs = tookMs;
        if (tookMs > g_linkMaxHandshakeMs) g_linkMaxHandshakeMs = tookMs;
      } else {
        g_linkOpenFailCount++;
      }
      updateHeapStats();
      serialLog("VLG", "Link open: %lu ms code=%d (opens=%lu fails=%lu) heap=%u block=%u", static_cast<unsigned long>(tookMs),
                code, static_cast<unsigned long>(g_linkOpenCount), static_cast<unsigned long>(g_linkOpenFailCount),
                ESP.getFreeHeap(), ESP.getMaxFreeBlockSize());
    }
    if (code <= 0) {
      captureTlsErrorFrom(client, g_lastVillageSslErr, sizeof(g_lastVillageSslErr));
    } else {
      g_lastVillageSslErr[0] = '\0';
      if (code >= 200 && code < 300) {
        respBody = http.getString();
      }
    }
    http.end();
    if (!reused || code > 0) break;
    closeLinkChannel();
  }

  g_lastVillageHttpCode = code;
  bool ok = (code >= 200 && code < 300);
  if (!link) {
    releaseTlsClient();
  } else if (!ok || ESP.getFreeHeap() < LINK_MIN_FREE_HEAP_BYTES) {
    serialLog("VLG", "Link close: ok=%d heap=%u block=%u", ok ? 1 : 0, ESP.getFreeHeap(), ESP.getMaxFreeBlockSize());
    closeLinkChannel();
  } else if (!g_linkClient.connected()) {
    serialLog("VLG", "Link closed by peer: heap=%u", ESP.getFreeHeap());
  }
  if (ok && sendPwAck) g_portalPwAck = false;
  if (ok) {
    g_villageOkCount++;
    g_authFailCount = 0;
    g_lastVillageSuccessMs = millis();
    if (link) {
      if (g_linkFailStreak > 0) {
        diagLog("VLG", "Link back after %lu failed sends", static_cast<unsigned long>(g_linkFailStreak));
        g_linkFailStreak = 0;
      }
      serialLog("VLG", "POST on=%d -> %d (ok=%lu)", online ? 1 : 0, code, static_cast<unsigned long>(g_villageOkCount));
    } else {
      diagLog("VLG", "POST on=%d -> %d (ok=%lu)", online ? 1 : 0, code, static_cast<unsigned long>(g_villageOkCount));
    }
    markProvisioned();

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
        }
        if (respDoc["setup_window"] | false) g_setupWindowRequested = true;
        if ((otaVer[0] != '\0' && isNewerVersion(otaVer, FW_VERSION)) || otaForce) {
          g_otaForceRequested = true;
          if (!g_otaRequestLogged) {
            g_otaRequestLogged = true;
            diagLog("OTA", "Server requested OTA (remote=%s force=%d backoff=%d)", otaVer, otaForce ? 1 : 0,
                    otaBackedOff() ? 1 : 0);
          }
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
    (villageFailToFlash(link) ? diagLog : serialLog)("VLG", "FAIL on=%d -> %d ssl='%s' (fail=%lu)",
            online ? 1 : 0, code, g_lastVillageSslErr, static_cast<unsigned long>(g_villageFailCount));
  }
  return ok;
}

// ============================================================================
// Diagnostic log upload (POST /api/sensor-log), only when the server asks for it
// ============================================================================
static char* g_logChunk = nullptr;  // allocated per upload so the OTA download can use the memory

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
  if (!prepareTlsClient(RENDER_ROOTS_PEM, 1024, 512)) {
    releaseTlsClient();
    return false;
  }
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
  if (!g_fsMounted || !g_logUploadAllowed || !isVillageConfigured()) return;
  if (g_villageLastFailed || g_villagePendingSend || g_candidateState != g_mainsState) return;
  uint32_t now = millis();
  if ((uint32_t)(now - g_lastLogUploadMs) < g_logUploadWaitMs) return;
  if (!g_mainsState && g_mainsOffSinceMs != 0 &&
      (uint32_t)(now - g_mainsOffSinceMs) < OFF_BURST_DURATION_MS) return;
  // Never let an upload push back the next heartbeat.
  uint32_t sinceHeartbeat = (uint32_t)(now - g_lastVillageAttemptMs);
  if (g_cfg.bare ? sinceHeartbeat >= LINK_LOG_UPLOAD_WINDOW_MS
                 : sinceHeartbeat >= HEARTBEAT_MS - LOG_UPLOAD_TIMEOUT_MS) return;
  if (WiFi.status() != WL_CONNECTED) return;
  if (g_linkOpen) {
    g_lastLogUploadMs = now;
    closeLinkChannel();
  }
  if (ESP.getFreeHeap() < MIN_OTA_FREE_HEAP_BYTES) return;

  g_lastLogUploadMs = now;
  g_logChunk = static_cast<char*>(malloc(LOG_UPLOAD_CHUNK_BYTES + 1));
  if (!g_logChunk) return;
  bool inPrev = g_logCursorInPrev;
  uint32_t pos = g_logCursorPos;
  bool hasMore = false;
  if (readLogChunk(inPrev, pos, hasMore) == 0) {
    free(g_logChunk);
    g_logChunk = nullptr;
    g_logCursorInPrev = inPrev;
    g_logCursorPos = pos;
    g_logUploadWaitMs = LOG_UPLOAD_INTERVAL_MS;
    return;
  }

  bool ok = postLogChunk();
  free(g_logChunk);
  g_logChunk = nullptr;
  g_logUploadFailing = !ok;
  if (ok) {
    g_logCursorInPrev = inPrev;
    g_logCursorPos = pos;
    saveLogCursor();
  }
  g_logUploadWaitMs = (ok && hasMore) ? LOG_UPLOAD_BACKLOG_MS : LOG_UPLOAD_INTERVAL_MS;
}

bool requestVillagePairing() {
  if (WiFi.status() != WL_CONNECTED) return false;
  closeLinkChannel();
  if (ESP.getFreeHeap() < MIN_FREE_HEAP_BYTES) return false;

  if (!prepareTlsClient(RENDER_ROOTS_PEM, 1024, 512)) {
    releaseTlsClient();
    return false;
  }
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
// Channel 2: Personal Telegram Bot (optional, one-shot sendMessage only)
// ============================================================================
bool sendTelegramMessage(const char* htmlText) {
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

  if (!prepareTlsClient(TELEGRAM_ROOTS_PEM, 1024, 512)) {
    g_tgFailCount++;
    g_lastTgHttpCode = -102;
    strlcpy(g_lastTgSslErr, "tls_setup_failed_no_ntp_time", sizeof(g_lastTgSslErr));
    releaseTlsClient();
    diagLog("TG", "FAIL ssl='%s'", g_lastTgSslErr);
    return false;
  }

  static char url[160];
  snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/sendMessage", g_cfg.tg_bot_token);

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

  static char payload[768];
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
  http.end();
  releaseTlsClient();

  g_lastTgHttpCode = code;
  bool ok = (code >= 200 && code < 300);
  if (ok) {
    g_tgOkCount++;
    diagLog("TG", "sendMessage -> %d", code);
  } else {
    g_tgFailCount++;
    diagLog("TG", "FAIL -> %d ssl='%s'", code, g_lastTgSslErr);
  }
  return ok;
}

void notifyPersonalBoot(bool online) {
  if (!isTelegramConfigured()) return;

  static char escapedLabel[128];
  escapeHtmlToBuf(activeSensorLabel(), escapedLabel, sizeof(escapedLabel));

  static char resetLine[128];
  resetLine[0] = '\0';
  if (isAbnormalReset()) {
    static char escReason[64];
    escapeHtmlToBuf(g_bootResetReason, escReason, sizeof(escReason));
    snprintf(resetLine, sizeof(resetLine), "\n⚠️ Причина рестарта: <code>%s</code>", escReason);
  }

  static char msg[480];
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
           WiFi.RSSI(),
           FW_VERSION,
           WiFi.localIP().toString().c_str(),
           resetLine);

  sendTelegramMessage(msg);
}

void notifyPersonalStatusChange(bool online) {
  if (!isTelegramConfigured()) return;

  static char escapedLabel[128];
  escapeHtmlToBuf(activeSensorLabel(), escapedLabel, sizeof(escapedLabel));

  static char msg[320];
  snprintf(msg, sizeof(msg),
           "%s\n📍 Точка: <b>%s</b> (<code>%s</code>)",
           online ? "⚡ <b>Свет ПОЯВИЛСЯ</b>" : "🌑 <b>Свет ПРОПАЛ</b>",
           escapedLabel,
           g_sensorId);

  sendTelegramMessage(msg);
}

// ============================================================================
// Pull-OTA Update from GitHub (ESP8266httpUpdate)
// ============================================================================
void onOtaProgress(int cur, int total) {
  ESP.wdtFeed();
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
  prepareOtaTlsClient(1024, 512);
  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.useHTTP10(true);
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  bool ok = false;
  int code = 0;
  ESP.wdtFeed();
  yield();
  if (http.begin(g_tlsClient, url)) {
    code = http.GET();
    ESP.wdtFeed();
    if (code == HTTP_CODE_OK) {
      WiFiClient* s = http.getStreamPtr();
      if (s) {
        size_t got = 0;
        uint32_t readStart = millis();
        while (got < OTA_SIG_LEN && (http.connected() || s->available()) &&
               (uint32_t)(millis() - readStart) < 8000) {
          while (s->available() && got < OTA_SIG_LEN) {
            sig[got++] = static_cast<uint8_t>(s->read());
          }
          ESP.wdtFeed();
          yield();
        }
        ok = got == OTA_SIG_LEN;
      }
    }
    http.end();
  }
  releaseTlsClient();
  if (!ok) diagLog("OTA", "Signature download failed (HTTP %d)", code);
  return ok;
}

// One check against another channel; the saved channel stays. A low-heap restart carries the channel in RTC memory.
void checkAndApplyOtaFrom(int8_t channel) {
  if (channel == OTA_CHANNEL_CONFIGURED) {
    checkAndApplyOta();
    return;
  }
  const bool savedBeta = g_cfg.beta;
  g_cfg.beta = channel == OTA_CHANNEL_BETA;
  applyEndpoints();
  g_otaRestartMagic = g_cfg.beta ? OTA_RTC_MAGIC_BETA : OTA_RTC_MAGIC_STABLE;
  diagLog("OTA", "Manual check from %s channel", g_cfg.beta ? "beta" : "stable");
  checkAndApplyOta();
  g_otaRestartMagic = OTA_RTC_MAGIC;
  g_cfg.beta = savedBeta;
  applyEndpoints();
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
    diagLog("OTA", "Skip: low heap (%u < %u)", freeHeap, MIN_OTA_FREE_HEAP_BYTES);
    startDiagServer();
    return;
  }

  prepareOtaTlsClient(1024, 512);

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

  if (!isNewerVersion(remoteVer, FW_VERSION)) {
    setOtaFailStreak(0);
    diagLog("OTA", "Up to date (local=v%s, remote=v%s)", FW_VERSION, remoteVer);
    startDiagServer();
    return;
  }

  diagLog("OTA", "New version v%s -> v%s", FW_VERSION, remoteVer);

  releaseTlsClient();

  freeHeap = ESP.getFreeHeap();
  if (freeHeap < MIN_OTA_FREE_HEAP_BYTES) {
    diagLog("OTA", "Abort download: low heap (%u)", freeHeap);
    startDiagServer();
    return;
  }

  static uint8_t otaSig[OTA_SIG_LEN];
  if (OTA_PUBKEY_PEM[0] == '\0') {
    diagLog("OTA", "Refused: no OTA public key in firmware");
    startDiagServer();
    return;
  }
  if (!fetchOtaSignature(otaSig)) {
    startDiagServer();
    return;
  }

  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  uint32_t otaMaxBlock = ESP.getMaxFreeBlockSize();
  uint32_t otaFreeHeap = ESP.getFreeHeap();
  uint16_t rxBuf = (otaMaxBlock >= OTA_LARGE_RX_MIN_BLOCK && otaFreeHeap >= OTA_LARGE_RX_MIN_HEAP)
                       ? OTA_RX_BUF_LARGE
                       : OTA_RX_BUF_SMALL;
  // GitHub ignores the small-buffer negotiation, so prefer a restart with a clean heap over a download that will break.
  if (rxBuf == OTA_RX_BUF_SMALL && (!g_otaFreshBoot || millis() >= OTA_INTERVAL_MS)) {
    diagLog("OTA", "Low heap (b=%u h=%u) -> restart to download on a fresh boot", otaMaxBlock, otaFreeHeap);
    uint32_t magic = g_otaRestartMagic;
    ESP.rtcUserMemoryWrite(OTA_RTC_SLOT, &magic, sizeof(magic));
    Serial.flush();
    delay(200);
    ESP.restart();
  }
  diagLog("OTA", "Download rxBuf=%u (b=%u h=%u)", rxBuf, otaMaxBlock, otaFreeHeap);
  prepareOtaTlsClient(rxBuf, 512);
  g_tlsClient.setTimeout(30000);

  int errCode = 0;
  static char errMsg[96];
  errMsg[0] = '\0';
  bool otaOk = false;

  BearSSL::HashSHA256 otaHash;
  otaHash.begin();
  otaHash.add(remoteVer, strlen(remoteVer));
  otaHash.add("\n", 1);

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
        static uint8_t buf[512];
        int written = 0;
        uint32_t lastByteMs = millis();

        if (!binStream) {
          errCode = -5;
          strlcpy(errMsg, "Null stream", sizeof(errMsg));
        }

        while (binStream && written < total) {
          ESP.wdtFeed();
          int avail = binStream->available();
          if (avail > 0) {
            int toRead = (avail > static_cast<int>(sizeof(buf))) ? static_cast<int>(sizeof(buf)) : avail;
            if (toRead > total - written) toRead = total - written;
            int n = binStream->read(buf, toRead);
            if (n > 0) {
              if (Update.write(buf, n) != static_cast<size_t>(n)) {
                errCode = -3;
                strlcpy(errMsg, "Flash write error", sizeof(errMsg));
                break;
              }
              otaHash.add(buf, n);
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
          otaHash.end();
          BearSSL::PublicKey otaPub(OTA_PUBKEY_PEM);
          BearSSL::SigningVerifier otaVerifier(&otaPub);
          sigOk = otaVerifier.verify(&otaHash, otaSig, OTA_SIG_LEN);
          if (!sigOk) {
            errCode = -7;
            strlcpy(errMsg, "Signature invalid", sizeof(errMsg));
          }
        }
        if (sigOk && Update.end(true)) {
          otaOk = true;
        } else if (errCode == 0) {
          errCode = -4;
          snprintf(errMsg, sizeof(errMsg), "Update.end failed (%d/%d)", written, total);
        }
        if (errCode == -7) {
          diagLog("OTA", "Signature invalid -> image discarded, rebooting");
          Serial.flush();
          delay(300);
          ESP.restart();
        }
      }
    }
    otaHttp.end();
  }
  if (!otaOk && Update.isRunning()) Update.end();  // frees the sector buffer of an interrupted download

  releaseTlsClient();
  WiFi.setSleepMode(WIFI_NONE_SLEEP);

  if (otaOk) {
    setOtaFailStreak(0);
    diagLog("OTA", "Update v%s OK -> rebooting", remoteVer);
    Serial.flush();
    delay(500);
    ESP.restart();
    return;
  }

  if (errCode != 0) {
    static char escapedErr[128];
    escapeHtmlToBuf(errMsg, escapedErr, sizeof(escapedErr));

    uint32_t streak = otaFailStreak() + 1;
    setOtaFailStreak(streak);
    diagLog("OTA", "Update failed (%d): %s streak=%u", errCode, escapedErr, streak);
    setLed(g_mainsState);

    if (isTelegramConfigured()) {
      static char msg[320];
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
  updateHeapStats();
  uint32_t freeHeap = ESP.getFreeHeap();

  // The open link keeps its TLS session in memory: judge it by its own floor, the board without it by the usual one.
  if (g_linkOpen && freeHeap < LINK_MIN_FREE_HEAP_BYTES) {
    serialLog("VLG", "Link close: heap=%u", freeHeap);
    closeLinkChannel();
    freeHeap = ESP.getFreeHeap();
  }

  if (!g_linkOpen && freeHeap < MIN_FREE_HEAP_BYTES) {
    diagLog("WDT", "Low heap (%u < %u) -> restart", freeHeap, MIN_FREE_HEAP_BYTES);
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
    } else if (g_cfg.provisioned && (uint32_t)(now - g_wifiDisconnectedSinceMs) >= WIFI_DISCONNECT_RESTART_MS) {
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
  if (!g_setupWindowRequested) return;
  g_setupWindowRequested = false;
  if (!g_cfg.provisioned) return;
  diagLog("CFG", "Setup window requested from the bot -> opening config portal");
  runConfigPortal(true, SETUP_WINDOW_MS / 1000UL);
  g_villagePendingSend = true;
}

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println();
  Serial.printf("\n=== Light Sensor ESP8266 v%s (%s) ===\n", FW_VERSION, BOARD_NAME);

  pinMode(PIN_RESET_CFG, INPUT_PULLUP);
  pinMode(PIN_FLASH_BTN, INPUT_PULLUP);
  pinMode(PIN_LED, OUTPUT);
  setLed(false);

  snprintf(g_sensorId, sizeof(g_sensorId), "esp_%06x", ESP.getChipId());

  strlcpy(g_bootResetReason, ESP.getResetReason().c_str(), sizeof(g_bootResetReason));
  strlcpy(g_bootResetInfo, ESP.getResetInfo().c_str(), sizeof(g_bootResetInfo));

  g_bootTag = static_cast<uint16_t>(ESP.random());
  loadConfig();
  applySensePinMode();
  ensureSensorSecret();
  applyEndpoints();
  loadLogCursor();
  diagLog("BOOT", "v%s id=%s reason='%s' info='%s'",
          FW_VERSION, g_sensorId, g_bootResetReason, g_bootResetInfo);
  diagLog("CFG", "server=%s village='%s' channel=%s", g_cfg.server[0] ? g_cfg.server : DEFAULT_SERVER,
          g_cfg.village, g_cfg.beta ? "beta" : "stable");

  g_wifiDiscHandler = WiFi.onStationModeDisconnected([](const WiFiEventStationModeDisconnected& evt) {
    g_lastWifiDiscReason = evt.reason;
    g_wifiDiscCount++;
    g_wifiDiscPending = true;
  });
  g_wifiGotIpHandler = WiFi.onStationModeGotIP([](const WiFiEventStationModeGotIP& evt) {
    (void)evt;
    g_wifiGotIpPending = true;
  });

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.persistent(false);
  loadProvisionedFlag();

  bool forcePortalOnBoot = (digitalRead(PIN_RESET_CFG) == RESET_ACTIVE_LEVEL);
  if (forcePortalOnBoot) {
    diagLog("CFG", "Reset pin LOW at boot -> forcing portal");
  }
  uint32_t provisionStartMs = millis();
  while ((uint32_t)(millis() - provisionStartMs) < SERIAL_PROVISION_MS) {
    handleSerialCommands();
    delay(10);
  }
  runConfigPortal(forcePortalOnBoot, defaultPortalTimeoutSec());
  configTime(0, 0, NTP_SERVER_PRIMARY, NTP_SERVER_SECONDARY);

  // Update before the first pinned handshake: after a crash, so it cannot lock the board out of OTA,
  // and after the updater asked for a restart, while the heap is still in one piece.
  uint32_t resetCode = ESP.getResetInfoPtr()->reason;
  uint32_t otaMark = 0;
  ESP.rtcUserMemoryRead(OTA_RTC_SLOT, &otaMark, sizeof(otaMark));
  int8_t freshChannel = otaMark == OTA_RTC_MAGIC_BETA     ? OTA_CHANNEL_BETA
                        : otaMark == OTA_RTC_MAGIC_STABLE ? OTA_CHANNEL_STABLE
                                                          : OTA_CHANNEL_CONFIGURED;
  g_otaFreshBoot = otaMark == OTA_RTC_MAGIC || freshChannel != OTA_CHANNEL_CONFIGURED;
  if (g_otaFreshBoot) {
    otaMark = 0;
    ESP.rtcUserMemoryWrite(OTA_RTC_SLOT, &otaMark, sizeof(otaMark));
  }
  bool crashed = resetCode == REASON_WDT_RST || resetCode == REASON_SOFT_WDT_RST || resetCode == REASON_EXCEPTION_RST;
  if (g_otaFreshBoot || (crashed && !otaBackedOff())) {
    diagLog("OTA", "Early update check");
    checkAndApplyOtaFrom(freshChannel);
  }

  // Initial mains measurement
  g_mainsState = readMains();
  g_candidateState = g_mainsState;
  g_candidateSinceMs = millis();
  g_mainsOffSinceMs = g_mainsState ? 0 : (g_candidateSinceMs == 0 ? 1 : g_candidateSinceMs);
  setLed(g_mainsState);

  diagLog("MAINS", "Initial=%s", !mainsKnown() ? "UNKNOWN (no 5 V on D5)" : g_mainsState ? "220V_ON" : "220V_OFF");

  // Initial notifications
  g_lastVillageSuccessMs = millis();
  if (g_cfg.bare) setLed(false);
  if (mainsKnown()) {
    g_villageLastFailed = !sendToVillageBot(g_mainsState);
    g_villagePendingSend = false;
    g_lastVillageAttemptMs = millis();
    notifyPersonalBoot(g_mainsState);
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

  // 1. Sample 50 Hz mains and debounce for DEBOUNCE_MS (3 sec)
  const bool wasKnown = mainsKnown();
  bool rawMains = readMains();
  uint32_t now = millis();

  if (!wasKnown && mainsKnown()) {
    // First sight of 5 V since boot: there is no earlier state to debounce against.
    g_mainsState = g_candidateState = true;
    g_mainsOffSinceMs = 0;
    g_candidateSinceMs = now;
    g_villagePendingSend = true;
    diagLog("MAINS", "5 V seen on D5 -> 220V_ON");
  }

  if (rawMains != g_candidateState) {
    // A dropout that never reached OFF_DEBOUNCE_MS: count and log it so periodic glitches can be traced.
    if (rawMains && g_mainsState && !g_candidateState) {
      uint32_t lostMs = (uint32_t)(now - g_candidateSinceMs);
      if (lostMs >= GLITCH_LOG_MIN_MS) {
        g_mainsGlitchCount++;
        g_lastGlitchMs = lostMs;
        diagLog("MAINS", "Glitch: no 50Hz for %lu ms (ignored, n=%lu)",
                static_cast<unsigned long>(lostMs), static_cast<unsigned long>(g_mainsGlitchCount));
      }
    }
    g_candidateState = rawMains;
    g_candidateSinceMs = now;
  } else if (g_candidateState != g_mainsState &&
             (uint32_t)(now - g_candidateSinceMs) >= (g_candidateState ? DEBOUNCE_MS : g_cfg.cap ? CAP_OFF_DEBOUNCE_MS : OFF_DEBOUNCE_MS)) {
    if (g_candidateState && g_mainsOffSinceMs != 0) {
      diagLog("MAINS", "OFF lasted %lu s", static_cast<unsigned long>((uint32_t)(now - g_mainsOffSinceMs) / 1000UL));
    }
    g_mainsState = g_candidateState;
    g_mainsOffSinceMs = g_mainsState ? 0 : (now == 0 ? 1 : now);
    setLed(g_mainsState);
    diagLog("MAINS", "Change -> %s", g_mainsState ? "220V_ON" : "220V_OFF");

    g_villagePendingSend = true;
    // On the last charge the bot comes first: a separate Telegram connection could use it all up.
    if (mainsKnown() && !onBackupCharge()) notifyPersonalStatusChange(g_mainsState);
  }

  // 2. Village bot immediate send / retry (5s, backoff 90s on 401/403/429) / heartbeat (10s)
  if (isVillageConfigured() && !g_needRepair && !mainsKnown()) {
    g_lastVillageSuccessMs = millis();
  } else if (isVillageConfigured() && !g_needRepair) {
    now = millis();
    bool rateOrAuthErr = (g_lastVillageHttpCode == 401 || g_lastVillageHttpCode == 403 || g_lastVillageHttpCode == 429);
    uint32_t interval = rateOrAuthErr ? AUTH_BACKOFF_MS : (g_villageLastFailed ? villageRetryMs() : villageHeartbeatMs());
    if (!g_cfg.cap && !g_villageLastFailed && !g_mainsState && g_mainsOffSinceMs != 0 &&
        (uint32_t)(now - g_mainsOffSinceMs) < OFF_BURST_DURATION_MS) {
      interval = OFF_BURST_INTERVAL_MS;
    }
    // 5 V has just gone and is not confirmed lost yet: a routine "power on" now would only delay the last report.
    const bool confirmingLoss = g_cfg.cap && g_mainsState && !g_candidateState;
    if (!confirmingLoss && (g_villagePendingSend || (uint32_t)(now - g_lastVillageAttemptMs) >= interval)) {
      if (g_cfg.bare && g_villageLastFailed) setLed(false);  // a send can block for seconds: never show a stale "link up"
      bool ok = sendToVillageBot(g_mainsState);
      g_villageLastFailed = !ok;
      g_villagePendingSend = false;
      g_lastVillageAttemptMs = millis();
    }
  } else {
    g_villagePendingSend = false;
    now = millis();
    if ((uint32_t)(now - g_lastVillageAttemptMs) >= PAIRING_POLL_MS) {
      g_lastVillageAttemptMs = now;
      if (requestVillagePairing()) {
        g_villagePendingSend = true;
      }
    }
  }

  updateLinkLed();
  maybeUploadLogs();

  // 3. Pull-OTA check (server-forced via /api/meter, or 60s after boot, then every 6 hours)
  now = millis();
  if (!otaMayInterruptLink()) {
    yield();
    return;
  }
  if (g_manualOtaChannel != OTA_CHANNEL_NONE) {
    int8_t channel = g_manualOtaChannel;
    g_manualOtaChannel = OTA_CHANNEL_NONE;
    g_otaForceRequested = false;
    g_otaInitialDone = true;
    g_lastOtaCheckMs = now;
    checkAndApplyOtaFrom(channel);
  } else if (g_otaForceRequested && !otaBackedOff()) {
    g_otaForceRequested = false;
    if (g_lastForcedOtaAttemptMs == 0 || (uint32_t)(now - g_lastForcedOtaAttemptMs) >= OTA_FORCE_COOLDOWN_MS) {
      g_otaInitialDone = true;
      g_lastOtaCheckMs = now;
      g_lastForcedOtaAttemptMs = now;
      checkAndApplyOta();
    }
  } else if (!g_otaInitialDone && (uint32_t)(now - g_bootMs) >= OTA_INITIAL_DELAY_MS) {
    g_otaForceRequested = false;
    g_otaInitialDone = true;
    g_lastOtaCheckMs = now;
    if (!otaBackedOff()) checkAndApplyOta();
  } else if (g_otaInitialDone && (uint32_t)(now - g_lastOtaCheckMs) >= OTA_INTERVAL_MS) {
    g_lastOtaCheckMs = now;
    checkAndApplyOta();
  }

  updateLinkLed();
  yield();
}
