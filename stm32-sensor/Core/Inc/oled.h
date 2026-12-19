/* SSD1306 128x64 OLED 驱动（软件 I2C）
 * 引脚：PB8 = SCL，PB9 = SDA（开漏输出 + 内部上拉）
 */
#ifndef OLED_H
#define OLED_H

#include <stdint.h>

void OLED_Init(void);          /* 初始化屏幕 */
void OLED_Clear(void);         /* 清空显存 */
void OLED_Refresh(void);       /* 把显存整帧刷到屏幕 */

void OLED_DrawPixel(uint8_t x, uint8_t y, uint8_t on);   /* 画一个点 */
void OLED_DrawChar(uint8_t x, uint8_t y, char ch, uint8_t scale);      /* 画一个字符，可放大 */
void OLED_DrawString(uint8_t x, uint8_t y, const char *s, uint8_t scale); /* 画一串字符 */

#endif /* OLED_H */
