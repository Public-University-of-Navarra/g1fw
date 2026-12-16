/**
 * \file  orden.h
 *
 * \brief Orden para el dron a partir de la puerta detectada, y linea que se
 *        manda al ESP32 por la UART: "[dsp] t=<ms> cmd=<orden>\n".
 *
 * C portable (sin nada de la placa): se prueba en el PC con test/test_orden.c.
 * Los codigos son los mismos que camera_cmd_t del ESP32 (fw/lib/camera).
 */

#ifndef ORDEN_H
#define ORDEN_H

#include <stddef.h>
#include <stdint.h>

typedef enum
{
    ORDEN_QUIETO    = 0,    /* no se ve la puerta                     */
    ORDEN_ARRIBA    = 1,    /* la puerta esta por encima del centro   */
    ORDEN_ABAJO     = 2,    /* la puerta esta por debajo              */
    ORDEN_IZQUIERDA = 3,    /* la puerta esta a la izquierda          */
    ORDEN_DERECHA   = 4,    /* la puerta esta a la derecha            */
    ORDEN_ADELANTE  = 5,    /* centrada: avanzar                      */
    ORDEN_ATRAS     = 6     /* demasiado cerca: retroceder            */
} orden_t;

/* Linea mas larga: "[dsp] t=4294967295 cmd=izquierda\n" (33 bytes) */
#define ORDEN_LINEA_MAX     (34)

typedef struct
{
    int zonaX;              /* zona muerta horizontal: pixeles desde el centro */
    int zonaY;              /* zona muerta vertical                            */
    int anchoCerca;         /* ancho de puerta (px) desde el que "atras";      */
                            /* 0 = nunca "atras"                               */
    int imagenesPerdida;    /* imagenes sin puerta en las que se mantiene la   */
                            /* ultima orden antes de pasar a "quieto"          */
} orden_cfg_t;

typedef struct
{
    orden_t ultima;
    int     perdidas;       /* imagenes seguidas sin puerta    */
    int     centradoX;      /* estado de la histeresis de cada */
    int     centradoY;      /* eje y de "demasiado cerca"      */
    int     cerca;
} orden_estado_t;

void        orden_iniciar(orden_estado_t *e);

/* hayPuerta, cx, cy, ancho: resultado de la deteccion, en pixeles de la
 * imagen de anchoImg x altoImg. Devuelve la orden de esta imagen. */
orden_t     orden_decidir(orden_estado_t *e, const orden_cfg_t *cfg,
                          int hayPuerta, int cx, int cy, int ancho,
                          int anchoImg, int altoImg);

const char *orden_nombre(orden_t o);

/* Escribe la linea en buf (sin '\0' final). Devuelve los bytes escritos,
 * o 0 si no cabe o la orden no es valida. */
size_t      orden_linea(char *buf, size_t tam, uint32_t t_ms, orden_t o);

#endif
