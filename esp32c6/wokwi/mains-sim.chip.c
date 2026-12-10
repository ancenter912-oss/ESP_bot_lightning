#include "wokwi-api.h"
#include <math.h>
#include <stdlib.h>

typedef struct {
  pin_t opto;
  pin_t vout;
  uint32_t volts_attr;
} chip_state_t;

static const float MAINS_HZ = 50.0f;
static const float BIAS_V = 1.65f;
static const float SENSOR_VOLTS_PER_MV = 0.575f;
static const float OPTO_THRESHOLD_V = 90.0f;
static const uint32_t STEP_US = 250;

static void tick(void *user_data) {
  chip_state_t *chip = (chip_state_t *)user_data;
  float volts = attr_read_float(chip->volts_attr);
  float seconds = (float)(get_sim_nanos() % 1000000000ULL) / 1e9f;
  float wave = sinf(6.2831853f * MAINS_HZ * seconds);
  float peak = volts / SENSOR_VOLTS_PER_MV / 1000.0f * 1.4142136f;
  pin_dac_write(chip->vout, BIAS_V + peak * wave);
  pin_write(chip->opto, (volts >= OPTO_THRESHOLD_V && wave > 0.3f) ? LOW : HIGH);
}

void chip_init(void) {
  chip_state_t *chip = malloc(sizeof(chip_state_t));
  chip->opto = pin_init("OPTO", OUTPUT_HIGH);
  chip->vout = pin_init("VOUT", ANALOG);
  chip->volts_attr = attr_init_float("volts", 230.0f);
  const timer_config_t config = {.callback = tick, .user_data = chip};
  timer_start(timer_init(&config), STEP_US, true);
}
