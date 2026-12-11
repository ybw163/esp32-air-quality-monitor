// =============================================================================
// wifi_time.h —— WiFi 连接 + NTP 对时 + 本地时钟接口
// -----------------------------------------------------------------------------
// WiFi 与时间对界面只暴露三个东西：连接状态、信号强度、能不能取到时间。
// 断网时 ESP32 内部 RTC 继续走时，界面照常显示，只是角标变成红色。
// =============================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

// WiFi 状态（与界面 ui.wifiState 对应）
#define WIFI_ST_OFFLINE     0  // 未连接
#define WIFI_ST_CONNECTING  1  // 连接中 / 重连中
#define WIFI_ST_ONLINE      2  // 已连接

void    wifiTimeBegin();                 // 启动联网（非阻塞）
void    wifiTimeLoop();                  // 需要每帧调用（内部自带节拍）
uint8_t wifiState();                     // 当前状态
int8_t  wifiRssi();                       // 信号强度 dBm
bool    ntpSynced();                      // 是否成功对过时（本次开机）
bool    clockValid();                     // 当前时间是否可信

// 取时间：dateStr 形如 "2026-12-08"，hmStr 形如 "22:58"
// 时间无效时写入占位符；hourOut / minOut 可传 nullptr
bool clockGet(char* dateStr, size_t dsz, char* hmStr, size_t tsz,
              int* hourOut = nullptr, int* minOut = nullptr);
