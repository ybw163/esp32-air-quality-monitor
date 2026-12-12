// =============================================================================
// calib.cpp —— 户外强制校准（FRC）实现
// -----------------------------------------------------------------------------
// 时序依据（Sensirion SCD30 Interface Description v0.91）：
//   1.3.7 Set Forced Recalibration value (FRC)
//     * 0x5204，参数 uint16，参考值必须落在 400ppm <= cref <= 2000ppm；
//     * 「传感器需在稳定环境、连续测量模式下以 2 秒间隔跑至少 2 分钟」再下发；
//       本机固定 30 秒间隔（不改测量节奏），改用「至少 9 个新样本（约 4.5 分钟）
//       + 最近 6 个极差 <= 30ppm」来满足同样的稳定前提；
//     * 不要先 StopMeasurement：命令就是在连续测量中下发的；
//     * FRC 值存 NVM，掉电重启后仍然生效；设定 FRC 会覆盖 ASC 的结果（反之亦然）。
//   回读 0x5204 得到的是「最近用过的参考值」，不是 CO2 偏移量；
//   该值存在易失区，重新上电后会回到 400ppm（所以开机读到 400 是正常的）。
//
// 全程非阻塞：所有等待都用 millis 差值和状态，不用 delay()。
// =============================================================================
#include "calib.h"

#include <Preferences.h>
#include <time.h>

#include "log.h"
#include "sensor.h"
#include "wifi_time.h"

// 判稳窗口上限检查：太小没法判稳，太大浪费 RAM（内存紧张，只留小数组）
static_assert(CAL_STABLE_SAMPLES >= 2 && CAL_STABLE_SAMPLES <= 16,
              "CAL_STABLE_SAMPLES 必须在 2~16 之间");
static_assert(CAL_MIN_SAMPLES >= 1, "CAL_MIN_SAMPLES 至少为 1");
static_assert(CAL_REF_PPM >= 400 && CAL_REF_PPM <= 2000,
              "CAL_REF_PPM 必须在 400~2000 之间（传感器硬性要求）");

// ---- 失败原因（静态字面量，直接给界面用）----
static const char* const kFailUnstable = "不稳定，请换通风处重试";
static const char* const kFailOffline  = "传感器掉线，已中止";
static const char* const kFailWrite    = "写入失败，请重试";

// ---- 状态机内部状态 ----
static uint8_t   s_state      = CAL_ST_IDLE;
static uint32_t  s_stateMs    = 0;      // 进入当前状态的时刻
static uint32_t  s_deadlineMs = 0;      // WAIT 的超时时刻
static uint32_t  s_resultMs   = 0;      // 结果页到期时刻
static uint32_t  s_pollMs     = 0;      // 回读轮询节拍

static uint16_t  s_win[CAL_STABLE_SAMPLES];  // 判稳滑动窗口（只存最近几个读数）
static uint8_t   s_winN    = 0;         // 窗口里已经填了几个
static uint8_t   s_winHead = 0;         // 环形写指针
static uint16_t  s_samples = 0;         // 进入校准后收到的样本总数
static uint16_t  s_range   = 0;         // 最近窗口的极差（max-min）
static bool      s_stable  = false;
static uint16_t  s_lastPpm = 0;         // 最近一个样本

static uint16_t  s_prevPpm = 0;         // 校准前最后一个读数（下发 FRC 时快照）
static uint16_t  s_refPpm  = CAL_REF_PPM;
static uint16_t  s_readback = 0;        // 回读到的参考值

static bool      s_frcSent = false;     // FRC 命令已经发出去
static const char* s_failText = nullptr;
static bool      s_applied = false;     // 一次性标志：校准已生效

// ---- NVS 历史（最近一次校准信息）----
static Preferences s_prefs;
static bool     s_nvsOk   = false;
static uint16_t s_hisCount = 0;
static uint16_t s_hisRef   = 0;
static uint32_t s_hisTime  = 0;  // UNIX 时间戳；0 = 当时没校时（时间未知）

// ---------------------------------------------------------------------------
// NVS 历史
// ---------------------------------------------------------------------------
static void formatEpoch(uint32_t t, char* out, size_t n) {
  if (t == 0) {
    snprintf(out, n, "未知(当时未校时)");
    return;
  }
  const time_t tt = (time_t)t;
  struct tm tmv;
  localtime_r(&tt, &tmv);
  strftime(out, n, "%Y-%m-%d %H:%M", &tmv);
}

void calibBegin() {
  s_nvsOk = s_prefs.begin(CAL_NVS_NAMESPACE, false);
  if (!s_nvsOk) {
    LOG.println("[CAL] NVS 打开失败，校准信息不会被保存");
    return;
  }
  s_hisCount = s_prefs.getUShort("n", 0);
  s_hisRef   = s_prefs.getUShort("ref", 0);
  s_hisTime  = s_prefs.getUInt("t", 0);

  if (s_hisCount == 0) {
    LOG.println("[CAL] 历史：还没做过强制校准（ASC 已关闭，基线会随老化缓慢漂移）");
    return;
  }
  char tb[24];
  formatEpoch(s_hisTime, tb, sizeof(tb));
  LOG.printf("[CAL] 历史：共校准 %u 次  上次参考=%uppm  上次时间=%s\n",
             (unsigned)s_hisCount, (unsigned)s_hisRef, tb);
}

// 校准成功时写一次 flash（不在 loop 里反复写）
static void saveHistory() {
  s_hisCount = (s_hisCount < 0xFFFF) ? (uint16_t)(s_hisCount + 1) : 0xFFFF;
  s_hisRef   = s_refPpm;
  // 只在时间可信时记录时间；否则记 0（表示这次校准的时间未知）
  s_hisTime  = clockValid() ? (uint32_t)time(nullptr) : 0;

  if (s_nvsOk) {
    s_prefs.putUShort("n", s_hisCount);
    s_prefs.putUShort("ref", s_hisRef);
    s_prefs.putUInt("t", s_hisTime);
  }

  char tb[24];
  formatEpoch(s_hisTime, tb, sizeof(tb));
  LOG.printf("[CAL] 已写入 NVS：第 %u 次校准  参考=%uppm  时间=%s\n",
             (unsigned)s_hisCount, (unsigned)s_hisRef, tb);
}

// ---------------------------------------------------------------------------
// 判稳窗口
// ---------------------------------------------------------------------------
static void resetWindow() {
  s_winN    = 0;
  s_winHead = 0;
  s_samples = 0;
  s_range   = 0;
  s_stable  = false;
  s_lastPpm = 0;
}

// 收一个新读数：入环形窗口并重算极差 / 稳定判定
static void pushSample(uint16_t ppm) {
  s_win[s_winHead] = ppm;
  s_winHead = (uint8_t)((s_winHead + 1) % CAL_STABLE_SAMPLES);
  if (s_winN < CAL_STABLE_SAMPLES) s_winN++;
  if (s_samples < 0xFFFF) s_samples++;
  s_lastPpm = ppm;

  // 极差只看窗口里已有的点（不足窗口长度时按已有数量算）
  uint16_t mn = 0xFFFF, mx = 0;
  for (uint8_t i = 0; i < s_winN; i++) {
    const uint16_t v = s_win[i];
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  s_range = (s_winN >= 2) ? (uint16_t)(mx - mn) : 0;

  // 两个条件都满足才算稳定：样本够多 + 窗口够满 + 极差够小
  s_stable = (s_samples >= CAL_MIN_SAMPLES) &&
             (s_winN >= CAL_STABLE_SAMPLES) &&
             (s_range <= CAL_STABLE_RANGE_PPM);
}

// ---------------------------------------------------------------------------
// 状态切换
// ---------------------------------------------------------------------------
static void enterIdle(const char* why) {
  if (s_state != CAL_ST_IDLE) {
    LOG.printf("[CAL] 结束校准，返回正常显示（%s）\n", why ? why : "-");
  }
  s_state    = CAL_ST_IDLE;
  s_frcSent  = false;
  s_failText = nullptr;
  resetWindow();
}

static void enterFail(const char* reason) {
  s_state      = CAL_ST_FAIL;
  s_failText   = reason ? reason : "校准失败";
  s_resultMs   = millis() + CAL_RESULT_SHOW_MS;
  s_frcSent    = false;
  LOG.printf("[CAL] 失败：%s（已等 %lus，收 %u 个样本）\n", s_failText,
             (unsigned long)((millis() - s_stateMs) / 1000), (unsigned)s_samples);
}

static void enterDone(uint16_t readback, bool verified) {
  s_state    = CAL_ST_DONE;
  s_resultMs = millis() + CAL_RESULT_SHOW_MS;
  s_applied  = true;
  saveHistory();
  LOG.printf("[CAL] 成功：校准前 %uppm -> 参考 %uppm  回读=%uppm%s  用时 %lus\n",
             (unsigned)s_prevPpm, (unsigned)s_refPpm, (unsigned)readback,
             verified ? "" : "（未确认）",
             (unsigned long)((millis() - s_stateMs) / 1000));
  if (!verified) {
    LOG.println("[CAL] 注意：回读值一直没变成参考值，命令已被 ACK 但未能确认，"
                "请以校准后的实际读数为准");
  }
}

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------
bool calibStart() {
  if (s_state != CAL_ST_IDLE) return false;

  s_stateMs   = millis();
  s_refPpm    = CAL_REF_PPM;
  s_prevPpm   = 0;
  s_readback  = 0;
  s_frcSent   = false;
  s_failText  = nullptr;
  resetWindow();

  LOG.println("[CAL] ===== 长按触发：户外强制校准 =====");
  LOG.println("[CAL] 提示：背风通风处，不要对着传感器呼气；刚到户外先放几分钟让传感器适应温度");
  LOG.printf("[CAL] 判稳条件：至少 %u 个新读数，最近 %u 个极差 <= %uppm；上限 %us\n",
             (unsigned)CAL_MIN_SAMPLES, (unsigned)CAL_STABLE_SAMPLES,
             (unsigned)CAL_STABLE_RANGE_PPM, (unsigned)CAL_MAX_WAIT_S);

  if (!sensorIsOnline()) {
    LOG.println("[CAL] 传感器不在线，无法校准");
    enterFail(kFailOffline);  // 仍然进结果页，让屏幕给出明确提示
    return false;
  }

  s_state      = CAL_ST_WAIT;
  s_deadlineMs = s_stateMs + (uint32_t)CAL_MAX_WAIT_S * 1000UL;
  LOG.println("[CAL] 开始等待稳定（只用进入校准之后的新读数）");
  return true;
}

void calibCancel(const char* why) {
  if (s_state == CAL_ST_IDLE) return;
  enterIdle(why ? why : "取消");
}

void calibUpdate(bool newSample) {
  if (s_state == CAL_ST_IDLE) return;
  const uint32_t now = millis();

  // 结果页到点自动退回正常显示
  if (s_state == CAL_ST_DONE || s_state == CAL_ST_FAIL) {
    if ((int32_t)(now - s_resultMs) >= 0) enterIdle("结果页结束");
    return;
  }

  // 校准过程中传感器掉线 -> 直接失败（掉线判定在 sensor.cpp 里）
  if (!sensorIsOnline()) {
    enterFail(kFailOffline);
    return;
  }

  switch (s_state) {
    case CAL_ST_WAIT: {
      if (newSample) {
        pushSample(sensorLast().co2);
        LOG.printf("[CAL] #%u CO2=%uppm 极差=%uppm 稳定=%s 样本 %u/%u\n",
                   (unsigned)s_samples, (unsigned)s_lastPpm,
                   (unsigned)(s_winN >= 2 ? s_range : 0),
                   s_stable ? "是" : "否",
                   (unsigned)s_samples, (unsigned)CAL_MIN_SAMPLES);
      }
      if (s_stable) {
        s_state    = CAL_ST_APPLY;
        s_stateMs  = now;
        s_frcSent  = false;
        LOG.printf("[CAL] 已稳定（极差 %uppm），准备写入参考值 %uppm\n",
                   (unsigned)s_range, (unsigned)s_refPpm);
      } else if ((int32_t)(now - s_deadlineMs) >= 0) {
        enterFail(kFailUnstable);
      }
      break;
    }

    case CAL_ST_APPLY: {
      if (!s_frcSent) {
        // 判稳后稍等一拍再下发，避免和采样/界面刷新挤在一起
        if ((uint32_t)(now - s_stateMs) >= CAL_APPLY_SETTLE_MS) {
          s_prevPpm = s_lastPpm;  // 结果页要显示「校准前 xxx」
          s_frcSent = true;
          s_pollMs  = now;

          uint16_t rb = 0;
          if (!sensorApplyFrc(s_refPpm, &rb)) {
            enterFail(kFailWrite);
            break;
          }
          s_readback = rb;
          LOG.printf("[CAL] FRC 已下发：参考=%uppm 立刻回读=%uppm\n",
                     (unsigned)s_refPpm, (unsigned)rb);
          if (rb == s_refPpm) enterDone(rb, true);
        }
        break;
      }

      // 等回读确认：回读可能滞后一个测量周期，按时间窗口轮询
      if ((uint32_t)(now - s_pollMs) >= 250) {
        s_pollMs   = now;
        s_readback = sensorReadFrc();
        if (s_readback == s_refPpm) {
          enterDone(s_readback, true);
          break;
        }
      }
      if ((uint32_t)(now - s_stateMs) >= CAL_APPLY_MAX_MS) {
        enterDone(s_readback, false);  // 回读没跟上，但命令已 ACK，按成功处理并告警
      }
      break;
    }

    default:
      break;
  }
}

bool calibIsActive() { return s_state != CAL_ST_IDLE; }

bool calibWantsBacklight() { return s_state != CAL_ST_IDLE; }

bool calibTakeApplied() {
  const bool a = s_applied;
  s_applied = false;
  return a;
}

const CalUi& calibUi() {
  static CalUi u;
  const uint32_t now = millis();

  u.state = s_state;
  if (s_state == CAL_ST_WAIT) {
    const uint32_t usedS = (now - s_stateMs) / 1000UL;
    u.elapsedS = (uint16_t)(usedS > 0xFFFF ? 0xFFFF : usedS);
    u.remainS  = (usedS >= CAL_MAX_WAIT_S) ? 0 : (uint16_t)(CAL_MAX_WAIT_S - usedS);
  } else {
    u.elapsedS = 0;
    u.remainS  = 0;
  }
  u.samples  = (uint8_t)(s_samples > 99 ? 99 : s_samples);
  u.need     = (uint8_t)CAL_MIN_SAMPLES;
  u.stable   = s_stable;
  u.prevPpm  = s_prevPpm;
  u.refPpm   = s_refPpm;
  u.failText = (s_state == CAL_ST_FAIL) ? s_failText : nullptr;
  return u;
}
