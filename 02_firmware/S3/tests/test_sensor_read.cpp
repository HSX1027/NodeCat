/**
 * @file test_sensor_read.cpp
 * @brief 传感器/输入映射表（T74）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么这一套存在
 * ══════════════════════════════════════════════════════════════════════════
 * 这段原本是 `hal_bridge.cpp` 里 `S3HalIdf::sensor_read()` 的 19 行 `switch`，
 * **宿主编不到 ⇒ 从来没有断言**。而它的失败方式是本项目最怕的那一类：
 *
 *   · 两个 case 的取值**写反**（如 TOUCH_X / TOUCH_Y 对调）⇒ 编译通过、不报错，
 *     只是**触摸坐标是错的**；
 *   · 某一项**忘了 ×100**（温湿压是定点）⇒ 阈值规则**永远不触发**；
 *   · 新增 `SensorId` 忘了加 case ⇒ 落进 `return 0`，
 *     而 **`0` 是合法读数**（0 度 / 0 步 / 不摇）⇒ **完全看不出来**。
 *
 * 而它喂的是规则引擎的 `sensor_threshold` 触发器 ⇒
 * 映射错一位，用户看到的是"**这条规则莫名其妙不生效**"，
 * 排查方向会跑到规则语法或引擎上去。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 手法：**每一路给互不相同的值**
 * ══════════════════════════════════════════════════════════════════════════
 * 把全部输入都设成同一个常量，任何接错都看不出来 ——
 * 这与本项目记过的"用常量填充缓冲区，偏移错误就看不出来"是同一个错误。
 * ⇒ 本套件给 15 路**两两不同**的值，于是任何一路接错都必然算错。
 */
#include <cstdio>
#include <cstring>
#include <cstdint>

#include "sensor_read.h"

static int g_pass = 0, g_fail = 0;
static void check(bool c, const char* what) {
  if (c) { ++g_pass; printf("  PASS %s\n", what); }
  else   { ++g_fail; printf("  FAIL %s\n", what); }
}

/* 期望值：与 fixture **逐路对应**，且两两不同（见文件头）。
 * ⚠️ 温湿压 ×100 后的期望值**手写**，不从 fixture 反推 ——
 *    否则断言只是在复述实现。 */
static sensor_readings_t make_fixture() {
  sensor_readings_t r;
  memset(&r, 0, sizeof(r));
  r.temperature  = 23.45f;    /* -> 2345 */
  r.pressure_hpa = 1013.25f;  /* -> 101325 */
  r.humidity     = 61.5f;     /* -> 6150 */
  r.shaking      = 7;         /* -> 1（归一）*/
  r.battery_pct  = 88;
  r.steps        = 4321;
  r.gyro[0]  = 111;  r.gyro[1]  = 222;  r.gyro[2]  = 333;
  r.accel[0] = 444;  r.accel[1] = 555;  r.accel[2] = 666;
  r.touch_x  = 77;   r.touch_y  = 99;
  r.touch_down = 3;           /* -> 1（归一）*/
  return r;
}

int main() {
  printf("========================================\n");
  printf("  T74 传感器/输入映射表\n");
  printf("========================================\n");

  const sensor_readings_t r = make_fixture();

  /* ---- 1. 逐路映射（每一路都断言，且值两两不同）---- */
  printf("\n[1] 15 路逐条映射\n");
  {
    struct { sensor_read_id_t id; int32_t want; const char* what; } cases[] = {
      { SENSOR_READ_TEMPERATURE, 2345,   "TEMPERATURE 23.45 -> **2345**（×100 定点）" },
      { SENSOR_READ_PRESSURE,    101325, "PRESSURE 1013.25 -> **101325**（×100 定点）" },
      { SENSOR_READ_HUMIDITY,    6150,   "HUMIDITY 61.5 -> **6150**（×100 定点）" },
      { SENSOR_READ_IMU_SHAKE,   1,      "IMU_SHAKE 7 -> **1**（归一，不是 7）" },
      { SENSOR_READ_BATTERY,     88,     "BATTERY 直通" },
      { SENSOR_READ_STEPS,       4321,   "STEPS 直通" },
      { SENSOR_READ_GYRO_X,      111,    "GYRO_X 直通（**不是 Y/Z**）" },
      { SENSOR_READ_GYRO_Y,      222,    "GYRO_Y 直通（**不是 X/Z**）" },
      { SENSOR_READ_GYRO_Z,      333,    "GYRO_Z 直通（**不是 X/Y**）" },
      { SENSOR_READ_ACCEL_X,     444,    "ACCEL_X 直通（**不是 Y/Z**）" },
      { SENSOR_READ_ACCEL_Y,     555,    "ACCEL_Y 直通（**不是 X/Z**）" },
      { SENSOR_READ_ACCEL_Z,     666,    "ACCEL_Z 直通（**不是 X/Y**）" },
      { SENSOR_READ_TOUCH_X,     77,     "TOUCH_X 直通（**不是 Y**）" },
      { SENSOR_READ_TOUCH_Y,     99,     "TOUCH_Y 直通（**不是 X**）" },
      { SENSOR_READ_TOUCH_DOWN,  1,      "TOUCH_DOWN 3 -> **1**（归一）" },
    };
    for (const auto& c : cases) {
      const int32_t got = sensor_read_value(c.id, &r);
      check(got == c.want, c.what);
    }
  }

  /* ---- 2. 🔴 读数两两不同（否则接错看不出来）---- */
  printf("\n[2] fixture 自检：读数两两不同（承重）\n");
  {
    /* ⚠️ 我第一版断言"15 路**全部**两两不同"，它**失败了** —— 而产品是对的。
     *
     * `IMU_SHAKE` 与 `TOUCH_DOWN` 是**二值量**，都归一成 0/1
     * ⇒ 它们**必然**在"都为真"时取值相同。把这条算成缺陷是**我的测试前提错了**，
     *    与产品无关。这与本项目记过的形状一致：
     *    **先确认输入真是你以为的那样，再去相信断言对它的结论**。
     *
     * ⇒ 正确的性质是：**13 路数值量两两不同**（于是任何一路接错都必然算错），
     *    两个二值量单独用"真值表"区分（见 §2b）。 */
    static const int kBinary[] = { 3 /*IMU_SHAKE*/, 14 /*TOUCH_DOWN*/ };
    int32_t vals[15];
    for (int i = 0; i < 15; ++i) vals[i] = sensor_read_value((sensor_read_id_t)i, &r);
    int dup = 0;
    for (int i = 0; i < 15; ++i) {
      if (i == kBinary[0] || i == kBinary[1]) continue;
      for (int j = i + 1; j < 15; ++j) {
        if (j == kBinary[0] || j == kBinary[1]) continue;
        if (vals[i] == vals[j]) { ++dup; printf("       [diag] 重复: %d 与 %d 都是 %d\n", i, j, vals[i]); }
      }
    }
    check(dup == 0,
          "**13 路数值量两两不同** ⇒ 任何一路接错都必然算错");
    check(vals[3] == 1 && vals[14] == 1,
          "两个二值量都为真时为 1（**它们相同是必然的，不是缺陷**）");
  }

  /* ---- 2b. 🔴 两个二值量必须能被区分（否则可以互换）---- */
  printf("\n[2b] 二值量真值表（承重）\n");
  {
    /* 若把 IMU_SHAKE 与 TOUCH_DOWN 的实现互换，上面 §1 的两个断言
     * （都期望 1）**都会通过** ⇒ 互换是检测不到的。
     * 所以必须用**只让其中一个为真**的两组输入来区分。 */
    sensor_readings_t a = make_fixture();
    a.shaking = 1; a.touch_down = 0;
    sensor_readings_t b = make_fixture();
    b.shaking = 0; b.touch_down = 1;

    check(sensor_read_value(SENSOR_READ_IMU_SHAKE, &a) == 1 &&
          sensor_read_value(SENSOR_READ_TOUCH_DOWN, &a) == 0,
          "**只有晃动 -> SHAKE=1, TOUCH_DOWN=0**");
    check(sensor_read_value(SENSOR_READ_IMU_SHAKE, &b) == 0 &&
          sensor_read_value(SENSOR_READ_TOUCH_DOWN, &b) == 1,
          "**只有触摸 -> SHAKE=0, TOUCH_DOWN=1**（⇒ 两者不可互换）");
  }

  /* ---- 3. 🔴 每一路都不能恒为 0 ---- */
  printf("\n[3] 没有任何一路恒为 0（承重）\n");
  {
    /* 这是"新增 SensorId 忘了加 case"的判据：忘了加就会落进 return 0，
     * 而 0 是合法读数 ⇒ 只能靠"换了输入之后它还变不变"来发现。
     * 做法：同一路取两次，第二次把**全部**输入改成另一组值，必须变。 */
    sensor_readings_t r2 = make_fixture();
    r2.temperature = 1.0f; r2.pressure_hpa = 2.0f; r2.humidity = 3.0f;
    r2.shaking = 0; r2.battery_pct = 4; r2.steps = 5;
    r2.gyro[0]=6; r2.gyro[1]=7; r2.gyro[2]=8;
    r2.accel[0]=9; r2.accel[1]=10; r2.accel[2]=11;
    r2.touch_x=12; r2.touch_y=13; r2.touch_down=0;

    int unchanged = 0;
    for (int i = 0; i < 15; ++i) {
      const int32_t a = sensor_read_value((sensor_read_id_t)i, &r);
      const int32_t b = sensor_read_value((sensor_read_id_t)i, &r2);
      if (a == b) { ++unchanged; printf("       [diag] 第 %d 路换输入后没变（都是 %d）\n", i, a); }
    }
    check(unchanged == 0,
          "**每一路都随输入变化** ⇒ 没有一路是写死的常量或漏掉的 case");
  }

  /* ---- 4. 越界与 NULL ---- */
  printf("\n[4] 越界与 NULL\n");
  {
    check(sensor_read_value(SENSOR_READ_COUNT, &r) == 0, "id = COUNT -> 0");
    check(sensor_read_value((sensor_read_id_t)999, &r) == 0, "id = 999 -> 0");
    check(sensor_read_value(SENSOR_READ_TEMPERATURE, nullptr) == 0,
          "**r = NULL -> 0**（不崩）");
  }

  /* ---- 5. 定点语义：×100 必须真的发生 ---- */
  printf("\n[5] ×100 定点语义\n");
  {
    sensor_readings_t f; memset(&f, 0, sizeof(f));
    f.temperature = 1.0f;
    check(sensor_read_value(SENSOR_READ_TEMPERATURE, &f) == 100,
          "**1.0 度 -> 100**（真的乘了 100）");
    f.temperature = 0.01f;
    check(sensor_read_value(SENSOR_READ_TEMPERATURE, &f) == 1,
          "**0.01 度 -> 1**（不是 0，也不是 0.01 截断成 0）");
    f.temperature = -5.5f;
    check(sensor_read_value(SENSOR_READ_TEMPERATURE, &f) == -550,
          "**负温度也乘 100**（-5.5 -> -550；户外场景要用）");
    memset(&f, 0, sizeof(f));
    f.humidity = 100.0f;
    check(sensor_read_value(SENSOR_READ_HUMIDITY, &f) == 10000,
          "100%RH -> 10000");
  }

  /* ---- 6. 输入（按键 / 触摸）---- */
  printf("\n[6] 按键与触摸输入\n");
  {
    const int32_t keys[4] = { 11, 22, 33, 44 };
    check(input_read_value(0, keys, 0) == 11, "**KEY1 -> keys[0]**");
    check(input_read_value(1, keys, 0) == 22, "**KEY2 -> keys[1]**");
    check(input_read_value(2, keys, 0) == 33, "**KEY3 -> keys[2]**");
    check(input_read_value(3, keys, 0) == 44, "**KEY4 -> keys[3]**（不是越界）");
    check(input_read_value(4, keys, 5) == 1,
          "**TOUCH -> 归一成 1**（不是原样 5）");
    check(input_read_value(4, keys, 0) == 0, "TOUCH 未按下 -> 0");
    check(input_read_value(5, keys, 0) == 0, "src = 5（越界）-> 0");
    check(input_read_value(-1, keys, 0) == 0, "src = -1 -> 0（不读越界内存）");
    check(input_read_value(0, nullptr, 0) == 0, "keys = NULL -> 0（不崩）");
  }

  printf("\n========================================\n");
  printf("结果: %d 通过 / %d 失败\n", g_pass, g_fail);
  printf("========================================\n");
  return g_fail == 0 ? 0 : 1;
}
