/**
 * @file audio_capture.cpp
 * @brief 采集通路里"不依赖硬件"的那一段。设计与理由见头文件。
 */
#include "audio_capture.h"
#include <string.h>

void audio_capture_init(audio_capture_t* c, uint8_t channels) {
  if (!c) return;
  memset(c, 0, sizeof(*c));
  c->channels = channels;
}

void audio_capture_reset(audio_capture_t* c) {
  if (!c) return;
  const uint8_t ch = c->channels;
  memset(c, 0, sizeof(*c));
  /* ⚠️ 通道数**保留**：`reset` 的语义是"清掉累积的内容与计数"，
   *    不是"取消配置"。把它一起清掉会让下一次 `feed` 静默地什么都不做
   *    （`channels == 0` ⇒ 拒绝），表现为"采集忽然停了"。 */
  c->channels = ch;
}

void audio_capture_set_channels(audio_capture_t* c, uint8_t channels) {
  if (!c) return;
  /* ⚠️ 改通道数**必须清空缓冲**：旧缓冲里的帧边界是按旧通道数切的，
   *    留着会让新配置的第一帧从半个帧开始 —— 正是本模块要防的错位。 */
  audio_capture_init(c, channels);
}

uint32_t audio_capture_pending(const audio_capture_t* c) {
  return c ? c->pending : 0;
}

uint32_t audio_capture_flush_partial(audio_capture_t* c) {
  if (!c) return 0;
  const uint32_t dropped = c->len;
  c->len = 0;
  c->pending = 0;
  return dropped;
}

/** 读一个 int32 样本。**不能直接 `memcpy(out, bytes, n*4)` 再当 int32 用** ——
 *  字节流不保证 4 字节对齐，而 `int32_t*` 的解引用在对齐平台上会崩
 *  （在 x86 上"能跑"，在 ESP32 上是 `StoreProhibited` 之类）。
 *  所以逐个 `memcpy` —— 编译器会把它优化成一条 load。 */
static int32_t rd_sample(const uint8_t* bytes, uint32_t i) {
  int32_t v = 0;
  memcpy(&v, bytes + (size_t)i * AUDIO_CAPTURE_BYTES_PER_SAMPLE, sizeof(v));
  return v;
}

uint32_t audio_capture_feed(audio_capture_t* c,
                            const uint8_t* bytes, size_t n_bytes,
                            int32_t* out, uint32_t out_cap, uint32_t* out_n) {
  if (out_n) *out_n = 0;
  if (!c || !bytes) return 0;
  const uint8_t ch = c->channels;
  if (ch == 0) return 0;
  ++c->reads;

  /* ── ① 字节 -> 样本。尾部不足一个样本的字节丢掉 ──
   * 半个样本无法还原，猜一个值比丢更糟。真机上一次超时读取
   * 可能只回来几个字节，这种情况必须能看见，所以计入 `odd_events`。 */
  const uint32_t n_samples = (uint32_t)(n_bytes / AUDIO_CAPTURE_BYTES_PER_SAMPLE);
  if ((n_bytes % AUDIO_CAPTURE_BYTES_PER_SAMPLE) != 0) ++c->odd_events;
  /* 🔴 **`n_samples == 0` 时不能直接返回** —— 那会让"上次剩下的整帧"
   *    永远交不出去。实测症状：喂 4 个样本、只交出 1 帧（`out_cap` 不够），
   *    之后再喂一个**空输入**想把剩下那帧取走，却拿不到任何东西，
   *    而那帧明明还在缓冲里。
   *
   *    真机上这条更要紧：I2S 超时读回 0 字节是**常态**，
   *    调用方正是靠"继续调用"来取走缓冲里已经凑齐的帧。
   *
   *    ⚠️ 这里用 `if` 包住而不是 `goto`：`goto` 会**跳过后面那些带初值
   *       的局部变量**（C++ 直接编译不过），而把它们都提前声明又会让
   *       这段的状态更难看清。包一层最省事，且意图直白：
   *       **"没有新数据，但仍然要把已凑齐的帧交出去"**。 */
  if (n_samples > 0) {
    c->bytes_in += (uint32_t)(n_samples * AUDIO_CAPTURE_BYTES_PER_SAMPLE);

    /* ── ② 把样本放进 `buf`，保持**整帧对齐** ──
     *
     * 三种情况，都要以"缓冲里的内容永远是**整帧的整数倍 + 可能的残留**"
     * 为前提。⚠️ 只要有一次移动了**非整帧**数量的样本，
     * 之后所有帧的通道角色都会反过来 —— 而 `audio_level` 只会继续
     * 输出看起来正常的电平（算的是另一个通道）。 */
    uint32_t src_off = 0;          /* 要从输入的第几个样本开始取 */
    uint32_t take = n_samples;

    if (n_samples > AUDIO_CAPTURE_MAX_SAMPLES) {
      /* 单次读取比整个缓冲还大：只保留**最后**一段，且只保留整帧部分。
       * 这种情况真机上不该发生（说明 DMA 缓冲配得比本缓冲还大），
       * 但发生了也必须保持对齐，并且**计数**，否则就是静默丢数据。 */
      take = AUDIO_CAPTURE_MAX_SAMPLES - (AUDIO_CAPTURE_MAX_SAMPLES % ch);
      src_off = n_samples - take;
      c->overflow_drops += (n_samples - take);   /* 丢掉的 = 输入 - 保留的 */
      c->len = 0;
      c->pending = 0;
    } else if (c->len + n_samples > AUDIO_CAPTURE_MAX_SAMPLES) {
      /* 放不下：丢**最旧的**，为本次读取腾地方。
       *
       * 🔴 **必须先丢掉缓冲里那个"半个帧"的残留 —— 这是关键一步。**
       *
       *    我第一版只丢"整帧数量"的旧样本，而**残留是丢不掉的**：
       *    残留本身不足一帧，按整帧丢时它总是被跳过。
       *    于是残留留在缓冲里、新数据接在它后面 ⇒
       *    **从这次开始，所有帧的通道角色都反了**。
       *
       *    实测症状（我加的那条用例才抓到）：缓冲里先留 1 个样本，
       *    再喂 492 个 —— 腾空间丢了 0 个（因为"丢 2 个"就是丢到帧外了，
       *    被 `drop = c->len - len%ch = 0` 挡住），
       *    于是 `len` 最后是 1，**不是整帧的整数倍**。
       *
       *    正确做法：**先把残留整个丢掉**（它本来也构不成一帧，
       *    丢掉不损失任何可用数据），丢弃量记进 `overflow_drops`，
       *    之后缓冲长度就重新是整帧的整数倍了。 */
      const uint32_t residual = c->len % ch;
      if (residual) {
        memmove(c->buf, c->buf + residual,
                (size_t)(c->len - residual) * sizeof(c->buf[0]));
        c->len -= residual;
        c->overflow_drops += residual;
        c->pending = 0;
      }

      const uint32_t need = c->len + n_samples - AUDIO_CAPTURE_MAX_SAMPLES;
      uint32_t drop = ((need + ch - 1) / ch) * ch;
      if (drop > c->len) drop = c->len - (c->len % ch);
      if (drop > 0) {
        memmove(c->buf, c->buf + drop, (size_t)(c->len - drop) * sizeof(c->buf[0]));
        c->len -= drop;
        c->overflow_drops += drop;
      }
      /* 腾完仍放不下（`n_samples` 接近缓冲上限）：退化成"只留最后一段"。 */
      if (c->len + n_samples > AUDIO_CAPTURE_MAX_SAMPLES) {
        take = AUDIO_CAPTURE_MAX_SAMPLES - (AUDIO_CAPTURE_MAX_SAMPLES % ch);
        if (take > n_samples) take = n_samples - (n_samples % ch);
        src_off = n_samples - take;
        c->overflow_drops += src_off;
        c->len = 0;
        c->pending = 0;
      }
    }

    for (uint32_t i = 0; i < take; ++i) {
      c->buf[c->len++] = rd_sample(bytes, src_off + i);
    }
    /* 🔴 **`pending` 必须在这里就更新，不能只等 ③ 那段去写。**
     *
     *    实测：喂 6 字节（= 1.5 个样本，2 通道）时 `len` 变成 1，
     *    而 `pending` 仍是 0 —— 因为 ③ 在"凑不满一帧"时提前返回了。
     *    ⇒ 不变式 **`pending == len % channels` 必须在每次改 `len` 之后
     *      立刻维持**。否则读它的人（诊断、上层判"还有没有残留"）
     *      会看到**过期的值**，而这类错**不报错**。 */
    c->pending = c->len % ch;
  }

  /* ── ③ 交出**本次新凑成**的完整帧 ──
   *
   * 🔴 只交出"这次能凑齐的整帧"，**残留留在缓冲里等下一次**。
   *    这正是本模块存在的理由：如果像逐块调用那样把尾部丢掉，
   *    下一次读回来的第一个样本就会被当成通道 0，而实际上它是通道 1。 */
  const uint32_t frames_now = c->len / ch;      /* 连上次的残留一起算 */

  uint32_t give = frames_now;
  if (!out || out_cap == 0) {
    /* 没有输出缓冲：**不消费缓冲** —— 消费了数据就凭空消失。
     * 调用方要"只查询"时传 `out = nullptr`，本函数不会动状态。 */
    return 0;
  }
  const uint32_t cap_frames = out_cap / ch;
  if (give > cap_frames) give = cap_frames;
  if (give == 0) return 0;

  const uint32_t give_samples = give * ch;
  memcpy(out, c->buf, (size_t)give_samples * sizeof(c->buf[0]));
  if (out_n) *out_n = give_samples;

  /* 消费掉已交出的整帧，**保留**末尾残留。 */
  memmove(c->buf, c->buf + give_samples,
          (size_t)(c->len - give_samples) * sizeof(c->buf[0]));
  c->len -= give_samples;
  c->pending = c->len % ch;
  c->frames_out += give;
  return give;
}
