/**
 * main_freertos.c  -  FreeRTOS multi-task demo on STM32F103RCT6 (StdPeriph lib)
 *
 * Tasks:
 *   SensorTask  : reads the rotary encoder every 100 ms, accumulates a position,
 *                 and posts it to a QUEUE.
 *   CommTask    : blocks on the queue, formats the value and prints it on UART1.
 *   DisplayTask : shows position + system state on the OLED (shared resource).
 *   LedTask     : LED state machine. Normal = LED1(PD2) slow blink.
 *                 KEY0(PC5) press -> ISR gives a SEMAPHORE -> toggles ALARM,
 *                 ALARM = LED0(PA8) fast blink + "ALARM!" on OLED.
 *
 * FreeRTOS primitives demonstrated: Queue + Mutex + Binary Semaphore (from ISR).
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"

#include "delay.h"
#include "oled.h"
#include "encoder.h"

#include <stdio.h>
#include <string.h>

/* ---------- LED / KEY pin mapping ---------- */
#define LED1_ON()   GPIO_ResetBits(GPIOD, GPIO_Pin_2)   /* PD2 */
#define LED1_OFF()  GPIO_SetBits(GPIOD,   GPIO_Pin_2)
#define LED1_TOG()  GPIO_WriteBit(GPIOD, GPIO_Pin_2, \
                    (BitAction)(1 - GPIO_ReadOutputDataBit(GPIOD, GPIO_Pin_2)))
#define LED0_ON()   GPIO_ResetBits(GPIOA, GPIO_Pin_8)   /* PA8 */
#define LED0_OFF()  GPIO_SetBits(GPIOA,   GPIO_Pin_8)
#define LED0_TOG()  GPIO_WriteBit(GPIOA, GPIO_Pin_8, \
                    (BitAction)(1 - GPIO_ReadOutputDataBit(GPIOA, GPIO_Pin_8)))

/* ---------- shared objects ---------- */
static QueueHandle_t     xSensorQueue;   /* SensorTask -> CommTask          */
static SemaphoreHandle_t xOledMutex;     /* protects the OLED (2 writers)   */
static SemaphoreHandle_t xKeySem;        /* given from KEY0 ISR -> LedTask  */

static volatile int32_t g_position = 0;  /* 32-bit aligned -> atomic on CM3 */
static volatile int8_t  g_alarm    = 0;

/* ============================================================= */
/*  peripheral init (self-contained, FreeRTOS-safe priorities)   */
/* ============================================================= */
static void LED_Init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOD | RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_InitTypeDef g;
    g.GPIO_Mode  = GPIO_Mode_Out_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_Pin   = GPIO_Pin_2;  GPIO_Init(GPIOD, &g);   /* LED1 PD2 */
    g.GPIO_Pin   = GPIO_Pin_8;  GPIO_Init(GPIOA, &g);   /* LED0 PA8 */
    LED1_OFF(); LED0_OFF();
}

static void KEY_Init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO, ENABLE);

    GPIO_InitTypeDef g;
    g.GPIO_Mode  = GPIO_Mode_IPU;      /* KEY0 = PC5, pull-up */
    g.GPIO_Pin   = GPIO_Pin_5;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOC, &g);

    GPIO_EXTILineConfig(GPIO_PortSourceGPIOC, GPIO_PinSource5);

    EXTI_InitTypeDef e;
    e.EXTI_Line    = EXTI_Line5;
    e.EXTI_Mode    = EXTI_Mode_Interrupt;
    e.EXTI_Trigger = EXTI_Trigger_Falling;
    e.EXTI_LineCmd = ENABLE;
    EXTI_Init(&e);

    NVIC_InitTypeDef n;
    n.NVIC_IRQChannel = EXTI9_5_IRQn;
    /* preemption priority MUST be numerically >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5)
       because this ISR calls a FreeRTOS '...FromISR' API */
    n.NVIC_IRQChannelPreemptionPriority = 6;
    n.NVIC_IRQChannelSubPriority        = 0;
    n.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&n);
}

static void USART1_TX_Init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1 | RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_InitTypeDef g;
    g.GPIO_Pin   = GPIO_Pin_9;          /* PA9 = TX */
    g.GPIO_Mode  = GPIO_Mode_AF_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &g);

    USART_InitTypeDef u;
    u.USART_BaudRate            = 115200;
    u.USART_WordLength          = USART_WordLength_8b;
    u.USART_StopBits            = USART_StopBits_1;
    u.USART_Parity              = USART_Parity_No;
    u.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    u.USART_Mode                = USART_Mode_Tx;
    USART_Init(USART1, &u);
    USART_Cmd(USART1, ENABLE);
}

static void uart_send_str(const char *s)
{
    while (*s) {
        USART_SendData(USART1, (uint8_t)*s++);
        while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET);
    }
}

/* ============================================================= */
/*  KEY0 interrupt -> give semaphore                             */
/* ============================================================= */
void EXTI9_5_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line5) != RESET) {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xSemaphoreGiveFromISR(xKeySem, &xHigherPriorityTaskWoken);
        EXTI_ClearITPendingBit(EXTI_Line5);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}

/* ============================================================= */
/*  Tasks                                                        */
/* ============================================================= */
static void vSensorTask(void *pv)
{
    (void)pv;
    for (;;) {
        int16_t diff = Encoder_Get_Diff();
        g_position += diff;
        xQueueSend(xSensorQueue, (void *)&g_position, 0);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void vCommTask(void *pv)
{
    (void)pv;
    int32_t val;
    char buf[48];
    for (;;) {
        if (xQueueReceive(xSensorQueue, &val, portMAX_DELAY) == pdTRUE) {
            sprintf(buf, "pos=%d state=%s\r\n", (int)val, g_alarm ? "ALARM" : "OK");
            uart_send_str(buf);
        }
    }
}

static void vDisplayTask(void *pv)
{
    (void)pv;
    char line[24];
    for (;;) {
        if (xSemaphoreTake(xOledMutex, portMAX_DELAY) == pdTRUE) {
            /* IMPORTANT: OLED_P8x16Str / OLED_P6x8Str write DIRECTLY to the panel.
               Do NOT mix them with the buffer API (OLED_Clear_BUF / OLED_Refresh_BUF):
               refreshing the empty buffer would erase the text every frame -> flicker.
               Pad fields with spaces so stale longer text is overwritten in place. */
            OLED_P8x16Str(0, 0, "FreeRTOS Demo");
            sprintf(line, "POS: %-6d", (int)g_position);
            OLED_P6x8Str(0, 3, line);
            sprintf(line, "STATE: %-7s", g_alarm ? "ALARM" : "NORMAL");
            OLED_P6x8Str(0, 5, line);
            xSemaphoreGive(xOledMutex);
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

static void vLedTask(void *pv)
{
    (void)pv;
    uint32_t tick = 0;
    for (;;) {
        /* check the key event (non-blocking) */
        if (xSemaphoreTake(xKeySem, 0) == pdTRUE) {
            g_alarm = !g_alarm;
            LED1_OFF();
            LED0_OFF();
        }

        if (g_alarm) {
            LED0_TOG();                 /* fast blink on PA8 */
            LED1_OFF();
        } else {
            if ((tick % 5) == 0)        /* slow blink on PD2 (every 500ms) */
                LED1_TOG();
            LED0_OFF();
        }

        tick++;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ============================================================= */
int main(void)
{
    /* FreeRTOS on Cortex-M3 REQUIRES all 4 bits as preemption (group 4) */
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_4);

    delay_init();
    USART1_TX_Init();
    LED_Init();
    KEY_Init();
    Encoder_Init();
    OLED_IIC_Init();
    OLED_Init();

    uart_send_str("FreeRTOS multitask demo start\r\n");

    xSensorQueue = xQueueCreate(8, sizeof(int32_t));
    xOledMutex   = xSemaphoreCreateMutex();
    xKeySem      = xSemaphoreCreateBinary();

    xTaskCreate(vSensorTask,  "Sensor",  128, NULL, 3, NULL);
    xTaskCreate(vCommTask,    "Comm",    256, NULL, 2, NULL);
    xTaskCreate(vDisplayTask, "Display", 256, NULL, 2, NULL);
    xTaskCreate(vLedTask,     "Led",     128, NULL, 1, NULL);

    vTaskStartScheduler();   /* never returns */

    for (;;);
}
