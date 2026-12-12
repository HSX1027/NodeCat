# cpet_player —— CyberPet 可复用音频播放模块

> 定位：**只做播放这一件事**的可复用组件。
> 对外 10 个函数 + 1 个输出抽象，内部实现全部隐藏。

---

## 一、为什么这样分层

```
┌──────────────────────────────┐
│  应用层（CLI / GUI / 业务）    │  调用 cpet_player_*  API
├──────────────────────────────┤
│  cpet_player（本组件）         │  解码 · 歌单 · 节拍 · 统计
├──────────────────────────────┤
│  cpet_sink_t（输出抽象）       │  open / write / close
├──────────────────────────────┤
│  具体输出：HSPI / I2S / 文件…  │  几十行适配器
└──────────────────────────────┘
```

**播放器不知道音频最终去哪**。今天接的是 HSPI（S3→PICO→蓝牙），
将来换 I2S 只写一个新适配器，播放器一行都不用改。

---

## 二、最小用法

```c
#include "cpet_player.h"

cpet_player_t* player = NULL;
const cpet_player_cfg_t cfg = CPET_PLAYER_CFG_DEFAULT();

cpet_player_init(&player, &cfg, &cpet_sink_hspi, cpet_sink_hspi_ctx());

cpet_player_play_dir(player, "/sdcard/音乐");   /* 整个目录 */
```

**前置条件**：SD 卡必须已挂载（本组件不负责挂载，调用方先用 `sd_card_mount()`）。

---

## 三、完整 API

### 生命周期
| 函数 | 说明 |
|---|---|
| `cpet_player_init(&p, &cfg, &sink, sink_ctx)` | 初始化。`cfg` 传 NULL 用默认值 |
| `cpet_player_deinit(p)` | 释放（内部会先停止） |

### 建立歌单
| 函数 | 说明 |
|---|---|
| `cpet_player_play_dir(p, dir)` | 播放目录下所有 `.mp3/.wav` |
| `cpet_player_play_files(p, paths, n)` | 用自定义路径列表建立歌单 |
| `cpet_player_play_file(p, path)` | 播放单个指定文件（重建为单曲歌单）|

### 歌单浏览（GUI 列表用）
| 函数 | 说明 |
|---|---|
| `cpet_player_track_count(p)` | 曲目数 |
| `cpet_player_track_path(p, i, buf, cap)` | 取第 i 首路径 |
| `cpet_player_current_index(p)` | 当前正在播的下标，-1 表示无 |

### 播放控制（GUI 按钮用）
| 函数 | 说明 |
|---|---|
| `cpet_player_play_at(p, i)` | 跳到第 i 首（越界自动回绕）|
| `cpet_player_next(p)` / `cpet_player_prev(p)` | 下一首 / 上一首 |
| `cpet_player_stop(p)` | 停止（阻塞到任务退出）|

### 状态
```c
cpet_player_stats_t st;
cpet_player_stats(p, &st);
/* st.state / st.current_index / st.frames_sent / st.frames_failed
   st.bytes_sent / st.tracks_played / st.tracks_failed / st.underruns / st.current */
```

---

## 四、输出适配器怎么写

```c
static int foo_open(void* ctx, uint32_t rate, uint8_t ch)      { ...; return 0; }
static int foo_write(void* ctx, const void* pcm, uint32_t len) { ...; return 0; }  /* 0=成功 */
static void foo_close(void* ctx)                               { ... }

const cpet_sink_t my_sink = { .open = foo_open, .write = foo_write, .close = foo_close };
```

要点：
- PCM 永远是**交错立体声 16bit**
- `write` 返回 **0 表示成功**，非 0 计为失败
- `ctx` 由调用方在 `cpet_player_init` 的第 4 个参数传入（**必须传，否则适配器拿到 NULL**）

---

## 五、内部实现要点（改动前必读）

| 要点 | 原因 |
|---|---|
| 任务栈 **40960** | minimp3 解码实测需要；8192 会栈溢出 |
| MP3 用 **16KB 输入缓冲 + memmove + int 偏移** | 用 `uint8_t` 存帧偏移会在 320kbps（单帧 ~1044B）截断，解出静音 |
| 解码**直接写进待发帧缓冲尾部** | 省掉一次整帧拷贝，热路径无额外内存 |
| 每帧 `esp_task_wdt_reset()` | 任务挂看门狗，避免误判 |
| `sink` 连续失败 100 次自动重建 | 蓝牙/HSPI 链路偶发失效时自愈 |
| 播放过程中**不做动态分配** | 避免堆碎片影响长时间播放 |

---

## 六、已知限制

1. **SD 慢读无法喂狗**：若 `fread` 阻塞超过看门狗超时，系统仍会重启。
   本工程把 `CONFIG_ESP_TASK_WDT_TIMEOUT_S` 放到 30 秒来容忍这种情况。
2. **不支持 seek / 暂停续播**：当前只做顺序播放与切歌。
3. **A2DP 链路断开时**播放器只会继续往 sink 写（sink 负责重连）。

---

## 七、CLI 调试命令（`cpet_player_cli.c`）

| 命令 | 作用 |
|---|---|
| `PPLAY <dir>` | 播放目录 |
| `PPLAYFILE <path>` | 播放指定文件 |
| `PPLAYIDX <n>` | 跳到第 n 首 |
| `PNEXT` / `PPREV` | 下一首 / 上一首 |
| `PLIST` | 列出歌单（当前曲目带 `*`）|
| `PSTOP` / `PSTAT` | 停止 / 统计 |

配套的 TF 卡模块（`cpet_ffs`）：

| 命令 | 作用 |
|---|---|
| `LS <dir>` | 列出目录，输出 `@T F <size> <name>` / `@T D <name>` |
