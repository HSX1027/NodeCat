# third_party/minimp3

## 这是什么

**minimp3** —— 单头文件 MP3 解码器，用于设备侧把 TF 卡上的 MP3 解成 PCM，
再经 HSPI 送到 PICO 的蓝牙 A2DP 播放。

| 项 | 值 |
|---|---|
| 上游 | https://github.com/lieff/minimp3 |
| 版本 | `master` 分支快照（本目录内容为该仓库根目录的 `minimp3.h`） |
| 文件 | `minimp3.h`（单头文件，**76,831 B**） |
| 许可 | **CC0 1.0 Universal（公共领域贡献）** —— 文件头原文：<br>"To the extent possible under law, the author(s) have dedicated all copyright and related and neighboring rights to this software to the public domain worldwide." |
| 获取方式 | `curl.exe -sSL --max-time 45 -o minimp3.h https://raw.githubusercontent.com/lieff/minimp3/master/minimp3.h` |

> ⚠️ **获取时踩过的坑**：用 PowerShell 的 `Invoke-WebRequest` 抓这个文件会被
> **截断在恰好 32,768 B**，得到一个不完整但仍"看起来能编译"的头文件，
> 报错是 `minimp3.h:43: error: unterminated #if`（末尾缺 `#endif`）。
> 校验方法：文件应 ≈76 KB、含 `mp3d_find_frame`、且 `#if` 与 `#endif` 数量相等（各 38）。
> 因此**不要**用 Invoke-WebRequest 重取；用上面的 `curl.exe` 命令。

## 在本项目中怎么用

只有一个翻译单元定义实现宏（`components/cpet_app/src/mp3_decoder.cpp`）：

```cpp
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3          /* 只支持 MP3，省掉 MP2/MP1 代码体积 */
#include "minimp3.h"
```

其它地方只 include `mp3_decoder.h`（本项目自己的适配层），不直接依赖 minimp3。

## 用法上的实测经验（重要）

**不要给 `mp3dec_decode_frame` 喂"含标签的大窗口"。**

最初实现把文件读进大缓冲、每次把剩余全部喂进去。对**含 ID3v2 标签的 MP3**
这条路径是坏的：第一帧能解出 1152 样本，之后 minimp3 全部返回 `samples=0`
且 `frame_bytes` 报出 461/791 等非整帧值（真实帧长 417/418），
结果一个 1 秒的文件只解出 3 帧。

实测对照（同一文件）：
```
从偏移 0（含 ID3 标签）起喂 ⇒ 有效帧 1，PCM 4,608 B      ❌
从偏移 44（ID3 之后）起喂   ⇒ 有效帧 41，PCM 188,928 B   ✅
```

**本项目采用的做法**：自己解析 MP3 帧头、算出帧长、**逐帧精准喂入**。
附带好处：缓冲只需 2 KB（单帧上限），比原来 8 KB 更省内存。
详见 `src/mp3_decoder.cpp` 文件头的说明。

另有一个数学陷阱也记录在案：帧长公式必须**先乘后除**
`(144 * bitrate * 1000) / sample_rate + pad`；
写成 `((144*1000)/sample_rate) * bitrate` 会因整数除法截断而偏小
（128k/44.1k 实测：正确 417，错误 384）⇒ 每帧少读若干字节 ⇒ 全部失步。
