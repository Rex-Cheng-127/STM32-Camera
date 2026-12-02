/**
 ******************************************************************************
 * @file           : L1_CMOS.c
 * @brief          : CMOS Camera module
 * @author         : Rex Cheng (bloodmooon1993@gmail.com)
 * @copyright      : Copyright (c) 2023
 ******************************************************************************
 */

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
#include "L1_CMOS.h"

/****************************************************************************************************************
 * Private typedef
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private define
 ****************************************************************************************************************/

#define OV7670_SCCB_WRITE_ADDR  0x42
#define OV7670_SCCB_READ_ADDR   0x43

/* 軟體 SCCB 腳位控制：SIOC=PC12, SIOD=PC11 (開漏輸出，外部需接 4.7K 上拉電阻) */
#define SCCB_SCL_H()    (GPIOC->BSRR = GPIO_Pin_12)
#define SCCB_SCL_L()    (GPIOC->BRR  = GPIO_Pin_12)
#define SCCB_SDA_H()    (GPIOC->BSRR = GPIO_Pin_11)
#define SCCB_SDA_L()    (GPIOC->BRR  = GPIO_Pin_11)
#define SCCB_SDA_READ() ((GPIOC->IDR & GPIO_Pin_11) != 0)

/****************************************************************************************************************
 * Private macro
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private variables
 ****************************************************************************************************************/
volatile uint8_t g_ov7670_vsync_flag = 0;

/* ==================== QVGA (320x240) RGB565 降頻設定表 ==================== */
static const uint8_t ov7670_qvga_rgb565_regs[][2] = {
    /* 1. 輸出解析度、RGB565 與降頻時脈設定 */
    {0x12, 0x14}, // COM7:  QVGA (320x240) + RGB 模式
    {0x11, 0x03}, // CLKRC: 輸入 8MHz / (3+1) = 2MHz (降頻避免無 FIFO 漏拍)
    {0x6B, 0x0A}, // DBLV:  Bypass PLL，啟用內部穩壓器
    {0x3E, 0x19}, // COM14: 啟用 DCW/縮放手動 PCLK 分頻 (/2)
    {0x40, 0xD0}, // COM15: 全範圍輸出 [00~FF] + RGB565 格式
    {0x8C, 0x00}, // RGB444: 關閉
    {0x3A, 0x04}, // TSLB:  標準輸出順序
    {0x0C, 0x04}, // COM3:  啟用 DCW 下採樣
    {0x15, 0x20}, // COM10: 水平空白期間 PCLK 不翻轉 (減少雜訊與誤觸發)

    /* 2. 縮放引擎 (VGA -> QVGA 2x 下採樣) */
    {0x70, 0x3A}, // SCALING_XSC
    {0x71, 0x35}, // SCALING_YSC (測試時改 0xB5 可輸出 8 色條測試圖)
    {0x72, 0x11}, // SCALING_DCWCTR: 水平/垂直各 1/2 下採樣
    {0x73, 0xF1}, // SCALING_PCLK_DIV: DSP PCLK /2
    {0xA2, 0x02}, // SCALING_PCLK_DELAY

    /* 3. QVGA 有效視窗裁切 (對應 320x240) */
    {0x17, 0x16}, // HSTART
    {0x18, 0x04}, // HSTOP
    {0x32, 0x80}, // HREF
    {0x19, 0x02}, // VSTRT
    {0x1A, 0x7A}, // VSTOP
    {0x03, 0x0A}, // VREF

    /* 4. 色彩矩陣與自動影像控制 (AEC / AGC / AWB) */
    {0x4F, 0xB3}, {0x50, 0xB3}, {0x51, 0x00},
    {0x52, 0x3D}, {0x53, 0xA7}, {0x54, 0xE4},
    {0x58, 0x9E}, // MTXS
    {0x13, 0xE7}, // COM8: 開啟快速 AGC / AEC / AWB
    {0x1E, 0x01}, // MVFP: 畫面方向 (Bit5=水平鏡像, Bit4=垂直翻轉)
};


/****************************************************************************************************************
 * Private function prototypes
 ****************************************************************************************************************/


/****************************************************************************************************************
 * Private functions
 ****************************************************************************************************************/

 /* OV7670 無內建振盪器，必須先由 PA8（MCO）輸出 8MHz 時脈，SCCB（I2C）介面與內部暫存器才會正常回應。 */
 /* 初始化 PA8 作為 MCO，輸出 8MHz 給 OV7670 XCLK */
void OV7670_MCO_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO, ENABLE);

    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_8;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    /* 若系統使用外部 8MHz 晶振 (PD0/PD1)，建議選 RCC_MCO_HSE 精度較高；
       若系統僅使用內部振盪器，請改為 RCC_MCO_HSI */
    RCC_MCOConfig(RCC_MCO_HSE);
}

/* 此驅動完整對應 HSI 定義：PC12（SIOC）、PC11（SIOD）、PC0~PC7（D0~D7）、PA0（PCLK）、PA1（HREF）、PA2（VSYNC / EXTI2）、PA3（RESET，若硬體直接接 3.3V 亦相容）。暫存器組採用無 FIFO 專用的降頻 QVGA（320×240）RGB565 設定，透過 CLKRC 與 COM14 降低 PCLK 輸出頻率，確保 STM32F103 輪詢採樣不掉資料。*/



/* ==================== 軟體 SCCB 通訊實作 ==================== */
static void SCCB_Start(void)
{
    SCCB_SDA_H();
    SCCB_SCL_H();
    Delay_us(5);
    SCCB_SDA_L();
    Delay_us(5);
    SCCB_SCL_L();
}

static void SCCB_Stop(void)
{
    SCCB_SDA_L();
    Delay_us(5);
    SCCB_SCL_H();
    Delay_us(5);
    SCCB_SDA_H();
    Delay_us(5);
}

static uint8_t SCCB_WriteByte(uint8_t data)
{
    uint8_t ack;
    for (uint8_t i = 0; i < 8; i++) {
        if (data & 0x80) SCCB_SDA_H();
        else             SCCB_SDA_L();
        data <<= 1;
        Delay_us(5);
        SCCB_SCL_H();
        Delay_us(5);
        SCCB_SCL_L();
    }
    SCCB_SDA_H(); // 釋放 SDA 讀取第 9 位 (Don't care / ACK)
    Delay_us(5);
    SCCB_SCL_H();
    Delay_us(5);
    ack = SCCB_SDA_READ();
    SCCB_SCL_L();
    return ack;   // 0 代表成功收到 ACK
}

static uint8_t SCCB_ReadByte(void)
{
    uint8_t data = 0;
    SCCB_SDA_H(); // 開漏模式拉高即釋放匯流排為輸入
    for (uint8_t i = 0; i < 8; i++) {
        data <<= 1;
        SCCB_SCL_H();
        Delay_us(5);
        if (SCCB_SDA_READ()) data |= 0x01;
        SCCB_SCL_L();
        Delay_us(5);
    }
    /* SCCB 單一位元組讀取結束需發送 NACK */
    SCCB_SDA_H();
    Delay_us(5);
    SCCB_SCL_H();
    Delay_us(5);
    SCCB_SCL_L();
    return data;
}

uint8_t OV7670_WriteReg(uint8_t reg, uint8_t val)
{
    uint8_t err = 0;
    SCCB_Start();
    if (SCCB_WriteByte(OV7670_SCCB_WRITE_ADDR)) err = 1;
    if (SCCB_WriteByte(reg))                    err = 1;
    if (SCCB_WriteByte(val))                    err = 1;
    SCCB_Stop();
    return err;
}

uint8_t OV7670_ReadReg(uint8_t reg)
{
    uint8_t val;
    /* Phase 1: 寫入目標暫存器位址 (SCCB 讀取需先 Stop 再重新 Start) */
    SCCB_Start();
    SCCB_WriteByte(OV7670_SCCB_WRITE_ADDR);
    SCCB_WriteByte(reg);
    SCCB_Stop();
    Delay_us(10);

    /* Phase 2: 讀取暫存器數值 */
    SCCB_Start();
    SCCB_WriteByte(OV7670_SCCB_READ_ADDR);
    val = SCCB_ReadByte();
    SCCB_Stop();
    return val;
}

/* ==================== OV7670 初始化函式 ==================== */
/* 回傳值: 0=成功, 1=找不到鏡頭(PID/VER錯誤), 2=暫存器寫入失敗 */
uint8_t OV7670_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    EXTI_InitTypeDef EXTI_InitStructure;
    NVIC_InitTypeDef NVIC_InitStructure;

    /* 0. 確保 PA8 MCO 8MHz 已開啟，等待時脈穩定 */
    OV7670_MCO_Init();
    Delay_ms(10);

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOC |
                           RCC_APB2Periph_AFIO, ENABLE);

    /* 1. PA0(PCLK), PA1(HREF), PA2(VSYNC): 浮空輸入 */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_2;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    /* 2. PA3(RESET): 推挽輸出執行硬體重置 (若硬體直接接 3.3V 亦不影響) */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_3;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &GPIO_InitStructure);
    GPIO_ResetBits(GPIOA, GPIO_Pin_3);
    Delay_ms(10);
    GPIO_SetBits(GPIOA, GPIO_Pin_3);
    Delay_ms(20);

    /* 3. PC0~PC7 (D0~D7): 8-bit 並列影像輸入，對應 GPIOC->IDR[7:0] */
    GPIO_InitStructure.GPIO_Pin   = 0x00FF;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    /* 4. PC11(SIOD), PC12(SIOC): 開漏輸出 (需外接 4.7K 上拉至 3.3V) */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_11 | GPIO_Pin_12;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOC, &GPIO_InitStructure);
    SCCB_SCL_H();
    SCCB_SDA_H();

    /* 5. 檢查 Product ID: PID(0x0A)=0x76, VER(0x0B)=0x73 */
    if (OV7670_ReadReg(0x0A) != 0x76 || OV7670_ReadReg(0x0B) != 0x73) {
        return 1;
    }

    /* 6. 軟體重置所有暫存器 (COM7 Bit7 = 1) */
    OV7670_WriteReg(0x12, 0x80);
    Delay_ms(50);

    /* 7. 寫入降頻 QVGA RGB565 暫存器設定表 */
    uint32_t regCount = sizeof(ov7670_qvga_rgb565_regs) / 2;
    for (uint32_t i = 0; i < regCount; i++) {
        if (OV7670_WriteReg(ov7670_qvga_rgb565_regs[i][0],
                            ov7670_qvga_rgb565_regs[i][1]) != 0) {
            return 2;
        }
    }

    /* 8. 設定 PA2 (VSYNC) 掛載 EXTI2 下降沿外部中斷 (偵測新影格開始) */
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOA, GPIO_PinSource2);

    EXTI_InitStructure.EXTI_Line    = EXTI_Line2;
    EXTI_InitStructure.EXTI_Mode    = EXTI_Mode_Interrupt;
    EXTI_InitStructure.EXTI_Trigger = EXTI_Trigger_Falling;
    EXTI_InitStructure.EXTI_LineCmd = ENABLE;
    EXTI_Init(&EXTI_InitStructure);

    NVIC_InitStructure.NVIC_IRQChannel                   = EXTI2_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 6; // 相容 FreeRTOS (須 >= 5)
    NVIC_InitStructure.NVIC_IRQChannelSubPriority        = 0;
    NVIC_InitStructure.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    return 0;
}

/* ==================== PA2 (VSYNC) 外部中斷服務函式 ==================== */
void EXTI2_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line2) != RESET) {
        EXTI_ClearITPendingBit(EXTI_Line2);
        g_ov7670_vsync_flag = 1;
    }
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/