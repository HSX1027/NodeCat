/**
 * @file test_media_fetch_opcode.cpp
 * @brief 宿主测试：DSL `download` opcode（AI 可编排"下内容"，MIG(ML-0180)）。
 *
 * 为什么单独测：这是本项目里**唯一**让 AI 产物触达网络的动词，
 * 安全边界必须由测试钉死（类型白名单、URL 必填、越界字符串、不受理不崩）。
 */
#include <cstdio>
#include <cstring>
#include "sandbox_vm.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 记录每次调用的假 HAL */
struct SpyHal : public NullHal {
  int calls = 0;
  char urls[4][160] = {{0}};
  uint8_t types[4] = {99, 99, 99, 99};
  char names[4][64] = {{0}};
  bool refuse = false;                    /* 模拟"未联网/TF 卡不在" */
  bool media_fetch(const char* url, uint8_t type, const char* name) override {
    if (calls < 4) {
      strncpy(urls[calls], url ? url : "", sizeof(urls[0]) - 1);
      types[calls] = type;
      strncpy(names[calls], name ? name : "", sizeof(names[0]) - 1);
    }
    ++calls;
    return !refuse;
  }
};

static bool compile_str(SandboxVM& vm, SandboxVM::Program& p, const char* j, char* err, size_t cap) {
  memset(err, 0, cap);
  return vm.compile(j, strlen(j), p, err, cap);
}

int main() {
  printf("=== DSL download opcode 单元测试（AI 可编排媒体获取）===\n\n");
  static SandboxVM vm;
  static SandboxVM::Program p;
  char err[192];

  /* ---------- 1. 正常路径：URL/类型/文件名都正确送达 HAL ---------- */
  printf("[1] 正常路径与参数透传\n");
  {
    static const char* J =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"dl\",\"code\":["
      "{\"op\":\"download\",\"s\":\"https://example.com/a.mp3\",\"type\":\"music\",\"name\":\"song01.mp3\"},"
      "{\"op\":\"out\"}]}";
    check(compile_str(vm, p, J, err, sizeof(err)), "音乐：编译通过");
    SpyHal hal; int32_t in[1] = {0};
    SandboxVM::RunResult r = vm.run(p, hal, in, 0, nullptr);
    check(r.ok, "音乐：运行成功");
    check(hal.calls == 1, "音乐：HAL 被调用 1 次");
    check(strcmp(hal.urls[0], "https://example.com/a.mp3") == 0, "音乐：URL 正确透传");
    check(hal.types[0] == 1, "音乐：type=1（music）");
    check(strcmp(hal.names[0], "song01.mp3") == 0, "音乐：name 正确透传");
  }

  /* ---------- 2. 三种类型的映射 ---------- */
  printf("\n[2] 类型映射 image=0 / music=1 / text=2\n");
  {
    static const char* J =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
      "{\"op\":\"download\",\"s\":\"u1\",\"type\":\"image\"},"
      "{\"op\":\"download\",\"s\":\"u2\",\"type\":\"text\"},"
      "{\"op\":\"out\"}]}";
    check(compile_str(vm, p, J, err, sizeof(err)), "编译通过");
    SpyHal hal; int32_t in[1] = {0};
    vm.run(p, hal, in, 0, nullptr);
    check(hal.calls == 2, "两次调用都到达 HAL");
    check(hal.types[0] == 0, "image -> 0");
    check(hal.types[1] == 2, "text -> 2");
    check(hal.names[0][0] == '\0', "未给 name 时传空串");
  }

  /* ---------- 3. 安全边界：拒绝非法输入（编译期） ---------- */
  printf("\n[3] 安全边界（编译期拒绝）\n");
  {
    static const char* NOURL =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"x\",\"code\":[{\"op\":\"download\",\"type\":\"music\"},{\"op\":\"out\"}]}";
    check(!compile_str(vm, p, NOURL, err, sizeof(err)), "缺 URL 被拒绝");
    check(strstr(err, "URL") != nullptr, "错误信息提到 URL");
  }
  {
    static const char* EMPTY =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"x\",\"code\":[{\"op\":\"download\",\"s\":\"\",\"type\":\"music\"},{\"op\":\"out\"}]}";
    check(!compile_str(vm, p, EMPTY, err, sizeof(err)), "空 URL 被拒绝");
  }
  {
    static const char* BAD =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"x\",\"code\":[{\"op\":\"download\",\"s\":\"u\",\"type\":\"video\"},{\"op\":\"out\"}]}";
    check(!compile_str(vm, p, BAD, err, sizeof(err)), "非法类型 video 被拒绝");
    check(strstr(err, "类型非法") != nullptr, "错误信息提到类型非法");
  }
  {
    /* 路径不来自 AI：即便 URL 里带 ../ 也只是 URL 字符串，落盘路径由 C 侧强制 */
    static const char* TRAV =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"x\",\"code\":["
      "{\"op\":\"download\",\"s\":\"http://h/../../etc/passwd\",\"type\":\"text\",\"name\":\"../../../evil.sh\"},"
      "{\"op\":\"out\"}]}";
    check(compile_str(vm, p, TRAV, err, sizeof(err)), "含 ../ 的 name 仍可编译（清洗在 C 侧）");
    SpyHal hal; int32_t in[1] = {0};
    vm.run(p, hal, in, 0, nullptr);
    check(hal.calls == 1, "确实送达 HAL（由 media_store 负责清洗与目录锁定）");
  }

  /* ---------- 4. 不受理时不崩（未联网/TF 卡不在） ---------- */
  printf("\n[4] HAL 不受理时的行为（必须不崩）\n");
  {
    static const char* J =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"t\",\"code\":["
      "{\"op\":\"download\",\"s\":\"https://x/y.mp3\",\"type\":\"music\"},"
      "{\"op\":\"out\"}]}";
    check(compile_str(vm, p, J, err, sizeof(err)), "编译通过");
    SpyHal hal; hal.refuse = true; int32_t in[1] = {0};
    SandboxVM::RunResult r = vm.run(p, hal, in, 0, nullptr);
    check(r.ok, "HAL 返回 false 时程序仍正常结束（不视为故障）");
    check(r.result == 0, "栈顶为 0（表示未受理）");
    check(r.fault == 0, "fault=0（不是故障）");
  }

  /* ---------- 5. 与既有能力共存（回归） ---------- */
  printf("\n[5] 与既有 opcode 共存\n");
  {
    static const char* J =
      "{\"format\":\"cpet-dsl\",\"version\":2,\"name\":\"mix\",\"code\":["
      "{\"op\":\"beep\",\"freq_hz\":880,\"duration_ms\":100},"
      "{\"op\":\"download\",\"s\":\"https://x/z.mp3\",\"type\":\"music\"},"
      "{\"op\":\"text\",\"s\":\"done\"},"
      "{\"op\":\"out\"}]}";
    check(compile_str(vm, p, J, err, sizeof(err)), "混合程序编译通过");
    SpyHal hal; int32_t in[1] = {0};
    SandboxVM::RunResult r = vm.run(p, hal, in, 0, nullptr);
    check(r.ok && hal.calls == 1, "既有能力与 download 共存正常");
  }

  /* ---------- 6. 能力面默认行为（NullHal 不支持） ---------- */
  printf("\n[6] 默认能力面（NullHal）\n");
  {
    NullHal nh;
    check(nh.media_fetch("u", 1, "n") == false,
          "NullHal 默认不受理（非纯虚 ⇒ 不破坏既有 HAL 实现）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
