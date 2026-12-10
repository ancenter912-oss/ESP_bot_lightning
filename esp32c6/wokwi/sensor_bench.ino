#include <Arduino.h>
#include <stdarg.h>

static const uint8_t PIN_OPTO = 10;
static const uint8_t OPTO_ACTIVE_LEVEL = LOW;

static const uint8_t PIN_VOLTAGE = 2;

static const uint8_t PIN_RESET_CFG = 11;
static const uint8_t PIN_BOOT_BTN = 9;
static const uint8_t RESET_ACTIVE_LEVEL = LOW;

static const uint8_t PIN_LED = 8;
static const uint8_t LED_ON_RED = 0;
static const uint8_t LED_ON_GREEN = 24;
static const uint8_t LED_ON_BLUE = 0;

static const float DEFAULT_VOLTS_PER_MV = 0.575f;
static const float VOLTS_NOISE_FLOOR = 25.0f;
static const float VOLTS_SMOOTHING = 0.2f;
static const float VSET_MIN_VOLTS = 90.0f;
static const float VSET_MAX_VOLTS = 280.0f;
static const float VSET_MIN_RAW_MV = 40.0f;
static const uint32_t SAMPLE_WINDOW_MS = 60;               // 3 periods of 50 Hz
static const uint16_t OPTO_MIN_ACTIVE_SAMPLES = 3;         // noise rejection threshold
static const uint32_t DEBOUNCE_MS = 3000;                  // 3 sec confirmation for 220V_ON
static const uint32_t OFF_DEBOUNCE_MS = 10000;             // 10 sec of no 50 Hz before 220V_OFF (filters short opto dropouts)
static const uint32_t GLITCH_LOG_MIN_MS = 1000;            // log unconfirmed dropouts at least this long
static const uint32_t REPORT_MS = 2000;
static const uint32_t WOKWI_ADC_FULL_SCALE_MV = 5000;
static const uint32_t ADC_MAX_COUNT = 4095;

struct {
  float volts_per_mv = DEFAULT_VOLTS_PER_MV;
} g_cfg;

bool g_mainsState = false;
bool g_candidateState = false;
uint32_t g_candidateSinceMs = 0;
uint32_t g_mainsOffSinceMs = 0;
uint32_t g_mainsGlitchCount = 0;
uint32_t g_lastGlitchMs = 0;

void diagLog(const char* tag, const char* fmt, ...) {
  char msg[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  Serial.printf("[%lu][%s] %s\n", static_cast<unsigned long>(millis() / 1000UL), tag, msg);
}

void setLed(bool on) {
  rgbLedWrite(PIN_LED, on ? LED_ON_RED : 0, on ? LED_ON_GREEN : 0, on ? LED_ON_BLUE : 0);
}

static volatile float g_voltsRawMv = 0.0f;

float mainsVolts() {
  float volts = g_voltsRawMv * g_cfg.volts_per_mv;
  return volts < VOLTS_NOISE_FLOOR ? 0.0f : volts;
}

static const uint8_t OPTO_NO_RESULT = 0xFF;
static volatile uint8_t g_optoWindowResult = OPTO_NO_RESULT;  // 0 = no mains, 1 = mains present
static TaskHandle_t g_optoTask = nullptr;

static void optoSamplerTask(void*) {
  TickType_t lastWake = xTaskGetTickCount();
  uint32_t windowStartMs = millis();
  uint32_t activeHits = 0;
  uint32_t samples = 0;
  uint64_t sumMv = 0;
  uint64_t sumSqMv = 0;
  for (;;) {
    uint32_t mv = analogRead(PIN_VOLTAGE) * WOKWI_ADC_FULL_SCALE_MV / ADC_MAX_COUNT;
    sumMv += mv;
    sumSqMv += static_cast<uint64_t>(mv) * mv;
    samples++;
    if (digitalRead(PIN_OPTO) == OPTO_ACTIVE_LEVEL) {
      activeHits++;
    }
    vTaskDelayUntil(&lastWake, 1);  // 1 tick = 1 ms on Arduino-ESP32 (CONFIG_FREERTOS_HZ=1000)
    if ((uint32_t)(millis() - windowStartMs) >= SAMPLE_WINDOW_MS) {
      g_optoWindowResult = (activeHits >= OPTO_MIN_ACTIVE_SAMPLES) ? 1 : 0;
      float mean = static_cast<float>(sumMv) / samples;
      float variance = static_cast<float>(sumSqMv) / samples - mean * mean;
      float rms = variance > 0.0f ? sqrtf(variance) : 0.0f;
      g_voltsRawMv = g_voltsRawMv + (rms - g_voltsRawMv) * VOLTS_SMOOTHING;
      samples = 0;
      sumMv = 0;
      sumSqMv = 0;
      activeHits = 0;
      windowStartMs = millis();
    }
  }
}

void startOptoSampler() {
  if (g_optoTask != nullptr) return;
  // Priority above loopTask (1) so sampling stays on schedule while loop() does TLS/HTTP work.
  if (xTaskCreate(optoSamplerTask, "opto", 4096, nullptr, 2, &g_optoTask) != pdPASS) {
    g_optoTask = nullptr;
    diagLog("MAINS", "Opto sampler task failed to start; using blocking fallback");
  }
}

// Blocking single-window measurement; only used if the sampler task could not be created.
static bool sampleMains50HzBlocking() {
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

// Non-blocking: latest finished 60 ms window. Before the first window completes (~60 ms after
// start) waits for it, so the initial boot reading is always valid.
bool sampleMains50Hz() {
  if (g_optoTask == nullptr) return sampleMains50HzBlocking();
  uint32_t waitStartMs = millis();
  while (g_optoWindowResult == OPTO_NO_RESULT && (uint32_t)(millis() - waitStartMs) < 500) {
    delay(5);
  }
  return g_optoWindowResult == 1;
}


void setup() {
  Serial.begin(115200);
  pinMode(PIN_OPTO, INPUT_PULLUP);
  analogSetPinAttenuation(PIN_VOLTAGE, ADC_11db);
  startOptoSampler();
  g_mainsState = sampleMains50Hz();
  g_candidateState = g_mainsState;
  g_candidateSinceMs = millis();
  setLed(g_mainsState);
  diagLog("MAINS", "Initial=%s", g_mainsState ? "220V_ON" : "220V_OFF");
}

void loop() {
  bool rawMains = sampleMains50Hz();
  uint32_t now = millis();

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
             (uint32_t)(now - g_candidateSinceMs) >= (g_candidateState ? DEBOUNCE_MS : OFF_DEBOUNCE_MS)) {
    if (g_candidateState && g_mainsOffSinceMs != 0) {
      diagLog("MAINS", "OFF lasted %lu s", static_cast<unsigned long>((uint32_t)(now - g_mainsOffSinceMs) / 1000UL));
    }
    g_mainsState = g_candidateState;
    g_mainsOffSinceMs = g_mainsState ? 0 : (now == 0 ? 1 : now);
    setLed(g_mainsState);
    diagLog("MAINS", "Change -> %s volts=%.0f", g_mainsState ? "220V_ON" : "220V_OFF", mainsVolts());

  }

  static uint32_t lastReportMs = 0;
  if (millis() - lastReportMs >= REPORT_MS) {
    lastReportMs = millis();
    diagLog("BENCH", "state=%s volts=%.0f raw_mv=%.1f", g_mainsState ? "ON" : "OFF", mainsVolts(), g_voltsRawMv);
  }
  delay(2);
}
