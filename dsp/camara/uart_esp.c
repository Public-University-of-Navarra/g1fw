/**
 * \file  uart_esp.c
 *
 * \brief UART1 de la DSP hacia el ESP32, por registros y sin interrupciones.
 *        Registros y secuencia de arranque segun el capitulo UART del manual
 *        de referencia del C6748 (SPRUH79).
 */

#include "hw_types.h"
#include "soc_C6748.h"
#include "hw_psc_C6748.h"
#include "psc.h"

#include "uart_esp.h"

#define UART_BASE       (SOC_UART_1_REGS)

/* PINMUX4: bits 31:28 = UART1_TXD y 27:24 = UART1_RXD, valor 2 en los dos */
#define PINMUX4         (SOC_SYSCFG_0_REGS + 0x130u)
#define PINMUX4_UART1   (0x22000000u)
#define PINMUX4_MASK    (0xFF000000u)

/* Desplazamientos de los registros */
#define REG_THR         (0x00u)     /* datos a transmitir           */
#define REG_IER         (0x04u)     /* interrupciones               */
#define REG_FCR         (0x08u)     /* control de las FIFO          */
#define REG_LCR         (0x0Cu)     /* formato de la trama          */
#define REG_MCR         (0x10u)
#define REG_LSR         (0x14u)     /* estado de la linea           */
#define REG_DLL         (0x20u)     /* divisor, byte bajo           */
#define REG_DLH         (0x24u)     /* divisor, byte alto           */
#define REG_PWREMU      (0x30u)     /* reset de TX/RX               */
#define REG_MDR         (0x34u)     /* sobremuestreo                */

#define FCR_FIFOEN      (0x01u)
#define FCR_RXCLR       (0x02u)
#define FCR_TXCLR       (0x04u)
#define FCR_DMAMODE1    (0x08u)     /* el manual pide escribirlo a 1 */
#define LCR_8N1         (0x03u)
#define LSR_THRE        (0x20u)     /* con FIFO: la FIFO de TX esta vacia */
#define PWREMU_FREE     (0x0001u)
#define PWREMU_URRST    (0x2000u)
#define PWREMU_UTRST    (0x4000u)

#define FIFO_TX         (16u)

#define COLA            (256u)      /* potencia de 2: unas 7 lineas */
#define MASCARA         (COLA - 1u)

static char             cola[COLA];
static unsigned int     cabeza = 0;     /* donde se escribe */
static unsigned int     cola_i = 0;     /* donde se lee     */

volatile unsigned int   uartDropped = 0;

void UartEspInit(unsigned int moduleClk, unsigned int baud)
{
    /* Divisor con sobremuestreo x16, redondeado */
    unsigned int div = (moduleClk + 8u * baud) / (16u * baud);

    PSCModuleControl(SOC_PSC_1_REGS, HW_PSC_UART1, PSC_POWERDOMAIN_ALWAYS_ON,
            PSC_MDCTL_NEXT_ENABLE);
    /* TXD y RXD, sin RTS/CTS. El resto de PINMUX4 (I2C0) no se toca */
    HWREG(PINMUX4) = (HWREG(PINMUX4) & ~PINMUX4_MASK) | PINMUX4_UART1;

    HWREG(UART_BASE + REG_PWREMU) = 0;      /* TX y RX en reset mientras se configura */
    HWREG(UART_BASE + REG_MDR) = 0;         /* x16 */
    HWREG(UART_BASE + REG_DLL) = div & 0xFFu;
    HWREG(UART_BASE + REG_DLH) = (div >> 8) & 0xFFu;
    HWREG(UART_BASE + REG_LCR) = LCR_8N1;
    HWREG(UART_BASE + REG_IER) = 0;         /* sin interrupciones: se sondea */
    HWREG(UART_BASE + REG_MCR) = 0;
    /* FIFOEN primero; despues se vacian las dos FIFO */
    HWREG(UART_BASE + REG_FCR) = FCR_FIFOEN | FCR_DMAMODE1;
    HWREG(UART_BASE + REG_FCR) = FCR_FIFOEN | FCR_DMAMODE1 | FCR_RXCLR | FCR_TXCLR;
    HWREG(UART_BASE + REG_PWREMU) = PWREMU_UTRST | PWREMU_URRST | PWREMU_FREE;

    cabeza = 0;
    cola_i = 0;
}

void UartEspPump(void)
{
    unsigned int n = FIFO_TX;

    if (cola_i == cabeza)
        return;
    if (!(HWREG(UART_BASE + REG_LSR) & LSR_THRE))
        return;                             /* la FIFO aun no se ha vaciado */

    while (n-- && cola_i != cabeza)
    {
        HWREG(UART_BASE + REG_THR) = (unsigned char) cola[cola_i];
        cola_i = (cola_i + 1u) & MASCARA;
    }
}

int UartEspWrite(const char *s, unsigned int n)
{
    unsigned int libre = (cola_i - cabeza - 1u) & MASCARA;
    unsigned int k;

    if (n == 0u || n > libre)
    {
        if (n != 0u)
            uartDropped++;
        return 0;
    }

    for (k = 0; k < n; k++)
    {
        cola[cabeza] = s[k];
        cabeza = (cabeza + 1u) & MASCARA;
    }
    UartEspPump();
    return 1;
}
