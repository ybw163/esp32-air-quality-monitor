// =============================================================================
// button.cpp —— BOOT 键消抖 + 短按/长按识别（纯 millis，无 delay）
// -----------------------------------------------------------------------------
// 引脚：板载 BOOT 键一端接 GPIO9、一端接 GND，按下读到低电平。
// 时序：
//   电平变化 -> 等 BTN_DEBOUNCE_MS 稳定 -> 认定按下/松开
//   按下后持续 BTN_LONG_MS         -> 产生一次 BTN_LONG（只产生一次）
//   松开时未到长按时长（且够 BTN_MIN_SHORT_MS）-> 产生 BTN_SHORT
// =============================================================================
#include "button.h"

static bool     s_raw       = false;  // 最近一次读到的原始电平（true = 按下）
static uint32_t s_rawChange = 0;      // 原始电平最后一次变化的时刻
static bool     s_stable    = false;  // 消抖后的状态（true = 按下）
static uint32_t s_downMs    = 0;      // 本次按下的起始时刻
static bool     s_longFired = false;  // 本次按下已经报过长按
static bool     s_armed     = false;  // 见过一次「松开」之后才允许识别按键
static bool     s_pressArm  = false;  // 本次按下是否算数（开机按住的那次不算）
static uint8_t  s_event     = BTN_NONE;

static inline bool readRaw() { return digitalRead(PIN_BTN_BOOT) == LOW; }

void buttonInit() {
  pinMode(PIN_BTN_BOOT, INPUT_PULLUP);

  s_raw       = readRaw();
  s_rawChange = millis();
  s_stable    = s_raw;
  s_downMs    = millis();
  s_longFired = false;
  s_pressArm  = false;   // 开机就按着的那次不产生任何事件
  s_armed     = !s_raw;  // 开机没按 = 已经处于「松开了」的状态
  s_event     = BTN_NONE;
}

void buttonUpdate() {
  const bool raw = readRaw();
  const uint32_t now = millis();

  // ---- 电平抖动跟踪 ----
  if (raw != s_raw) {
    s_raw       = raw;
    s_rawChange = now;
    return;  // 等稳定再判
  }
  if ((uint32_t)(now - s_rawChange) < BTN_DEBOUNCE_MS) return;

  if (s_raw != s_stable) {
    s_stable = s_raw;
    if (s_stable) {
      // ---- 按下沿 ----
      s_downMs    = now;
      s_longFired = false;
      s_pressArm  = s_armed;
    } else {
      // ---- 松开沿：短按在这里产生（长按已经报过就不再报） ----
      const uint32_t held = now - s_downMs;
      if (s_pressArm && !s_longFired && held >= BTN_MIN_SHORT_MS) {
        s_event = BTN_SHORT;
      }
      s_pressArm = false;
      s_armed    = true;  // 松手之后，下一次按下才算数
    }
    return;
  }

  // ---- 按住期间：到点报一次长按 ----
  if (s_stable && s_pressArm && !s_longFired &&
      (uint32_t)(now - s_downMs) >= BTN_LONG_MS) {
    s_longFired = true;
    s_event     = BTN_LONG;
  }
}

BtnEvent buttonTakeEvent() {
  const uint8_t e = s_event;
  s_event = BTN_NONE;
  return (BtnEvent)e;
}

bool buttonIsDown() { return s_stable; }

uint32_t buttonHoldMs() {
  if (!s_stable || !s_pressArm) return 0;
  return millis() - s_downMs;
}
