/**
 * \file  orden.c
 *
 * \brief Decide la orden del dron a partir de la puerta y prepara la linea
 *        para el ESP32. Ver orden.h.
 *
 * Reglas, en este orden:
 *   1. Sin puerta: se mantiene la ultima orden durante imagenesPerdida
 *      imagenes (un parpadeo de la deteccion no frena al dron); despues,
 *      "quieto".
 *   2. La puerta ocupa anchoCerca pixeles o mas: "atras".
 *   3. Centrada en los dos ejes: "adelante".
 *   4. Si no, se corrige el eje mas desviado (en proporcion al tamano de la
 *      imagen): "izquierda"/"derecha" o "arriba"/"abajo".
 *
 * Histeresis: un eje pasa a "centrado" cuando el error baja de la zona
 * muerta, y deja de estarlo cuando sube de 1,5 veces la zona. Asi la orden
 * no salta de una a otra cuando la puerta esta justo en el borde. Igual con
 * "demasiado cerca" (se sale al bajar un 10 % del umbral).
 */

#include "orden.h"

static const char *const NOMBRES[] =
{
    "quieto", "arriba", "abajo", "izquierda", "derecha", "adelante", "atras"
};

#define NUM_ORDENES     ((int) (sizeof(NOMBRES) / sizeof(NOMBRES[0])))

static int absi(int v)
{
    return (v < 0) ? -v : v;
}

void orden_iniciar(orden_estado_t *e)
{
    e->ultima    = ORDEN_QUIETO;
    e->perdidas  = 0;
    e->centradoX = 0;
    e->centradoY = 0;
    e->cerca     = 0;
}

orden_t orden_decidir(orden_estado_t *e, const orden_cfg_t *cfg,
                      int hayPuerta, int cx, int cy, int ancho,
                      int anchoImg, int altoImg)
{
    int ex, ey, ax, ay;
    orden_t o;

    if (!hayPuerta)
    {
        if (e->perdidas < cfg->imagenesPerdida)
        {
            e->perdidas++;
            return e->ultima;               /* parpadeo: se mantiene */
        }
        orden_iniciar(e);                   /* perdida de verdad     */
        return ORDEN_QUIETO;
    }
    e->perdidas = 0;

    ex = cx - anchoImg / 2;                 /* + derecha */
    ey = cy - altoImg / 2;                  /* + abajo (la y crece hacia abajo) */
    ax = absi(ex);
    ay = absi(ey);

    if (e->centradoX)
    {
        if (ax > cfg->zonaX + cfg->zonaX / 2)
            e->centradoX = 0;
    }
    else if (ax <= cfg->zonaX)
        e->centradoX = 1;

    if (e->centradoY)
    {
        if (ay > cfg->zonaY + cfg->zonaY / 2)
            e->centradoY = 0;
    }
    else if (ay <= cfg->zonaY)
        e->centradoY = 1;

    if (cfg->anchoCerca <= 0)
        e->cerca = 0;
    else if (e->cerca)
    {
        if (ancho < cfg->anchoCerca - cfg->anchoCerca / 10)
            e->cerca = 0;
    }
    else if (ancho >= cfg->anchoCerca)
        e->cerca = 1;

    if (e->cerca)
        o = ORDEN_ATRAS;
    else if (e->centradoX && e->centradoY)
        o = ORDEN_ADELANTE;
    /* Eje mas desviado: |ex|/(anchoImg/2) frente a |ey|/(altoImg/2) */
    else if (!e->centradoX &&
             (e->centradoY || ax * altoImg >= ay * anchoImg))
        o = (ex < 0) ? ORDEN_IZQUIERDA : ORDEN_DERECHA;
    else
        o = (ey < 0) ? ORDEN_ARRIBA : ORDEN_ABAJO;

    e->ultima = o;
    return o;
}

const char *orden_nombre(orden_t o)
{
    if ((int) o < 0 || (int) o >= NUM_ORDENES)
        return 0;
    return NOMBRES[o];
}

size_t orden_linea(char *buf, size_t tam, uint32_t t_ms, orden_t o)
{
    static const char inicio[] = "[dsp] t=";
    static const char medio[]  = " cmd=";
    const char *nombre = orden_nombre(o);
    char cifras[10];
    size_t n = 0, k;
    int nc = 0;

    if (buf == 0 || nombre == 0)
        return 0;

    do                                      /* cifras al reves */
    {
        cifras[nc++] = (char) ('0' + (t_ms % 10u));
        t_ms /= 10u;
    } while (t_ms != 0u);

    /* inicio + cifras + medio + nombre + '\n' */
    k = (sizeof(inicio) - 1) + (size_t) nc + (sizeof(medio) - 1);
    {
        const char *p = nombre;
        while (*p++)
            k++;
    }
    if (k + 1 > tam)
        return 0;

    for (k = 0; inicio[k]; k++)
        buf[n++] = inicio[k];
    while (nc > 0)
        buf[n++] = cifras[--nc];
    for (k = 0; medio[k]; k++)
        buf[n++] = medio[k];
    for (k = 0; nombre[k]; k++)
        buf[n++] = nombre[k];
    buf[n++] = '\n';
    return n;
}
