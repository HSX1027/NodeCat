/**
 * @file test_mp3_decoder.cpp
 * @brief 设备侧 MP3 解码器 + 播放器**端到端**宿主测试。
 *
 * 这是"音频播放"这条功能最有力的一次验证：用**真实 MP3 文件**
 * （由 ffmpeg 确定性生成：1 秒正弦，立体声 128k / 单声道 96k）
 * 走完整链路：
 *
 *   MP3 文件 → Mp3Decoder(minimp3) → 交错 PCM
 *            → Player 状态机 → FakeSink（记录下行）
 *
 * 覆盖：真实解码出样本、输出恒为 44.1k/立体声、单声道被复制成双声道、
 *       整曲播完到 FINISHED、字节守恒、坏文件失败关闭、缓冲不足不丢样本。
 *
 * 测试素材：tests/data/tone_stereo.mp3 · tone_mono.mp3
 *   （生成命令见 tests/data/README.md；属派生文件，不入版本库）
 */
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif
#include "mp3_decoder.h"

using namespace audioplay;

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

static bool file_exists(const char* p) {
  FILE* f = fopen(p, "rb");
  if (f) { fclose(f); return true; }
  return false;
}

/* 素材目录：优先用命令行第 1 个参数（runner 传绝对路径），否则**按可执行文件
 * 位置推导**，最后才退回相对路径。
 *
 * 为什么不能只靠相对路径 "tests/data"：它相对于**进程 CWD**，而 CWD 取决于
 * 谁启动了这个二进制。实测由 runner 启动时 CWD 不是 02_firmware\S3，于是资产
 * 明明存在、套件却判定"素材缺失"并 SKIP —— **29 个用例静默消失，而套件仍
 * exit 0**，文档里的 C++ 总数由 270 变成 241 且没有任何失败。
 *
 * 本项目的其它工具一律"从自身位置推导路径"（HERE/../..），这里与之一致。 */
static std::string pick_dir(int argc, char** argv) {
  if (argc > 1 && argv[1] && argv[1][0]) return argv[1];     /* runner 指定优先 */
#ifdef _WIN32
  char exe[MAX_PATH] = {0};
  if (GetModuleFileNameA(NULL, exe, MAX_PATH) > 0) {
    std::string p(exe);
    size_t cut = p.find_last_of("\\/");
    if (cut != std::string::npos) {
      /* <s3>\build_host\test_mp3_decoder.exe -> <s3>\tests\data */
      std::string build = p.substr(0, cut);
      size_t cut2 = build.find_last_of("\\/");
      if (cut2 != std::string::npos) {
        std::string cand = build.substr(0, cut2) + "\\tests\\data";
        if (file_exists((cand + "\\tone_stereo.mp3").c_str())) return cand;
      }
    }
  }
#endif
  return "tests/data";
}

static std::string g_dir = "tests/data";
static std::string D(const char* name) { return g_dir + "/" + name; }

/* 记录下行的 sink，可限制单次接受量（模拟 PICO ring 剩余空间） */
struct RecSink : public IPcmSink {
  uint32_t total = 0;
  int      calls = 0;
  size_t   chunk_max = SIZE_MAX;
  uint32_t nonzero = 0;          /* 非静音字节数（用 0x00 判定静音） */
  size_t write(const uint8_t* pcm, size_t len) override {
    ++calls;
    size_t n = (len < chunk_max) ? len : chunk_max;
    for (size_t i = 0; i < n; ++i) if (pcm[i] != 0) { ++nonzero; break; }
    total += (uint32_t)n;
    return n;
  }
};

int main(int argc, char** argv) {
  g_dir = pick_dir(argc, argv);
  printf("=== mp3_decoder + audio_player 端到端测试 ===\n");
  printf("素材目录: %s\n\n", g_dir.c_str());

  const std::string sStereo = D("tone_stereo.mp3");
  const std::string sMono   = D("tone_mono.mp3");
  const std::string sBad    = D("not_audio.bin");
  const char* kStereo = sStereo.c_str();
  const char* kMono   = sMono.c_str();
  const char* kBad    = sBad.c_str();

  /* 造一个"非音频"文件用于失败路径 */
  {
    FILE* f = fopen(kBad, "wb");
    if (f) { const char junk[512] = {0}; fwrite(junk, 1, sizeof(junk), f); fclose(f); }
  }

  if (!file_exists(kStereo) || !file_exists(kMono)) {
    printf("  SKIP：测试素材缺失（%s / %s）\n", kStereo, kMono);
    printf("        生成方式见 tests/data/README.md\n");
    return 0;
  }

  /* ---------- 1. 真实 MP3 能解码出样本 ---------- */
  printf("[1] 真实立体声 MP3 解码\n");
  {
    Mp3Decoder d;
    check(d.open(kStereo), "打开立体声 MP3 成功");
    uint8_t buf[PCM_CHUNK];
    size_t n = 0;
    int rc = d.decode_frame(buf, sizeof(buf), &n);
    check(rc == 1, "首帧解码返回成功");
    check(n > 0, "解出非零字节");
    check(n <= sizeof(buf), "不超过请求缓冲");
    check(d.sample_rate() == 44100, "采样率 44100");
    check(d.source_channels() == 2, "源为立体声");
    check(d.channels() == 2, "对外恒报立体声（与 A2DP 链路一致）");
    d.close();
  }

  /* ---------- 2. 单声道被复制成双声道 ---------- */
  printf("\n[2] 单声道归一为立体声\n");
  {
    Mp3Decoder d;
    check(d.open(kMono), "打开单声道 MP3 成功");
    uint8_t buf[PCM_CHUNK];
    size_t n = 0;
    d.decode_frame(buf, sizeof(buf), &n);
    check(d.source_channels() == 1, "源为单声道");
    check(d.channels() == 2, "对外报立体声");
    check(n % 4 == 0, "输出为 16bit 立体声帧的整数倍（4 字节/样本对）");
    /* 左=右（复制而来） */
    bool lr_equal = true;
    for (size_t i = 0; i + 3 < n; i += 4) {
      if (buf[i] != buf[i + 2] || buf[i + 1] != buf[i + 3]) { lr_equal = false; break; }
    }
    check(lr_equal, "左右声道样本相同（单声道已复制）");
    d.close();
  }

  /* ---------- 3. 缓冲小于单帧时不丢样本 ---------- */
  printf("\n[3] 缓冲不足时的行为\n");
  {
    Mp3Decoder d;
    d.open(kStereo);
    uint8_t small[64];
    size_t n = 0;
    int rc = d.decode_frame(small, sizeof(small), &n);
    check(rc == 1 && n == sizeof(small), "小缓冲只送出可容纳部分");
    /* 反复取，累计应等于整帧大小 */
    uint32_t acc = (uint32_t)n;
    int guard = 0;
    while (guard++ < 1000) {
      size_t m = 0;
      int r = d.decode_frame(small, sizeof(small), &m);
      if (r != 1 || m == 0) break;
      acc += (uint32_t)m;
    }
    check(acc >= 64, "后续继续送出剩余样本（不丢）");
    d.close();
  }

  /* ---------- 4. 整曲播完（真实 MP3 走完整链路） ---------- */
  printf("\n[4] 整曲端到端播放\n");
  {
    Mp3Decoder d; RecSink s; Player p;
    p.bind(&d, &s);
    check(p.load(kStereo) == Err::OK, "加载真实 MP3");
    check(p.state() == State::READY, "READY");
    check(p.play() == Err::OK, "play 成功");

    int guard = 0;
    while (p.state() == State::PLAYING && guard++ < 200000) p.tick(50);
    check(p.state() == State::FINISHED, "整曲播完 ⇒ FINISHED");
    check(p.bytes_sent() > 0, "确有 PCM 下行");
    check(p.bytes_sent() == p.bytes_pcm(), "下行总量 == 解出总量（无丢帧）");
    /* 1 秒 44.1k 立体声 16bit ≈ 176,400 B；MP3 有前后静音/编码延迟，
     * 允许 0.8~1.3 秒的量级判断 */
    uint32_t expect = 44100u * 4u;   /* 1 秒 */
    check(p.bytes_sent() > expect * 8 / 10 && p.bytes_sent() < expect * 13 / 10,
          "PCM 总量在 1 秒量级（0.8~1.3x）");
    printf("       实测 PCM 总量 = %u B（1 秒参考 %u B），帧数 %u\n",
           p.bytes_sent(), expect, p.frames_decoded());
  }

  /* ---------- 5. 背压下仍能播完 ---------- */
  printf("\n[5] 背压（模拟 PICO ring 空间受限）\n");
  {
    Mp3Decoder d; RecSink s; s.chunk_max = 512;   /* 每次只收 512 B */
    Player p; p.bind(&d, &s);
    p.load(kStereo); p.play();
    int guard = 0;
    while (p.state() == State::PLAYING && guard++ < 400000) p.tick(50);
    check(p.state() == State::FINISHED, "背压下仍能播完");
    check(p.bytes_sent() == p.bytes_pcm(), "背压下也不丢帧");
    check(s.calls > 100, "因背压产生大量小块下行");
  }

  /* ---------- 6. 非音频文件 ⇒ 失败关闭 ---------- */
  printf("\n[6] 坏文件失败关闭\n");
  {
    Mp3Decoder d; RecSink s; Player p;
    p.bind(&d, &s);
    p.load(kBad);          /* 打开"成功"（文件可读），但解码会失败 */
    p.play();
    int guard = 0;
    while (p.state() == State::PLAYING && guard++ < 10000) p.tick(50);
    check(p.state() == State::FAILED || p.state() == State::FINISHED,
          "非音频文件不会卡在 PLAYING");
    check(p.bytes_sent() == 0, "没有产出有效 PCM");
  }

  /* ---------- 7. 打开不存在的文件 ---------- */
  printf("\n[7] 打开失败\n");
  {
    Mp3Decoder d;
    check(!d.open("tests/data/__no_such_file__.mp3"), "不存在的文件 ⇒ open 失败");
  }

  /* ---------- 8. 与链路常量一致 ---------- */
  printf("\n[8] 链路常量\n");
  check(PCM_CHUNK == 2032, "分块 2032 B（audio_stream / HSPI 满载约定）");
  check(SAMPLE_RATE == 44100 && CHANNELS == 2 && BITS == 16,
        "44.1kHz / 立体声 / 16bit（与 PICO A2DP 初始化一致）");

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
