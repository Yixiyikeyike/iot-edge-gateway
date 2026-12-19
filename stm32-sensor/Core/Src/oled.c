/* SSD1306 128x64 OLED 驱动，使用软件 I2C 模拟时序
 * 接线：PB8 = SCL，PB9 = SDA（开漏输出 + 内部上拉）
 *
 * 性能上的两个关键处理：
 *   1. 直接写 BSRR/BRR 寄存器，绕开 HAL_GPIO_WritePin 的函数调用开销
 *   2. 刷新时逐页比较影子缓冲区，只发送内容真的变了的页
 */
#include "oled.h"
#include "stm32f1xx_hal.h"

#define OLED_SCL_PIN   GPIO_PIN_8
#define OLED_SDA_PIN   GPIO_PIN_9
#define OLED_PORT      GPIOB
#define OLED_I2C_ADDR  0x78u   /* 7 位地址 0x3C 左移一位 */

/* 显存：128 列 x 8 页，共 1024 字节 */
static uint8_t fb[8][128];
/* 影子缓冲区：记录屏幕上已经显示的内容，用于按页比较 */
static uint8_t fb_sent[8][128];

/* ---------------- 软件 I2C 底层 ---------------- */

/* 半位延时；8MHz 主频下约 2.2us，对应 200kHz 左右，SSD1306 支持到 400kHz */
static void dly(void)
{
    for (volatile uint32_t i = 0; i < 2; i++)
    {
        __NOP();
    }
}

/* 直接操作寄存器置位/复位，比 HAL_GPIO_WritePin 快很多 */
static inline void scl(uint8_t v)
{
    if (v)
    {
        OLED_PORT->BSRR = OLED_SCL_PIN;
    }
    else
    {
        OLED_PORT->BRR = OLED_SCL_PIN;
    }
}

static inline void sda(uint8_t v)
{
    if (v)
    {
        OLED_PORT->BSRR = OLED_SDA_PIN;
    }
    else
    {
        OLED_PORT->BRR = OLED_SDA_PIN;
    }
}

/* 起始条件：SCL 高电平期间 SDA 由高变低 */
static void i2c_start(void)
{
    sda(1); dly();
    scl(1); dly();
    sda(0); dly();
    scl(0); dly();
}

/* 停止条件：SCL 高电平期间 SDA 由低变高 */
static void i2c_stop(void)
{
    sda(0); dly();
    scl(1); dly();
    sda(1); dly();
}

/* 发送一个字节，高位在前，末尾补一个时钟让从机回 ACK（不检查 ACK） */
static void i2c_write(uint8_t b)
{
    for (uint8_t i = 0; i < 8; i++)
    {
        sda((b & 0x80u) ? 1 : 0);
        b <<= 1;
        dly();
        scl(1); dly();
        scl(0); dly();
    }
    /* ACK 时钟 */
    sda(1); dly();
    scl(1); dly();
    scl(0); dly();
}

/* 写一条命令：控制字节 0x00 表示后面是命令 */
static void oled_cmd(uint8_t c)
{
    i2c_start();
    i2c_write(OLED_I2C_ADDR);
    i2c_write(0x00);
    i2c_write(c);
    i2c_stop();
}

/* 写一串显存数据：控制字节 0x40 表示后面是数据 */
static void oled_data(const uint8_t *d, uint16_t n)
{
    i2c_start();
    i2c_write(OLED_I2C_ADDR);
    i2c_write(0x40);
    for (uint16_t i = 0; i < n; i++)
    {
        i2c_write(d[i]);
    }
    i2c_stop();
}

/* ---------------- 对外接口 ---------------- */

void OLED_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();

    /* 开漏输出：既能主动拉低，也能靠上拉回到高电平 */
    gpio.Pin   = OLED_SCL_PIN | OLED_SDA_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_OD;
    gpio.Pull  = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(OLED_PORT, &gpio);

    scl(1);
    sda(1);
    HAL_Delay(50);      /* 等屏幕电源稳定 */

    /* SSD1306 标准上电初始化序列 */
    static const uint8_t init_seq[] = {
        0xAE,        /* 关显示 */
        0xD5, 0x80,  /* 时钟分频 */
        0xA8, 0x3F,  /* 复用率 1/64 */
        0xD3, 0x00,  /* 显示偏移 0 */
        0x40,        /* 起始行 0 */
        0x8D, 0x14,  /* 打开电荷泵 */
        0x20, 0x00,  /* 水平寻址模式 */
        0xA1,        /* 段重映射 */
        0xC8,        /* COM 反向扫描 */
        0xDA, 0x12,  /* COM 引脚配置 */
        0x81, 0xCF,  /* 对比度，觉得暗可以调大 */
        0xD9, 0xF1,  /* 预充电周期 */
        0xDB, 0x40,  /* VCOMH 电压 */
        0xA4,        /* 显示跟随显存 */
        0xA6,        /* 正常显示（非反色） */
        0x2E,        /* 关闭滚动 */
        0xAF         /* 开显示 */
    };

    for (uint16_t i = 0; i < sizeof(init_seq); i++)
    {
        oled_cmd(init_seq[i]);
    }

    OLED_Clear();
    OLED_Refresh();
}

void OLED_Clear(void)
{
    for (uint8_t p = 0; p < 8; p++)
    {
        for (uint8_t x = 0; x < 128; x++)
        {
            fb[p][x] = 0x00;
        }
    }
}

/* 刷新屏幕：逐页比较影子缓冲区，只把变化的页发出去
 * 时钟界面每秒只会改动第 0、1 页，因此单次刷新只需发 256 字节
 */
void OLED_Refresh(void)
{
    for (uint8_t page = 0; page < 8; page++)
    {
        uint8_t changed = 0;

        for (uint8_t x = 0; x < 128; x++)
        {
            if (fb[page][x] != fb_sent[page][x])
            {
                changed = 1;
                break;
            }
        }
        if (!changed)
        {
            continue;       /* 这一页没变化，跳过 */
        }

        i2c_start();
        i2c_write(OLED_I2C_ADDR);
        i2c_write(0x00);
        i2c_write(0xB0 | page);   /* 选择页 */
        i2c_write(0x00);          /* 列地址低 4 位 */
        i2c_write(0x10);          /* 列地址高 4 位 */
        i2c_stop();

        oled_data(fb[page], 128);

        for (uint8_t x = 0; x < 128; x++)
        {
            fb_sent[page][x] = fb[page][x];   /* 更新影子缓冲区 */
        }
    }
}

void OLED_DrawPixel(uint8_t x, uint8_t y, uint8_t on)
{
    if (x > 127 || y > 63)
    {
        return;     /* 越界直接忽略 */
    }
    if (on)
    {
        fb[y >> 3][x] |= (uint8_t)(1u << (y & 7));
    }
    else
    {
        fb[y >> 3][x] &= (uint8_t)~(1u << (y & 7));
    }
}

/* 5x7 点阵字库：每字符 5 字节，每字节一列，bit0 在最上面 */
static const uint8_t *glyph(char ch)
{
    switch (ch)
    {
    case '0': { static const uint8_t g[5] = {0x3E,0x51,0x49,0x45,0x3E}; return g; }
    case '1': { static const uint8_t g[5] = {0x00,0x42,0x7F,0x40,0x00}; return g; }
    case '2': { static const uint8_t g[5] = {0x42,0x61,0x51,0x49,0x46}; return g; }
    case '3': { static const uint8_t g[5] = {0x21,0x41,0x45,0x4B,0x31}; return g; }
    case '4': { static const uint8_t g[5] = {0x18,0x14,0x12,0x7F,0x10}; return g; }
    case '5': { static const uint8_t g[5] = {0x27,0x45,0x45,0x45,0x39}; return g; }
    case '6': { static const uint8_t g[5] = {0x3C,0x4A,0x49,0x49,0x30}; return g; }
    case '7': { static const uint8_t g[5] = {0x01,0x71,0x09,0x05,0x03}; return g; }
    case '8': { static const uint8_t g[5] = {0x36,0x49,0x49,0x49,0x36}; return g; }
    case '9': { static const uint8_t g[5] = {0x06,0x49,0x49,0x29,0x1E}; return g; }
    case ':': { static const uint8_t g[5] = {0x00,0x36,0x36,0x00,0x00}; return g; }
    case '-': { static const uint8_t g[5] = {0x08,0x08,0x08,0x08,0x08}; return g; }
    case '.': { static const uint8_t g[5] = {0x00,0x60,0x60,0x00,0x00}; return g; }
    case 'A': { static const uint8_t g[5] = {0x7E,0x11,0x11,0x11,0x7E}; return g; }
    case 'B': { static const uint8_t g[5] = {0x7F,0x49,0x49,0x49,0x36}; return g; }
    case 'C': { static const uint8_t g[5] = {0x3E,0x41,0x41,0x41,0x22}; return g; }
    case 'D': { static const uint8_t g[5] = {0x7F,0x41,0x41,0x22,0x1C}; return g; }
    case 'E': { static const uint8_t g[5] = {0x7F,0x49,0x49,0x49,0x41}; return g; }
    case 'F': { static const uint8_t g[5] = {0x7F,0x09,0x09,0x09,0x01}; return g; }
    case 'G': { static const uint8_t g[5] = {0x3E,0x41,0x49,0x49,0x7A}; return g; }
    case 'H': { static const uint8_t g[5] = {0x7F,0x08,0x08,0x08,0x7F}; return g; }
    case 'I': { static const uint8_t g[5] = {0x00,0x41,0x7F,0x41,0x00}; return g; }
    case 'J': { static const uint8_t g[5] = {0x20,0x40,0x41,0x3F,0x01}; return g; }
    case 'K': { static const uint8_t g[5] = {0x7F,0x08,0x14,0x22,0x41}; return g; }
    case 'L': { static const uint8_t g[5] = {0x7F,0x40,0x40,0x40,0x40}; return g; }
    case 'M': { static const uint8_t g[5] = {0x7F,0x02,0x0C,0x02,0x7F}; return g; }
    case 'N': { static const uint8_t g[5] = {0x7F,0x04,0x08,0x10,0x7F}; return g; }
    case 'O': { static const uint8_t g[5] = {0x3E,0x41,0x41,0x41,0x3E}; return g; }
    case 'P': { static const uint8_t g[5] = {0x7F,0x09,0x09,0x09,0x06}; return g; }
    case 'Q': { static const uint8_t g[5] = {0x3E,0x41,0x51,0x21,0x5E}; return g; }
    case 'R': { static const uint8_t g[5] = {0x7F,0x09,0x19,0x29,0x46}; return g; }
    case 'S': { static const uint8_t g[5] = {0x46,0x49,0x49,0x49,0x31}; return g; }
    case 'T': { static const uint8_t g[5] = {0x01,0x01,0x7F,0x01,0x01}; return g; }
    case 'U': { static const uint8_t g[5] = {0x3F,0x40,0x40,0x40,0x3F}; return g; }
    case 'V': { static const uint8_t g[5] = {0x1F,0x20,0x40,0x20,0x1F}; return g; }
    case 'W': { static const uint8_t g[5] = {0x3F,0x40,0x38,0x40,0x3F}; return g; }
    case 'X': { static const uint8_t g[5] = {0x63,0x14,0x08,0x14,0x63}; return g; }
    case 'Y': { static const uint8_t g[5] = {0x07,0x08,0x70,0x08,0x07}; return g; }
    case 'Z': { static const uint8_t g[5] = {0x61,0x51,0x49,0x45,0x43}; return g; }
    default:  { static const uint8_t g[5] = {0x00,0x00,0x00,0x00,0x00}; return g; }  /* 未收录字符当空格 */
    }
}

/* 画一个字符，scale 为放大倍数 */
void OLED_DrawChar(uint8_t x, uint8_t y, char ch, uint8_t scale)
{
    const uint8_t *g = glyph(ch);

    for (uint8_t col = 0; col < 5; col++)
    {
        for (uint8_t row = 0; row < 7; row++)
        {
            if (g[col] & (uint8_t)(1u << row))
            {
                /* 放大时一个点画成 scale x scale 的方块 */
                for (uint8_t dy = 0; dy < scale; dy++)
                {
                    for (uint8_t dx = 0; dx < scale; dx++)
                    {
                        OLED_DrawPixel((uint8_t)(x + col * scale + dx),
                                       (uint8_t)(y + row * scale + dy), 1);
                    }
                }
            }
        }
    }
}

/* 画字符串：每个字符占 6*scale 像素宽（5 列点阵 + 1 列间隔） */
void OLED_DrawString(uint8_t x, uint8_t y, const char *s, uint8_t scale)
{
    uint8_t cx = x;
    while (*s)
    {
        if (*s != ' ')
        {
            OLED_DrawChar(cx, y, *s, scale);
        }
        cx = (uint8_t)(cx + 6 * scale);
        s++;
    }
}
