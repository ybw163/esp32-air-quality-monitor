// =============================================================================
// calib.h —— 户外强制校准（FRC）状态机
// -----------------------------------------------------------------------------
// 用途：把设备带到户外（400~430ppm 新鲜空气），长按 BOOT 键让传感器拿真实大气
//       值重设基线，替代「常年室内会跑偏」的 ASC 自动校准。
//
// 状态流转（全程 millis 非阻塞，没有 delay）：
//   IDLE --长按--> WAIT（等稳定）--判稳--> APPLY（下发 FRC + 回读）
//        --> DONE（成功）/ FAIL（失败）--显示 CAL_RESULT_SHOW_MS--> IDLE
//   WAIT / APPLY 期间短按 = 取消，直接回 IDLE。
//
// 判稳只看「进入校准之后」收到的新读数：
//   已收样本数 >= CAL_MIN_SAMPLES，且最近 CAL_STABLE_SAMPLES 个读数的极差
//   <= CAL_STABLE_RANGE_PPM。超过 CAL_MAX_WAIT_S 仍不稳 -> FAIL。
// =============================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

// 校准状态（界面 mode 4 靠这个区分阶段）
enum CalState : uint8_t {
  CAL_ST_IDLE  = 0,  // 空闲，正常显示
  CAL_ST_WAIT  = 1,  // 等待稳定
  CAL_ST_APPLY = 2,  // 正在下发 FRC / 等回读
  CAL_ST_DONE  = 3,  // 校准成功，结果页
  CAL_ST_FAIL  = 4,  // 校准失败，结果页
};

// 界面需要的校准数据（buildUi 每次从这里拷一份进 UiData）
struct CalUi {
  uint8_t     state;     // CalState
  uint16_t    elapsedS;  // 等待已用秒数（WAIT 期间有效）
  uint16_t    remainS;   // 距离超时还剩多少秒（WAIT 期间有效）
  uint8_t     samples;   // 已收样本数（封顶 99）
  uint8_t     need;      // 判稳最少需要多少个样本
  bool        stable;    // 最近窗口是否已经稳定
  uint16_t    prevPpm;   // 校准前最后一个读数
  uint16_t    refPpm;    // 本次使用的参考值
  const char* failText;  // FAIL 时的原因（静态字面量，其它状态为 nullptr）
};

void calibBegin();                  // 开机：读 NVS 历史并打印（setup 里调用一次）
bool calibStart();                  // 进入校准（长按触发）；条件不满足返回 false
void calibCancel(const char* why);  // 取消/关闭结果页（短按触发）
void calibUpdate(bool newSample);   // 每帧调用；newSample = 这一拍有没有新读数
bool calibIsActive();               // 是否处于校准流程中（含结果页）
bool calibWantsBacklight();         // 校准期间是否要强制开背光
bool calibTakeApplied();            // 一次性：FRC 是否刚校准成功（main 用来清趋势/档位）
const CalUi& calibUi();             // 取当前界面数据
