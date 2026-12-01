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

    /* 1. 最優先：先開啟所有用到的 GPIO 與 AFIO 時鐘，設定才有效 */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                           RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO,
                           ENABLE);

    /* 2. 關閉 JTAG，釋放 PA15(RD)、PB3(DB3)、PB4(DB4)，保留 SWD 除錯 */
    GPIO_PinRemapConfig(GPIO_Remap_SWJ_JTAGDisable, ENABLE);

    /* 3. PB0~PB7 -> DB0~DB7，PB8 -> LCD_RST (合併為 0x01FF 一次初始化) */
    GPIO_InitStructure.GPIO_Pin   = 0x01FF;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOB, &GPIO_InitStructure);

    /* 4. PC8, PC9, PC10 -> CS, RS, WR (移除 PC11，保留給 OV7670 SIOD) */
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    /* 5. PA15 -> RD */
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_15;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    /* 6. 先設定各控制腳預設閒置電位，避免復位期間誤觸發寫入 */
    LCD_CS_HIGH();
    LCD_WR_HIGH();
    LCD_RD_HIGH();  // 8080 寫入期間 RDX 必須固定為高電位
    LCD_RST_HIGH();

    /* 7. 執行 PB8 硬體復位脈衝 (RESX 為低電位有效) */
    LCD_SafeDelayMs(10);
    LCD_RST_LOW();      // RST = 0（低電位復位）
    LCD_SafeDelayMs(20);
    LCD_RST_HIGH();     // RST = 1（釋放復位）
    LCD_SafeDelayMs(120); // 等待內部電路與 NV 記憶體載入穩定

    /* 8. 軟體復位與電源、VCOM 初始化序列 */
    LCD_WriteCmd(0x01); // Software Reset
    LCD_SafeDelayMs(120);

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



#if 1 // for debug test

/* 切換 PB0~PB7 為上拉輸入（若實體斷路會穩定讀到 0xFF，方便判斷） */
static void LCD_DataBus_Input(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    GPIO_InitStructure.GPIO_Pin  = 0x00FF;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOB, &GPIO_InitStructure);
}

/* 切回 PB0~PB7 為推挽輸出 */
static void LCD_DataBus_Output(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    GPIO_InitStructure.GPIO_Pin   = 0x00FF;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOB, &GPIO_InitStructure);
}

/* 透過 RD 脈衝讀取 1 Byte（在 RD 低電位期間取樣） */
static uint8_t LCD_ReadBus8(void)
{
    uint8_t val;
    LCD_RD_LOW();
    for (volatile uint16_t d = 0; d < 50; d++);
    val = (uint8_t)(GPIOB->IDR & 0x00FF);
    LCD_RD_HIGH();
    for (volatile uint16_t d = 0; d < 50; d++);
    return val;
}

/* 讀取 MIPI 架構暫存器（如 0xD3 讀 ID4、0x09 讀顯示狀態） */
void LCD_ReadCmdBytes(uint8_t cmd, uint8_t *buf, uint8_t len)
{
    LCD_RD_HIGH();
    LCD_WR_HIGH();
    LCD_CS_LOW();

    LCD_RS_LOW();
    LCD_WriteBus(cmd);

    LCD_DataBus_Input();
    LCD_RS_HIGH();
    for (uint8_t i = 0; i < len; i++) {
        buf[i] = LCD_ReadBus8();
    }

    LCD_CS_HIGH();
    LCD_DataBus_Output();
}

/* 讀取舊款 16-bit 暫存器架構 ID（如 ILI9325 / ILI9328 / R61505 的 Reg 0x00） */
uint16_t LCD_ReadID_Reg00(void)
{
    uint8_t hi, lo;
    LCD_RD_HIGH();
    LCD_WR_HIGH();
    LCD_CS_LOW();

    LCD_RS_LOW();
    LCD_WriteBus(0x00);
    LCD_WriteBus(0x00);

    LCD_DataBus_Input();
    LCD_RS_HIGH();
    hi = LCD_ReadBus8();
    lo = LCD_ReadBus8();

    LCD_CS_HIGH();
    LCD_DataBus_Output();
    return ((uint16_t)hi << 8) | lo;
}


#endif

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/