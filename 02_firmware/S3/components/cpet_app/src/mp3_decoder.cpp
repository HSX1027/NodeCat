/**
 * @file mp3_decoder.cpp
 * @brief 设备侧 MP3 解码器实现（minimp3 + 按帧边界精准喂入）。
 *
 * ⚠️ 关键经验（实测得来，别再踩）：
 *   最初把文件读进大缓冲、然后"每次把剩余全部喂给 mp3dec_decode_frame"。
 *   对**含 ID3 标签的文件**这条路径是坏的：第一帧能解出 1152 样本，
 *   之后 minimp3 全部返回 `samples=0` 且 `frame_bytes` 报出 461/791 等
 *   非整帧值（真实帧长是 417/418），最终整个 1 秒文件只解出 3 帧。
 *   实测对照：同一文件从 ID3 之后的偏移 44 开始喂 ⇒ 41 帧全对。
 *   ⇒ 结论：**不要给 minimp3 喂"含标签的大窗口"**。正解是按 MP3 帧结构
 *     自己解析头、算帧长、逐帧精准喂入（下面的实现）。附带好处：
 *     缓冲只需 2 KB（单帧上限），比原来的 8 KB 更省内存。
 */
#include "mp3_decoder.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* 日志：设备侧用 esp_log，宿主测试用 printf —— 同一个解码器既能上设备，
 * 也能被真实 MP3 端到端测试，不必维护第二份实现。 */
#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define DLOG_I(fmt, ...) ESP_LOGI("MP3", fmt, ##__VA_ARGS__)
#define DLOG_W(fmt, ...) ESP_LOGW("MP3", fmt, ##__VA_ARGS__)
#define DLOG_E(fmt, ...) ESP_LOGE("MP3", fmt, ##__VA_ARGS__)
#else
#define DLOG_I(fmt, ...) do { (void)0; } while (0)
#define DLOG_W(fmt, ...) do { printf("[MP3][W] " fmt "\n", ##__VA_ARGS__); } while (0)
#define DLOG_E(fmt, ...) do { printf("[MP3][E] " fmt "\n", ##__VA_ARGS__); } while (0)
#endif

/* minimp3：单头文件、公共领域。只在一个 TU 里定义 IMPLEMENTATION。 */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3          /* 只支持 MP3，省掉 MP2/MP1 代码体积 */
#include "minimp3.h"

namespace audioplay {

/* ── MPEG 比特率/采样率表 ──
 * ⚠️ 帧长公式必须**先乘后除**：(mult * br * 1000) / rate + pad。
 *    写成 ((mult*1000)/rate)*br 会因整数除法截断而偏小
 *    （实测 128k/44.1k：正确 417，错误 384）⇒ 每次少读若干字节 ⇒ 全部失步。 */
static const int kBitrateV1L3[16] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
static const int kSampleRate[4]   = {44100, 48000, 32000, 0};

static bool is_sync(const uint8_t* h) {
  return h[0] == 0xFF && (h[1] & 0xE0) == 0xE0;
}

size_t Mp3Decoder::frame_size_of_(const uint8_t* h, int* hz, int* ch, int* kbps) {
  if (!is_sync(h)) return 0;
  const int ver   = (h[1] >> 3) & 0x03;   /* 3 = MPEG1, 2 = MPEG2, 0 = MPEG2.5 */
  const int layer = (h[1] >> 1) & 0x03;   /* 1 = Layer3 (MINIMP3_ONLY_MP3 仅支持 Layer III) */
  if (ver == 1 || layer != 1) return 0;

  const int br_i = (h[2] >> 4) & 0x0F;
  const int sr_i = (h[2] >> 2) & 0x03;
  const int pad  = (h[2] >> 1) & 0x01;
  const int mode = (h[3] >> 6) & 0x03;    /* 3 = 单声道 */
  if (br_i == 0 || br_i == 15 || sr_i == 3) return 0;

  int rate = kSampleRate[sr_i];
  if (ver != 3) rate /= (ver == 2) ? 2 : 4;

  int br = kBitrateV1L3[br_i];
  if (ver != 3) br = (br_i <= 8) ? (br_i * 8) : (64 + (br_i - 9) * 16);

  const int mult = (layer == 3) ? 12 : 144;      /* Layer1 = 12，Layer2/3 = 144 */
  const size_t sz = (size_t)((mult * br * 1000) / rate + pad);
  if (sz < 8 || sz > FRAME_MAX) return 0;

  if (hz)   *hz = rate;
  if (ch)   *ch = (mode == 3) ? 1 : 2;
  if (kbps) *kbps = br;
  return sz;
}

/* 跳过前置标签/脏数据，直到文件位置落在某个同步字上 */
bool Mp3Decoder::sync_to_frame_() {
  if (ftell((FILE*)fp_) == 0) {
    uint8_t id3[10];
    if (fread(id3, 1, sizeof(id3), (FILE*)fp_) == sizeof(id3) &&
        id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3' &&
        id3[3] < 0xFFu && id3[4] < 0xFFu &&
        (id3[6] & 0x80u) == 0 && (id3[7] & 0x80u) == 0 &&
        (id3[8] & 0x80u) == 0 && (id3[9] & 0x80u) == 0) {
      uint32_t tag_sz = ((uint32_t)id3[6] << 21) | ((uint32_t)id3[7] << 14) |
                        ((uint32_t)id3[8] << 7)  |  (uint32_t)id3[9];
      uint32_t total_skip = 10u + tag_sz + ((id3[5] & 0x10u) ? 10u : 0u);
      if (fseek((FILE*)fp_, (long)total_skip, SEEK_SET) == 0) {
        skipped_ += total_skip;
      } else {
        fseek((FILE*)fp_, 0, SEEK_SET);
      }
    } else {
      fseek((FILE*)fp_, 0, SEEK_SET);
    }
  }
  uint8_t h[4];
  for (uint32_t guard = 0; guard < 65536; ++guard) {
    if (fread(h, 1, 4, (FILE*)fp_) != 4) { eof_ = true; return false; }
    if (is_sync(h)) {
      int hz, ch, kbps;
      if (frame_size_of_(h, &hz, &ch, &kbps) > 0) {
        fseek((FILE*)fp_, -4, SEEK_CUR);          /* 回到帧头 */
        hz_ = hz; src_ch_ = ch; kbps_ = kbps;
        return true;
      }
    }
    /* 不是合法同步字：回退 3 字节，逐字节滑动（可跨 ID3 标签） */
    fseek((FILE*)fp_, -3, SEEK_CUR);
    ++skipped_;
  }
  return false;
}

size_t Mp3Decoder::read_header_() {
  return fread(fbuf_, 1, 4, (FILE*)fp_);
}

size_t Mp3Decoder::read_full_frame_(size_t declared) {
  size_t got = 4;                                  /* 头已在缓冲 */
  if (declared > FRAME_MAX) return got;
  size_t n = fread(fbuf_ + 4, 1, declared - 4, (FILE*)fp_);
  got += n;
  if (got < declared) eof_ = true;
  return got;
}

bool Mp3Decoder::open(const char* path) {
  close();
  FILE* f = fopen(path, "rb");
  if (!f) {
    DLOG_W("打开失败：%s", path ? path : "(null)");
    return false;
  }
#ifdef ESP_PLATFORM
  io_buf_ = (char*)heap_caps_malloc(IO_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!io_buf_) io_buf_ = (char*)malloc(IO_BUF_SIZE);
#else
  io_buf_ = (char*)malloc(IO_BUF_SIZE);
#endif
  if (io_buf_) {
    (void)setvbuf(f, io_buf_, _IOFBF, IO_BUF_SIZE);
  }
  fp_ = f;

  dec_ = calloc(1, sizeof(mp3dec_t));
  if (!dec_) {
    DLOG_E("解码器内存不足（需要 %u B）", (unsigned)sizeof(mp3dec_t));
    close();
    return false;
  }
#ifdef ESP_PLATFORM
  scratch_ = heap_caps_malloc(sizeof(mp3dec_scratch_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!scratch_) scratch_ = malloc(sizeof(mp3dec_scratch_t));
#else
  scratch_ = malloc(sizeof(mp3dec_scratch_t));
#endif
  if (!scratch_) {
    DLOG_E("解码工作区内存不足（需要 %u B）", (unsigned)sizeof(mp3dec_scratch_t));
    close();
    return false;
  }
  memset(scratch_, 0, sizeof(mp3dec_scratch_t));
  mp3dec_init((mp3dec_t*)dec_);

  frame_bytes_ = frame_off_ = 0;
  eof_ = false;
  skipped_ = 0;
  frames_read_ = 0;
  hz_ = 0; src_ch_ = 0; kbps_ = 0;

  if (!sync_to_frame_()) {
    DLOG_W("未找到 MP3 同步字（不是 MP3 或已损坏）");
    close();
    return false;
  }
  if (skipped_) DLOG_I("跳过前置 %u 字节（ID3/脏数据）", (unsigned)skipped_);
  return true;
}

void Mp3Decoder::close() {
  if (fp_) { fclose((FILE*)fp_); fp_ = nullptr; }
  if (io_buf_) {
#ifdef ESP_PLATFORM
    heap_caps_free(io_buf_);
#else
    free(io_buf_);
#endif
    io_buf_ = nullptr;
  }
  if (scratch_) {
#ifdef ESP_PLATFORM
    heap_caps_free(scratch_);
#else
    free(scratch_);
#endif
    scratch_ = nullptr;
  }
  if (dec_) { free(dec_); dec_ = nullptr; }
  frame_bytes_ = frame_off_ = 0;
  eof_ = false;
}

int Mp3Decoder::decode_one_frame_() {
  if (!fp_ || !dec_ || !scratch_) return 0;

  int hz = 0, ch = 0, kbps = 0;
  size_t declared = 0;
  for (int retry = 0; retry < 16; ++retry) {
    size_t hlen = read_header_();
    if (hlen < 4) { eof_ = true; return 0; }
    if (!is_sync(fbuf_)) {
      /* 帧间有脏数据：回退 3 字节重新同步（迭代上限防递归爆栈/卡死） */
      fseek((FILE*)fp_, -3, SEEK_CUR);
      ++skipped_;
      if (!sync_to_frame_()) return 0;
      continue;
    }

    declared = frame_size_of_(fbuf_, &hz, &ch, &kbps);
    if (declared == 0) {
      fseek((FILE*)fp_, -3, SEEK_CUR);
      ++skipped_;
      if (!sync_to_frame_()) return 0;
      continue;
    }
    break;
  }
  if (declared == 0) return 2;

  size_t got = read_full_frame_(declared);
  if (got < declared) {                 /* 末尾残帧：不足一帧，丢弃并收尾 */
    eof_ = true;
    return 0;
  }

  mp3dec_frame_info_t info;
  memset(&info, 0, sizeof(info));
  int samples = mp3dec_decode_frame_with_scratch(
      (mp3dec_t*)dec_, fbuf_, (int)got, frame_, &info, (mp3dec_scratch_t*)scratch_);
  ++frames_read_;

  if (samples <= 0) {
    /* 本帧无输出（罕见）；让调用方继续取下一帧 */
    return 2;
  }
#ifdef ESP_PLATFORM
  {
    static bool s_logged_hwm = false;
    if (!s_logged_hwm) {
      s_logged_hwm = true;
      DLOG_I("首次解码成功 task=%s stack_hwm=%u B",
             pcTaskGetName(NULL),
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    }
  }
#endif

  hz_ = hz; src_ch_ = ch; kbps_ = kbps;

  /* 归一为立体声交错 16bit（PICO 侧 A2DP 固定 2 声道） */
  if (ch == 1) {
    for (int i = samples - 1; i >= 0; --i) {
      int16_t s = frame_[i];
      frame_[i * 2]     = s;
      frame_[i * 2 + 1] = s;
    }
    frame_bytes_ = (size_t)samples * 2 * sizeof(int16_t);
  } else {
    frame_bytes_ = (size_t)samples * (size_t)ch * sizeof(int16_t);
  }
  if (frame_bytes_ > sizeof(frame_)) frame_bytes_ = sizeof(frame_);
  frame_off_ = 0;
  return 1;
}

size_t Mp3Decoder::drain_frame_(uint8_t* out, size_t cap, size_t* out_len) {
  size_t avail = frame_bytes_ - frame_off_;
  size_t n = (avail < cap) ? avail : cap;
  memcpy(out, ((const uint8_t*)frame_) + frame_off_, n);
  frame_off_ += n;
  *out_len = n;
  return n;
}

int Mp3Decoder::decode_frame(uint8_t* out, size_t cap, size_t* out_len) {
  *out_len = 0;
  if (!dec_ || !out || cap == 0) return -1;

  for (int guard = 0; guard < 8; ++guard) {
    /* ① 先把上一帧没送完的送掉（单帧可能大于调用方缓冲） */
    if (frame_off_ < frame_bytes_) {
      drain_frame_(out, cap, out_len);
      return 1;
    }
    /* ② 解新帧 */
    int rc = decode_one_frame_();
    if (rc == 0) return 0;                 /* 文件尾 */
    if (rc == 2) continue;                 /* 该帧无输出，继续下一帧 */
    drain_frame_(out, cap, out_len);
    return 1;
  }
  return 0;
}

}  /* namespace audioplay */
