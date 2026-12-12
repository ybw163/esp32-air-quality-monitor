// =============================================================================
// display.h —— 屏幕与界面接口
// -----------------------------------------------------------------------------
// 对外提供：初始化、整屏静态布局、按变化局部重绘、分阶段测试页、背光控制。
// 所有数值都通过 UiData 结构体传进来，界面层不直接读传感器/网络。
// =============================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

// 界面需要的全部数据
struct UiData {
  bool     sensorOk;      // 传感器是否在线
  bool     warming;       // 是否处于预热阶段
  uint8_t  warmStep;      // 预热进度（第几次读数）
  uint8_t  warmTotal;     // 预热总次数

  bool     co2Valid;      // 本次读数是否有效
  uint16_t co2;           // CO2 ppm
  float    temp;          // 温度 °C（已减去偏移）
  float    hum;           // 湿度 %RH
  uint8_t  level;         // CO2 档位 0~3（已迟滞）
  uint8_t  tempLevel;     // 温度档位 0~3（已迟滞）
  uint8_t  humLevel;      // 湿度档位 0~3（已迟滞）
  int8_t   trend;         // 趋势 -1 下降 / 0 平稳 / 1 上升

  uint8_t  wifiState;     // 0 未连接 / 1 连接中 / 2 已连接
  int8_t   rssi;          // WiFi 信号强度 dBm
  bool     ntpSynced;     // 是否完成过 NTP 校时
  bool     clockValid;    // 当前时间是否可用
  uint8_t  hour;          // 0~23，时间卡按时段变色用

  char     dateStr[12];   // "2026-12-08"
  char     timeStr[8];    // "22:58"（不含秒）

  // ---- 户外强制校准（calib.cpp 提供，CO2 卡 mode 4 用）----
  uint8_t  calState;      // 0 空闲 / 1 等待稳定 / 2 正在写入 / 3 成功 / 4 失败
  uint16_t calElapsedS;   // 等待已用秒数
  uint16_t calRemainS;    // 距离超时剩余秒数
  uint8_t  calSamples;    // 已收样本数
  uint8_t  calNeed;       // 判稳需要的最少样本数
  bool     calStable;     // 最近窗口是否稳定
  uint16_t calPrevPpm;    // 校准前最后一个读数
  uint16_t calRefPpm;     // 校准参考值
  const char* calFailText;// 失败原因（calState=4 时有效，可能为 nullptr）

  uint8_t  btnHoldPct;    // BOOT 键长按进度 0~100（0 = 没按住），用于徽章提示
};

// ---------------- 基础 ----------------
bool displayInit();                                   // 初始化屏幕，成功返回 true
void displayBootMessage(const char* l1, const char* l2); // 开机/错误提示页
void displaySelfTest(uint8_t page);                   // 阶段1：屏幕自检页 0/1/2

// ---------------- 主界面 ----------------
void uiDrawStatic();                                  // 画一次不会变的静态元素
void uiUpdate(const UiData& d, bool force);           // 按变化局部重绘
void uiDebugSensor(const UiData& d);                  // 阶段2：传感器调试页
void uiDebugClock(const UiData& d);                   // 阶段3：时间/WiFi 调试页

// ---------------- 主题 / 背光 ----------------
void backlightSetPercent(uint8_t pct);                // 按百分比设置亮度
void backlightSet(uint8_t duty);                      // 直接设 0~255，0 = 关背光
uint8_t backlightTargetForTime(int hour, int minute); // 算出该时刻应有的亮度
void backlightApplyByTime(int hour, int minute);      // 按时段计算并设置亮度
bool nightThemeActive(int hour, int minute);          // 当前是否应使用夜间主题
void uiSetNightTheme(bool night);                     // 切换主题（改完需要重画整屏）
bool uiIsNightTheme();                                // 当前是否夜间主题
