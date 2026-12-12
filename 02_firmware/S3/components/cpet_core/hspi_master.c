/**
 * @file hspi_master.c
 * @brief S3 ->-> HSPI ->->->->->->->->ESP-IDF->->
 */
#include "hspi_master.h"
#include "cpet_pins.h"
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "driver/spi_master.h"
#include "driver/spi_slave.h"
#include "driver/spi_slave_hd.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "HSPI_M";

static spi_device_handle_t s_dev = NULL;
static spi_device_handle_t s_dev_fast = NULL;

/* 20MHz ->->->->д->->->->->->->-> MOSI ->->->->->->->->->-> 130 ->->->->->->-> */
#ifndef CPET_HSPI_FAST_HZ
#define CPET_HSPI_FAST_HZ 20000000
#endif
static bool s_ready = false;
static SemaphoreHandle_t s_spi_lock = NULL;
static volatile uint32_t s_audio_tx_ok = 0, s_audio_tx_fail = 0;   /* audio task ->-> CLI task ->->->->->->->-> SPI ->豸 */   /* ->->->->->(GPIO46)->->->->->->->->->->-> */

/* ->->->->->->壨DMA ->-> 4 ->->->->->->*/
static WORD_ALIGNED_ATTR uint8_t s_tx[HSPI_MTU];
static WORD_ALIGNED_ATTR uint8_t s_rx[HSPI_MTU];

esp_err_t hspi_master_init(void) {
    if (s_ready) return ESP_OK;
    if (s_spi_lock == NULL) s_spi_lock = xSemaphoreCreateMutex();

    /* ->->->->->-> PICO_INT->->PICO IO4 ->-> S3 GPIO46->->->->->->->->->->-> */
    {
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << CPET_PICO_INT_GPIO,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&io);
    }
    /* 恢复 S3_WAKE(GPIO21 ← PICO IO8) 的内部上拉。
     * release_hspi_gpio() 在 PICO 断电前会把它置为悬浮（防倒灌），
     * 而 L3 深度睡眠靠 EXT1 低电平唤醒源依赖这个上拉 —— 不恢复会导致
     * 唤醒后无法再次可靠进入 L3。 */
    {
        gpio_config_t wk = {
            .pin_bit_mask = 1ULL << CPET_S3_WAKE_GPIO,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&wk);
    }

    spi_bus_config_t bus = {
        .mosi_io_num     = CPET_HSPI_MOSI_GPIO,
        .miso_io_num     = CPET_HSPI_MISO_GPIO,
        .sclk_io_num     = CPET_HSPI_CLK_GPIO,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = HSPI_MTU,
    };
    esp_err_t e = spi_bus_initialize(CPET_HSPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "->->->->->->->->->->->: %s", esp_err_to_name(e));
        return e;
    }

    spi_device_interface_config_t d = {
        .clock_speed_hz = CPET_HSPI_HZ,
        .mode           = 0,
        .spics_io_num   = CPET_HSPI_CS_GPIO,
        .queue_size     = 4,
    };
    e = spi_bus_add_device(CPET_HSPI_HOST, &d, &s_dev);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "add_device ->->->: %s", esp_err_to_name(e));
        return e;
    }
    /* ->->->-> ->->->->д->->->->->2026-11-28 ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
     * 20MHz ->-> MOSI(д) ->->->->->->->->->->->->->->->->-> 2 λ->->->->->MISO(->->) 8MHz ->->->->
     * ->->->->->->->->->
     *
     * -> ->->-> 13:10->->->->->->->-> CS ->->->-> add ->->-> 20MHz ->-> device handle->->->->->->
     * **legacy 8MHz ->->->->->->->->->Ч**->->HSPI 0/200->->->->->->->->->->->->-> CS->->->->
     * ->->-> ESP-IDF ->->->->->"->-> CS ->->->->->-> device"->->->->->->->->->->->->->->=0->->->->
     * ->->->->·->->->->->->"->->->->->-> + ->->->λ->->-> ACK"->->->->->->->->-> 130 ->->->->-> ->->->->->-> */
#ifndef HSPI_ENABLE_DUAL_DEVICE
#define HSPI_ENABLE_DUAL_DEVICE 0
#endif
#if HSPI_ENABLE_DUAL_DEVICE
    spi_device_interface_config_t df = {
        .clock_speed_hz = CPET_HSPI_FAST_HZ,
        .mode           = 0,
        .spics_io_num   = CPET_HSPI_CS_GPIO,
        .queue_size     = 4,
    };
    esp_err_t ef = spi_bus_add_device(CPET_HSPI_HOST, &df, &s_dev_fast);
    if (ef != ESP_OK) {
        ESP_LOGW(TAG, "->->->->д->->-> %dMHz ->->->->->->->: %s->->->->-> 8MHz->->",
                 CPET_HSPI_FAST_HZ / 1000000, esp_err_to_name(ef));
        s_dev_fast = NULL;
    }
#endif
    s_ready = true;
    int actual_khz = 0;
    (void)spi_device_get_actual_freq(s_dev, &actual_khz);
    ESP_LOGI(TAG, "HSPI ->->->->->->->: CLK=%d MOSI=%d MISO=%d CS=%d @%dMHz actual=%dkHz fast=%s",
             CPET_HSPI_CLK_GPIO, CPET_HSPI_MOSI_GPIO, CPET_HSPI_MISO_GPIO,
             CPET_HSPI_CS_GPIO, CPET_HSPI_HZ / 1000000, actual_khz,
             s_dev_fast ? "on" : "off");
    return ESP_OK;
}

bool hspi_master_ready(void) { return s_ready; }

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPISCAN->->->->->->->->->->-> [->->->-> ->-> ->->λ->->->->λ->->]->->->->->->->->->->->->
 * ->->->->PICO(ESP32) ->->->->-> TX ->->->->->**->->->->->->**->->->->->->->->λ->->->->
 *       ->->->->->->->λ->->->->->->->->->->->->仯->->->->->->->->->->->->->->->->->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
static void rx_unshift_n(int nbits)
{
    if (nbits <= 0) return;
    for (int b = 0; b < nbits; b++) {
        uint8_t prev_lsb = 1;
        for (int i = 0; i < HSPI_MTU; i++) {
            uint8_t cur = s_rx[i];
            s_rx[i] = (uint8_t)((cur >> 1) | (prev_lsb << 7));
            prev_lsb = cur & 1;
        }
    }
}

/* ->->->-> ->->->->->->裨2026-11-28 ->->->->->->->->->->-> 4 MHz ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->-> * ESP32 ->->-> TX ->->->->->->->-> 1 bit->->->->->->->->->-> 1 λ->->->->->->->->->->->->->
 * 8 MHz ->->->->->->->->-> 2 ->-> bit ->->->->->->->->->->->->->->->->->->->-> -> ->->->->->->->->->->->->->->->->
 * ->->->->->->->->->->->->->->->->->->Э->飨д->->/->->->->->->->->->->->->->->->->->->->->->->
 */
/* ->->-> TX ->->->->->->->-> 1 bit->->4MHz ->->->0xBB->->0x77->->0xFF->->0xFE->->
 * -> ->->->->->->-> 1 λ->->->->->->->->->-> MSB ->->->->Э->->->->->->->->-> 0xBB(bit7=1) ->->-> 1->-> */
static void hspi_rx_unshift_1bit(void)
{
    uint8_t prev_lsb = 1;
    for (int i = 0; i < HSPI_MTU; i++) {
        uint8_t cur = s_rx[i];
        s_rx[i] = (uint8_t)((cur >> 1) | (prev_lsb << 7));
        prev_lsb = cur & 1;
    }
}

/* ->->->->->->->->->->->->PICO_INT ->->->->->->->->->->->->->->->->->->->->->->->
 * ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->-> */
/* split timing: waiting for PICO ready vs SPI transfer */
volatile uint32_t g_hspi_wait_us = 0;
volatile uint32_t g_hspi_xfer_us = 0;
volatile uint32_t g_hspi_wait_cnt = 0;

static bool hspi_wait_ready(uint32_t timeout_us)
{
    /* 注意：原来的实现是
     *     for (uint32_t t = 0; t < timeout_us; t += 5) { ...; esp_rom_delay_us(5); }
     * 但 esp_rom_delay_us(5) 每次实际耗时约 50us，4000 次循环实测 ≈ 210ms，
     * 远大于声明的 20ms。PICO 环形缓冲满时，播放器每帧会被卡住 210ms，
     * 实测播放速率从 87 帧/秒掉到 4.8 帧/秒（2026-12-01 定位）。
     * 改用 esp_timer 做真实时间基准。 */
    int64_t t0 = esp_timer_get_time();
    while ((esp_timer_get_time() - t0) < (int64_t)timeout_us) {
        if (gpio_get_level(CPET_PICO_INT_GPIO)) {
            g_hspi_wait_us += (uint32_t)(esp_timer_get_time() - t0);
            g_hspi_wait_cnt++;
            return true;
        }
        esp_rom_delay_us(5);
    }
    g_hspi_wait_us += (uint32_t)(esp_timer_get_time() - t0);
    g_hspi_wait_cnt++;
    return false;
}

static esp_err_t hspi_xfer_wr_n(int len_bytes);   /* ->->->->->->->->->д->->->-> */
static esp_err_t hspi_xfer_rd_n(int len_bytes);   /* ->->->->->->->->->->->->->->-> */
static esp_err_t hspi_xfer_n(int len_bytes);      /* ->->->->->->->->->->->->->->->->-> */

static bool rx_try_shift(int nbits, uint8_t fill, hspi_cmd_header_t* out);

void hspi_scan(void)
{
    static const int speeds[] = { 4000000, 5000000, 6000000, 7000000, 8000000, 10000000, 16000000, 20000000 };
    if (!s_ready) {
        if (hspi_master_init() != ESP_OK) {
            printf("@T HSPISCAN FAIL reason=bus_not_ready\n");
            return;
        }
    }
    for (int si = 0; si < (int)(sizeof(speeds) / sizeof(speeds[0])); si++) {
        if (s_dev) { spi_bus_remove_device(s_dev); s_dev = NULL; }
        spi_device_interface_config_t d = {
            .clock_speed_hz = speeds[si],
            .mode           = 0,
            .spics_io_num   = CPET_HSPI_CS_GPIO,
            .queue_size     = 4,
        };
        if (spi_bus_add_device(CPET_HSPI_HOST, &d, &s_dev) != ESP_OK) {
            printf("@T HSPISCAN speed=%d FAIL add_device\n", speeds[si]);
            s_dev = NULL; s_ready = false;
            return;
        }
        int pass = 0;
        for (int i = 0; i < 8; i++) {
            memset(s_tx, 0, HSPI_MTU);
            hspi_cmd_header_t h = { 0 };
            h.magic = 0xAA; h.command = HSPI_CMD_PING; h.param = (uint16_t)i;
            memcpy(s_tx, &h, sizeof(h));
            if (hspi_xfer_wr_n(HSPI_MTU) != ESP_OK) continue;
            esp_rom_delay_us(500);
            if (hspi_xfer_rd_n(HSPI_MTU) != ESP_OK) continue;
            bool ok2 = false;
            for (int n = 0; n <= 3 && !ok2; n++) {
                for (int f = 0; f < (1 << n); f++) {
                    if (rx_try_shift(n, (uint8_t)f, NULL)) { ok2 = true; break; }
                }
            }
            if (ok2) pass++;
        }
        printf("@T HSPISCAN speed_hz=%d pass=%d/8\n", speeds[si], pass);
    }
    /* ->->->->->->->->->->->->->->->->->->->-> */
    if (s_dev) { spi_bus_remove_device(s_dev); s_dev = NULL; }
    spi_device_interface_config_t d = {
        .clock_speed_hz = CPET_HSPI_HZ,
        .mode           = 0,
        .spics_io_num   = CPET_HSPI_CS_GPIO,
        .queue_size     = 4,
    };
    (void)spi_bus_add_device(CPET_HSPI_HOST, &d, &s_dev);
}

/* ->->->-> ->->->->->->->->->2026-11-28 ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
 * IDF ->->->->->spi_master.h->->->->->->->->->->
 *   ->-> ->->->->->->->->->->->->->->->**->->->->->->->->->->->->->-> dummy λ**->->->->->->->->->
 *   ->-> ->->->->->->->->->->->->->->->->->-> dummy λ -> ->->->->->->->->->->->->->->->->->->
 * ->->->->->->ν->->->->->->->->->->->->->->
 *   ->-> hspi_xfer_wr()->->->->->->->->->MOSI->->
 *   ->-> hspi_xfer_rd()->->->->->->->->MISO->->dummy λ->->->->->->->->->->
 * ->->->->->->->->-> spi_slave_transmit->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
 */
static esp_err_t hspi_xfer_wr_n(int len_bytes) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    spi_transaction_t t = {
        .length    = (uint32_t)len_bytes * 8,
        .tx_buffer = s_tx,
        .rx_buffer = NULL,          /* ->д */
    };
    return spi_device_polling_transmit(s_dev, &t);
}

static esp_err_t hspi_xfer_rd_n(int len_bytes) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    memset(s_rx, 0, HSPI_MTU);
    spi_transaction_t t = {
        .length    = (uint32_t)len_bytes * 8,
        .rxlength  = (uint32_t)len_bytes * 8,
        .tx_buffer = NULL,          /* ->->->->->->->->->->->->->-> dummy λ */
        .rx_buffer = s_rx,
    };
    return spi_device_polling_transmit(s_dev, &t);
}

/* ->->->->->->л-> SPI ->->->->->->->->->->->->->->->->->->豸->->
 *
 * 2026-11-28 ->->->-> SPI Master ->->->->->v5.3.1 ->-> Timing Considerations->->->->->->->->->->->->->->->->->
 *  1) ->->->->->->->->->-> = MISO ·->->->->->->->->->->ESP32 ->->->->-> GPIO ->->->-> 75ns + ->->->->->->->-> 25ns
 *     -> 100ns -> 80/(floor(100/12.5)+1) = **8.89MHz**->->->->->->->->->->->"8MHz ->->->á->10MHz ->->"->->->->->->->
 *  2) **->д**->->->->->->->->-> `SPI_DEVICE_NO_DUMMY` ->->->->->->->->->-> dummy ->->->->->->
 *     ->->->->->->->->"the output frequency can be 80 MHz, even if the GPIO matrix is used"->->
 * ->->->-> `cs_ena_pretrans` ->->->->->->->->->-> CS ->->->->->->->->->->->->->->->->->->Ч->->->->
 * ->->->->->->-> 20MHz ->->"->->->->->-> 2 λ->->->"->->->->->->->->->->->->->
 */
static esp_err_t hspi_set_clock_ex(int hz, uint32_t flags, uint16_t pretrans)
{
    if (s_dev) { spi_bus_remove_device(s_dev); s_dev = NULL; }
    spi_device_interface_config_t d = {
        .clock_speed_hz   = hz,
        .mode             = 0,
        .spics_io_num     = CPET_HSPI_CS_GPIO,
        .queue_size       = 4,
        .flags            = flags,
        .cs_ena_pretrans  = pretrans,
    };
    return spi_bus_add_device(CPET_HSPI_HOST, &d, &s_dev);
}

static esp_err_t hspi_set_clock(int hz)
{
    return hspi_set_clock_ex(hz, 0, 0);
}

/* ->->->->->->->->mode 0=->->->-> 1=->->->->->->->->->->->->->ò-> KB/s->->->->->->=->->->->*/
#if 0 /* AGENTS.md 规则 4 禁用 HSPIMATRIX，生产固件剥离 */
static double bench_one(int mode, int mtu, int rounds)
{
    int payload_len = mtu - (int)sizeof(hspi_cmd_header_t) - 8;
    if (payload_len < 32) return -1;
    static uint8_t payload[HSPI_MTU];
    for (int i = 0; i < payload_len; i++) payload[i] = (uint8_t)(i * 7);

    int ok = 0;
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < rounds; i++) {
        memset(s_tx, 0, mtu);
        hspi_cmd_header_t h = { 0 };
        h.magic = 0xAA; h.command = HSPI_CMD_PING; h.payload_len = (uint32_t)payload_len;
        memcpy(s_tx, &h, sizeof(h));
        memcpy(s_tx + sizeof(h), payload, payload_len);
        bool good = false;
        uint32_t sum = 0;
        for (int i = 0; i < payload_len; i++) sum = sum * 31u + payload[i];
        uint16_t expect = (uint16_t)(sum & 0xFFFF);
        for (int at = 0; at < 2 && !good; at++) {
            esp_err_t e;
            if (mode == 0) {
                e = hspi_xfer_n(mtu);
            } else {
                e = hspi_xfer_wr_n(mtu);
                if (e == ESP_OK) { esp_rom_delay_us(300); e = hspi_xfer_rd_n(mtu); }
            }
            if (e != ESP_OK) continue;
            for (int n = 0; n <= 3 && !good; n++) {
                for (int f = 0; f < (1 << n); f++) {
                    hspi_cmd_header_t rh2;
                    if (rx_try_shift(n, (uint8_t)f, &rh2) && rh2.param == expect) { good = true; break; }
                }
            }
        }
        if (good) ok++;
    }
    int64_t dt = esp_timer_get_time() - t0;
    if (dt <= 0 || ok == 0) return -1;
    return (double)ok * payload_len / ((double)dt / 1000000.0) / 1024.0;
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPIMATRIX->->->->->->->Ч->->->->-> ->->->-> ->->->-> ->-> MTU ->-> ->/->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_matrix(void)
{
    static const int speeds[] = { 4000000, 6000000, 8000000 };
    static const int mtus[]   = { HSPI_MTU };   /* ->->->->->->->->->->->->->->->-> MTU */
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIMATRIX FAIL reason=init\n");
        return;
    }
    printf("@T HSPIMATRIX begin\n");
    for (int si = 0; si < 3; si++) {
        if (hspi_set_clock(speeds[si]) != ESP_OK) {
            printf("@T HSPIMATRIX hz=%d FAIL set_clock\n", speeds[si]);
            continue;
        }
        for (int mi = 0; mi < (int)(sizeof(mtus)/sizeof(mtus[0])); mi++) {
            double fd = bench_one(0, mtus[mi], 30);
            double hd = bench_one(1, mtus[mi], 30);
            printf("@T HSPIMATRIX hz=%d mtu=%d fd_KBps=%.1f hd_KBps=%.1f\n",
                   speeds[si], mtus[mi], fd, hd);
        }
    }
    (void)hspi_set_clock(CPET_HSPI_HZ);   /* ->->->->->->->->->->-> */
    printf("@T HSPIMATRIX end\n");
}
#endif /* AGENTS.md 规则 4 禁用 HSPIMATRIX */

/* ->->->->->->->->->->->->->->->->->->->->->->->->*/
static esp_err_t hspi_xfer_n(int len_bytes) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    spi_transaction_t t = {
        .length    = (uint32_t)len_bytes * 8,
        .tx_buffer = s_tx,
        .rx_buffer = s_rx,
    };
    return spi_device_polling_transmit(s_dev, &t);
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPIBENCH->->->->->->->->->->->-> MTU ->->->->->
 *   mode 0 = ->->->->->->->->->->->->-> + 1bit ->->->->->->
 *   mode 1 = ->->->->->->->->->->->->->->->->->->->->->->->->
 * ->->->->->ò->->->Ч->->->->->->payload/->->->->->->->->->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_bench(int mode, int rounds)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIBENCH FAIL reason=init\n");
        return;
    }
    const int payload_len = HSPI_MTU - (int)sizeof(hspi_cmd_header_t) - 8;
    uint8_t* payload = malloc(payload_len);
    if (!payload) { printf("@T HSPIBENCH FAIL reason=malloc\n"); return; }
    for (int i = 0; i < payload_len; i++) payload[i] = (uint8_t)(i * 7);

    int ok = 0, fail = 0;
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < rounds; i++) {
        memset(s_tx, 0, HSPI_MTU);
        hspi_cmd_header_t h = { 0 };
        h.magic = 0xAA; h.command = HSPI_CMD_PING; h.payload_len = (uint32_t)payload_len;
        memcpy(s_tx, &h, sizeof(h));
        memcpy(s_tx + sizeof(h), payload, payload_len);
        esp_err_t e = ESP_FAIL;
        if (mode == 0) {
            /* ->->->->->->->->->->->->->4096B->->->->->->->->->->->->->λ + ->->->-> */
            bool okr = false;
            for (int at = 0; at < 3 && !okr; at++) {
                e = hspi_xfer_n(HSPI_MTU);
                if (e != ESP_OK) break;
                for (int n = 0; n <= 3 && !okr; n++) {
                    for (int f2 = 0; f2 < (1 << n); f2++) {
                        hspi_cmd_header_t r3;
                        if (rx_try_shift(n, (uint8_t)f2, &r3)) { okr = true; break; }
                    }
                }
            }
            if (!okr) e = ESP_ERR_INVALID_RESPONSE;
        } else {
            hspi_cmd_header_t r2;
            uint8_t rp2[8];
            size_t rl2 = 0;
            e = hspi_transact(HSPI_CMD_PING, (uint16_t)i, payload, (size_t)payload_len,
                              &r2, rp2, sizeof(rp2), &rl2);
        }
        if (e == ESP_OK) ok++; else fail++;
    }
    int64_t dt = esp_timer_get_time() - t0;
    double sec = (double)dt / 1000000.0;
    double app_kbps = (double)ok * payload_len / sec / 1024.0;
    double bus_kbps = (double)ok * (mode == 0 ? HSPI_MTU : HSPI_MTU * 2) / sec / 1024.0;
    printf("@T HSPIBENCH mode=%d hz=%d rounds=%d ok=%d fail=%d payload=%d ms=%lld app_KBps=%.1f bus_KBps=%.1f\n",
           mode, (int)CPET_HSPI_HZ, rounds, ok, fail, payload_len,
           (long long)(dt / 1000), app_kbps, bus_kbps);
    free(payload);
}

/* ->->->->->->->λ->->->->->->-> s_rx ->->->-> nbits->->->->->->->-> nbits ->-> fill ->->->->->->->->-> magic */
static bool rx_try_shift(int nbits, uint8_t fill, hspi_cmd_header_t* out)
{
    if (nbits == 0) {
        if (s_rx[0] != 0xBB) return false;
        if (out) memcpy(out, s_rx, sizeof(*out));
        return true;
    }
    uint8_t buf[sizeof(hspi_cmd_header_t)];
    for (int i = 0; i < (int)sizeof(buf); i++) {
        uint8_t cur  = s_rx[i];
        uint8_t prev = (i == 0) ? fill : s_rx[i - 1];
        buf[i] = (uint8_t)((cur >> nbits) | (prev << (8 - nbits)));
    }
    if (buf[0] != 0xBB) return false;
    if (out) memcpy(out, buf, sizeof(*out));
    return true;
}

static void rx_apply_shift(int nbits, uint8_t fill)
{
    if (nbits == 0) return;
    uint8_t prev = fill;
    for (int i = 0; i < HSPI_MTU; i++) {
        uint8_t cur = s_rx[i];
        s_rx[i] = (uint8_t)((cur >> nbits) | (prev << (8 - nbits)));
        prev = cur;
    }
}

esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                        const uint8_t* payload, size_t payload_len,
                        hspi_cmd_header_t* out_hdr,
                        uint8_t* out_payload, size_t out_cap, size_t* out_len) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    if (payload_len > HSPI_MTU - sizeof(hspi_cmd_header_t))
        return ESP_ERR_INVALID_SIZE;

    if (s_spi_lock) xSemaphoreTake(s_spi_lock, portMAX_DELAY);

    memset(s_tx, 0, HSPI_MTU);
    hspi_cmd_header_t h = { 0 };
    h.magic       = 0xAA;                 /* ->-> ->-> ->-> */
    h.command     = cmd;
    h.param       = param;
    h.payload_len = (uint32_t)payload_len;
    h.timestamp   = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    memcpy(s_tx, &h, sizeof(h));
    if (payload_len && payload)
        memcpy(s_tx + sizeof(h), payload, payload_len);

    /* ->->->-> ->->->->-> + ->->->->->->->д->->->-> ->->->->->->->->-> ~500->s ->->->->->->->->->->->->->->->->-> ->->->->->-> ->->->->
     * 8MHz ->->->->γ->->->->-> 99%->->->-> 3 ->->->->->->->->->Ч->->->->-> >99.99%->->
     * ->->->->->-> 1% ->->->->->->->->->->->->->->->->->->->->->->->->-> */
    esp_err_t e = ESP_FAIL;
    hspi_cmd_header_t rh = { 0 };
    bool found = false;
    /* PICO ->->->->->->->->->->->->->->->->-> ISR ->->-> SPI ->->-> ISR ->->-> 1~5ms->->
     * ->->->->->->->->->->->->->->->->->->->->->->-> 3 ->->->->->->->->->->->->->-> 6 ->β->->->->->->->->->
     * ->-> 1ms ->->->->->->->->->->->->-> TX ->-> ~3ms ->->->->->->->->1ms ->->->->->->->->-> */
    for (int attempt = 0; attempt < 6 && !found; attempt++) {
        if (attempt > 0) esp_rom_delay_us(1000);
        e = hspi_xfer_wr_n(HSPI_MTU);
        if (e != ESP_OK) break;
        esp_rom_delay_us(500);
        e = hspi_xfer_rd_n(HSPI_MTU);
        if (e != ESP_OK) break;
        for (int n = 0; n <= 3 && !found; n++) {
            for (int f = 0; f < (1 << n); f++) {
                if (rx_try_shift(n, (uint8_t)f, &rh)) {
                    /* Only accept a reply that echoes our command (and chunk seq
                     * for WRITE_NET_REQ_CHUNK); otherwise it is a stale response. */
                    if (rh.command != cmd) continue;
                    if (cmd == HSPI_CMD_WRITE_NET_REQ_CHUNK && rh.param != param) continue;
                    rx_apply_shift(n, (uint8_t)f);
                    found = true;
                    break;
                }
            }
        }
    }
    if (e != ESP_OK) {
        if (s_spi_lock) xSemaphoreGive(s_spi_lock);
        return e;
    }
    if (!found) memcpy(&rh, s_rx, sizeof(rh));

    if (out_hdr) *out_hdr = rh;
    if (rh.magic != 0xBB) {
        static int s_nosync = 0;
        if ((s_nosync++ % 100) == 0) {
            ESP_LOGW(TAG, "rx magic=0x%02X ->16->->->: %02X %02X %02X %02X %02X %02X %02X %02X | %02X %02X %02X %02X %02X %02X %02X %02X",
                     rh.magic, s_rx[0], s_rx[1], s_rx[2], s_rx[3], s_rx[4], s_rx[5], s_rx[6], s_rx[7],
                     s_rx[8], s_rx[9], s_rx[10], s_rx[11], s_rx[12], s_rx[13], s_rx[14], s_rx[15]);
        }
        if (s_spi_lock) xSemaphoreGive(s_spi_lock);
        return ESP_ERR_INVALID_RESPONSE;
    }

    size_t plen = rh.payload_len;
    if (plen > HSPI_MTU - sizeof(rh)) plen = HSPI_MTU - sizeof(rh);
    if (out_payload && out_cap) {
        size_t n = (plen < out_cap) ? plen : out_cap;
        memcpy(out_payload, s_rx + sizeof(rh), n);
        if (out_len) *out_len = n;
    } else if (out_len) {
        *out_len = plen;
    }
    if (s_spi_lock) xSemaphoreGive(s_spi_lock);
    return ESP_OK;
}

static volatile uint32_t s_dev_status = 0;

/* Fetch the raw (unpacked) stats block from the PICO. */
/* Point the PICO at a specific A2DP sink (6-byte BD address). */
esp_err_t hspi_set_bt_target(const uint8_t mac[6])
{
    if (!mac) return ESP_ERR_INVALID_ARG;
    hspi_cmd_header_t h = { 0 };
    return hspi_transact(HSPI_CMD_BT_TARGET, 0, mac, 6, &h, NULL, 0, NULL);
}

esp_err_t hspi_read_pico_stats(hspi_pico_stats_t* out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    /* hspi_transact() is synchronous: the reply to STAT2 comes back in the
     * same call, so read the payload straight out of it. */
    hspi_cmd_header_t h = { 0 };
    size_t got = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_STAT2, 0, NULL, 0, &h,
                                (uint8_t*)out, sizeof(*out), &got);
    if (e != ESP_OK) return e;
    if (got < sizeof(*out)) return ESP_ERR_INVALID_SIZE;
    if (out->magic != 0x53544132u) return ESP_ERR_INVALID_RESPONSE;
    return ESP_OK;
}

esp_err_t hspi_master_read_gnss(hspi_gnss_packet_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    hspi_cmd_header_t h = { 0 };
    size_t got = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_GNSS_READ, 0, NULL, 0, &h,
                                (uint8_t*)out, sizeof(*out), &got);
    if (e != ESP_OK) return e;
    if (got < sizeof(*out)) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

uint32_t hspi_dev_status(void) { return s_dev_status; }

esp_err_t hspi_ping(void)
{
    hspi_cmd_header_t h;
    esp_err_t e = hspi_transact(HSPI_CMD_PING, 0, NULL, 0, &h, NULL, 0, NULL);
    if (e == ESP_OK) s_dev_status = h.dev_reserved;
    return e;
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T ->->->Э->-> ->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
esp_err_t hspi_power_sync(bool standby, bool* ready_out) {
    hspi_power_req_t req = { 0 };
    req.state = (uint8_t)(standby ? 2 : 0);          /* 2=L2 ->->->->-> / 0=L0 */
    req.flags = (uint8_t)(standby ? 0x01 : 0x04);    /* bit0=->->->-> / bit2=->->-> */

    uint8_t ack_buf[sizeof(hspi_power_ack_t)] = { 0 };
    size_t  alen = 0;
    hspi_cmd_header_t h;
    esp_err_t e = hspi_transact(HSPI_CMD_WRITE_POWER, 0,
                                (const uint8_t*)&req, sizeof(req),
                                &h, ack_buf, sizeof(ack_buf), &alen);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "WRITE_POWER(%s) ->->->->->", standby ? "->->->->" : "->->->");
        return e;
    }
    if (alen >= sizeof(hspi_power_ack_t)) {
        const hspi_power_ack_t* a = (const hspi_power_ack_t*)ack_buf;
        if (ready_out) *ready_out = a->sensors_ready != 0;
        if (a->status != HSPI_PWR_OK) {
            ESP_LOGW(TAG, "PICO ->->->->->->%s->->-> status=%u ready=%u",
                     standby ? "->->->->" : "->->->", a->status, a->sensors_ready);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

esp_err_t hspi_write_io_json(const char* json) {
    if (!json) return ESP_ERR_INVALID_ARG;
    hspi_cmd_header_t h;
    esp_err_t e = ESP_OK;
    for (int attempt = 0; attempt < 3; ++attempt) {
        e = hspi_transact(HSPI_CMD_WRITE_IO, 0, (const uint8_t*)json, strlen(json),
                          &h, NULL, 0, NULL);
        if (e == ESP_OK) return ESP_OK;
        ESP_LOGW(TAG, "hspi_write_io_json 失败 (attempt=%d/3 err=%s)",
                 attempt + 1, esp_err_to_name(e));
        if (attempt < 2) vTaskDelay(pdMS_TO_TICKS(5));
    }
    return e;
}

esp_err_t hspi_write_hid_json(const char* json) {
    if (!json) return ESP_ERR_INVALID_ARG;
    hspi_cmd_header_t h;
    return hspi_transact(HSPI_CMD_WRITE_HID, 0, (const uint8_t*)json, strlen(json),
                         &h, NULL, 0, NULL);
}

esp_err_t hspi_wifi_scan(char* out_json, size_t cap) {
    if (!out_json || cap < 4) return ESP_ERR_INVALID_ARG;
    out_json[0] = '\0';
    hspi_cmd_header_t h;
    size_t n = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_WIFI_SCAN, 0, NULL, 0,
                                &h, (uint8_t*)out_json, cap - 1, &n);
    if (e != ESP_OK) return e;
    out_json[n] = '\0';

    /* PICO 非阻塞扫描：首次触发可能返回 {"aps":[],"pending":true}，随后轮询取结果 */
    for (int i = 0; i < 30 && strstr(out_json, "\"pending\":true") != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(200));
        n = 0;
        e = hspi_transact(HSPI_CMD_WIFI_SCAN, 0, NULL, 0,
                          &h, (uint8_t*)out_json, cap - 1, &n);
        if (e != ESP_OK) return e;
        out_json[n] = '\0';
    }
    if (strstr(out_json, "\"pending\":true") != NULL) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t hspi_write_cfg_json(const char* json) {
    if (!json) return ESP_ERR_INVALID_ARG;
    const size_t len = strlen(json);
    esp_err_t last_err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; ++attempt) {
        hspi_cmd_header_t h;
        uint8_t ack[8] = { 0 };
        size_t an = 0;
        last_err = hspi_transact(HSPI_CMD_WRITE_CFG, 0, (const uint8_t*)json, len,
                                 &h, ack, sizeof(ack), &an);
        if (last_err == ESP_OK) {
            if (an == 0 || ack[0] == HSPI_ACK_OK) {
                return ESP_OK;
            }
            last_err = ESP_ERR_INVALID_RESPONSE;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return last_err;
}

esp_err_t hspi_read_random(uint8_t out_32[32]) {
    if (!out_32) return ESP_ERR_INVALID_ARG;
    hspi_cmd_header_t h;
    size_t n = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_READ_RANDOM, 32, NULL, 0,
                                &h, out_32, 32, &n);
    if (e != ESP_OK) return e;
    return (n == 32) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t hspi_asr_ctrl(uint16_t op, char* out_json, size_t cap) {
    if (out_json && cap > 0) out_json[0] = '\0';
    hspi_cmd_header_t h;
    size_t n = 0;
    uint8_t dummy[8] = {0};
    esp_err_t e = hspi_transact(HSPI_CMD_ASR_CTRL, op, NULL, 0,
                                &h,
                                (out_json && cap > 1) ? (uint8_t*)out_json : dummy,
                                (out_json && cap > 1) ? (cap - 1) : sizeof(dummy),
                                &n);
    if (e != ESP_OK) return e;
    if (out_json && cap > 0) {
        size_t z = (n < cap) ? n : (cap - 1);
        out_json[z] = '\0';
    }
    return ESP_OK;
}

esp_err_t hspi_bt_ctrl(uint16_t op, const uint8_t* payload, size_t plen, char* out_json, size_t cap) {
    if (out_json && cap > 0) out_json[0] = '\0';
    hspi_cmd_header_t h;
    size_t n = 0;
    uint8_t dummy[8] = {0};
    esp_err_t e = hspi_transact(HSPI_CMD_BT_CTRL, op,
                                (payload && plen > 0) ? payload : NULL, plen,
                                &h,
                                (out_json && cap > 1) ? (uint8_t*)out_json : dummy,
                                (out_json && cap > 1) ? (cap - 1) : sizeof(dummy),
                                &n);
    if (e != ESP_OK) return e;
    if (out_json && cap > 0) {
        size_t z = (n < cap) ? n : (cap - 1);
        out_json[z] = '\0';
    }
    return ESP_OK;
}

esp_err_t hspi_asr_send_pcm(const int16_t* pcm_16k, size_t samples, uint8_t* out_ack) {
    if (!pcm_16k || samples == 0) return ESP_ERR_INVALID_ARG;
    size_t bytes = samples * sizeof(int16_t);
    if (bytes > HSPI_MTU - 16) return ESP_ERR_INVALID_SIZE;
    hspi_cmd_header_t h;
    uint8_t ack = 0;
    size_t n = 0;
    esp_err_t e = hspi_transact(HSPI_CMD_ASR_PCM, 0, (const uint8_t*)pcm_16k, bytes,
                                &h, &ack, 1, &n);
    if (out_ack) *out_ack = (n >= 1) ? ack : 0;
    return e;
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T ->->->-> GPIO ->->->-> ->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_release_gpio(void) {
    if (s_dev_fast) { spi_bus_remove_device(s_dev_fast); s_dev_fast = NULL; }
    spi_bus_remove_device(s_dev);
    spi_bus_free(CPET_HSPI_HOST);
    s_dev = NULL;
    s_ready = false;

    const gpio_num_t pins[] = { CPET_HSPI_CS_GPIO, CPET_HSPI_CLK_GPIO,
                                CPET_HSPI_MOSI_GPIO, CPET_HSPI_MISO_GPIO,
                                CPET_PICO_INT_GPIO };
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        gpio_reset_pin(pins[i]);
        gpio_set_direction(pins[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(pins[i], GPIO_FLOATING);
    }
    ESP_LOGI(TAG, "HSPI GPIO ->->->->->->->->->裨PICO ->->->->->->磩");
}

/* SAFETY: float every cross-domain pin (HSPI x4 + PICO_INT + S3_WAKE).
 * Safe to call at ANY time: no SPI bus teardown, no state assumption.
 * Call BEFORE cutting VCC_3V3_PICO (ALDO1/ALDO2 or TCA P5), otherwise
 * the S3 drives 3.3V into an unpowered PICO through its IO ESD diodes --
 * the only path that can actually damage the board.
 * S3_WAKE(GPIO21) is included because it carries an internal pull-up. */
void hspi_float_cross_domain_pins(void)
{
    const gpio_num_t pins[] = { CPET_HSPI_CS_GPIO, CPET_HSPI_CLK_GPIO,
                                CPET_HSPI_MOSI_GPIO, CPET_HSPI_MISO_GPIO,
                                CPET_PICO_INT_GPIO, CPET_S3_WAKE_GPIO };
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        gpio_reset_pin(pins[i]);
        gpio_set_direction(pins[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(pins[i], GPIO_FLOATING);
    }
}

esp_err_t hspi_restore_gpio(void) {
    return hspi_master_init();
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPICLK->->->-> PCNT ->->->->->-> SPI CLK ->->->->->->->->->->->
 * ->->->->->->-> CLK ->->->->->->->->->-> PCNT ->->->->->->->->->->->->GPIO ->->->->->->->->->->->->->->->->->->->->->
 *       ->->->->->->->->->->ü->->-> / ->->->->->-> = ->->->->->->->->->->
 * ->->->->->->->->"->->->->->->Ч"->->"-> bit ->->->->->->->->->->->->->->->"->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
#if 0 /* AGENTS.md 规则 4 禁用 HSPICLK（会占用 CLK 引脚），生产固件剥离 */
#include "driver/pulse_cnt.h"

void hspi_measure_clk(void)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPICLK FAIL reason=init\n");
        return;
    }
    pcnt_unit_config_t ucfg = { .high_limit = 30000, .low_limit = -1 };
    pcnt_unit_handle_t unit = NULL;
    if (pcnt_new_unit(&ucfg, &unit) != ESP_OK) {
        printf("@T HSPICLK FAIL reason=unit\n");
        return;
    }
    pcnt_chan_config_t ccfg = {
        .edge_gpio_num = CPET_HSPI_CLK_GPIO,
        .level_gpio_num = -1,
    };
    pcnt_channel_handle_t chan = NULL;
    if (pcnt_new_channel(unit, &ccfg, &chan) != ESP_OK) {
        printf("@T HSPICLK FAIL reason=chan\n");
        pcnt_del_unit(unit);
        return;
    }
    pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD);
    pcnt_glitch_filter_config_t fcfg = { .max_glitch_ns = 20 };
    (void)pcnt_unit_set_glitch_filter(unit, &fcfg);
    pcnt_unit_enable(unit);
    pcnt_unit_clear_count(unit);
    pcnt_unit_start(unit);

    memset(s_tx, 0, HSPI_MTU);
    hspi_cmd_header_t h = { 0 };
    h.magic = 0xAA; h.command = HSPI_CMD_PING; h.payload_len = 32;
    memcpy(s_tx, &h, sizeof(h));
    int64_t t0 = esp_timer_get_time();
    esp_err_t e = hspi_xfer_n(HSPI_MTU);
    int64_t dt = esp_timer_get_time() - t0;

    int count = 0;
    pcnt_unit_stop(unit);
    pcnt_unit_get_count(unit, &count);
    pcnt_del_channel(chan);
    pcnt_del_unit(unit);

    double freq = (dt > 0) ? ((double)count / ((double)dt / 1000000.0)) : 0;
    double expect = (double)HSPI_MTU * 8.0;
    printf("@T HSPICLK cfg_hz=%d edges=%d us=%lld measured_hz=%.0f expected_edges=%.0f ratio=%.2f err=%s\n",
           (int)CPET_HSPI_HZ, count, (long long)dt, freq, expect,
           (expect > 0) ? ((double)count / expect) : 0, esp_err_to_name(e));
}
#endif /* AGENTS.md 规则 4 禁用 HSPICLK */

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPIPROBE->->2026-11-28 ->->->->->->**->->->->->**->->->->
 *
 * ->->->->->->HSPISCAN ->->->->->"->->->->->->->->->->->->->->->->->"->->->->->->->->->->->
 *       MOSI(S3->->PICO) д->->->->->->->->-> MISO(PICO->->S3) ->->->->->->->
 *       ESP32 ->-> spi_slave_hd->->IDF ->->-> SOC_SPI_SUPPORT_SLAVE_HD_VER2
 *       ->-> S3 ->о->->->->->->->->->->->->->->->->->->->->->->->->->->->->ж->->->->->->->->->->->
 *       ->->->->->->->->->->->->"PICO ->->->->->->->->S3 ->->->->->"->->
 *
 * ->->->->->->->->->->->->->->->->->->->->->->->->->->->-> 4 MHz->->->->->->->->->->->->->->->->->->
 *   A ->->д @speed  ->-> ->-> 500->s ->-> ->-> @4MHz->->
 *         ->->->->->->->->->-> payload У->->->->->->->-> param->->->->-> magic==0xAA ->->->->->->
 *         ->->->-> param==expect -> **д->->->->**->-> speed ->->->->->->
 *   B ->->д @4MHz   ->-> ->-> 500->s ->-> ->-> @speed->->
 *         ->->->->->->->->->->->->-> 0xBB->->->->->->->-> speed ->->->->->->->-> 0xBB->->->-> 0~3 λ->->λ->->
 *         -> **->->->->->->**->-> speed ->->->->->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_probe(void)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIPROBE FAIL reason=init\n");
        return;
    }
    static const int speeds[] = { 4000000, 8000000, 10000000, 12000000, 16000000, 20000000 };
    const int payload_len = HSPI_MTU - (int)sizeof(hspi_cmd_header_t) - 8;
    static uint8_t payload[HSPI_MTU];
    for (int i = 0; i < payload_len; i++) payload[i] = (uint8_t)(i * 7);
    uint32_t sum = 0;
    for (int i = 0; i < payload_len; i++) sum = sum * 31u + payload[i];
    const uint16_t expect = (uint16_t)(sum & 0xFFFF);

    printf("@T HSPIPROBE begin mtu=%d payload=%d expect=%04X\n", HSPI_MTU, payload_len, expect);

    for (int si = 0; si < (int)(sizeof(speeds) / sizeof(speeds[0])); si++) {
        int hz = speeds[si];

        /* ->->->-> A ->->д @hz->->->-> @4MHz ->->->-> */
        if (hspi_set_clock(hz) != ESP_OK) {
            printf("@T HSPIPROBE wr speed=%d FAIL set_clock\n", hz);
        } else {
            memset(s_tx, 0, HSPI_MTU);
            hspi_cmd_header_t h = { 0 };
            h.magic = 0xAA; h.command = HSPI_CMD_PING; h.payload_len = (uint32_t)payload_len;
            memcpy(s_tx, &h, sizeof(h));
            memcpy(s_tx + sizeof(h), payload, payload_len);
            esp_err_t ew = hspi_xfer_wr_n(HSPI_MTU);
            esp_rom_delay_us(500);
            hspi_set_clock(4000000);
            memset(s_rx, 0, HSPI_MTU);
            esp_err_t er = hspi_xfer_rd_n(HSPI_MTU);
            int found = -1; uint8_t fill = 0; hspi_cmd_header_t rh = { 0 };
            for (int n = 0; n <= 3 && found < 0; n++) {
                for (int f = 0; f < (1 << n); f++) {
                    if (rx_try_shift(n, (uint8_t)f, &rh)) { found = n; fill = (uint8_t)f; break; }
                }
            }
            printf("@T HSPIPROBE wr speed=%d ok=%d ew=%s er=%s shift=%d fill=%02X param=%04X rx0=%02X,%02X,%02X,%02X\n",
                   hz, (found >= 0 && rh.param == expect) ? 1 : 0,
                   esp_err_to_name(ew), esp_err_to_name(er), found, fill, rh.param,
                   s_rx[0], s_rx[1], s_rx[2], s_rx[3]);
        }

        /* ->->->-> B ->->д @4MHz->->->-> @hz ->->->-> */
        if (hspi_set_clock(4000000) != ESP_OK) {
            printf("@T HSPIPROBE rd speed=%d FAIL set_clock\n", hz);
        } else {
            memset(s_tx, 0, HSPI_MTU);
            hspi_cmd_header_t h = { 0 };
            h.magic = 0xAA; h.command = HSPI_CMD_PING; h.payload_len = (uint32_t)payload_len;
            memcpy(s_tx, &h, sizeof(h));
            memcpy(s_tx + sizeof(h), payload, payload_len);
            esp_err_t ew = hspi_xfer_wr_n(HSPI_MTU);
            esp_rom_delay_us(500);
            if (hspi_set_clock(hz) != ESP_OK) {
                printf("@T HSPIPROBE rd speed=%d FAIL set_clock2\n", hz);
            } else {
                memset(s_rx, 0, HSPI_MTU);
                esp_err_t er = hspi_xfer_rd_n(HSPI_MTU);
                int found = -1; uint8_t fill = 0; hspi_cmd_header_t rh = { 0 };
                for (int n = 0; n <= 3 && found < 0; n++) {
                    for (int f = 0; f < (1 << n); f++) {
                        if (rx_try_shift(n, (uint8_t)f, &rh)) { found = n; fill = (uint8_t)f; break; }
                    }
                }
                printf("@T HSPIPROBE rd speed=%d magic=%d shift=%d fill=%02X ew=%s er=%s raw=%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X\n",
                       hz, found, found, fill, esp_err_to_name(ew), esp_err_to_name(er),
                       s_rx[0], s_rx[1], s_rx[2], s_rx[3], s_rx[4], s_rx[5], s_rx[6], s_rx[7]);
            }
        }
    }

    (void)hspi_set_clock(CPET_HSPI_HZ);
    printf("@T HSPIPROBE end restored_hz=%d\n", (int)CPET_HSPI_HZ);
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPIDRILL->->->->->->->->->->->->->->->->->->->->**->->->->->->->->->**->->->->->-> remove/add ->->->->->·->->
 *
 * ->->->->->->->-> `PICO PROG <secs>` ->е-> CH340X ->->->->->->->
 *   ->-> S3 ->->->л->->->->->->->->д+->->->->->->->->->->->->
 *   ->-> PICO ->->CH340X ->->->->->->->->->->->->->-> magic/cmd/len ->->->-> ->->->->->ж->**д->->->->**->->
 *     ->->->->->->->->->->->->->->->magic=0xAA ->->->->-> MOSI ->->->->->->->->->->->
 * ->->->->->->->->->->->->->->->->->->->->"д->->->->"->->"->->->->->->"->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
typedef struct { int hz; int secs; } hspi_drill_arg_t;

static void hspi_drill_task(void *arg)
{
    hspi_drill_arg_t a = *(hspi_drill_arg_t *)arg;
    free(arg);
    if (hspi_set_clock(a.hz) != ESP_OK) {
        printf("@T HSPIDRILL FAIL hz=%d reason=set_clock\n", a.hz);
        vTaskDelete(NULL);
        return;
    }
    const int payload_len = 64;
    int ok = 0, fail = 0, magic_seen = 0;
    uint8_t last0 = 0, last1 = 0;
    int64_t end = esp_timer_get_time() + (int64_t)a.secs * 1000000;
    while (esp_timer_get_time() < end) {
        memset(s_tx, 0, HSPI_MTU);
        hspi_cmd_header_t h = { 0 };
        h.magic = 0xAA; h.command = HSPI_CMD_PING; h.param = (uint16_t)(ok + fail);
        h.payload_len = (uint32_t)payload_len;
        memcpy(s_tx, &h, sizeof(h));
        for (int i = 0; i < payload_len; i++) s_tx[sizeof(h) + i] = (uint8_t)((ok + fail) * 7 + i);
        esp_err_t ew = hspi_xfer_wr_n(HSPI_MTU);
        esp_rom_delay_us(500);
        memset(s_rx, 0, HSPI_MTU);
        esp_err_t er = hspi_xfer_rd_n(HSPI_MTU);
        last0 = s_rx[0]; last1 = s_rx[1];
        bool found = false;
        if (ew == ESP_OK && er == ESP_OK) {
            for (int n = 0; n <= 3 && !found; n++)
                for (int f = 0; f < (1 << n); f++)
                    if (rx_try_shift(n, (uint8_t)f, NULL)) { found = true; break; }
        }
        if (found) { ok++; magic_seen++; } else { fail++; }
        vTaskDelay(1);          /* ->ó-> CPU->->->->->->->->->->->->->-> */
    }
    (void)hspi_set_clock(CPET_HSPI_HZ);
    printf("@T HSPIDRILL hz=%d secs=%d ok=%d fail=%d magic_seen=%d last=%02X,%02X\n",
           a.hz, a.secs, ok, fail, magic_seen, last0, last1);
    vTaskDelete(NULL);
}

void hspi_drill(int hz, int secs)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIDRILL FAIL reason=init\n");
        return;
    }
    hspi_drill_arg_t *a = (hspi_drill_arg_t *)malloc(sizeof(*a));
    if (!a) { printf("@T HSPIDRILL FAIL reason=malloc\n"); return; }
    a->hz = hz; a->secs = secs;
    printf("@T HSPIDRILL START hz=%d secs=%d\n", hz, secs);
    xTaskCreate(hspi_drill_task, "hspi_drill", 4096, a, 4, NULL);
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPIRAW <hz>->->->->->->->->->-> dump ->->->->-> 40 ->->->
 *
 * ->->->->->ж->"->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->"->->
 *   ->->->->->->->豸->->->->->->赽 hz->->->->->->->->->->->->->->д->-> PING->->->-> 500->s->->->->->->->->
 *         ->->-> 40 ->->->->->->->->->->->->-> 0xBB ->->->->->->->-> 0/1/2 ->->->->->->λλ->á->
 *         ->->->->->-> param/len/timestamp ->->->->->->->->->->"->-> 1~2 ->->->->->->"->->->->->->->->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_raw(int hz)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIRAW FAIL reason=init\n");
        return;
    }
    if (hspi_set_clock(hz) != ESP_OK) {
        printf("@T HSPIRAW FAIL hz=%d reason=set_clock\n", hz);
        (void)hspi_set_clock(CPET_HSPI_HZ);
        return;
    }
    const int payload_len = 64;
    memset(s_tx, 0, HSPI_MTU);
    hspi_cmd_header_t h = { 0 };
    h.magic = 0xAA; h.command = HSPI_CMD_PING; h.param = 0x1234;
    h.payload_len = (uint32_t)payload_len;
    memcpy(s_tx, &h, sizeof(h));
    for (int i = 0; i < payload_len; i++) s_tx[sizeof(h) + i] = (uint8_t)(0xA0 + i);

    esp_err_t ew = hspi_xfer_wr_n(HSPI_MTU);
    esp_rom_delay_us(500);
    memset(s_rx, 0, HSPI_MTU);
    esp_err_t er = hspi_xfer_rd_n(HSPI_MTU);

    uint32_t sum = 0;
    for (int i = 0; i < payload_len; i++) sum = sum * 31u + (uint8_t)(0xA0 + i);
    printf("@T HSPIRAW hz=%d ew=%s er=%s expect_sum=%04X raw=",
           hz, esp_err_to_name(ew), esp_err_to_name(er), (unsigned)(sum & 0xFFFF));
    for (int i = 0; i < 40; i++) printf("%02X%s", s_rx[i], (i == 39) ? "\n" : ",");
    (void)hspi_set_clock(CPET_HSPI_HZ);
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * SLVHD <secs>->->->-> S3 ->г-> **SPI ->->->->->spi_slave_hd append ->->->->** ->->->->->->
 *
 * ->->->->->->2026-11-28 ->->->->->
 *   ->-> S3 ->->->->->->->->PICO ->->->->->->->д->->->->MOSI->->S3->->PICO->->20MHz ->->->->->->
 *     ->->PICO ->->-> magic=0x2A/len=64 ->->->->->->->->->->->->->->λ->->->->->->->->->->->->->->MISO->->
 *     ->->->-> 8MHz ->->->->->->-> -> ->->->-> 422KB/s ->->->->->塣
 *   ->-> ->->->->->->->->->**->->->->->->->** ->->->-> PICO->->S3->->WiFi ->->->У->-> PICO ->->->->->->->->S3 ->->->->->->->
 *     ->->->->->->->->->->-> MOSI->->S3->->PICO->->->->->->/BT->->-> S3 ->->->->->->->->
 *   ->->->->->->->->->->->/->->->->->->->S3 ->->->->->->->->->-> HD append ->->->->->-> RX ->->->->->->->->
 *
 * ->->->->->GPIO46->->PICO_INT ->->->->->->-> = "S3 ->->->->->->->->->->->->->->"->->PICO ->->->->->->->->->->
 * ->->->->->->command 8bit + address 8bit + dummy 8bit + data(HSPI_MTU)
 * ->->->->payload -> 8 ->->->-> "PHASE"+hz ->->->->->->->->->λ->->->->->->->->->->->->->->->->->->λ->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
#define HSPI_HD_CMD_BITS    8
#define HSPI_HD_ADDR_BITS   8
#define HSPI_HD_DUMMY_BITS  8
#define HSPI_HD_SLOTS       4

static WORD_ALIGNED_ATTR uint8_t s_hd_rx[HSPI_HD_SLOTS][HSPI_MTU];
static spi_slave_hd_data_t s_hd_trans[HSPI_HD_SLOTS];

static void slvhd_report(const char *tag, int frames, long long bytes, int64_t us, uint32_t hz)
{
    double mbps = (us > 0) ? ((double)bytes / ((double)us / 1000000.0) / (1024.0 * 1024.0)) : 0.0;
    printf("@T SLVHD %s hz=%u frames=%d frames_ms=%lld MBps=%.2f\n",
           tag, (unsigned)hz, frames, (long long)(us / 1000), mbps);
}

/* ->->λ->->->->->->棺->->->->->->->->->->->->->->-> USB mux ->->->->->->->->->->->->->->->
 * ->->->->->->л->->->-> SLVHDSTAT ->->->->->->->-> */
typedef struct { uint32_t hz; int frames; long long bytes; int64_t us; } slvhd_phase_t;
static slvhd_phase_t s_phases[8];
static int s_nphase;

static void slvhd_record(uint32_t hz, int frames, long long bytes, int64_t us)
{
    if (s_nphase < (int)(sizeof(s_phases) / sizeof(s_phases[0]))) {
        s_phases[s_nphase].hz = hz;
        s_phases[s_nphase].frames = frames;
        s_phases[s_nphase].bytes = bytes;
        s_phases[s_nphase].us = us;
        s_nphase++;
    }
}

void hspi_slvhd_stat(void)
{
    printf("@T SLVHDSTAT n=%d\n", s_nphase);
    for (int i = 0; i < s_nphase; i++) {
        double mbps = (s_phases[i].us > 0)
                      ? ((double)s_phases[i].bytes / ((double)s_phases[i].us / 1000000.0) / (1024.0 * 1024.0))
                      : 0.0;
        printf("@T SLVHDSTAT idx=%d hz=%u frames=%d bytes=%lld us=%lld MBps=%.2f\n",
               i, (unsigned)s_phases[i].hz, s_phases[i].frames, s_phases[i].bytes,
               (long long)s_phases[i].us, mbps);
    }
}

static void hspi_slvhd_task(void *arg);

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * SLVLEG <secs>->->S3 ->-> **legacy spi_slave** ->->->->->->->->-> PICO ->->->->->->->->->У->
 *
 * ->-> SLVHD ->->->->->->->->-> spi_slave_hd->->->->->->->->->->->-> spi_slave_initialize +
 * spi_slave_transmit->->ESP32 ->->->->->->->->->->->->->->->->->-> S3 ->->->->->->->->->·->->->->
 * ->->->->->130 ->->->->-> ->->5.4 ->->->->->->->->
 *   ->-> post_setup_cb ->->->-> GPIO46 = "->->->->->"->->post_trans_cb ->->->-> = "->->->->->->->"->->
 *   ->-> ->->->->->-> **->->->->** ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
 * ->->->->->->->->->->λ->->->->->->->->->->->slave deinit ->->->->->->->->->->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
static WORD_ALIGNED_ATTR uint8_t s_slv_rx[HSPI_MTU];
static uint32_t s_slv_frames = 0;
static uint32_t s_slv_magic = 0;

static void hspi_slvleg_task(void *arg)
{
    int secs = (int)(intptr_t)arg;
    hspi_release_gpio();

    /* ->-> ->->->->->->->->->->->·->->->->->-> PICO ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
     * ->->->н->->->->->-> HSPIROLE->->->->->-> ROLE_SWAP + ->->->->->->->->->->->->->->->->->->->->-> */
    printf("@T SLVLEG DISABLED reason=unsafe_role_line_use_HSPIROLE\n");
    vTaskDelete(NULL);
    return;
#if 0 /* 死代码剥离（含不安全 GPIO46 驱动） */
    spi_bus_config_t bus = {
        .mosi_io_num     = CPET_HSPI_MOSI_GPIO,
        .miso_io_num     = CPET_HSPI_MISO_GPIO,
        .sclk_io_num     = CPET_HSPI_CLK_GPIO,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = HSPI_MTU,
    };
    spi_slave_interface_config_t slv = {
        .spics_io_num    = CPET_HSPI_CS_GPIO,
        .queue_size      = 3,
        .mode            = 0,
        /* ->->->-> post_setup_cb ->-> grant->->->->-> S3 ->->->->->->-> CS ->->->->->->->->->
         * ->->"->-> grant ->->->->->->->"->->->->->->->->->->->->->->->->->-> init ->->->->->->->->->->->-> */
    };
    esp_err_t e = spi_slave_initialize(CPET_HSPI_HOST, &bus, &slv, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) {
        printf("@T SLVLEG FAIL init=%s\n", esp_err_to_name(e));
        esp_restart();
    }
    gpio_set_level(CPET_PICO_INT_GPIO, 1);   /* S3 ->->->->->->->-> PICO ->->->->-> */
    printf("@T SLVLEG READY secs=%d grant=1\n", secs);

    int64_t end = esp_timer_get_time() + (int64_t)secs * 1000000;
    while (esp_timer_get_time() < end) {
        memset(s_slv_rx, 0, HSPI_MTU);
        spi_slave_transaction_t t = { .length = HSPI_MTU * 8, .rx_buffer = s_slv_rx };
        if (spi_slave_transmit(CPET_HSPI_HOST, &t, pdMS_TO_TICKS(300)) == ESP_OK) {
            s_slv_frames++;
            const hspi_cmd_header_t *h = (const hspi_cmd_header_t *)s_slv_rx;
            if (h->magic == 0xAA) {
                s_slv_magic++;
                if (s_slv_magic <= 3) {
                    printf("@T SLVLEG frame#%u magic=0xAA cmd=0x%02X param=%u len=%u\n",
                           (unsigned)s_slv_frames, h->command, (unsigned)h->param,
                           (unsigned)h->payload_len);
                }
            }
        }
    }
    printf("@T SLVLEG total frames=%u magic=%u\n", (unsigned)s_slv_frames, (unsigned)s_slv_magic);
    gpio_set_level(CPET_PICO_INT_GPIO, 0);
    printf("@T SLVLEG rebooting_to_restore_master\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
#endif
}

void hspi_slvleg(int secs)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T SLVLEG FAIL reason=master_init\n");
        return;
    }
    printf("@T SLVLEG START secs=%d\n", secs);
    if (xTaskCreate(hspi_slvleg_task, "hspi_slvleg", 6144, (void *)(intptr_t)secs, 5, NULL) != pdPASS) {
        printf("@T SLVLEG FAIL reason=task\n");
    }
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * ->->->->->->->->S3 ->->->->MASTER -> SLAVE
 *
 * Э->飨->-> PICO ->-> app_main ->-> boot ->ж->->->->->->->
 *   ->-> S3 ->-> hspi_role_enter_slave()->->ж->->->->->->->->->->->->-> legacy ->->->->->->-> GPIO46 ->->->->->grant->->->->
 *   ->-> PICO ->->->->λ->-> boot->->->->->-> IO4=->-> -> ->->->->->->->->->->->->д->->->->->->
 *   ->-> ->->->->->->-> S3 ->-> hspi_role_exit_slave()->->->-> grant ->-> ->->->->-> ->-> ->->->->->->->->->
 * ->->->->л->->->->-> ->-> PICO ->->->-> 1.5s + ->->->->->->-> 0.2s->->->->->->"->->->->->->->->->->"->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
/* ->->->->->->->->->->->->->->->->->->->->->->->->->->->->·-> ROLE_SWAP ->->->-> */
#if 0 /* 生产安全：严禁把 S3 GPIO46 (CPET_PICO_INT_GPIO) 配成 OUTPUT，保障 PICO IO4 -> S3 GPIO46 100% 单向纯输入 */
static volatile bool s_role_line_output = false;
bool role_line_wait_released(uint32_t low_ms_needed, uint32_t timeout_ms);
void role_line_config_output(void);
void role_line_status(int* level, int* drive_cap, int* is_output);

static volatile bool s_role_slave_run = false;
static volatile uint32_t s_role_total = 0;
static volatile uint32_t s_role_magic = 0;

static void hspi_role_slave_task(void *arg)
{
    (void)arg;
    while (s_role_slave_run) {
        memset(s_slv_rx, 0, HSPI_MTU);
        spi_slave_transaction_t t = { .length = HSPI_MTU * 8, .rx_buffer = s_slv_rx };
        if (spi_slave_transmit(CPET_HSPI_HOST, &t, pdMS_TO_TICKS(50)) == ESP_OK) {
            s_role_total++;
            const hspi_cmd_header_t *h = (const hspi_cmd_header_t *)s_slv_rx;
            if (h->magic == 0xAA) s_role_magic++;
        }
    }
    vTaskDelete(NULL);
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * ->->->->->->PICO IO4 <-> S3 GPIO46->->->->->->->->-> ->->->-> ->->->->->->->->->->->->->
 *
 * ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->-> 10k ->->->->->->R38->->->->->->->->->->->->->->->->->->->
 * ->->·->->->->->->->->->-> mA->->->д->->->->->->->->->->->->->
 *   ->-> PICO ->->-> ROLE_SWAP ->->->->->->->->->->->->->->->-> 50ms->->->->->г->->->->->->->->->->->
 *   ->-> S3 ->->->->->->->"->->->-> 30ms ->->"->->->->->->->->->->->->-> <1ms->->->->->->->->->У->->->->
 *     ->->->->->->->-> GPIO46 ->г->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
 *   ->-> ->->->->->->->->->->->->->->->->->->-> GPIO_DRIVE_CAP_0->->-> 5mA->->->->->->->->->->->->->->->->
 *
 * ->-> ->κ->->->->->/->->->->->->->->->->->->->->-> CPET_PICO_INT_GPIO->->->->->->->->
 *      ->-> ->->->->-> role_line_wait_released() ->->->->鷵->->->->->
 *      ->-> ->-> role_line_config_output() ->->->->->->->->->->->->->->->->->-> CAP_0->->->->
 *    ->->->->->->о->->->->->->-> 05_runs/check_int_guard.py ->->->->->Υ->->->÷->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
bool role_line_wait_released(uint32_t low_ms_needed, uint32_t timeout_ms)
{
    int low_ms = 0;
    int64_t t0 = esp_timer_get_time();
    while (esp_timer_get_time() - t0 < (int64_t)timeout_ms * 1000) {
        if (gpio_get_level(CPET_PICO_INT_GPIO) == 0) {
            low_ms += 2;
            if ((uint32_t)low_ms >= low_ms_needed) return true;
        } else {
            low_ms = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return false;
}

void role_line_config_output(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << CPET_PICO_INT_GPIO,
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    /* ->->->->->->->->->->->->->->->->->м->->->->->->->->->->->->->->->->->->->->->->->->->Χ */
    gpio_set_drive_capability(CPET_PICO_INT_GPIO, GPIO_DRIVE_CAP_0);
    gpio_set_level(CPET_PICO_INT_GPIO, 0);
    s_role_line_output = true;
}

/* ->-> CLI ->->->->->->->->->->->-> / ->->->->->-> / ->->->->->->->->-> */
void role_line_status(int* level, int* drive_cap, int* is_output)
{
    gpio_drive_cap_t cap = GPIO_DRIVE_CAP_0;
    gpio_get_drive_capability(CPET_PICO_INT_GPIO, &cap);
    if (level) *level = gpio_get_level(CPET_PICO_INT_GPIO);
    if (drive_cap) *drive_cap = (int)cap;
    if (is_output) *is_output = s_role_line_output ? 1 : 0;
}

/* ->ó->->->->->->->->->->->->->->-> PICO ->->->-> ROLE_SWAP->->->д->->->->->->->->
 * PICO ->->->->->->->->->->->->->->г->->->->->->->->->->->->->->->->->->->->->->->->->->->-> PICO->->
 * ->->->->->->->->"->->->->->-> boot ->->->->->->->->->"->->->->->->->->->->130 ->->->->-> ->->5.11->->->-> */
static esp_err_t hspi_send_role_swap(void)
{
    memset(s_tx, 0, HSPI_MTU);
    hspi_cmd_header_t h = { 0 };
    h.magic       = 0xAA;
    h.command     = HSPI_CMD_ROLE_SWAP;
    h.payload_len = 0;
    memcpy(s_tx, &h, sizeof(h));
    return hspi_xfer_wr_n(HSPI_MTU);
}
#endif /* 生产禁止 GPIO46 OUTPUT / ROLE_SWAP */

/* ->->->->->->->->-> = 16B ->(cmd=HSPI_CMD_AUDIO) + PCM->->->д->->->->->->
 * ->->->÷->->->audio_chain.c->->->-> 44.1k ->->->->->->->->->->PICO ->-> 64KB ->->->λ->->->->->->->->->->->-> */
int hspi_actual_hz(void)
{
    int hz = 0;
    if (s_dev) spi_device_get_actual_freq(s_dev, &hz);
    return hz;
}

esp_err_t hspi_audio_send(const void* pcm, uint32_t len)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    /* ->->->->->->->->->PICO ->->->->->->"->->->->->->->"->->->->->->->->->->->->->->->->->->
     * ->->->->->->->->->->->->->->->->->->->->-> DMA ->->->->->->->**->->->->->->->->**->->->->
     * ->->->->->->->->->->->м->->->->->->->->->->->->->->->->->->->->->->->-> 20ms ->->->->->
     * ->->->->->->->->->->->-> 73KB/s->->->->->->-> 176KB/s->->->-> */
    if (!hspi_wait_ready(20000)) { s_audio_tx_fail++; return ESP_ERR_TIMEOUT; }

    const uint32_t cap = HSPI_MTU - (uint32_t)sizeof(hspi_cmd_header_t);
    if (len > cap) len = cap;
    if (s_spi_lock) xSemaphoreTake(s_spi_lock, portMAX_DELAY);
    memset(s_tx, 0, HSPI_MTU);
    hspi_cmd_header_t h = { 0 };
    h.magic       = 0xAA;
    h.command     = HSPI_CMD_AUDIO;
    h.payload_len = len;
    memcpy(s_tx, &h, sizeof(h));
    memcpy(s_tx + sizeof(h), pcm, len);
    int64_t tx0 = esp_timer_get_time();
    esp_err_t e = hspi_xfer_wr_n(HSPI_MTU);
    g_hspi_xfer_us += (uint32_t)(esp_timer_get_time() - tx0);
    if (s_spi_lock) xSemaphoreGive(s_spi_lock);
    if (e == ESP_OK) s_audio_tx_ok++; else s_audio_tx_fail++;
    return e;
}

/* 播放时把音频通道提到 20MHz：SPI 占空比 17% -> 7%，DMA/中断时间减半 */
esp_err_t hspi_audio_clock(int hz)
{
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    return hspi_set_clock(hz);
}

void hspi_audio_stats(uint32_t* ok, uint32_t* fail)
{
    if (ok) *ok = s_audio_tx_ok;
    if (fail) *fail = s_audio_tx_fail;
}

#if 0 /* 生产禁止 hspi_role_enter_slave / hspi_role_exit_slave 驱动 GPIO46 输出 */
esp_err_t hspi_role_enter_slave(void)
{
    if (s_ready) {
        esp_err_t e = hspi_send_role_swap();
        printf("@T HSPIROLE roleswap_sent=%s\n", esp_err_to_name(e));

        /* ->->->-> ->->->->->->PICO IO4 <-> S3 GPIO46->->->->->->-> ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
         * ->->->->->->->->->->->->->->->->->->->->->->->->->-> S3 ->-> PICO ->->->->->->->->->->->->->->->
         * ->->->γ->"->->->->->->->->->->"->->->->->->->->->->->->->->д->->->->->->->->
         * ->->->->->PICO ->->-> ROLE_SWAP ->->->->-> IO4 ->->->->->->->->-> 50ms->->->->->г->->->->->
         * S3 ->->->->->->->->"->->->-> 30ms ->->"->->->->->->->->->->->->-> <1ms->->->->->->->->->У->->->
         * ->->-> 30ms ->->->-> PICO ->-> 50ms ->->->->->->->->->->->->->->->->-> GPIO46 ->г->->->->->->
         * ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->-> */
        if (!role_line_wait_released(30, 2000)) {
            printf("@T HSPIROLE ABORT reason=pico_not_released\n");
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(30));      /* ->->->-> PICO ->-> 50ms ->->->->->-> */
        hspi_release_gpio();
    }
    /* ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->-> */
    if (!role_line_wait_released(30, 1500)) {
        printf("@T ROLELINE ABORT reason=pico_not_released\n");
        return ESP_ERR_TIMEOUT;
    }
    role_line_config_output();

    spi_bus_config_t bus = {
        .mosi_io_num     = CPET_HSPI_MOSI_GPIO,
        .miso_io_num     = CPET_HSPI_MISO_GPIO,
        .sclk_io_num     = CPET_HSPI_CLK_GPIO,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = HSPI_MTU,
    };
    spi_slave_interface_config_t slv = {
        .spics_io_num = CPET_HSPI_CS_GPIO,
        .queue_size   = 3,
        .mode         = 0,
    };
    esp_err_t e = spi_slave_initialize(CPET_HSPI_HOST, &bus, &slv, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) return e;

    s_role_total = 0;
    s_role_magic = 0;
    s_role_slave_run = true;
    if (xTaskCreate(hspi_role_slave_task, "hspi_role_slv", 4096, NULL, 5, NULL) != pdPASS) {
        s_role_slave_run = false;
        spi_slave_free(CPET_HSPI_HOST);
        return ESP_ERR_NO_MEM;
    }
    gpio_set_level(CPET_PICO_INT_GPIO, 1);   /* grant->->PICO ->->->->->->->->->->-> */
    return ESP_OK;
}

void hspi_role_exit_slave(void)
{
    /* ->->->->-> grant ->-> 120ms ->->->->->->->->-> PICO ->->->->->->->->->->->->->->->"->->"->->
     * ->->->->->->->->->->->->->->->-> grant ->->->->->->->->->->->->->->->->->->Σ->->-> */
    gpio_set_level(CPET_PICO_INT_GPIO, 0);
    s_role_slave_run = false;
    vTaskDelay(pdMS_TO_TICKS(120));
    spi_slave_free(CPET_HSPI_HOST);
    vTaskDelay(pdMS_TO_TICKS(120));
    esp_err_t e = hspi_master_init();
    printf("@T HSPIROLE exit master_init=%s total=%u magic=%u\n",
           esp_err_to_name(e), (unsigned)s_role_total, (unsigned)s_role_magic);
}

uint32_t hspi_role_magic_count(void) { return s_role_magic; }
#endif /* 生产禁止 hspi_role_enter_slave / hspi_role_exit_slave */

void hspi_slvhd(int secs)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T SLVHD FAIL reason=master_init\n");
        return;
    }
    printf("@T SLVHD START secs=%d\n", secs);
    if (xTaskCreate(hspi_slvhd_task, "hspi_slvhd", 6144, (void *)(intptr_t)secs, 5, NULL) != pdPASS) {
        printf("@T SLVHD FAIL reason=task\n");
    }
}

static void hspi_slvhd_task(void *arg)
{
    int secs = (int)(intptr_t)arg;
    /* ->->->->->->->->->->->->GPIO ->->->->->->裩->->->->->->->->->->->->->-> */
    hspi_release_gpio();

    spi_bus_config_t bus = {
        .mosi_io_num     = CPET_HSPI_MOSI_GPIO,
        .miso_io_num     = CPET_HSPI_MISO_GPIO,
        .sclk_io_num     = CPET_HSPI_CLK_GPIO,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = HSPI_MTU + 16,
    };
    spi_slave_hd_slot_config_t cfg = { 0 };
    cfg.spics_io_num = CPET_HSPI_CS_GPIO;
    cfg.mode         = 0;
    /* ->-> segment ->->->->spi_slave_hd_queue_trans->->->->append ->->->-> S3 ->->->->->->->->
     * ->->-> 1 ->-> RX ->->->->->->->->->->->-> 3 ->->->->->-> "Wait until the DMA finishes its
     * transaction"->->->->->->->->->->á-> */
    cfg.flags        = 0;
    cfg.command_bits = HSPI_HD_CMD_BITS;
    cfg.address_bits = HSPI_HD_ADDR_BITS;
    cfg.dummy_bits   = HSPI_HD_DUMMY_BITS;
    cfg.queue_size   = HSPI_HD_SLOTS;
    cfg.dma_chan     = SPI_DMA_CH_AUTO;

    esp_err_t e = spi_slave_hd_init(CPET_HSPI_HOST, &bus, &cfg);
    if (e != ESP_OK) {
        printf("@T SLVHD FAIL init=%s\n", esp_err_to_name(e));
        (void)hspi_master_init();
        return;
    }

    int appended = 0;
    for (int i = 0; i < HSPI_HD_SLOTS; i++) {
        memset(s_hd_rx[i], 0, HSPI_MTU);
        s_hd_trans[i].data = s_hd_rx[i];
        s_hd_trans[i].len  = HSPI_MTU;
        if (spi_slave_hd_queue_trans(CPET_HSPI_HOST, SPI_SLAVE_CHAN_RX, &s_hd_trans[i], pdMS_TO_TICKS(1000)) == ESP_OK) {
            appended++;
        }
    }
    printf("@T SLVHD READY queued=%d mtu=%d secs=%d\n", appended, HSPI_MTU, secs);

    /* ->->->->->->->->->->->·->->->->->-> PICO ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->
     * ->->->н->->->->->->-> HSPIROLE->->->->->-> ROLE_SWAP + ->->->->->->-> + ->->->->->->->-> */
    printf("@T SLVHD DISABLED reason=unsafe_role_line_use_HSPIROLE\n");
    vTaskDelete(NULL);
    return;
#if 0 /* 死代码剥离（含不安全 GPIO46 驱动） */
    int frames = 0; long long bytes = 0;
    uint32_t phase_hz = 0; int pframes = 0; long long pbytes = 0; int64_t pstart = esp_timer_get_time();
    int64_t end = esp_timer_get_time() + (int64_t)secs * 1000000;
    bool first_dumped = false;

    while (esp_timer_get_time() < end) {
        spi_slave_hd_data_t *ret = NULL;
        esp_err_t g = spi_slave_hd_get_trans_res(CPET_HSPI_HOST, SPI_SLAVE_CHAN_RX, &ret,
                                                 pdMS_TO_TICKS(500));
        if (g != ESP_OK || !ret) continue;

        if (!first_dumped && ret->trans_len >= 16) {
            first_dumped = true;
            printf("@T SLVHD first len=%u data=", (unsigned)ret->trans_len);
            for (int i = 0; i < 16; i++) printf("%02X%s", ret->data[i], (i == 15) ? "\n" : ",");
        }
        frames++;
        bytes += (long long)ret->trans_len;

        /* ->->λ->->->->->->"PHASE" + hz->->С->->->->->
         * ->->-> HD ->-> dummy ->->λ->->->->->->->->->-> payload ->->-> 1 ->->->->->->
         * ->->->->->->->->->->->->->->->-> data[0] ->-> data[1]->-> */
        int off = -1;
        if (ret->trans_len >= 10) {
            if (ret->data[0] == 'P' && ret->data[1] == 'H' && ret->data[2] == 'A' &&
                ret->data[3] == 'S' && ret->data[4] == 'E') {
                off = 0;
            } else if (ret->data[1] == 'P' && ret->data[2] == 'H' && ret->data[3] == 'A' &&
                       ret->data[4] == 'S' && ret->data[5] == 'E') {
                off = 1;
            }
        }
        if (off >= 0) {
            uint32_t hz = (uint32_t)ret->data[off + 5] | ((uint32_t)ret->data[off + 6] << 8) |
                          ((uint32_t)ret->data[off + 7] << 16) | ((uint32_t)ret->data[off + 8] << 24);
            if (phase_hz != 0) {
                int64_t us = esp_timer_get_time() - pstart;
                slvhd_report("phase", pframes, pbytes, us, phase_hz);
                slvhd_record(phase_hz, pframes, pbytes, us);
            }
            printf("@T SLVHD marker off=%d hz=%u\n", off, (unsigned)hz);
            phase_hz = hz; pframes = 0; pbytes = 0; pstart = esp_timer_get_time();
        } else {
            pframes++;
            pbytes += (long long)ret->trans_len;
        }

        ret->len = HSPI_MTU;
        if (spi_slave_hd_queue_trans(CPET_HSPI_HOST, SPI_SLAVE_CHAN_RX, ret, pdMS_TO_TICKS(1000)) != ESP_OK) {
            printf("@T SLVHD WARN requeue_failed\n");
        }
    }
    if (phase_hz != 0) {
        int64_t us = esp_timer_get_time() - pstart;
        slvhd_report("phase", pframes, pbytes, us, phase_hz);
        slvhd_record(phase_hz, pframes, pbytes, us);
    }
    slvhd_report("total", frames, bytes, (int64_t)secs * 1000000, 0);

    gpio_set_level(CPET_PICO_INT_GPIO, 0);
    /* ->->->spi_slave_hd_deinit() ->->->й->->->->->->->->->->->->->->->->->->-> host->->->->->
     * spi_bus_initialize() ->-> ESP_ERR_INVALID_STATE->->->->-> HSPI FAIL
     * reason=master_init_failed->->->->->->->->->->->->"->->->->->->->->"->->->->->->->->->->->->->->->λ->->
     * ->->->->->->->->->->->->->->->->->-> */
    printf("@T SLVHD rebooting_to_restore_master\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
    vTaskDelete(NULL);
#endif
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * ->->->->д->->->->2026-11-28 ->->->->->->->->->->
 *
 * ->->·->->->->->->д->->->-> 20MHz ->->->->->->->->->->-> 2 λ->->->->->->->->->-> 1 ->->->->->->->->->->
 * ->->->->->-> 8MHz ->->->->->->->->->->->->->->->->
 *   ->-> ->-> s_dev_fast(20MHz) ->-> 1+12+payload ->->->->
 *   ->-> ->->->->->->->->->->->->->PICO_INT ->->->->->->->->-> 5ms ->->->->->->->
 *   ->-> ->-> s_dev(8MHz) ->->-> 32 ->->->С ACK->->magic/cmd/У->->->/->->->->->->->
 * ->->->->->->->->->->->->->->-> 2048+2048 ->->->-> 2049+32->->->->д->->->->->-> 2.5 ->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
esp_err_t hspi_fast_transact(uint8_t cmd, uint16_t param,
                             const uint8_t* payload, size_t payload_len,
                             hspi_cmd_header_t* out_hdr)
{
    if (!s_ready || !s_dev_fast) return ESP_ERR_INVALID_STATE;
    if (payload_len > HSPI_MTU - 1 - sizeof(hspi_cmd_header_t)) return ESP_ERR_INVALID_SIZE;

    static WORD_ALIGNED_ATTR uint8_t tx[HSPI_MTU + 8];
    memset(tx, 0, sizeof(tx));
    tx[0] = 0x00;                       /* ->->->->->20MHz ->->->->->->->->->-> 2 λ->->-> */
    hspi_cmd_header_t h = { 0 };
    h.magic       = 0xAA;
    h.command     = cmd;
    h.param       = param;
    h.payload_len = (uint32_t)payload_len;
    h.timestamp   = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    memcpy(tx + 1, &h, sizeof(h));
    if (payload_len && payload) memcpy(tx + 1 + sizeof(h), payload, payload_len);
    const size_t nbytes = 1 + sizeof(h) + payload_len;

    spi_transaction_t wt = { .length = (uint32_t)nbytes * 8, .tx_buffer = tx };
    esp_err_t e = spi_device_polling_transmit(s_dev_fast, &wt);
    if (e != ESP_OK) return e;

    /* ->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->->-> ACK */
    if (!hspi_wait_ready(20000)) {
        esp_rom_delay_us(200);
    }

    static WORD_ALIGNED_ATTR uint8_t ack[32];
    memset(ack, 0, sizeof(ack));
    spi_transaction_t rt = {
        .length    = sizeof(ack) * 8,
        .rxlength  = sizeof(ack) * 8,
        .rx_buffer = ack,
    };
    e = spi_device_polling_transmit(s_dev, &rt);
    if (e != ESP_OK) return e;

    /* ->->->-> s_rx ->->->->λ->->->->->8MHz ->->-> 1 bit ->->->-> */
    memset(s_rx, 0, HSPI_MTU);
    memcpy(s_rx, ack, sizeof(ack));
    int found = -1;
    for (int n = 0; n <= 3 && found < 0; n++) {
        for (int f = 0; f < (1 << n); f++) {
            if (rx_try_shift(n, (uint8_t)f, out_hdr)) { found = n; break; }
        }
    }
    return (found >= 0) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

/* ->->->->·->->->->->->->->->->->-> 2036B */
void hspi_fast_bench(int rounds)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIFAST FAIL reason=init\n");
        return;
    }
    if (!s_dev_fast) {
        printf("@T HSPIFAST FAIL reason=no_fast_device\n");
        return;
    }
    /* 1 ->->->->->-> + 12 ->->->-> + payload ->->->-> 2048 = HSPI_MTU->->
     * ->->->->->->->->->-> MTU->->->->->->->->->->->->->->->->->->->->->-> */
    const int payload_len = HSPI_MTU - 1 - (int)sizeof(hspi_cmd_header_t);
    static uint8_t payload[HSPI_MTU];
    for (int i = 0; i < payload_len; i++) payload[i] = (uint8_t)(i * 7 + 3);
    uint32_t sum = 0;
    for (int i = 0; i < payload_len; i++) sum = sum * 31u + payload[i];
    const uint16_t expect = (uint16_t)(sum & 0xFFFF);

    int ok = 0, fail = 0;
    int64_t t0 = esp_timer_get_time();
    for (int r = 0; r < rounds; r++) {
        hspi_cmd_header_t rh = { 0 };
        esp_err_t e = hspi_fast_transact(HSPI_CMD_PING, (uint16_t)r, payload, payload_len, &rh);
        if (e == ESP_OK && rh.magic == 0xBB && rh.param == expect) ok++;
        else fail++;
    }
    int64_t dt = esp_timer_get_time() - t0;
    double sec = (dt > 0) ? ((double)dt / 1000000.0) : 1.0;
    printf("@T HSPIFAST rounds=%d ok=%d fail=%d payload=%d ms=%lld app_KBps=%.1f\n",
           rounds, ok, fail, payload_len, (long long)(dt / 1000),
           (double)ok * payload_len / sec / 1024.0);
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPIPUSH->->**->->->->->->->-> + ->->->ε->->->**->->д->->->-> 20MHz ->->->->->->÷->->->
 *
 * ->->->->->->->"->->->->->->-> ACK"->->->->->->->-> 8MHz ->->->->->->->->->->->->->->->->->->->->->->->->->->
 * remove/add device->->->->->->-> CS ->->->->->->-> device ->->->->->->->->·->->->->->->130 ->->->->->->->
 * ->->->->"->->"->->->->->->->->->Σ->
 *   ->-> ->е-> 20MHz->->
 *   ->-> ->->->-> frames ->->->->-> 1 ->->->->->-> + 12 ->->->-> + 2031 ->->->->->->->->->->->-> 2048->->->->
 *      header.param = ->->->->->
 *   ->-> ->л-> 8MHz->->->->->->->->->-> PING->->->->->->-> timestamp ->->->"->->->->->->->->->->->->->->"
 *      ->->PICO ->-> s_last_seq->->->-> bringup_pico_main.cpp->->->->
 *   ->-> ->->-> == frames-1 -> ->->->->->->->->
 * ->->-> 2048B@20MHz ->-> 0.82ms -> ->->->->->->->-> 2.4MB/s->->->->->->->-> frames ->->С->->->->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_push_bench(int frames, int rounds, int hz, int mode)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPIPUSH FAIL reason=init\n");
        return;
    }
    if (frames < 1) frames = 1;
    if (frames > 4000) frames = 4000;
    if (rounds < 1) rounds = 1;
    if (hz < 4000000 || hz > 80000000) hz = CPET_HSPI_FAST_HZ;

    const int payload_len = HSPI_MTU - 1 - (int)sizeof(hspi_cmd_header_t);
    static WORD_ALIGNED_ATTR uint8_t tx[HSPI_MTU];
    memset(tx, 0, sizeof(tx));
    tx[0] = 0x00;                        /* ->->-> */
    for (int i = 0; i < payload_len; i++) tx[1 + sizeof(hspi_cmd_header_t) + i] = (uint8_t)(i * 5 + 1);

    /* ->д->->->->NO_DUMMY ->->->->->->->->->-> dummy ->->->->->->->->->->->->-> GPIO ->->->->->->->->->->->->->->->->
     * HALFDUPLEX ->-> cs_ena_pretrans ->->Ч->->->->->->-> CS ->->->->->->->
     * mode ->->->->->-> A/B->->0=->->-> 1=NO_DUMMY 2=NO_DUMMY|HALFDUPLEX|pretrans 3=HALFDUPLEX|pretrans */
    uint32_t flags = 0;
    uint16_t pre = 0;
    switch (mode) {
        case 0: flags = 0; break;
        case 1: flags = SPI_DEVICE_NO_DUMMY; break;
        case 3: flags = SPI_DEVICE_HALFDUPLEX; pre = 4; break;
        case 2:
        default: flags = SPI_DEVICE_NO_DUMMY | SPI_DEVICE_HALFDUPLEX; pre = 4; break;
    }
    if (hspi_set_clock_ex(hz, flags, pre) != ESP_OK) {
        printf("@T HSPIPUSH FAIL reason=clock hz=%d\n", hz);
        (void)hspi_set_clock(CPET_HSPI_HZ);
        return;
    }
    int actual_khz = 0;
    (void)spi_device_get_actual_freq(s_dev, &actual_khz);

    int64_t t0 = esp_timer_get_time();
    int tx_err = 0;
    int wait_to = 0;
    esp_err_t tx_err_code = ESP_OK;
    for (int r = 0; r < rounds; r++) {
        for (int i = 0; i < frames; i++) {
            hspi_cmd_header_t h = { 0 };
            h.magic = 0xAA; h.command = HSPI_CMD_WRITE_IO;
            h.param = (uint16_t)((r == 0) ? i : (i + 1));   /* ->->->->->->->->->->->->->-> */
            h.payload_len = (uint32_t)payload_len;
            memcpy(tx + 1, &h, sizeof(h));
            /* ->->->->->->->->->->->->->->->->->->->->->->->->->->
             *   ->-> ->-> PICO_INT ->->-> = ->->->->->->->->->->->->->->->->->->->->->->->->->->->->
             *      ->->->->->->->->->->->->->->е->->->->->->->->->->->->->->->->->->->->->->
             *   ->-> ->->->->->->-> = ->->->->->->->->->->->->-> DMA ->->á->
             * ->->->->->->->->->->->->->->->-> 64 ->->->-> 44 ->->->->->->->->->->->->->->->->->->-> 100%->-> */
            /* 20ms ->->->->->PICO ->->->->->->->->->->->-> ISR ->->->->->->->->->->-> 1~5ms->->
             * ->->-> 2ms ->->->->->->->->->г->"->->->->->->->"->->->->->->->->-> */
            for (int t = 0; t < 4000; t++) {
                if (gpio_get_level(CPET_PICO_INT_GPIO) == 0) break;
                esp_rom_delay_us(5);
            }
            if (!hspi_wait_ready(20000)) wait_to++;
            spi_transaction_t t = { .length = HSPI_MTU * 8, .tx_buffer = tx };
            esp_err_t te = spi_device_polling_transmit(s_dev, &t);
            if (te != ESP_OK) {
                if (!tx_err) tx_err_code = te;
                tx_err++;
            }
        }
    }
    int64_t dt = esp_timer_get_time() - t0;
    if (tx_err) {
        printf("@T HSPIPUSH WARN tx_err=%d first=%s\n", tx_err, esp_err_to_name(tx_err_code));
    }
    if (wait_to) {
        printf("@T HSPIPUSH WARN wait_timeout=%d\n", wait_to);
    }
    (void)hspi_set_clock(CPET_HSPI_HZ);

    /* ->->->-> 8MHz -> remove/add ->->->->->->->-> CS ->->->->->->->->->->->->->->"->->->->->->->"->->
     * ->->->->->->-> PING ->->->->->->->->->->->->->->->->->->->->-> PING->->PICO ->->-> WRITE_IO ->->->->->->->->->->-> */
    hspi_cmd_header_t flush = { 0 };
    (void)hspi_transact(HSPI_CMD_PING, 0, NULL, 0, &flush, NULL, 0, NULL);

    /* ->->->->->->->-> PING->->->->-> timestamp = ->->->->->->->->->->->->->->->
     * ->->-> payload = ->->->->->->->->->->->->->->-> 16 ->->->->PICO ->-> s_push_raw->->->-> */
    uint8_t view[16] = { 0 };
    size_t vlen = 0;
    hspi_cmd_header_t rh = { 0 };
    esp_err_t e = hspi_transact(HSPI_CMD_PING, 0, NULL, 0, &rh, view, sizeof(view), &vlen);
    long long bytes = (long long)frames * rounds * HSPI_MTU;
    double sec = (dt > 0) ? ((double)dt / 1000000.0) : 1.0;
    int last_seq = (e == ESP_OK) ? (int)rh.timestamp : -1;
    int expect_last = (rounds > 1) ? frames : (frames - 1);
    printf("@T HSPIPUSH frames=%d rounds=%d hz=%d actual=%dkHz bytes=%lld ms=%lld MBps=%.2f last_seq=%d expect=%d ack=%s\n",
           frames, rounds, hz, actual_khz, bytes, (long long)(dt / 1000),
           (double)bytes / sec / (1024.0 * 1024.0), last_seq, expect_last, esp_err_to_name(e));
    printf("@T HSPIPUSH picoview len=%u rx_cnt=%u push_cnt=%u view=", (unsigned)vlen,
           (unsigned)(rh.dev_reserved & 0xFFFF), (unsigned)(rh.dev_reserved >> 16));
    for (int i = 0; i < 16; i++) printf("%02X%s", view[i], (i == 15) ? "\n" : ",");
}

/* ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T
 * HSPITX <frames>->->**->-> legacy 8MHz ->->->->->->->->**->-> WRITE_IO ->->->->->->-> A/B->->
 * ->->->->->->-> PICO ->->"WRITE_IO + ->->-> + ->->->->->->"->->->->->->->->->->->->->->->->->
 *       ->->->->->->Χ->->->-> HSPIPUSH ->-> device flags->->NO_DUMMY / HALFDUPLEX / pretrans->->->->
 * ->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T->T */
void hspi_tx_bench(int frames)
{
    if (!s_ready && hspi_master_init() != ESP_OK) {
        printf("@T HSPITX FAIL reason=init\n");
        return;
    }
    if (frames < 1) frames = 1;
    if (frames > 2000) frames = 2000;
    static uint8_t payload[64];
    for (int i = 0; i < (int)sizeof(payload); i++) payload[i] = (uint8_t)(i + 0x40);
    int ok = 0, fail = 0;
    for (int i = 0; i < frames; i++) {
        hspi_cmd_header_t rh = { 0 };
        esp_err_t e = hspi_transact(HSPI_CMD_WRITE_IO, (uint16_t)i, payload, sizeof(payload),
                                    &rh, NULL, 0, NULL);
        if (e == ESP_OK) ok++; else fail++;
    }
    uint8_t view[16] = { 0 };
    size_t vlen = 0;
    hspi_cmd_header_t rh = { 0 };
    esp_err_t e = hspi_transact(HSPI_CMD_PING, 0, NULL, 0, &rh, view, sizeof(view), &vlen);
    printf("@T HSPITX frames=%d ok=%d fail=%d last_seq=%d rx_cnt=%u push_cnt=%u ack=%s\n",
           frames, ok, fail, (int)rh.timestamp, (unsigned)(rh.dev_reserved & 0xFFFF),
           (unsigned)(rh.dev_reserved >> 16), esp_err_to_name(e));
    printf("@T HSPITX picoview len=%u view=", (unsigned)vlen);
    for (int i = 0; i < 16; i++) printf("%02X%s", view[i], (i == 15) ? "\n" : ",");
}