/**
 ******************************************************************************
 * @file           : main.c
 * @brief          : Main program body
 * @author
 * @copyright
 ******************************************************************************
 */

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
/* Standard includes. */
#include <stdio.h>

/* Scheduler includes. */
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "queue.h"

/* Library includes. */
#include "stm32f10x_it.h"
#include "stm32f10x.h"

/* User includes */
#include "L1_LED.h"
#include "L1_Bottom.h"
#include "L1_USART.h"
#include "L1_Delay.h"
#include "L1_Timer.h"
#include "L1_Flash.h"
#include "L1_EEPROM.h"
#include "L1_CMOS.h"
#include "L1_TFTLCD.h"
#include "L1_SD.h"
#include "L2_PushBottom.h"

/****************************************************************************************************************
 * Private typedef
 ****************************************************************************************************************/

typedef enum
{
  SD_CMD_SAVE_LOG = 1,
  SD_CMD_SNAPSHOT = 2
} SD_Cmd_t;

/****************************************************************************************************************
 * Private define
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private macro
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private variables
 ****************************************************************************************************************/

/*Note: 為 STM32F103RCT6 僅有 48 KB SRAM，無法一次快取整張 320×240×2 = 153.6 KB 的影像，因此採用 「Line Buffer（單列 640 Bytes）+ 二值訊號量（Binary Semaphore）」 協調三個 Task： 1. vButtonTask：每 20 ms 掃描 S3(PD2)，消抖確認按下後釋放 xCaptureSem。 2. vCameraStreamTask：持續將 OV7670 畫面即時串流打入 ILI9341；當收到 xCaptureSem 時，切換為抓圖模式，逐列採樣寫入 lineBuf 並交由 FatFs 寫入 SD 卡（檔名 IMG_001.raw 或含 BMP 標頭的.bmp），完成後通知恢復預覽。 SemaphoreHandle_t xCaptureSem = NULL;
FATFS fs;*/

static uint8_t lineBuf[320 * 2]; // 640 Bytes 單列緩衝

/****************************************************************************************************************
 * Private function prototypes
 ****************************************************************************************************************/
static void OV7670_ReadLine(uint8_t *buf);
void vButtonTask(void *pvParameters);
static void Save_Frame_To_SD(uint16_t imgIndex);
void vCameraStreamTask(void *pvParameters);

/****************************************************************************************************************
 * Private functions
 ****************************************************************************************************************/

/* Note:
由於寫入 SD 卡 1 筆 640 Bytes 的時間遠慢於無 FIFO 鏡頭的即時 PCLK 速率，Save_Frame_To_SD() 若直接逐列寫檔可能會導致部分列錯位（取決於 SD 卡寫入延遲）；
若實測存檔畫面有撕裂，可將 OV7670 CLKRC (0x11) 調高（例如 0x0F）大幅放慢像素輸出，或改存為 QQVGA (160×120) 並利用 38.4 KB SRAM 分段緩衝一次寫入。 */

/**
 * @brief  The application entry point.
 * @retval int
 */

int main(void)
{
  // 1. 基礎時脈與串口 Init
  SystemClock_HSE_72MHz_Init();
  USART1_Debug_Init(115200);
  printf("\r\n=== STM32F103RCT6 HSI 64MHz Camera Boot ===\r\n");

  // 2. 各週邊模組 Init
  Button_S3_Init();
  ILI9341_8Bit_Init();
  
  
#if 0 //TFT Debug Test
/*
跑至 __NOP() 斷點後觀察 Watch 視窗中的 d3_hex、id_d3[0..3]、status_09[0..4] 與 id_00。
若 d3_hex 停在 0xAAAAAAAA 或 0x00000000，
代表 LCD_ReadCmdBytes() 內部沒有呼叫 LCD_DataBus_Input() 或迴圈條件寫錯，
請檢查並修正後再往下測。

*/

  volatile uint8_t  id_d3[4]     = {0xAA, 0xAA, 0xAA, 0xAA};
  volatile uint8_t  status_09[5] = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA};
  volatile uint16_t id_00        = 0xAAAA;
  volatile uint32_t d3_hex       = 0; // 直接在 Watch 看單一 32-bit 變數，免展開陣列
  /*如果以上數值都維持原本的數值(0xAA), 代表Read Command沒通 */

  LCD_ReadCmdBytes(0xD3, (uint8_t *)id_d3, 4); // Read chip name
  LCD_ReadCmdBytes(0x09, (uint8_t *)status_09, 5); //Read init status
  id_00  = LCD_ReadID_Reg00();
  d3_hex = ((uint32_t)id_d3[0] << 24) | ((uint32_t)id_d3[1] << 16) |
          ((uint32_t)id_d3[2] << 8)  | id_d3[3];

/*
 Note: test result and explaination
 d3_hex = {0x00, 0x00, 0x93, 0x41}： 
扣除第 1 碼 Dummy Byte，後三碼正是 00 93 41，確認為正品 ILI9341 且 8080 8-bit 讀寫匯流排完全暢通。

status09 = {0x41, 0x94, 0x53, 0x04, 0x00}： 
後四碼完整反映初始化皆已生效——0x94 代表 Booster 升壓已開啟且 MADCTL 為橫向 BGR（0x28）；
0x53 代表已切為 16-bit RGB565 與 Sleep OUT；0x04 代表 Display 已開啟（Display ON)

id00 = 0x00： 屬正常現象，ILI9341 不使用 0x00（NOP）作為晶片 ID 暫存器。

Ref: ILI9341_DS_V1.09_20110315.pdf

*/

  __NOP(); // 斷點設在這行
#endif
  // 3. TFT LCD 顯示測試 (紅/綠/藍/黃色塊確認 8080 介面正常)
  ILI9341_Display_Test();
 
#if 0 // Disable because compile fail and wait for fix
  // 4. SD 卡與 FatFs 掛載
  if (SD_SPI1_Init() == 0 && f_mount(&fs, "0:", 1) == FR_OK)
  {
    printf("SD Card & FatFs Mounted OK!\r\n");
  }
  else
  {
    printf("SD Card Init/Mount Failed!\r\n");
  }
#endif

  // 5. OV7670 相機 Init
  if (OV7670_NoFIFO_Init() == 0)
  {
    printf("OV7670 Init OK!\r\n");
  }
  else
  {
    printf("OV7670 Not Found!\r\n");
  }

#if 0 // Disable because compile fail and wait for fix
  // 6. 建立 FreeRTOS 訊號量與任務並啟動排程
  xCaptureSem = xSemaphoreCreateBinary();
  xTaskCreate(vButtonTask, "BtnS3", 128, NULL, 2, NULL);
#endif
  xTaskCreate(vCameraStreamTask, "CamStr", 512, NULL, 1, NULL);

  vTaskStartScheduler();
  while (1)
    ;
}

// 讀取單一像素列 (320 pixels = 640 bytes)，採樣期間暫停排程避免 PCLK 漏拍
static void OV7670_ReadLine(uint8_t *buf)
{
  while ((GPIOA->IDR & GPIO_Pin_1) == 0)
    ; // 等待 HREF = High
  for (int i = 0; i < 640; i++)
  {
    while ((GPIOA->IDR & GPIO_Pin_0) == 0)
      ; // PCLK Rising
    buf[i] = (uint8_t)(GPIOC->IDR & 0xFF);
    while ((GPIOA->IDR & GPIO_Pin_0) != 0)
      ; // PCLK Falling
  }
  while ((GPIOA->IDR & GPIO_Pin_1) != 0)
    ; // 等待 HREF = Low
}

#if 0 // Disable because compile fail and wait for fix
// 任務 1：掃描紫電A S3 按鍵 (PD2) 觸發拍照
void vButtonTask(void *pvParameters)
{
  for (;;)
  {
    if ((GPIOD->IDR & GPIO_Pin_2) == 0)
    {                                // S3 按下
      vTaskDelay(pdMS_TO_TICKS(20)); // 消抖
      if ((GPIOD->IDR & GPIO_Pin_2) == 0)
      {
        printf("S3 Pressed! Trigger SD Capture...\r\n");
        xSemaphoreGive(xCaptureSem);
        while ((GPIOD->IDR & GPIO_Pin_2) == 0)
        {
          vTaskDelay(pdMS_TO_TICKS(20)); // 等待放開
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// 儲存一影格至 SD 卡 (RGB565 RAW / 亦可自行加上 66-byte BMP 檔頭)
static void Save_Frame_To_SD(uint16_t imgIndex)
{
  FIL file;
  char filename;
  UINT bw;
  sprintf(filename, "0:/IMG_%03d.raw", imgIndex);

  if (f_open(&file, filename, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK)
  {
    // 等待 VSYNC (PB12) 新的一影格開始
    while ((GPIOB->IDR & GPIO_Pin_12) == 0)
      ;
    while ((GPIOB->IDR & GPIO_Pin_12) != 0)
      ;

    for (int y = 0; y < 240; y++)
    {
      taskENTER_CRITICAL();
      OV7670_ReadLine(lineBuf);
      taskEXIT_CRITICAL();
      f_write(&file, lineBuf, 640, &bw);
    }
    f_close(&file);
    printf("Saved %s to SD Card!\r\n", filename);
  }
  else
  {
    printf("SD Open File Failed!\r\n");
  }
}
#endif

// 任務 2：FreeRTOS 相機即時預覽串流 + 接收觸發存檔
void vCameraStreamTask(void *pvParameters)
{
  uint16_t imgIndex = 1;

  for (;;)
  {

#if 0 // Disable because compile fail and wait for fix
    // 1. 檢查是否收到 S3 按鍵拍照觸發
    if (xSemaphoreTake(xCaptureSem, 0) == pdTRUE)
    {
      Save_Frame_To_SD(imgIndex++);
    }
#endif
    // 2. 即時串流顯示至 ILI9341
    LCD_SetWindow(0, 0, 319, 239);
    LCD_RS_HIGH();
    LCD_CS_LOW();

    // 等待 VSYNC (PB12)
    while ((GPIOB->IDR & GPIO_Pin_12) == 0)
      ;
    while ((GPIOB->IDR & GPIO_Pin_12) != 0)
      ;

    for (int y = 0; y < 240; y++)
    {
      taskENTER_CRITICAL(); // 確保單列 PCLK 採樣不被 SysTick 打斷
      while ((GPIOA->IDR & GPIO_Pin_1) == 0)
        ; // 等待 HREF
      for (int i = 0; i < 640; i++)
      {
        while ((GPIOA->IDR & GPIO_Pin_0) == 0)
          ;
        uint8_t b = (uint8_t)(GPIOC->IDR & 0xFF);
        while ((GPIOA->IDR & GPIO_Pin_0) != 0)
          ;

        GPIOB->ODR = (GPIOB->ODR & 0xFF00) | b;
        LCD_WR_LOW();
        LCD_WR_HIGH();
      }
      while ((GPIOA->IDR & GPIO_Pin_1) != 0)
        ;
      taskEXIT_CRITICAL();
    }
    LCD_CS_HIGH();

    vTaskDelay(pdMS_TO_TICKS(5)); // 讓出 CPU 給 vButtonTask 掃描按鍵
  }
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/
