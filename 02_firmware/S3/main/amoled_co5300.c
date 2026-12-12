/**
 * @file amoled_co5300.c
 * @brief CO5300 AMOLED 真 4 线 QSPI 40MHz 异步双缓冲 DMA 驱动实现（ESP-IDF 5.5）
 *
 * 架构要点：
 *   1. 底层全部走已真机实测点亮的 `esp_lcd_panel_io_spi`（32-bit QSPI 操作码 +
 *      quad_mode=true + 40MHz + trans_queue_depth=4）与 `esp_lcd_new_panel_co5300`；
 *   2. 两块内部 DMA RAM 乒乓条带（首选 410×32×2 = 26,240 B × 2 = 52,480 B ≤ 53 KB，
 *      降级 410×20×2 × 2 = 32,800 B），配合 IRAM `on_color_trans_done` 回调释放
 *      FreeRTOS 计数信号量 `s_slot_sem`，实现 CPU RGB565 LE->BE 打包与 SPI2 QSPI DMA
 *      发送的真流水线并行重叠；
 *   3. 所有 DMA 等待均通过 `xSemaphoreTake()` 阻塞让出 CPU，绝不自旋忙等，保障 5ms
 *      蓝牙音频推流任务实时抢占；
 *   4. 保持现有对外 C API 100% 兼容，不破坏 CO5300 偶数坐标对齐、SLPIN/SLPOUT 硬时序
 *      及 `power_mgr` 跨域防倒灌浮空逻辑。
 */
#include "amoled_co5300.h"
#include "cpet_pins.h"
#include "pmic_tg28.h"

#include <stdatomic.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_co5300.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char* TAG = "AMOLED";

/* QSPI 32-bit 操作码（与官方 esp_lcd_co5300_spi.c 一致） */
#define AMOLED_QSPI_OP_WRITE_CMD   0x02u
#define AMOLED_QSPI_OP_WRITE_COLOR 0x32u

/* QSPI 总线单次最大传输字节数：410×80×2 = 65,600 B（实测安全值，不爆 DMA priv buffer） */
#define AMOLED_MAX_TRANSFER_SZ     ((int)(AMOLED_W * 80 * sizeof(uint16_t)))
#define AMOLED_TRANS_QUEUE_DEPTH   4

/* 双缓冲内部 DMA 乒乓条带尺寸（优先 64 行，按剩余内部 DMA 余量安全逐级降级防 OOM） */
#define AMOLED_PING_ROWS_PRIMARY   64u   /* 410×64×2 = 52,480 B/块，双缓冲 104,960 B（8 带/帧） */
#define AMOLED_PING_ROWS_FALLBACK1 48u   /* 410×48×2 = 39,360 B/块，双缓冲 78,720 B（11 带/帧） */
#define AMOLED_PING_ROWS_FALLBACK2 32u   /* 410×32×2 = 26,240 B/块，双缓冲 52,480 B（16 带/帧） */
#define AMOLED_PING_ROWS_FALLBACK  20u   /* 410×20×2 = 16,400 B/块，双缓冲 32,800 B */
#define AMOLED_PING_ROWS_MIN       16u   /* 单块兜底 13,120 B */
#define AMOLED_DMA_RESERVE_BYTES   (48u * 1024u) /* 分配双缓冲后仍为其他外设预留 ≥48KB 内部 DMA */
#define AMOLED_DMA_WAIT_MS         100u  /* 单次条带 DMA 最长等待（正常 52KB@40MHz ≈ 2.6ms） */

/* ── GOLDEN 真机实测点亮的 CO5300 初始化序列（请勿随意改动顺序） ── */
static const co5300_lcd_init_cmd_t s_vendor_init[] = {
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0x11, (uint8_t[]){0x00}, 0, 120},   /* SLPOUT 必须最先 + >=120ms */
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0},     /* RGB565 */
    {0x53, (uint8_t[]){0x20}, 1, 0},     /* BCTRL */
    {0x63, (uint8_t[]){0xFF}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x00, 0x01, 0xBF}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0x6F}, 4, 0},
    {0x29, (uint8_t[]){0x00}, 0, 60},    /* DISPON + >=60ms */
    {0x51, (uint8_t[]){0xFF}, 1, 0},     /* 亮度必须在 DISPON 之后 */
    {0x58, (uint8_t[]){0x07}, 1, 10},
};

/* ── 驱动内部状态 ── */
static esp_lcd_panel_io_handle_t s_io = NULL;
static esp_lcd_panel_handle_t    s_panel = NULL;
static bool     s_bus_inited = false;
static bool     s_ready = false;

static uint8_t* s_ping_buf[2] = { NULL, NULL };
static uint8_t  s_buf_count = 0;        /* 2 = 双缓冲真异步乒乓；1 = 单缓冲降级 */
static size_t   s_buf_cap_px = 0;       /* 单块容量（像素数） */
static uint16_t s_buf_rows = 0;         /* 单块等效全宽行数 */
static uint32_t s_ping_idx = 0;         /* 跨异步推屏保持 FIFO 乒乓索引递增 */

static SemaphoreHandle_t s_slot_sem = NULL;   /* 计数信号量：可用 DMA 槽数量 */
static SemaphoreHandle_t s_idle_sem = NULL;   /* 二值信号量：所有在途 DMA 排空 */
static SemaphoreHandle_t s_te_sem   = NULL;   /* 二值信号量：TE (GPIO5) 上升沿同步 */
static atomic_int        s_in_flight = ATOMIC_VAR_INIT(0);
static atomic_uint_fast32_t s_te_edges = ATOMIC_VAR_INIT(0);
static uint32_t          s_te_hz        = 0;
static int64_t           s_te_stat_t0   = 0;
static bool              s_te_isr_added = false;
static bool              s_sleeping     = false;
static volatile bool     s_te_alive     = true;
static volatile uint8_t  s_te_timeouts  = 0;
static int64_t           s_te_reprobe_us = 0;

#define AMOLED_TE_MAX_WAIT_MS      25u   /* TE 等待上限 <= 25ms（实测 52~59Hz 周期 16.9~19.2ms，18ms 会误超时） */
#define AMOLED_TE_TIMEOUT_STREAK   5u    /* 连续超时 >=5 次则自动旁路 TE 等待，免每帧白等 */
#define AMOLED_TE_REPROBE_US       2000000LL
/* cpet_pins.h 中 CPET_LCD_DEF_HZ=50MHz 与 CPET_LCD_MAX_HZ 顶格相等；默认降回 40MHz 保留时序余量 */
#define AMOLED_BOOT_QSPI_HZ        40000000u

static uint32_t          s_qspi_hz      = AMOLED_BOOT_QSPI_HZ;
static uint16_t          s_stesl_line   = CO5300_STESL_SCANLINE;

static void amoled_update_te_hz(int64_t now_us)
{
    if (s_te_stat_t0 == 0 || now_us <= s_te_stat_t0) {
        s_te_stat_t0 = now_us;
        return;
    }
    const int64_t elapsed_us = now_us - s_te_stat_t0;
    if (elapsed_us >= 2000000LL) {
        const uint32_t edges = (uint32_t)atomic_exchange_explicit(&s_te_edges, 0u, memory_order_acq_rel);
        s_te_hz = (uint32_t)(((uint64_t)edges * 1000000ULL) / (uint64_t)elapsed_us);
        s_te_stat_t0 = now_us;
    }
}

static void amoled_te_stats_reset(void)
{
    atomic_store_explicit(&s_te_edges, 0u, memory_order_release);
    s_te_hz         = 0;
    s_te_stat_t0    = esp_timer_get_time();
    s_te_alive      = true;
    s_te_timeouts   = 0;
    s_te_reprobe_us = 0;
    if (s_te_sem != NULL) {
        (void)xSemaphoreTake(s_te_sem, 0);
    }
}

static void IRAM_ATTR amoled_te_isr(void* arg)
{
    (void)arg;
    BaseType_t woken = pdFALSE;
    atomic_fetch_add_explicit(&s_te_edges, 1u, memory_order_relaxed);
    s_te_alive = true;
    s_te_timeouts = 0;
    if (s_te_sem != NULL) {
        xSemaphoreGiveFromISR(s_te_sem, &woken);
    }
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

/* 统计 */
static uint32_t s_stat_frames = 0;
static uint32_t s_stat_last_us = 0;
static uint32_t s_stat_bands = 0;

/* ── IRAM 异步 DMA 完成 ISR 回调 ── */
static bool IRAM_ATTR amoled_on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                                 esp_lcd_panel_io_event_data_t* edata,
                                                 void* user_ctx)
{
    (void)panel_io;
    (void)edata;
    (void)user_ctx;

    BaseType_t woken = pdFALSE;
    if (atomic_load_explicit(&s_in_flight, memory_order_acquire) > 0) {
        int prev = atomic_fetch_sub_explicit(&s_in_flight, 1, memory_order_acq_rel);
        if (prev <= 1 && s_idle_sem != NULL) {
            xSemaphoreGiveFromISR(s_idle_sem, &woken);
        }
    }
    if (s_slot_sem != NULL) {
        xSemaphoreGiveFromISR(s_slot_sem, &woken);
    }
    return woken == pdTRUE;
}

/* 等待所有在途 QSPI DMA 传输完成（阻塞让出 CPU，绝不自旋忙等） */
static void amoled_wait_idle(void)
{
    if (s_idle_sem == NULL) return;
    while (atomic_load_explicit(&s_in_flight, memory_order_acquire) > 0) {
        if (xSemaphoreTake(s_idle_sem, pdMS_TO_TICKS(AMOLED_DMA_WAIT_MS)) != pdTRUE) {
            /* 超时保护：防止异常情况下永久阻塞 */
            ESP_LOGW(TAG, "DMA wait_idle timeout (in_flight=%d)",
                     atomic_load_explicit(&s_in_flight, memory_order_relaxed));
            atomic_store_explicit(&s_in_flight, 0, memory_order_release);
            if (s_slot_sem != NULL) {
                for (uint8_t i = 0; i < s_buf_count; ++i) {
                    (void)xSemaphoreGive(s_slot_sem);
                }
            }
            break;
        }
    }
}

/* ── 32-bit 加速 RGB565 LE -> BE 字节序转换拷贝（一次处理 2 像素） ── */
static inline void amoled_pack_rgb565_be(uint8_t* dst, const uint16_t* src, size_t count)
{
    size_t i = 0;
    if (((uintptr_t)dst & 3u) == 0u && ((uintptr_t)src & 3u) == 0u) {
        uint32_t* d32 = (uint32_t*)dst;
        const uint32_t* s32 = (const uint32_t*)src;
        const size_t pairs = count >> 1;
        for (size_t p = 0; p < pairs; ++p) {
            const uint32_t v = s32[p];
            d32[p] = ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8);
        }
        i = pairs << 1;
    }
    for (; i < count; ++i) {
        const uint16_t v = src[i];
        dst[i * 2u]      = (uint8_t)(v >> 8);
        dst[i * 2u + 1u] = (uint8_t)(v & 0xFFu);
    }
}

/* ── 底层 32-bit QSPI 命令封装（发送命令前先排空在途 DMA） ── */
static inline int amoled_qspi_cmd_code(uint8_t cmd)
{
    return (int)((AMOLED_QSPI_OP_WRITE_CMD << 24) | ((uint32_t)cmd << 8));
}

static esp_err_t amoled_cmd_data(uint8_t cmd, const uint8_t* data, size_t n)
{
    if (!s_io) return ESP_ERR_INVALID_STATE;
    amoled_wait_idle();
    return esp_lcd_panel_io_tx_param(s_io, amoled_qspi_cmd_code(cmd), data, n);
}

static esp_err_t amoled_cmd(uint8_t cmd)
{
    return amoled_cmd_data(cmd, NULL, 0);
}

/* ── 分配双内部 DMA 乒乓条带（64->48->32->20 行双缓冲，预留内部 DMA 余量防 OOM） ── */
static esp_err_t amoled_alloc_dma_buffers(void)
{
    if (s_buf_count > 0 && s_ping_buf[0] != NULL) return ESP_OK;

    const uint32_t kDmaCaps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint16_t tiers[4] = {
        AMOLED_PING_ROWS_PRIMARY,
        AMOLED_PING_ROWS_FALLBACK1,
        AMOLED_PING_ROWS_FALLBACK2,
        AMOLED_PING_ROWS_FALLBACK,
    };

    for (size_t t = 0; t < 4; ++t) {
        const size_t px = (size_t)AMOLED_W * tiers[t];
        const size_t bytes = px * sizeof(uint16_t);
        const size_t free_dma = heap_caps_get_free_size(kDmaCaps);
        /* 64/48 行需在分配后仍保留 >=48KB 内部 DMA 给其他外设；32/20 行无条件尝试 */
        if (tiers[t] > AMOLED_PING_ROWS_FALLBACK2 &&
            free_dma < (bytes * 2u + AMOLED_DMA_RESERVE_BYTES)) {
            continue;
        }
        uint8_t* b0 = (uint8_t*)heap_caps_malloc(bytes, kDmaCaps);
        uint8_t* b1 = b0 ? (uint8_t*)heap_caps_malloc(bytes, kDmaCaps) : NULL;
        if (b0 && b1) {
            s_ping_buf[0] = b0;
            s_ping_buf[1] = b1;
            s_buf_count = 2;
            s_buf_cap_px = px;
            s_buf_rows = tiers[t];
            ESP_LOGI(TAG, "DMA 乒乓条带: %u 行×2 (%u B/块, 余内部DMA=%u B)",
                     (unsigned)tiers[t], (unsigned)bytes,
                     (unsigned)heap_caps_get_free_size(kDmaCaps));
            return ESP_OK;
        }
        if (b0) heap_caps_free(b0);
        if (b1) heap_caps_free(b1);
    }

    /* 最终兜底：单块内部 DMA */
    const size_t px = (size_t)AMOLED_W * AMOLED_PING_ROWS_MIN;
    uint8_t* b0 = (uint8_t*)heap_caps_malloc(px * sizeof(uint16_t), kDmaCaps);
    if (!b0) return ESP_ERR_NO_MEM;
    s_ping_buf[0] = b0;
    s_ping_buf[1] = NULL;
    s_buf_count = 1;
    s_buf_cap_px = px;
    s_buf_rows = AMOLED_PING_ROWS_MIN;
    return ESP_OK;
}

static void amoled_free_panel_objects(void)
{
    amoled_wait_idle();
    if (s_panel) {
        esp_lcd_panel_del(s_panel);
        s_panel = NULL;
    }
    if (s_io) {
        esp_lcd_panel_io_del(s_io);
        s_io = NULL;
    }
    if (s_bus_inited) {
        spi_bus_free(CPET_LCD_QSPI_HOST);
        s_bus_inited = false;
    }
    s_ready = false;
}

/* ══════════════ 初始化 ══════════════ */
esp_err_t amoled_init(void)
{
    if (s_ready) return ESP_OK;

    /* TE 脚为输入（GPIO5 上升沿中断，V-Blank 同步防撕裂） */
    if (s_te_sem == NULL) {
        s_te_sem = xSemaphoreCreateBinary();
    }
    gpio_reset_pin(CPET_LCD_TE_GPIO);
    gpio_config_t te = {
        .pin_bit_mask = 1ULL << CPET_LCD_TE_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type    = GPIO_INTR_POSEDGE,
    };
    gpio_config(&te);
    if (s_te_sem != NULL && !s_te_isr_added) {
        esp_err_t isr_err = gpio_install_isr_service(0);
        if (isr_err == ESP_OK || isr_err == ESP_ERR_INVALID_STATE) {
            if (gpio_isr_handler_add(CPET_LCD_TE_GPIO, amoled_te_isr, NULL) == ESP_OK) {
                s_te_isr_added = true;
            }
        }
    }
    if (s_te_isr_added) {
        (void)gpio_intr_enable(CPET_LCD_TE_GPIO);
    }

    /* 1) 分配双内部 DMA 乒乓条带 */
    esp_err_t e = amoled_alloc_dma_buffers();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "内部 DMA 缓冲分配失败: %s", esp_err_to_name(e));
        return e;
    }

    /* 2) 创建同步信号量（阻塞等待让出 CPU，绝不自旋忙等） */
    if (s_slot_sem == NULL) {
        s_slot_sem = xSemaphoreCreateCounting(s_buf_count, s_buf_count);
    }
    if (s_idle_sem == NULL) {
        s_idle_sem = xSemaphoreCreateBinary();
    }
    if (s_slot_sem == NULL || s_idle_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }
    atomic_store_explicit(&s_in_flight, 0, memory_order_release);
    atomic_store_explicit(&s_te_edges, 0u, memory_order_release);
    s_te_hz = 0;
    s_te_stat_t0 = esp_timer_get_time();

    /* 3) 初始化 SPI2 4 线 QSPI 总线 */
    spi_bus_config_t buscfg = {
        .sclk_io_num     = CPET_LCD_CLK_GPIO,
        .data0_io_num    = CPET_LCD_SIO0_GPIO,
        .data1_io_num    = CPET_LCD_SIO1_GPIO,
        .data2_io_num    = CPET_LCD_SIO2_GPIO,
        .data3_io_num    = CPET_LCD_SIO3_GPIO,
        .max_transfer_sz = AMOLED_MAX_TRANSFER_SZ,
    };
    e = spi_bus_initialize(CPET_LCD_QSPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "QSPI 总线初始化失败: %s", esp_err_to_name(e));
        return e;
    }
    s_bus_inited = true;

    /* 4) 创建 4 线 QSPI panel IO（默认 40MHz 留 10MHz SI 余量 + trans_queue_depth=4 + IRAM 异步回调） */
    s_qspi_hz = AMOLED_BOOT_QSPI_HZ;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num         = CPET_LCD_CS_GPIO,
        .dc_gpio_num         = -1,
        .spi_mode            = 0,
        .pclk_hz             = (int)s_qspi_hz,   /* 40MHz（CPET_LCD_MAX_HZ 上限 50MHz） */
        .trans_queue_depth   = AMOLED_TRANS_QUEUE_DEPTH,
        .lcd_cmd_bits        = 32,
        .lcd_param_bits      = 8,
        .on_color_trans_done = amoled_on_color_trans_done,
        .user_ctx            = NULL,
        .flags = { .quad_mode = true },
    };
    e = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)CPET_LCD_QSPI_HOST, &io_cfg, &s_io);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "panel IO 创建失败: %s", esp_err_to_name(e));
        amoled_free_panel_objects();
        return e;
    }

    /* 5) 创建 CO5300 panel 对象（携带 GOLDEN 真机实测初始化序列） */
    co5300_vendor_config_t vcfg = {
        .init_cmds      = s_vendor_init,
        .init_cmds_size = (uint16_t)(sizeof(s_vendor_init) / sizeof(s_vendor_init[0])),
        .flags = { .use_qspi_interface = 1 },
    };
    esp_lcd_panel_dev_config_t pcfg = {
        .reset_gpio_num = -1,                     /* rev A3 面板 RST 为纯 RC，无 GPIO */
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config  = &vcfg,
    };
    e = esp_lcd_new_panel_co5300(s_io, &pcfg, &s_panel);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "new_panel_co5300 失败: %s", esp_err_to_name(e));
        amoled_free_panel_objects();
        return e;
    }

    s_ready = true;
    ESP_LOGI(TAG, "CO5300 QSPI %luMHz %dx%d 就绪 | 内部 DMA %ux(%u行=%uB) queue=%d",
             (unsigned long)(s_qspi_hz / 1000000u), AMOLED_W, AMOLED_H,
             (unsigned)s_buf_count, (unsigned)s_buf_rows,
             (unsigned)(s_buf_cap_px * 2u), AMOLED_TRANS_QUEUE_DEPTH);
    return ESP_OK;
}

bool amoled_ready(void) { return s_ready && s_panel != NULL && s_io != NULL; }

/* ══════════════ 电源 / 复位 ══════════════ */
/* 屏 VCI_EN(FPC 24) 由 PMIC ALDO4 驱动；跨域防倒灌浮空由 power_mgr 在断电前负责 */
esp_err_t amoled_power(bool on) { return tg28_set_rail(TG28_RAIL_PANEL_EN, on); }

static esp_err_t amoled_quiesce_and_swreset(void)
{
    /* 若此前经历 esp_restart() 软重启，ALDO4 未断电且面板无硬件 RST 引脚：
     * 先切回 User Command Page 0 并下发 DISPOFF/SLPIN 让屏幕退出唤醒扫描态，
     * 再执行 SWRESET 并补足 >=140ms（官方 esp_lcd_panel_reset 仅等 80ms，
     * CO5300 从唤醒态 SWRESET 需要 >=120ms，否则紧随的 SLPOUT 会被吞掉导致 te_hz=0）。 */
    const uint8_t page0 = 0x00;
    (void)amoled_cmd_data(0xFE, &page0, 1);
    (void)amoled_cmd(CO5300_DISPOFF);
    vTaskDelay(pdMS_TO_TICKS(10));
    (void)amoled_cmd(CO5300_SLPIN);
    vTaskDelay(pdMS_TO_TICKS(10));

    esp_err_t e = esp_lcd_panel_reset(s_panel);
    if (e != ESP_OK) return e;
    vTaskDelay(pdMS_TO_TICKS(60));
    return ESP_OK;
}

esp_err_t amoled_reset(void)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    amoled_wait_idle();
    /* rev A3 无硬复位脚：走 DISPOFF/SLPIN + esp_lcd_panel_reset(80ms) + 60ms = >=140ms SWRESET */
    return amoled_quiesce_and_swreset();
}

static void amoled_apply_te_sync(void)
{
    /* 切回 UCS 用户命令页 (0xFE=0x00) 并开启 0x35 TEON(M=0)。
     * 默认 s_stesl_line==0 时不写非零 0x44（板 1 实测 0x44=251 放在 0x35 前会令 TE 停振）；
     * 仅当人工通过诊断命令设定 s_stesl_line>0 时，在 0x35 TEON 之后附带下发 0x44 扫描线号。 */
    const uint8_t page0 = 0x00;
    const uint8_t te_mode = 0x00;
    (void)amoled_cmd_data(0xFE, &page0, 1);
    (void)amoled_cmd_data(CO5300_TEON, &te_mode, 1);
    if (s_stesl_line > 0u) {
        const uint8_t stesl[2] = {
            (uint8_t)((s_stesl_line >> 8) & 0xFFu),
            (uint8_t)(s_stesl_line & 0xFFu),
        };
        (void)amoled_cmd_data(CO5300_STESL, stesl, sizeof(stesl));
    }
}

esp_err_t amoled_diag_set_te_scanline(uint16_t scanline)
{
    if (scanline >= AMOLED_H) return ESP_ERR_INVALID_ARG;
    s_stesl_line = scanline;
    if (!amoled_ready() || s_sleeping) return ESP_OK;

    amoled_wait_idle();
    const uint8_t page0 = 0x00;
    const uint8_t te_mode = 0x00;
    const uint8_t stesl[2] = {
        (uint8_t)((scanline >> 8) & 0xFFu),
        (uint8_t)(scanline & 0xFFu),
    };
    esp_err_t e = amoled_cmd_data(0xFE, &page0, 1);
    if (scanline == 0u) {
        /* 显式清零 0x44，恢复纯 V-Blank TEON(0x35=0x00) */
        e |= amoled_cmd_data(CO5300_STESL, stesl, sizeof(stesl));
        e |= amoled_cmd_data(CO5300_TEON, &te_mode, 1);
    } else {
        e |= amoled_cmd_data(CO5300_TEON, &te_mode, 1);
        e |= amoled_cmd_data(CO5300_STESL, stesl, sizeof(stesl));
    }
    amoled_te_stats_reset();
    ESP_LOGI(TAG, "诊断设置 STESL=%u -> %s", (unsigned)scanline, esp_err_to_name(e));
    return e;
}

uint16_t amoled_diag_get_te_scanline(void) { return s_stesl_line; }
uint32_t amoled_diag_get_qspi_hz(void)     { return s_qspi_hz; }

esp_err_t amoled_init_sequence(void)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    amoled_wait_idle();

    esp_err_t e = amoled_quiesce_and_swreset();
    if (e != ESP_OK) return e;
    e = esp_lcd_panel_init(s_panel);
    if (e != ESP_OK) return e;
    e = esp_lcd_panel_set_gap(s_panel, AMOLED_X_GAP, AMOLED_Y_GAP);
    if (e != ESP_OK) return e;
    e = esp_lcd_panel_disp_on_off(s_panel, true);
    if (e != ESP_OK) return e;

    /* 使能 0x35 TEON（默认 STESL=0 不写非零 0x44），并在之后重置 TE 统计基准 */
    amoled_apply_te_sync();
    s_sleeping = false;
    amoled_te_stats_reset();

    /* 初始亮度 0xCC（80%），后续由 hal_panel_backlight() 控制 */
    uint8_t br = 0xCC;
    (void)amoled_cmd_data(CO5300_WRDISBV, &br, 1);

    ESP_LOGI(TAG, "CO5300 GOLDEN 初始化序列完成 (gap=%d,%d QSPI %luMHz 异步双缓冲 TE=%s STESL=%u)",
             AMOLED_X_GAP, AMOLED_Y_GAP, (unsigned long)(s_qspi_hz / 1000000u),
             s_te_isr_added ? "ON" : "POLL", (unsigned)s_stesl_line);
    return ESP_OK;
}

bool amoled_wait_te(uint32_t timeout_ms)
{
    if (!amoled_ready() || s_sleeping || s_te_sem == NULL || !s_te_isr_added) {
        return false;
    }
    const int64_t now_us = esp_timer_get_time();
    amoled_update_te_hz(now_us);
    if (!s_te_alive) {
        if (now_us < s_te_reprobe_us) {
            return false;
        }
        /* 旁路窗到期自愈：若期间零 TE 边沿，重下发 0xFE=0x00 / 0x44 STESL / 0x35 TEON */
        if (atomic_load_explicit(&s_te_edges, memory_order_relaxed) == 0u) {
            amoled_apply_te_sync();
            s_te_stat_t0 = esp_timer_get_time();
        }
    }
    if (timeout_ms == 0u || timeout_ms > AMOLED_TE_MAX_WAIT_MS) {
        timeout_ms = AMOLED_TE_MAX_WAIT_MS;
    }
    /* 清除历史残留信号量，阻塞等待下一帧 TE 上升沿（带 <=25ms 超时保护） */
    (void)xSemaphoreTake(s_te_sem, 0);
    if (xSemaphoreTake(s_te_sem, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
        s_te_alive = true;
        s_te_timeouts = 0;
        return true;
    }
    if (s_te_timeouts < 255u) {
        s_te_timeouts++;
    }
    if (s_te_timeouts >= AMOLED_TE_TIMEOUT_STREAK) {
        if (s_te_alive) {
            ESP_LOGW(TAG, "TE 连续超时 %u 次，自动旁路 2s (te_hz=%lu)",
                     (unsigned)s_te_timeouts, (unsigned long)s_te_hz);
        }
        s_te_alive = false;
        s_te_reprobe_us = esp_timer_get_time() + AMOLED_TE_REPROBE_US;
    }
    return false;
}

uint32_t amoled_get_te_hz(void)
{
    amoled_update_te_hz(esp_timer_get_time());
    return s_te_hz;
}

/* ══════════════ 背光亮度 ══════════════ */
esp_err_t amoled_set_brightness(uint8_t level)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    /* CO5300 0x51 Write Display Brightness：0x00~0xFF（0=最暗非关屏） */
    return amoled_cmd_data(CO5300_WRDISBV, &level, 1);
}

/* ══════════════ 省电（严格遵守 SLPIN/SLPOUT 硬时序） ══════════════ */
esp_err_t amoled_sleep(bool sleep)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    amoled_wait_idle();
    if (sleep) {
        s_sleeping = true;
        s_te_timeouts = 0;
        (void)amoled_cmd(CO5300_DISPOFF);
        vTaskDelay(pdMS_TO_TICKS(10));
        esp_err_t e = amoled_cmd(CO5300_SLPIN);
        ESP_LOGI(TAG, "SLPIN（保留 VCI_EN/ALDO4）");
        return e;
    }
    esp_err_t e = amoled_cmd(CO5300_SLPOUT);
    vTaskDelay(pdMS_TO_TICKS(130));            /* 硬性时序：>=120ms */
    e |= amoled_cmd(CO5300_DISPON);
    vTaskDelay(pdMS_TO_TICKS(70));             /* 硬性时序：>=60ms */
    amoled_apply_te_sync();
    s_sleeping = false;
    amoled_te_stats_reset();
    ESP_LOGI(TAG, "SLPOUT + DISPON + TEON (STESL=%u 已等 130ms / 70ms)",
             (unsigned)s_stesl_line);
    return e;
}

/* ══════════════ 校准透传 ══════════════ */
esp_err_t amoled_raw_cmd(uint8_t cmd)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    return amoled_cmd(cmd);
}

esp_err_t amoled_raw_cmd_data(uint8_t cmd, const uint8_t* data, size_t n)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    return amoled_cmd_data(cmd, data, n);
}

/* ══════════════ 绘图基元 ══════════════ */
esp_err_t amoled_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    /* CO5300 2A/2B 偶数对齐（闭区间：起点偶数，终点奇数） */
    x0 = (uint16_t)(x0 & ~1u);
    y0 = (uint16_t)(y0 & ~1u);
    x1 = (uint16_t)(x1 | 1u);
    y1 = (uint16_t)(y1 | 1u);
    if (x1 >= AMOLED_W) x1 = AMOLED_W - 1;
    if (y1 >= AMOLED_H) y1 = AMOLED_H - 1;

    const uint16_t px0 = (uint16_t)(x0 + AMOLED_X_GAP);
    const uint16_t px1 = (uint16_t)(x1 + AMOLED_X_GAP);
    const uint16_t py0 = (uint16_t)(y0 + AMOLED_Y_GAP);
    const uint16_t py1 = (uint16_t)(y1 + AMOLED_Y_GAP);
    const uint8_t cs[4] = { (uint8_t)(px0 >> 8), (uint8_t)px0, (uint8_t)(px1 >> 8), (uint8_t)px1 };
    const uint8_t rs[4] = { (uint8_t)(py0 >> 8), (uint8_t)py0, (uint8_t)(py1 >> 8), (uint8_t)py1 };
    esp_err_t e = amoled_cmd_data(CO5300_CASET, cs, 4);
    return (e == ESP_OK) ? amoled_cmd_data(CO5300_RASET, rs, 4) : e;
}

esp_err_t amoled_fill(uint16_t rgb565, size_t pixels)
{
    if (!amoled_ready() || pixels == 0) return ESP_ERR_INVALID_STATE;
    if (!s_ping_buf[0] || s_buf_cap_px == 0) return ESP_ERR_NO_MEM;

    amoled_wait_idle();
    const uint8_t hi = (uint8_t)(rgb565 >> 8);
    const uint8_t lo = (uint8_t)(rgb565 & 0xFFu);
    const size_t fill_px = (pixels < s_buf_cap_px) ? pixels : s_buf_cap_px;
    for (size_t i = 0; i < fill_px; ++i) {
        s_ping_buf[0][i * 2u]      = hi;
        s_ping_buf[0][i * 2u + 1u] = lo;
    }

    const int color_cmd = (int)((AMOLED_QSPI_OP_WRITE_COLOR << 24) | ((uint32_t)CO5300_RAMWR << 8));
    size_t rem = pixels;
    while (rem > 0) {
        const size_t chunk = (rem > s_buf_cap_px) ? s_buf_cap_px : rem;
        if (xSemaphoreTake(s_slot_sem, pdMS_TO_TICKS(AMOLED_DMA_WAIT_MS)) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        atomic_fetch_add_explicit(&s_in_flight, 1, memory_order_acq_rel);
        esp_err_t e = esp_lcd_panel_io_tx_color(s_io, color_cmd, s_ping_buf[0], chunk * 2u);
        if (e != ESP_OK) {
            atomic_fetch_sub_explicit(&s_in_flight, 1, memory_order_acq_rel);
            (void)xSemaphoreGive(s_slot_sem);
            return e;
        }
        amoled_wait_idle();
        rem -= chunk;
    }
    return ESP_OK;
}

esp_err_t amoled_draw_bitmap(const uint16_t* px, size_t n)
{
    if (!amoled_ready() || !px) return ESP_ERR_INVALID_ARG;
    if (n == 0) return ESP_OK;

    const int color_cmd = (int)((AMOLED_QSPI_OP_WRITE_COLOR << 24) | ((uint32_t)CO5300_RAMWR << 8));
    uint32_t idx = 0;
    size_t rem = n;
    while (rem > 0) {
        const size_t chunk = (rem > s_buf_cap_px) ? s_buf_cap_px : rem;
        if (xSemaphoreTake(s_slot_sem, pdMS_TO_TICKS(AMOLED_DMA_WAIT_MS)) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        uint8_t* dst = s_ping_buf[idx % s_buf_count];
        amoled_pack_rgb565_be(dst, px, chunk);
        atomic_fetch_add_explicit(&s_in_flight, 1, memory_order_acq_rel);
        esp_err_t e = esp_lcd_panel_io_tx_color(s_io, color_cmd, dst, chunk * 2u);
        if (e != ESP_OK) {
            atomic_fetch_sub_explicit(&s_in_flight, 1, memory_order_acq_rel);
            (void)xSemaphoreGive(s_slot_sem);
            amoled_wait_idle();
            return e;
        }
        px += chunk;
        rem -= chunk;
        idx++;
    }
    amoled_wait_idle();
    return ESP_OK;
}

/**
 * @brief 真 4 线 QSPI 40MHz 异步双缓冲 DMA 乒乓推屏（核心热路径）。
 *
 * 流水线机制：
 *   - 将待推矩形按最多 `max_rows`（偶数行，单带 <= 26,240 B）分带；
 *   - CPU 拿到空闲槽 `s_ping_buf[band & 1]` 后立即执行 32-bit 加速 RGB565 LE->BE 打包，
 *     与此同时 SPI2 DMA 正在后台发送上一条带 `s_ping_buf[(band ^ 1)]`；
 *   - 槽位满时通过 `xSemaphoreTake(s_slot_sem, ...)` 阻塞让出 CPU，绝不自旋忙等，
 *     保证 5ms 蓝牙音频推流任务无饥饿；
 *   - 严格保证每带发送给 CO5300 的 `2A/2B` 窗口起点偶数、终点偶数（开区间）。
 */
void amoled_flush_wait(void)
{
    amoled_wait_idle();
}

static esp_err_t amoled_draw_bitmap_strided_impl(const uint16_t* px, size_t stride,
                                                 uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                                 bool wait_idle_after)
{
    if (!amoled_ready() || !px) return ESP_ERR_INVALID_ARG;
    if (w == 0 || h == 0 || stride < w) return ESP_ERR_INVALID_ARG;
    if ((uint32_t)x + w > AMOLED_W || (uint32_t)y + h > AMOLED_H) return ESP_ERR_INVALID_ARG;

    /* CO5300 2A/2B 偶数对齐检查（hal_bridge 已对画布脏区偶对齐；此处做防御性兜底） */
    if (x & 1u) {
        if (w <= 1u) return ESP_ERR_INVALID_ARG;
        x++;
        px += 1;
        w--;
    }
    if (y & 1u) {
        if (h <= 1u) return ESP_ERR_INVALID_ARG;
        y++;
        px += stride;
        h--;
    }
    if (w & 1u) w--;
    if (h & 1u) h--;
    if (w == 0 || h == 0) return ESP_OK;

    const int64_t t0 = esp_timer_get_time();

    /* 整块区域只发一次 CASET(2A)/RASET(2B)，后续条带用 2C + 3C(RAMWRC) 连续写，消除 30 次轮询停顿 */
    esp_err_t err = amoled_set_window(x, y, (uint16_t)(x + w - 1u), (uint16_t)(y + h - 1u));
    if (err != ESP_OK) {
        return err;
    }

    const int cmd_ramwr  = (int)((AMOLED_QSPI_OP_WRITE_COLOR << 24) | ((uint32_t)CO5300_RAMWR  << 8));
    const int cmd_ramwrc = (int)((AMOLED_QSPI_OP_WRITE_COLOR << 24) | ((uint32_t)CO5300_RAMWRC << 8));

    /* 计算每带最大行数：保证为偶数，且不超出单块内部 DMA 容量 */
    size_t max_rows = s_buf_cap_px / w;
    if (max_rows > 64u) max_rows = 64u;
    max_rows &= ~1u;
    if (max_rows < 2u) max_rows = 2u;

    uint32_t band_idx = 0;
    uint16_t row = 0;

    while (row < h) {
        uint16_t batch_rows = (uint16_t)(h - row);
        if (batch_rows > max_rows) {
            batch_rows = (uint16_t)max_rows;
        }
        /* 中间条带必须是偶数行，确保下一带 y 起点也是偶数 */
        if (batch_rows > 2u && (batch_rows & 1u)) {
            batch_rows--;
        }

        /* 阻塞获取空闲 DMA 缓冲槽（让出 CPU 给蓝牙音频等高实时任务） */
        if (xSemaphoreTake(s_slot_sem, pdMS_TO_TICKS(AMOLED_DMA_WAIT_MS)) != pdTRUE) {
            err = ESP_ERR_TIMEOUT;
            break;
        }

        uint8_t* dst = s_ping_buf[s_ping_idx % s_buf_count];
        s_ping_idx++;
        if (w == stride) {
            /* 整宽连续内存快路径：一次 32-bit 加速字节序打包 */
            amoled_pack_rgb565_be(dst, px + (size_t)row * stride, (size_t)batch_rows * w);
        } else {
            uint8_t* line_dst = dst;
            const size_t row_bytes = (size_t)w * sizeof(uint16_t);
            for (uint16_t r = 0; r < batch_rows; ++r) {
                amoled_pack_rgb565_be(line_dst, px + (size_t)(row + r) * stride, w);
                line_dst += row_bytes;
            }
        }

        /* 发起非阻塞 4 线 QSPI DMA 传输（首带 0x2C RAMWR，后续带 0x3C RAMWRC） */
        const size_t tx_bytes = (size_t)batch_rows * w * sizeof(uint16_t);
        atomic_fetch_add_explicit(&s_in_flight, 1, memory_order_acq_rel);
        err = esp_lcd_panel_io_tx_color(s_io, (band_idx == 0u) ? cmd_ramwr : cmd_ramwrc, dst, tx_bytes);
        if (err != ESP_OK) {
            atomic_fetch_sub_explicit(&s_in_flight, 1, memory_order_acq_rel);
            (void)xSemaphoreGive(s_slot_sem);
            break;
        }

        row = (uint16_t)(row + batch_rows);
        band_idx++;
    }

    if (wait_idle_after || err != ESP_OK) {
        /* 排空在途 DMA（同步接口或错误恢复时等待） */
        amoled_wait_idle();
    }

    if (err == ESP_OK) {
        const int64_t t_end = esp_timer_get_time();
        amoled_update_te_hz(t_end);
        s_stat_frames++;
        s_stat_bands += band_idx;
        s_stat_last_us = (uint32_t)(t_end - t0);
        if (s_stat_frames == 1u || (s_stat_frames % 120u) == 0u) {
            ESP_LOGI(TAG, "刷新统计: frames=%lu last_ms=%.1f (%ux%u bands=%lu) te_hz=%lu te_alive=%d",
                     (unsigned long)s_stat_frames,
                     (double)s_stat_last_us / 1000.0,
                     (unsigned)w, (unsigned)h,
                     (unsigned long)band_idx,
                     (unsigned long)s_te_hz,
                     s_te_alive ? 1 : 0);
        }
    }
    return err;
}

esp_err_t amoled_draw_bitmap_strided(const uint16_t* px, size_t stride,
                                     uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    return amoled_draw_bitmap_strided_impl(px, stride, x, y, w, h, true);
}

esp_err_t amoled_draw_bitmap_strided_async(const uint16_t* px, size_t stride,
                                           uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    return amoled_draw_bitmap_strided_impl(px, stride, x, y, w, h, false);
}

void amoled_get_dma_stats(uint32_t* frames, uint32_t* last_us,
                          uint32_t* bands, bool* async_dma)
{
    if (frames)    *frames    = s_stat_frames;
    if (last_us)   *last_us   = s_stat_last_us;
    if (bands)     *bands     = s_stat_bands;
    if (async_dma) *async_dma = (s_buf_count >= 2);
}

/* ══════════════ 兼容旧调试/校准接口（供 bringup 复用时保持链接完整） ══════════════ */
esp_err_t amoled_read_cmd(uint8_t cmd, uint8_t* out, size_t n)
{
    (void)cmd;
    (void)out;
    (void)n;
    /* esp_lcd_panel_io_spi QSPI 模式为只写接口，保留符号兼容 */
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t amoled_set_bus(int mode, int hz)
{
    (void)mode;
    if (!s_bus_inited) return ESP_ERR_INVALID_STATE;
    if (hz <= 0 || hz > 50 * 1000 * 1000) return ESP_ERR_INVALID_ARG;

    amoled_wait_idle();
    if (s_panel) { esp_lcd_panel_del(s_panel); s_panel = NULL; }
    if (s_io)    { esp_lcd_panel_io_del(s_io); s_io = NULL; }

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num         = CPET_LCD_CS_GPIO,
        .dc_gpio_num         = -1,
        .spi_mode            = (uint8_t)mode,
        .pclk_hz             = (unsigned int)hz,
        .trans_queue_depth   = AMOLED_TRANS_QUEUE_DEPTH,
        .lcd_cmd_bits        = 32,
        .lcd_param_bits      = 8,
        .on_color_trans_done = amoled_on_color_trans_done,
        .user_ctx            = NULL,
        .flags = { .quad_mode = true },
    };
    esp_err_t e = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)CPET_LCD_QSPI_HOST,
                                           &io_cfg, &s_io);
    if (e != ESP_OK) return e;

    co5300_vendor_config_t vcfg = {
        .init_cmds      = s_vendor_init,
        .init_cmds_size = (uint16_t)(sizeof(s_vendor_init) / sizeof(s_vendor_init[0])),
        .flags = { .use_qspi_interface = 1 },
    };
    esp_lcd_panel_dev_config_t pcfg = {
        .reset_gpio_num = -1,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config  = &vcfg,
    };
    e = esp_lcd_new_panel_co5300(s_io, &pcfg, &s_panel);
    if (e == ESP_OK) {
        s_qspi_hz = (uint32_t)hz;
        (void)esp_lcd_panel_set_gap(s_panel, AMOLED_X_GAP, AMOLED_Y_GAP);
    }
    ESP_LOGI(TAG, "QSPI 重配: mode=%d hz=%d -> %s", mode, hz, esp_err_to_name(e));
    return e;
}

esp_err_t amoled_official_init(int hz)
{
    (void)hz;
    esp_err_t e = amoled_init();
    if (e != ESP_OK) return e;
    return amoled_init_sequence();
}

esp_err_t amoled_official_fill(uint16_t color)
{
    if (!amoled_ready()) return ESP_ERR_INVALID_STATE;
    esp_err_t e = amoled_set_window(0, 0, AMOLED_W - 1, AMOLED_H - 1);
    if (e != ESP_OK) return e;
    return amoled_fill(color, (size_t)AMOLED_W * AMOLED_H);
}

esp_err_t amoled_demo_run(int qspi)
{
    (void)qspi;
    esp_err_t e = amoled_init();
    if (e != ESP_OK) return e;
    e = amoled_init_sequence();
    if (e != ESP_OK) return e;

    const uint16_t colors[5] = { 0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000 };
    for (int i = 0; i < 5; ++i) {
        (void)amoled_official_fill(colors[i]);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return ESP_OK;
}
