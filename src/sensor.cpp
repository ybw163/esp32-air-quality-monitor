// =============================================================================
// sensor.cpp —— SCD30（CO2/温度/湿度）驱动封装
// -----------------------------------------------------------------------------
// 关键点（血泪教训，别改顺序）：
//   1) SCD30 只支持 100kHz，且会用 SCL 时钟拉伸，所以必须放宽 I2C 超时；
//   2) 测量间隔 / ASC / 温度偏移这些**配置命令必须在空闲状态下发送**，
//      连续测量运行时传感器会直接 NACK，命令被静默丢弃（读数不会有任何变化）。
//      所以流程必须是：连接检查 -> 停止测量 -> 写参数 -> 回读校验 -> 重新开测量；
//   3) 温度偏移用传感器的官方 offset 寄存器，传感器自己减，工程里不要再减第二次。
// =============================================================================
#include "sensor.h"

#include <Wire.h>
#include <math.h>

#include "SparkFun_SCD30_Arduino_Library.h"
#include "log.h"

static SCD30         s_scd;
static bool          s_online = false;
static uint16_t      s_fw     = 0;
static float         s_swTempOffset = 0.0f;  // 传感器拒绝写偏移时的软件兜底值
static SensorReading s_last   = {false, 0, 0, 0.0f, 0.0f, 0.0f};

bool sensorInit() {
  // ---- I2C 总线：100kHz + 放宽超时（SCD30 会长时间拉住 SCL）----
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, I2C_FREQ_HZ);
  Wire.setClock(I2C_FREQ_HZ);
  Wire.setTimeOut(I2C_TIMEOUT_MS);
  delay(30);  // 等传感器上电稳定（只在初始化时用一次 delay）

  // ---- 先探一下地址，能区分「没接线」和「接线了但配置失败」----
  Wire.beginTransmission(SCD30_ADDRESS);
  if (Wire.endTransmission() != 0) {
    s_online = false;
    return false;
  }

  // measBegin=false：只做连接检查（读固件版本），先别启动测量
  if (!s_scd.begin(Wire, SCD30_ASC_ENABLE, false)) {
    s_online = false;
    return false;
  }

  // ---- 软复位：把寄存器恢复默认值 ----
  // 这颗片子的 0x5403（温度偏移）写入/回读都不稳定：有时写进去、有时被 NACK、
  // 而回读又可能返回假值。上一轮万一写进去 3.0 而这次回读失败，就会「传感器减一次
  // + 软件再减一次」= 温度低 3℃。所以开机先软复位清零，之后补偿只在软件里做。
  LOG.println("[SCD30] 软复位（清空历史寄存器状态）...");
  s_scd.reset();
  delay(1500);
  if (!s_scd.isConnected()) {
    LOG.println("[SCD30] 复位后无响应，可能供电不足");
    s_online = false;
    return false;
  }

  // ---- 复位后传感器处于空闲态，正好写配置 ----
  s_scd.StopMeasurement();
  delay(50);

  s_scd.setMeasurementInterval(SCD30_INTERVAL_S);
  s_scd.setAutoSelfCalibration(SCD30_ASC_ENABLE);

  s_swTempOffset = SCD30_TEMP_OFFSET;  // 温度补偿只在这里做一次

  // 回读仅用于日志，不参与任何判断（读回不可信）
  uint16_t interval = 0;
  s_scd.getMeasurementInterval(&interval);
  const bool  ascBack = s_scd.getAutoSelfCalibration();
  const float offBack = s_scd.getTemperatureOffset();
  s_scd.getFirmwareVersion(&s_fw);

  // ---- 重新开始连续测量 ----
  s_scd.beginMeasuring();

  LOG.printf("[SCD30] 固件=0x%04X  间隔=%us(设定%d)  ASC=%d  复位后偏移=%.2fC  软件补偿=%.1fC\n",
             s_fw, (unsigned)interval, SCD30_INTERVAL_S, (int)ascBack, offBack, s_swTempOffset);

  s_online   = true;
  s_last.ok  = false;
  s_last.seq = 0;
  return true;
}

bool sensorIsOnline() { return s_online; }

uint16_t sensorFirmware() { return s_fw; }

const SensorReading& sensorLast() { return s_last; }

bool sensorPoll(bool& newData) {
  newData = false;
  if (!s_online) return false;

  // dataAvailable() 只是读一个就绪标志，很轻，可以高频调用
  if (!s_scd.dataAvailable()) return false;

  if (!s_scd.readMeasurement()) {
    // 偶发 CRC / 总线错误：不算掉线，下次再来
    return false;
  }

  s_last.co2  = s_scd.getCO2();          // 库内部已把读数缓存好，这里不会再触发 I2C
  s_last.temp = s_scd.getTemperature() - s_swTempOffset;  // 偏移见 sensorInit 的自动判断

  // 湿度软件修正（SCD30 没有湿度偏移寄存器，只能在这里补）
  s_last.humRaw = s_scd.getHumidity();
  float h = s_last.humRaw + HUM_OFFSET;
  if (h < 0.0f)   h = 0.0f;
  if (h > 100.0f) h = 100.0f;
  s_last.hum = h;

  s_last.ok   = (s_last.co2 > 0);
  s_last.seq++;

  newData = s_last.ok;
  return s_last.ok;
}
