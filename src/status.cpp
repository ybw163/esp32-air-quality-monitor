// =============================================================================
// status.cpp —— 状态映射实现（纯函数）
// =============================================================================
#include "status.h"

// ---------------------------------------------------------------------------
// 阈值表：ups[i] = 从第 i 档升到 i+1 档所需的下限
//          downs[i] = 从第 i 档降到 i-1 档所需的上限
// 最高档 / 最低档放一个不可能越界的值，循环自然终止。
// ---------------------------------------------------------------------------
static const uint16_t kCo2Up  [3] = {CO2_TH1_UP,  CO2_TH2_UP,  CO2_TH3_UP};
static const uint16_t kCo2Down[4] = {0, CO2_TH1_DOWN, CO2_TH2_DOWN, CO2_TH3_DOWN};

static const float kTempUp  [3] = {TEMP_TH1_UP,  TEMP_TH2_UP,  TEMP_TH3_UP};
static const float kTempDown[4] = {0.0f, TEMP_TH1_DOWN, TEMP_TH2_DOWN, TEMP_TH3_DOWN};

static const float kHumUp  [3] = {HUM_TH1_UP,  HUM_TH2_UP,  HUM_TH3_UP};
static const float kHumDown[4] = {0.0f, HUM_TH1_DOWN, HUM_TH2_DOWN, HUM_TH3_DOWN};

// ---------------------------------------------------------------------------
// 带迟滞的档位推进
//   先升档：达到 *_UP 才上去
//   再降档：跌破 *_DOWN 才下来
//   夹在两个阈值之间时保持原档 —— 这就是迟滞，避免临界值抖动
// ---------------------------------------------------------------------------
uint8_t co2LevelStep(uint8_t cur, uint16_t ppm) {
  if (cur > 3) cur = 3;
  while (cur < 3 && ppm >= kCo2Up[cur])  cur++;
  while (cur > 0 && ppm <= kCo2Down[cur]) cur--;
  return cur;
}

uint8_t tempLevelStep(uint8_t cur, float tempC) {
  if (cur > 3) cur = 3;
  while (cur < 3 && tempC >= kTempUp[cur])  cur++;
  while (cur > 0 && tempC <= kTempDown[cur]) cur--;
  return cur;
}

uint8_t humLevelStep(uint8_t cur, float rh) {
  if (cur > 3) cur = 3;
  while (cur < 3 && rh >= kHumUp[cur])  cur++;
  while (cur > 0 && rh <= kHumDown[cur]) cur--;
  return cur;
}

// ---------------------------------------------------------------------------
// 档位 -> 颜色 + 文本
// ---------------------------------------------------------------------------
StatusStyle co2Style(uint8_t level) {
  switch (level) {
    case 0:  return {C_FRESH,  "清新"};
    case 1:  return {C_NORMAL, "一般"};
    case 2:  return {C_WARN,   "偏高"};
    default: return {C_BAD,    "闷热"};
  }
}

StatusStyle tempStyle(uint8_t level) {
  switch (level) {
    case 0:  return {C_COOL,   "偏冷"};
    case 1:  return {C_FRESH,  "舒适"};
    case 2:  return {C_WARN,   "偏热"};
    default: return {C_BAD,    "过热"};
  }
}

StatusStyle humStyle(uint8_t level) {
  switch (level) {
    case 0:  return {C_WARN,   "干燥"};
    case 1:  return {C_FRESH,  "适宜"};
    case 2:  return {C_COOL,   "偏潮"};
    default: return {C_INDIGO, "潮湿"};
  }
}

// ---------------------------------------------------------------------------
// 时间卡前景色：06-10 清晨 / 11-16 白天 / 17-20 傍晚 / 21-05 夜间
// ---------------------------------------------------------------------------
uint16_t clockColor(uint8_t hour) {
  if (hour >= 6  && hour <= 10) return C_TIME_DAWN;
  if (hour >= 11 && hour <= 16) return C_TIME_DAY;
  if (hour >= 17 && hour <= 20) return C_TIME_DUSK;
  return C_TIME_NIGHT;
}

// ---------------------------------------------------------------------------
// RGB565 线性混合：把 fg 以 pct% 混到 bg 上
// 先拆成 5/6/5 三个通道分别插值，再打包回去。
// ---------------------------------------------------------------------------
static inline uint8_t c5to8(uint8_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t c6to8(uint8_t v) { return (uint8_t)((v << 2) | (v >> 4)); }

uint16_t blendColor(uint16_t fg, uint16_t bg, uint8_t pct) {
  if (pct > 100) pct = 100;

  const uint8_t fr = c5to8((fg >> 11) & 0x1F);
  const uint8_t fgg = c6to8((fg >> 5) & 0x3F);
  const uint8_t fb = c5to8(fg & 0x1F);

  const uint8_t br = c5to8((bg >> 11) & 0x1F);
  const uint8_t bgg = c6to8((bg >> 5) & 0x3F);
  const uint8_t bb = c5to8(bg & 0x1F);

  const uint8_t r = (uint8_t)((fr * pct + br * (100 - pct)) / 100);
  const uint8_t g = (uint8_t)((fgg * pct + bgg * (100 - pct)) / 100);
  const uint8_t b = (uint8_t)((fb * pct + bb * (100 - pct)) / 100);

  return RGB565(r, g, b);
}
