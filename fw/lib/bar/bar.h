#pragma once

#include <fw_errors.h>

// Altimetro (bar, BMP581 en el modulo SEN0667). Devuelven los codigos de fw_errors.h.

int bar_begin();           // 0 = OK, si no, codigo de error. Una vez en setup()
int bar_update();          // en cada loop(); nunca espera. 0 tambien si no hay dato nuevo
float bar_get_height_m();  // altura relativa a P0 en m (NAN hasta terminar la calibracion)
bool bar_is_calibrated();  // true cuando ya hay P0 (media de 30 medidas)
bool bar_new_data();       // true si el ultimo bar_update() dejo una medida nueva
