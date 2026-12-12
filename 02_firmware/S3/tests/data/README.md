# tests/data —— 音频测试素材

## 这是什么

音频解码/播放的宿主测试素材。**属派生文件，不入版本库**（见仓库根 `.gitignore`
中的 `10_firmware/S3/tests/data/*.mp3`）。缺失时相关测试会自动 SKIP 并打印生成方法，
不会误报失败。

## 生成方式（确定性，任何机器可复现）

需要 `ffmpeg` 在 PATH 中。在 `10_firmware/S3/` 目录下执行：

```powershell
mkdir tests\data -Force

# 1 秒 440Hz 正弦 · 立体声 · 44.1kHz · 128kbps
ffmpeg -hide_banner -loglevel error -f lavfi `
  -i "sine=frequency=440:sample_rate=44100:duration=1" `
  -ac 2 -ar 44100 -b:a 128k -y tests\data\tone_stereo.mp3

# 1 秒 880Hz 正弦 · 单声道 · 44.1kHz · 96kbps（用于验证"单声道→立体声"归一）
ffmpeg -hide_banner -loglevel error -f lavfi `
  -i "sine=frequency=880:sample_rate=44100:duration=1" `
  -ac 1 -ar 44100 -b:a 96k -y tests\data\tone_mono.mp3
```

生成结果应为：

| 文件 | 大小 | 内容 |
|---|---|---|
| `tone_stereo.mp3` | ≈17,179 B | ID3v2 头 44 B + **41 个 MP3 帧**（417/418 B） |
| `tone_mono.mp3` | ≈12,896 B | 单声道源 |

> 这两个数字本身就是有用的断言依据：41 帧 × 1152 样本 × 2 声道 × 2 字节
> = 188,928 B PCM（因为编码器前后填充，略多于 1 秒的 176,400 B）。
> `test_mp3_decoder.cpp` 的"整曲端到端播放"就是按这个量级校验的。

## 这些素材验证了什么

`tests/test_mp3_decoder.cpp` 用它们跑**真解码**（不是假解码器）：

- 真实 MP3 能解出样本、采样率/声道数正确
- 单声道被复制成双声道（左右样本相同）
- 调用方缓冲小于单帧时**不丢样本**
- 整曲走完 `Player` 状态机到 `FINISHED`，且**下行总量 == 解出总量**
- 模拟背压（每次只收 512 B）下仍能播完且不丢帧
- 非音频文件 ⇒ 失败关闭，不卡在 `PLAYING`
