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

#if 1 // for debugging
volatile uint8_t g_bar_bytes[8][2] = {0};
/* --- 2. 加在全域區與 OV7670_StreamFrameToILI9341() 讀取段 --- */
volatile uint8_t g_bar5_seq[6] = {0}; // 連續抓取第 5 條的 3 個像素
volatile uint8_t g_bar6_seq[6] = {0}; // 連續抓取第 6 條的 3 個像素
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

    /* 1. 開啟 EXTI2 並以 FreeRTOS Tick 等待 VSYNC (10 分頻下影格約 1 秒，給予 2500ms 上限) */
    g_ov7670_vsync_flag = 0;
    EXTI_ClearITPendingBit(EXTI_Line2);
    EXTI->IMR |= EXTI_Line2;

    TickType_t startTick = xTaskGetTickCount();
    while (g_ov7670_vsync_flag == 0) {
        if ((xTaskGetTickCount() - startTick) >= pdMS_TO_TICKS(2500)) {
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

    /* 3. 逐列讀取並直傳 (HREF 接於 PB10) */
    for (row = 0; row < 240; row++) {
        /* 提前進入臨界區，防止在 HREF 剛升起時被 SysTick 打斷而漏抓第 0 個 Byte */
        taskENTER_CRITICAL();

        /* 10 分頻下第一列前垂直消隱期約 30~40ms，放大至 2000000 確保不提早逾時 */
        uint32_t href_timeout = 2000000;
        while ((GPIOB->IDR & GPIO_Pin_10) == 0) {
            if (--href_timeout == 0) {
                taskEXIT_CRITICAL();
                g_cam_fail_reason = 2;
                g_cam_last_row = row;
                goto stream_abort;
            }
        }

        for (byteIdx = 0; byteIdx < 640; byteIdx++) {
            uint32_t pclk_timeout = 50000;
            while ((GPIOA->IDR & GPIO_Pin_0) == 0) {
                if (--pclk_timeout == 0) {
                    taskEXIT_CRITICAL();
                    g_cam_fail_reason = 3;
                    g_cam_last_row = row;
                    goto stream_abort;
                }
            }

            __NOP(); __NOP(); __NOP(); __NOP(); // 延後至 PCLK 高電位穩定區再讀取 D0~D7

            uint8_t pixelByte = (uint8_t)(GPIOC->IDR & 0x00FF);
#if 1 // for debugging: 同時在全域區宣告 g_bar_bytes[8][2]，於 OV7670_StreamFrameToILI9341() 第 120 列採樣 8 條測試條正中央的原始 Byte 數值：
      // 抓第 5、6 條的連續 6 個 Bytes，同時於讀取前加入 4 個 __NOP() 避開邊緣振鈴
          if (row == 120) {
                uint16_t bar = byteIdx / 80;
                uint16_t pos = byteIdx % 80;

                if (pos == 40 || pos == 41) {
                    g_bar_bytes[byteIdx / 80][pos - 40] = pixelByte;
                }
                
                if (bar == 5 && pos >= 40 && pos < 46) g_bar5_seq[pos - 40] = pixelByte;
                if (bar == 6 && pos >= 40 && pos < 46) g_bar6_seq[pos - 40] = pixelByte;
            }    
#endif
            GPIOB->BSRR = ((uint32_t)(~pixelByte & 0x00FF) << 16) | pixelByte;

            ILI9341_WR_LOW();
            __NOP(); __NOP(); // -O0 下已有足夠低電位脈寬，縮短 NOP 可提升採樣裕度
            ILI9341_WR_HIGH();

            pclk_timeout = 50000;
            while ((GPIOA->IDR & GPIO_Pin_0) != 0) {
                if (--pclk_timeout == 0) {
                    taskEXIT_CRITICAL();
                    g_cam_fail_reason = 3;
                    g_cam_last_row = row;
                    goto stream_abort;
                }
            }
        }

        taskEXIT_CRITICAL();

        /* 等待 HREF 確實歸零，連續讀取兩次過濾杜邦線下降沿振鈴 */
        href_timeout = 2000000;
        while (((GPIOB->IDR & GPIO_Pin_10) != 0) || ((GPIOB->IDR & GPIO_Pin_10) != 0)) {
            if (--href_timeout == 0) break;
        }
    }

    g_cam_fail_reason = 0;
    g_cam_last_row = 240;

stream_abort:
    ILI9341_CS_HIGH();
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/