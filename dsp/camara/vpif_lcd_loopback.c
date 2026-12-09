/**
 * \file  camara_vga.c
 *
 * \brief Prueba VGA + camara para la LCDK C6748, paso a paso y sin colgarse.
 *
 *  1. Enciende la VGA con barras de color (como vga_test.c).
 *  2. Busca el TVP5147 por I2C en las direcciones 0x5D y 0x5C.
 *  3. Lo configura para video compuesto y espera a que detecte senal.
 *  4. Si todo va bien, arranca la captura y muestra la camara
 *     (igual que el ejemplo vpif_lcd_loopback).
 *
 *  Estado en pantalla (franja de arriba sobre las barras):
 *    ROJA     -> el TVP5147 no responde por I2C
 *    AMARILLA -> el TVP5147 responde pero no detecta video de la camara
 *    (imagen de la camara) -> todo funciona
 *
 *  Estado en el depurador (View -> Expressions):
 *    camStatus : 0 arrancando, 1 I2C no responde, 2 sin senal de video,
 *                3 capturando
 *    tvpAddr   : direccion I2C en la que ha respondido el TVP5147
 *    tvpStatus : ultimo valor leido del registro de estado 0x3A
 *    lcdFrames : frames enviados al monitor (debe subir siempre)
 *    times     : frames de camara procesados (sube cuando hay imagen)
 *
 *  Necesita el codecif.c MODIFICADO (con timeout en el I2C).
 *
 *  DETECCION DE LEDS ROJOS (esquinas de la puerta):
 *    En cada frame busca pixeles rojos (Cr alto) directamente en la imagen
 *    YCbCr capturada, los agrupa en manchas ("blobs") y, si hay 4 o mas,
 *    toma las 4 mayores como esquinas de la puerta.
 *    Ademas detecta PATRONES "CENTRO BLANCO + ARO ROJO" (LED saturado,
 *    o un marcador impreso): busca manchas blancas y comprueba que esten
 *    rodeadas de rojo en al menos ringMinHits de 8 direcciones.
 *    detectMode: 0 = solo manchas rojas, 1 = solo patrones de aro,
 *                2 = ambos (los patrones tienen prioridad).
 *                Por defecto 1: las esquinas de la puerta son LEDs.
 *    En pantalla:
 *      recuadro VERDE    -> mancha roja detectada
 *      recuadro AMARILLO -> patron centro blanco + aro rojo
 *      lineas CIAN       -> contorno de la puerta (si hay 4 esquinas)
 *      cruz BLANCA       -> centro de la puerta
 *      pixeles MAGENTA   -> mascara de rojo   (solo si showMask = 1)
 *      pixeles CIAN      -> mascara de blanco (solo si showMask = 1)
 *    Resultado en variables (Expressions):
 *      doorFound, doorCorners[4] (TL, TR, BR, BL, en pixeles de pantalla
 *      640x480), doorCx, doorCy, doorW, doorH, numBlobs, numWhite,
 *      numRings (patrones de aro encontrados), numCands, redPixels,
 *      detCycles (ciclos que tarda la deteccion).
 *    Umbrales ajustables en marcha (pausa, cambia en Expressions, Resume):
 *      redCrMin, redDiffMin, redYMin, redCbMin, showMask.
 *    LEDs ROSAS: redCrMin ~150, redDiffMin ~10, redCbMin ~120, redYMin ~100.
 *    Sonda de color: showProbe = 1 y mira probeYv, probeCb, probeCr.
 *    Patron de aro: whiteYMin, whiteChromaMax, ringMinHits, ringMaxWidth,
 *      ringMinCore (tamano minimo del centro: descarta reflejos pequenos),
 *      ringSuppress (quita aros pequenos dentro del halo de uno mayor).
 *
 *  FILTRO PARA MUCHA LUZ:
 *    Calcula el brillo medio de cada frame (meanY). Si pasa de brightOn,
 *    entra en "modo luz" (brightMode = 1) hasta que baja de brightOff.
 *    En modo luz estira el contraste entre los percentiles 2% y 98% de la
 *    luminancia y aplica una curva gamma (gammaBright) que oscurece los
 *    tonos medios y recupera detalle en las zonas lavadas.
 *    Solo toca la luminancia (Y): los colores (Cb, Cr) no cambian, asi que
 *    los umbrales de rojo siguen valiendo.
 *    En pantalla: cuadrado BLANCO arriba a la derecha = modo luz activo.
 *    Variables: filterEnable, brightOn, brightOff, gammaBright, meanY,
 *    brightMode, yLow, yHigh, filterCycles.
 *
 *  ORDENES AL ESP32 (UART1, J15 pin 19 -> GPIO19 del ESP32, 115200 8N1):
 *    Por cada imagen se manda una linea "[dsp] t=<ms> cmd=<orden>\n" con
 *    una de 7 ordenes: quieto, arriba, abajo, izquierda, derecha, adelante,
 *    atras (orden.c). t = ms desde que arranco la captura, contados con los
 *    frames de la camara (29,97 por segundo), asi que no depende del reloj
 *    de la CPU. En la LCDK hay que puentear R206 y R209.
 *    Ajustes (Expressions): cmdDeadX, cmdDeadY (zona muerta, pixeles desde
 *    el centro), cmdTooClose (ancho de puerta para "atras"; 0 = nunca),
 *    cmdHoldFrames (imagenes sin puerta antes de "quieto").
 *    Resultado: cmdCode (0..6), cmdLine, cmdSent, uartDropped.
 *    En pantalla: recuadro AZUL = zona muerta; cuadrado VERDE en el centro =
 *    adelante, ROJO en el centro = atras, AMARILLO en un borde = hacia donde
 *    tiene que moverse.
 *
 *  RENDIMIENTO:
 *    - Compilar con optimizacion (-O3). Sin ella todo va varias veces mas
 *      lento. Ver dsp/README.md.
 *    - Cache L2 de 256 KB (el codigo y las imagenes estan en la DDR).
 *    - Tres buffers para el monitor: se procesa el frame siguiente sin
 *      esperar a que el monitor termine de mostrar el anterior.
 *    - La orden se manda en cuanto se detecta la puerta, antes de pintar
 *      la imagen del monitor.
 *    - displayEnable = 0 deja de pintar el monitor (para volar: mas rapido).
 *    Medidas (Expressions): procCycles (ciclos por frame), procFps10 y
 *      camFps10 (frames procesados / de la camara por segundo, x10).
 */

#include "psc.h"
#include "vpif.h"
#include "raster.h"
#include "interrupt.h"
#include "i2c.h"

#include "lcdkC6748.h"
#include "soc_C6748.h"
#include "hw_psc_C6748.h"
#include "hw_syscfg0_C6748.h"
#include "hw_types.h"

#include "codecif.h"
#include "dspcache.h"
#include <c6x.h>                    /* TSCL: contador de ciclos */
#include <math.h>                   /* powf para la curva gamma */

#include "orden.h"                  /* orden para el dron y linea UART */
#include "uart_esp.h"               /* UART1 hacia el ESP32            */

/******************************************************************************
**                      DETECCION DE ROJO: PARAMETROS
*******************************************************************************/
/* Se analiza 1 de cada 2 pixeles en horizontal (un par CbCr) y 1 de cada
 * 2 lineas (solo campo superior, sin efecto peine) -> rejilla de 320x240.
 * Coordenada de pantalla = 2 * coordenada de rejilla. */
#define GRID_W              (320)
#define GRID_H              (240)

#define MAX_BLOBS           (16)    /* manchas maximas por frame          */
#define BLOB_JOIN_DIST      (3)     /* distancia (rejilla) para unir      */
#define MIN_BLOB_PIXELS     (3)     /* manchas mas pequenas = ruido       */
#define MAX_BLOB_SIZE       (60)    /* manchas mas grandes = objeto rojo, */
                                    /* no un LED (en pixeles de rejilla)  */
#define MAX_RED_PIXELS      (6000)  /* si hay mas, hay demasiado rojo     */
#define MAX_WHITE_BLOBS     (32)    /* manchas blancas maximas por frame  */
#define MAX_WHITE_PIXELS    (20000) /* tope de pixeles blancos analizados */
#define MAX_CANDS           (MAX_BLOBS + MAX_WHITE_BLOBS)

/******************************************************************************
**                      MACROS
*******************************************************************************/
#define INT_CHANNEL_I2C         (0x2u)

#define CAPTURE_IMAGE_WIDTH     (720)
#define CAPTURE_IMAGE_HEIGHT    (488)

#define DISPLAY_IMAGE_WIDTH     (640)
#define DISPLAY_IMAGE_HEIGHT    (480)

#define OFFSET1     ((CAPTURE_IMAGE_HEIGHT - DISPLAY_IMAGE_HEIGHT)/2)
#define OFFSET2     ((CAPTURE_IMAGE_WIDTH - DISPLAY_IMAGE_WIDTH)/2)
#define OFFSET      (CAPTURE_IMAGE_WIDTH * OFFSET1 + OFFSET2)

/* Buffers del monitor: 16 halfwords de paleta + la imagen. Se redondea a
 * multiplo de 128 bytes (linea de la cache L2) para que las operaciones de
 * cache de un buffer no toquen al de al lado. */
#define NUM_RGB         (3)
#define RGB_PIXELS      (DISPLAY_IMAGE_WIDTH * DISPLAY_IMAGE_HEIGHT)
#define RGB_BUF_LEN     (RGB_PIXELS + 64)
#define RGB_BUF_BYTES   (RGB_BUF_LEN * 2)
#define BAR_BUF         (2)         /* buffer de las barras del arranque */

/* Reloj del controlador LCD: si con vga_test.c tuviste que cambiarlo
 * a 228000000, cambialo tambien aqui. La UART1 usa el mismo reloj (SYSCLK2). */
#define LCDC_MODULE_CLK         (150000000)
#define LCD_PIXEL_CLK           (25000000)
#define UART1_MODULE_CLK        (LCDC_MODULE_CLK)
#define UART_BAUD               (115200)

/* Refresco del monitor: 25 MHz / (800 x 524) = 59,63 Hz (x100) */
#define LCD_HZ_X100             (5963)
#define FPS_WINDOW              (120)       /* frames del monitor (~2 s) */

/* Lecturas del registro de estado antes de mostrar "sin senal"
 * (cada lectura I2C tarda ~0,3 ms -> unos 3 s) */
#define LOCK_TRIES              (10000u)

/* Colores RGB565 */
#define WHITE       (0xFFFF)
#define YELLOW      (0xFFE0)
#define CYAN        (0x07FF)
#define GREEN       (0x07E0)
#define MAGENTA     (0xF81F)
#define RED         (0xF800)
#define BLUE        (0x001F)
#define BLACK       (0x0000)

/******************************************************************************
**                      TIPOS
*******************************************************************************/
typedef struct
{
    int x0, y0, x1, y1;         /* rectangulo que la contiene (rejilla) */
    unsigned int n;             /* numero de pixeles                    */
    unsigned int sx, sy;        /* sumas para el centroide              */
} Blob;

/******************************************************************************
**                      PROTOTIPOS
*******************************************************************************/
extern void cbcr422sp_to_rgb565_c(const unsigned char * restrict, unsigned int,
        unsigned int, const short*, const unsigned char *restrict,
        unsigned int, unsigned short *restrict, unsigned int, unsigned);

static void Delay(volatile unsigned int delay);
static void DrawColorBars(unsigned short *img);
static void DrawStatusBand(unsigned short color);
static int  FindTVP5147(void);
static int  TVP5147Setup(void);
static void WaitVideoLock(void);
static void StartCapture(void);
static void SetupIntc(void);
static void SetUpVPIFRx(void);
static void SetUpLCD(void);
static void VPIFIsr(void);
static void LCDIsr(void);
static void LightFilter(unsigned char *y);
static void DetectRed(const unsigned char *y, const unsigned char *c);
static void AddPixel(Blob *arr, int *count, int max, int *last, int gx, int gy);
static void MergeBlobs(Blob *arr, int *count, unsigned int minPix,
                       int maxSize);
static int  IsRed(int gx, int gy);
static int  IsWhite(int gx, int gy);
static void FindRings(void);
static void BuildCandidates(void);
static void FindDoor(void);
static void SendCommand(unsigned int frame);
static int  FreeRgbBuffer(void);
static void MeasureFps(void);
static void DrawOverlay(unsigned short *rgb);
static void DrawMask(unsigned short *rgb);
static void DrawCommand(unsigned short *rgb);
static void FillBox(unsigned short *rgb, int cx, int cy, int half,
                    unsigned short color);
static void PutPixel(unsigned short *rgb, int x, int y, unsigned short color);
static void DrawLine(unsigned short *rgb, int x0, int y0, int x1, int y1,
                     unsigned short color);
static void DrawBox(unsigned short *rgb, int cx, int cy, int half,
                    unsigned short color);

/* Definida en codecif.c (modificado) */
extern volatile unsigned int codecIfError;

/******************************************************************************
**                      VARIABLES
*******************************************************************************/
unsigned int            i, buffcount=0, buffcount2;
volatile unsigned int   captured=0, processed=1;
#pragma DATA_ALIGN(buff_luma1, 128)
#pragma DATA_ALIGN(buff_luma2, 128)
#pragma DATA_ALIGN(buff_chroma1, 128)
#pragma DATA_ALIGN(buff_chroma2, 128)
unsigned char           buff_luma1[CAPTURE_IMAGE_WIDTH * CAPTURE_IMAGE_HEIGHT];
unsigned char           buff_luma2[CAPTURE_IMAGE_WIDTH * CAPTURE_IMAGE_HEIGHT];
unsigned char           buff_chroma1[CAPTURE_IMAGE_WIDTH * CAPTURE_IMAGE_HEIGHT];
unsigned char           buff_chroma2[CAPTURE_IMAGE_WIDTH * CAPTURE_IMAGE_HEIGHT];
unsigned char           *buff_luma[2], *buff_chroma[2];
unsigned char           *videoTopY, *videoTopC;

/* Monitor: tres buffers. El LCD lee el que tiene en cada uno de sus dos
 * registros de frame (fbIdx[0], fbIdx[1]); showIdx es el ultimo terminado.
 * Se pinta siempre en uno que no sea ninguno de esos tres. */
#pragma DATA_ALIGN(rgbBuf, 128)
unsigned short          rgbBuf[NUM_RGB][RGB_BUF_LEN];
unsigned short          *rgbTop[NUM_RGB];       /* imagen (tras la paleta) */
volatile int            fbIdx[2] = {BAR_BUF, BAR_BUF};
volatile int            showIdx  = BAR_BUF;
const short             ccCoeff[5] = {0x2000, 0x2BDD, -0x0AC5, -0x1658, 0x3770};

/* Variables de diagnostico (miralas en Expressions) */
volatile unsigned int   camStatus = 0;
volatile unsigned int   tvpAddr = 0;
volatile unsigned int   tvpStatus = 0;
volatile unsigned int   lcdFrames = 0;
volatile unsigned long  times = 0;

/* ---- Deteccion de rojo ---- */

typedef struct
{
    int x, y;                   /* pixeles de pantalla (640x480)        */
} Point;

Blob                    blobs[MAX_BLOBS];       /* manchas rojas          */
volatile int            numBlobs = 0;
Blob                    whites[MAX_WHITE_BLOBS];/* manchas blancas        */
volatile int            numWhite = 0;
volatile unsigned int   whitePixels = 0;

/* Patrones de aro encontrados (indices en whites[]) */
int                     ringIdx[MAX_WHITE_BLOBS];
volatile int            numRings = 0;

/* Candidatos a esquina: patrones de aro y/o manchas rojas */
typedef struct
{
    int x, y;                   /* centro en pixeles de pantalla         */
    int half;                   /* medio lado del recuadro a dibujar     */
    unsigned int score;         /* prioridad para elegir las 4 esquinas  */
    int isRing;                 /* 1 = patron de aro, 0 = mancha roja    */
} Cand;
Cand                    cands[MAX_CANDS];
volatile int            numCands = 0;
volatile unsigned int   redPixels = 0;
volatile unsigned int   tooMuchRed = 0;
volatile unsigned int   detCycles = 0;

/* Resultado: esquinas de la puerta, en orden TL, TR, BR, BL */
volatile int            doorFound = 0;
Point                   doorCorners[4];
volatile int            doorCx = 0, doorCy = 0, doorW = 0, doorH = 0;

/* Umbrales (YCbCr con offset 128). Puedes cambiarlos desde Expressions.
 * Valores por defecto para LEDs ROSAS (como los ve la camara).
 * Para rojo puro: redCrMin 165, redDiffMin 50, redYMin 50, redCbMin 0. */
volatile unsigned int   redCrMin   = 150;   /* Cr minimo: cuanto "rojo"     */
volatile unsigned int   redDiffMin = 10;    /* Cr - Cb minimo: rojo, no rosa*/
volatile unsigned int   redYMin    = 100;   /* brillo minimo                */
volatile unsigned int   showMask   = 0;     /* 1 = pinta en magenta el rojo */
volatile unsigned int   redCbMin   = 120;   /* Cb minimo (0 = sin limite).  */
                                            /* Para LEDs ROSAS: ~115-125,   */
                                            /* descarta piel/naranja/madera */

/* Sonda: lee Y, Cb, Cr en un punto de la pantalla para medir el color
 * real de los LEDs. Pon showProbe = 1, apunta un LED a la cruz y mira
 * probeYv, probeCb, probeCr en Expressions. */
volatile unsigned int   showProbe  = 0;

/* Patron "centro blanco + aro rojo" */
volatile unsigned int   detectMode     = 1;   /* 0 rojo, 1 aro, 2 ambos   */
volatile unsigned int   whiteYMin      = 200; /* brillo minimo del centro */
volatile unsigned int   whiteChromaMax = 35;  /* |Cb-128|,|Cr-128| maximos*/
volatile unsigned int   ringMinHits    = 6;   /* direcciones con rojo (de 8)*/
volatile unsigned int   ringMaxWidth   = 10;  /* grosor max. del aro (rejilla)*/
volatile unsigned int   ringMinCore    = 6;   /* pixeles min. del centro    */
                                              /* blanco (descarta reflejos) */
volatile unsigned int   ringSuppress   = 1;   /* 1 = quita aros pequenos    */
                                              /* dentro del halo de otro    */

/* Imagen que se esta analizando (para IsRed) */
static const unsigned char *curY, *curC;
volatile int            probeX     = 320;   /* posicion en pantalla 640x480 */
volatile int            probeY     = 240;
volatile unsigned int   probeYv = 0, probeCb = 0, probeCr = 0;

/* ---- Filtro para mucha luz (ajustables desde Expressions) ---- */
volatile unsigned int   filterEnable = 1;   /* 0 = filtro desactivado        */
volatile unsigned int   brightOn     = 150; /* brillo medio para activarlo   */
volatile unsigned int   brightOff    = 130; /* brillo medio para desactivarlo*/
volatile float          gammaBright  = 1.6f;/* >1 oscurece tonos medios      */

/* Estado del filtro (solo lectura) */
volatile unsigned int   meanY        = 0;   /* brillo medio del frame (0-255)*/
volatile unsigned int   brightMode   = 0;   /* 1 = modo luz activo           */
volatile unsigned int   yLow = 16, yHigh = 235; /* rango que se estira       */
volatile unsigned int   filterCycles = 0;

static unsigned char    yLut[256];          /* tabla de conversion de Y      */
static unsigned int     yHist[256];         /* histograma de Y               */
static int              loSmooth = 16 << 4; /* limites suavizados (x16) para */
static int              hiSmooth = 235 << 4;/* que la imagen no parpadee     */
static int              lutLo = -1, lutHi = -1; /* con que se hizo yLut      */
static float            lutGamma = -1.0f;

/* ---- Ordenes al ESP32 (ajustables desde Expressions) ---- */
volatile int            cmdDeadX      = 32;  /* zona muerta: 10 % de 320 px  */
volatile int            cmdDeadY      = 24;  /* zona muerta: 10 % de 240 px  */
volatile int            cmdTooClose   = 600; /* ancho para "atras" (0=nunca) */
volatile int            cmdHoldFrames = 5;   /* ~170 ms sin puerta: quieto   */

/* Resultado (solo lectura) */
volatile int            cmdCode = 0;         /* 0 quieto ... 6 atras         */
char                    cmdLine[ORDEN_LINEA_MAX];
volatile unsigned int   cmdSent = 0;         /* lineas mandadas              */
static orden_estado_t   cmdState;

/* ---- Tiempo y rendimiento ---- */
volatile unsigned int   vpifFrames = 0;      /* frames de la camara (todos)  */
volatile unsigned int   capFrame = 0;        /* numero del frame a procesar  */
volatile unsigned int   displayEnable = 1;   /* 0 = no pintar el monitor     */
volatile unsigned int   showDeadZone = 1;    /* 1 = recuadro de zona muerta  */
volatile unsigned int   procCycles = 0;      /* ciclos del ultimo frame      */
volatile unsigned int   convCycles = 0;      /* de ellos, conversion a RGB   */
volatile unsigned int   procFps10 = 0;       /* frames procesados/s (x10)    */
volatile unsigned int   camFps10 = 0;        /* frames de la camara/s (x10)  */
static unsigned int     procCount = 0, fpsLcd0 = 0, fpsCam0 = 0;

/******************************************************************************
**                      MAIN
*******************************************************************************/
int main(void)
{
    unsigned int k;

    /* Arranca el contador de ciclos */
    TSCL = 0;

    /* Prioridad maxima a los DMA del VPIF y del LCD */
    HWREG(SOC_SYSCFG_0_REGS + SYSCFG0_MSTPRI1) &= 0x00FFFFFF;
    HWREG(SOC_SYSCFG_0_REGS + SYSCFG0_MSTPRI2) &= 0x0FFFFFFF;

    /* Cache: L1P y L1D de 32 KB y L2 de 256 KB. El proyecto no usa la L2
     * como memoria (todo esta en la DDR), asi que entera de cache. */
    CacheEnableMAR((unsigned int)0xC0000000, (unsigned int)0x10000000);
    CacheEnable(L1PCFG_L1PMODE_32K | L1DCFG_L1DMODE_32K | L2CFG_L2MODE_256K);

    buff_luma[0] = buff_luma1;
    buff_luma[1] = buff_luma2;
    buff_chroma[0] = buff_chroma1;
    buff_chroma[1] = buff_chroma2;

    /* Paletas (0x4000 = 16 bits por pixel) */
    for (k = 0; k < NUM_RGB; k++)
    {
        rgbBuf[k][0] = 0x4000;
        for (i = 1; i < 16; i++)
            rgbBuf[k][i] = 0x0000;
        rgbTop[k] = rgbBuf[k] + 16;
    }

    /* Barras de color en el buffer que se muestra al principio */
    DrawColorBars(rgbTop[BAR_BUF]);
    CacheWBInv((unsigned int) rgbBuf[BAR_BUF], RGB_BUF_BYTES);

    /* UART1 hacia el ESP32 y estado de las ordenes */
    UartEspInit(UART1_MODULE_CLK, UART_BAUD);
    orden_iniciar(&cmdState);

    /* Encender VPIF e interrupciones */
    PSCModuleControl(SOC_PSC_1_REGS, HW_PSC_VPIF, PSC_POWERDOMAIN_ALWAYS_ON,
            PSC_MDCTL_NEXT_ENABLE);
    SetupIntc();

    /* Pinmux de I2C y VPIF (mismo orden que el ejemplo) */
    I2CPinMuxSetup(0);
    VPIFPinMuxSetup();

    /* ---- PASO 1: encender la VGA con las barras ---- */
    SetUpLCD();
    RasterDMAFBConfig(SOC_LCDC_0_REGS, (unsigned int) rgbBuf[BAR_BUF],
            (unsigned int) (rgbBuf[BAR_BUF] + RGB_PIXELS + 15), 0);
    RasterDMAFBConfig(SOC_LCDC_0_REGS, (unsigned int) rgbBuf[BAR_BUF],
            (unsigned int) (rgbBuf[BAR_BUF] + RGB_PIXELS + 15), 1);
    RasterEndOfFrameIntEnable(SOC_LCDC_0_REGS);
    RasterEnable(SOC_LCDC_0_REGS);

    /* ---- PASO 2: buscar el TVP5147 por I2C ---- */
    if (!FindTVP5147())
    {
        camStatus = 1;
        DrawStatusBand(RED);
        while (1);              /* se queda mostrando barras + franja roja */
    }

    /* ---- PASO 3: configurarlo para video compuesto ---- */
    if (!TVP5147Setup())
    {
        camStatus = 1;
        DrawStatusBand(RED);
        while (1);
    }

    /* ---- PASO 4: esperar senal de video (franja amarilla si tarda) ---- */
    WaitVideoLock();

    /* ---- PASO 5: capturar, detectar, mandar la orden y mostrar ---- */
    camStatus = 3;
    StartCapture();

    while (1)
    {
        /* Espera un frame nuevo; mientras, sigue vaciando la cola de la UART */
        while (!captured)
            UartEspPump();
        times++;

        {
            const unsigned char *yp = (const unsigned char *) (videoTopY + OFFSET);
            const unsigned char *cp = (const unsigned char *) (videoTopC + OFFSET);
            unsigned int frame = capFrame;
            unsigned int t0 = TSCL, t1;

            /* 0. Filtro para mucha luz (modifica Y en el buffer capturado) */
            LightFilter((unsigned char *) yp);
            filterCycles = TSCL - t0;

            /* 1. Detectar LEDs rojos y esquinas de la puerta */
            t1 = TSCL;
            DetectRed(yp, cp);
            FindRings();
            BuildCandidates();
            FindDoor();
            detCycles = TSCL - t1;

            /* 2. Orden al ESP32, ya: no espera a pintar el monitor */
            SendCommand(frame);

            /* 3. Monitor: imagen a RGB565 + marcas, en un buffer libre */
            if (displayEnable)
            {
                int w = FreeRgbBuffer();
                unsigned short *rgb = rgbTop[w];

                t1 = TSCL;
                cbcr422sp_to_rgb565_c(cp, DISPLAY_IMAGE_HEIGHT, CAPTURE_IMAGE_WIDTH,
                        ccCoeff, yp, CAPTURE_IMAGE_WIDTH, rgb,
                        DISPLAY_IMAGE_WIDTH, DISPLAY_IMAGE_WIDTH);
                convCycles = TSCL - t1;
                UartEspPump();

                DrawOverlay(rgb);

                /* A memoria para que lo lea el DMA del LCD; despues se
                 * publica: el LCD lo coge en su siguiente fin de frame */
                CacheWBInv((unsigned int) rgbBuf[w], RGB_BUF_BYTES);
                showIdx = w;
            }

            procCycles = TSCL - t0;
        }

        /* Primero captured y despues processed: si fuera al reves, la
         * interrupcion podria dar un frame que se borraria aqui */
        captured = 0;
        processed = 1;

        UartEspPump();
        MeasureFps();
    }
}

/*
 * Decide la orden con la puerta de este frame y la manda al ESP32.
 * frame: numero de frame de la camara de esta imagen (29,97 por segundo).
 */
static void SendCommand(unsigned int frame)
{
    orden_cfg_t cfg;
    orden_t o;
    unsigned int t_ms;
    size_t n;

    cfg.zonaX           = cmdDeadX;
    cfg.zonaY           = cmdDeadY;
    cfg.anchoCerca      = cmdTooClose;
    cfg.imagenesPerdida = cmdHoldFrames;

    o = orden_decidir(&cmdState, &cfg, doorFound, doorCx, doorCy, doorW,
                      DISPLAY_IMAGE_WIDTH, DISPLAY_IMAGE_HEIGHT);
    cmdCode = (int) o;

    /* 1001/30 ms por frame (NTSC) */
    t_ms = (unsigned int) (((unsigned long long) frame * 1001u) / 30u);

    n = orden_linea(cmdLine, sizeof(cmdLine) - 1, t_ms, o);
    cmdLine[n] = '\0';                      /* para verla en Expressions */
    if (n > 0 && UartEspWrite(cmdLine, (unsigned int) n))
        cmdSent++;
}

/*
 * Devuelve un buffer del monitor que el LCD no esta leyendo ni va a leer.
 * Si no hay ninguno libre (solo pasa si se procesa mas rapido que el
 * refresco del monitor), espera al siguiente fin de frame del LCD.
 */
static int FreeRgbBuffer(void)
{
    int k;

    while (1)
    {
        int f0 = fbIdx[0], f1 = fbIdx[1], s = showIdx;

        for (k = 0; k < NUM_RGB; k++)
            if (k != f0 && k != f1 && k != s)
                return k;
        UartEspPump();
    }
}

/* Frames procesados y de la camara por segundo (x10), cada ~2 s */
static void MeasureFps(void)
{
    unsigned int lcd = lcdFrames;

    procCount++;
    if (lcd - fpsLcd0 >= FPS_WINDOW)
    {
        unsigned int dl = lcd - fpsLcd0;
        unsigned int cam = vpifFrames;

        procFps10 = (procCount * LCD_HZ_X100) / (dl * 10u);
        camFps10  = ((cam - fpsCam0) * LCD_HZ_X100) / (dl * 10u);
        procCount = 0;
        fpsLcd0 = lcd;
        fpsCam0 = cam;
    }
}

/******************************************************************************
**                      CAMARA (TVP5147)
*******************************************************************************/
static void Delay(volatile unsigned int delay)
{
    while (delay--);
}

/*
 * Prueba las dos direcciones posibles del TVP5147. Devuelve 1 si alguna
 * responde (y la deja configurada), 0 si ninguna.
 */
static int FindTVP5147(void)
{
    const unsigned int addrs[2] = {0x5D, 0x5C};
    unsigned int k;

    /* Inicializa el I2C (registra la interrupcion, 100 kHz) */
    I2CCodecIfInit(SOC_I2C_0_REGS, INT_CHANNEL_I2C, addrs[0]);

    for (k = 0; k < 2; k++)
    {
        I2CMasterSlaveAddrSet(SOC_I2C_0_REGS, addrs[k]);
        codecIfError = 0;
        (void) CodecRegRead(SOC_I2C_0_REGS, 0x3A);   /* lectura de prueba */
        if (!codecIfError)
        {
            tvpAddr = addrs[k];
            return 1;
        }
    }
    return 0;
}

/*
 * Misma secuencia que TVP5147CompositeInit() pero sin el bucle infinito.
 * Devuelve 1 si todas las escrituras I2C han ido bien.
 */
static int TVP5147Setup(void)
{
    codecIfError = 0;

    CodecRegWrite(SOC_I2C_0_REGS, 0x03, 0x01);
    Delay(1000000);
    CodecRegWrite(SOC_I2C_0_REGS, 0x03, 0x00);
    Delay(1000000);
    CodecRegWrite(SOC_I2C_0_REGS, 0x00, 0x05);     /* entrada compuesta */
    CodecRegWrite(SOC_I2C_0_REGS, 0x08, 0x00);
    CodecRegWrite(SOC_I2C_0_REGS, 0x0E, 0x04);
    CodecRegWrite(SOC_I2C_0_REGS, 0x34, 0x11);
    CodecRegWrite(SOC_I2C_0_REGS, 0x02, 0x01);

    return (codecIfError == 0);
}

/*
 * Espera a que el TVP5147 se enganche a la senal de video (mismo criterio
 * que el ejemplo). Si tarda, pone la franja amarilla pero sigue esperando:
 * si conectas la camara despues, arranca solo.
 */
static void WaitVideoLock(void)
{
    unsigned int tries = 0;

    while (1)
    {
        codecIfError = 0;
        tvpStatus = CodecRegRead(SOC_I2C_0_REGS, 0x3A);

        if (!codecIfError && ((tvpStatus | 0xF1) == 0xFF))
            break;                              /* senal enganchada */

        if (++tries == LOCK_TRIES)
        {
            camStatus = 2;
            DrawStatusBand(YELLOW);
        }
    }

    Delay(10000);
}

/*
 * Configura el VPIF y arranca la captura (copiado del ejemplo)
 */
static void StartCapture(void)
{
    SetUpVPIFRx();
    VPIFDMARequestSizeConfig(SOC_VPIF_0_REGS, VPIF_REQSIZE_ONE_TWENTY_EIGHT);
    VPIFEmulationControlSet(SOC_VPIF_0_REGS, VPIF_HALT);

    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_TOP_FIELD,
            VPIF_LUMA, (unsigned int) buff_luma[0], CAPTURE_IMAGE_WIDTH*2);
    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_TOP_FIELD,
            VPIF_CHROMA, (unsigned int) buff_chroma[0], CAPTURE_IMAGE_WIDTH*2);
    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_BOTTOM_FIELD,
            VPIF_LUMA, (unsigned int) (buff_luma[0] + CAPTURE_IMAGE_WIDTH), CAPTURE_IMAGE_WIDTH*2);
    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_BOTTOM_FIELD,
            VPIF_CHROMA, (unsigned int) (buff_chroma[0] + CAPTURE_IMAGE_WIDTH), CAPTURE_IMAGE_WIDTH*2);

    VPIFCaptureChanenEnable(SOC_VPIF_0_REGS, VPIF_CHANNEL_0);

    VPIFInterruptEnable(SOC_VPIF_0_REGS, VPIF_FRAMEINT_CH0);
    VPIFInterruptEnableSet(SOC_VPIF_0_REGS, VPIF_FRAMEINT_CH0);

    buffcount++;
    buffcount2 = buffcount - 1;
}

/******************************************************************************
**                      FILTRO PARA MUCHA LUZ
*******************************************************************************/
/*
 * y : esquina superior izquierda de la zona mostrada (640x480) dentro del
 *     buffer de luminancia capturado (paso de linea CAPTURE_IMAGE_WIDTH).
 *
 * 1. Histograma de Y en la rejilla 320x240 -> brillo medio y percentiles.
 * 2. Histeresis: entra en modo luz si meanY > brightOn, sale si < brightOff.
 * 3. En modo luz: tabla Y -> 16 + 219 * ((Y - lo) / (hi - lo)) ^ gamma
 *    (lo, hi = percentiles 2% y 98%, suavizados entre frames).
 * 4. Aplica la tabla a los 640x480 pixeles de la zona mostrada.
 */
static void LightFilter(unsigned char *y)
{
    const unsigned int n = GRID_W * GRID_H;
    const unsigned int tail = n / 50;           /* 2 % de los pixeles */
    unsigned int k, acc, sum = 0;
    int gx, gy, r, c, lo, hi;
    float g, range;

    /* 1. Histograma y brillo medio */
    for (k = 0; k < 256; k++)
        yHist[k] = 0;

    for (gy = 0; gy < GRID_H; gy++)
    {
        const unsigned char *line = y + (gy * 2) * CAPTURE_IMAGE_WIDTH;
        for (gx = 0; gx < GRID_W; gx++)
        {
            unsigned int v = line[gx * 2];
            yHist[v]++;
            sum += v;
        }
    }
    meanY = sum / n;

    /* 2. Histeresis para no estar entrando y saliendo */
    if (!brightMode && meanY > brightOn)
        brightMode = 1;
    else if (brightMode && meanY < brightOff)
        brightMode = 0;

    if (!filterEnable || !brightMode)
        return;

    /* 3. Percentiles 2 % y 98 % */
    acc = 0;
    lo = 0;
    while (lo < 255 && (acc += yHist[lo]) < tail)
        lo++;
    acc = 0;
    hi = 255;
    while (hi > 0 && (acc += yHist[hi]) < tail)
        hi--;
    if (hi - lo < 40)                           /* imagen casi plana */
    {
        hi = lo + 40;
        if (hi > 255) { hi = 255; lo = 215; }
    }

    /* Suavizado entre frames (filtro paso bajo de 1/8) */
    loSmooth += ((lo << 4) - loSmooth) / 8;
    hiSmooth += ((hi << 4) - hiSmooth) / 8;
    lo = loSmooth >> 4;
    hi = hiSmooth >> 4;
    if (hi <= lo)
        hi = lo + 1;
    yLow = lo;
    yHigh = hi;

    /* Tabla de conversion: solo se rehace si han cambiado los limites o la
     * gamma (256 powf por frame cuestan) */
    g = gammaBright;
    if (lo != lutLo || hi != lutHi || g != lutGamma)
    {
        range = (float) (hi - lo);
        for (k = 0; k < 256; k++)
        {
            if ((int) k <= lo)
                yLut[k] = 16;
            else if ((int) k >= hi)
                yLut[k] = 235;
            else
                yLut[k] = (unsigned char) (16.0f + 219.0f *
                           powf((float) ((int) k - lo) / range, g) + 0.5f);
        }
        lutLo = lo;
        lutHi = hi;
        lutGamma = g;
    }

    /* 4. Aplicar a la zona mostrada (las 480 lineas, ambos campos) */
    for (r = 0; r < DISPLAY_IMAGE_HEIGHT; r++)
    {
        unsigned char *line = y + r * CAPTURE_IMAGE_WIDTH;
        for (c = 0; c < DISPLAY_IMAGE_WIDTH; c++)
            line[c] = yLut[line[c]];
    }
}

/******************************************************************************
**                      DETECCION DE LEDS ROJOS
*******************************************************************************/
/*
 * Recorre la imagen capturada (YCbCr 4:2:2 semiplanar) en una rejilla de
 * 320x240 y clasifica cada punto:
 *   ROJO   : Y >= redYMin, Cr >= redCrMin, Cr - Cb >= redDiffMin,
 *            Cb >= redCbMin
 *   BLANCO : Y >= whiteYMin, |Cb-128| y |Cr-128| <= whiteChromaMax
 * Los rojos se agrupan en blobs[] y los blancos en whites[].
 *
 * y, c : apuntan a la esquina superior izquierda de la zona mostrada
 *        (misma zona de 640x480 que ves en el monitor).
 *
 * La mascara (showMask) ya no se pinta aqui sino en DrawOverlay(), porque la
 * imagen del monitor se genera despues de detectar (asi la orden sale antes).
 */
static void DetectRed(const unsigned char *y, const unsigned char *c)
{
    int gx, gy;
    int yMin = (int) redYMin, crMin = (int) redCrMin, diffMin = (int) redDiffMin;
    int cbMin = (int) redCbMin;
    int wYMin = (int) whiteYMin, wChr = (int) whiteChromaMax;
    int wantWhite = (detectMode != 0);
    int nb = 0, nw = 0, lastB = 0, lastW = 0, tooMuch = 0;
    unsigned int rp = 0, wp = 0;

    curY = y;
    curC = c;

    /* Sonda: media de 4x4 pixeles alrededor de (probeX, probeY) */
    {
        int px = probeX & ~1, py = probeY, dx, dy;
        unsigned int sy = 0, scb = 0, scr = 0;
        if (px < 2) px = 2;
        if (px > DISPLAY_IMAGE_WIDTH - 4) px = DISPLAY_IMAGE_WIDTH - 4;
        if (py < 2) py = 2;
        if (py > DISPLAY_IMAGE_HEIGHT - 3) py = DISPLAY_IMAGE_HEIGHT - 3;
        for (dy = -2; dy < 2; dy++)
            for (dx = -2; dx < 2; dx += 2)
            {
                const unsigned char *pyl = y + (py + dy) * CAPTURE_IMAGE_WIDTH;
                const unsigned char *pcl = c + (py + dy) * CAPTURE_IMAGE_WIDTH;
                sy  += pyl[px + dx] + pyl[px + dx + 1];
                scb += pcl[px + dx];
                scr += pcl[px + dx + 1];
            }
        probeYv = sy / 16;
        probeCb = scb / 8;
        probeCr = scr / 8;
    }

    for (gy = 0; gy < GRID_H; gy++)
    {
        /* Fila 2*gy de la imagen = siempre del campo superior */
        const unsigned char *yl = y + (gy * 2) * CAPTURE_IMAGE_WIDTH;
        const unsigned char *cl = c + (gy * 2) * CAPTURE_IMAGE_WIDTH;

        for (gx = 0; gx < GRID_W; gx++)
        {
            int col = gx * 2;               /* columna par = par CbCr */
            int Y  = yl[col];
            int Cb = cl[col];               /* byte par   = Cb */
            int Cr = cl[col + 1];           /* byte impar = Cr */

            if (!tooMuch && Y >= yMin && Cr >= crMin &&
                (Cr - Cb) >= diffMin && Cb >= cbMin)
            {
                if (++rp > MAX_RED_PIXELS)
                {
                    /* Demasiado rojo (pared, ropa...): no fiable */
                    tooMuch = 1;
                    nb = 0;
                }
                else
                    AddPixel(blobs, &nb, MAX_BLOBS, &lastB, gx, gy);
            }
            else if (wantWhite && wp < MAX_WHITE_PIXELS &&
                     Y >= wYMin &&
                     Cb >= 128 - wChr && Cb <= 128 + wChr &&
                     Cr >= 128 - wChr && Cr <= 128 + wChr)
            {
                wp++;
                AddPixel(whites, &nw, MAX_WHITE_BLOBS, &lastW, gx, gy);
            }
        }
    }

    MergeBlobs(blobs,  &nb, MIN_BLOB_PIXELS, MAX_BLOB_SIZE);
    MergeBlobs(whites, &nw, 1,               MAX_BLOB_SIZE);

    numBlobs    = nb;
    numWhite    = nw;
    redPixels   = rp;
    whitePixels = wp;
    tooMuchRed  = tooMuch;
}

/* El punto esta dentro de la mancha o a BLOB_JOIN_DIST de ella */
#define NEAR_BLOB(b, gx, gy) \
    ((gx) >= (b)->x0 - BLOB_JOIN_DIST && (gx) <= (b)->x1 + BLOB_JOIN_DIST && \
     (gy) >= (b)->y0 - BLOB_JOIN_DIST && (gy) <= (b)->y1 + BLOB_JOIN_DIST)

static void GrowBlob(Blob *b, int gx, int gy)
{
    if (gx < b->x0) b->x0 = gx;
    if (gx > b->x1) b->x1 = gx;
    if (gy < b->y0) b->y0 = gy;
    if (gy > b->y1) b->y1 = gy;
    b->n++;
    b->sx += gx;
    b->sy += gy;
}

/*
 * Anade un pixel a la mancha cercana de arr[] o crea una nueva.
 * *last es la ultima mancha que recibio un pixel: los pixeles de un LED
 * llegan seguidos, asi que casi siempre es esa y no hace falta recorrer
 * todas. Si el pixel queda cerca de varias, MergeBlobs las une igual.
 */
static void AddPixel(Blob *arr, int *count, int max, int *last, int gx, int gy)
{
    int k, n = *count;

    if (*last < n && NEAR_BLOB(&arr[*last], gx, gy))
    {
        GrowBlob(&arr[*last], gx, gy);
        return;
    }

    for (k = 0; k < n; k++)
    {
        if (NEAR_BLOB(&arr[k], gx, gy))
        {
            GrowBlob(&arr[k], gx, gy);
            *last = k;
            return;
        }
    }

    if (n < max)
    {
        Blob *b = &arr[n];
        b->x0 = b->x1 = gx;
        b->y0 = b->y1 = gy;
        b->n = 1;
        b->sx = gx;
        b->sy = gy;
        *last = n;
        *count = n + 1;
    }
}

/*
 * Une manchas que se tocan (al recorrer por filas, una misma mancha puede
 * haber empezado como dos) y descarta las muy pequenas o muy grandes.
 */
static void MergeBlobs(Blob *arr, int *count, unsigned int minPix,
                       int maxSize)
{
    int a, b, k, merged, n = *count;

    do
    {
        merged = 0;
        for (a = 0; a < n; a++)
            for (b = a + 1; b < n; b++)
            {
                Blob *A = &arr[a], *B = &arr[b];
                if (B->x0 <= A->x1 + BLOB_JOIN_DIST && B->x1 >= A->x0 - BLOB_JOIN_DIST &&
                    B->y0 <= A->y1 + BLOB_JOIN_DIST && B->y1 >= A->y0 - BLOB_JOIN_DIST)
                {
                    if (B->x0 < A->x0) A->x0 = B->x0;
                    if (B->x1 > A->x1) A->x1 = B->x1;
                    if (B->y0 < A->y0) A->y0 = B->y0;
                    if (B->y1 > A->y1) A->y1 = B->y1;
                    A->n  += B->n;
                    A->sx += B->sx;
                    A->sy += B->sy;
                    arr[b] = arr[--n];          /* quita B */
                    merged = 1;
                    b--;
                }
            }
    } while (merged);

    k = 0;
    for (a = 0; a < n; a++)
    {
        Blob *A = &arr[a];
        if (A->n >= minPix &&
            (A->x1 - A->x0) <= maxSize &&
            (A->y1 - A->y0) <= maxSize)
            arr[k++] = *A;
    }
    *count = k;
}

/* Mismo criterio de rojo que DetectRed, en un punto de la rejilla */
static int IsRed(int gx, int gy)
{
    int col, Y, Cb, Cr;

    if (gx < 0 || gx >= GRID_W || gy < 0 || gy >= GRID_H)
        return 0;

    col = gx * 2;
    Y  = curY[(gy * 2) * CAPTURE_IMAGE_WIDTH + col];
    Cb = curC[(gy * 2) * CAPTURE_IMAGE_WIDTH + col];
    Cr = curC[(gy * 2) * CAPTURE_IMAGE_WIDTH + col + 1];

    return (Y >= (int) redYMin && Cr >= (int) redCrMin &&
            (Cr - Cb) >= (int) redDiffMin && Cb >= (int) redCbMin);
}

/* Mismo criterio de blanco que DetectRed, en un punto de la rejilla */
static int IsWhite(int gx, int gy)
{
    int col, Y, Cb, Cr, w = (int) whiteChromaMax;

    if (gx < 0 || gx >= GRID_W || gy < 0 || gy >= GRID_H)
        return 0;

    col = gx * 2;
    Y  = curY[(gy * 2) * CAPTURE_IMAGE_WIDTH + col];
    Cb = curC[(gy * 2) * CAPTURE_IMAGE_WIDTH + col];
    Cr = curC[(gy * 2) * CAPTURE_IMAGE_WIDTH + col + 1];

    return (Y >= (int) whiteYMin &&
            Cb >= 128 - w && Cb <= 128 + w && Cr >= 128 - w && Cr <= 128 + w);
}

/*
 * Para cada mancha blanca, mira en 8 direcciones (horizontal, vertical y
 * diagonales) desde el borde de la mancha hacia fuera, hasta ringMaxWidth
 * puntos de rejilla. Si encuentra rojo en al menos ringMinHits direcciones,
 * es un patron "centro blanco + aro rojo".
 */
static void FindRings(void)
{
    /* Direcciones en decimas (diagonales ~0,7) */
    static const int dirX[8] = {10,  7,  0, -7, -10, -7,  0,  7};
    static const int dirY[8] = { 0,  7, 10,  7,   0, -7, -10, -7};
    int w, d, s, hits;

    numRings = 0;
    if (detectMode == 0)
        return;

    for (w = 0; w < numWhite; w++)
    {
        Blob *W = &whites[w];
        int cx, cy, rw, rh, r0;

        /* Centro demasiado pequeno: reflejo en una patilla, no un LED */
        if (W->n < ringMinCore)
            continue;

        cx = (int) (W->sx / W->n);
        cy = (int) (W->sy / W->n);
        rw = (W->x1 - W->x0);
        rh = (W->y1 - W->y0);
        r0 = ((rw > rh) ? rw : rh) / 2 + 1;         /* radio del centro */

        hits = 0;
        for (d = 0; d < 8; d++)
        {
            for (s = r0; s <= r0 + (int) ringMaxWidth; s++)
            {
                if (IsRed(cx + (dirX[d] * s) / 10, cy + (dirY[d] * s) / 10))
                {
                    hits++;
                    break;
                }
            }
        }

        if (hits >= (int) ringMinHits)
            ringIdx[numRings++] = w;
    }

    /* Supresion: si un aro esta dentro del halo de otro con mas centro
     * blanco, es un reflejo de ese LED y se quita. */
    if (ringSuppress)
    {
        int a, b, k = 0;
        int keep[MAX_WHITE_BLOBS];

        for (a = 0; a < numRings; a++)
        {
            Blob *A = &whites[ringIdx[a]];
            int ax = (int) (A->sx / A->n), ay = (int) (A->sy / A->n);
            keep[a] = 1;

            for (b = 0; b < numRings; b++)
            {
                Blob *B = &whites[ringIdx[b]];
                int bx, by, bw, bh, rb, dx, dy;

                if (b == a || B->n <= A->n)
                    continue;               /* solo uno mayor puede taparlo */

                bx = (int) (B->sx / B->n);
                by = (int) (B->sy / B->n);
                bw = B->x1 - B->x0;
                bh = B->y1 - B->y0;
                rb = ((bw > bh) ? bw : bh) / 2 + 1 + (int) ringMaxWidth;
                dx = ax - bx;
                dy = ay - by;
                if (dx * dx + dy * dy <= rb * rb)
                {
                    keep[a] = 0;
                    break;
                }
            }
        }

        for (a = 0; a < numRings; a++)
            if (keep[a])
                ringIdx[k++] = ringIdx[a];
        numRings = k;
    }
}

/*
 * Junta en cands[] los patrones de aro y las manchas rojas, segun
 * detectMode. En modo 2, una mancha roja que rodea a un patron de aro es
 * el propio aro y no se anade otra vez.
 */
static void BuildCandidates(void)
{
    int k, j, n = 0;
    unsigned int mode = detectMode;

    if (mode != 0)
    {
        for (k = 0; k < numRings; k++)
        {
            Blob *W = &whites[ringIdx[k]];
            int half = ((W->x1 - W->x0) > (W->y1 - W->y0) ?
                        (W->x1 - W->x0) : (W->y1 - W->y0)) + 8;
            cands[n].x = (int) ((2 * W->sx) / W->n);
            cands[n].y = (int) ((2 * W->sy) / W->n);
            cands[n].half = half;
            cands[n].score = 100000u + W->n;    /* siempre por delante */
            cands[n].isRing = 1;
            n++;
        }
    }

    if (mode != 1)
    {
        for (k = 0; k < numBlobs && n < MAX_CANDS; k++)
        {
            Blob *b = &blobs[k];
            int dup = 0;

            for (j = 0; j < numRings; j++)
            {
                Blob *W = &whites[ringIdx[j]];
                int wx = (int) (W->sx / W->n), wy = (int) (W->sy / W->n);
                if (wx >= b->x0 - 4 && wx <= b->x1 + 4 &&
                    wy >= b->y0 - 4 && wy <= b->y1 + 4)
                {
                    dup = 1;
                    break;
                }
            }
            if (dup)
                continue;

            cands[n].x = (int) ((2 * b->sx) / b->n);
            cands[n].y = (int) ((2 * b->sy) / b->n);
            cands[n].half = 10;
            cands[n].score = b->n;
            cands[n].isRing = 0;
            n++;
        }
    }

    numCands = n;
}

/*
 * Con 4 o mas candidatos, toma los 4 de mayor puntuacion (primero los
 * patrones de aro) y los ordena como esquinas:
 *   TL = menor x+y, BR = mayor x+y, TR = mayor x-y, BL = menor x-y
 */
static void FindDoor(void)
{
    int idx[4], used[MAX_CANDS];
    int k, j, best;
    Point p[4];
    int iTL = 0, iTR = 0, iBR = 0, iBL = 0;
    int n = numCands;

    doorFound = 0;
    if (n < 4)
        return;

    for (j = 0; j < n; j++)
        used[j] = 0;
    for (k = 0; k < 4; k++)
    {
        best = -1;
        for (j = 0; j < n; j++)
            if (!used[j] && (best < 0 || cands[j].score > cands[best].score))
                best = j;
        used[best] = 1;
        idx[k] = best;
    }

    for (k = 0; k < 4; k++)
    {
        p[k].x = cands[idx[k]].x;
        p[k].y = cands[idx[k]].y;
    }

    for (k = 1; k < 4; k++)
    {
        if (p[k].x + p[k].y < p[iTL].x + p[iTL].y) iTL = k;
        if (p[k].x + p[k].y > p[iBR].x + p[iBR].y) iBR = k;
        if (p[k].x - p[k].y > p[iTR].x - p[iTR].y) iTR = k;
        if (p[k].x - p[k].y < p[iBL].x - p[iBL].y) iBL = k;
    }

    if (iTL == iTR || iTL == iBR || iTL == iBL ||
        iTR == iBR || iTR == iBL || iBR == iBL)
        return;

    doorCorners[0] = p[iTL];
    doorCorners[1] = p[iTR];
    doorCorners[2] = p[iBR];
    doorCorners[3] = p[iBL];

    doorCx = (p[0].x + p[1].x + p[2].x + p[3].x) / 4;
    doorCy = (p[0].y + p[1].y + p[2].y + p[3].y) / 4;
    doorW  = ((p[iTR].x - p[iTL].x) + (p[iBR].x - p[iBL].x)) / 2;
    doorH  = ((p[iBL].y - p[iTL].y) + (p[iBR].y - p[iTR].y)) / 2;
    doorFound = 1;
}

/* Marcas sobre la imagen */
static void DrawOverlay(unsigned short *rgb)
{
    int k;

    /* Mascara de rojo (magenta) y de blanco (cian) */
    if (showMask)
        DrawMask(rgb);

    /* Zona muerta de las ordenes */
    if (showDeadZone)
    {
        int x0 = DISPLAY_IMAGE_WIDTH / 2 - cmdDeadX, x1 = DISPLAY_IMAGE_WIDTH / 2 + cmdDeadX;
        int y0 = DISPLAY_IMAGE_HEIGHT / 2 - cmdDeadY, y1 = DISPLAY_IMAGE_HEIGHT / 2 + cmdDeadY;
        DrawLine(rgb, x0, y0, x1, y0, BLUE);
        DrawLine(rgb, x1, y0, x1, y1, BLUE);
        DrawLine(rgb, x1, y1, x0, y1, BLUE);
        DrawLine(rgb, x0, y1, x0, y0, BLUE);
    }

    /* Orden mandada al ESP32 */
    DrawCommand(rgb);

    /* Cuadrado blanco arriba a la derecha si el filtro de luz esta activo */
    if (filterEnable && brightMode)
    {
        int x, y;
        for (y = 12; y < 28; y++)
            for (x = DISPLAY_IMAGE_WIDTH - 28; x < DISPLAY_IMAGE_WIDTH - 12; x++)
                PutPixel(rgb, x, y, WHITE);
    }

    /* Cruz blanca de la sonda de color */
    if (showProbe)
    {
        DrawLine(rgb, probeX - 15, probeY, probeX - 4, probeY, WHITE);
        DrawLine(rgb, probeX + 4,  probeY, probeX + 15, probeY, WHITE);
        DrawLine(rgb, probeX, probeY - 15, probeX, probeY - 4, WHITE);
        DrawLine(rgb, probeX, probeY + 4,  probeX, probeY + 15, WHITE);
    }

    /* Candidatos: amarillo = patron de aro, verde = mancha roja */
    for (k = 0; k < numCands; k++)
    {
        unsigned short col = cands[k].isRing ? YELLOW : GREEN;
        DrawBox(rgb, cands[k].x, cands[k].y, cands[k].half,     col);
        DrawBox(rgb, cands[k].x, cands[k].y, cands[k].half + 1, col);
    }

    if (doorFound)
    {
        /* Contorno de la puerta */
        for (k = 0; k < 4; k++)
        {
            Point a = doorCorners[k];
            Point b = doorCorners[(k + 1) % 4];
            DrawLine(rgb, a.x, a.y, b.x, b.y, CYAN);
            DrawLine(rgb, a.x + 1, a.y, b.x + 1, b.y, CYAN);
        }

        /* Cruz en el centro */
        DrawLine(rgb, doorCx - 12, doorCy, doorCx + 12, doorCy, WHITE);
        DrawLine(rgb, doorCx, doorCy - 12, doorCx, doorCy + 12, WHITE);
    }
}

static void PutPixel(unsigned short *rgb, int x, int y, unsigned short color)
{
    if (x >= 0 && x < DISPLAY_IMAGE_WIDTH && y >= 0 && y < DISPLAY_IMAGE_HEIGHT)
        rgb[y * DISPLAY_IMAGE_WIDTH + x] = color;
}

/* Linea de Bresenham */
static void DrawLine(unsigned short *rgb, int x0, int y0, int x1, int y1,
                     unsigned short color)
{
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int dy = (y1 > y0) ? (y0 - y1) : (y1 - y0);     /* negativo */
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy, e2;

    while (1)
    {
        PutPixel(rgb, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Cuadrado vacio centrado en (cx, cy) */
static void DrawBox(unsigned short *rgb, int cx, int cy, int half,
                    unsigned short color)
{
    DrawLine(rgb, cx - half, cy - half, cx + half, cy - half, color);
    DrawLine(rgb, cx + half, cy - half, cx + half, cy + half, color);
    DrawLine(rgb, cx + half, cy + half, cx - half, cy + half, color);
    DrawLine(rgb, cx - half, cy + half, cx - half, cy - half, color);
}

/* Cuadrado relleno centrado en (cx, cy) */
static void FillBox(unsigned short *rgb, int cx, int cy, int half,
                    unsigned short color)
{
    int x, y;

    for (y = cy - half; y <= cy + half; y++)
        for (x = cx - half; x <= cx + half; x++)
            PutPixel(rgb, x, y, color);
}

/* Pixeles rojos en magenta y blancos en cian (solo para ajustar umbrales) */
static void DrawMask(unsigned short *rgb)
{
    int gx, gy;
    int wantWhite = (detectMode != 0);

    for (gy = 0; gy < GRID_H; gy++)
        for (gx = 0; gx < GRID_W; gx++)
        {
            unsigned short mcol;

            if (IsRed(gx, gy))
                mcol = MAGENTA;
            else if (wantWhite && IsWhite(gx, gy))
                mcol = CYAN;
            else
                continue;

            PutPixel(rgb, gx * 2,     gy * 2,     mcol);
            PutPixel(rgb, gx * 2 + 1, gy * 2,     mcol);
            PutPixel(rgb, gx * 2,     gy * 2 + 1, mcol);
            PutPixel(rgb, gx * 2 + 1, gy * 2 + 1, mcol);
        }
}

/*
 * Orden mandada al ESP32: verde en el centro = adelante, rojo en el
 * centro = atras, amarillo en el borde hacia el que hay que moverse.
 * Quieto: nada.
 */
static void DrawCommand(unsigned short *rgb)
{
    const int W = DISPLAY_IMAGE_WIDTH, H = DISPLAY_IMAGE_HEIGHT, h = 10;

    switch (cmdCode)
    {
    case ORDEN_ARRIBA:    FillBox(rgb, W / 2, 2 * h,     h, YELLOW); break;
    case ORDEN_ABAJO:     FillBox(rgb, W / 2, H - 2 * h, h, YELLOW); break;
    case ORDEN_IZQUIERDA: FillBox(rgb, 2 * h, H / 2,     h, YELLOW); break;
    case ORDEN_DERECHA:   FillBox(rgb, W - 2 * h, H / 2, h, YELLOW); break;
    case ORDEN_ADELANTE:  FillBox(rgb, W / 2, H / 2,     h, GREEN);  break;
    case ORDEN_ATRAS:     FillBox(rgb, W / 2, H / 2,     h, RED);    break;
    default:              break;
    }
}

/******************************************************************************
**                      DIBUJO
*******************************************************************************/
static void DrawColorBars(unsigned short *img)
{
    const unsigned short colors[8] = {WHITE, YELLOW, CYAN, GREEN,
                                      MAGENTA, RED, BLUE, BLACK};
    unsigned int x, y;

    for (y = 0; y < DISPLAY_IMAGE_HEIGHT; y++)
        for (x = 0; x < DISPLAY_IMAGE_WIDTH; x++)
        {
            if (x < 4 || x >= DISPLAY_IMAGE_WIDTH - 4 ||
                y < 4 || y >= DISPLAY_IMAGE_HEIGHT - 4)
                img[y * DISPLAY_IMAGE_WIDTH + x] = WHITE;
            else
                img[y * DISPLAY_IMAGE_WIDTH + x] = colors[x / 80];
        }
}

/* Franja de estado de 60 lineas arriba, con borde negro */
static void DrawStatusBand(unsigned short color)
{
    unsigned int x, y;

    for (y = 4; y < 64; y++)
        for (x = 4; x < DISPLAY_IMAGE_WIDTH - 4; x++)
            rgbTop[BAR_BUF][y * DISPLAY_IMAGE_WIDTH + x] =
                (y < 8 || y >= 60) ? BLACK : color;

    CacheWBInv((unsigned int) rgbBuf[BAR_BUF], RGB_BUF_BYTES);
}

/******************************************************************************
**                      PERIFERICOS (copiado del ejemplo)
*******************************************************************************/
static void SetUpVPIFRx(void)
{
    VPIFInterruptDisable(SOC_VPIF_0_REGS, VPIF_FRAMEINT_CH1);
    VPIFInterruptDisable(SOC_VPIF_0_REGS, VPIF_FRAMEINT_CH0);

    VPIFCaptureChanenDisable(SOC_VPIF_0_REGS, VPIF_CHANNEL_1);
    VPIFCaptureChanenDisable(SOC_VPIF_0_REGS, VPIF_CHANNEL_0);

    VPIFCaptureIntframeConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_FRAME_INTERRUPT_BOTTOM);
    VPIFCaptureYcmuxModeSelect(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_YC_MUXED);
    VPIFCaptureModeConfig(SOC_VPIF_0_REGS, VPIF_480I, VPIF_CHANNEL_0, 0, (struct vbufParam *) 0);
}

static void SetUpLCD(void)
{
    PSCModuleControl(SOC_PSC_1_REGS, HW_PSC_LCDC, PSC_POWERDOMAIN_ALWAYS_ON,
            PSC_MDCTL_NEXT_ENABLE);

    LCDPinMuxSetup();
    RasterDisable(SOC_LCDC_0_REGS);
    RasterClkConfig(SOC_LCDC_0_REGS, LCD_PIXEL_CLK, LCDC_MODULE_CLK);
    RasterDMAConfig(SOC_LCDC_0_REGS, RASTER_DOUBLE_FRAME_BUFFER,
                    RASTER_BURST_SIZE_16, RASTER_FIFO_THRESHOLD_8,
                    RASTER_BIG_ENDIAN_DISABLE);
    RasterModeConfig(SOC_LCDC_0_REGS, RASTER_DISPLAY_MODE_TFT,
                     RASTER_PALETTE_DATA, RASTER_COLOR, RASTER_RIGHT_ALIGNED);
    RasterLSBDataOrderSelect(SOC_LCDC_0_REGS);
    RasterNibbleModeDisable(SOC_LCDC_0_REGS);
    RasterTiming2Configure(SOC_LCDC_0_REGS, RASTER_FRAME_CLOCK_LOW |
                                            RASTER_LINE_CLOCK_LOW  |
                                            RASTER_PIXEL_CLOCK_LOW |
                                            RASTER_SYNC_EDGE_RISING|
                                            RASTER_SYNC_CTRL_ACTIVE|
                                            RASTER_AC_BIAS_HIGH     , 0, 255);
    RasterHparamConfig(SOC_LCDC_0_REGS, DISPLAY_IMAGE_WIDTH, 64, 48, 48);
    RasterVparamConfig(SOC_LCDC_0_REGS, DISPLAY_IMAGE_HEIGHT, 2, 11, 31);
    RasterFIFODMADelayConfig(SOC_LCDC_0_REGS, 2);
}

static void SetupIntc(void)
{
    IntDSPINTCInit();

    IntRegister(C674X_MASK_INT5, VPIFIsr);
    IntEventMap(C674X_MASK_INT5, SYS_INT_VPIF_INT);
    IntEnable(C674X_MASK_INT5);

    IntRegister(C674X_MASK_INT6, LCDIsr);
    IntEventMap(C674X_MASK_INT6, SYS_INT_LCDC_INT);
    IntEnable(C674X_MASK_INT6);

    IntGlobalEnable();
}

static void VPIFIsr(void)
{
    IntEventClear(SYS_INT_VPIF_INT);
    vpifFrames++;                   /* reloj de la camara: 29,97 por segundo */

    if (!processed)
    {
        VPIFInterruptStatusClear(SOC_VPIF_0_REGS, VPIF_FRAMEINT_CH0);
        return;
    }

    processed = 0;
    captured = 0;
    buffcount++;
    buffcount2 = buffcount - 1;
    if (buffcount == 2)
        buffcount = 0;

    /* Tamano corregido: cada buffer mide WIDTH*HEIGHT bytes */
    CacheInv((unsigned int) buff_luma[buffcount],
            CAPTURE_IMAGE_WIDTH * CAPTURE_IMAGE_HEIGHT);
    CacheInv((unsigned int) buff_chroma[buffcount],
            CAPTURE_IMAGE_WIDTH * CAPTURE_IMAGE_HEIGHT);

    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_TOP_FIELD,
            VPIF_LUMA, (unsigned int) buff_luma[buffcount], CAPTURE_IMAGE_WIDTH*2);
    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_TOP_FIELD,
            VPIF_CHROMA, (unsigned int) buff_chroma[buffcount], CAPTURE_IMAGE_WIDTH*2);
    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_BOTTOM_FIELD,
            VPIF_LUMA, (unsigned int) (buff_luma[buffcount] + CAPTURE_IMAGE_WIDTH), CAPTURE_IMAGE_WIDTH*2);
    VPIFCaptureFBConfig(SOC_VPIF_0_REGS, VPIF_CHANNEL_0, VPIF_BOTTOM_FIELD,
            VPIF_CHROMA, (unsigned int) (buff_chroma[buffcount] + CAPTURE_IMAGE_WIDTH), CAPTURE_IMAGE_WIDTH*2);

    videoTopC = buff_chroma[buffcount2];
    videoTopY = buff_luma[buffcount2];
    capFrame = vpifFrames;
    captured = 1;

    VPIFInterruptStatusClear(SOC_VPIF_0_REGS, VPIF_FRAMEINT_CH0);
}

/*
 * Fin de frame del LCD: el registro de frame que acaba de terminar (FB0 o
 * FB1) pasa a apuntar al ultimo buffer terminado (showIdx). Asi el monitor
 * coge cada imagen nueva en cuanto esta, sin que main() tenga que esperar.
 */
static void LCDIsr(void)
{
    unsigned int status;
    int idx = showIdx;

    IntEventClear(SYS_INT_LCDC_INT);

    status = RasterIntStatus(SOC_LCDC_0_REGS,
            RASTER_END_OF_FRAME0_INT_STAT | RASTER_END_OF_FRAME1_INT_STAT);
    status = RasterClearGetIntStatus(SOC_LCDC_0_REGS, status);

    if (status & RASTER_END_OF_FRAME0_INT_STAT)
    {
        RasterDMAFBConfig(SOC_LCDC_0_REGS, (unsigned int) rgbBuf[idx],
                (unsigned int) (rgbBuf[idx] + RGB_PIXELS + 15), 0);
        fbIdx[0] = idx;
    }
    if (status & RASTER_END_OF_FRAME1_INT_STAT)
    {
        RasterDMAFBConfig(SOC_LCDC_0_REGS, (unsigned int) rgbBuf[idx],
                (unsigned int) (rgbBuf[idx] + RGB_PIXELS + 15), 1);
        fbIdx[1] = idx;
    }

    lcdFrames++;
}

/***************************** End Of File ************************************/
