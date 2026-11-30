/**
 ******************************************************************************
 * @file           : L1_SD.c
 * @brief          : Micro SD Card Reader
 * @author         : Rex Cheng (bloodmooon1993@gmail.com)
 * @copyright      : Copyright (c) 2023
 ******************************************************************************
 */

/****************************************************************************************************************
 * Includes
 ****************************************************************************************************************/
#include "L1_SD.h"

/****************************************************************************************************************
 * Private typedef
 ****************************************************************************************************************/

/****************************************************************************************************************
 * Private define
 ****************************************************************************************************************/

/*
Note:
依據 SD 物理層 SPI 模式規範：先將片選拉高送出 74 個以上 clock 喚醒，再拉低 SD_CS 送出 CMD0 (0x40, 0, 0, 0, 0, 0x95) 進入 SPI Idle 狀態，接著以 CMD8 / ACMD41 完成就緒後切換高速並掛載 FatFs。
*/

#define SD_CS_LOW() GPIOA->BRR = GPIO_Pin_4
#define SD_CS_HIGH() GPIOA->BSRR = GPIO_Pin_4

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

static uint8_t SPI1_ReadWriteByte(uint8_t tx)
{
    while (SPI_I2S_GetFlagStatus(SPI1, SPI_I2S_FLAG_TXE) == RESET)
        ;
    SPI_I2S_SendData(SPI1, tx);
    while (SPI_I2S_GetFlagStatus(SPI1, SPI_I2S_FLAG_RXNE) == RESET)
        ;
    return (uint8_t)SPI_I2S_ReceiveData(SPI1);
}

static uint8_t SD_SendCmd(uint8_t cmd, uint32_t arg, uint8_t crc)
{
    uint8_t res, retry = 0xFF;
    SD_CS_HIGH();
    SPI1_ReadWriteByte(0xFF);
    SD_CS_LOW();

    SPI1_ReadWriteByte(cmd | 0x40);
    SPI1_ReadWriteByte(arg >> 24);
    SPI1_ReadWriteByte(arg >> 16);
    SPI1_ReadWriteByte(arg >> 8);
    SPI1_ReadWriteByte(arg);
    SPI1_ReadWriteByte(crc);

    do
    {
        res = SPI1_ReadWriteByte(0xFF);
    } while ((res & 0x80) && --retry);
    return res;
}

uint8_t SD_SPI1_Init(void)
{
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOC | RCC_APB2Periph_SPI1, ENABLE);

    GPIO_InitTypeDef GPIO_InitStructure;
    // PA5 (SCK), PA7 (MOSI)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_5 | GPIO_Pin_7;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    // PA6 (MISO)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_6;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    // PA4 (SD_CS) 與 PC13 (板載 Flash F_CS 拉高禁能)
    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_4;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &GPIO_InitStructure);
    SD_CS_HIGH();

    GPIO_InitStructure.GPIO_Pin = GPIO_Pin_13;
    GPIO_Init(GPIOC, &GPIO_InitStructure);
    GPIOC->BSRR = GPIO_Pin_13;

    SPI_InitTypeDef SPI_InitStructure;
    SPI_InitStructure.SPI_Direction = SPI_Direction_2Lines_FullDuplex;
    SPI_InitStructure.SPI_Mode = SPI_Mode_Master;
    SPI_InitStructure.SPI_DataSize = SPI_DataSize_8b;
    SPI_InitStructure.SPI_CPOL = SPI_CPOL_High;
    SPI_InitStructure.SPI_CPHA = SPI_CPHA_2Edge;
    SPI_InitStructure.SPI_NSS = SPI_NSS_Soft;
    SPI_InitStructure.SPI_BaudRatePrescaler = SPI_BaudRatePrescaler_256; // 初始低速 (~250kHz)
    SPI_InitStructure.SPI_FirstBit = SPI_FirstBit_MSB;
    SPI_Init(SPI1, &SPI_InitStructure);
    SPI_Cmd(SPI1, ENABLE);

    // 發送 >= 74 個 dummy clock 喚醒 SD 卡
    for (int i = 0; i < 10; i++)
        SPI1_ReadWriteByte(0xFF);

    // CMD0 進入 SPI Idle State (回應 0x01)
    uint16_t retry = 20;
    while (SD_SendCmd(0, 0, 0x95) != 0x01 && --retry)
        ;
    if (retry == 0)
    {
        SD_CS_HIGH();
        return 1;
    }

    // CMD8 檢查 SDv2 電壓範圍
    if (SD_SendCmd(8, 0x01AA, 0x87) == 0x01)
    {
        for (int i = 0; i < 4; i++)
            SPI1_ReadWriteByte(0xFF);
        retry = 2000;
        do
        {
            SD_SendCmd(55, 0, 0x01); // APP_CMD
        } while (SD_SendCmd(41, 0x40000000, 0x01) != 0x00 && --retry); // ACMD41
    }
    else
    {
        retry = 2000;
        while (SD_SendCmd(1, 0, 0x01) != 0x00 && --retry)
            ; // CMD1
    }
    SD_CS_HIGH();
    SPI1_ReadWriteByte(0xFF);

    // 初始化完成後提升 SPI1 速度 (APB2 64MHz / 4 = 16MHz)
    SPI1->CR1 = (SPI1->CR1 & ~SPI_CR1_BR) | SPI_BaudRatePrescaler_4;
    return (retry > 0) ? 0 : 2;
}

/****************************************************************************************************************
 * End of file
 ****************************************************************************************************************/