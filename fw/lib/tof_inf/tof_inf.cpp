#include "tof_inf.h"

#include <Arduino.h>
#include <SparkFun_VL53L1X.h>
#include <Wire.h>
#include <fw_errors.h>
#include <mult.h>

// Driver real del VL53L1X (colision inferior): canal 6 del multiplexor, 0x29, XSHUT en GPIO25.
// Modo corto (hasta 1,3 m, el que mejor aguanta la luz ambiente) con una medida cada 24 ms.
// El sensor mide solo; update() solo pregunta si hay dato y, si no, vuelve.

namespace {
const int CANAL = 6;
const uint8_t PIN_XSHUT = 25;  // alto = encendido
const uint16_t PRESUPUESTO_MS = 20;
const uint16_t PERIODO_MS = 24;  // ST recomienda unos ms mas que el presupuesto (~42 Hz)
const uint16_t MIN_MM = 40;      // rango valido del modo corto
const uint16_t MAX_MM = 1300;

SFEVL53L1X sensor(Wire);
bool iniciado = false;
bool nueva = false;
uint16_t ultima_mm = 0;
}  // namespace

int tof_inf_begin() {
  iniciado = false;
  pinMode(PIN_XSHUT, OUTPUT);
  digitalWrite(PIN_XSHUT, HIGH);
  delay(2);  // setup-only: el sensor necesita 1,2 ms tras subir XSHUT

  if (mult_select(CANAL) != FW_ERR_OK) return FW_ERR_NOT_FOUND;  // sin multiplexor no hay sensor
  if (sensor.begin() != 0) return FW_ERR_NOT_FOUND;              // no responde o el ID no es 0xEACC
  sensor.setDistanceModeShort();
  sensor.setTimingBudgetInMs(PRESUPUESTO_MS);
  sensor.setIntermeasurementPeriod(PERIODO_MS);
  sensor.startRanging();
  iniciado = true;
  return FW_ERR_OK;
}

int tof_inf_update() {
  nueva = false;
  if (!iniciado) return FW_ERR_NOT_INIT;

  const int err = mult_select(CANAL);  // antes de cada transferencia, aunque sea el mismo canal
  if (err != FW_ERR_OK) return err;
  if (!sensor.checkForDataReady()) return FW_ERR_OK;  // aun no hay medida nueva

  const uint8_t estado = sensor.getRangeStatus();  // 0 = medida valida
  const uint16_t mm = sensor.getDistance();
  sensor.clearInterrupt();  // deja al sensor empezar la siguiente
  if (estado != 0 || mm < MIN_MM || mm > MAX_MM) return FW_ERR_BAD_DATA;  // se conserva la ultima

  ultima_mm = mm;
  nueva = true;
  return FW_ERR_OK;
}

bool tof_inf_new_data() { return nueva; }

uint16_t tof_inf_get_mm() { return ultima_mm; }
