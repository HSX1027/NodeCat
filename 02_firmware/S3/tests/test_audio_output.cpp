/**
 * @file test_audio_output.cpp
 * @brief 播放器业务接线：选解码器 / 失败原因 / 状态机（T70）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * `audio_output.cpp` 是"**解码器 + 播放状态机 + PCM 下行**"三者的接线层，
 * 此前**零宿主断言**。它的 `pick_decoder()` 源码里自己写着：
 *
 * > *⚠️ 这是**纯函数**，但它是 `static`，宿主测不到 ——
 * > 如实记账：选择逻辑本身**没有**宿主用例。*
 *
 * 本套件不靠"把它改成非 static"来测，而是**从 `play()` 的外部行为**测：
 * 用真文件 + 真解码器，观察"哪一个被选中、报了什么原因、状态变成什么"。
 * 这样测的是**产品真正暴露的面**，而不是为了测试而改开的接口。
 *
 * 承重的四条：
 *
 * ① 🔴 **按扩展名选对解码器**。选错的表现不是报错：
 *    用 MP3 解码器去啃 `.flac` 会得到一句"解码错误"，
 *    而**真正的原因是"这个格式在本固件里没有解码器"**。
 *    错误的诊断比没有诊断更糟 —— 它会把人引向"文件坏了"。
 *
 * ② 🔴 **失败必须把解码器给的原因带出来**。`.wav` 打不开有**六种**原因
 *    （采样率/位深/声道数/长度未知/没有数据/头坏了），
 *    它们若全都表现为同一句"加载失败"，用户不知道该改什么。
 *    本项目 v0.8.90 就是为这件事专门修的。
 *
 * ③ 🔴 **选解码器必须发生在 `load()` 之前**。
 *    `load()` 会调用解码器的 `open()`；之后再换就晚了 ——
 *    曲目已经交给错的那个了。
 *
 * ④ 🔴 **失败后不得残留播放状态**。`FAILED` 之后若还能 `resume()` 成功，
 *    上层会以为"还在放"，而实际什么都没放。
 *
 * ⚠️ 本套件**不测**真机出声（要蓝牙耳机），也不测 MP3 解码正确性（T9 已覆盖）。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>
#include <sys/stat.h>

#include "cpet_host_platform.h"

extern "C" {
#include "hspi_master.h"
}
#include "audio_stream.h"
/* 需要 `CpetSerial` 这个类型才能定义那个全局（见下）。 */
#include "cpet_compat.h"
#include "audio_output.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* `audio_output.cpp` 经 `audio_stream` 间接需要 HSPI 与 `Serial`。
 * 本套件不关心下行内容（T69 已覆盖），只要不让链接失败。 */
class CpetSerial;
CpetSerial Serial;

static int g_txn = 0;
extern "C" esp_err_t hspi_transact(uint8_t cmd, uint16_t param,
                                   const uint8_t* payload, size_t payload_len,
                                   hspi_cmd_header_t* out_hdr,
                                   uint8_t* out_payload, size_t out_cap,
                                   size_t* out_len) {
  (void)param; (void)payload; (void)payload_len; (void)out_hdr;
  (void)out_payload; (void)out_cap;
  if (out_len) *out_len = 0;
  if (cmd == HSPI_CMD_WRITE_A2DP) { ++g_txn; return ESP_OK; }
  return ESP_OK;
}

/* ── 真 WAV 文件构造（与 T68 同手法：全部显式小端）────────────────── */
static void put_u16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)(x >> 8));
}
static void put_u32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
  v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static void put_tag(std::vector<uint8_t>& v, const char* t) {
  for (int i = 0; i < 4; ++i) v.push_back((uint8_t)t[i]);
}
static std::vector<uint8_t> make_wav(uint16_t ch, uint32_t rate, uint16_t bits, size_t frames) {
  const uint16_t ba = (uint16_t)(ch * (bits / 8));
  const uint32_t db = (uint32_t)(frames * ba);
  std::vector<uint8_t> v;
  put_tag(v, "RIFF"); put_u32(v, 36u + db); put_tag(v, "WAVE");
  put_tag(v, "fmt "); put_u32(v, 16); put_u16(v, 1); put_u16(v, ch); put_u32(v, rate);
  put_u32(v, rate * ba); put_u16(v, ba); put_u16(v, bits);
  put_tag(v, "data"); put_u32(v, db);
  for (size_t i = 0; i < db; ++i) v.push_back((uint8_t)(i & 0x7F));
  return v;
}
static std::string write_file(const std::string& rel, const std::vector<uint8_t>& b) {
  mkdir("build_host");
  mkdir("build_host/t70");
  const std::string p = std::string("build_host/t70/") + rel;
  FILE* f = fopen(p.c_str(), "wb");
  if (!f) return std::string();
  fwrite(b.data(), 1, b.size(), f);
  fclose(f);
  return p;
}

int main() {
  printf("========================================\n");
  printf("  T70 播放器接线（选解码器 / 原因 / 状态）\n");
  printf("========================================\n");

  audioplay::AudioOutput out;

  /* ---- 1. 未就绪时的状态 ---- */
  printf("\n[1] 就绪前\n");
  {
    check(!out.ready(), "**begin() 之前 ready() == false**");
    out.begin();
    check(out.ready(), "**begin() 之后 ready() == true**");
    check(out.current() == nullptr || out.current()[0] == '\0',
          "未播放时 current() 为空");
  }

  /* ---- 2. 🔴 按扩展名选解码器（承重）---- */
  printf("\n[2] 按扩展名选解码器（承重）\n");
  {
    /* 合规 WAV：必须**被 WAV 解码器接受** ⇒ 进入 PLAYING。
     * 若错误地选了 MP3 解码器，MP3 解不动会报"解码错误"而不是成功。 */
    const std::string good = write_file("ok.wav", make_wav(2, 44100, 16, 500));
    const audioplay::Err e1 = out.play(good.c_str());
    check(e1 == audioplay::Err::OK, "**合规 .wav -> play 成功**（说明选中了 WAV 解码器）");
    check(out.current() && strstr(out.current(), "ok.wav") != nullptr,
          "current() 记下了曲目");
    out.stop();

    /* 大写扩展名必须同判（文件系统里两种都存在） */
    const std::string up = write_file("UP.WAV", make_wav(2, 44100, 16, 100));
    check(out.play(up.c_str()) == audioplay::Err::OK, "**`.WAV` 大写同样能放**");
    out.stop();

    /* 目录名里的点不算扩展名：`v2.dir/song` 的扩展名应当是空 */

    /* 认不出来的扩展名 -> NullDecoder -> 明确说"没有解码器" */
    const std::string unk = write_file("song.flac", make_wav(2, 44100, 16, 100));
    const audioplay::Err e2 = out.play(unk.c_str());
    check(e2 != audioplay::Err::OK, "**未知扩展名 .flac -> 失败**");
    check(out.decoder_reason() && out.decoder_reason()[0] != 0,
          "**必须给出原因**（不能只是失败）");
    check(out.decoder_reason() && strstr(out.decoder_reason(), "no decoder") != nullptr,
          "**原因是【这个扩展名没有解码器】**，而不是【解码错误】**");
    printf("       [info] .flac 的原因：%s\n", out.decoder_reason());

    /* 完全没有扩展名 */
    const std::string noext = write_file("noext", make_wav(2, 44100, 16, 10));
    check(out.play(noext.c_str()) != audioplay::Err::OK, "无扩展名 -> 失败");
    check(out.decoder_reason()[0] != 0, "无扩展名也给出原因");
  }

  /* ---- 3. 🔴 失败必须带出解码器的原因（承重）---- */
  printf("\n[3] 失败原因必须可区分（承重）\n");
  {
    /* 48kHz：WAV 头合法，但**不符合 A2DP 契约**。
     * 原因里必须出现采样率 —— 否则用户只会看到"加载失败"。 */
    const std::string bad = write_file("rate48.wav", make_wav(2, 48000, 16, 200));
    const audioplay::Err e = out.play(bad.c_str());
    check(e != audioplay::Err::OK, "**48kHz .wav -> 失败**");
    check(out.decoder_reason() && strstr(out.decoder_reason(), "48000") != nullptr,
          "**原因里带出实际采样率 48000**（否则用户无从下手）");
    printf("       [info] 48k 的原因：%s\n", out.decoder_reason());

    /* 位深不对：原因里必须出现位深 */
    const std::string b24 = write_file("bits24.wav", make_wav(2, 44100, 24, 100));
    check(out.play(b24.c_str()) != audioplay::Err::OK, "24bit -> 失败");
    check(out.decoder_reason() && strstr(out.decoder_reason(), "24") != nullptr,
          "**原因里带出位深 24**");

    /* 两种失败的原因**必须不同** —— 这正是"可区分"的定义 */
    const std::string bad2 = write_file("rate48b.wav", make_wav(2, 48000, 16, 200));
    out.play(bad2.c_str());
    const std::string reason_rate = out.decoder_reason() ? out.decoder_reason() : "";
    out.play(b24.c_str());
    const std::string reason_bits = out.decoder_reason() ? out.decoder_reason() : "";
    check(reason_rate != reason_bits,
          "**采样率错 与 位深错 的原因文本不同**（可区分）");

    /* 文件不存在 */
    check(out.play("build_host/t70/nope.wav") != audioplay::Err::OK, "文件不存在 -> 失败");
    check(out.decoder_reason()[0] != 0, "文件不存在也给出原因");
  }

  /* ---- 4. 🔴 失败后不得残留播放状态（承重）---- */
  printf("\n[4] 失败后的状态（承重）\n");
  {
    const std::string bad = write_file("bad.wav", make_wav(2, 48000, 16, 100));
    out.play(bad.c_str());
    /* resume() 在 FAILED 上必须被拒 —— 否则上层以为"还在放" */
    check(out.resume() != audioplay::Err::OK, "**FAILED 之后 resume() 必须失败**");
    check(out.stop() == audioplay::Err::OK, "stop() 总是可以（幂等清理）");
    /* stop 之后能重新放好的文件 */
    const std::string good = write_file("ok2.wav", make_wav(2, 44100, 16, 200));
    check(out.play(good.c_str()) == audioplay::Err::OK, "**失败后仍能播放合规文件**（不残留坏状态）");
    out.stop();
  }

  /* ---- 5. 播放/暂停/恢复/停止 ---- */
  printf("\n[5] 传输控制\n");
  {
    /* 🔴 这里必须用**足够长**的文件，而这是一个我踩过的坑。
     *
     * `Player::tick()` 的逻辑是：缓冲空了 → `refill_()` 填满 `PCM_CHUNK`
     * → **一次 tick 把整块送完**。所以 1 秒的 44.1k 立体声 ≈ 176,400 B
     * 只够约 87 拍；而 2000 帧（8000 B）恰好只够 **4 拍**。
     *
     * 我第一版就用了 2000 帧，然后 tick 了 5 次 —— 第 4 拍之后播放器已经
     * 进 `FINISHED`，于是 `pause()` 返回 `ERR_STATE`（FAILED/FINISHED 都拒），
     * 断言全红。**那不是产品缺陷，是我的测试前提错了**：
     * 我用一个"太短、已经放完"的曲目去测"暂停/恢复"。
     *
     * ⇒ 用 60,000 帧（240,000 B ≈ 1.36 s，约 118 拍），并在 tick 次数上留余量。 */
    const std::string good = write_file("ctl.wav", make_wav(2, 44100, 16, 60000));
    check(out.play(good.c_str()) == audioplay::Err::OK, "播放");

    /* 推进几拍，产生一点下行（remote_fill 保持低） */
    out.set_remote_fill(0);
    g_txn = 0;
    for (int i = 0; i < 3; ++i) out.tick();
    check(g_txn > 0, "**tick() 确实把 PCM 推到了下行**（HSPI 事务计数 > 0）");
    /* ⚠️ 前提断言：这时候**必须还在放**，否则后面 pause/resume 测的是
     *    "已放完"的状态，而不是"暂停"。把这个前提显式写出来，
     *    免得下次又把"文件太短"误判成"传输控制坏了"。 */
    check(out.pause() == audioplay::Err::OK, "pause()（前提：此刻仍在播放）");

    const int after = g_txn;
    for (int i = 0; i < 5; ++i) out.tick();
    check(g_txn == after, "**暂停期间 tick() 不再下发**");

    check(out.resume() == audioplay::Err::OK, "resume()");
    for (int i = 0; i < 3; ++i) out.tick();
    check(g_txn > after, "**恢复后继续下发**");

    check(out.stop() == audioplay::Err::OK, "stop()");
    const int stopped = g_txn;
    for (int i = 0; i < 3; ++i) out.tick();
    check(g_txn == stopped, "**停止后不再下发**");
    check(out.current() == nullptr || out.current()[0] == '\0', "停止后 current() 清空");
  }

  /* ---- 6. 背压接进状态机（与 v0.9.6 的修复同源）---- */
  printf("\n[6] 高水位会让状态机停喂\n");
  {
    /* 同 §5：文件必须长到不会在测试中途放完（见那里的说明）。 */
    const std::string good = write_file("flow.wav", make_wav(2, 44100, 16, 60000));
    check(out.play(good.c_str()) == audioplay::Err::OK, "播放");
    out.set_remote_fill(0);
    for (int i = 0; i < 3; ++i) out.tick();
    /* FILL_HIGH = 85：超过它，player 进 STALLED */
    out.set_remote_fill(95);
    for (int i = 0; i < 3; ++i) out.tick();
    const int stalled = g_txn;
    for (int i = 0; i < 5; ++i) out.tick();
    check(g_txn == stalled, "**水位 95 (>85) 时不再下发 PCM**");
    /* 降回 FILL_LOW=40 以下必须恢复 */
    out.set_remote_fill(10);
    for (int i = 0; i < 5; ++i) out.tick();
    check(g_txn > stalled, "**水位降回 10 后恢复下发**（不是永久停喂）");
    out.stop();
  }

  /* ---- 7. 非法参数 ---- */
  printf("\n[7] 非法参数\n");
  {
    check(out.play(nullptr) != audioplay::Err::OK, "**play(nullptr) -> 失败**（不崩）");
    check(out.play("") != audioplay::Err::OK, "play(\"\") -> 失败");
    check(out.ready(), "非法参数不影响 ready()");
  }

  /* ---- 8. 软件音量缩放（0~100% 感知曲线 + int16 饱和钳位）---- */
  printf("\n[8] 软件 PCM 音量缩放\n");
  {
    check(audioplay::AudioOutput::volume_to_gain_q15(0) == 0u, "0% -> gain=0 静音");
    check(audioplay::AudioOutput::volume_to_gain_q15(100) == 32768u, "100% -> gain=32768 满幅");
    const uint16_t g50 = audioplay::AudioOutput::volume_to_gain_q15(50);
    const uint16_t g75 = audioplay::AudioOutput::volume_to_gain_q15(75);
    check(g50 > 8000u && g50 < 8400u, "50% -> 平方曲线约 0.25 (-12dB)");
    check(g75 > 18000u && g75 < 19000u, "75% -> 平方曲线约 0.56 (-5dB)");

    const int16_t src[4] = { 32767, -32768, 10000, -10000 };
    int16_t dst[4] = { 0 };
    audioplay::AudioOutput::scale_pcm_q15(src, dst, 4, 0u);
    check(dst[0] == 0 && dst[1] == 0 && dst[2] == 0 && dst[3] == 0, "gain=0 全静音");
    audioplay::AudioOutput::scale_pcm_q15(src, dst, 4, 32768u);
    check(dst[0] == 32767 && dst[1] == -32768 && dst[2] == 10000 && dst[3] == -10000,
          "gain=32768 满幅无失真");
    audioplay::AudioOutput::scale_pcm_q15(src, dst, 4, g50);
    check(dst[2] > 2400 && dst[2] < 2600 && dst[3] < -2400 && dst[3] > -2600,
          "50% 软件缩放幅度精确且对称");

    out.set_volume(80);
    check(out.volume() == 80, "set_volume(80) 状态同步");
    out.set_volume(150);
    check(out.volume() == 100, "set_volume(>100) 钳位至 100");
  }

  /* ---- 9. 高水位/部分发送不死锁（Bug A 回归保护）---- */
  printf("\n[9] 高水位非阻塞返回与即时 STOP\n");
  {
    const std::string good = write_file("nonblock.wav", make_wav(2, 44100, 16, 60000));
    out.set_volume(75);
    check(out.play(good.c_str()) == audioplay::Err::OK, "打开测试 WAV 成功");

    /* 模拟远端水位已超 70%（如耳机未连接 st=0 时环缓已积满） */
    audio_stream.set_remote_fill(71);
    out.set_remote_fill(71);
    g_txn = 0;
    const uint32_t sent_before = out.bytes_sent();
    out.tick();
    check(g_txn == 0, "**remote_fill=71 时 tick() 立即让出，不触发阻塞等待或 HSPI 灌水**");
    check(out.bytes_sent() == sent_before, "高水位不错误累计 bytes_sent");

    /* 直接验证 AudioStream::write / write_some 在 >70 时立即返回（不自旋） */
    uint8_t dummy[2048];
    memset(dummy, 0x5A, sizeof(dummy));
    check(audio_stream.write_some(dummy, sizeof(dummy)) == 0u, "write_some(>70) 立即返回 0");
    check(!audio_stream.write(dummy, sizeof(dummy)), "write(>70) 立即返回 false");

    /* 模拟 STOP：任何背压态下都能即时退回 IDLE 且彻底关闭文件句柄（MSC 屏障前提） */
    check(out.stop() == audioplay::Err::OK, "高水位背压期间 stop() 立即成功");
    audioplay::AudioOutput::Snapshot snap;
    out.get_snapshot(&snap);
    check(snap.state == audioplay::State::IDLE, "stop() 后快照状态立即切回 IDLE");
    check(!out.has_open_file() && !snap.file_open, "stop() 后 FILE* 已彻底关闭");
    audio_stream.set_remote_fill(0);
    out.set_remote_fill(0);
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
