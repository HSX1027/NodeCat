/**
 * @file sensor_read.cpp
 * @brief 传感器/输入读数映射表。风险与理由见 sensor_read.h。
 *
 * ⚠️ 本文件必须与 `hal_bridge.cpp` 里 `S3HalIdf::sensor_read()` 的**原实现逐条等价**：
 *    温湿压 ×100 定点、IMU_SHAKE/TOUCH_DOWN 归一成 0/1、
 *    陀螺仪/加速度计**不换算**（原样透传，单位由 PICO 侧决定）。
 */
#include "sensor_read.h"

#include <stddef.h>

int32_t sensor_read_value(sensor_read_id_t id, const sensor_readings_t* r) {
  if (!r) return 0;
  switch (id) {
    /* ── 环境量：**×100 定点** ────────────────────────────────────────────
     * 阈值规则按定点比较（浮点比较在不同优化级别下不稳，而阈值是硬判据）。
     * ⚠️ 这里三个都要乘；少乘一个的后果是"那条阈值永远不触发"，
     *    而 `0` 是合法读数 ⇒ **看不出来**。 */
    case SENSOR_READ_TEMPERATURE: return (int32_t)(r->temperature * 100);
    case SENSOR_READ_PRESSURE:    return (int32_t)(r->pressure_hpa * 100);
    case SENSOR_READ_HUMIDITY:    return (int32_t)(r->humidity * 100);

    /* ── 二值量：归一成 0/1 ──────────────────────────────────────────────
     * ⚠️ 用 `? 1 : 0` 而**不是**原样返回：调用方传进来的可能是
     *    驱动的任意非零值，而规则引擎按 0/1 判。 */
    case SENSOR_READ_IMU_SHAKE:   return r->shaking ? 1 : 0;
    case SENSOR_READ_TOUCH_DOWN:  return r->touch_down ? 1 : 0;

    /* ── 直通量：**不换算** ──────────────────────────────────────────────
     * 单位由 PICO 侧（QMI8658A）决定，主脑只做搬运。 */
    case SENSOR_READ_BATTERY:     return r->battery_pct;
    case SENSOR_READ_STEPS:       return r->steps;
    case SENSOR_READ_GYRO_X:      return r->gyro[0];
    case SENSOR_READ_GYRO_Y:      return r->gyro[1];
    case SENSOR_READ_GYRO_Z:      return r->gyro[2];
    case SENSOR_READ_ACCEL_X:     return r->accel[0];
    case SENSOR_READ_ACCEL_Y:     return r->accel[1];
    case SENSOR_READ_ACCEL_Z:     return r->accel[2];
    case SENSOR_READ_TOUCH_X:     return r->touch_x;
    case SENSOR_READ_TOUCH_Y:     return r->touch_y;

    case SENSOR_READ_COUNT:
    default:                      return 0;
  }
}

int32_t input_read_value(int src, const int32_t* key_values, int touch_down) {
  /* KEY1..KEY4 = 0..3；越界一律 0，不猜。
   * ⚠️ 原实现是 `src >= InputSrc::KEY1 && src <= InputSrc::KEY4` —— 即 0..3。 */
  if (src >= 0 && src < 4) {
    if (!key_values) return 0;
    return key_values[src];
  }
  /* InputSrc::TOUCH == 4。触摸是**已缓存**的电平（由 poll_touch 刷新），
   * 不是现读 —— 这里只做归一。 */
  if (src == 4) return touch_down ? 1 : 0;
  return 0;
}
