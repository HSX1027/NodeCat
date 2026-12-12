#ifndef MUSIC_PLAYLIST_H
#define MUSIC_PLAYLIST_H

/**
 * @file music_playlist.h
 * @brief 播放列表的**顺序切换**（纯逻辑，可在宿主机逐条断言）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么单独抽出来
 * ══════════════════════════════════════════════════════════════════════════
 * `mp3_control` 的 `next` / `prev` 早在提示词里**承诺给 AI 了**
 * （`MP3_NAMES` = stop/play/pause/next/prev，见 `io_engine.cpp`），
 * 但设备侧的实现一直是：
 *
 *     case Mp3Cmd::NEXT:
 *     case Mp3Cmd::PREV:
 *         printf("[MP3] 列表切换待接（当前 %s）\n", ...);
 *         break;                      // ← 什么都不做
 *
 * 也就是 AI 调用 `mp3 {do:"next"}` 会**收到成功**却什么都没发生。
 *
 * 本项目反复出现的缺陷形状之一就是"**能力存在、实现了、但没人调**"；
 * 这个是它的**镜像**：能力**被承诺了**、入口**通了**、实现**是空的**。
 * 两者都不报错，所以都活得很久。
 *
 * 把"下一首是谁"抽成纯函数，是因为**这里才是真正会错的地方**：
 * 空列表、只有一首、当前曲目已不在列表里、以及首尾回绕。
 * 这些全都不需要硬件就能断言，而留在 `hal_bridge.cpp` 里就一条都测不到
 * （`hal_bridge.cpp` 是设备胶水层，没有任何宿主用例）。
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 求"下一首"在列表中的下标。
 *
 * @param names    定宽名字表（`media_store_list` 的输出格式）
 * @param count    表中有多少项（调用方给的**实际**条数）
 * @param name_cap 每一项的宽度（字节，含结尾 0），建议 >= 64
 * @param current  当前曲目名（可 nullptr / 空串 = 无当前曲目）
 * @param dir      **+1 = 下一首**，**-1 = 上一首**，其它值视为 +1
 * @return 下标；**列表为空时返回 -1**（调用方据此报"没有可播的曲目"）
 *
 * ⚠️ 三个边界语义是**刻意选的**，不是默认行为，改动前请先看理由：
 *
 * ① **回绕**：末首的下一首是第一首，首首的上一首是末首。
 *    理由：这是播放列表的常规语义，而且"到底了"如果返回 -1，
 *    在设备上表现为"按了没反应"，与"列表是空的"无法区分 ——
 *    两种完全不同的原因给出同一个症状，是最难排查的那种。
 *
 * ② **当前曲目不在列表里**（刚删过、或列表被改写）：
 *    dir=+1 返回 **0**，dir=-1 返回 **count-1**。
 *    理由：这是"从这一端重新开始"的确定行为。返回 -1 同样会与
 *    "列表为空"混淆；而"接着上次的位置"无从谈起，因为位置已失效。
 *
 * ③ **空名字槽跳过**：定宽表里可能有空串（`media_store_list` 填不满时），
 *    空串不是一首歌，跳过而不是当成候选。
 *
 * ⚠️ 本函数**不做任何 I/O**，也不碰文件名合法性 —— 它只回答"下一个是谁"。
 */
int music_playlist_step(const char* names, uint32_t count, size_t name_cap,
                        const char* current, int dir);

/* ==========================================================================
 * 音乐歌单 + 播放顺序 + 收藏持久化引擎（最大 64 首，PSRAM 友好扁平结构）
 * ========================================================================== */

#define MUSIC_PLAYLIST_MAX_TRACKS    64
#define MUSIC_TRACK_NAME_MAX         64
#define MUSIC_PLAYLIST_CUSTOM_SLOTS  4
#define MUSIC_CUSTOM_NAME_MAX        24
#define MUSIC_SHUFFLE_SEED_DEFAULT   0x43504554u

typedef enum {
    ORDER_SEQ_LOOP    = 0,  /**< 列表循环 */
    ORDER_SINGLE_LOOP = 1,  /**< 单曲循环 */
    ORDER_SHUFFLE     = 2,  /**< 随机播放（Fisher-Yates 洗牌袋防连播） */
    ORDER_COUNT       = 3
} music_play_order_t;

typedef enum {
    PLAYLIST_ALL       = 0, /**< 全部歌曲 */
    PLAYLIST_FAVORITES = 1, /**< 我喜欢 */
    PLAYLIST_CUSTOM    = 2, /**< 自定义歌单（slot 0..3） */
    PLAYLIST_ID_COUNT  = 3
} music_playlist_id_t;

typedef struct {
    char     filename[MUSIC_TRACK_NAME_MAX]; /**< SD 卡歌曲文件名（含扩展名，匹配键） */
    char     title[48];
    char     artist[36];
    uint16_t duration_sec;
    bool     favorite;
    uint8_t  custom_mask;                    /**< bit 0..3 对应自定义歌单 0..3 */
} music_track_meta_t;

typedef struct {
    uint16_t            track_count;
    music_track_meta_t  tracks[MUSIC_PLAYLIST_MAX_TRACKS];

    music_play_order_t  order;
    music_playlist_id_t active_playlist;
    uint8_t             active_custom_slot;
    char                custom_names[MUSIC_PLAYLIST_CUSTOM_SLOTS][MUSIC_CUSTOM_NAME_MAX];
    int16_t             current_store_idx;   /**< 当前在 tracks[] 中的下标，-1 = 未选 */

    /* 跨重扫持久化的收藏与自定义歌单归属表 */
    uint16_t fav_count;
    char     fav_names[MUSIC_PLAYLIST_MAX_TRACKS][MUSIC_TRACK_NAME_MAX];
    uint16_t custom_entry_count[MUSIC_PLAYLIST_CUSTOM_SLOTS];
    char     custom_entries[MUSIC_PLAYLIST_CUSTOM_SLOTS][MUSIC_PLAYLIST_MAX_TRACKS][MUSIC_TRACK_NAME_MAX];

    /* Fisher-Yates 洗牌袋状态（存当前视图的 view_index） */
    uint16_t shuffle_bag[MUSIC_PLAYLIST_MAX_TRACKS];
    uint16_t shuffle_len;
    uint16_t shuffle_pos;
    uint32_t rng_state;
} music_mgr_t;

/** 切换下一播放顺序：顺序循环 -> 单曲循环 -> 随机播放 -> 顺序循环 */
music_play_order_t music_play_order_cycle(music_play_order_t cur);

/** 获取中文短标签："循环" / "单曲" / "随机" */
const char* music_play_order_label(music_play_order_t order);

/** 获取歌单标签："全部歌曲" / "我喜欢" / 自定义歌单名 */
const char* music_playlist_label(const music_mgr_t* mgr, music_playlist_id_t id);

/** 初始化管理器（可指定 rng_seed，传 0 则用默认种子） */
void music_mgr_init(music_mgr_t* mgr, uint32_t rng_seed);

/** 清空已扫描曲库（保留播放模式、当前歌单、收藏与自定义歌单映射，供重扫用） */
void music_mgr_clear_tracks(music_mgr_t* mgr);

/** 添加一首曲目到曲库，并自动应用收藏/自定义标记；返回 store_idx，满或非法返回 -1 */
int music_mgr_add_track(music_mgr_t* mgr,
                        const char* filename,
                        const char* title,
                        const char* artist,
                        uint16_t duration_sec);

void music_mgr_set_order(music_mgr_t* mgr, music_play_order_t order);
music_play_order_t music_mgr_cycle_order(music_mgr_t* mgr);

void music_mgr_set_playlist(music_mgr_t* mgr, music_playlist_id_t pl);
void music_mgr_set_custom_slot(music_mgr_t* mgr, uint8_t slot, const char* opt_name);

bool music_mgr_toggle_favorite(music_mgr_t* mgr, uint16_t store_idx);
bool music_mgr_is_favorite(const music_mgr_t* mgr, uint16_t store_idx);
uint16_t music_mgr_favorite_count(const music_mgr_t* mgr);

bool music_mgr_toggle_track_custom(music_mgr_t* mgr, uint16_t store_idx, uint8_t slot);

/** 当前激活歌单视图中的曲目数 */
uint16_t music_mgr_view_count(const music_mgr_t* mgr);

/** 将视图索引 view_idx 映射到总曲库 store_idx；越界返回 -1 */
int music_mgr_view_store_index(const music_mgr_t* mgr, uint16_t view_idx);

/** 查询 store_idx 在当前激活歌单视图中的下标；不在当前视图返回 -1 */
int music_mgr_view_index_of_store(const music_mgr_t* mgr, uint16_t store_idx);

/** 选中视图下标 view_idx 对应的曲目；返回 store_idx 或 -1 */
int music_mgr_select_view_index(music_mgr_t* mgr, uint16_t view_idx);

/** 直接选中总曲库下标 store_idx；返回 store_idx 或 -1 */
int music_mgr_select_store_index(music_mgr_t* mgr, uint16_t store_idx);

/**
 * @brief 计算并切换下一首，返回新的 store_idx（当前视图为空返回 -1）。
 * @param auto_finished true = 曲目播放自然结束触发；false = 用户手动按下一首。
 *        在 ORDER_SINGLE_LOOP 下，auto_finished=true 保持当前曲，false 切到下一首。
 */
int music_mgr_next(music_mgr_t* mgr, bool auto_finished);

/** 计算并切换上一首，返回新的 store_idx（当前视图为空返回 -1） */
int music_mgr_prev(music_mgr_t* mgr);

/** 导出紧凑文本格式偏好（播放顺序 + 激活歌单 + 收藏列表 + 自定义歌单） */
size_t music_mgr_export_prefs(const music_mgr_t* mgr, char* out, size_t cap);

/** 从文本缓冲导入偏好并同步到当前 tracks[] */
bool music_mgr_import_prefs(music_mgr_t* mgr, const char* data, size_t len);

/** 读写持久化偏好文件（如 /sdcard/media/music/.music_prefs.txt） */
bool music_mgr_save_prefs_file(const music_mgr_t* mgr, const char* path);
bool music_mgr_load_prefs_file(music_mgr_t* mgr, const char* path);

#ifdef __cplusplus
}
#endif

#endif /* MUSIC_PLAYLIST_H */
