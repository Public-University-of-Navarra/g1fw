/* Prueba en el PC del modulo de ordenes:
 *   cd dsp/test && gcc -std=c89 -Wall -Wextra -I../camara ../camara/orden.c test_orden.c && ./a.out
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "orden.h"

#define W 640
#define H 480

static orden_estado_t e;
static const orden_cfg_t cfg = {32, 24, 600, 5};

static orden_t ver(int x, int y, int ancho)
{
    return orden_decidir(&e, &cfg, 1, x, y, ancho, W, H);
}

static orden_t nada(void)
{
    return orden_decidir(&e, &cfg, 0, 0, 0, 0, W, H);
}

int main(void)
{
    char linea[ORDEN_LINEA_MAX];
    size_t n;
    int k;

    /* Direcciones basicas (puerta pequena, lejos) */
    orden_iniciar(&e);
    assert(nada() == ORDEN_QUIETO);
    assert(ver(320, 240, 100) == ORDEN_ADELANTE);
    orden_iniciar(&e);
    assert(ver(100, 240, 100) == ORDEN_IZQUIERDA);
    orden_iniciar(&e);
    assert(ver(540, 240, 100) == ORDEN_DERECHA);
    orden_iniciar(&e);
    assert(ver(320, 60, 100) == ORDEN_ARRIBA);
    orden_iniciar(&e);
    assert(ver(320, 420, 100) == ORDEN_ABAJO);

    /* Eje mas desviado, en proporcion: 100 px en x (31 %) frente a 90 px en y (37 %) */
    orden_iniciar(&e);
    assert(ver(420, 330, 100) == ORDEN_ABAJO);
    orden_iniciar(&e);
    assert(ver(220, 290, 100) == ORDEN_IZQUIERDA);  /* 31 % frente a 21 % */

    /* Centrado en x pero no en y: corrige y */
    orden_iniciar(&e);
    assert(ver(330, 100, 100) == ORDEN_ARRIBA);

    /* Demasiado cerca: atras, aunque no este centrada */
    orden_iniciar(&e);
    assert(ver(320, 240, 620) == ORDEN_ATRAS);
    assert(ver(100, 240, 600) == ORDEN_ATRAS);
    assert(ver(320, 240, 545) == ORDEN_ATRAS);      /* histeresis: sigue cerca */
    assert(ver(320, 240, 530) == ORDEN_ADELANTE);   /* < 600 - 60: ya no */

    /* Histeresis de la zona muerta: entra a 32 px, sale por encima de 48 */
    orden_iniciar(&e);
    assert(ver(320 + 40, 240, 100) == ORDEN_DERECHA);   /* 40 > 32: no centrada */
    assert(ver(320 + 30, 240, 100) == ORDEN_ADELANTE);  /* entra */
    assert(ver(320 + 45, 240, 100) == ORDEN_ADELANTE);  /* 45 <= 48: sigue */
    assert(ver(320 + 49, 240, 100) == ORDEN_DERECHA);   /* sale */
    assert(ver(320 - 45, 240, 100) == ORDEN_IZQUIERDA); /* fuera: hasta bajar de 32 */

    /* Perdidas cortas: mantiene la ultima orden 5 imagenes y luego quieto */
    orden_iniciar(&e);
    assert(ver(100, 240, 100) == ORDEN_IZQUIERDA);
    for (k = 0; k < 5; k++)
        assert(nada() == ORDEN_IZQUIERDA);
    assert(nada() == ORDEN_QUIETO);
    assert(nada() == ORDEN_QUIETO);
    assert(ver(320, 240, 100) == ORDEN_ADELANTE);   /* la recupera */
    assert(nada() == ORDEN_ADELANTE);               /* el contador se reinicio */

    /* Sin "atras" si anchoCerca = 0 */
    {
        orden_cfg_t c2 = cfg;
        c2.anchoCerca = 0;
        orden_iniciar(&e);
        assert(orden_decidir(&e, &c2, 1, 320, 240, 640, W, H) == ORDEN_ADELANTE);
    }

    /* Lineas */
    n = orden_linea(linea, sizeof(linea), 15320u, ORDEN_IZQUIERDA);
    assert(n == strlen("[dsp] t=15320 cmd=izquierda\n"));
    assert(memcmp(linea, "[dsp] t=15320 cmd=izquierda\n", n) == 0);
    n = orden_linea(linea, sizeof(linea), 0u, ORDEN_QUIETO);
    assert(n == strlen("[dsp] t=0 cmd=quieto\n"));
    assert(memcmp(linea, "[dsp] t=0 cmd=quieto\n", n) == 0);
    n = orden_linea(linea, sizeof(linea), 4294967295u, ORDEN_IZQUIERDA);
    assert(n == 33 && memcmp(linea, "[dsp] t=4294967295 cmd=izquierda\n", n) == 0);
    for (k = 0; k <= ORDEN_ATRAS; k++)
        assert(orden_linea(linea, sizeof(linea), 1u, (orden_t) k) > 0);
    assert(orden_linea(linea, sizeof(linea), 1u, (orden_t) 7) == 0);    /* invalida */
    assert(orden_linea(linea, 20, 15320u, ORDEN_IZQUIERDA) == 0);       /* no cabe */
    assert(orden_linea(0, 40, 1u, ORDEN_QUIETO) == 0);

    puts("OK");
    return 0;
}
