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

Touch_Calib_t g_touch_calib = {
    .raw_x_min = 450,
    .raw_x_max = 3650,
    .raw_y_min = 450,
    .raw_y_max = 3650,
    .swap_xy   = 1,
    .invert_x  = 0,
    .invert_y  = 1
};

#if 1 // For Debugging

/* 新增全域除錯變數：直接加入 Keil Watch 1 監看，完全不需 UART */
volatile uint8_t  g_tp_detect_d0[3] = {1, 1, 1}; /* [0]=PC8(CS), [1]=PC9(RS), [2]=PC10(WR) */
volatile uint8_t  g_tp_detect_d1[3] = {1, 1, 1};
volatile uint16_t g_tp_z    = 0;
volatile uint16_t g_tp_rawA = 0;
volatile uint16_t g_tp_rawB = 0;
volatile uint16_t g_tp_x    = 0;
volatile uint16_t g_tp_y    = 0;

#endif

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

    /* 新增：初始化 D0(PB0/ADC8) 與 D1(PB1/ADC9) 共用觸控所需之 ADC1 */
    Touch_ADC1_Init();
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

/* 簡易微秒延時，讓觸控電阻膜電壓穩定 (72MHz 下約 1us/次) */
static void Touch_DelayUs(uint16_t us)
{
    while (us--)
    {
        for (volatile uint8_t i = 0; i < 10; i++)
            ;
    }
}

static void Touch_SetPinMode(GPIO_TypeDef *port, uint16_t pin, GPIOMode_TypeDef mode)
{
    GPIO_InitTypeDef g;
    g.GPIO_Pin   = pin;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_Mode  = mode;
    GPIO_Init(port, &g);
}

/* 關鍵保護：每次觸控操作結束立刻把腳位切回 8080 輸出模式與閒置高電位 */
static void LCD_RestorePins_AfterTouch(void)
{
    Touch_SetPinMode(GPIOB, GPIO_Pin_0 | GPIO_Pin_1, GPIO_Mode_Out_PP);
    Touch_SetPinMode(GPIOC, GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10, GPIO_Mode_Out_PP);
    LCD_CS_HIGH();
    LCD_RS_HIGH();
    LCD_WR_HIGH();
    LCD_RD_HIGH();
}

/* 單次採樣 5 筆並去頭尾取中間 3 筆平均，抑制電阻屏雜訊 */
static uint16_t Touch_ADC_ReadAvg(uint8_t adcChannel)
{
    uint16_t s[5];
    uint16_t tmp;

    ADC_RegularChannelConfig(ADC1, adcChannel, 1, ADC_SampleTime_239Cycles5);
    for (uint8_t i = 0; i < 5; i++)
    {
        ADC_SoftwareStartConvCmd(ADC1, ENABLE);
        while (ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC) == RESET)
            ;
        s[i] = ADC_GetConversionValue(ADC1);
    }

    for (uint8_t i = 0; i < 4; i++)
    {
        for (uint8_t j = 0; j < 4 - i; j++)
        {
            if (s[j] > s[j + 1])
            {
                tmp = s[j];
                s[j] = s[j + 1];
                s[j + 1] = tmp;
            }
        }
    }
    return (uint16_t)((s[1] + s[2] + s[3]) / 3);
}

/* 初始化 ADC1 (PCLK2=72MHz / 6 = 12MHz，低於 14MHz 上限) */
void Touch_ADC1_Init(void)
{
    ADC_InitTypeDef ADC_InitStructure;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_ADC1, ENABLE);
    RCC_ADCCLKConfig(RCC_PCLK2_Div6);

    ADC_DeInit(ADC1);
    ADC_InitStructure.ADC_Mode               = ADC_Mode_Independent;
    ADC_InitStructure.ADC_ScanConvMode       = DISABLE;
    ADC_InitStructure.ADC_ContinuousConvMode = DISABLE;
    ADC_InitStructure.ADC_ExternalTrigConv   = ADC_ExternalTrigConv_None;
    ADC_InitStructure.ADC_DataAlign          = ADC_DataAlign_Right;
    ADC_InitStructure.ADC_NbrOfChannel       = 1;
    ADC_Init(ADC1, &ADC_InitStructure);

    ADC_Cmd(ADC1, ENABLE);

    /* 硬體自我校準 */
    ADC_ResetCalibration(ADC1);
    while (ADC_GetResetCalibrationStatus(ADC1))
        ;
    ADC_StartCalibration(ADC1);
    while (ADC_GetCalibrationStatus(ADC1))
        ;
}


/* 讀取電阻觸控原始 ADC 值 (回傳 1=有效按壓, 0=未按下) */
uint8_t Touch_ReadRaw(uint16_t *rawA, uint16_t *rawB, uint16_t *zAdc)
{
    uint16_t z1, z2, va, vb;

    /* 預先將三支控制腳與 RD 皆拉高，確保非觸控腳維持 HIGH 保護 ILI9341 */
    GPIOC->BSRR = GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10;
    LCD_RD_HIGH();

    /* Step A: 按壓偵測 — Plate A(D0 層) 接地，Plate B(D1 層) 上拉後讀 PB1(ADC9) */
    Touch_SetPinMode(GPIOC, TP_D0_CTRL_PIN, GPIO_Mode_Out_PP);
    GPIOC->BRR = TP_D0_CTRL_PIN;
    Touch_SetPinMode(GPIOB, GPIO_Pin_0, GPIO_Mode_IN_FLOATING);
    Touch_SetPinMode(GPIOC, TP_D1_CTRL_PIN, GPIO_Mode_IPU);
    Touch_SetPinMode(GPIOB, GPIO_Pin_1, GPIO_Mode_AIN);
    Touch_DelayUs(30);
    z1 = Touch_ADC_ReadAvg(ADC_Channel_9);

    if (zAdc) *zAdc = z1;
    if (z1 > 2800)
    {
        LCD_RestorePins_AfterTouch();
        return 0; /* 未按下 */
    }

    /* Step B: 測 Plate A 座標 — PB0=3.3V, TP_D0_CTRL=GND, 浮空 TP_D1_CTRL, 讀 PB1(ADC9) */
    Touch_SetPinMode(GPIOB, GPIO_Pin_0, GPIO_Mode_Out_PP);
    GPIOB->BSRR = GPIO_Pin_0;
    Touch_SetPinMode(GPIOC, TP_D0_CTRL_PIN, GPIO_Mode_Out_PP);
    GPIOC->BRR  = TP_D0_CTRL_PIN;
    Touch_SetPinMode(GPIOC, TP_D1_CTRL_PIN, GPIO_Mode_IN_FLOATING);
    Touch_SetPinMode(GPIOB, GPIO_Pin_1, GPIO_Mode_AIN);
    Touch_DelayUs(40);
    va = Touch_ADC_ReadAvg(ADC_Channel_9);

    /* Step C: 測 Plate B 座標 — PB1=3.3V, TP_D1_CTRL=GND, 浮空 TP_D0_CTRL, 讀 PB0(ADC8) */
    Touch_SetPinMode(GPIOB, GPIO_Pin_1, GPIO_Mode_Out_PP);
    GPIOB->BSRR = GPIO_Pin_1;
    Touch_SetPinMode(GPIOC, TP_D1_CTRL_PIN, GPIO_Mode_Out_PP);
    GPIOC->BRR  = TP_D1_CTRL_PIN;
    Touch_SetPinMode(GPIOC, TP_D0_CTRL_PIN, GPIO_Mode_IN_FLOATING);
    Touch_SetPinMode(GPIOB, GPIO_Pin_0, GPIO_Mode_AIN);
    Touch_DelayUs(40);
    vb = Touch_ADC_ReadAvg(ADC_Channel_8);

    /* Step D: 二次確認手指仍壓在螢幕上，過濾鬆手瞬間的飛點 */
    Touch_SetPinMode(GPIOC, TP_D0_CTRL_PIN, GPIO_Mode_Out_PP);
    GPIOC->BRR = TP_D0_CTRL_PIN;
    Touch_SetPinMode(GPIOB, GPIO_Pin_0, GPIO_Mode_IN_FLOATING);
    Touch_SetPinMode(GPIOC, TP_D1_CTRL_PIN, GPIO_Mode_IPU);
    Touch_SetPinMode(GPIOB, GPIO_Pin_1, GPIO_Mode_AIN);
    Touch_DelayUs(20);
    z2 = Touch_ADC_ReadAvg(ADC_Channel_9);

    /* Step E: 立刻還原 LCD 8080 匯流排腳位 */
    LCD_RestorePins_AfterTouch();

    if (z2 > 2800)
        return 0;

    if (rawA) *rawA = va;
    if (rawB) *rawB = vb;
    return 1;
}

/* 將原始 ADC 值映射為橫屏 320x240 像素座標 */
uint8_t Touch_GetXY(uint16_t *lcdX, uint16_t *lcdY)
{
    uint16_t rx, ry;
    int32_t  x, y;
    int32_t  dx = g_touch_calib.raw_x_max - g_touch_calib.raw_x_min;
    int32_t  dy = g_touch_calib.raw_y_max - g_touch_calib.raw_y_min;

    if (dx == 0 || dy == 0)
        return 0;
    if (!Touch_ReadRaw(&rx, &ry, 0))
        return 0;

    if (g_touch_calib.swap_xy)
    {
        uint16_t tmp = rx;
        rx = ry;
        ry = tmp;
    }

    x = ((int32_t)rx - g_touch_calib.raw_x_min) * TOUCH_LCD_WIDTH  / dx;
    y = ((int32_t)ry - g_touch_calib.raw_y_min) * TOUCH_LCD_HEIGHT / dy;

    if (g_touch_calib.invert_x) x = (TOUCH_LCD_WIDTH  - 1) - x;
    if (g_touch_calib.invert_y) y = (TOUCH_LCD_HEIGHT - 1) - y;

    if (x < 0) x = 0;
    if (x >= TOUCH_LCD_WIDTH)  x = TOUCH_LCD_WIDTH  - 1;
    if (y < 0) y = 0;
    if (y >= TOUCH_LCD_HEIGHT) y = TOUCH_LCD_HEIGHT - 1;

    *lcdX = (uint16_t)x;
    *lcdY = (uint16_t)y;
    return 1;
}
/* [免 UART 版] 自動偵測 D0 / D1 與 PC8 / PC9 / PC10 的實體配對 */
void Touch_PinDetect_Test(void)
{
    const uint16_t ctrl_pins[3] = { GPIO_Pin_8, GPIO_Pin_9, GPIO_Pin_10 };

    LCD_RD_HIGH();

    for (uint8_t i = 0; i < 3; i++)
    {
        Touch_SetPinMode(GPIOC, GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10, GPIO_Mode_Out_PP);
        GPIOC->BSRR = GPIO_Pin_8 | GPIO_Pin_9 | GPIO_Pin_10;

        Touch_SetPinMode(GPIOB, GPIO_Pin_0 | GPIO_Pin_1, GPIO_Mode_IPU);

        GPIOC->BRR = ctrl_pins[i];
        Touch_DelayUs(50);

        g_tp_detect_d0[i] = (GPIOB->IDR & GPIO_Pin_0) ? 1 : 0;
        g_tp_detect_d1[i] = (GPIOB->IDR & GPIO_Pin_1) ? 1 : 0;
    }

    LCD_RestorePins_AfterTouch();
}

/* [免 UART 版] 觸控測試：即時更新全域變數供 Watch 1 觀察，移除 printf 避免停住 */
void ILI9341_Touch_Test(void)
{
    uint16_t rawA = 0, rawB = 0, z = 0;
    uint16_t x = 0, y = 0;

    LCD_FillRect(0, 0, 319, 239, 0x0000);         /* 黑底 */
    LCD_FillRect(240, 180, 319, 239, 0x07E0);     /* 右下角綠色清屏按鈕 */

    while (1)
    {
        uint8_t pressed = Touch_ReadRaw(&rawA, &rawB, &z);
        g_tp_z = z; /* 沒按下時也會更新，方便在 Watch 1 確認基準值是否 > 3500 */

        if (pressed)
        {
            g_tp_rawA = rawA;
            g_tp_rawB = rawB;

            if (Touch_GetXY(&x, &y))
            {
                g_tp_x = x;
                g_tp_y = y;

                if (x >= 240 && y >= 180)
                {
                    LCD_FillRect(0, 0, 319, 239, 0x0000);
                    LCD_FillRect(240, 180, 319, 239, 0x07E0);
                    LCD_SafeDelayMs(200);
                }
                else
                {
                    uint16_t x0 = (x >= 2) ? (x - 2) : 0;
                    uint16_t y0 = (y >= 2) ? (y - 2) : 0;
                    uint16_t x1 = (x <= 317) ? (x + 2) : 319;
                    uint16_t y1 = (y <= 237) ? (y + 2) : 239;
                    LCD_FillRect(x0, y0, x1, y1, 0xFFE0);
                }
            }
        }
        LCD_SafeDelayMs(15);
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