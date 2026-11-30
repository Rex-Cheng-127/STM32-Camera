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

/* Note:
透過 PC12(SCL) / PC11(SDA) 寫入暫存器（設備寫位址 0x42、讀位址 0x43），讀取 0x0A(0x76)與 0x0B(0x73)確認鏡頭連線，並設定 QVGA RGB565 與降速分頻。
*/

// SCCB 軟體 I2C (PC12=SCL, PC11=SDA)
#define SCCB_SCL_H() GPIOC->BSRR = GPIO_Pin_12
#define SCCB_SCL_L() GPIOC->BRR = GPIO_Pin_12
#define SCCB_SDA_H() GPIOC->BSRR = GPIO_Pin_11
#define SCCB_SDA_L() GPIOC->BRR = GPIO_Pin_11
#define SCCB_SDA_IN() (GPIOC->IDR & GPIO_Pin_11)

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

static void SCCB_Delay(void)
{
    for (volatile int i = 0; i < 60; i++)
        ;
}

static void SCCB_Start(void)
{
    SCCB_SDA_H();
    SCCB_SCL_H();
    SCCB_Delay();
    SCCB_SDA_L();
    SCCB_Delay();
    SCCB_SCL_L();
    SCCB_Delay();
}

static void SCCB_Stop(void)
{
    SCCB_SDA_L();
    SCCB_Delay();
    SCCB_SCL_H();
    SCCB_Delay();
    SCCB_SDA_H();
    SCCB_Delay();
}

static uint8_t SCCB_WriteByte(uint8_t dat)
{
    for (uint8_t i = 0; i < 8; i++)
    {
        if (dat & 0x80)
            SCCB_SDA_H();
        else
            SCCB_SDA_L();
        dat <<= 1;
        SCCB_Delay();
        SCCB_SCL_H();
        SCCB_Delay();
        SCCB_SCL_L();
    }
    SCCB_SDA_H();
    SCCB_Delay();
    SCCB_SCL_H();
    SCCB_Delay();
    uint8_t ack = SCCB_SDA_IN() ? 1 : 0;
    SCCB_SCL_L();
    return ack;
}

static uint8_t SCCB_ReadByte(void)
{
    uint8_t dat = 0;
    SCCB_SDA_H();
    for (uint8_t i = 0; i < 8; i++)
    {
        dat <<= 1;
        SCCB_Delay();
        SCCB_SCL_H();
        if (SCCB_SDA_IN())
            dat |= 1;
        SCCB_Delay();
        SCCB_SCL_L();
    }
    SCCB_SDA_H();
    SCCB_Delay();
    SCCB_SCL_H();
    SCCB_Delay();
    SCCB_SCL_L();
    return dat;
}

uint8_t OV7670_WriteReg(uint8_t reg, uint8_t val)
{
    SCCB_Start();
    if (SCCB_WriteByte(0x42))
    {
        SCCB_Stop();
        return 1;
    }
    SCCB_WriteByte(reg);
    SCCB_WriteByte(val);
    SCCB_Stop();
    return 0;
}

uint8_t OV7670_ReadReg(uint8_t reg)
{
    SCCB_Start();
    SCCB_WriteByte(0x42);
    SCCB_WriteByte(reg);
    SCCB_Stop();
    SCCB_Start();
    SCCB_WriteByte(0x43);
    uint8_t val = SCCB_ReadByte();
    SCCB_Stop();
    return val;
}

uint8_t OV7670_NoFIFO_Init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB | RCC_APB2Periph_GPIOC, ENABLE);
    GPIO_InitTypeDef GPIO_InitStructure;

    // PC0~PC7 -> D0~D7
    GPIO_InitStructure.GPIO_Pin = 0x00FF;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    // PA0 (PCLK), PA1 (HREF)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_0 | GPIO_Pin_1;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPD;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    // PB12 (VSYNC - 避開 S3 PD2)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_12;
    GPIO_Init(GPIOB, &GPIO_InitStructure);

    // PA2 (RESET=1), PA3 (PWDN=0)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_2 | GPIO_Pin_3;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &GPIO_InitStructure);
    GPIOA->BSRR = GPIO_Pin_2;
    GPIOA->BRR = GPIO_Pin_3;

    // PC11 (SDA), PC12 (SCL) -> 開漏輸出 (板載已有 10K 上拉電阻)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_11 | GPIO_Pin_12;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_OD;
    GPIO_Init(GPIOC, &GPIO_InitStructure);
    SCCB_SDA_H();
    SCCB_SCL_H();

    Delay_ms(20);
    uint8_t pid = OV7670_ReadReg(0x0A); // 應為 0x76
    uint8_t ver = OV7670_ReadReg(0x0B); // 應為 0x73
    printf("OV7670 ID: 0x%02X%02X\r\n", pid, ver);
    if (pid != 0x76)
        return 1;

    OV7670_WriteReg(0x12, 0x80); // SCCB Reset
    Delay_ms(50);
    OV7670_WriteReg(0x12, 0x14); // COM7: QVGA + RGB
    OV7670_WriteReg(0x40, 0xD0); // COM15: Full range + RGB565
    OV7670_WriteReg(0x11, 0x04); // CLKRC: 降速 5 分頻，確保 PCLK 穩定採樣
    OV7670_WriteReg(0x3E, 0x1A); // COM14: 手動 PCLK 分頻 (/4)
    OV7670_WriteReg(0x73, 0x02); // SCALING_PCLK_DIV (/4)
    return 0;
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/