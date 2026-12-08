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

/* ==================== QVGA (320x240) RGB565 降頻設定表 (已清理衝突值) ==================== */
static const uint8_t ov7670_qvga_rgb565_regs[][2] = {
    /* 1. 輸出解析度、RGB565 與降頻時脈設定 */
    {0x12, 0x04}, // COM7: VGA RGB 基底，搭配 DCW /2 輸出 320x240
//    {0x11, 0x00}, // CLKRC: 1 分頻 (10 FPS)
    {0x11, 0x01}, // CLKRC: 2 分頻 (5 FPS)
//    {0x11, 0x03}, // CLKRC: 4 分頻 (2.5 FPS)
//    {0x11, 0x0B}, // CLKRC: 12 分頻 (-O0 穩定採樣基準; 實景穩定後可試調 0x09 或 0x07)
    {0x6B, 0x0A}, // DBLV: Bypass PLL，啟用內部穩壓器
    {0x3E, 0x19}, // COM14: 啟用 DCW/縮放手動 PCLK 分頻 (/2)
    {0x40, 0xD0}, // COM15: 全範圍輸出 [00~FF] + RGB565 格式
    {0x8C, 0x00}, // RGB444: 關閉
    {0x3A, 0x04}, // TSLB: 標準輸出順序
    {0x0C, 0x04}, // COM3: 啟用 DCW 下採樣 (不可設 0x44)
    {0x15, 0x20}, // COM10: HBLANK 期間 PCLK 不翻轉，上升沿保持資料穩定
    {0x09, 0x03}, // COM2: 4x IO 驅動電流
    {0x3D, 0x88}, // COM13: 啟用 Gamma，Bit0=0

    /* 2. 縮放引擎 (VGA -> QVGA 2x 下採樣，關閉所有測試條) */
    {0x42, 0x00}, // COM17: 關閉 DSP 測試條
    {0x70, 0x3A}, // SCALING_XSC: Bit7=0
    {0x71, 0x35}, // SCALING_YSC: Bit7=0 (關閉 8 色測試條，改輸出即時畫面)
    {0x72, 0x11}, // SCALING_DCWCTR: 水平/垂直各 1/2 下採樣
    {0x73, 0xF1}, // SCALING_PCLK_DIV: DSP PCLK /2
    {0xA2, 0x00}, // SCALING_PCLK_DELAY: 歸零延遲偏移

    /* 3. QVGA 有效視窗裁切 (對應 320x240) */
    {0x17, 0x16}, // HSTART
    {0x18, 0x04}, // HSTOP
    {0x32, 0x80}, // HREF
    {0x19, 0x02}, // VSTRT
    {0x1A, 0x7A}, // VSTOP
    {0x03, 0x0A}, // VREF

    /* 4. 已校正之 U/V 對調色彩矩陣 (BT.601 比例) */
    {0x4F, 0x22}, // MTX1: U_R (-34)
    {0x50, 0x5E}, // MTX2: U_G (-94)
    {0x51, 0x80}, // MTX3: U_B (+128)
    {0x52, 0x80}, // MTX4: V_R (+128)
    {0x53, 0x6B}, // MTX5: V_G (-107)
    {0x54, 0x15}, // MTX6: V_B (-21)
    {0x58, 0xB3}, // MTXS: Bit7=1(自動對比中心) + Bit[5:0]=110011 [-, -, +, +, -, -]

    /* 5. 類比黑電位與色彩補償 */
    {0xB0, 0x84}, {0xB1, 0x0C}, {0xB2, 0x0E}, {0xB3, 0x82}, {0xB8, 0x0A},

    /* 替換 ov7670_qvga_rgb565_regs 第 6 區段的自動曝光與增益設定 */
    {0x41, 0x08}, // COM16: 啟用 AWB 增益[cite: 4]
    {0x13, 0xC7}, // COM8: 快速 AEC/AGC、無限步階、關閉 Banding Filter、開 AGC/AWB/AEC[cite: 4]
    {0x3B, 0x02}, // COM11: 關閉夜視模式，允許強光下採用短曝光[cite: 4]
    {0x14, 0x0A}, // COM9: 將 AGC 增益上限壓低至 2x (Bit[6:4]=000)，避免過曝[cite: 4]
    {0x24, 0x28}, // AEW: 大幅調降穩定曝光上限目標 (預設 0x75)[cite: 4]
    {0x25, 0x18}, // AEB: 大幅調降穩定曝光下限目標 (預設 0x63)[cite: 4]
    {0x26, 0x41}, // VPT: 同步下修快速曝光區間 (預設 0xD4)，否則 AEC 不會往下追暗[cite: 4]
    {0x55, 0x00}, // BRIGHT: 亮度偏移歸零[cite: 4]
    {0x56, 0x40}, // CONTRAS: 對比度維持預設 1x[cite: 4]
    {0x20, 0x04}, // ADCCTR0: 維持 1x ADC 量程[cite: 4]
    {0x1E, 0x01}, // MVFP: 畫面方向
};

/****************************************************************************************************************
 * Private function prototypes
 ****************************************************************************************************************/

 static void SCCB_Delay(void);
 static void SCCB_Start(void);
 static void SCCB_Stop(void);
 static uint8_t SCCB_WriteByte(uint8_t data);
 static uint8_t SCCB_ReadByte(void);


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
static void SCCB_Delay(void)
{
    /* 64/72MHz 下約 10~15 us，讓開漏輸出與 10k/4.7k 上拉電阻有充足上升時間 */
    for (volatile uint32_t i = 0; i < 150; i++);
}

static void SCCB_Start(void)
{
    SCCB_SDA_H(); SCCB_SCL_H(); SCCB_Delay();
    SCCB_SDA_L(); SCCB_Delay();
    SCCB_SCL_L(); SCCB_Delay();
}

static void SCCB_Stop(void)
{
    SCCB_SDA_L(); SCCB_Delay();
    SCCB_SCL_H(); SCCB_Delay();
    SCCB_SDA_H(); SCCB_Delay();
}

static uint8_t SCCB_WriteByte(uint8_t data)
{
    uint8_t ack;
    for (uint8_t i = 0; i < 8; i++) {
        if (data & 0x80) SCCB_SDA_H();
        else             SCCB_SDA_L();
        data <<= 1;
        SCCB_Delay();
        SCCB_SCL_H(); SCCB_Delay();
        SCCB_SCL_L(); SCCB_Delay(); // 補齊每個 bit 結束後的低電位期
    }
    SCCB_SDA_H(); SCCB_Delay();
    SCCB_SCL_H(); SCCB_Delay();
    ack = SCCB_SDA_READ();
    SCCB_SCL_L(); SCCB_Delay();     // 關鍵：第 9 拍結束後等待 SCL 低電位穩定
    return ack;
}

static uint8_t SCCB_ReadByte(void)
{
    uint8_t data = 0;
    SCCB_SDA_H();
    SCCB_Delay(); // 關鍵：先等 OV7670 將最高位元 (Bit 7) 放上 SDA，再拉高 SCL
    for (uint8_t i = 0; i < 8; i++) {
        data <<= 1;
        SCCB_SCL_H(); SCCB_Delay();
        if (SCCB_SDA_READ()) data |= 0x01;
        SCCB_SCL_L(); SCCB_Delay();
    }
    /* NACK */
    SCCB_SDA_H(); SCCB_Delay();
    SCCB_SCL_H(); SCCB_Delay();
    SCCB_SCL_L(); SCCB_Delay();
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

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                       RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO, ENABLE);

    /* 1. PA0(PCLK), PA2(VSYNC): 浮空輸入 */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_0 | GPIO_Pin_2;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    /* 新增 PB10 (HREF) 浮空輸入，不影響 PB0~PB8 的 LCD 輸出設定 */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_10;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOB, &GPIO_InitStructure);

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

#if 0 // 純淨 8 色條驗證：恢復 GGAIN=0x80 並測試 U/V 對調修正
    /* 7-1. 針對 Keil -O0 覆寫時脈分頻與 I/O 驅動（保留暫存器表內 0x3E=0x19, 0x73=0xF1 的 /2 比例） */
    // OV7670_WriteReg(0x11, 0x0B); // CLKRC: 12 分頻 (8MHz/10=666.67kHz -> PCLK=333kHz, 每 Byte 3us)
    // OV7670_WriteReg(0x15, 0x20); // COM10: 水平空白期間 PCLK 不翻轉，防止讀入無效空白區
    // OV7670_WriteReg(0x09, 0x03); // COM2: 4x 驅動電流，改善 PB10/PA0 與 D0~D7 杜邦線波形




    OV7670_WriteReg(0x42, 0x00); // 關閉 DSP Color Bar
    OV7670_WriteReg(0x70, 0x3A);
    OV7670_WriteReg(0x71, 0xB5); // 開啟 8 色測試條

    /* 鎖定三色增益為 1x 中性基準 (參考驅動基準常用 0x40) */
    OV7670_WriteReg(0x13, 0x00); // 關閉 AGC/AWB/AEC
    OV7670_WriteReg(0x01, 0x40); // BLUE Gain (1x)
    OV7670_WriteReg(0x02, 0x40); // RED Gain (1x)
    OV7670_WriteReg(0x6A, 0x40); // GGAIN (1x，避免 0x80 使綠通道壓過紅通道)

    OV7670_WriteReg(0x3D, 0x88); // COM13: 維持 0x88

    /* 對調後且符合 BT.601 比例的色彩矩陣 (白平衡點總和為 0，黃色保留正 V 值) */
    OV7670_WriteReg(0x4F, 0x22); // U_R (-0.133)
    OV7670_WriteReg(0x50, 0x5E); // U_G (-0.367)
    OV7670_WriteReg(0x51, 0x80); // U_B (+0.500)
    OV7670_WriteReg(0x52, 0x80); // V_R (+0.500)
    OV7670_WriteReg(0x53, 0x6B); // V_G (-0.419)
    OV7670_WriteReg(0x54, 0x15); // V_B (-0.081)
    OV7670_WriteReg(0x58, 0xB3); // MTXS: 符號為 [-, -, +, +, -, -]

    /* 回讀確認 (數值應與上方寫入完全一致) */
    volatile uint8_t chk6A = OV7670_ReadReg(0x6A); // 應為 0x80
    volatile uint8_t chk3D = OV7670_ReadReg(0x3D); // 應為 0x89 (測試組 B 時為 0x88)
    volatile uint8_t chk70 = OV7670_ReadReg(0x70); // 應為 0x3A
    volatile uint8_t chk71 = OV7670_ReadReg(0x71); // 應為 0xB5
#endif


    /* 8. 設定 PA2 (VSYNC) 掛載 EXTI2 下降沿外部中斷 (偵測新影格開始) */
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOA, GPIO_PinSource2);

    /* OV7670_Init() 內的 EXTI2 設定：先 ENABLE 才能寫入 FTSR 下降沿設定 */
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

    /* 寫完觸發邊緣後，立即暫時遮蔽並清除旗標，等任務準備好才開啟 */
    EXTI->IMR &= ~EXTI_Line2;
    EXTI_ClearITPendingBit(EXTI_Line2);

    /* 在 OV7670_Init()初始化一次LUT： */
    for (uint16_t i = 0; i < 256; i++) {
        g_bsrr_lut[i] = ((uint32_t)(~i & 0x00FF) << 16) | i;
    }

    return 0;
}

/* ==================== PA2 (VSYNC) 外部中斷服務函式 ==================== */
void EXTI2_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line2) != RESET) {
        EXTI_ClearITPendingBit(EXTI_Line2);
        EXTI->IMR &= ~EXTI_Line2; // 單次觸發後關閉遮罩，杜絕重複重進與線材抖動
        g_ov7670_vsync_flag = 1;
    }
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/