#include <Arduino.h>
#include <Wire.h>
#include <fw_errors.h>
#include <mult.h>
#include <tof_front.h>

static void setup_i2c() { Wire.begin(33, 32); }
static void setup_mult() {
  const int err = mult_begin();
  if (err != FW_ERR_OK) Serial.printf("[mult] ERR code=%d\n", err);
}
static void loop_mult() {}

static void setup_imu() {}
static void loop_imu() {}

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

static void setup_tof_inf() {}
static void loop_tof_inf() {}

static void setup_bar() {}
static void loop_bar() {}

static void setup_temp() {}
static void loop_temp() {}

static void setup_camera() {}
static void loop_camera() {}

// ... one pair per component ...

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
  Serial.println("FPF-LAB READY");  // must be the LAST line of setup()
}

void loop() {
  loop_mult();
  loop_imu();
  loop_tof_front();
  loop_tof_inf();
  loop_bar();
  loop_temp();
  loop_camera();
  // ...
}
