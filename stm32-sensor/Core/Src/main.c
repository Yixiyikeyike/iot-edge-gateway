/* STM32F103C8T6 真实温度检测节点
 *
 * 功能：
 *   1. 通过 ADC1_IN2（PA2）读取热敏电阻模块 AO 输出，换算成摄氏度
 *   2. 在 0.96 寸 OLED（SSD1306，软件 I2C）上实时显示温度、ADC、电压、电阻
 *   3. 每 1 秒通过 USART1（PA9/PA10，115200 8N1）输出一行 JSON，给上位机桥接脚本
 *
 * 接线（按当前硬件描述）：
 *   PA2   <- 热敏电阻模块 AO   （模块 VCC 接 3.3V，GND 接 GND，DO 悬空）
 *   PA9   -> USB-TTL 的 RXD   （USART1_TX）
 *   PA10  <- USB-TTL 的 TXD   （USART1_RX，本程序暂不收）
 *   PB6   -> OLED 的 GND      （用 GPIO 当屏幕地；建议改接 GND）
 *   PB7   -> OLED 的 VCC      （用 GPIO 当屏幕电源；建议改接 3.3V）
 *   PB8   -> OLED 的 SCL      （软件 I2C）
 *   PB9   -> OLED 的 SDA      （软件 I2C）
 *   PA13  <- ST-Link SWDIO
 *   PA14  <- ST-Link SWCLK
 *   PC13  -> 板载 LED（每秒翻转一次，作为心跳）
 *
 * 说明：
 *   - 主频使用内部 HSI 8MHz（和之前的 stm32clk 工程一致，简单稳）
 *   - 热敏模块原理图：VCC--10K--AO--热敏电阻--GND，所以温度越高 AO 电压越低
 *   - NTC 参数默认按 10K@25℃、B=3950 计算，如果读数不准，改下面的宏或加 OFFSET
 *   - 输出温度用"毫摄氏度"整数，避免在 MCU 上格式化浮点数（省 Flash / 库依赖）
 */

#include "stm32f1xx_hal.h"
#include "oled.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---------------- 硬件引脚 ---------------- */
#define SENSOR_ADC_CHANNEL   ADC_CHANNEL_2      /* PA2 = ADC1_IN2 */
#define SENSOR_GPIO_PORT     GPIOA
#define SENSOR_GPIO_PIN      GPIO_PIN_2

#define DEVICE_ID            "stm32-real-01"    /* MQTT 里的设备名 */

/* OLED 电源接在 PB6/PB7 上（你的接线）。改接 3.3V/GND 后可把这里设为 0 */
#define OLED_POWER_FROM_GPIO 1
#define OLED_PWR_PORT        GPIOB
#define OLED_GND_PIN         GPIO_PIN_6
#define OLED_VCC_PIN         GPIO_PIN_7

/* 板载 LED（Blue Pill 的 PC13，低电平点亮） */
#define LED_PORT             GPIOC
#define LED_PIN              GPIO_PIN_13

/* ---------------- 热敏电阻参数 ---------------- */
/* 模块：VCC -- R1(10K) -- AO -- NTC -- GND
 *   AO 电压 = VCC * R_ntc / (R1 + R_ntc)
 *   所以 R_ntc = R1 * V_AO / (VCC - V_AO)
 *
 * 常见 NTC 参数：10K@25℃、B=3950。不同批次的模块可能有差异，
 * 如果和真实温度差几度，优先调整 NTC_B_VALUE，或者加 TEMP_OFFSET_C。 */
#define NTC_R0_OHM           10000.0f
#define NTC_B_VALUE          3950.0f
#define NTC_T0_KELVIN        298.15f          /* 25℃ */
#define SERIES_R_OHM         10000.0f         /* 模块上的 R1 */
#define TEMP_OFFSET_C        0.0f             /* 校准偏移，例如 -1.5f */

/* ---------------- ADC / 输出参数 ---------------- */
#define ADC_VREF_VOLTS       3.3f             /* 模块和 ADC 都用板子 3.3V 供电 */
#define ADC_FULL_SCALE       4095.0f
#define ADC_SAMPLE_COUNT     16               /* 多次采样取平均，抑制噪声 */
#define PUBLISH_PERIOD_MS    1000u            /* 每秒上报一次（改这里改频率） */
#define OLED_REFRESH_MS      1000u

/* 调试变量：可用 ST-Link 在内存里观察 */
volatile uint32_t dbg_adc_raw = 0;
volatile int32_t  dbg_temp_mc = 0;
volatile uint32_t dbg_valid    = 0;
volatile uint32_t dbg_stage    = 0;   /* 启动到哪一步，排查卡死用 */

static ADC_HandleTypeDef  hadc1;
static UART_HandleTypeDef huart1;

/* ---------------- 声明 ---------------- */
static void SystemClock_Config(void);
static void GPIO_Init(void);
static void ADC1_Init(void);
static void USART1_Init(void);
static uint16_t adc_read_average(void);
static int voltage_to_temp(float voltage, float *temp_c, float *r_ntc);
static void display_values(uint16_t raw, float voltage, float r_ntc, int valid, float temp_c);
static void send_telemetry(int32_t temp_mc);
static void uart_send(const char *s);
void Error_Handler(void);

int main(void)
{
    dbg_stage = 1;
    HAL_Init();

    dbg_stage = 2;
    SystemClock_Config();

    dbg_stage = 3;
    GPIO_Init();

    dbg_stage = 4;
    USART1_Init();
    uart_send("BOOT stm32-sensor\r\n");   /* 串口先初始化，方便排查 */

    dbg_stage = 5;
    ADC1_Init();
    uart_send("ADC INIT OK\r\n");

    dbg_stage = 6;
#if OLED_POWER_FROM_GPIO
    /* 屏幕电源由 PB7/PB6 提供，等电源稳定再初始化 */
    HAL_Delay(100);
#endif
    OLED_Init();
    uart_send("OLED INIT OK\r\n");

    dbg_stage = 7;
    uint32_t last_pub = HAL_GetTick();
    dbg_stage = 8;          /* 已进入主循环 */

    while (1)
    {
        uint32_t now = HAL_GetTick();

        if ((now - last_pub) >= PUBLISH_PERIOD_MS)
        {
            last_pub = now;

            uint16_t raw = adc_read_average();
            float voltage = (float)raw * ADC_VREF_VOLTS / ADC_FULL_SCALE;
            float temp_c = 0.0f;
            float r_ntc = 0.0f;

            int valid = (raw != 0xFFFF) &&
                        voltage_to_temp(voltage, &temp_c, &r_ntc);

            int32_t temp_mc = valid ? (int32_t)lroundf(temp_c * 1000.0f) : 0;

            dbg_adc_raw = raw;
            dbg_temp_mc = temp_mc;
            dbg_valid   = (uint32_t)valid;

            display_values(raw, voltage, r_ntc, valid, temp_c);

            /* 只有读数有效才发 JSON，避免把错误值送进网关 */
            if (valid)
            {
                send_telemetry(temp_mc);
            }

            /* 心跳灯：每秒翻转一次 */
            HAL_GPIO_TogglePin(LED_PORT, LED_PIN);
        }

        HAL_Delay(10);
    }
}

/* ---------------- 时钟：HSI 8MHz ---------------- */
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState            = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState        = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK)
    {
        Error_Handler();
    }

    clk.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                         RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_HSI;
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_0) != HAL_OK)
    {
        Error_Handler();
    }
}

/* ---------------- GPIO ---------------- */
static void GPIO_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    /* 板载 LED：推挽输出，先高电平熄灭（低电平点亮） */
    HAL_GPIO_WritePin(LED_PORT, LED_PIN, GPIO_PIN_SET);
    gpio.Pin   = LED_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(LED_PORT, &gpio);

#if OLED_POWER_FROM_GPIO
    /* 用 PB6 当 OLED 的 GND（低），PB7 当 OLED 的 VCC（高）
     * 先写 ODR 再切换为输出，避免上电瞬间电平跳变 */
    HAL_GPIO_WritePin(OLED_PWR_PORT, OLED_GND_PIN, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(OLED_PWR_PORT, OLED_VCC_PIN, GPIO_PIN_SET);

    gpio.Pin   = OLED_GND_PIN | OLED_VCC_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(OLED_PWR_PORT, &gpio);
#endif

    /* 热敏电阻 AO -> PA2 模拟输入 */
    gpio.Pin  = SENSOR_GPIO_PIN;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(SENSOR_GPIO_PORT, &gpio);

    /* USART1：PA9 = TX（复用推挽），PA10 = RX（输入上拉） */
    gpio.Pin   = GPIO_PIN_9;
    gpio.Mode  = GPIO_MODE_AF_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);

    gpio.Pin  = GPIO_PIN_10;
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &gpio);
}

/* ---------------- ADC ---------------- */
static void ADC1_Init(void)
{
    __HAL_RCC_ADC1_CLK_ENABLE();

    /* PCLK2=8MHz，6 分频 -> 1.33MHz（F103 ADC 最高 14MHz） */
    __HAL_RCC_ADC_CONFIG(RCC_ADCPCLK2_DIV6);

    hadc1.Instance = ADC1;
    hadc1.Init.ScanConvMode          = ADC_SCAN_DISABLE;
    hadc1.Init.ContinuousConvMode    = DISABLE;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.NbrOfDiscConversion   = 0;
    hadc1.Init.ExternalTrigConv      = ADC_SOFTWARE_START;
    hadc1.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion       = 1;
    if (HAL_ADC_Init(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }

    ADC_ChannelConfTypeDef ch = {0};
    ch.Channel      = SENSOR_ADC_CHANNEL;
    ch.Rank         = 1;
    /* 热敏模块 AO 内阻大约 5K（10K||10K），采样时间给到最大，保证采样电容充满 */
    ch.SamplingTime = ADC_SAMPLETIME_239CYCLES_5;
    if (HAL_ADC_ConfigChannel(&hadc1, &ch) != HAL_OK)
    {
        Error_Handler();
    }

    /* 上电校准，改善 ADC 精度 */
    if (HAL_ADCEx_Calibration_Start(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }
}

static uint16_t adc_read_average(void)
{
    uint32_t sum = 0;

    for (uint32_t i = 0; i < ADC_SAMPLE_COUNT; i++)
    {
        if (HAL_ADC_Start(&hadc1) != HAL_OK)
        {
            return 0xFFFF;
        }
        if (HAL_ADC_PollForConversion(&hadc1, 20) != HAL_OK)
        {
            HAL_ADC_Stop(&hadc1);
            return 0xFFFF;
        }
        sum += HAL_ADC_GetValue(&hadc1);
    }

    return (uint16_t)(sum / ADC_SAMPLE_COUNT);
}

/* ---------------- 电压 -> 温度 ---------------- */
static int voltage_to_temp(float voltage, float *temp_c, float *r_ntc)
{
    /* 电压太靠近 0 或 VCC 说明分压已经饱和（传感器没接/短路/开路） */
    if (voltage <= 0.02f || voltage >= (ADC_VREF_VOLTS - 0.02f))
    {
        return 0;
    }

    /* 模块电路：VCC -- 10K -- AO -- NTC -- GND
     *   V_AO = VCC * R_ntc / (10K + R_ntc)
     *   R_ntc = 10K * V_AO / (VCC - V_AO) */
    float r = SERIES_R_OHM * voltage / (ADC_VREF_VOLTS - voltage);

    if (r < 200.0f || r > 200000.0f)
    {
        return 0;           /* 明显不合理，多半是接线问题 */
    }

    /* B 值公式：1/T = 1/T0 + ln(R/R0)/B */
    float inv_t = 1.0f / NTC_T0_KELVIN + logf(r / NTC_R0_OHM) / NTC_B_VALUE;
    float t = 1.0f / inv_t - 273.15f + TEMP_OFFSET_C;

    if (t < -40.0f || t > 125.0f)
    {
        return 0;
    }

    if (r_ntc != NULL)
    {
        *r_ntc = r;
    }
    *temp_c = t;
    return 1;
}

/* ---------------- OLED 显示 ---------------- */
static void display_values(uint16_t raw, float voltage, float r_ntc, int valid, float temp_c)
{
    char line[24];

    OLED_Clear();
    OLED_DrawString(0, 0, "STM32 TEMP SENSOR", 1);

    if (valid)
    {
        int32_t t100 = (int32_t)lroundf(temp_c * 100.0f);
        int32_t ip = t100 / 100;
        int32_t fp = t100 % 100;
        if (fp < 0)
        {
            fp = -fp;
        }
        snprintf(line, sizeof(line), "TEMP %ld.%02ld C", (long)ip, (long)fp);
        OLED_DrawString(0, 9, line, 1);
    }
    else
    {
        OLED_DrawString(0, 9, "TEMP ERROR", 1);
    }

    snprintf(line, sizeof(line), "ADC %u", (unsigned)raw);
    OLED_DrawString(0, 18, line, 1);

    int32_t v100 = (int32_t)lroundf(voltage * 100.0f);
    snprintf(line, sizeof(line), "V %ld.%02ld V",
             (long)(v100 / 100), (long)(v100 % 100));
    OLED_DrawString(0, 27, line, 1);

    snprintf(line, sizeof(line), "R %ld OHM", (long)(r_ntc + 0.5f));
    OLED_DrawString(0, 36, line, 1);

    /* 字库只有大写字母/数字/冒号/点/减号，ID 用大写显示 */
    OLED_DrawString(0, 45, "ID STM32-REAL-01", 1);
    OLED_DrawString(0, 54, "TX 115200", 1);

    OLED_Refresh();
}

/* ---------------- 串口输出 ---------------- */
static void uart_send(const char *s)
{
    HAL_UART_Transmit(&huart1, (uint8_t *)s, (uint16_t)strlen(s), 100);
}

/* ---------------- 串口 JSON 输出 ---------------- */
static void send_telemetry(int32_t temp_mc)
{
    char line[96];
    int n = snprintf(line, sizeof(line),
                     "{\"device\":\"%s\",\"temp_mc\":%ld,\"humi_mc\":0}\r\n",
                     DEVICE_ID, (long)temp_mc);

    if (n > 0)
    {
        HAL_UART_Transmit(&huart1, (uint8_t *)line, (uint16_t)n, 100);
    }
}

/* ---------------- USART1 ---------------- */
static void USART1_Init(void)
{
    __HAL_RCC_USART1_CLK_ENABLE();

    huart1.Instance          = USART1;
    huart1.Init.BaudRate     = 115200;
    huart1.Init.WordLength   = UART_WORDLENGTH_8B;
    huart1.Init.StopBits     = UART_STOPBITS_1;
    huart1.Init.Parity       = UART_PARITY_NONE;
    huart1.Init.Mode         = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart1) != HAL_OK)
    {
        Error_Handler();
    }
}

/* SysTick 中断，由 HAL 维护 1ms 节拍（HAL_Delay / 超时判断都依赖它） */
void SysTick_Handler(void)
{
    HAL_IncTick();
}

void Error_Handler(void)
{
    dbg_stage = 0xEEEE;    /* 卡在初始化错误 */
    __disable_irq();
    while (1)
    {
        /* 快闪 LED，方便肉眼判断是 Error_Handler */
        HAL_GPIO_TogglePin(LED_PORT, LED_PIN);
        for (volatile uint32_t i = 0; i < 200000; i++)
        {
        }
    }
}
