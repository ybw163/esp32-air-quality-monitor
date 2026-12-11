// =============================================================================
// wifi_time.cpp —— WiFi 自动重连 + NTP 校时实现
// -----------------------------------------------------------------------------
// 设计：
//   * 全程非阻塞：不在 loop 里死等 WiFi 连上；
//   * 断线后每 WIFI_RETRY_MS(10s) 重试一次，屏幕期间照常用本地时钟走时；
//   * 连上后立刻发起 NTP，之后每 NTP_RESYNC_HOURS(6h) 重新校时一次；
//   * 时区由 config.h 的 TZ_INFO 决定（默认 CST-8 东八区）。
// =============================================================================
#include "wifi_time.h"

#include <WiFi.h>
#include <esp_sntp.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "secrets.h"
#include "log.h"

static uint8_t  s_state      = WIFI_ST_OFFLINE;
static uint32_t s_lastTryMs  = 0;
static uint8_t  s_retryCount = 0;
static bool     s_ntpStarted = false;
static bool     s_everSynced = false;
static bool     s_syncLogged = false;  // 只在第一次校时成功时打一行日志
static uint32_t s_syncMs     = 0;

// SNTP 对时成功回调（系统时间被写入时触发）
static void onTimeSynced(struct timeval* tv) {
  (void)tv;
  s_everSynced = true;
  s_syncMs     = millis();
}

// 发起一次对时（可重复调用）
static void startNtp(const char* why) {
  sntp_set_time_sync_notification_cb(onTimeSynced);
  // configTzTime 会写入时区并启动 SNTP，服务器按顺序尝试
  configTzTime(TZ_INFO, NTP_SERVER1, NTP_SERVER2, NTP_SERVER3);
  s_ntpStarted = true;
  LOG.printf("[NTP] 发起对时 (%s) 服务器: %s / %s\n", why, NTP_SERVER1, NTP_SERVER2);
}

void wifiTimeBegin() {
  WiFi.persistent(false);      // 不把账号写进 flash，每次开机重新连
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);        // 关闭 WiFi 省电，避免连接间歇性掉线
  WiFi.setAutoReconnect(true); // 系统级自动重连（我们另外还有应用层重试）

  LOG.printf("[WiFi] 连接 %s ...\n", WIFI_SSID);

  WiFi.begin(WIFI_SSID, WIFI_PASS);

  s_state     = WIFI_ST_CONNECTING;
  s_lastTryMs = millis();
}

void wifiTimeLoop() {
  const wl_status_t st = WiFi.status();

  // 第一次校时成功时打印一行，方便确认屏幕上的时间已经可信
  if (s_everSynced && !s_syncLogged) {
    s_syncLogged = true;
    char d[12], t[8];
    clockGet(d, sizeof(d), t, sizeof(t));
    LOG.printf("[NTP] 校时成功  当前时间 %s %s\n", d, t);
  }

  // ---------------- 已连接 ----------------
  if (st == WL_CONNECTED) {
    if (s_state != WIFI_ST_ONLINE) {
      s_state      = WIFI_ST_ONLINE;
      s_retryCount = 0;
      LOG.printf("[WiFi] 已连接  SSID=%s  IP=%s  RSSI=%d dBm\n",
                    WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
      startNtp("刚连上 WiFi");
    } else if (s_everSynced &&
               (millis() - s_syncMs) > (uint32_t)NTP_RESYNC_HOURS * 3600000UL) {
      startNtp("周期性重新校时");
    }
    return;
  }

  // ---------------- 未连接 ----------------
  if (s_state == WIFI_ST_ONLINE) {
    // 从「在线」掉下来：立刻进入重连，不打断本地时钟
    LOG.println("[WiFi] 连接丢失，自动重连中（时间继续走本地 RTC）");
    s_state     = WIFI_ST_CONNECTING;
    s_lastTryMs = millis() - WIFI_RETRY_MS;  // 让下面立刻触发一次重试
  }
  if (s_state == WIFI_ST_OFFLINE) {
    s_state = WIFI_ST_CONNECTING;
  }

  if (millis() - s_lastTryMs >= WIFI_RETRY_MS) {
    s_lastTryMs = millis();
    s_retryCount++;
    WiFi.disconnect();               // 清掉上一次的半连接状态
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    if (s_retryCount <= 3 || (s_retryCount % 6) == 0) {
      LOG.printf("[WiFi] 第 %u 次重连...\n", s_retryCount);
    }
  }
}

uint8_t wifiState() { return s_state; }

int8_t wifiRssi() {
  return (s_state == WIFI_ST_ONLINE) ? (int8_t)WiFi.RSSI() : 0;
}

bool ntpSynced() { return s_everSynced; }

bool clockValid() {
  time_t now = time(nullptr);
  struct tm tmv;
  localtime_r(&now, &tmv);
  return (tmv.tm_year + 1900) > 2020;  // 没对过时时年份会是 1970
}

bool clockGet(char* dateStr, size_t dsz, char* hmStr, size_t tsz,
              int* hourOut, int* minOut) {
  time_t now = time(nullptr);
  struct tm tmv;
  localtime_r(&now, &tmv);

  const bool valid = (tmv.tm_year + 1900) > 2020;
  if (valid) {
    strftime(dateStr, dsz, "%Y-%m-%d", &tmv);
    strftime(hmStr, tsz, "%H:%M", &tmv);
  } else {
    snprintf(dateStr, dsz, "---- -- --");
    snprintf(hmStr, tsz, "--:--");
  }
  if (hourOut) *hourOut = tmv.tm_hour;
  if (minOut)  *minOut  = tmv.tm_min;
  return valid;
}
