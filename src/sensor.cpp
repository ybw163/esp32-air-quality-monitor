// =============================================================================
// sensor.cpp —— SCD30（CO2/温度/湿度）驱动封装
// -----------------------------------------------------------------------------
// 关键点（血泪教训，别改顺序）：
//   1) SCD30 只支持 100kHz，且会用 SCL 时钟拉伸，所以必须放宽 I2C 超时；
//   2) 测量间隔 / ASC / 温度偏移这些**配置命令必须在空闲状态下发送**，
//      连续测量运行时传感器会直接 NACK，命令被静默丢弃（读数不会有任何变化）。
//      所以流程必须是：连接检查 -> 停止测量 -> 写参数 -> 回读校验 -> 重新开测量；
//      （唯一例外是强制校准 FRC 0x5204：官方要求**在连续测量中**下发，见 sensorApplyFrc）
//   3) 温度偏移用软件补偿：初始化时先把传感器内部 0x5403 写成 0，
//      之后只在代码里减 SCD30_TEMP_OFFSET，保证只减一次；
//   4) 掉线判定：超过 SCD30_STALE_TIMEOUT_MS 没有新读数就置 offline，
//      界面据此显示「--/故障」，main 的退避逻辑会自动重连。
//
// 关于开机软复位（2026-12-12 查官方 Interface Description 1.3.10 确认）：
//   软复位（0xD304）只是让系统控制器重启、并**重新加载**所有已校准数据，
//   而传感器默认每次测量前都会重新加载这些校准数据。也就是说：
//   软复位**不会**清掉 FRC 强制校准值、ASC 参数和温度偏移（它们都在 NVM 里）。
//   所以这里的复位不会破坏户外校准结果，保留它只为把 I2C 从异常态拉回干净状态；
//   反过来说，复位也清不掉历史温度偏移——要清只能显式写 0，见下面 sensorInit。
// =============================================================================
#include "sensor.h"

#include <Wire.h>
#include <math.h>

#include "SparkFun_SCD30_Arduino_Library.h"
#include "log.h"

static SCD30         s_scd;
static bool          s_online = false;
static uint16_t      s_fw     = 0;
static bool          s_ascOn  = false;  // 开机回读到的 ASC 状态
static uint16_t      s_frcRb  = 0;      // 开机回读到的 FRC 参考值
static float         s_swTempOffset = 0.0f;  // 软件温度补偿值
static SensorReading s_last   = {false, 0, 0, 0.0f, 0.0f, 0.0f};

// 最后一次「确认拿到新数据」的时刻：掉线判定的唯一依据。
// 初始化成功时也重置一次，这样「接上了但一直不给数据」也能被判掉线。
static uint32_t      s_lastDataMs = 0;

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

  // ---- 软复位：把 I2C 状态机拉回干净状态 ----
  // 注意：复位不会清校准值（见文件头说明），校准值存在 NVM 里、复位后照常重新加载。
  LOG.println("[SCD30] 软复位（不改变已存的校准参数）...");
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

  // ---- 温度偏移统一放在软件里：先把传感器内部寄存器写 0 ----
  // 历史遗留：这颗片子的 0x5403 写入/回读都不稳，万一之前写进去过 3.0，
  // 就会出现「传感器减一次 + 软件再减一次」= 温度低 3℃。软复位清不掉它，
  // 所以这里显式归零；回读仍不可信，只作日志。
  const float offBack = s_scd.getTemperatureOffset();
  if (fabsf(offBack) > 0.05f) {
    const bool ok0 = s_scd.setTemperatureOffset(0.0f);
    LOG.printf("[SCD30] 内部温度偏移回读 %.2fC -> 写 0 %s\n",
               offBack, ok0 ? "成功" : "失败（仅记录，软件补偿照旧）");
  }
  s_swTempOffset = SCD30_TEMP_OFFSET;  // 温度补偿只在这里做一次

  s_scd.setMeasurementInterval(SCD30_INTERVAL_S);
  s_scd.setAutoSelfCalibration(SCD30_ASC_ENABLE);

#if SCD30_PRESSURE_COMP_ENABLE
  // 气压补偿会覆盖海拔设置（官方 1.3.1），两者只取其一
  const bool pressUsed = (SCD30_AMBIENT_MBAR >= 700 && SCD30_AMBIENT_MBAR <= 1200);
  if (!pressUsed && SCD30_ALTITUDE_M > 0) {
    s_scd.setAltitudeCompensation(SCD30_ALTITUDE_M);
  }
#endif

  // 回读仅用于日志，不参与任何判断（读回不可信）
  uint16_t interval = 0;
  s_scd.getMeasurementInterval(&interval);
  s_ascOn = s_scd.getAutoSelfCalibration();
  s_scd.getFirmwareVersion(&s_fw);
  s_frcRb = sensorReadFrc();

  // ---- 重新开始连续测量 ----
#if SCD30_PRESSURE_COMP_ENABLE
  if (pressUsed) s_scd.beginMeasuring(SCD30_AMBIENT_MBAR);  // 气压在启动命令里传
  else           s_scd.beginMeasuring();
#else
  s_scd.beginMeasuring();
#endif

  LOG.printf("[SCD30] 固件=0x%04X  间隔=%us(设定%d)  ASC=%d  内部偏移回读=%.2fC  软件补偿=%.1fC\n",
             s_fw, (unsigned)interval, SCD30_INTERVAL_S, (int)s_ascOn, offBack, s_swTempOffset);
#if SCD30_PRESSURE_COMP_ENABLE
  if (pressUsed)
    LOG.printf("[SCD30] 气压补偿 %u mbar\n", (unsigned)SCD30_AMBIENT_MBAR);
  else
    LOG.printf("[SCD30] 海拔补偿 %u m\n", (unsigned)SCD30_ALTITUDE_M);
#else
  LOG.println("[SCD30] 气压/海拔补偿：关闭");
#endif
  // 开机状态汇总（任务要求的一行日志）：ASC / FRC 回读 / 固件
  LOG.printf("[SCD30] 开机状态 ASC=%d  FRC回读=%uppm(重启后回400属正常，非校准丢失)  固件=0x%04X\n",
             (int)s_ascOn, (unsigned)s_frcRb, s_fw);

  s_online     = true;
  s_lastDataMs = millis();  // 从这里开始算掉线超时
  s_last.ok    = false;
  s_last.seq   = 0;
  return true;
}

bool sensorIsOnline() { return s_online; }

uint16_t sensorFirmware() { return s_fw; }

bool sensorAscEnabled() { return s_ascOn; }

uint16_t sensorFrcReadback() { return s_frcRb; }

const SensorReading& sensorLast() { return s_last; }

bool sensorPoll(bool& newData) {
  newData = false;
  if (!s_online) return false;

  // ---- 掉线判定：太久没有新读数就当传感器掉了 ----
  // 拔线时 dataAvailable() 一直返回 0（读寄存器失败），旧代码会永远保持在线，
  // 屏幕停在最后一个读数上；这里用「最后一次有效读数时间」兜底。
  if ((uint32_t)(millis() - s_lastDataMs) >= SCD30_STALE_TIMEOUT_MS) {
    s_online = false;
    s_last.ok = false;  // 读数作废：界面立刻转「--/故障」，不再显示旧值
    LOG.printf("[SCD30] 超过 %lus 没有新读数，判定掉线\n",
               (unsigned long)(SCD30_STALE_TIMEOUT_MS / 1000));
    return false;
  }

  // dataAvailable() 只是读一个就绪标志，很轻，可以高频调用
  if (!s_scd.dataAvailable()) return false;

  if (!s_scd.readMeasurement()) {
    // 偶发 CRC / 总线错误：不算掉线，下次再来
    return false;
  }

  s_last.co2  = s_scd.getCO2();          // 库内部已把读数缓存好，这里不会再触发 I2C
  s_last.temp = s_scd.getTemperature() - s_swTempOffset;  // 软件补偿（传感器内部已归零）

  // 湿度软件修正（SCD30 没有湿度偏移寄存器，只能在这里补）
  s_last.humRaw = s_scd.getHumidity();
  float h = s_last.humRaw + HUM_OFFSET;
  if (h < 0.0f)   h = 0.0f;
  if (h > 100.0f) h = 100.0f;
  s_last.hum = h;

  s_last.ok   = (s_last.co2 > 0);
  s_last.seq++;

  if (s_last.ok) {
    s_lastDataMs = millis();  // 只有真正拿到有效读数才刷新存活时间
    newData = true;
  }
  return s_last.ok;
}

// ---------------------------------------------------------------------------
// 强制校准（FRC）
//   官方 Interface Description 1.3.7：
//     * 必须处于连续测量模式（不要先 StopMeasurement）；
//     * 参考值 400~2000ppm；
//     * 建议稳定环境、2s 间隔连续跑 2 分钟以上再下发（本机 30s 间隔，
//       用「收够 CAL_MIN_SAMPLES 个样本 + 判稳」来保证）；
//     * 设定值会覆盖 ASC 的结果，反之亦然（所以 ASC 默认关闭）。
//   回读 0x5204 拿到的是「最近用过的参考值」，不是 CO2 偏移量。
// ---------------------------------------------------------------------------
bool sensorApplyFrc(uint16_t refPpm, uint16_t* readback) {
  if (readback) *readback = 0;
  if (!s_online) return false;
  if (refPpm < 400 || refPpm > 2000) {
    LOG.printf("[CAL] 参考值 %uppm 超出 400~2000，拒绝下发\n", (unsigned)refPpm);
    return false;
  }

  const bool sent = s_scd.setForcedRecalibrationFactor(refPpm);
  if (!sent) {
    LOG.println("[CAL] FRC 命令未被传感器 ACK");
    return false;
  }

  // 立刻回读一次（可能还是旧值，真正确认由调用方按时间窗口轮询）
  const uint16_t rb = sensorReadFrc();
  if (readback) *readback = rb;
  return true;
}

uint16_t sensorReadFrc() {
  uint16_t v = 0;
  if (!s_scd.getForcedRecalibration(&v)) return 0;
  s_frcRb = v;
  return v;
}
