/**
 * \file  uart_esp.h
 *
 * \brief UART1 de la DSP hacia el ESP32 (J15: pin 19 UART1_TXD -> GPIO19 del
 *        ESP32). Envio sin bloquear: las lineas se guardan en una cola y
 *        UartEspPump() va llenando la FIFO de 16 bytes de la UART.
 *
 * En la LCDK hay que puentear R206 y R209 para que la UART llegue a J15.
 */

#ifndef UART_ESP_H
#define UART_ESP_H

/* moduleClk: reloj de la UART1 (SYSCLK2, el mismo que el del LCD: 150 MHz
 * con el GEL de la LCDK, que pone la CPU a 300 MHz) */
void         UartEspInit(unsigned int moduleClk, unsigned int baud);

/* Encola n bytes. Si no caben enteros no encola nada (nunca media linea)
 * y devuelve 0. Ya intenta mandar lo que quepa en la FIFO. */
int          UartEspWrite(const char *s, unsigned int n);

/* Pasa bytes de la cola a la FIFO si esta vacia. No espera nunca. */
void         UartEspPump(void);

/* Lineas descartadas porque la cola estaba llena (diagnostico) */
extern volatile unsigned int uartDropped;

#endif
