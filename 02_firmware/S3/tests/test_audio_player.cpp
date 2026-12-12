/**
 * @file test_audio_player.cpp
 * @brief 音频播放状态机宿主机单元测试（不需要真机 / 耳机 / 蓝牙）。
 *
 * 覆盖：状态流转、加载失败、播放/暂停/停止、暂停后恢复不丢进度、
 *       流控高/低水位、缓冲背压、EOF 收尾、解码错误失败关闭、
 *       块大小恒为 2048 B、以及一个"整曲播完"的端到端场景。
 */
#include <cstdio>
#include <cstring>
#include <vector>
#include "audio_player_core.h"

using namespace audioplay;

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* ── 假解码器：可控帧数 / 帧大小 / 打开失败 / 解码错误 ── */
struct FakeDecoder : public IAudioDecoder {
  int  total_frames   = 10;
  int  frame_bytes    = 1024;      /* 每帧产出的 PCM 字节 */
  bool fail_open      = false;
  int  fail_at_frame  = -1;        /* >=0：在此帧号返回 -1（解码错误） */
  int  frames_served  = 0;
  int  rem_bytes      = 0;
  int  ch             = 2;
  int  sr             = 44100;
  bool opened         = false;
  bool closed         = false;
  /* 记录"本次 open 之前是否已 close" —— 用于验证 load 的换曲语义：
   * load() 必须先 close 旧曲，再 open 新曲。若不记录，open() 重置 closed
   * 会让断言失去意义（我第一版就踩了这个坑）。 */
  bool closed_before_open = false;
  int  opens = 0, closes = 0;

  bool open(const char* path) override {
    (void)path;
    if (fail_open) return false;
    closed_before_open = closed;
    opened = true; closed = false; frames_served = 0; rem_bytes = 0;
    ++opens;
    return true;
  }
  int decode_frame(uint8_t* out, size_t cap, size_t* out_len) override {
    *out_len = 0;
    if (fail_at_frame >= 0 && frames_served == fail_at_frame) return -1;
    if (rem_bytes <= 0) {
      if (frames_served >= total_frames) return 0;      /* EOF */
      rem_bytes = frame_bytes;
      ++frames_served;
    }
    size_t n = (size_t)rem_bytes;
    if (n > cap) n = cap;
    memset(out, (int)((frames_served - 1) & 0xFF), n);
    rem_bytes -= (int)n;
    *out_len = n;
    return 1;
  }
  int  channels() const override { return ch; }
  int  sample_rate() const override { return sr; }
  void close() override { closed = true; opened = false; ++closes; }
};

/* ── 假下行：记录写入，可模拟背压/失败 ── */
struct FakeSink : public IPcmSink {
  uint32_t total = 0;
  int      calls = 0;
  size_t   chunk_max = SIZE_MAX;   /* 单次最多接受多少字节（模拟 ring 剩余空间） */
  size_t   last_len  = 0;
  std::vector<size_t> sizes;

  size_t write(const uint8_t* pcm, size_t len) override {
    (void)pcm;
    ++calls;
    last_len = len;
    size_t n = len;
    if (n > chunk_max) n = chunk_max;
    sizes.push_back(n);
    total += (uint32_t)n;
    return n;
  }
};

int main() {
  printf("=== audio_player_core 单元测试 ===\n\n");

  /* ---------- 1. 初始状态与未加载时的操作 ---------- */
  printf("[1] 初始状态\n");
  {
    Player p;
    check(p.state() == State::IDLE, "初始为 IDLE");
    check(p.play() == Err::ERR_STATE, "未加载时 play 返回 ERR_STATE");
    check(p.pause() == Err::ERR_STATE, "未加载时 pause 返回 ERR_STATE");
    check(p.stop() == Err::OK, "stop 幂等（IDLE 下也成功）");
    check(p.tick(50) == 0, "IDLE 下 tick 不产出");
  }
  {
    Player p;   /* 未 bind */
    check(p.load("/a.mp3") == Err::ERR_STATE, "未绑定解码器时 load 失败");
  }

  /* ---------- 2. 加载 ---------- */
  printf("\n[2] 加载曲目\n");
  {
    FakeDecoder d; FakeSink s; Player p; p.bind(&d, &s);
    check(p.load("/sdcard/media/music/a.mp3") == Err::OK, "合法路径加载成功");
    check(p.state() == State::READY, "加载后为 READY");
    check(strstr(p.path(), "a.mp3") != nullptr, "path 已记录");
    check(p.load("") == Err::ERR_STATE, "空路径被拒");
  }
  {
    FakeDecoder d; d.fail_open = true; FakeSink s; Player p; p.bind(&d, &s);
    check(p.load("/bad.mp3") == Err::ERR_FORMAT, "打不开 ⇒ ERR_FORMAT");
    check(p.state() == State::FAILED, "状态落 FAILED（失败关闭）");
  }
  {
    FakeDecoder d1; FakeSink s1; Player p; p.bind(&d1, &s1);
    p.load("/1.mp3");
    check(d1.opens == 1, "首次 load 打开解码器一次");
    /* 换曲：load() 必须先关闭旧曲、再打开新曲 —— 用 open 前的 closed 快照验证 */
    p.load("/2.mp3");
    check(d1.closed_before_open, "换曲时先 close 旧曲再 open 新曲");
    /* load() 是"无条件先 close 再 open"，所以首次 close 是空操作。
     * 断言有意义的不变量：open 两次、且第二次 open 之前确实 close 过。 */
    check(d1.opens == 2, "两次 load ⇒ open 两次");
    check(d1.closes >= 1, "close 至少发生一次（换曲关旧）");
    FakeDecoder d2; p.bind(&d2, &s1);
    p.load("/3.mp3");
    check(d2.opened, "重绑后新解码器被打开");
    check(d2.opens == 1, "新解码器 open 一次");
  }

  /* ---------- 3. 播放与分块 ---------- */
  printf("\n[3] 播放与块大小\n");
  {
    FakeDecoder d; d.total_frames = 12; d.frame_bytes = 512;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/x.mp3");
    check(p.play() == Err::OK, "READY 下 play 成功");
    check(p.state() == State::PLAYING, "状态为 PLAYING");

    size_t total = 0;
    int writes = 0;
    for (int i = 0; i < 20; ++i) { size_t w = p.tick(50); total += w; if (w) ++writes; }
    check(total > 0, "有 PCM 下行");
    /* 每次 tick 至多一次 sink 调用；且不是每次 tick 都会写
     * （一个 2048 B 块需要多次 512 B 的解码帧才能填满） */
    check(s.calls == writes, "每次 tick 至多一次下行（sink 调用数 == 有产出的 tick 数）");
    check(s.calls < 20, "并非每个 tick 都下行（攒满一块才发）");
    bool all_le_chunk = true;
    for (size_t v : s.sizes) if (v > PCM_CHUNK) all_le_chunk = false;
    check(all_le_chunk, "单次下行不超过 2032 B（链路约定）");
  }
  {
    /* 块大小应恒为 2032（解码器给足数据时） */
    FakeDecoder d; d.total_frames = 100; d.frame_bytes = 2032;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/y.mp3"); p.play();
    p.tick(50);
    check(s.sizes.size() == 1 && s.sizes[0] == PCM_CHUNK, "首次下行恰为 2032 B");
  }

  /* ---------- 4. 暂停 / 恢复 / 停止 ---------- */
  printf("\n[4] 暂停 / 恢复 / 停止\n");
  {
    FakeDecoder d; d.total_frames = 100; d.frame_bytes = 1024;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/z.mp3"); p.play();
    for (int i = 0; i < 3; ++i) p.tick(50);
    uint32_t sent_before = p.bytes_sent();

    check(p.pause() == Err::OK, "PLAYING 下 pause 成功");
    check(p.state() == State::PAUSED, "状态为 PAUSED");
    check(p.tick(50) == 0, "PAUSED 下 tick 不产出");
    check(p.bytes_sent() == sent_before, "暂停期间发送量不变（进度保留）");

    check(p.play() == Err::OK, "PAUSED 下 play 恢复");
    check(p.tick(50) > 0, "恢复后继续下行");
    check(p.bytes_sent() > sent_before, "发送量增长");

    check(p.stop() == Err::OK, "stop 成功");
    check(p.state() == State::IDLE, "停止后回 IDLE");
    check(d.closed, "停止时关闭解码器");
    check(p.path()[0] == '\0', "停止后清空曲目名");
  }

  /* ---------- 5. 流控（高/低水位） ---------- */
  printf("\n[5] 流控（远端缓冲水位）\n");
  {
    FakeDecoder d; d.total_frames = 200; d.frame_bytes = 2048;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/f.mp3"); p.play();

    p.tick(50);
    check(p.state() == State::PLAYING, "低水位时保持 PLAYING");

    p.tick(FILL_HIGH);
    check(p.state() == State::STALLED, "高水位 ⇒ STALLED（停止喂数据）");
    check(p.stall_events() == 1, "记录一次 stall 事件");

    size_t before = p.bytes_sent();
    p.tick(FILL_HIGH + 10);
    check(p.bytes_sent() == before, "STALLED 期间不再下行");
    check(p.stall_events() == 1, "重复高水位不重复计数（已闩锁）");

    p.tick(FILL_LOW);
    check(p.state() == State::PLAYING, "低水位 ⇒ 恢复 PLAYING");
    check(p.tick(50) > 0, "恢复后继续下行");
  }
  {
    /* 水位未知（255）时不应误触发流控 */
    FakeDecoder d; d.total_frames = 50; d.frame_bytes = 2048;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/g.mp3"); p.play();
    p.tick(255);
    check(p.state() == State::PLAYING, "水位未知时不进入 STALLED");
  }

  /* ---------- 6. 下行背压（PICO 缓冲满 / 耳机未连） ---------- */
  printf("\n[6] 下行背压\n");
  {
    FakeDecoder d; d.total_frames = 100; d.frame_bytes = 2048;
    FakeSink s; s.chunk_max = 0;          /* 完全不给空间 */
    Player p; p.bind(&d, &s);
    p.load("/h.mp3"); p.play();
    p.tick(50);
    check(p.state() == State::PLAYING, "背压不改变状态（稍后重试）");
    check(p.underrun_events() == 1, "记录一次背压事件");
    check(p.bytes_sent() == 0, "背压时发送量为 0");
    s.chunk_max = SIZE_MAX;               /* 恢复空间 */
    check(p.tick(50) > 0, "空间恢复后继续下行");
  }
  {
    /* 部分写入：只消耗一部分，其余留待下次 */
    FakeDecoder d; d.total_frames = 100; d.frame_bytes = 2048;
    FakeSink s; s.chunk_max = 512;
    Player p; p.bind(&d, &s);
    p.load("/i.mp3"); p.play();
    size_t w = p.tick(50);
    check(w == 512, "部分写入返回实际字节数");
    check(p.bytes_sent() == 512, "只计实际写入");
  }

  /* ---------- 7. EOF 收尾 ---------- */
  printf("\n[7] 播完收尾\n");
  {
    FakeDecoder d; d.total_frames = 3; d.frame_bytes = 1024;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/short.mp3"); p.play();
    for (int i = 0; i < 30 && p.state() == State::PLAYING; ++i) p.tick(50);
    check(p.state() == State::FINISHED, "播完 ⇒ FINISHED");
    check(d.closed, "FINISHED 时关闭解码器");
    check(p.tick(50) == 0, "FINISHED 后不再产出");
    check(p.play() == Err::ERR_STATE, "FINISHED 后不能直接 play（需重新 load）");
  }

  /* ---------- 8. 解码错误 ⇒ 失败关闭 ---------- */
  printf("\n[8] 解码错误\n");
  {
    FakeDecoder d; d.total_frames = 100; d.frame_bytes = 1024; d.fail_at_frame = 2;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/broken.mp3"); p.play();
    for (int i = 0; i < 20 && p.state() == State::PLAYING; ++i) p.tick(50);
    check(p.state() == State::FAILED, "解码错误 ⇒ FAILED");
    check(p.last_err() == Err::ERR_DECODE, "错误码为 ERR_DECODE");
    check(d.closed, "失败时关闭解码器");
    check(p.tick(50) == 0, "FAILED 后不再产出");
  }

  /* ---------- 9. 端到端：整曲播完且字节守恒 ---------- */
  printf("\n[9] 端到端场景（整曲播完）\n");
  {
    const int kFrames = 40, kFrameBytes = 1016;
    FakeDecoder d; d.total_frames = kFrames; d.frame_bytes = kFrameBytes;
    FakeSink s; Player p; p.bind(&d, &s);
    p.load("/full.mp3");
    p.play();
    int guard = 0;
    while (p.state() == State::PLAYING && guard++ < 2000) p.tick(50);
    check(p.state() == State::FINISHED, "整曲播完到 FINISHED");
    check(p.bytes_pcm() == (uint32_t)(kFrames * kFrameBytes), "解出 PCM 总量守恒");
    check(p.bytes_sent() == p.bytes_pcm(), "下行总量 == 解出总量（无丢帧）");
    check(p.frames_decoded() == (uint32_t)kFrames, "解码帧数正确");
  }

  /* ---------- 10. 常量与真机链路一致性 ---------- */
  printf("\n[10] 与真机链路的常量一致性\n");
  check(PCM_CHUNK == 2032, "PCM_CHUNK == 2032（audio_stream / HSPI 满载约定）");
  check(SAMPLE_RATE == 44100, "采样率 44100");
  check(CHANNELS == 2, "立体声");
  check(BITS == 16, "16 bit");
  check(FILL_HIGH > FILL_LOW, "高水位 > 低水位（否则流控会抖动）");

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
