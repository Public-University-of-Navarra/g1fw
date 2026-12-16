#include "imu.h"

#include <Arduino.h>
#include <Wire.h>
#include <mult.h>

// Driver real de la MPU-6050 (placa GY-521 en J501) por I2C, canal 5 del multiplexor,
// direccion 0x68 (AD0 a 0). Configuracion fija: acelerometro +-8 g y giroscopo
// +-2000 grados/s, filtro paso bajo de ~44 Hz y una muestra cada 10 ms (100 Hz).

namespace {
const int CANAL = 5;
const uint8_t DIR = 0x68;
const uint8_t PIN_AD0 = 26;

// Registros (mapa de registros de la MPU-6000/MPU-6050, InvenSense RM-MPU-6000A)
const uint8_t REG_SMPLRT_DIV = 0x19;
const uint8_t REG_CONFIG = 0x1A;
const uint8_t REG_GYRO_CONFIG = 0x1B;
const uint8_t REG_ACCEL_CONFIG = 0x1C;
const uint8_t REG_INT_ENABLE = 0x38;
const uint8_t REG_INT_STATUS = 0x3A;
const uint8_t REG_ACCEL_XOUT_H = 0x3B;  // 14 bytes: accel XYZ, temperatura y gyro XYZ
const uint8_t REG_PWR_MGMT_1 = 0x6B;
const uint8_t REG_WHO_AM_I = 0x75;

const uint8_t PWR_RESET = 0x80;     // DEVICE_RESET
const uint8_t PWR_PLL_X = 0x01;     // despierta y usa el reloj del giroscopo X (mas estable)
const uint8_t DIV_100HZ = 9;        // 1 kHz / (1 + 9) = 100 Hz
const uint8_t DLPF_44HZ = 0x03;     // con DLPF el giroscopo saca 1 kHz
const uint8_t GYRO_2000DPS = 0x18;  // FS_SEL = 3
const uint8_t ACCEL_8G = 0x10;      // AFS_SEL = 2
const uint8_t DATA_RDY_EN = 0x01;   // sin esto DATA_RDY_INT no se activa en INT_STATUS
const uint8_t DATA_RDY = 0x01;

const float LSB_POR_G = 4096.0f;  // a +-8 g
const float LSB_POR_DPS = 16.4f;  // a +-2000 grados/s
const uint32_t PERIODO_MS = 2;    // se mira DATA_RDY cada 2 ms: la muestra va con otro reloj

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

// 0x68 es la MPU-6050 original. Muchas GY-521 llevan un chip compatible que responde otro
// valor (0x70 MPU-6500, 0x71/0x73 MPU-9250/9255, 0x72, 0x98): los registros usados aqui
// son los mismos en todos.
bool id_valido(uint8_t id) {
  return id == 0x68 || id == 0x70 || id == 0x71 || id == 0x72 || id == 0x73 || id == 0x98;
}
}  // namespace

int imu_begin() {
  iniciado = false;
  pinMode(PIN_AD0, OUTPUT);
  digitalWrite(PIN_AD0, LOW);  // direccion 0x68

  uint8_t id = 0;
  if (leer(REG_WHO_AM_I, &id, 1) != FW_ERR_OK) return FW_ERR_NOT_FOUND;
  if (!id_valido(id)) return FW_ERR_NOT_FOUND;

  int err = escribir(REG_PWR_MGMT_1, PWR_RESET);
  if (err != FW_ERR_OK) return err;
  delay(100);                                 // setup-only: el reset tarda hasta 100 ms
  err = escribir(REG_PWR_MGMT_1, PWR_PLL_X);  // sale del modo sueno del arranque
  if (err == FW_ERR_OK) err = escribir(REG_CONFIG, DLPF_44HZ);
  if (err == FW_ERR_OK) err = escribir(REG_SMPLRT_DIV, DIV_100HZ);
  if (err == FW_ERR_OK) err = escribir(REG_GYRO_CONFIG, GYRO_2000DPS);
  if (err == FW_ERR_OK) err = escribir(REG_ACCEL_CONFIG, ACCEL_8G);
  if (err == FW_ERR_OK) err = escribir(REG_INT_ENABLE, DATA_RDY_EN);
  if (err != FW_ERR_OK) return err;
  delay(50);  // setup-only: el giroscopo tarda ~30 ms en arrancar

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
  int err = leer(REG_INT_STATUS, &estado, 1);  // leerlo borra el aviso
  if (err != FW_ERR_OK) return err;
  if (!(estado & DATA_RDY)) return FW_ERR_OK;  // aun no hay muestra nueva

  uint8_t buf[14];
  err = leer(REG_ACCEL_XOUT_H, buf, sizeof(buf));
  if (err != FW_ERR_OK) return err;

  // Todo a 0x00 o todo a 0xFF no es una medida: el bus o el chip estan mal
  bool ceros = true, unos = true;
  for (uint8_t i = 0; i < sizeof(buf); i++) {
    if (buf[i] != 0x00) ceros = false;
    if (buf[i] != 0xFF) unos = false;
  }
  if (ceros || unos) return FW_ERR_BAD_DATA;  // se conserva el ultimo dato valido

  // buf[6..7] es la temperatura: no se usa
  ultimo.ax = be16(&buf[0]) / LSB_POR_G;
  ultimo.ay = be16(&buf[2]) / LSB_POR_G;
  ultimo.az = be16(&buf[4]) / LSB_POR_G;
  ultimo.gx = be16(&buf[8]) / LSB_POR_DPS;
  ultimo.gy = be16(&buf[10]) / LSB_POR_DPS;
  ultimo.gz = be16(&buf[12]) / LSB_POR_DPS;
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
