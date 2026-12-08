/**
 ******************************************************************************
 * @file           : L1_Delay.c
 * @brief          : Template of .c file
 * @author         : Rex Cheng (bloodmooon1993@gmail.com)
 * @copyright      : Copyright (c) 2023
 ******************************************************************************
 */

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
#include "L1_Delay.h"
#include "FreeRTOS.h"
#include "task.h"

/****************************************************************************************************************
 * Private typedef
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private define
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private macro
 ****************************************************************************************************************/

/* 直接定義 Cortex-M3 標準 DWT 與 CoreDebug 暫存器位址 (適用舊版 SPL CMSIS) */
#define DEM_CR (*(volatile uint32_t *)0xE000EDFCU)
#define DWT_CTRL_REG (*(volatile uint32_t *)0xE0001000U)
#define DWT_CYCCNT_REG (*(volatile uint32_t *)0xE0001004U)

#define DEM_CR_TRCENA (1UL << 24)
#define DWT_CTRL_CYCCNTENA (1UL << 0)

/****************************************************************************************************************
 * Private variables
 ****************************************************************************************************************/
static uint8_t g_dwt_ready = 0;

/****************************************************************************************************************
 * Private function prototypes
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private functions
 ****************************************************************************************************************/

/* 初始化 HSE 72MHz (假設 PD0/PD1 外接 8MHz 晶振；若為 12MHz 請將 PLLMUL 改為 RCC_PLLMul_6) */
ErrorStatus SystemClock_HSE_72MHz_Init(void)
{
	// 1. 重置 RCC 時脈設定為預設值並開啟外部 8MHz 晶振 (HSE)
	RCC_DeInit();
	RCC_HSEConfig(RCC_HSE_ON);

	// 2. 等待 HSE 就緒 (若外部晶振故障可在此做逾時切換回 HSI 的保護)
	if (RCC_WaitForHSEStartUp() == SUCCESS)
	{
		// 3. 72MHz 須設定 Flash 2 個等待週期與預取緩衝
		FLASH_PrefetchBufferCmd(FLASH_PrefetchBuffer_Enable);
		FLASH_SetLatency(FLASH_Latency_2);

		// 4. 匯流排分頻：HCLK = 72MHz, PCLK1 = 36MHz (上限36MHz), PCLK2 = 72MHz
		RCC_HCLKConfig(RCC_SYSCLK_Div1);
		RCC_PCLK1Config(RCC_HCLK_Div2);
		RCC_PCLK2Config(RCC_HCLK_Div1);

		// 5. PLL 倍頻：HSE (8MHz) * 9 = 72MHz
		RCC_PLLConfig(RCC_PLLSource_HSE_Div1, RCC_PLLMul_9);
		RCC_PLLCmd(ENABLE);
		while (RCC_GetFlagStatus(RCC_FLAG_PLLRDY) == RESET)
			;

		// 6. 切換系統時脈至 PLL，並更新 SystemCoreClock 供 FreeRTOS 使用
		RCC_SYSCLKConfig(RCC_SYSCLKSource_PLLCLK);
		while (RCC_GetSYSCLKSource() != 0x08)
			;
		SystemCoreClock = 72000000;
	}
	else
	{
		// (選用) 若 HSE 啟動失敗，可保留原本 HSI 64MHz 作為備援
	}

	// 7. 開啟 AFIO 與關閉 JTAG（保留 PA13/14 SWD，釋放 PB3/PB4/PA15）
	RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO, ENABLE);
	GPIO_PinRemapConfig(GPIO_Remap_SWJ_JTAGDisable, ENABLE);

	// 8. 設定 PA8 (MCO) 輸出時脈給 OV7670 XCLK
	GPIO_InitTypeDef GPIO_InitStructure;
	GPIO_InitStructure.GPIO_Pin = GPIO_Pin_8;
	GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
	GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AF_PP;
	GPIO_Init(GPIOA, &GPIO_InitStructure);

	// 輸出 8MHz HSE 給 OV7670（PCLK 較慢，無 FIFO 軟體採樣最穩）
	RCC_MCOConfig(RCC_MCO_HSE);
}

/* 裸機精準延時初始化 (附無 J-Link 自動防呆檢測) */
void DWT_Delay_Init(void)
{
    DEM_CR |= DEM_CR_TRCENA;            // 開啟 Trace/DWT 模組
    __NOP(); __NOP(); __NOP(); __NOP(); // 等待 Trace 模組時脈穩定

    DWT_CYCCNT_REG = 0;                 // 清空週期計數器
    DWT_CTRL_REG |= DWT_CTRL_CYCCNTENA; // 啟動 CYCCNT 計數
    __NOP(); __NOP(); __NOP(); __NOP();

    /* 自我檢測：確認 CYCCNT 真的有在跑，避免拔掉 J-Link 後卡死 */
    uint32_t t1 = DWT_CYCCNT_REG;
    __NOP(); __NOP(); __NOP(); __NOP();
    uint32_t t2 = DWT_CYCCNT_REG;

    g_dwt_ready = (t2 != t1) ? 1 : 0;
}

void Delay_us(uint32_t us)
{
    if (g_dwt_ready) {
        uint32_t start = DWT_CYCCNT_REG;
        uint32_t ticks = us * (SystemCoreClock / 1000000U);
        while ((uint32_t)(DWT_CYCCNT_REG - start) < ticks);
    } else {
        /* 備援純軟體延時 (72MHz 下寧可略長於 1us，確保 SCCB 與重置時序安全) */
        while (us--) {
            volatile uint32_t cnt = 10;
            while (cnt--) {
                __NOP();
            }
        }
    }
}

void Delay_ms(uint32_t ms)
{
    while (ms--) {
        Delay_us(1000);
    }
}
/* Old Codes*/

#if 0 

static u8 fac_us = 0;  // us延时倍乘数
static u16 fac_ms = 0; // ms延时倍乘数

void Delay_Init(void)
{
	// Init System Clock
	SysTick_CLKSourceConfig(SysTick_CLKSource_HCLK_Div8); // 选择外部时钟  HCLK/8

	// Define factor of us/ms
	fac_us = SystemCoreClock / 8000000; // 为系统时钟的1/8
	fac_ms = (u16)fac_us * 1000;		// 代表每个ms需要的systick时钟数
}

void Delay_ms(uint16 uMS)
{
	u32 temp;
	SysTick->LOAD = (u32)uMS * fac_ms;		  // 时间加载(SysTick->LOAD为24bit)
	SysTick->VAL = 0x00;					  // 清空计数器
	SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk; // 开始倒数
	do
	{
		temp = SysTick->CTRL;
	} while (temp & 0x01 && !(temp & (1 << 16))); // 等待时间到达
	SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk; // 关闭计数器
	SysTick->VAL = 0X00;					   // 清空计数器
}

void Delay_us(uint32 uUS)
{
	u32 temp;
	SysTick->LOAD = uUS * fac_us;			  // 时间加载
	SysTick->VAL = 0x00;					  // 清空计数器
	SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk; // 开始倒数
	do
	{
		temp = SysTick->CTRL;
	} while (temp & 0x01 && !(temp & (1 << 16))); // 等待时间到达   	   temp&0x01  0x01表示是否使能 防止无意关闭时出现死循环
	SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk; // 关闭计数器
	SysTick->VAL = 0X00;					   // 清空计数器
}

// 此函數是 FreeRTOS中的vTaskDelay, 會導致任務切換
void xDelay_ms(uint32 uMS)
{
	if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) // OS is Running
	{
		if (uMS >= fac_ms)
		{
			vTaskDelay(uMS * fac_ms); // Delay FreeRTOS Task
		}
	}

	// Normal Delay;
	Delay_ms(uMS);
}

#endif

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/