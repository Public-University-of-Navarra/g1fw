#include "imu.h"

#include <Arduino.h>
#include <Wire.h>
#include <mult.h>

// Driver real del ICM-40609-D por I2C, canal 5 del multiplexor, direccion 0x68 (AD0 a 0).
// Configuracion fija: acelerometro +-8 g y giroscopo +-2000 grados/s, los dos a 100 Hz.

namespace {
const int CANAL = 5;
const uint8_t DIR = 0x68;
const uint8_t PIN_AD0 = 26;

// Registros del banco 0 (datasheet ICM-40609-D)
const uint8_t REG_DEVICE_CONFIG = 0x11;
const uint8_t REG_INT_STATUS = 0x2D;
const uint8_t REG_ACCEL_X1 = 0x1F;  // de aqui salen 12 bytes: accel XYZ y gyro XYZ
const uint8_t REG_PWR_MGMT0 = 0x4E;
const uint8_t REG_GYRO_CONFIG0 = 0x4F;
const uint8_t REG_ACCEL_CONFIG0 = 0x50;
const uint8_t REG_WHO_AM_I = 0x75;
const uint8_t WHO_AM_I = 0x3B;

const uint8_t GYRO_2000DPS_100HZ = 0x08;  // FS_SEL 0 = +-2000 grados/s
const uint8_t ACCEL_8G_100HZ = (2 << 5) | 0x08;
const uint8_t ACCEL_GYRO_LN = 0x0F;  // los dos en modo de bajo ruido
const uint8_t DATA_RDY = 0x08;

const float LSB_POR_G = 4096.0f;  // a +-8 g
const float LSB_POR_DPS = 16.4f;  // a +-2000 grados/s
const int16_t SIN_DATO = -32768;  // el sensor lo da cuando aun no hay muestra
const uint32_t PERIODO_MS = 2;    // se mira DATA_RDY cada 2 ms: el ODR (100 Hz) va con otro reloj

bool iniciado = false;
bool nueva = false;
bool hay_dato = false;
imu_data_t ultimo = {0, 0, 0, 0, 0, 0};
uint32_t ultimo_ms = 0;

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

int16_t be16(const uint8_t* p) { return static_cast<int16_t>((p[0] << 8) | p[1]); }
}  // namespace

int imu_begin() {
  iniciado = false;
  pinMode(PIN_AD0, OUTPUT);
  digitalWrite(PIN_AD0, LOW);  // direccion 0x68

  uint8_t id = 0;
  if (leer(REG_WHO_AM_I, &id, 1) != FW_ERR_OK) return FW_ERR_NOT_FOUND;
  if (id != WHO_AM_I) return FW_ERR_NOT_FOUND;

  int err = escribir(REG_DEVICE_CONFIG, 0x01);  // reset software
  if (err != FW_ERR_OK) return err;
  delay(2);  // setup-only: el reset tarda 1 ms
  err = escribir(REG_GYRO_CONFIG0, GYRO_2000DPS_100HZ);
  if (err == FW_ERR_OK) err = escribir(REG_ACCEL_CONFIG0, ACCEL_8G_100HZ);
  if (err == FW_ERR_OK) err = escribir(REG_PWR_MGMT0, ACCEL_GYRO_LN);
  if (err != FW_ERR_OK) return err;
  delay(50);  // setup-only: el giroscopio necesita unos 45 ms para arrancar

  hay_dato = false;
  ultimo_ms = millis();
  iniciado = true;
  return FW_ERR_OK;
}

int imu_update() {
  nueva = false;
  if (!iniciado) return FW_ERR_NOT_INIT;

  const uint32_t ahora = millis();
  if (ahora - ultimo_ms < PERIODO_MS) return FW_ERR_OK;  // todavia no toca
  ultimo_ms = ahora;

  uint8_t estado = 0;
  int err = leer(REG_INT_STATUS, &estado, 1);
  if (err != FW_ERR_OK) return err;
  if (!(estado & DATA_RDY)) return FW_ERR_OK;  // aun no hay muestra nueva

  uint8_t buf[12];
  err = leer(REG_ACCEL_X1, buf, sizeof(buf));
  if (err != FW_ERR_OK) return err;

  int16_t raw[6];
  for (int i = 0; i < 6; i++) {
    raw[i] = be16(&buf[2 * i]);
    if (raw[i] == SIN_DATO) return FW_ERR_BAD_DATA;  // se conserva el ultimo dato valido
  }
  ultimo.ax = raw[0] / LSB_POR_G;
  ultimo.ay = raw[1] / LSB_POR_G;
  ultimo.az = raw[2] / LSB_POR_G;
  ultimo.gx = raw[3] / LSB_POR_DPS;
  ultimo.gy = raw[4] / LSB_POR_DPS;
  ultimo.gz = raw[5] / LSB_POR_DPS;
  hay_dato = true;
  nueva = true;
  return FW_ERR_OK;
}

bool imu_new_data() { return nueva; }

int imu_get_state(imu_data_t* out) {
  if (out == NULL) return FW_ERR_BAD_PARAM;
  if (!hay_dato) return FW_ERR_NO_DATA;
  *out = ultimo;
  return FW_ERR_OK;
}
