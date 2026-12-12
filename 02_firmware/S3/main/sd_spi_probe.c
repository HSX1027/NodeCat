/**
 * @file sd_spi_probe.c
 * @brief 用 SPI 模式（bit-bang）探测 TF 卡是否"活着"。
 *
 * SD 模式初始化失败（ACMD41 超时）时，这个探针能回答一个关键问题：
 *   卡到底有没有响应？
 * SPI 模式只用 4 根线：CS=D3(GPIO4) CLK=GPIO3 MOSI=CMD(GPIO6) MISO=D0(GPIO7)。
 *   CMD0(0x40 00 00 00 00 95) 之后读 R1：0x01 = 卡活了（idle），0xFF = 没响应。
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SDSPI_CLK 3
#define SDSPI_MOSI 6
#define SDSPI_MISO 7
#define SDSPI_CS 4

static void bit_delay(void) { esp_rom_delay_us(4); }   /* ~125kHz */

static void spi_cs(int level) { gpio_set_level(SDSPI_CS, level); }

static uint8_t spi_xfer(uint8_t out)
{
    uint8_t in = 0;
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(SDSPI_MOSI, (out >> i) & 1);
        bit_delay();
        gpio_set_level(SDSPI_CLK, 1);
        bit_delay();
        in = (uint8_t)((in << 1) | (gpio_get_level(SDSPI_MISO) & 1));
        gpio_set_level(SDSPI_CLK, 0);
        bit_delay();
    }
    return in;
}

/* 发一条命令，返回 R1（0xFF = 无响应） */
static uint8_t sd_cmd(uint8_t idx, uint32_t arg, uint8_t crc)
{
    spi_xfer((uint8_t)(0x40 | idx));
    spi_xfer((uint8_t)(arg >> 24));
    spi_xfer((uint8_t)(arg >> 16));
    spi_xfer((uint8_t)(arg >> 8));
    spi_xfer((uint8_t)arg);
    spi_xfer(crc);
    uint8_t r = 0xFF;
    for (int i = 0; i < 10; i++) {          /* 等 ≤10 字节 */
        r = spi_xfer(0xFF);
        if (r != 0xFF) break;
    }
    return r;
}

void sd_spi_probe(void)
{
    gpio_config_t out = {};
    out.pin_bit_mask = (1ULL << SDSPI_CLK) | (1ULL << SDSPI_MOSI) | (1ULL << SDSPI_CS);
    out.mode = GPIO_MODE_OUTPUT;
    gpio_config(&out);
    gpio_config_t in = {};
    in.pin_bit_mask = 1ULL << SDSPI_MISO;
    in.mode = GPIO_MODE_INPUT;
    in.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&in);

    gpio_set_level(SDSPI_CLK, 0);
    gpio_set_level(SDSPI_MOSI, 1);
    spi_cs(1);

    /* ≥74 个时钟让卡进入 SPI 模式 */
    for (int i = 0; i < 10; i++) (void)spi_xfer(0xFF);

    spi_cs(0);
    (void)spi_xfer(0xFF);                    /* 起始字节 */

    uint8_t r0 = sd_cmd(0, 0, 0x95);         /* GO_IDLE_STATE */
    printf("@T SDSPI CMD0 r1=0x%02X\n", r0);

    uint8_t r8 = 0xFF;
    if (r0 == 0x01 || r0 == 0x00) {
        r8 = sd_cmd(8, 0x1AA, 0x87);         /* SEND_IF_COND */
        printf("@T SDSPI CMD8 r1=0x%02X\n", r8);
        uint8_t r55 = sd_cmd(55, 0, 0x65);   /* APP_CMD */
        uint8_t r41 = sd_cmd(41, 0x40000000, 0x77);   /* ACMD41 HCS */
        printf("@T SDSPI ACMD41 r1=0x%02X (0x00=ready 0x01=idle)\n", r41);
        (void)r55;
    } else {
        printf("@T SDSPI no_response (card dead / not seated / no power)\n");
    }
    spi_cs(1);
    (void)spi_xfer(0xFF);
    printf("@T SDSPI DONE\n");
}
