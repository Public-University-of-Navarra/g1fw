# Firmware de la DSP (LCDK C6748)

Proyecto de Code Composer Studio en `dsp/camara/`: captura la cámara, busca la puerta de LEDs, manda la orden al ESP32 y enseña la imagen en el monitor VGA.

Por cada imagen manda una línea por la UART1 a 115200 baudios:

```
[dsp] t=<ms> cmd=<quieto|arriba|abajo|izquierda|derecha|adelante|atras>
```

El significado de cada orden está en la sección de la cámara de `fw/README.md`. En la LCDK hay que puentear R206 y R209 para que la UART1 llegue a J15.

## Cómo abrirlo

1. CCS: *File → Import → Code Composer Studio → CCS Projects* y elige `dsp/camara`.
2. Necesita StarterWare en `C:/ti/C6748_StarterWare_1_20_04_01` (las rutas de includes y librerías del proyecto apuntan ahí).
3. **Compila con optimización.** El proyecto ya lleva `-O3` y `--opt_for_speed=5` en la configuración Debug. Comprueba en la consola de compilación que aparece `--opt_level=3` (o `-O3`). Si no aparece: *Project → Properties → Build → C6000 Compiler → Optimization* → *Optimization level* = 3 y *Speed vs. size* = 5. Sin optimización todo va varias veces más lento.

## Qué hace cada archivo

| Archivo | Qué hace |
|---|---|
| `vpif_lcd_loopback.c` | Programa principal: arranque de VGA y TVP5147, captura, filtro de luz, detección de la puerta, orden y dibujo en el monitor |
| `orden.c`, `orden.h` | Decide la orden a partir de la puerta y escribe la línea. C portable (se prueba en el PC) |
| `uart_esp.c`, `uart_esp.h` | UART1 hacia el ESP32, por registros, con cola y sin esperar nunca |
| `codecif.c`, `tvp5147.c`... | I2C y chips de vídeo (del ejemplo de StarterWare; `codecif.c` modificado con timeout) |
| `cbcr422sp_to_rgb565_dsp.c` | Conversión de la imagen a RGB565 para el monitor (TI, con intrínsecos) |

## Cómo decide la orden

En cada imagen, con la puerta que da la detección (centro y ancho, en píxeles de 640x480):

1. **Sin puerta:** mantiene la última orden durante `cmdHoldFrames` imágenes (5, unos 170 ms), para que un parpadeo de la detección no frene al dron. Después, `quieto`.
2. **Demasiado cerca** (ancho de la puerta ≥ `cmdTooClose`, 600 px): `atras`.
3. **Centrada** (el centro de la puerta a menos de `cmdDeadX` = 32 px y `cmdDeadY` = 24 px del centro de la imagen): `adelante`.
4. Si no, corrige el eje más desviado, en proporción al tamaño de la imagen: `izquierda`/`derecha` o `arriba`/`abajo`.

Con histéresis: un eje deja de estar centrado cuando el error supera 1,5 veces la zona muerta, así la orden no salta cuando la puerta está justo en el borde.

`t` son los ms desde que arrancó la captura, contados con los frames de la cámara (29,97 por segundo), así que no depende del reloj de la CPU.

Todos esos valores se pueden cambiar en marcha desde *Expressions* (pausa, cambia y *Resume*). En el monitor se ve la zona muerta (recuadro azul) y la orden: verde en el centro = `adelante`, rojo = `atras`, amarillo en un borde = hacia dónde moverse.

## Rendimiento

Lo que se ha cambiado para que vaya más fluido:

- **Optimización `-O3`** en el proyecto (antes compilaba sin optimizar).
- **Caché L2 de 256 KB.** Antes solo estaban las L1, y el código y las imágenes están en la DDR.
- **Tres buffers para el monitor.** Antes, después de cada imagen había que esperar a que el monitor la enseñara dos veces (unos 33 ms) antes de procesar la siguiente. Ahora se procesa la siguiente en cuanto llega.
- **La orden sale antes de pintar el monitor**: se manda en cuanto se detecta la puerta, sin esperar a la conversión a RGB.
- **`displayEnable = 0`** deja de pintar el monitor (para volar: menos trabajo por imagen).
- Detalles: la tabla del filtro de luz solo se rehace si cambia, y cada píxel rojo o blanco prueba primero la última mancha a la que se añadió.

Para medirlo, en *Expressions*: `procFps10` (imágenes procesadas por segundo x10; el máximo es 300, el de la cámara), `camFps10`, `procCycles`, `detCycles`, `convCycles` y `filterCycles`.

## Prueba en el PC

```
cd dsp/test
gcc -std=c89 -Wall -Wextra -I../camara ../camara/orden.c test_orden.c && ./a.out
```

Prueba las 7 órdenes, la histéresis, la tolerancia a pérdidas y el formato de la línea.
