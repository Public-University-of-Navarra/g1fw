#include "tof_front.h"

#include <Arduino.h>
#include <SparkFun_VL53L5CX_Library.h>
#include <Wire.h>
#include <fw_errors.h>
#include <mult.h>

// Driver real del VL53L5CX (colision frontal): canal 7 del multiplexor, 0x29, LPn en GPIO14.
// 4x4 zonas a 30 Hz, medicion continua. update() solo pregunta si hay frame y, si no, vuelve.

namespace {
const int CANAL = 7;
const uint8_t PIN_LPN = 14;  // alto = I2C activo
const uint8_t FILAS = 4;
const uint8_t COLS = 4;
const uint8_t ZONAS = FILAS * COLS;
const uint8_t HZ = 30;
const uint16_t MIN_MM = 20;
const uint16_t MAX_MM = 4000;
const uint16_t WIRE_MAX =
    128;  // bufer de Wire del ESP32: las transferencias se parten a este tamano

SparkFun_VL53L5CX sensor;
VL53L5CX_ResultsData medida;  // lo rellena la libreria

bool iniciado = false;
bool nueva = false;
bool hay_frame = false;
uint16_t zonas[ZONAS];  // ultimo frame valido, en mm
uint16_t minimo = TOF_FRONT_NO_TARGET;
uint32_t ultimo_frame_ms = 0;

// Una zona es valida con target_status 5 o 9 y distancia en rango.
uint16_t zona_mm(uint8_t i) {
  const uint8_t st = medida.target_status[i];
  const int16_t mm = medida.distance_mm[i];
  if ((st != 5 && st != 9) || mm < MIN_MM || mm > MAX_MM) return TOF_FRONT_NO_TARGET;
  return static_cast<uint16_t>(mm);
}
}  // namespace

int tof_front_begin() {
  iniciado = false;
  pinMode(PIN_LPN, OUTPUT);
  digitalWrite(PIN_LPN, HIGH);

  if (mult_select(CANAL) != FW_ERR_OK) return FW_ERR_NOT_FOUND;  // sin multiplexor no hay sensor
  sensor.setWireMaxPacketSize(WIRE_MAX);
  if (!sensor.begin()) return FW_ERR_NOT_FOUND;  // comprueba el ID y carga su firmware (segundos)
  if (!sensor.setResolution(ZONAS) || !sensor.setRangingFrequency(HZ)) return FW_ERR_BAD_DATA;
  if (!sensor.startRanging()) return FW_ERR_TIMEOUT;

  for (uint8_t i = 0; i < ZONAS; i++) zonas[i] = TOF_FRONT_NO_TARGET;
  hay_frame = false;
  iniciado = true;
  return FW_ERR_OK;
}

int tof_front_update() {
  nueva = false;
  if (!iniciado) return FW_ERR_NOT_INIT;

  const int err = mult_select(CANAL);  // antes de cada transferencia, aunque sea el mismo canal
  if (err != FW_ERR_OK) return err;
  if (!sensor.isDataReady()) return FW_ERR_OK;  // aun no hay frame nuevo
  if (!sensor.getRangingData(&medida)) return FW_ERR_TIMEOUT;

  uint16_t m = TOF_FRONT_NO_TARGET;
  for (uint8_t i = 0; i < ZONAS; i++) {
    zonas[i] = zona_mm(i);
    if (zonas[i] < m) m = zonas[i];
  }
  minimo = m;
  ultimo_frame_ms = millis();
  hay_frame = true;
  nueva = true;
  return FW_ERR_OK;
}

bool tof_front_new_data() { return nueva; }

uint16_t tof_front_get_min_mm() { return minimo; }

bool tof_front_obstacle(uint16_t threshold_mm) { return minimo < threshold_mm; }

uint16_t tof_front_get_zone_mm(uint8_t row, uint8_t col) {
  if (row >= FILAS || col >= COLS) return TOF_FRONT_NO_TARGET;
  return zonas[row * COLS + col];
}

uint32_t tof_front_get_age_ms() {
  return hay_frame ? millis() - ultimo_frame_ms : UINT32_MAX;  // sin frame: lo mas viejo posible
}
