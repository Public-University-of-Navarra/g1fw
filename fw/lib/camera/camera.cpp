#include "camera.h"

#include <Arduino.h>
#include <ctype.h>
#include <esp_timer.h>
#include <stdlib.h>
#include <string.h>

// Driver real: lee por Serial2 las lineas de la DSP, "[dsp] t=<ms> cmd=<orden>\n".
// update() solo recoge los bytes que ya han llegado; nunca espera a que acabe una linea.

namespace {
const uint8_t PIN_RX = 19;  // DSP -> ESP32
const uint8_t PIN_TX = 18;  // ESP32 -> DSP
const uint32_t BAUDIOS = 115200;
const size_t MAX_LINEA = 32;  // la linea mas larga cabe de sobra
const char* const ORDENES[] = {"quieto",  "arriba",   "abajo", "izquierda",
                               "derecha", "adelante", "atras"};
const int N_ORDENES = sizeof(ORDENES) / sizeof(ORDENES[0]);

char linea[MAX_LINEA + 1];  // bufer fijo
size_t largo = 0;
bool desbordada = false;  // la linea en curso no cabe: se descarta entera al llegar el '\n'
bool iniciado = false;
bool nueva = false;
bool hay_dato = false;
camera_result_t ultimo = {0, 0, CAMERA_QUIETO};

// "[dsp] t=15320 cmd=izquierda" -> true y rellena r. Cualquier otra cosa -> false.
bool interpretar(const char* s, camera_result_t* r) {
  if (strncmp(s, "[dsp] t=", 8) != 0) return false;
  if (!isdigit(static_cast<unsigned char>(s[8])))
    return false;  // strtoul admitiria espacios y signo
  char* fin = NULL;
  const unsigned long t = strtoul(s + 8, &fin, 10);
  if (fin == s + 8 || strncmp(fin, " cmd=", 5) != 0) return false;
  const char* orden = fin + 5;
  for (int i = 0; i < N_ORDENES; i++) {
    if (strcmp(orden, ORDENES[i]) == 0) {
      r->t_ms = static_cast<uint32_t>(t);
      r->cmd = static_cast<camera_cmd_t>(i);
      return true;
    }
  }
  return false;
}
}  // namespace

int camera_begin() {
  Serial2.begin(BAUDIOS, SERIAL_8N1, PIN_RX, PIN_TX);
  largo = 0;
  desbordada = false;
  hay_dato = false;
  iniciado = true;
  return FW_ERR_OK;
}

int camera_update() {
  nueva = false;
  if (!iniciado) return FW_ERR_NOT_INIT;

  int err = FW_ERR_OK;
  while (Serial2.available() > 0) {  // solo lo que ya esta en el bufer de la UART
    const char c = static_cast<char>(Serial2.read());
    if (c == '\r') continue;
    if (c != '\n') {
      if (largo < MAX_LINEA) {
        linea[largo++] = c;
      } else {
        desbordada = true;
      }
      continue;
    }
    linea[largo] = '\0';
    camera_result_t r;
    if (!desbordada && interpretar(linea, &r)) {
      r.t_rx_us = esp_timer_get_time();
      ultimo = r;
      hay_dato = true;
      nueva = true;
    } else if (largo > 0 || desbordada) {
      err = FW_ERR_BAD_DATA;  // linea mal formada: se descarta y se conserva la orden anterior
    }
    largo = 0;
    desbordada = false;
  }
  // si en la misma llamada llega una linea mala y otra buena, se devuelve FW_ERR_BAD_DATA y
  // camera_new_data() es true a proposito: quien lo integre imprime el error y la orden
  return err;
}

bool camera_new_data() { return nueva; }

int camera_get_result(camera_result_t* out) {
  if (out == NULL) return FW_ERR_BAD_PARAM;
  if (!hay_dato) return FW_ERR_NO_DATA;
  *out = ultimo;
  return FW_ERR_OK;
}
