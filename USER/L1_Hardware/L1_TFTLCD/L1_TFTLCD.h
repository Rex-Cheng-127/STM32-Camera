/**
 ******************************************************************************
 * @file           : L1_TFTLCD.h
 * @brief          :
 * @author         : Rex Cheng (bloodmooon1993@gmail.com)
 * @copyright      : Copyright (c) 2023
 ******************************************************************************
 */

/****************************************************************************************************************
 * Define to prevent recursive inclusion
 ****************************************************************************************************************/
#ifndef L1_TFTLCD_H
#define L1_TFTLCD_H

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
#include "types.h"
#include "stm32f10x.h"
#include "L1_Delay.h"

/****************************************************************************************************************
 * Exported types
 ****************************************************************************************************************/
typedef struct
{
    int16_t raw_x_min;
    int16_t raw_x_max;
    int16_t raw_y_min;
    int16_t raw_y_max;
    uint8_t swap_xy;   /* 1: 交換 X/Y 軸 (0x36=0x28 橫屏常見) */
    uint8_t invert_x;  /* 1: 左右反轉 */
    uint8_t invert_y;  /* 1: 上下反轉 */
} Touch_Calib_t;

/****************************************************************************************************************
 * Exported constants
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Exported macro
 ****************************************************************************************************************/

// Note: 控制腳位對應紫電A TFT 接孔 (CS=PC8, RS=PC9, WR=PC10, RD=PA15, DB0~7=PB0~7)，0x3A 設定為 0x55 (16-bit RGB565)，0x36 設定掃描方向與 BGR 順序。

#define LCD_RST_LOW()   (GPIOB->BRR  = GPIO_Pin_8)
#define LCD_RST_HIGH()  (GPIOB->BSRR = GPIO_Pin_8)

#define LCD_CS_LOW() (GPIOC->BRR = GPIO_Pin_8)
#define LCD_CS_HIGH()(GPIOC->BSRR = GPIO_Pin_8)

#define LCD_RS_LOW() (GPIOC->BRR = GPIO_Pin_9)
#define LCD_RS_HIGH() (GPIOC->BSRR = GPIO_Pin_9)

#define LCD_WR_LOW() (GPIOC->BRR = GPIO_Pin_10)
#define LCD_WR_HIGH() (GPIOC->BSRR = GPIO_Pin_10)

#define LCD_RD_LOW() (GPIOA->BRR = GPIO_Pin_15)
#define LCD_RD_HIGH() (GPIOA->BSRR = GPIO_Pin_15)

/* 預設常見紅板配對：D0(PB0) 配 CS(PC8)、D1(PB1) 配 RS(PC9)
 * 若 Step 1 偵測結果為 RS/WR 或對調，改成對應的 GPIO_Pin_8 / GPIO_Pin_9 / GPIO_Pin_10 即可 */
#define TP_D0_CTRL_PIN      GPIO_Pin_9   /* 與 LCD_D0 (PB0) 成對的控制腳 (GPIOC) */
#define TP_D1_CTRL_PIN      GPIO_Pin_8   /* 與 LCD_D1 (PB1) 成對的控制腳 (GPIOC) */

#define TOUCH_LCD_WIDTH     320
#define TOUCH_LCD_HEIGHT    240

/****************************************************************************************************************
 * Exported Variables
 ****************************************************************************************************************/
extern Touch_Calib_t g_touch_calib;

/****************************************************************************************************************
 * Exported functions
 ****************************************************************************************************************/
static __inline void LCD_WriteBus(uint8_t data);
void LCD_WriteCmd(uint8_t cmd);
void LCD_WriteData8(uint8_t data);
void LCD_WriteData16(uint16_t color);
void LCD_SetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
void LCD_FillRect(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color);
void ILI9341_8Bit_Init(void);
void ILI9341_Display_Test(void);
static void LCD_SafeDelayMs(uint32_t ms);
void    Touch_ADC1_Init(void);
void    Touch_PinDetect_Test(void);
uint8_t Touch_ReadRaw(uint16_t *rawA, uint16_t *rawB, uint16_t *zAdc);
uint8_t Touch_GetXY(uint16_t *lcdX, uint16_t *lcdY);
void    ILI9341_Touch_Test(void);

#if 1 //for debug

/* 切換 PB0~PB7 為上拉輸入（若實體斷路會穩定讀到 0xFF，方便判斷） */
static void LCD_DataBus_Input(void);
/* 切回 PB0~PB7 為推挽輸出 */
static void LCD_DataBus_Output(void);
/* 透過 RD 脈衝讀取 1 Byte（在 RD 低電位期間取樣） */
static uint8_t LCD_ReadBus8(void);
/* 讀取 MIPI 架構暫存器（如 0xD3 讀 ID4、0x09 讀顯示狀態） */
void LCD_ReadCmdBytes(uint8_t cmd, uint8_t *buf, uint8_t len);
/* 讀取舊款 16-bit 暫存器架構 ID（如 ILI9325 / ILI9328 / R61505 的 Reg 0x00） */
uint16_t LCD_ReadID_Reg00(void);

#endif 

#endif /* L1_TFTLCD_H */
       /****************************************************************************************************************
        * End of file
        ****************************************************************************************************************/