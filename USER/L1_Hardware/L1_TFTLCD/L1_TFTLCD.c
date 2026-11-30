/**
 ******************************************************************************
 * @file           : L1_TFTLCD.c
 * @brief          : TFT LCD Module
 * @author         : Rex Cheng (bloodmooon1993@gmail.com)
 * @copyright      : Copyright (c) 2023
 ******************************************************************************
 */

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
#include "L1_TFTLCD.h"

/****************************************************************************************************************
 * Private typedef
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private define
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private macro
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private variables
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private function prototypes
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private functions
 ****************************************************************************************************************/

/* Note:
    放慢 8080 寫入脈寬並替換為不依賴 DWT/RTOS 的安全延時
    暫時將 lcd_ili9341.c 的延時與匯流排寫入改為慢速版本
    排除杜邦線寄生電容造成 WR 上升沿抓錯資料，以及 Sleep Out (0x11) 後等待不足的問題
*/

static __inline void LCD_WriteBus(uint8_t data)
{
    /* 使用 BSRR 原子操作，只改動 PB0~PB7，不干擾 PB8~PB15 */
    GPIOB->BSRR = ((uint32_t)(~data & 0x00FF) << 16) | (data & 0x00FF);
    LCD_WR_LOW();
    for (volatile uint8_t d = 0; d < 10; d++)
        ;
    LCD_WR_HIGH(); // ILI9341 在 WRX 上升沿鎖存資料
    for (volatile uint8_t d = 0; d < 10; d++)
        ;
}
void LCD_WriteCmd(uint8_t cmd)
{
    LCD_RS_LOW();
    LCD_CS_LOW();
    LCD_WriteBus(cmd);
    LCD_CS_HIGH();
}

void LCD_WriteData8(uint8_t data)
{
    LCD_RS_HIGH();
    LCD_CS_LOW();
    LCD_WriteBus(data);
    LCD_CS_HIGH();
}

void LCD_WriteData16(uint16_t color)
{
    LCD_RS_HIGH();
    LCD_CS_LOW();
    LCD_WriteBus(color >> 8);
    LCD_WriteBus(color & 0xFF);
    LCD_CS_HIGH();
}

void LCD_SetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    LCD_WriteCmd(0x2A); // CASET
    LCD_WriteData8(x0 >> 8);
    LCD_WriteData8(x0 & 0xFF);
    LCD_WriteData8(x1 >> 8);
    LCD_WriteData8(x1 & 0xFF);

    LCD_WriteCmd(0x2B); // PASET
    LCD_WriteData8(y0 >> 8);
    LCD_WriteData8(y0 & 0xFF);
    LCD_WriteData8(y1 >> 8);
    LCD_WriteData8(y1 & 0xFF);

    LCD_WriteCmd(0x2C); // RAMWR
}

void LCD_FillRect(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color)
{
    uint32_t total = (uint32_t)(x1 - x0 + 1) * (y1 - y0 + 1);
    uint8_t hi = color >> 8, lo = color & 0xFF;
    LCD_SetWindow(x0, y0, x1, y1);
    LCD_RS_HIGH();
    LCD_CS_LOW();
    for (uint32_t i = 0; i < total; i++)
    {
        LCD_WriteBus(hi);
        LCD_WriteBus(lo);
    }
    LCD_CS_HIGH();
}

void ILI9341_8Bit_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    /* 1. 將 PC11 (LCD_RST) 設為推挽輸出 */
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10 | GPIO_Pin_11;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    /* 2. 在送出 0x01 Software Reset 之前，先做硬體復位 */
    GPIO_SetBits(GPIOC, GPIO_Pin_11); // RST = 1
    LCD_SafeDelayMs(10);
    GPIO_ResetBits(GPIOC, GPIO_Pin_11); // RST = 0（低電位復位）
    LCD_SafeDelayMs(20);
    GPIO_SetBits(GPIOC, GPIO_Pin_11); // RST = 1（釋放復位）
    LCD_SafeDelayMs(120);             // 等待內部電路穩定

    /* 3. 關鍵：一定要開啟 AFIO 時鐘，才能 Remap 釋放 JTAG 腳位 */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                               RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO,
                           ENABLE);

    /* 4. 關鍵：關閉 JTAG，釋放 PA15(RD)、PB3(DB3)、PB4(DB4)，保留 SWD 燒錄 */
    GPIO_PinRemapConfig(GPIO_Remap_SWJ_JTAGDisable, ENABLE);

    /* PB0~PB7 -> DB0~DB7 */
    GPIO_InitStructure.GPIO_Pin = 0x00FF;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOB, &GPIO_InitStructure);

    /* PC8, PC9, PC10 -> CS, RS, WR (請再次核對 .h 巨集與紫電A 腳位圖) */
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    /* PA15 -> RD */
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_15;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    LCD_CS_HIGH();
    LCD_WR_HIGH();
    LCD_RD_HIGH(); // 8080 寫入期間 RDX 必須固定為高電位

    LCD_SafeDelayMs(120); // 等待硬體復位穩定
    LCD_WriteCmd(0x01);   // Software Reset
    LCD_SafeDelayMs(120);

    /* 5. 補齊完整電源、電荷幫浦與 VCOM 初始化序列 */
    LCD_WriteCmd(0xCF);
    LCD_WriteData8(0x00);
    LCD_WriteData8(0xC1);
    LCD_WriteData8(0x30);
    LCD_WriteCmd(0xED);
    LCD_WriteData8(0x64);
    LCD_WriteData8(0x03);
    LCD_WriteData8(0x12);
    LCD_WriteData8(0x81);
    LCD_WriteCmd(0xE8);
    LCD_WriteData8(0x85);
    LCD_WriteData8(0x10);
    LCD_WriteData8(0x7A);
    LCD_WriteCmd(0xCB);
    LCD_WriteData8(0x39);
    LCD_WriteData8(0x2C);
    LCD_WriteData8(0x00);
    LCD_WriteData8(0x34);
    LCD_WriteData8(0x02);
    LCD_WriteCmd(0xF7);
    LCD_WriteData8(0x20);
    LCD_WriteCmd(0xEA);
    LCD_WriteData8(0x00);
    LCD_WriteData8(0x00);

    LCD_WriteCmd(0xC0);
    LCD_WriteData8(0x1B); // Power Control 1 (VRH)
    LCD_WriteCmd(0xC1);
    LCD_WriteData8(0x01); // Power Control 2 (SAP/BT)
    LCD_WriteCmd(0xC5);
    LCD_WriteData8(0x30);
    LCD_WriteData8(0x30); // VCOM Control 1
    LCD_WriteCmd(0xC7);
    LCD_WriteData8(0xB7); // VCOM Control 2

    LCD_WriteCmd(0x36);
    LCD_WriteData8(0x28); // MADCTL: 橫向 320x240 + BGR
    LCD_WriteCmd(0x3A);
    LCD_WriteData8(0x55); // Pixel Format: 16-bit RGB565

    LCD_WriteCmd(0xB1);
    LCD_WriteData8(0x00);
    LCD_WriteData8(0x1A); // Frame Rate
    LCD_WriteCmd(0xB6);
    LCD_WriteData8(0x0A);
    LCD_WriteData8(0xA2); // Display Function

    LCD_WriteCmd(0x11); // Sleep Out
    LCD_SafeDelayMs(120);

    LCD_WriteCmd(0x29); // Display ON
    LCD_SafeDelayMs(20);
}

// TFT LCD 顯示測試：紅、綠、藍全螢幕切換 + 中央色塊驗證
void ILI9341_Display_Test(void)
{
    printf("TFT LCD Display Test Start...\r\n");
    LCD_FillRect(0, 0, 319, 239, 0xF800); // 紅
    LCD_SafeDelayMs(300);
    LCD_FillRect(0, 0, 319, 239, 0x07E0); // 綠
    LCD_SafeDelayMs(300);
    LCD_FillRect(0, 0, 319, 239, 0x001F); // 藍
    LCD_SafeDelayMs(300);
    LCD_FillRect(0, 0, 319, 239, 0x0000);   // 黑底
    LCD_FillRect(60, 40, 259, 199, 0xFFE0); // 中央黃色測試框
    LCD_SafeDelayMs(500);
    printf("TFT LCD Display Test Done.\r\n");
}

/* 簡易忙等延時，避免 DWT 未啟用或排程器未啟動導致延時為 0 */
static void LCD_SafeDelayMs(uint32_t ms)
{
    while (ms--)
    {
        for (volatile uint32_t i = 0; i < 8000; i++)
            ;
    }
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/