// =============================================================================
// status.h —— 状态映射（纯函数，不碰屏幕 / 传感器 / 网络）
// -----------------------------------------------------------------------------
// 所有「读数 -> 档位 -> 颜色 + 状态文本」的判断集中在这里：
//   * 带迟滞的档位推进：ups 阈值升档、downs 阈值降档，临界值不会来回闪；
//   * 同一档位既能取颜色也能取中文文案，界面层不需要再写 if/else；
//   * 全部是纯函数（无 static 状态），换档记忆由调用方持有。
// =============================================================================
#pragma once

#include <stdint.h>

#include "config.h"

// 一种状态的显示属性
struct StatusStyle {
  uint16_t    color;  // RGB565
  const char* text;   // 中文状态文本（静态字面量）
};

// ---- 带迟滞的档位推进（纯函数）----
// cur 是上一档（0~3），返回新档；升档看 *_UP，降档看 *_DOWN
uint8_t co2LevelStep (uint8_t cur, uint16_t ppm);
uint8_t tempLevelStep(uint8_t cur, float tempC);
uint8_t humLevelStep (uint8_t cur, float rh);

// ---- 档位 -> 颜色 + 文本 ----
StatusStyle co2Style (uint8_t level);  // 0 清新 / 1 一般 / 2 偏高 / 3 闷热
StatusStyle tempStyle(uint8_t level);  // 0 偏冷 / 1 舒适 / 2 偏热 / 3 过热
StatusStyle humStyle (uint8_t level);  // 0 干燥 / 1 适宜 / 2 偏潮 / 3 潮湿

// ---- 时间卡前景色：按小时分四段 ----
uint16_t clockColor(uint8_t hour);

// ---- 颜色混合：把 fg 以 pct% 混到 bg 上（做徽章浅底）----
uint16_t blendColor(uint16_t fg, uint16_t bg, uint8_t pct);
