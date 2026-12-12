#ifndef SENSOR_READ_H
#define SENSOR_READ_H

/**
 * @file sensor_read.h
 * @brief 把"传感器/输入读数"从 `S3HalIdf` 里抽出来的**映射表** —— 纯逻辑，宿主可测。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么抽它：**写错了不会报错，只会静默地读错一路**
 * ══════════════════════════════════════════════════════════════════════════
 * 这段原本是 `hal_bridge.cpp` 里 `S3HalIdf::sensor_read()` 的一个
 * 19 行 `switch`。它的形状决定了它的风险：
 *
 *   · 两个 `case` 的**取值写反**（例如把 `TOUCH_X` 与 `TOUCH_Y` 对调）⇒
 *     编译通过、运行不报错，**只有触摸坐标是错的**；
 *   · 某一项**忘了乘 100**（温湿压是 ×100 定点的）⇒ 阈值规则**永远不触发**；
 *   · 新增一个 `SensorId` 而忘了加 `case` ⇒ 落进 `return 0`，
 *     而 **`0` 是一个合法读数**（0 度 / 0 步 / 不摇）⇒ **完全看不出来**。
 *
 * 而这份读数**喂给的是规则引擎的 `sensor_threshold` 触发器** ——
 * 也就是说，映射错一位，用户看到的是"**这条规则莫名其妙不生效**"，
 * 排查方向会跑到规则语法或引擎上去。
 *
 * ⚠️ 抽出来的判据与本项目一贯的一致：**可判定，但不可观测**。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 为什么用"取值结构体"而不是直接读全局量
 * ══════════════════════════════════════════════════════════════════════════
 * 原实现直接读 `cyber_pet.sense()` 与 `g_gyro[]`/`g_accel[]` 这些文件级全局量，
 * 于是**没有任何办法**构造一个"每一路都取不同值"的读数去验证映射，
 * 只能靠肉眼看 `switch`。
 *
 * 现在调用方把读数**打包**进来，映射本身就成了纯函数 ——
 * 测试可以给每一路**互不相同**的值，于是任何一路接错都必然算错。
 * （这与本项目记过的一条同源：**用常量填充缓冲区，偏移错误就看不出来**。）
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 与 `SensorId` 的枚举顺序**必须一致**（该枚举在 hardware_hal.h）。 */
typedef enum {
  SENSOR_READ_TEMPERATURE = 0,
  SENSOR_READ_PRESSURE,
  SENSOR_READ_HUMIDITY,
  SENSOR_READ_IMU_SHAKE,
  SENSOR_READ_BATTERY,
  SENSOR_READ_STEPS,
  SENSOR_READ_GYRO_X,
  SENSOR_READ_GYRO_Y,
  SENSOR_READ_GYRO_Z,
  SENSOR_READ_ACCEL_X,
  SENSOR_READ_ACCEL_Y,
  SENSOR_READ_ACCEL_Z,
  SENSOR_READ_TOUCH_X,
  SENSOR_READ_TOUCH_Y,
  SENSOR_READ_TOUCH_DOWN,
  SENSOR_READ_COUNT
} sensor_read_id_t;

/** 一次读数的**原始**输入（各字段由各自的驱动刷新）。 */
typedef struct {
  float    temperature;   /**< 摄氏度，**非**定点 */
  float    pressure_hpa;  /**< hPa，**非**定点 */
  float    humidity;      /**< %RH，**非**定点 */
  int      shaking;       /**< 非 0 = 检测到晃动 */
  int32_t  battery_pct;   /**< 电量百分比 */
  int32_t  steps;         /**< 计步 */
  int32_t  gyro[3];       /**< 陀螺仪三轴 */
  int32_t  accel[3];      /**< 加速度计三轴 */
  int32_t  touch_x;       /**< 触摸 X（CST820 缓存） */
  int32_t  touch_y;       /**< 触摸 Y */
  int      touch_down;    /**< 非 0 = 按下 */
} sensor_readings_t;

/**
 * @brief 按 `id` 取出对应读数。
 *
 * @return 读数；`id` 越界时返回 0。
 *
 * ⚠️ **温湿压是 ×100 的定点**（阈值规则按定点比较），
 *    因为 `float` 比较在不同优化级别下不稳，而阈值是硬判据。
 *    这一点由 T74 逐个断言，免得有人"顺手"改成浮点。
 */
int32_t sensor_read_value(sensor_read_id_t id, const sensor_readings_t* r);

/**
 * @brief 按 `id` 取出按键/触摸二值输入。
 *
 * @param key_values 4 个按键的电平（KEY1..KEY4），可传 NULL。
 */
int32_t input_read_value(int src, const int32_t* key_values, int touch_down);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_READ_H */
