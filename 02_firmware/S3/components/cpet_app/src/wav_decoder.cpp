/**
 * @file wav_decoder.cpp
 * @brief WAV 直通解码器实现。职责与"未接线"的记账见头文件。
 */
#include "wav_decoder.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>   /* v0.9.8: malloc/free 读整个文件 */

namespace audioplay {

/* ⚠️ v0.9.8 已**删除** `kHeadBuf = 4096` 这个"只读 4096 字节头"的常量。
 *
 * 它原来的理由是"`data` 块之前那些 `LIST`/`fact`/`cue ` 通常很小，
 * 4096 足够覆盖"。**前半句对，后半句错**：4096 足够**定位**头，
 * 但不足以让 `wav_parse` 判断"头里声明的 data 长度是否真的存在" ——
 * 它拿 `len` 去比 `body + size`，于是把**所有大于 4096 字节的 WAV**
 * 都判成"被截断"，并把 `data_bytes` 夹到 4052。
 *
 * 实测后果：一首 1.36 秒的曲子只出 **4052 字节 ≈ 23 毫秒**，
 * 然后"正常结束"，日志干净。见 `open()` 里的完整记录。
 *
 * ⇒ 现在读**整个文件**给 `wav_parse`。代价是峰值内存 = 文件大小，
 *   已经如实记在 `open()` 的注释里。 */

void WavDecoder::close() {
  if (fp_) {
    fclose((FILE*)fp_);
    fp_ = nullptr;
  }
  data_left_ = 0;
  sent_ = 0;
  ch_ = 0;
  hz_ = 0;
  src_mono_ = false;
  memset(&info_, 0, sizeof(info_));
}

bool WavDecoder::open(const char* path) {
  close();
  reason_[0] = 0;
  if (!path || !path[0]) {
    snprintf(reason_, sizeof(reason_), "路径为空");
    return false;
  }

  FILE* f = fopen(path, "rb");
  if (!f) {
    snprintf(reason_, sizeof(reason_), "打不开文件");
    return false;
  }
  fp_ = f;

  /* ① 解析头
   *
   * 🔴 v0.9.8 修一个**会让所有 WAV 只播 23 毫秒**的真缺陷。
   *
   * `wav_parse` 用它的 `len` 参数判断"头里声明的 data 长度是否真的存在"：
   * 只要 `body + size > len`，它就认为文件被截断，于是把 `data_bytes`
   * **夹成 `len - body`**。而这里原来只喂了 **4096 字节**的头缓冲 ⇒
   * 对任何大于 4096 字节的 WAV（也就是**几乎所有** WAV），
   * `data_bytes` 都被夹到 `4096 - 44 = 4052`。
   *
   * 实测（T70 的探针）：一个 240,044 字节、60000 帧的合规 WAV，
   * `data_left_` 只有 **4052**，两次 `decode_frame` 就把整首"放完"了：
   *   [WD] cap=2048 want=2048 n=2048 produced=2048 data_left_after=2004
   *   [WD] cap=2048 want=2004 n=2004 produced=2004 data_left_after=0
   * ⇒ 一首 1.36 秒的曲子只出 4052 字节 ≈ **23 毫秒**，然后"正常结束"。
   *    无声截断，且日志干净 —— 正是本模块注释里警告过的那种失败。
   *
   * 为什么会这样：`wav_parse` 的 `len` 同时被当成"**文件总长**"（判断截断）
   * 与"**缓冲里有多少字节**"（防止越界读）。这两个量在这里**不相等**，
   * 而调用方没有区分它们，于是"信息不足"被误判成"文件被截断"。
   *
   * ⚠️ 为什么改成**读整个文件**而不是"传文件大小当 len"：
   *    后者会让 `wav_parse` 在 `fmt ` 块上按文件大小做边界检查，
   *    而缓冲里并没有那么多字节 ⇒ 读越界。**说真话需要真的给它数据。**
   *    本模块本来就把整个文件读进内存，所以这不是新增代价。
   *
   * ⚠️ 代价与上限，如实记账：峰值内存 = 整个 WAV 文件大小。
   *    `audio_player_core` 的 PCM 缓冲是 `EXT_RAM_BSS_ATTR`（在 PSRAM），
   *    所以这个临时缓冲**限制在内部 DRAM**，大文件会有压力。
   *    真机验证后若发现吃紧，正确方向是给 `wav_parse` 加一个
   *    "真实文件大小"参数，而不是回到只喂 4096 字节。 */
  uint8_t* head = nullptr;
  size_t   got = 0;
  long file_size = 0;
  {
    if (fseek(f, 0, SEEK_END) == 0) file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
  }
  if (file_size <= 0) {
    snprintf(reason_, sizeof(reason_), "文件为空或无法确定长度");
    close();
    return false;
  }
  if (file_size < 12) {
    snprintf(reason_, sizeof(reason_), "文件太短（%ld 字节）", file_size);
    close();
    return false;
  }
  head = (uint8_t*)malloc((size_t)file_size);
  if (!head) {
    snprintf(reason_, sizeof(reason_), "内存不足（需要 %ld 字节读头）", file_size);
    close();
    return false;
  }
  got = fread(head, 1, (size_t)file_size, f);
  if (got < 12) {
    snprintf(reason_, sizeof(reason_), "文件太短（%u 字节）", (unsigned)got);
    free(head);
    close();
    return false;
  }

  const wav_status_t st = wav_parse(head, got, &info_);
  free(head);
  head = nullptr;
  if (st != WAV_OK) {
    snprintf(reason_, sizeof(reason_), "WAV 头解析失败：%s", wav_status_name(st));
    close();
    return false;
  }

  /* ② 核对 A2DP 契约 —— **必须在读任何样本之前**。
   * ⚠️ 放行不兼容的规格会"听起来不对"而不是报错，所以这一步是承重的。
   *    实测的失败形状：8kHz 单声道按 44.1kHz 送 = 慢 5.5 倍。 */
  char why[160] = {0};
  const wav_play_status_t ps = wav_check_playable(&info_, why, sizeof(why));
  if (ps != WAV_PLAY_OK) {
    snprintf(reason_, sizeof(reason_), "格式不符合 A2DP 下行：%s", why);
    close();
    return false;
  }

  hz_ = (int)info_.sample_rate;
  ch_ = (int)info_.channels;
  src_mono_ = (info_.channels == 1);
  data_left_ = info_.data_bytes;

  /* ③ 定位到 PCM 起点。
   * ⚠️ `data_offset` 是**相对文件头**的偏移（`wav_parse` 的输入就是文件头），
   *    所以直接 fseek 到那里即可 —— 不需要考虑我们已经读了 4096 字节。 */
  if (fseek(f, (long)info_.data_offset, SEEK_SET) != 0) {
    snprintf(reason_, sizeof(reason_), "定位到 data 偏移失败（%u）",
             (unsigned)info_.data_offset);
    close();
    return false;
  }
  return true;
}

int WavDecoder::decode_frame(uint8_t* out, size_t cap, size_t* out_len) {
  if (out_len) *out_len = 0;
  if (!fp_ || !out || cap == 0) return -1;
  if (data_left_ == 0) return 0;              /* 文件结束 */

  /* 一次最多搬多少：
   *   · 不越过 `cap`；
   *   · 不越过 `data` 块剩余；
   *   · 立体声源：直接搬，按**帧**对齐（否则左右声道会错位）。
   *   · 单声道源：搬 N 帧，然后复制成 2N。 */
  const uint32_t frame = wav_frame_bytes(&info_);
  if (frame == 0) return -1;

  size_t want;
  if (src_mono_) {
    /* 单声道每帧 frame 字节；输出每帧 2*frame 字节。 */
    const size_t out_frames_max = cap / (frame * 2u);
    want = out_frames_max * frame;
    /* 还受 mono_buf_ 限制 */
    if (want > sizeof(mono_buf_)) want = sizeof(mono_buf_);
  } else {
    const size_t out_frames_max = cap / frame;
    want = out_frames_max * frame;
    if (want > cap) want = cap;
  }
  want = want - (want % frame);          /* 帧对齐 */
  if (want == 0) return -1;              /* cap 太小，装不下一帧 */
  if (want > data_left_) want = data_left_;

  uint8_t* dst = src_mono_ ? mono_buf_ : out;
  const size_t n = fread(dst, 1, want, (FILE*)fp_);
  if (n == 0) {
    /* 头里声明还有数据、但文件实际到头了 ⇒ **不要谎报 EOF**，报错误让上层能看见。
     *
     * ⚠️ v0.9.5 如实更正：T68 实测发现**这条路径在当前实现下不可达**。
     *
     *    原因是更早的一层已经处理掉了这种不一致 —— `wav_parse` 看到
     *    `body + size > len` 时会**把 `data_bytes` 夹成实际存在的长度**
     *    并置 `truncated_data = 1`。所以到解码器手上时，
     *    `data_left_` 永远不超过文件里真实存在的字节数，
     *    "要 4096 却拿到 0" 只会在**恰好读完**时发生，而那时
     *    `data_left_` 已经归零、函数在上面就返回 0 了。
     *
     *    ⇒ 真正防住"无声截断"的是**"夹住 + 只读实际存在的字节"**，
     *      而不是这条错误分支。本条保留为防御（例如 `open()` 之后
     *      文件被外部截断的竞态），但**不要以为它被覆盖了**：
     *      T68 §4 断言的是夹住行为与"绝不越界"，不是本分支。
     *
     *    记账理由与本项目一贯纪律一致：**与代码不符的注释比没有注释更糟**，
     *    因为它会让人以为某条保护存在。 */
    snprintf(reason_, sizeof(reason_), "文件在 data 块结束前就到头了");
    data_left_ = 0;
    return -1;
  }
  /* 帧对齐：丢掉不足一帧的尾巴（`fread` 可能短读）。
   * ⚠️ 短读不必然意味着文件坏 —— `fread` 允许返回少于请求的字节数。 */
  const size_t nn = n - (n % frame);
  data_left_ -= n;

  size_t produced = nn;
  if (src_mono_) {
    /* 单声道 -> 立体声：每 frame 字节复制成 2*frame，左右相同。 */
    const size_t frames = nn / frame;
    for (size_t i = 0; i < frames; ++i) {
      memcpy(out + i * frame * 2,            mono_buf_ + i * frame, frame);
      memcpy(out + i * frame * 2 + frame,    mono_buf_ + i * frame, frame);
    }
    produced = frames * frame * 2;
  }

  sent_ += (uint32_t)produced;
  if (out_len) *out_len = produced;
  return 1;
}

}  /* namespace audioplay */
