/**
 ******************************************************************************
 * @file           : L2_CameraStream.c
 * @brief          : Process Camera Stream
 * @author         : Rex Cheng (bloodmooon1993@gmail.com)
 * @copyright      : Copyright (c) 2023
 ******************************************************************************
 */

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
#include "L2_CameraStream.h"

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

/* 診斷用全域旗標：Free Run 後按 Stop 可直接在 Watch 查看停在哪一關 */
volatile uint8_t  g_cam_fail_reason = 0; // 0=成功240列, 1=VSYNC逾時, 2=HREF逾時, 3=PCLK逾時
volatile uint16_t g_cam_last_row    = 0;
volatile uint16_t g_cam_short_rows  = 0; // 該張影格觸發單列補齊的列數 (理想值為 0)

#if 1 // for debugging
volatile uint8_t g_bar_bytes[8][2] = {0};
/* --- 2. 加在全域區與 OV7670_StreamFrameToILI9341() 讀取段 --- */
volatile uint8_t g_bar5_seq[6] = {0}; // 連續抓取第 5 條的 3 個像素
volatile uint8_t g_bar6_seq[6] = {0}; // 連續抓取第 6 條的 3 個像素
 /* 擷取一張 QVGA (320x240) 影格並即時直傳至 ILI9341 (Keil -O0 專用穩定版) */
/* 全域診斷變數與 BSRR 查表 (請移除原本重複的 g_bsrr_lut 宣告) */
static uint32_t g_bsrr_lut[256];
static uint8_t  g_bsrr_lut_ready = 0;

#endif 

/****************************************************************************************************************
 * Private function prototypes
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private functions
 ****************************************************************************************************************/



/* 擷取一張 QVGA (320x240) 影格並即時直傳至 ILI9341 (Keil -O0 專用穩定版) */
void OV7670_StreamFrameToILI9341(void)
{
    uint16_t row = 0;
    uint16_t byteIdx = 0;

    /* 0. 自動初始化 BSRR 查表，徹底避免漏初始化導致螢幕全黑 */
    if (g_bsrr_lut_ready == 0) {
        for (uint16_t i = 0; i < 256; i++) {
            g_bsrr_lut[i] = ((uint32_t)(~i & 0x00FF) << 16) | i;
        }
        g_bsrr_lut_ready = 1;
    }

    /* 1. 等待 EXTI2 捕獲 VSYNC，逾時放寬至 5000ms 避免 12 分頻誤觸 FAIL 1 */
    g_ov7670_vsync_flag = 0;
    EXTI_ClearITPendingBit(EXTI_Line2);
    EXTI->IMR |= EXTI_Line2;

    TickType_t startTick = xTaskGetTickCount();
    while (g_ov7670_vsync_flag == 0) {
        if ((xTaskGetTickCount() - startTick) >= pdMS_TO_TICKS(5000)) {
            EXTI->IMR &= ~EXTI_Line2;
            g_cam_fail_reason = 1;
            g_cam_last_row = 0;
            return;
        }
    }

    /* 2. 設定 ILI9341 視窗 (320x240) 並強制切回 GRAM 資料寫入模式 */
    LCD_SetWindow(0, 0, 319, 239);
    ILI9341_RS_HIGH(); // D/CX = 1 (資料模式)
    ILI9341_CS_LOW();  // CS = 0 (選中晶片)

    g_cam_short_rows = 0;

    /* 3. 鎖定整張影格採樣，杜絕列間被 SysTick 或其他 Task 打斷而漏拍 */
    taskENTER_CRITICAL();

    for (row = 0; row < 240; row++) {
        /* 放大等待上限至 4000000，涵蓋降頻後的垂直消隱期 */
        uint32_t href_timeout = 4000000;
        while ((GPIOB->IDR & GPIO_Pin_10) == 0) {
            if (--href_timeout == 0) {
                taskEXIT_CRITICAL();
                g_cam_fail_reason = 2;
                g_cam_last_row = row;
                goto stream_abort;
            }
        }

        for (byteIdx = 0; byteIdx < 640; byteIdx++) {
            /* 600 次約 120~150us：遠大於 PCLK 半週期 (1.5us)，且小於 HBLANK (430us) */
            uint32_t pclk_timeout = 600;
            while ((GPIOA->IDR & GPIO_Pin_0) == 0) {
                if (--pclk_timeout == 0) {
                    /* 若 HREF 已拉低，代表本列已進空白期：補齊剩餘 Byte 並直接進下一列 */
                    if ((GPIOB->IDR & GPIO_Pin_10) == 0) {
                        while (byteIdx < 640) {
                            ILI9341_WR_LOW();
                            __NOP(); __NOP();
                            ILI9341_WR_HIGH();
                            byteIdx++;
                        }
                        g_cam_short_rows++;
                        goto next_row;
                    }
                    taskEXIT_CRITICAL();
                    g_cam_fail_reason = 3;
                    g_cam_last_row = row;
                    goto stream_abort;
                }
            }

            uint8_t pixelByte = (uint8_t)(GPIOC->IDR & 0x00FF);
            GPIOB->BSRR = g_bsrr_lut[pixelByte];

            ILI9341_WR_LOW();
            __NOP(); __NOP();
            ILI9341_WR_HIGH();

            pclk_timeout = 600;
            while ((GPIOA->IDR & GPIO_Pin_0) != 0) {
                if (--pclk_timeout == 0) {
                    if ((GPIOB->IDR & GPIO_Pin_10) == 0) {
                        byteIdx++;
                        while (byteIdx < 640) {
                            ILI9341_WR_LOW();
                            __NOP(); __NOP();
                            ILI9341_WR_HIGH();
                            byteIdx++;
                        }
                        g_cam_short_rows++;
                        goto next_row;
                    }
                    taskEXIT_CRITICAL();
                    g_cam_fail_reason = 3;
                    g_cam_last_row = row;
                    goto stream_abort;
                }
            }
        }

    next_row:
        /* 等待 HREF 確實歸零，連續讀取兩次過濾下降沿振鈴 */
        href_timeout = 500000;
        while (((GPIOB->IDR & GPIO_Pin_10) != 0) || ((GPIOB->IDR & GPIO_Pin_10) != 0)) {
            if (--href_timeout == 0) break;
        }
    }

    taskEXIT_CRITICAL();

    g_cam_fail_reason = 0;
    g_cam_last_row = 240;

stream_abort:
    ILI9341_CS_HIGH();
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/