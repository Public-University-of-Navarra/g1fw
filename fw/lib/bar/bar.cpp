#include "bar.h"

#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <mult.h>

// Driver real del BMP581 (modulo SEN0667) por I2C, canal 3 del multiplexor, direccion 0x47.
// Modo forzado: se dispara una medida y se recoge cuando esta lista, sin esperar.
// Sin filtro IIR (retrasaria la medida) y sobremuestreo x8 en presion.
// Calibracion: media de 30 medidas, una cada 100 ms, como presion de referencia P0.
// Despues, una medida cada 40 ms (25 Hz) y altura relativa a P0.

namespace {
const int CANAL = 3;
const uint8_t DIR = 0x47;

// Registros (hoja de datos BST-BMP581-DS004)
const uint8_t REG_CHIP_ID = 0x01;
const uint8_t REG_INT_SOURCE = 0x15;
const uint8_t REG_TEMP_XLSB = 0x1D;  // 6 bytes: temperatura y presion, de XLSB a MSB
const uint8_t REG_INT_STATUS = 0x27;
const uint8_t REG_STATUS = 0x28;
const uint8_t REG_DSP_IIR = 0x31;
const uint8_t REG_OSR_CONFIG = 0x36;
const uint8_t REG_ODR_CONFIG = 0x37;
const uint8_t REG_CMD = 0x7E;

const uint8_t CMD_RESET = 0xB6;
const uint8_t DRDY = 0x01;         // INT_STATUS: dato listo
const uint8_t NVM_RDY = 0x02;      // STATUS: NVM leida tras el arranque
const uint8_t NVM_ERR = 0x04;      // STATUS: error al leer la NVM
const uint8_t OSR_P8_T1 = 0x58;    // press_en | osr_p = x8 | osr_t = x1
const uint8_t ODR_STANDBY = 0x80;  // deep_dis: sin modo de sueno profundo
const uint8_t ODR_FORZADO = 0x82;  // deep_dis | pwr_mode = forzado

const uint32_t CALIB_MS = 100;  // una muestra de calibracion cada 100 ms
const int CALIB_MUESTRAS = 30;
const uint32_t LECTURA_MS = 40;   // 25 Hz, como en la tabla de frecuencias
const uint32_t MAX_CONV_MS = 20;  // la medida tarda unos 7 ms: si a los 20 no esta, timeout
const float MIN_HPA = 300.0f;     // rango del sensor
const float MAX_HPA = 1250.0f;

bool iniciado = false;
bool midiendo = false;  // hay una medida forzada en curso
bool calibrado = false;
bool nueva = false;
float suma_hpa = 0.0f;
int muestras = 0;
float p0_hpa = NAN;
float altura_m = NAN;
uint32_t disparo_ms = 0;

int escribir(uint8_t reg, uint8_t valor) {
  const int err = mult_select(CANAL);
  if (err != FW_ERR_OK) return err;
  Wire.beginTransmission(DIR);
  Wire.write(reg);
  Wire.write(valor);
  return Wire.endTransmission() == 0 ? FW_ERR_OK : FW_ERR_TIMEOUT;
}

int leer(uint8_t reg, uint8_t* buf, uint8_t n) {
  const int err = mult_select(CANAL);
  if (err != FW_ERR_OK) return err;
  Wire.beginTransmission(DIR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return FW_ERR_TIMEOUT;
  if (Wire.requestFrom(DIR, n) != n) return FW_ERR_TIMEOUT;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return FW_ERR_OK;
}

int disparar() {
  // El periodo cuenta desde aqui aunque falle: si el sensor no responde se reintenta en el
  // siguiente periodo, no en cada vuelta
  disparo_ms = millis();
  const int err = escribir(REG_ODR_CONFIG, ODR_FORZADO);
  midiendo = (err == FW_ERR_OK);
  return err;
}
}  // namespace

int bar_begin() {
  iniciado = false;
  calibrado = false;
  nueva = false;
  midiendo = false;
  suma_hpa = 0.0f;
  muestras = 0;
  p0_hpa = NAN;
  altura_m = NAN;

  uint8_t id = 0;
  if (leer(REG_CHIP_ID, &id, 1) != FW_ERR_OK) return FW_ERR_NOT_FOUND;
  if (id != 0x50 && id != 0x51) return FW_ERR_NOT_FOUND;  // BMP581 / BMP585

  int err = escribir(REG_CMD, CMD_RESET);
  if (err != FW_ERR_OK) return err;
  delay(3);  // setup-only: el reset tarda 2 ms

  uint8_t st = 0;
  err = leer(REG_STATUS, &st, 1);
  if (err != FW_ERR_OK) return err;
  if (!(st & NVM_RDY) || (st & NVM_ERR)) return FW_ERR_BAD_DATA;

  err = escribir(REG_ODR_CONFIG, ODR_STANDBY);              // la configuracion se cambia en reposo
  if (err == FW_ERR_OK) err = escribir(REG_DSP_IIR, 0x00);  // sin filtro IIR
  if (err == FW_ERR_OK) err = escribir(REG_OSR_CONFIG, OSR_P8_T1);
  if (err == FW_ERR_OK) err = escribir(REG_INT_SOURCE, DRDY);  // activa el aviso de dato listo
  if (err != FW_ERR_OK) return err;

  iniciado = true;
  disparo_ms = millis();
  return disparar();
}

int bar_update() {
  nueva = false;
  if (!iniciado) return FW_ERR_NOT_INIT;

  const uint32_t ahora = millis();

  if (!midiendo) {
    // Toca otra medida? 100 ms durante la calibracion, 40 ms despues
    const uint32_t periodo = calibrado ? LECTURA_MS : CALIB_MS;
    if (ahora - disparo_ms < periodo) return FW_ERR_OK;
    return disparar();
  }

  uint8_t estado = 0;
  int err = leer(REG_INT_STATUS, &estado, 1);  // leerlo borra el aviso
  if (err != FW_ERR_OK) {
    midiendo = false;  // se abandona esta medida; la siguiente, en el siguiente periodo
    return err;
  }
  if (!(estado & DRDY)) {
    if (ahora - disparo_ms < MAX_CONV_MS) return FW_ERR_OK;  // aun midiendo
    midiendo = false;  // se pierde esta medida; el siguiente periodo dispara otra
    return FW_ERR_TIMEOUT;
  }
  midiendo = false;

  uint8_t buf[6];
  err = leer(REG_TEMP_XLSB, buf, sizeof(buf));
  if (err != FW_ERR_OK) return err;

  // Presion: 24 bits sin signo en Pa x 64
  const uint32_t raw = (uint32_t)buf[3] | ((uint32_t)buf[4] << 8) | ((uint32_t)buf[5] << 16);
  const float hpa = raw / 64.0f / 100.0f;
  if (hpa < MIN_HPA || hpa > MAX_HPA) return FW_ERR_BAD_DATA;  // se conserva la ultima

  if (!calibrado) {
    suma_hpa += hpa;
    if (++muestras < CALIB_MUESTRAS) return FW_ERR_OK;
    p0_hpa = suma_hpa / CALIB_MUESTRAS;
    calibrado = true;
  }

  altura_m = 44330.0f * (1.0f - powf(hpa / p0_hpa, 0.1903f));
  nueva = true;
  return FW_ERR_OK;
}

float bar_get_height_m() { return calibrado ? altura_m : NAN; }

bool bar_is_calibrated() { return calibrado; }

bool bar_new_data() { return nueva; }
