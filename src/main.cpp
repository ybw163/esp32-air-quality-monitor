// =============================================================================
// main.cpp —— 程序入口与统一调度（完全基于 millis 的非阻塞节拍）
// -----------------------------------------------------------------------------
// 分阶段验证：
//   把 platformio.ini 里的 -DAPP_STAGE=1/2/3/4 改一下就能单独验证某一层：
//     1 = 屏幕自检      2 = 只读 SCD30      3 = WiFi + NTP      4 = 完整界面
//
// loop() 里没有任何 delay()，所有任务按各自的时间片跑：
//   按键 0ms(每帧) / 传感器轮询 250ms / 界面检查 200ms / WiFi 0ms(自带节拍) / 背光 60s
//
// BOOT 键（GPIO9）统一由 button.cpp 的按键状态机处理：
//   长按 3 秒 = 进入户外强制校准；短按 = 夜间临时亮屏 / 校准中取消校准。
// =============================================================================
#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "button.h"
#include "calib.h"
#include "config.h"
#include "display.h"
#include "log.h"
#include "sensor.h"
#include "status.h"
#include "wifi_time.h"

// 双通道日志对象（定义只能有一处）
LogTee LOG;

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------
static UiData  s_ui = {};

static uint32_t s_pollMs   = 0;  // 传感器轮询
static uint32_t s_uiMs     = 0;  // 界面刷新
static uint32_t s_reinitMs = 0;  // 传感器掉线重试
static uint32_t s_reinitGap = 5000;  // 重试间隔：连续失败会翻倍退避，最长 60s
static uint32_t s_brightMs = 0;  // 背光时段检查
static uint32_t s_pageMs   = 0;  // 阶段1 换页

static uint8_t  s_page      = 0;
static uint8_t  s_readCount = 0;  // 已收到的有效读数次数（用于预热判断）
static bool     s_nightMode = false;  // 当前是否夜间主题
static bool     s_newSample = false;  // 这一拍有没有收到新读数（给校准状态机）
static bool     s_calBright = false;  // 校准期间是否处于「强制亮屏」状态

// CO2 趋势：环形缓冲 16 点，30 秒一点 => 约 8 分钟窗口
static constexpr uint8_t HIST_N = 16;
static uint16_t s_hist[HIST_N];
static uint8_t  s_histHead = 0;
static uint8_t  s_histCount = 0;

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------
// 状态档位带迟滞：这里存「当前档」，每次读数推进，临界值不会来回闪
static uint8_t s_co2Lv  = 0;
static uint8_t s_tempLv = 1;  // 上电默认按「舒适」起步，避免 0 度假读数闪蓝
static uint8_t s_humLv  = 1;

static void pushCo2(uint16_t v) {
  s_hist[s_histHead] = v;
  s_histHead = (s_histHead + 1) % HIST_N;
  if (s_histCount < HIST_N) s_histCount++;
}

// 用「最新值」和「8 个点之前（30s 间隔下约 4 分钟前）」比较，判断趋势
static int8_t calcTrend() {
  if (s_histCount < 8) return 0;
  uint8_t newestIdx = (s_histHead + HIST_N - 1) % HIST_N;
  uint8_t oldIdx    = (s_histHead + HIST_N - 9) % HIST_N;
  int32_t diff = (int32_t)s_hist[newestIdx] - (int32_t)s_hist[oldIdx];
  if (diff > 40)  return 1;   // 上升
  if (diff < -40) return -1;  // 下降
  return 0;                   // 平稳
}

// BOOT 键长按进度（0~100）：界面在徽章上显示「长按 xx%」
static uint8_t btnHoldPercent() {
  uint32_t ms = buttonHoldMs();
  if (ms == 0) return 0;
  if (ms > BTN_LONG_MS) ms = BTN_LONG_MS;
  return (uint8_t)(ms * 100 / BTN_LONG_MS);
}

// 把传感器/网络/校准状态汇总成界面数据
static void buildUi() {
  const SensorReading& r = sensorLast();

  s_ui.sensorOk  = sensorIsOnline();
  s_ui.warmTotal = SCD30_WARMUP_READS;
  s_ui.warming   = (s_readCount < SCD30_WARMUP_READS);
  s_ui.warmStep  = s_ui.warming ? (uint8_t)(s_readCount + 1) : SCD30_WARMUP_READS;

  s_ui.co2Valid = r.ok;
  s_ui.co2      = r.co2;
  s_ui.temp     = r.temp;
  s_ui.hum      = r.hum;
  s_ui.level    = s_co2Lv;
  s_ui.tempLevel = s_tempLv;
  s_ui.humLevel  = s_humLv;
  s_ui.trend    = calcTrend();

  s_ui.wifiState = wifiState();
  s_ui.rssi      = wifiRssi();
  s_ui.ntpSynced = ntpSynced();

  int hour = 12, minute = 0;
  s_ui.clockValid = clockGet(s_ui.dateStr, sizeof(s_ui.dateStr),
                             s_ui.timeStr, sizeof(s_ui.timeStr),
                             &hour, &minute);
  s_ui.hour = (uint8_t)hour;

  // ---- 户外强制校准 ----
  const CalUi& c = calibUi();
  s_ui.calState    = c.state;
  s_ui.calElapsedS = c.elapsedS;
  s_ui.calRemainS  = c.remainS;
  s_ui.calSamples  = c.samples;
  s_ui.calNeed     = c.need;
  s_ui.calStable   = c.stable;
  s_ui.calPrevPpm  = c.prevPpm;
  s_ui.calRefPpm   = c.refPpm;
  s_ui.calFailText = c.failText;
  s_ui.btnHoldPct  = btnHoldPercent();
}

// 每次测量输出一行串口日志
static void logLine() {
#if LOG_ENABLE
  const SensorReading& r = sensorLast();
  char date[12], hm[8];
  clockGet(date, sizeof(date), hm, sizeof(hm));

  const char* wifi;
  switch (wifiState()) {
    case WIFI_ST_ONLINE:     wifi = "OK";    break;
    case WIFI_ST_CONNECTING: wifi = "CONN";  break;
    default:                 wifi = "OFF";   break;
  }

  LOG.printf("[%s] #%lu CO2=%uppm T=%.1fC RH=%.1f%%(raw %.1f) WiFi=%s(%ddBm) NTP=%s L%d\n",
                hm, (unsigned long)r.seq, (unsigned)r.co2, r.temp, r.hum, r.humRaw,
                wifi, (int)wifiRssi(), ntpSynced() ? "SYNC" : "NO",
                (int)s_co2Lv);
#endif
}

// ---------------------------------------------------------------------------
// 夜间熄屏后按 BOOT 键临时亮屏
//   00:00-08:00 背光为 0（全黑），这时短按一下板载 BOOT 键会亮 10 秒，方便看时间。
//   注意：现在改成「短按松开时」触发，长按（进校准）不会顺带亮屏。
// ---------------------------------------------------------------------------
static uint32_t s_peekUntil = 0;

static void nightPeekTrigger() {
#if NIGHT_PEEK_ENABLE && (APP_STAGE == 4)
  int h = 12, mi = 0;
  char ds[12], ts[8];
  clockGet(ds, sizeof(ds), ts, sizeof(ts), &h, &mi);
  // 只在本来就熄屏的时段响应；白天误按不会有反应
  if (backlightTargetForTime(h, mi) != 0) return;

  s_peekUntil = millis() + NIGHT_PEEK_MS;
  backlightSet(BRIGHT_EVENING);
  LOG.println("[UI] 夜间按键亮屏");
#endif
}

static void nightPeekTimer() {
#if NIGHT_PEEK_ENABLE && (APP_STAGE == 4)
  if (!s_peekUntil) return;
  if ((int32_t)(millis() - s_peekUntil) < 0) return;

  s_peekUntil = 0;
  if (calibWantsBacklight()) return;  // 校准还没结束，背光归校准管

  int h = 12, mi = 0;
  char ds[12], ts[8];
  clockGet(ds, sizeof(ds), ts, sizeof(ts), &h, &mi);
  backlightApplyByTime(h, mi);
#endif
}

// ---------------------------------------------------------------------------
// 按键事件分发（短按 / 长按）
//   长按 3 秒 -> 进入户外强制校准（校准中再长按忽略）
//   短按      -> 校准中 = 取消；否则 = 夜间熄屏时临时亮屏
// GPIO9 是 C3 的启动引脚：只认「运行中的长按」，开机按住不触发（见 button.cpp）
// ---------------------------------------------------------------------------
static void handleButton() {
  const BtnEvent ev = buttonTakeEvent();
  if (ev == BTN_NONE) return;

#if APP_STAGE == 4
  if (ev == BTN_LONG) {
    if (calibIsActive()) return;
    LOG.println("[BTN] 长按 -> 户外强制校准");
    calibStart();
  } else if (ev == BTN_SHORT) {
    if (calibIsActive()) {
      calibCancel("用户短按取消");
    } else {
      nightPeekTrigger();
    }
  }
#else
  (void)ev;  // 阶段 1~3 没有界面/按键功能，保持原行为
#endif
}

// ---------------------------------------------------------------------------
// 校准期间强制开背光：不受 BRIGHT_MIN=0（熄屏）和每 10 秒的定时调光影响，
// 结束后立刻恢复按时段调光。
// ---------------------------------------------------------------------------
static void calibBacklightSync() {
#if APP_STAGE == 4
  const bool want = calibWantsBacklight();
  if (want == s_calBright) return;
  s_calBright = want;

  if (want) {
    s_peekUntil = 0;           // 校准优先：临时亮屏计时作废
    backlightSet(BRIGHT_DAY);  // 直接给白天亮度，保证户外看得清
    LOG.println("[UI] 校准期间强制开背光");
  } else {
    int h = 12, mi = 0;
    char ds[12], ts[8];
    clockGet(ds, sizeof(ds), ts, sizeof(ts), &h, &mi);
    backlightApplyByTime(h, mi);
    LOG.println("[UI] 校准结束，恢复按时段调光");
  }
#endif
}

// ---------------------------------------------------------------------------
// setup
// ---------------------------------------------------------------------------
void setup() {
  LOG.begin(SERIAL_BAUD);
  delay(400);  // 只在这里等一次：让 USB-CDC 被电脑枚举出来，之后不再阻塞

  LOG.println();
  LOG.println("==============================================");
  LOG.printf(" 桌面空气质量显示器  APP_STAGE=%d\n", APP_STAGE);
  LOG.println("==============================================");

  if (!displayInit()) {
    LOG.println("[LCD] 初始化异常：面板宽度为 0");
    LOG.println("[LCD] 请检查 VCC/GND/SCL=2/SDA=3/CS=7/AD=6/RST=11/BL=10 与 3.3V 供电");
  }

  // BOOT 键：夜间亮屏 + 长按强制校准，统一交给按键状态机
  buttonInit();

#if APP_STAGE == 1
  // ---------------- 阶段1：只验证屏幕 ----------------
  LOG.println("[LCD] 阶段1 屏幕自检：每 2.5s 换一页（色块 / 字体 / 竖线）");
  displaySelfTest(0);
  s_pageMs = millis();
  return;
#endif

#if APP_STAGE >= 4
  uiDrawStatic();
#endif

#if APP_STAGE >= 2
  // ---------------- SCD30 ----------------
  // 先画界面再初始化传感器：初始化有约 1.6s 阻塞（软复位等 1.5s），
  // 放在 uiDrawStatic() 之后，屏幕空白时间最短。
  LOG.printf("[SCD30] 初始化 SDA=GPIO%d SCL=GPIO%d  %lu Hz\n",
                PIN_I2C_SDA, PIN_I2C_SCL, (unsigned long)I2C_FREQ_HZ);
  if (sensorInit()) {
    // 开机状态（ASC / FRC 回读 / 固件）已在 sensorInit 里打印
  } else {
    LOG.println("[SCD30] 未找到设备！检查 SDA->GPIO4、SCL->GPIO5、VDD->5V、GND 共地");
    LOG.println("[SCD30] 若屏幕显示「传感器未找到」，先量一下 5V 有没有电");
  }
  s_reinitMs = millis();
#endif

#if APP_STAGE >= 3
  // ---------------- WiFi / NTP ----------------
  wifiTimeBegin();
#endif

#if APP_STAGE == 4
  // 校准历史放最后读：WiFi 初始化时已设好时区，NVS 里的时间戳才能格式化成当地时间
  calibBegin();
#endif
}

// ---------------------------------------------------------------------------
// loop
// ---------------------------------------------------------------------------
void loop() {
#if APP_STAGE == 1
  // ---------------- 阶段1：循环播放三张自检页 ----------------
  if (millis() - s_pageMs >= 2500) {
    s_pageMs = millis();
    s_page = (uint8_t)((s_page + 1) % 3);
    displaySelfTest(s_page);
  }
  return;
#endif

#if APP_STAGE >= 3
  wifiTimeLoop();  // 内部自带 10s 重连节拍，非阻塞
#endif

  // ---------------- 按键（每帧） ----------------
  buttonUpdate();
  handleButton();

#if APP_STAGE >= 2
  // ---------------- 传感器轮询 ----------------
  if (millis() - s_pollMs >= SCD30_POLL_MS) {
    s_pollMs = millis();
    bool newData = false;
    if (sensorPoll(newData) && newData) {
      if (s_readCount < 255) s_readCount++;
      // 档位推进带迟滞：升档立即，降档要跌破 *_DOWN 才生效
      const SensorReading& rd = sensorLast();
      s_co2Lv  = co2LevelStep(s_co2Lv, rd.co2);
      s_tempLv = tempLevelStep(s_tempLv, rd.temp);
      s_humLv  = humLevelStep(s_humLv, rd.hum);
      pushCo2(rd.co2);
      s_newSample = true;
      logLine();
    }
  }
#endif

  // ---------------- 户外强制校准状态机（每帧推进，不看轮询节拍）----------------
  //   必须放在「掉线重试」之前：先让校准状态机看到 s_online=false 并转 CAL_FAIL，
  //   否则重连成功后状态又被抹平，本次校准会悄悄继续（掉线被掩盖）。
#if APP_STAGE == 4
  calibUpdate(s_newSample);

  // 校准成功：新基线生效，趋势缓冲清空、档位重新起算，避免新旧基线混算
  if (calibTakeApplied()) {
    s_histHead  = 0;
    s_histCount = 0;
    s_co2Lv     = 0;
    LOG.println("[CAL] 已清空 CO2 趋势缓冲，档位重新起算");
  }
#endif
  s_newSample = false;

#if APP_STAGE >= 2
  // 掉线自动重试（连续失败会翻倍退避，最长 60 秒一次，避免长时间无传感器时拖慢界面）
  // 掉线来源有两个：初始化失败，或运行中断线超时（sensor.cpp 的 SCD30_STALE_TIMEOUT_MS）
  if (!sensorIsOnline() && (millis() - s_reinitMs >= s_reinitGap)) {
    s_reinitMs = millis();
    LOG.println("[SCD30] 未检测到设备，尝试重新初始化...");
    if (sensorInit()) {
      LOG.println("[SCD30] 恢复成功");
      s_reinitGap = 5000;
    } else if (s_reinitGap < 60000) {
      s_reinitGap *= 2;
      LOG.printf("[SCD30] 仍无响应，下次重试间隔 %lus\n", (unsigned long)(s_reinitGap / 1000));
    }
  }
#endif

#if APP_STAGE == 4
  calibBacklightSync();
#endif

  // ---------------- 界面刷新 ----------------
  if (millis() - s_uiMs >= UI_REFRESH_MS) {
    s_uiMs = millis();
    buildUi();
#if APP_STAGE == 2
    uiDebugSensor(s_ui);
#elif APP_STAGE == 3
    uiDebugClock(s_ui);
#else
    uiUpdate(s_ui, false);
#endif
  }

  // ---------------- 夜间临时亮屏到点收回 ----------------
  nightPeekTimer();

  // ---------------- 主题 / 背光按时段自动调节（每 10 秒检查一次）----------------
  if (millis() - s_brightMs >= 10000) {
    s_brightMs = millis();

    int hour = 12, minute = 0;
    char ds[12], ts[8];
    const bool timeOk = clockGet(ds, sizeof(ds), ts, sizeof(ts), &hour, &minute);
    if (!timeOk) { hour = 12; minute = 0; }  // 还没校时：先按白天处理，别让屏幕黑掉

    // 手动亮屏 / 校准期间都不要被定时任务压回 0
    if (!s_peekUntil && !s_calBright) backlightApplyByTime(hour, minute);

    const bool night = timeOk && nightThemeActive(hour, minute);
    if (night != s_nightMode) {
      s_nightMode = night;
      uiSetNightTheme(night);
      LOG.printf("[UI] 切换到夜间低亮度（%02d:%02d）\n", hour, minute);
#if APP_STAGE == 4
      uiDrawStatic();       // 主题换了必须重画整屏
      buildUi();
      uiUpdate(s_ui, true);
#endif
    }
  }
}
