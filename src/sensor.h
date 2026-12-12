// =============================================================================
// sensor.h —— SCD30 传感器接口
// -----------------------------------------------------------------------------
// 只负责「找到传感器 / 设置参数 / 非阻塞读出新数据 / 写强制校准」，不做界面逻辑。
//   * 温度：传感器内部偏移寄存器在初始化时写 0，再减 config.h 的 SCD30_TEMP_OFFSET
//     （纯软件补偿，只减一次）；
//   * 湿度：传感器内部没有湿度偏移寄存器，只在软件里加 HUM_OFFSET；
//   * 掉线：超过 SCD30_STALE_TIMEOUT_MS 没有新读数就判掉线（s_online=false）。
// =============================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

struct SensorReading {
  bool     ok;      // 本次数据是否有效
  uint32_t seq;     // 读数序号
  uint16_t co2;     // ppm
  float    temp;    // °C
  float    hum;     // %RH（已加 HUM_OFFSET 修正）
  float    humRaw;  // %RH（传感器原始值，调试用）
};

bool  sensorInit();                  // 初始化 I2C 并启动连续测量（约 1.6s 阻塞，仅开机/重连时调用）
bool  sensorIsOnline();              // 传感器是否在线（断线超时后会变 false）
uint16_t sensorFirmware();           // 固件版本（调试用）
bool  sensorPoll(bool& newData);     // 轮询：有新数据时 newData=true
const SensorReading& sensorLast();   // 最近一次有效读数

// ---- 开机读出的寄存器状态（只用于打日志）----
bool     sensorAscEnabled();         // ASC 回读（0x5306）
uint16_t sensorFrcReadback();        // FRC 回读（0x5204）
                                     //   注意：官方文档说这个值是「最近一次用过的参考值」，
                                     //   存在易失区，重新上电后固定返回 400ppm——所以开机读到
                                     //   400 不代表校准丢了，只作参考。

// ---- 强制校准（FRC，户外手动校准用）----
//   在连续测量进行中直接下发，不需要先 StopMeasurement（官方要求保持连续测量）。
//   refPpm 有效范围 400~2000；成功时 *readback 填回读到的参考值。
//   返回 true 仅代表「命令被传感器 ACK」，回读可能滞后于下一个测量周期。
bool sensorApplyFrc(uint16_t refPpm, uint16_t* readback);
uint16_t sensorReadFrc();            // 只回读当前 FRC 参考值（0x5204）
