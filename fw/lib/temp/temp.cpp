#include "temp.h"

#include <Arduino.h>
#include <DallasTemperature.h>
#include <OneWire.h>

// Driver real de la sonda DS18B20 (una sola en el bus 1-Wire, DQ en GPIO4).
// La conversion es no bloqueante: se lanza, se vuelve, y se lee cuando ha pasado su tiempo.

namespace {
const uint8_t PIN_DQ = 4;
const uint8_t RESOLUCION = 12;       // 0,0625 C
const uint32_t PERIODO_MS = 5000;    // una medida cada 5 s: la temperatura cambia despacio
const uint32_t CONVERSION_MS = 750;  // tiempo de conversion a 12 bits (datasheet)
const uint8_t FAMILIA_DS18B20 = 0x28;
const float ARRANQUE_C = 85.0f;  // valor de reset del registro, no es una medida

OneWire bus(PIN_DQ);
DallasTemperature sondas(&bus);
DeviceAddress dir;  // 8 bytes de codigo ROM

bool iniciado = false;
bool nueva = false;
float ultima_c = NAN;
uint32_t pedida_ms = 0;
bool convirtiendo = false;

void pedir_conversion() {
  sondas.requestTemperaturesByAddress(dir);
  pedida_ms = millis();
  convirtiendo = true;
}
}  // namespace

int temp_begin() {
  iniciado = false;
  sondas.begin();
  if (!sondas.getAddress(dir, 0)) return FW_ERR_NOT_FOUND;  // nadie responde en el bus
  if (dir[0] != FAMILIA_DS18B20) return FW_ERR_NOT_FOUND;   // responde, pero no es un DS18B20
  if (!sondas.setResolution(dir, RESOLUCION)) return FW_ERR_BAD_DATA;
  sondas.setWaitForConversion(false);
  pedir_conversion();
  iniciado = true;
  return FW_ERR_OK;
}

int temp_update() {
  nueva = false;
  if (!iniciado) return FW_ERR_NOT_INIT;
  const uint32_t desde = millis() - pedida_ms;
  if (convirtiendo) {
    if (desde < CONVERSION_MS) return FW_ERR_OK;  // la conversion no ha acabado
  } else {
    if (desde >= PERIODO_MS) pedir_conversion();  // toca otra medida
    return FW_ERR_OK;
  }
  convirtiendo = false;

  // getTempC lee los 9 bytes de memoria y comprueba el CRC; si falla da DEVICE_DISCONNECTED_C
  const float c = sondas.getTempC(dir);
  if (c == DEVICE_DISCONNECTED_C || c == ARRANQUE_C || c < -55.0f || c > 125.0f) {
    return FW_ERR_BAD_DATA;  // se conserva la ultima lectura valida
  }
  ultima_c = c;
  nueva = true;
  return FW_ERR_OK;
}

bool temp_new_data() { return nueva; }

float temp_get_c() { return ultima_c; }
