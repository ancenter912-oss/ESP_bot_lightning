import io
import re
from pathlib import Path

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / "light_sensor_esp32c6_opto" / "light_sensor_esp32c6_opto.ino"


def between(text, start, end, include_end=False):
    a = text.index(start)
    b = text.index(end, a)
    return text[a:b + (len(end) if include_end else 0)]


def main():
    s = io.open(SOURCE, encoding="utf-8").read()
    pins = between(s, "static const uint8_t PIN_OPTO", "static const float VSET_MIN_RAW_MV = 40.0f;", True)
    timing = "\n".join(
        re.search(r"^static const \w+ %s = .*$" % name, s, re.M).group(0)
        for name in ("SAMPLE_WINDOW_MS", "OPTO_MIN_ACTIVE_SAMPLES", "DEBOUNCE_MS", "OFF_DEBOUNCE_MS", "GLITCH_LOG_MIN_MS")
    )
    set_led = between(s, "void setLed(bool on) {", "\n}\n", True)
    volts = between(s, "static volatile float g_voltsRawMv", "\n}\n", True)
    sampler = between(s, "static const uint8_t OPTO_NO_RESULT", "// LittleFS Config Storage")
    sampler = sampler[: sampler.rindex("// ====")]
    debounce = between(s, "  bool rawMains = sampleMains50Hz();", "    notifyPersonalStatusChange(g_mainsState);\n  }\n", True)
    debounce = debounce.replace("    g_villagePendingSend = true;\n", "").replace("    notifyPersonalStatusChange(g_mainsState);\n", "")

    sampler = sampler.replace("analogReadMilliVolts(PIN_VOLTAGE)", "analogRead(PIN_VOLTAGE) * WOKWI_ADC_FULL_SCALE_MV / ADC_MAX_COUNT")

    out = f"""#include <Arduino.h>
#include <stdarg.h>

{pins}
{timing}
static const uint32_t REPORT_MS = 2000;
static const uint32_t WOKWI_ADC_FULL_SCALE_MV = 5000;
static const uint32_t ADC_MAX_COUNT = 4095;

struct {{
  float volts_per_mv = DEFAULT_VOLTS_PER_MV;
}} g_cfg;

bool g_mainsState = false;
bool g_candidateState = false;
uint32_t g_candidateSinceMs = 0;
uint32_t g_mainsOffSinceMs = 0;
uint32_t g_mainsGlitchCount = 0;
uint32_t g_lastGlitchMs = 0;

void diagLog(const char* tag, const char* fmt, ...) {{
  char msg[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  Serial.printf("[%lu][%s] %s\\n", static_cast<unsigned long>(millis() / 1000UL), tag, msg);
}}

{set_led}
{volts}
{sampler}
void setup() {{
  Serial.begin(115200);
  pinMode(PIN_OPTO, INPUT_PULLUP);
  analogSetPinAttenuation(PIN_VOLTAGE, ADC_11db);
  startOptoSampler();
  g_mainsState = sampleMains50Hz();
  g_candidateState = g_mainsState;
  g_candidateSinceMs = millis();
  setLed(g_mainsState);
  diagLog("MAINS", "Initial=%s", g_mainsState ? "220V_ON" : "220V_OFF");
}}

void loop() {{
{debounce}
  static uint32_t lastReportMs = 0;
  if (millis() - lastReportMs >= REPORT_MS) {{
    lastReportMs = millis();
    diagLog("BENCH", "state=%s volts=%.0f raw_mv=%.1f", g_mainsState ? "ON" : "OFF", mainsVolts(), g_voltsRawMv);
  }}
  delay(2);
}}
"""
    io.open(HERE / "sensor_bench.ino", "w", encoding="utf-8", newline="\n").write(out)
    print("sensor_bench.ino written")


if __name__ == "__main__":
    main()
