// =============================================================================
// sensor.h —— SCD30 传感器接口
// -----------------------------------------------------------------------------
// 只负责「找到传感器 / 设置参数 / 非阻塞读出新数据」，不做任何界面逻辑。
// 读到的温度已经由传感器内部应用了 config.h 里的 SCD30_TEMP_OFFSET。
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

bool  sensorInit();                  // 初始化 I2C 并启动连续测量
bool  sensorIsOnline();              // 传感器是否在线
uint16_t sensorFirmware();           // 固件版本（调试用）
bool  sensorPoll(bool& newData);     // 轮询：有新数据时 newData=true
const SensorReading& sensorLast();   // 最近一次有效读数
