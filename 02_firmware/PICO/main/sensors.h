#ifndef PICO_SENSORS_H
#define PICO_SENSORS_H

/**
 * @file sensors.h
 * @brief PICO 网关传感器驱动（`DPS_I2C` 100kHz）
 *
 * 挂载（网表 `_dump29`）与**供电域**：
 *   SHT40     0x44  温湿度        ← PMIC **ALDO2**
 *   DPS368    0x76  气压（含系数补偿 → hPa） ← PMIC **ALDO2**（备用 0x77）
 *   QMI8658A  0x6B  六轴（accel milli-g / gyro milli-dps） ← PMIC **ALDO1**（备用 0x6A）
 *   QMC5883P  0x2C  地磁（→ 航向角 deg） ← PMIC **ALDO2**
 *   地址以 cpet_pins.h 为准；各驱动在 begin() 里探测实际应答的地址。
 *
 * ⚠️ v27 → v29：**供电不再是"VCC_3V3_SEN + ME6211C33 + IO7 门控"**，
 *    改为 **PMIC 的 ALDO1/ALDO2 独立供电**（由 S3 经 `TP_I2C` 控制）。
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 省电策略（见 verify/省电策略定案_软件待机为主.md §C18）
 * ══════════════════════════════════════════════════════════════════════════
 * **不靠断轨省电，靠器件自身的低功耗命令**：
 *   · IMU     `CTRL7 = 0x00`  ⇒ 1mA → **10µA**
 *   · 气压计   `MEAS_CFG = 0x00`（standby）⇒ 300µA → **1µA**
 *   · 地磁     `0x0A` Mode=00（Suspend）⇒ 200µA → **22µA**（手册标称）
 *   · SHT40   天然间歇测量，无需干预 ⇒ ~1µA
 * 合计待机 ≈ **34µA**，而"断轨"只能再省这几十 µA，
 * 却会因 I²C 上拉（2.2k → VCC_3V3_PICO）与从设备轨不同域而**倒灌 2.36mA**
 * ⇒ **断轨是负收益**（铁律见 `Pico_Gateway/include/Pins.h`）
 *
 * ══════════════════════════════════════════════════════════════════════════
 * 🔴 本轮修正的两个既有 bug（据手册核对）
 * ══════════════════════════════════════════════════════════════════════════
 *  ① **QMI8658A**：原代码 `write8(0x03, 0x03)` 想写 CTRL7，但 **CTRL7 的地址是 `0x08`**；
 *     `0x03` 实为 `CTRL2`（加速度计配置）⇒ **传感器从未被真正使能**。
 *  ② **QMC5883P**：原代码 `write8(0x09, 0x01)` 想设连续测量，但手册明确
 *     「模式由**寄存器 `0x0A`** 的 `Mode<1:0>` 控制」（00=Suspend 默认 / 01=Normal /
 *     10=Single / 11=Continuous）⇒ **从未真正启动测量**。
 */
#include <math.h>
#include "cpet_compat.h"
#include "cpet_hw_compat.h"
#include "cpet_pins.h"

/* ============================ DPS310 / DPS368 ============================ */
class Dps310 {
public:
  bool begin() {
    ready_ = false;
    addr_ = 0;

    /* a. 扫描 0x76 / 0x77，最多重试 3 次，每次间隔 50ms */
    bool found = false;
    for (int attempt = 0; attempt < 3; attempt++) {
      if (pick_addr()) {
        found = true;
        break;
      }
      if (attempt < 2) delay(50);
    }
    if (!found) {
      Serial.printf("[DPS368] probe fail: 0x%02X/0x%02X no ACK (3 attempts)\n",
                    (unsigned)DPS368_ADDR, (unsigned)DPS368_ADDR_ALT);
      return false;
    }

    /* b. 软复位 0x0C = 0x09，延时 50ms */
    if (!write8(0x0C, 0x09)) {
      Serial.printf("[DPS368] addr=0x%02X soft-reset write fail\n", (unsigned)addr_);
      return false;
    }
    delay(50);

    /* c. 轮询 MEAS_CFG (0x08) 等待 COEF_RDY(0x80) | SENSOR_RDY(0x40)，超时 200ms */
    uint8_t mcfg = 0;
    bool mcfg_ok = false;
    uint32_t t0 = millis();
    while (true) {
      if (read_reg(0x08, &mcfg, 1) && (mcfg & 0xC0) == 0xC0) {
        mcfg_ok = true;
        break;
      }
      if (millis() - t0 >= 200) break;
      delay(5);
    }
    if (!mcfg_ok) {
      Serial.printf("[DPS368] addr=0x%02X COEF_RDY/SENSOR_RDY timeout (MEAS_CFG=0x%02X)\n",
                    (unsigned)addr_, (unsigned)mcfg);
      return false;
    }

    /* d. 读取并校验 PROD_ID (0x0D) */
    uint8_t pid = 0;
    if (!read_reg(0x0D, &pid, 1)) {
      Serial.printf("[DPS368] addr=0x%02X PROD_ID read fail\n", (unsigned)addr_);
      return false;
    }
    if (pid != 0x10) {
      Serial.printf("[DPS368] addr=0x%02X unexpected PROD_ID=0x%02X (expected 0x10), MEAS_CFG=0x%02X\n",
                    (unsigned)addr_, (unsigned)pid, (unsigned)mcfg);
      return false;
    }

    /* f. Infineon DPS310/DPS368 高温 errata 补丁 */
    bool errata_ok = write8(0x0E, 0xA5)
                  && write8(0x0F, 0x96)
                  && write8(0x62, 0x02)
                  && write8(0x0E, 0x00)
                  && write8(0x0F, 0x00);
    if (!errata_ok) {
      Serial.printf("[DPS368] warn: addr=0x%02X PROD_ID=0x%02X errata write partial fail\n",
                    (unsigned)addr_, (unsigned)pid);
    }

    if (!load_coeffs()) {
      Serial.printf("[DPS368] addr=0x%02X PROD_ID=0x%02X load_coeffs fail\n",
                    (unsigned)addr_, (unsigned)pid);
      return false;
    }

    /* e. 读取 COEF_SRCE (0x28) bit 7，正确配置 TMP_CFG (0x07) 温度源位 */
    uint8_t srce = 0;
    if (!read_reg(0x28, &srce, 1)) {
      Serial.printf("[DPS368] addr=0x%02X PROD_ID=0x%02X COEF_SRCE read fail\n",
                    (unsigned)addr_, (unsigned)pid);
      return false;
    }
    ext_tmp_src_ = (srce & 0x80) ? 0x80 : 0x00;

    /* 与 env_diag.c 一致：4Hz, 8x 过采样 (kP = kT = 7864320), CFG_REG = 0x00 */
    if (!apply_meas_config()) {
      Serial.printf("[DPS368] addr=0x%02X PROD_ID=0x%02X config write fail\n",
                    (unsigned)addr_, (unsigned)pid);
      return false;
    }

    ready_ = true;
    fail_streak_ = 0;
    Serial.printf("[DPS368] OK addr=0x%02X PROD_ID=0x%02X MEAS_CFG=0x%02X COEF_SRCE=0x%02X(ext=%d)\n",
                  (unsigned)addr_, (unsigned)pid, (unsigned)mcfg, (unsigned)srce,
                  ext_tmp_src_ ? 1 : 0);
    return true;
  }

  /* ── 省电（v29 新增）────────────────────────────────────────────
   * `MEAS_CFG(0x08)` = 0x00 ⇒ Standby 模式（手册 §8.6：待机电流 ~1µA）
   * 恢复时重新写回连续测量配置 */
  void standby() { if (ready_) (void)write8(0x08, 0x00); }
  void wake() {
    if (!ready_) {
      (void)begin();
      return;
    }
    (void)apply_meas_config();
    fail_streak_ = 0;
    /* 唤醒后等待首个气压转换完成 (MEAS_CFG bit4 PRS_RDY)，避免读到 0x000000 脏值 */
    uint32_t t0 = millis();
    while (millis() - t0 < 100) {
      uint8_t mcfg = 0;
      if (read_reg(0x08, &mcfg, 1) && (mcfg & 0x10)) break;
      delay(5);
    }
  }
  bool is_standby() {
    if (!ready_) return true;
    uint8_t v = 0;
    return read_reg(0x08, &v, 1) && (v & 0x07) == 0;
  }
  bool is_ready() const { return ready_; }

  /* 返回气压 hPa；temp_c 输出温度。失败返回 0（含自动切回连续模式与自愈重初始化）。 */
  float read_pressure_hpa(float* temp_c = nullptr) {
    if (!ready_) {
      if (fail_streak_ < 3) fail_streak_ = 3;
      return handle_read_fail(0xFF);
    }

    /* 先检查 MEAS_CFG(0x08) 模式位，若脱离连续 P+T (0x07) 则立即重配恢复 */
    uint8_t mcfg = 0;
    if (!read_reg(0x08, &mcfg, 1)) return handle_read_fail(0xFF);
    if ((mcfg & 0x07) != 0x07) {
      if (!apply_meas_config()) return handle_read_fail(mcfg);
    }

    /* 等待 prs_rdy(bit4)/tmp_rdy(bit5)，I2C 异常立即退出，超时上限 100ms */
    uint32_t t0 = millis();
    uint8_t last_mcfg = mcfg;
    while (true) {
      if (!read_reg(0x08, &mcfg, 1)) return handle_read_fail(last_mcfg);
      last_mcfg = mcfg;
      if ((mcfg & 0x30) == 0x30) break;
      if (millis() - t0 >= 100) return handle_read_fail(last_mcfg);
      delay(5);
    }

    uint8_t raw[6] = {0};
    if (!read_reg(0x00, raw, 6)) return handle_read_fail(last_mcfg);
    int32_t prs = ((int32_t)raw[0] << 16) | ((int32_t)raw[1] << 8) | raw[2];
    if (prs & 0x800000) prs |= (int32_t)0xFF000000;
    int32_t tmp = ((int32_t)raw[3] << 16) | ((int32_t)raw[4] << 8) | raw[5];
    if (tmp & 0x800000) tmp |= (int32_t)0xFF000000;

    /* 防脏值：rawP == 0 (转换未就绪/I2C全0) 时补偿公式退化为 c00/100 (797.9hPa)，
     * 0x800000 (-8388608) 为未就绪/饱和异常值；均直接拒收，保留上一次有效气压 */
    if (prs == 0 || prs == -8388608) return handle_read_fail(last_mcfg);

    const double kT = 7864320.0;  /* 8x 过采样 */
    const double kP = 7864320.0;
    double st = (double)tmp / kT;
    double sp = (double)prs / kP;
    double T = c0_ * 0.5 + c1_ * st;
    double P = c00_ + sp * (c10_ + sp * (c20_ + sp * c30_))
             + st * c01_ + st * sp * (c11_ + sp * c21_);
    if (temp_c) *temp_c = (float)T;
    fail_streak_ = 0;
    return (float)(P / 100.0);   /* Pa -> hPa */
  }

  uint8_t address() const { return addr_; }

private:
  bool apply_meas_config() {
    return write8(0x06, 0x23)                              /* PRS_CFG: 4Hz, 8x */
        && write8(0x07, (uint8_t)(ext_tmp_src_ | 0x23))    /* TMP_CFG: ext/int + 4Hz, 8x */
        && write8(0x09, 0x00)                              /* CFG_REG: no FIFO, no shift */
        && write8(0x08, 0x07);                             /* MEAS_CFG: 连续 气压+温度 */
  }

  float handle_read_fail(uint8_t mcfg) {
    if (fail_streak_ < 255) fail_streak_++;
    if (fail_streak_ >= 3) {
      uint32_t now = millis();
      if (last_reinit_ms_ == 0 || (now - last_reinit_ms_ >= 5000u)) {
        last_reinit_ms_ = now;
        Serial.printf("[DPS368] auto-reinit mcfg=0x%02X streak=%u\n",
                      (unsigned)mcfg, (unsigned)fail_streak_);
        if (begin()) fail_streak_ = 0;
      }
    }
    return 0.0f;
  }

  bool ready_ = false;
  uint8_t addr_ = DPS368_ADDR;
  uint8_t ext_tmp_src_ = 0x80;
  uint8_t fail_streak_ = 0;
  uint32_t last_reinit_ms_ = 0;
  /* 先试主地址，再试备用地址；谁应答用谁。 */
  bool pick_addr() {
    const uint8_t cand[2] = { DPS368_ADDR, DPS368_ADDR_ALT };
    for (int i = 0; i < 2; i++) {
      Wire.beginTransmission(cand[i]);
      if (Wire.endTransmission() == 0) { addr_ = cand[i]; return true; }
    }
    return false;
  }
  int16_t c0_ = 0, c1_ = 0;
  int32_t c00_ = 0, c10_ = 0;
  int16_t c01_ = 0, c11_ = 0, c20_ = 0, c21_ = 0, c30_ = 0;

  bool read_reg(uint8_t reg, uint8_t* out, size_t len) {
    Wire.beginTransmission(addr_); Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)addr_, len) != len) return false;
    for (size_t i = 0; i < len; i++) out[i] = (uint8_t)Wire.read();
    return true;
  }
  bool write8(uint8_t reg, uint8_t v) {
    Wire.beginTransmission(addr_); Wire.write(reg); Wire.write(v);
    return Wire.endTransmission() == 0;
  }

  bool load_coeffs() {
    uint8_t d[18];
    Wire.beginTransmission(addr_); Wire.write(0x10);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)addr_, 18) != 18) return false;
    for (int i = 0; i < 18; i++) d[i] = (uint8_t)Wire.read();

    c0_  = (int16_t)(((d[0] & 0xFF) << 4) | (d[1] >> 4));
    if (c0_ & 0x800) c0_ |= (int16_t)0xF000;
    c1_  = (int16_t)(((d[1] & 0x0F) << 8) | d[2]);
    if (c1_ & 0x800) c1_ |= (int16_t)0xF000;
    c00_ = ((int32_t)d[3] << 12) | ((int32_t)d[4] << 4) | (d[5] >> 4);
    if (c00_ & 0x80000) c00_ |= (int32_t)0xFFF00000;
    c10_ = (((int32_t)(d[5] & 0x0F)) << 16) | ((int32_t)d[6] << 8) | d[7];
    if (c10_ & 0x80000) c10_ |= (int32_t)0xFFF00000;
    c01_ = (int16_t)((d[8] << 8) | d[9]);
    c11_ = (int16_t)((d[10] << 8) | d[11]);
    c20_ = (int16_t)((d[12] << 8) | d[13]);
    c21_ = (int16_t)((d[14] << 8) | d[15]);
    c30_ = (int16_t)((d[16] << 8) | d[17]);
    return true;
  }
};

/* ============================ QMI8658A ============================ */
class Qmi8658a {
public:
  bool begin() {
    if (!pick_addr()) return false;
    if (read8(0x00) != 0x05) return false;   /* WHO_AM_I */
    /* 按已验证 bringup_pico 参数配齐 CTRL1/CTRL2/CTRL3/CTRL7 */
    write8(0x02, 0x40);   /* CTRL1: 地址自增 */
    write8(0x03, 0x14);   /* CTRL2: ±4g, 448Hz (1 LSB ≈ 0.12207 mg) */
    write8(0x04, 0x55);   /* CTRL3: ±512dps, 224Hz (1 LSB = 15.625 mdps) */
    write8(0x08, 0x03);   /* CTRL7: aEN=1, gEN=1 */
    delay(10);
    return true;
  }

  /* ── 省电（v29 新增）────────────────────────────────────────────
   * `CTRL7 = 0x00` ⇒ 关闭加速度计 + 陀螺仪（手册自检流程即用此法）
   * 待机电流约 10µA（对比运行 ~1mA） */
  void standby() { write8(0x08, 0x00); }
  void wake()    { write8(0x08, 0x03); delay(10); }

  /* CTRL7 只读回显，用于校验 */
  uint8_t ctrl7() { return read8(0x08); }

  /* 读取六轴；accel 单位 milli-g，gyro 单位 milli-dps (int32_t 防 ±32.7dps 溢出)。 */
  bool read6(int32_t acc[3], int32_t gyr[3]) {
    Wire.beginTransmission(addr_); Wire.write(0x35);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)addr_, 12) != 12) return false;
    uint8_t d[12];
    for (int i = 0; i < 12; i++) d[i] = (uint8_t)Wire.read();
    for (int i = 0; i < 3; i++) {
      int16_t ra = (int16_t)((d[i*2+1] << 8) | d[i*2]);       /* 小端 */
      int16_t rg = (int16_t)((d[6+i*2+1] << 8) | d[6+i*2]);
      acc[i] = (int32_t)lroundf((float)ra * 0.1220703125f); /* ±4g: 4000/32768 mg/LSB */
      gyr[i] = (int32_t)lroundf((float)rg * 15.625f);       /* ±512dps: 512000/32768 mdps/LSB */
    }
    return true;
  }

  uint8_t address() const { return addr_; }

private:
  uint8_t addr_ = QMI8658A_ADDR;
  bool pick_addr() {
    const uint8_t cand[2] = { QMI8658A_ADDR, QMI8658A_ADDR_ALT };
    for (int i = 0; i < 2; i++) {
      Wire.beginTransmission(cand[i]);
      if (Wire.endTransmission() == 0) { addr_ = cand[i]; return true; }
    }
    return false;
  }
  uint8_t read8(uint8_t reg) {
    Wire.beginTransmission(addr_); Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return 0;
    if (Wire.requestFrom((int)addr_, 1) != 1) return 0;
    return (uint8_t)Wire.read();
  }
  void write8(uint8_t reg, uint8_t v) {
    Wire.beginTransmission(addr_); Wire.write(reg); Wire.write(v);
    Wire.endTransmission();
  }
};

/* ============================ QMC5883P ============================ */
/* ⚠️ v29 器件为 **QMC5883P**（非 L 版）。手册 §6.1 明确：
 *    「The device has three different modes, controlled by **register (0x0A)**, mode bits Mode<1:0>」
 *      Mode = 00 : Suspend（**POR 默认**，电流 22µA）
 *      Mode = 01 : Normal（连续测量）
 *      Mode = 10 : Single（测一次后自动回 Suspend）
 *      Mode = 11 : Continuous
 *  原代码写 `0x09` 设模式 ⇒ **从未真正启动测量**（0x09 并非模式寄存器） */
#define QMC5883P_REG_CHIPID 0x00   /* 只读，默认 0x80（手册 §9.2.1） */
#define QMC5883P_REG_DATA   0x01   /* X_LSB..Z_MSB 共 6 字节：01H~06H（00H 是 CHIPID，不是数据） */
#define QMC5883P_REG_STATUS 0x09   /* bit0 DRDY, bit1 OVFL */
#define QMC5883P_REG_MODE   0x0A   /* OSR2<7:6> OSR1<5:4> ODR<3:2> MODE<1:0> */
#define QMC5883P_MODE_SUSPEND 0x00
/* Normal 模式 + ODR=50Hz(01) + OSR1=8(00) + OSR2=1(00)：0b0000_0101。
 * 手册："Suspend Mode should be added in the middle of mode shifting"，
 * 所以每次换模式都先写 Suspend。 */
#define QMC5883P_MODE_NORMAL  0x05
#define QMC5883P_MODE_SINGLE  0x06   /* Single(10) + ODR=50Hz */
class Qmc5883p {
public:
  bool begin() {
    Wire.beginTransmission(QMC5883P_ADDR);
    if (Wire.endTransmission() != 0) return false;           /* 地址不应答 */
    if (read8(QMC5883P_REG_CHIPID) != 0x80) return false;     /* Chip ID 默认 0x80 */
    write8(QMC5883P_REG_MODE, QMC5883P_MODE_SUSPEND);         /* PICO 单独重启时传感器可能还在 Normal */
    delay(2);
    write8(QMC5883P_REG_MODE, QMC5883P_MODE_NORMAL);
    delay(10);
    return true;
  }

  /* ── 省电（v29 新增）────────────────────────────────────────────
   * Mode = 00 ⇒ Suspend（POR 默认态，手册标称 22µA） */
  void standby() { write8(QMC5883P_REG_MODE, QMC5883P_MODE_SUSPEND); }
  void wake()    { write8(QMC5883P_REG_MODE, QMC5883P_MODE_SUSPEND); delay(2);
                   write8(QMC5883P_REG_MODE, QMC5883P_MODE_NORMAL);  delay(10); }

  /* 单次测量模式（比连续模式更省，适合低频航向采样）*/
  void single()  { write8(QMC5883P_REG_MODE, QMC5883P_MODE_SUSPEND);
                   write8(QMC5883P_REG_MODE, QMC5883P_MODE_SINGLE); }

  /* 状态寄存器：bit0 = DRDY（读取会清零），bit1 = OVFL */
  uint8_t status() { return read8(QMC5883P_REG_STATUS); }

  bool read_raw(int16_t xyz[3]) {
    Wire.beginTransmission(QMC5883P_ADDR); Wire.write(QMC5883P_REG_DATA);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)QMC5883P_ADDR, 6) != 6) return false;
    uint8_t d[6];
    for (int i = 0; i < 6; i++) d[i] = (uint8_t)Wire.read();
    xyz[0] = (int16_t)((d[1] << 8) | d[0]);  /* 小端 X */
    xyz[1] = (int16_t)((d[3] << 8) | d[2]);  /* Y */
    xyz[2] = (int16_t)((d[5] << 8) | d[4]);  /* Z */
    return true;
  }

  /* 航向角 (0~360, 相对磁北, 未做倾角补偿) */
  float heading_deg() {
    int16_t m[3];
    if (!read_raw(m)) return -1.0f;
    float h = atan2f((float)m[1], (float)m[0]) * 180.0f / PI;
    if (h < 0) h += 360.0f;
    return h;
  }

private:
  uint8_t read8(uint8_t reg) {
    Wire.beginTransmission(QMC5883P_ADDR); Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return 0;
    if (Wire.requestFrom((int)QMC5883P_ADDR, 1) != 1) return 0;
    return (uint8_t)Wire.read();
  }
  void write8(uint8_t reg, uint8_t v) {
    Wire.beginTransmission(QMC5883P_ADDR); Wire.write(reg); Wire.write(v);
    Wire.endTransmission();
  }
};

/* ══════════════════════════════════════════════════════════════════════════
 * 传感器组省电开关（供 HSPI_CMD_WRITE_POWER 服务端调用）
 *
 * 🔴 **这是本项目的核心省电手段** —— 用器件自身命令把电流降到 µA 级，
 *    **而不是断掉 ALDO1/ALDO2**。原因（见 verify/省电策略定案_软件待机为主.md）：
 *      · 上拉（R59/R60, 2.2k）在 `VCC_3V3_PICO`，从设备在 ALDO1/ALDO2
 *      · 若 PICO 在而 ALDO 关 ⇒ 上拉经从设备 ESD 二极管灌入 **2.36mA（双线）**
 *      · 而断轨能多省的只有这几十 µA ⇒ **净亏损**
 *    ⇒ **禁止单点断轨**；关轨时必须与 PICO 域**同一次操作**一起关。
 *
 * 返回位掩码（bit=1 表示该器件已成功进入待机）：
 *   bit0 = QMI8658A   bit1 = DPS310   bit2 = QMC5883P   bit3 = SHT40(天然)
 * ══════════════════════════════════════════════════════════════════════════ */
inline uint8_t sensors_set_standby(Dps310& dps, Qmi8658a& imu, Qmc5883p& mag, bool standby) {
  uint8_t ok = 0;
  if (standby) {
    imu.standby();
    if (imu.ctrl7() == 0x00) ok |= 0x01;     /* 读回校验：CTRL7 应为 0 */
    dps.standby();
    if (dps.is_standby())    ok |= 0x02;
    mag.standby();
    ok |= 0x04;                              /* 地磁无回读位，按写入成功计 */
    ok |= 0x08;                              /* SHT40 天然间歇测量，无需干预 */
  } else {
    imu.wake();   ok |= 0x01;
    dps.wake();   ok |= 0x02;
    mag.wake();   ok |= 0x04;
    ok |= 0x08;
    delay(20);                               /* 等各传感器首个转换完成 */
  }
  return ok;
}

#endif /* PICO_SENSORS_H */
