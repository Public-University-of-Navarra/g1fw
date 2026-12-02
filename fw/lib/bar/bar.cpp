
#include "bar.h"

#include <Arduino.h>
#include <math.h>

// Periodos de funcionamiento
static const unsigned long CALIBRATION_MS = 100;
static const unsigned long READING_MS = 40;
static const int CALIBRATION_SAMPLES = 30;

// Estado del altimetro
static bool initialized = false;
static bool calibrated = false;
static bool new_data = false;

// Variables de calibracion
static float P0 = NAN;
static float pressure_sum = 0.0f;
static int sample_count = 0;

// Ultimos valores validos
static float height_m = NAN;
static float pressure_hpa = NAN;

// Contador de lecturas
static unsigned long reading_count = 0;

// Control del tiempo
static unsigned long last_sample_ms = 0;
static unsigned long last_reading_ms = 0;

// Inicializacion
int bar_begin() {
  initialized = true;
  calibrated = false;
  new_data = false;

  P0 = NAN;
  pressure_sum = 0.0f;
  sample_count = 0;

  height_m = NAN;
  pressure_hpa = NAN;
  reading_count = 0;

  last_sample_ms = millis();
  last_reading_ms = millis();

  return FW_ERR_OK;
}

// Actualizacion no bloqueante
int bar_update() {
  new_data = false;

  if (!initialized) {
    return FW_ERR_NOT_INIT;
  }

  unsigned long now = millis();

  // CALIBRACION: 30 muestras cada 100 ms
  if (!calibrated) {
    if (now - last_sample_ms < CALIBRATION_MS) {
      return FW_ERR_OK;
    }

    last_sample_ms = now;

    // Presion ficticia alrededor de 1013.25 hPa
    float pressure =
        1013.25f + ((sample_count % 3) - 1) * 0.002f;

    pressure_sum += pressure;
    sample_count++;

    if (sample_count == CALIBRATION_SAMPLES) {
      P0 = pressure_sum / CALIBRATION_SAMPLES;

      pressure_hpa = P0;
      height_m = 0.0f;

      calibrated = true;
      new_data = true;
      last_reading_ms = now;
    }

    return FW_ERR_OK;
  }

  // Una lectura cada 40 ms
  if (now - last_reading_ms < READING_MS) {
    return FW_ERR_OK;
  }

  last_reading_ms = now;
  reading_count++;

  // Error simulado cada 20 lecturas
  if (reading_count % 20 == 0) {
    return FW_ERR_TIMEOUT;
  }

  // Simular pequenas variaciones de altura
  float simulated_height =
      ((reading_count % 5) - 2) * 0.01f;

  // Simular una presion coherente con la altura
  pressure_hpa =
      P0 * powf(1.0f - simulated_height / 44330.0f,
                1.0f / 0.1903f);

  // Calcular altura respecto a P0
  height_m =
      44330.0f *
      (1.0f - powf(pressure_hpa / P0, 0.1903f));

  new_data = true;

  return FW_ERR_OK;
}

// Ultima altura valida
float bar_get_height_m() { return height_m; }

// Estado de calibracion
bool bar_is_calibrated() { return calibrated; }

// Indicar nueva lectura
bool bar_new_data() { return new_data; }
