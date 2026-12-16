#include <Arduino.h>
#include <Wire.h>
#include <bar.h>
#include <camera.h>
#include <fw_errors.h>
#include <imu.h>
#include <mult.h>
#include <temp.h>
#include <tof_front.h>
#include <tof_inf.h>

// Tareas de FreeRTOS (ver "Ejecucion con FreeRTOS" en fw/README.md):
// - tarea_i2c: la unica que usa Wire y el multiplexor. Llama a los loop_X() de los sensores I2C
//   sin parar; cada libreria decide con millis() si le toca leer, asi que ninguna espera.
// - tarea_temp: la sonda 1-Wire, en el otro nucleo, porque no comparte bus con nadie.
// Cada componente solo rellena su setup_X() / loop_X(), igual que antes.

namespace {
const uint32_t I2C_HZ = 400000;  // maximo del TCA9548A
const uint32_t PILA = 8192;      // bytes de pila por tarea
const UBaseType_t PRIO_I2C = 3;  // las colisiones son lo urgente
const UBaseType_t PRIO_TEMP = 1;
const BaseType_t NUCLEO_I2C = 1;
const BaseType_t NUCLEO_TEMP = 0;
}  // namespace

static void setup_i2c() {
  Wire.begin(33, 32);
  Wire.setClock(I2C_HZ);
}
static void setup_mult() {
  const int err = mult_begin();
  if (err != FW_ERR_OK) Serial.printf("[mult] ERR code=%d\n", err);
}
static void loop_mult() {}

static bool imu_ok = false;
static void setup_imu() {
  const int err = imu_begin();
  imu_ok = (err == FW_ERR_OK);
  if (!imu_ok) Serial.printf("[imu] ERR code=%d\n", err);
}
static void loop_imu() {
  if (!imu_ok) return;  // sin IMU, el error ya salio en setup; no se repite en cada vuelta
  const int err = imu_update();
  static uint32_t last_err = 0;  // los errores tambien, como mucho uno cada 100 ms
  static uint32_t errores = 0;
  static int ultimo_err = FW_ERR_OK;
  if (err != FW_ERR_OK) {
    errores++;
    ultimo_err = err;
  }
  if (errores > 0 && millis() - last_err >= 100) {
    last_err = millis();
    Serial.printf("[imu] ERR code=%d n=%lu\n", ultimo_err, static_cast<unsigned long>(errores));
    errores = 0;
  }

  static uint32_t last = 0;  // como mucho una linea cada 100 ms
  imu_data_t d;
  if (!imu_new_data() || millis() - last < 100 || imu_get_state(&d) != FW_ERR_OK) return;
  last = millis();
  Serial.printf("[imu] ax_g=%.2f ay_g=%.2f az_g=%.2f gx_deg_s=%.1f gy_deg_s=%.1f gz_deg_s=%.1f\n",
                d.ax, d.ay, d.az, d.gx, d.gy, d.gz);
}

static void setup_tof_front() {
  int rc = tof_front_begin();
  if (rc != FW_ERR_OK) Serial.printf("[tof_front] ERR code=%d\n", rc);
}

static void loop_tof_front() {
  int rc = tof_front_update();
  if (rc != FW_ERR_OK && rc != FW_ERR_NOT_INIT) Serial.printf("[tof_front] ERR code=%d\n", rc);

  static uint32_t last = 0;
  if (!tof_front_new_data() || millis() - last < 100) return;
  last = millis();

  int valid = 0;
  for (uint8_t r = 0; r < 4; r++)
    for (uint8_t c = 0; c < 4; c++)
      if (tof_front_get_zone_mm(r, c) != TOF_FRONT_NO_TARGET) valid++;

  uint16_t m = tof_front_get_min_mm();
  Serial.printf("[tof_front] min_mm=%d valid=%d\n", m == TOF_FRONT_NO_TARGET ? -1 : m, valid);
}

static bool tof_inf_ok = false;
static void setup_tof_inf() {
  int err = tof_inf_begin();
  tof_inf_ok = (err == FW_ERR_OK);
  if (!tof_inf_ok) {
    Serial.printf("[tof_inf] ERR code=%d\n", err);
  }
}
static void loop_tof_inf() {
  if (!tof_inf_ok) return;  // sin sensor, el error ya salio en setup; no se repite en cada vuelta
  static uint32_t last_print_ms = 0;

  int err = tof_inf_update();
  if (err != FW_ERR_OK) {
    Serial.printf("[tof_inf] ERR code=%d\n", err);
    return;
  }

  if (millis() - last_print_ms >= 1000) {
    last_print_ms = millis();
    Serial.printf("[tof_inf] min_mm=%u\n", tof_inf_get_mm());
  }
}

static bool bar_ok = false;

static void setup_bar() {
  int error = bar_begin();
  bar_ok = (error == FW_ERR_OK);

  if (!bar_ok) {
    Serial.printf("[bar] ERR code=%d\n", error);
  }
}

static void loop_bar() {
  // No actualizar si fallo la inicializacion
  if (!bar_ok) {
    return;
  }

  static uint32_t last_print_ms = 0;

  // Actualizar el altimetro
  int error = bar_update();

  // Errores: como mucho una linea cada 100 ms, con cuantos ha habido
  static uint32_t last_err_ms = 0;
  static uint32_t errores = 0;
  static int ultimo_err = FW_ERR_OK;
  if (error != FW_ERR_OK) {
    errores++;
    ultimo_err = error;
  }
  if (errores > 0 && millis() - last_err_ms >= 100) {
    last_err_ms = millis();
    Serial.printf("[bar] ERR code=%d n=%lu\n", ultimo_err, static_cast<unsigned long>(errores));
    errores = 0;
  }
  if (error != FW_ERR_OK) {
    return;
  }

  // Esperar a que termine la calibracion
  if (!bar_is_calibrated()) {
    return;
  }

  // Comprobar si existe una nueva medida
  if (!bar_new_data()) {
    return;
  }

  // Limitar la salida serie a una vez por segundo
  uint32_t now = millis();

  if (now - last_print_ms < 1000) {
    return;
  }

  last_print_ms = now;

  // Mostrar altura relativa
  float altura = bar_get_height_m();

  Serial.printf("[bar] altura_m=%.3f\n", altura);
}

static bool temp_ok = false;
static void setup_temp() {
  const int err = temp_begin();
  temp_ok = (err == FW_ERR_OK);
  if (!temp_ok) Serial.printf("[temp] ERR code=%d\n", err);
}
static void loop_temp() {
  if (!temp_ok) return;  // sin sonda, el error ya salio en setup; no se repite en cada loop
  // como mucho una lectura cada pocos segundos, asi que no inunda el puerto serie
  const int err = temp_update();
  if (err != FW_ERR_OK) {
    Serial.printf("[temp] ERR code=%d\n", err);
  } else if (temp_new_data()) {
    Serial.printf("[temp] c=%.1f\n", temp_get_c());
  }
}

static bool camera_ok = false;
static void setup_camera() {
  const int err = camera_begin();
  camera_ok = (err == FW_ERR_OK);
  if (!camera_ok) Serial.printf("[camera] ERR code=%d\n", err);
}
static void loop_camera() {
  static const char* const ORDENES[] = {"quieto",  "arriba",   "abajo", "izquierda",
                                        "derecha", "adelante", "atras"};
  if (!camera_ok) return;
  // una linea mala y otra buena pueden llegar en la misma llamada: se imprimen las dos
  const int err = camera_update();
  static uint32_t last_err = 0;  // los errores tambien, como mucho uno cada 100 ms
  static uint32_t errores = 0;
  static int ultimo_err = FW_ERR_OK;
  if (err != FW_ERR_OK) {
    errores++;
    ultimo_err = err;
  }
  if (errores > 0 && millis() - last_err >= 100) {
    last_err = millis();
    Serial.printf("[camera] ERR code=%d n=%lu\n", ultimo_err, static_cast<unsigned long>(errores));
    errores = 0;
  }

  static uint32_t last = 0;  // como mucho una linea cada 100 ms
  camera_result_t r;
  if (!camera_new_data() || millis() - last < 100 || camera_get_result(&r) != FW_ERR_OK) return;
  last = millis();
  Serial.printf("[camera] t=%lu cmd=%s\n", static_cast<unsigned long>(r.t_ms), ORDENES[r.cmd]);
}

// ... one pair per component ...

static void tarea_i2c(void*) {
  for (;;) {
    // primero lo mas urgente: colision frontal e inferior
    loop_tof_front();
    loop_tof_inf();
    loop_imu();
    loop_bar();
    loop_mult();
    vTaskDelay(1);  // 1 ms: deja correr a las demas tareas y al watchdog
  }
}

static void tarea_temp(void*) {
  for (;;) {
    loop_temp();
    vTaskDelay(pdMS_TO_TICKS(50));  // la sonda tarda 750 ms en convertir; no hace falta mas
  }
}

void setup() {
  Serial.begin(115200);
  setup_i2c();
  setup_mult();
  setup_imu();
  setup_tof_front();
  setup_tof_inf();
  setup_bar();
  setup_temp();
  setup_camera();
  // ...
  // el banner sale antes de crear las tareas, para que ningun sensor imprima antes que el
  Serial.println("FPF-LAB READY");
  xTaskCreatePinnedToCore(tarea_i2c, "i2c", PILA, NULL, PRIO_I2C, NULL, NUCLEO_I2C);
  xTaskCreatePinnedToCore(tarea_temp, "temp", PILA, NULL, PRIO_TEMP, NULL, NUCLEO_TEMP);
}

void loop() {
  loop_camera();  // lee la UART de la DSP
  // ...
}
