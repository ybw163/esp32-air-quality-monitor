// =============================================================================
// display.cpp —— 竖屏 240x320 深色卡片风界面（LovyanGFX）
// -----------------------------------------------------------------------------
// 设计约定：
//   1) 三块卡片：时间卡 / CO2 主卡 / 温度+湿度双卡，外边距 10、间距 10、
//      圆角 12、1px 描边；
//   2) 静态元素只在开机和主题切换时画一次，之后只重绘变化的局部；
//   3) 数值一律「等宽字体 + 固定右边界」，位数变化只向左扩展，不横向抖动；
//   4) 数值区走 Sprite（局部缓冲）整块推送，避免清屏闪烁；
//   5) 异常 / 预热态一律显示 "--" 并用 #64748B，绝不把 0 当正常读数。
// =============================================================================
#include "display.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lgfx_config.h"
#include "calib.h"    // 校准状态枚举（CO2 卡 mode 4 用）
#include "log.h"
#include "status.h"

// 全局唯一的屏幕对象（lgfx_config.h 里 extern 声明）
LGFX lcd;

// ---------------------------------------------------------------------------
// 布局常量（竖屏 240x320）
// ---------------------------------------------------------------------------
namespace {

constexpr int SCR_W = UI_W;  // 240
constexpr int SCR_H = UI_H;  // 320

// ---- 时间卡 ----
constexpr int TIM_X = CARD_TIME_X;  // 10
constexpr int TIM_Y = CARD_TIME_Y;  // 10
constexpr int TIM_W = CARD_TIME_W;  // 220
constexpr int TIM_H = CARD_TIME_H;  // 34
constexpr int TIM_CX = TIM_X + TIM_W / 2;  // 120
constexpr int TIM_CY = TIM_Y + TIM_H / 2;  // 38

// ---- CO2 主卡 ----
constexpr int C_X = CARD_CO2_X;  // 10
constexpr int C_Y = CARD_CO2_Y;  // 54
constexpr int C_W = CARD_CO2_W;  // 220
constexpr int C_H = CARD_CO2_H;  // 136

constexpr int PAD    = UI_PAD;            // 10
constexpr int C_IN_X = C_X + PAD;         // 20
constexpr int C_IN_R = C_X + C_W - PAD;   // 220
constexpr int C_IN_W = C_W - PAD * 2;     // 200

constexpr int TITLE_Y = C_Y + 8;          // 96
constexpr int BADGE_H = 22;
constexpr int BADGE_Y = C_Y + 8;          // 96

// 大数字：FreeMono24pt7b，yAdvance 47，xAdvance 28（恢复 24pt）
constexpr int NUM_R  = C_X + 160;         // 170：数字右边界（固定，防抖动）
constexpr int NUM_B  = C_Y + 70;          // 158：数字底部基线（卡 102 高，压缩布局）
constexpr int UNIT_X = C_X + 166;         // 176："ppm" 左边界

constexpr int BAR_X = C_IN_X;             // 20
constexpr int BAR_Y = C_Y + 78;           // 166
constexpr int BAR_W = C_IN_W;             // 200
constexpr int BAR_H = 10;
constexpr int TICK_Y = BAR_Y + BAR_H + 4; // 180（刻度字高约 9px -> 189 < 190 卡底）

// 校准状态行：占用原刻度行位置。efontCN_12 高 12px，起点 177 -> 177..189，正好在卡内
constexpr int CAL_TXT_Y = TICK_Y - 3;     // 177
// 校准结果页两行小字：164..176 / 177..189
constexpr int CAL_RES_Y1 = 164;
constexpr int CAL_RES_Y2 = CAL_TXT_Y;

// 条带区域（进度条 + 刻度行/状态行）整体清屏用：165..189，不碰 190 的卡片描边
constexpr int BAND_Y = BAR_Y - 1;
constexpr int BAND_H = 25;

// ---- 底部双卡 ----
constexpr int B_Y   = CARD_T_Y;           // 200
constexpr int B_H   = CARD_S_H;           // 110
constexpr int TC_X  = CARD_T_X;           // 10   温度卡
constexpr int TC_W  = CARD_S_W;           // 105
constexpr int HC_X  = CARD_H_X;           // 125  湿度卡
constexpr int HC_W  = CARD_H_W;           // 105

constexpr int CARD_TITLE_Y = B_Y + 8;     // 208
constexpr int CARD_NUM_B   = B_Y + 58;    // 258
constexpr int CARD_NUM_R   = 78;          // 卡内右边界（相对卡左）
constexpr int CARD_STAT_Y  = B_Y + 84;    // 284

// ---- 数值用的局部缓冲 ----
// 注意：NUM_SPR_Y + NUM_SPR_H - 1 必须等于 NUM_B，否则 sprite 路径和直绘路径数字位置不一致
constexpr int NUM_SPR_W = 152;
constexpr int NUM_SPR_H = 50;
constexpr int NUM_SPR_X = 18;
constexpr int NUM_SPR_Y = C_Y + 21;       // 109（= NUM_B - NUM_SPR_H + 1）

constexpr int BT_SPR_W = 70;
constexpr int BT_SPR_H = 30;
constexpr int BT_SPR_Y = 229;             // 覆盖 229..259

}  // namespace

static LGFX_Sprite s_numSpr(&lcd);  // CO2 大数字
static LGFX_Sprite s_btSpr(&lcd);   // 温度 / 湿度数值（复用）

static uint16_t T_BG   = C_BG;
static uint16_t T_CARD = C_CARD;
static uint16_t T_LINE = C_LINE;
static uint16_t T_TEXT = C_TEXT;
static uint16_t T_DIM  = C_DIM;
static uint16_t T_MUTED = C_MUTED;
static bool     s_night = false;

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------
static void drawText(lgfx::LGFXBase& g, const char* s, int x, int y,
                     uint16_t fg, uint16_t bg, const lgfx::IFont* font,
                     lgfx::textdatum::textdatum_t datum = lgfx::textdatum::top_left) {
  g.setFont(font);
  g.setTextColor(fg, bg);
  g.setTextDatum(datum);
  g.drawString(s, x, y);
  g.setTextDatum(lgfx::textdatum::top_left);
}

static void drawCard(int x, int y, int w, int h) {
  lcd.fillRoundRect(x, y, w, h, UI_RADIUS, T_CARD);
  lcd.drawRoundRect(x, y, w, h, UI_RADIUS, T_LINE);  // 1px 细描边
}

// CO2 分段进度条：四段阈值底色 + 当前值填充
static const uint16_t kSegColor[4] = {C_FRESH, C_NORMAL, C_WARN, C_BAD};
static const uint16_t kSegEndPpm[4] = {CO2_TH1_UP, CO2_TH2_UP, CO2_TH3_UP, CO2_BAR_MAX};

static void drawBarTrack() {
  // 槽底
  lcd.fillRoundRect(BAR_X, BAR_Y, BAR_W, BAR_H, BAR_H / 2,
                    blendColor(C_TEXT, T_CARD, 10));

  // 四段阈值底色（同色系压暗，段间留 2px 缝）——纯黑底上压暗比例要低才看得清
  int x = BAR_X;
  for (int i = 0; i < 4; i++) {
    int x2 = BAR_X + (int)((uint32_t)kSegEndPpm[i] * BAR_W / CO2_BAR_MAX);
    if (x2 > BAR_X + BAR_W) x2 = BAR_X + BAR_W;
    int w = x2 - x - (i < 3 ? 2 : 0);
    if (w > 0) lcd.fillRect(x, BAR_Y + 1, w, BAR_H - 2,
                            blendColor(kSegColor[i], T_CARD, 45));
    x = x2;
  }

  // 刻度：400 / 1000 / 2000
  const uint16_t tc = T_MUTED;
  const int y = TICK_Y;
  drawText(lcd, "400", BAR_X + (int)(400 * BAR_W / CO2_BAR_MAX), y, tc, T_CARD,
           &fonts::FreeMono9pt7b, lgfx::textdatum::top_center);
  drawText(lcd, "1000", BAR_X + (int)(1000 * BAR_W / CO2_BAR_MAX), y, tc, T_CARD,
           &fonts::FreeMono9pt7b, lgfx::textdatum::top_center);
  drawText(lcd, "2000", BAR_X + BAR_W, y, tc, T_CARD,
           &fonts::FreeMono9pt7b, lgfx::textdatum::top_right);
}

static void drawBar(uint16_t ppm, uint16_t col) {
  drawBarTrack();

  int w = (int)((uint32_t)ppm * (BAR_W - 4) / CO2_BAR_MAX);
  if (w > BAR_W - 4) w = BAR_W - 4;
  if (w < 2) w = 2;
  const int bh = BAR_H - 4;
  lcd.fillRoundRect(BAR_X + 2, BAR_Y + 2, w, bh, bh / 2, col);

  // 段分隔线压在填充上，保留分段感
  for (int i = 0; i < 3; i++) {
    int x = BAR_X + (int)((uint32_t)kSegEndPpm[i] * BAR_W / CO2_BAR_MAX);
    if (x < BAR_X + 2 + w) lcd.drawFastVLine(x, BAR_Y + 2, bh, T_CARD);
  }
}

// 校准进度条：沿用 CO2 条的几何位置，但不再分段、不画刻度
//   （刻度行这段位置被状态文字占用了）
static void drawCalBar(int pct, uint16_t col) {
  if (pct < 0)   pct = 0;
  if (pct > 100) pct = 100;

  lcd.fillRoundRect(BAR_X, BAR_Y, BAR_W, BAR_H, BAR_H / 2,
                    blendColor(C_TEXT, T_CARD, 10));

  int w = (BAR_W - 4) * pct / 100;
  if (w < 2) w = 2;
  const int bh = BAR_H - 4;
  lcd.fillRoundRect(BAR_X + 2, BAR_Y + 2, w, bh, bh / 2, col);
}


static void drawBadge(const char* text, uint16_t col) {
  lcd.setFont(&fonts::efontCN_16);
  const int tw = lcd.textWidth(text);
  const int w  = tw + 18;
  const int h  = BADGE_H;
  const int x  = C_IN_R - w;
  const int y  = BADGE_Y;

  const uint16_t bg = blendColor(col, T_CARD, 42);
  lcd.fillRoundRect(x, y, w, h, h / 2, bg);
  lcd.drawRoundRect(x, y, w, h, h / 2, col);

  lcd.setTextColor(col, bg);
  lcd.setTextDatum(lgfx::textdatum::middle_center);
  lcd.drawString(text, x + w / 2, y + h / 2);
  lcd.setTextDatum(lgfx::textdatum::top_left);
}

// 徽章缓存版：文字/颜色没变就不重绘。
//   徽章是右对齐、宽度随文字变的，换文字时必须先把整条清掉，
//   否则「无数据」换成「清新」会留下一截旧胶囊边框。
static char     s_badgeKey[20] = "";
static uint16_t s_badgeCol     = 0;

static void drawBadgeCached(const char* text, uint16_t col, bool force) {
  if (!force && strcmp(text, s_badgeKey) == 0 && col == s_badgeCol) return;

  lcd.fillRect(C_IN_R - 120, BADGE_Y, 120, BADGE_H, T_CARD);
  drawBadge(text, col);

  strncpy(s_badgeKey, text, sizeof(s_badgeKey) - 1);
  s_badgeKey[sizeof(s_badgeKey) - 1] = '\0';
  s_badgeCol = col;
}

// CO2 大数字：Sprite 整块推送，右对齐固定边界
static void drawBigNumber(const char* s, uint16_t col) {
  if (s_numSpr.getBuffer()) {
    s_numSpr.fillSprite(T_CARD);
    s_numSpr.setTextWrap(false);
    s_numSpr.setFont(&fonts::FreeMono24pt7b);
    s_numSpr.setTextColor(col, T_CARD);
    s_numSpr.setTextDatum(lgfx::textdatum::bottom_right);
    s_numSpr.drawString(s, NUM_SPR_W - 1, NUM_SPR_H - 1);
    s_numSpr.pushSprite(NUM_SPR_X, NUM_SPR_Y);
  } else {
    lcd.fillRect(NUM_SPR_X, NUM_SPR_Y, NUM_SPR_W, NUM_SPR_H, T_CARD);
    drawText(lcd, s, NUM_R, NUM_B, col, T_CARD, &fonts::FreeMono24pt7b,
             lgfx::textdatum::bottom_right);
  }
}

// 温湿度数值：同样走 Sprite，右对齐
static void drawSmallNumber(int cardX, const char* s, uint16_t col) {
  if (s_btSpr.getBuffer()) {
    s_btSpr.fillSprite(T_CARD);
    s_btSpr.setTextWrap(false);
    s_btSpr.setFont(&fonts::efontCN_24);
    s_btSpr.setTextColor(col, T_CARD);
    s_btSpr.setTextDatum(lgfx::textdatum::bottom_right);
    s_btSpr.drawString(s, BT_SPR_W - 1, BT_SPR_H - 1);
    s_btSpr.pushSprite(cardX + PAD - 1, BT_SPR_Y);
  } else {
    lcd.fillRect(cardX + PAD - 1, BT_SPR_Y, BT_SPR_W, BT_SPR_H, T_CARD);
    drawText(lcd, s, cardX + CARD_NUM_R, CARD_NUM_B, col, T_CARD,
             &fonts::efontCN_24, lgfx::textdatum::bottom_right);
  }
}

// 状态行：● 状态图标放大 + 中文状态用状态色（原来圆点小、文字灰，不够醒目）
static void drawStatusRow(int dotX, const char* text, uint16_t col) {
  lcd.fillCircle(dotX, CARD_STAT_Y, 6, col);
  drawText(lcd, text, dotX + 11, CARD_STAT_Y, col, T_CARD, &fonts::efontCN_16,
           lgfx::textdatum::middle_left);
}

// 时间卡：两行——日期小字在上，时间 efontCN_24 放大 2 倍在下，固定靛紫
//   2026-12-11：时:分改为固定色 C_TIME_CLOCK，不再随时段变色（避免与 CO2 浓度撞色）
static void drawClock(const UiData& d) {
  const uint16_t col = d.clockValid ? C_TIME_CLOCK : T_MUTED;
  lcd.fillRect(TIM_X + PAD + 1, TIM_Y + 2, TIM_W - PAD * 2 - 2, TIM_H - 4, T_CARD);

  char dateBuf[12], timeBuf[8];
  if (d.clockValid) {
    snprintf(dateBuf, sizeof(dateBuf), "%s", d.dateStr);
    snprintf(timeBuf, sizeof(timeBuf), "%s", d.timeStr);
  } else {
    snprintf(dateBuf, sizeof(dateBuf), "---- -- --");
    snprintf(timeBuf, sizeof(timeBuf), "--:--");
  }

  // 日期：小字，居中偏上（2026-12-11 由 efontCN_12 调大到 efontCN_16）
  drawText(lcd, dateBuf, TIM_CX, TIM_Y + 15, T_DIM, T_CARD, &fonts::efontCN_16,
           lgfx::textdatum::middle_center);
  // 时间：放大 2 倍（"22:58" 5 字符 × 约 24px = 120px，居中放得下）
  lcd.setTextSize(2);
  drawText(lcd, timeBuf, TIM_CX, TIM_Y + 48, col, T_CARD, &fonts::efontCN_24,
           lgfx::textdatum::middle_center);
  lcd.setTextSize(1);
}

// ---------------------------------------------------------------------------
// 初始化
// ---------------------------------------------------------------------------
bool displayInit() {
  lcd.init();
  lcd.setRotation(TFT_ROTATION);
  lcd.setColorDepth(16);
  lcd.setTextWrap(false);
  lcd.fillScreen(T_BG);
  lcd.setBrightness(BRIGHT_DAY);

  // 局部缓冲（申请失败会自动退化为直接绘制，不影响功能）
  s_numSpr.setColorDepth(16);
  s_numSpr.createSprite(NUM_SPR_W, NUM_SPR_H);
  if (s_numSpr.getBuffer()) s_numSpr.setTextWrap(false);

  s_btSpr.setColorDepth(16);
  s_btSpr.createSprite(BT_SPR_W, BT_SPR_H);
  if (s_btSpr.getBuffer()) s_btSpr.setTextWrap(false);

  LOG.printf("[LCD] 画布 %dx%d  局部缓冲 num=%s bt=%s\n",
             (int)lcd.width(), (int)lcd.height(),
             s_numSpr.getBuffer() ? "OK" : "FAIL",
             s_btSpr.getBuffer() ? "OK" : "FAIL");

  return lcd.width() > 0;
}

void backlightSetPercent(uint8_t pct) {
  if (pct > 100) pct = 100;
  lcd.setBrightness((uint16_t)pct * 255 / 100);
}

void backlightSet(uint8_t duty) { lcd.setBrightness(duty); }

bool nightThemeActive(int hour, int minute) {
  const int t = hour * 60 + minute;
  const int nightStart = NIGHT_START_HOUR * 60 + NIGHT_START_MIN;
  const int dayStart   = DAY_START_HOUR * 60;
  return (t >= nightStart) || (t < dayStart);
}

uint8_t backlightTargetForTime(int hour, int minute) {
  const int t          = hour * 60 + minute;
  const int dayStart   = DAY_START_HOUR * 60;
  const int nightStart = NIGHT_START_HOUR * 60 + NIGHT_START_MIN;
  const int dimStart   = DIM_START_HOUR * 60 + DIM_START_MIN;

  if (t >= dayStart && t < nightStart) return BRIGHT_DAY;
  if (t >= nightStart && t < dimStart) return BRIGHT_EVENING;

  if (t >= dimStart) {
    float k = (float)(t - dimStart) / (float)NIGHT_RAMP_MIN;
    if (k > 1.0f) k = 1.0f;
    return (uint8_t)(BRIGHT_EVENING + (BRIGHT_MIN - BRIGHT_EVENING) * k);
  }
  return BRIGHT_MIN;
}

void backlightApplyByTime(int hour, int minute) {
  lcd.setBrightness(backlightTargetForTime(hour, minute));
}

// 新设计是固定深色卡片风，夜间不再换配色，只降亮度（见 backlightTargetForTime）
void uiSetNightTheme(bool night) {
  if (night == s_night) return;
  s_night = night;
  T_BG = C_BG;
  T_CARD = C_CARD;
  T_LINE = C_LINE;
  T_TEXT = C_TEXT;
  T_DIM  = C_DIM;
  T_MUTED = C_MUTED;
}

bool uiIsNightTheme() { return s_night; }

// ---------------------------------------------------------------------------
// 开机 / 错误提示页
// ---------------------------------------------------------------------------
void displayBootMessage(const char* l1, const char* l2) {
  lcd.fillScreen(T_BG);
  drawText(lcd, l1, SCR_W / 2, 140, T_TEXT, T_BG, &fonts::efontCN_24,
           lgfx::textdatum::middle_center);
  if (l2) drawText(lcd, l2, SCR_W / 2, 180, T_DIM, T_BG, &fonts::efontCN_16,
                   lgfx::textdatum::middle_center);
}

// ---------------------------------------------------------------------------
// 阶段1：屏幕自检页
// ---------------------------------------------------------------------------
void displaySelfTest(uint8_t page) {
  switch (page) {
    case 0: {  // 三原色 + 白：判断反色 / 红蓝互换
      lcd.fillScreen(0x0000);
      const uint16_t cols[4]  = {0xF800, 0x07E0, 0x001F, 0xFFFF};
      const char*    names[4] = {"红", "绿", "蓝", "白"};
      for (int i = 0; i < 4; i++) {
        int x = i * 60;
        lcd.fillRect(x, 40, 60, 150, cols[i]);
        drawText(lcd, names[i], x + 30, 205, 0x0000, cols[i],
                 &fonts::efontCN_24, lgfx::textdatum::middle_center);
      }
      drawText(lcd, "1/3 色块", SCR_W / 2, 10, 0xFFFF, 0x0000,
               &fonts::efontCN_12, lgfx::textdatum::middle_center);
      drawText(lcd, "左起应为 红 绿 蓝 白", SCR_W / 2, 240, 0xFFFF, 0x0000,
               &fonts::efontCN_12, lgfx::textdatum::middle_center);
      break;
    }
    case 1: {  // 字体分级展示
      lcd.fillScreen(C_BG);
      drawText(lcd, "ST7789 240x320", SCR_W / 2, 20, C_TEXT, C_BG,
               &fonts::Font6, lgfx::textdatum::middle_center);
      drawText(lcd, "中文：桌面空气质量显示器", SCR_W / 2, 90, C_FRESH, C_BG,
               &fonts::efontCN_24, lgfx::textdatum::middle_center);
      drawText(lcd, "CO2  温度  湿度  时间", SCR_W / 2, 130, C_TEXT, C_BG,
               &fonts::efontCN_16, lgfx::textdatum::middle_center);
      drawText(lcd, "0123456789 %RH °C", SCR_W / 2, 160, C_DIM, C_BG,
               &fonts::efontCN_16, lgfx::textdatum::middle_center);
      drawText(lcd, "2/3 字体测试", SCR_W / 2, 210, C_WARN, C_BG,
               &fonts::efontCN_12, lgfx::textdatum::middle_center);
      break;
    }
    default: {  // 竖线：查缺列 / 重影
      lcd.fillScreen(0x0000);
      for (int x = 0; x < SCR_W; x += 2) lcd.drawFastVLine(x, 0, SCR_H, 0xFFFF);
      lcd.drawRect(0, 0, SCR_W, SCR_H, 0xF800);
      drawText(lcd, "3/3 竖线", SCR_W / 2, 160, 0xFFFF, 0x0000,
               &fonts::efontCN_12, lgfx::textdatum::middle_center);
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// 主界面：静态部分
// ---------------------------------------------------------------------------
void uiDrawStatic() {
  lcd.fillScreen(T_BG);
  lcd.setTextWrap(false);

  // 三块卡片
  drawCard(TIM_X, TIM_Y, TIM_W, TIM_H);
  drawCard(C_X, C_Y, C_W, C_H);
  drawCard(TC_X, B_Y, TC_W, B_H);
  drawCard(HC_X, B_Y, HC_W, B_H);

  // CO2 标题 + 单位 + 进度条底槽
  //   标题底部必须停在 CO2 大数字 sprite 起点(NUM_SPR_Y=109)之前：
  //   sprite 每次 uiUpdate 都 fillSprite(T_CARD)+pushSprite 覆盖 x=18..170，
  //   标题字形下沿若探进该区域，最底下一行像素会被黑底擦掉（"2" 缺底横的根因）。
  //   改用 bottom_left 把字形底边钉在 NUM_SPR_Y-2，与字体度量彻底脱钩。
  drawText(lcd, "CO2", C_IN_X, NUM_SPR_Y - 2, T_DIM, T_CARD,
           &fonts::FreeMono12pt7b, lgfx::textdatum::bottom_left);
  drawText(lcd, "ppm", UNIT_X, NUM_B, T_MUTED, T_CARD, &fonts::efontCN_16,
           lgfx::textdatum::bottom_left);
  drawBarTrack();

  // 底部卡标题
  drawText(lcd, "温度", TC_X + PAD, CARD_TITLE_Y, T_DIM, T_CARD,
           &fonts::efontCN_16);
  drawText(lcd, "湿度", HC_X + PAD, CARD_TITLE_Y, T_DIM, T_CARD,
           &fonts::efontCN_16);

  // 单位
  drawText(lcd, "°C", TC_X + CARD_NUM_R + 4, CARD_NUM_B, T_MUTED, T_CARD,
           &fonts::efontCN_12, lgfx::textdatum::bottom_left);
  drawText(lcd, "%", HC_X + CARD_NUM_R + 4, CARD_NUM_B, T_MUTED, T_CARD,
           &fonts::efontCN_12, lgfx::textdatum::bottom_left);
}

// ---------------------------------------------------------------------------
// 主界面：按变化局部重绘
// ---------------------------------------------------------------------------
void uiUpdate(const UiData& d, bool force) {
  static bool inited      = false;
  static char lastDate[12] = "";
  static char lastTime[8]  = "";
  static bool lastClockOk  = false;
  static int  lastHour     = -1;

  // CO2 卡：数字 / 单位 / 版式 / 各版式的缓存 key
  static char     lastNum[8]   = "";
  static uint16_t lastNumCol   = 0;
  static bool     lastUnitDim  = true;
  static int      lastLayout   = -1;  // 0 浓度条 / 1 校准进度 / 2 校准结果
  static char     lastBarKey[12] = "";
  static char     lastCalKey[48] = "";
  static char     lastResKey[96] = "";
  static char lastTemp[10] = "";
  static char lastHum[10]  = "";
  static int  lastTLv      = -1;
  static int  lastHLv      = -1;
  static bool lastTempOk   = false;
  static bool lastHumOk    = false;

  if (force) inited = false;

  // ---------------- 时间卡 ----------------
  if (!inited || strcmp(lastDate, d.dateStr) != 0 ||
      strcmp(lastTime, d.timeStr) != 0 ||
      d.clockValid != lastClockOk || (int)d.hour != lastHour) {
    strncpy(lastDate, d.dateStr, sizeof(lastDate) - 1);
    lastDate[sizeof(lastDate) - 1] = '\0';
    strncpy(lastTime, d.timeStr, sizeof(lastTime) - 1);
    lastTime[sizeof(lastTime) - 1] = '\0';
    lastClockOk = d.clockValid;
    lastHour    = d.hour;
    drawClock(d);
  }

  // ---------------- CO2 ----------------
  // mode：0 正常 / 1 预热 / 2 故障 / 3 无数据 / 4 校准
  //   校准优先于其它状态：校准期间数字用中性色、不套档位，也不显示「闷热」等档位文字
  const bool calBusy = (d.calState != CAL_ST_IDLE);
  const int mode = calBusy ? 4
                 : !d.sensorOk      ? 2
                 : d.warming        ? 1
                 : (d.co2Valid && d.co2 > 0) ? 0
                                    : 3;

  // ---- 大数字 ----
  const bool numOk = (mode == 0) ||
                     (mode == 4 && d.sensorOk && d.co2Valid && d.co2 > 0);
  char cbuf[8];
  if (numOk) snprintf(cbuf, sizeof(cbuf), "%u", (unsigned)d.co2);
  else       snprintf(cbuf, sizeof(cbuf), "--");

  const uint16_t numCol = (mode == 0) ? co2Style(d.level).color
                                      : (numOk ? T_TEXT : T_MUTED);

  if (!inited || strcmp(cbuf, lastNum) != 0 || numCol != lastNumCol) {
    drawBigNumber(cbuf, numCol);
    strncpy(lastNum, cbuf, sizeof(lastNum) - 1);
    lastNum[sizeof(lastNum) - 1] = '\0';
    lastNumCol = numCol;
  }

  // 单位 ppm 的颜色跟随状态（异常态压暗）
  const bool unitDim = !numOk;
  if (!inited || unitDim != lastUnitDim) {
    drawText(lcd, "ppm", UNIT_X, NUM_B, unitDim ? T_MUTED : T_DIM, T_CARD,
             &fonts::efontCN_16, lgfx::textdatum::bottom_left);
    lastUnitDim = unitDim;
  }

  // ---- 徽章：校准 > 长按进度 > 常规档位 ----
  char btext[16];
  uint16_t bcol;
  if (calBusy) {
    if (d.calState == CAL_ST_DONE) {
      snprintf(btext, sizeof(btext), "已校准");
      bcol = C_FRESH;
    } else if (d.calState == CAL_ST_FAIL) {
      snprintf(btext, sizeof(btext), "校准失败");
      bcol = C_BAD;
    } else {
      snprintf(btext, sizeof(btext), "校准中");
      bcol = C_INDIGO;
    }
  } else if (d.btnHoldPct > 0) {
    // 长按过程中把进度放在徽章上，不挤占其它排版
    snprintf(btext, sizeof(btext), "长按 %u%%", (unsigned)d.btnHoldPct);
    bcol = C_COOL;
  } else {
    const StatusStyle st = (mode == 0)
                               ? co2Style(d.level)
                               : StatusStyle{T_MUTED, mode == 2 ? "故障"
                                                          : mode == 1 ? "预热"
                                                                      : "无数据"};
    snprintf(btext, sizeof(btext), "%s", st.text);
    bcol = st.color;
  }
  drawBadgeCached(btext, bcol, !inited);

  // ---- 进度条 / 刻度行（两种校准版式会顶替掉浓度条和刻度）----
  //   版式 0：浓度分段条 + 刻度 400/1000/2000
  //   版式 1：校准进度条 + 一行状态文字（等待稳定 / 已稳定）
  //   版式 2：整块换成两行结果文字（进度条、刻度都清掉）
  const int layout = calBusy ? ((d.calState >= CAL_ST_DONE) ? 2 : 1) : 0;
  const bool layoutChanged = (!inited || layout != lastLayout);
  if (layoutChanged) {
    // 换版式先清条带区域，避免刻度字/旧进度条残留（165..189，不碰卡片描边）
    lcd.fillRect(BAR_X - 2, BAND_Y, BAR_W + 4, BAND_H, T_CARD);
    lastLayout = layout;
  }

  if (layout == 0) {
    // ---- 正常：浓度分段条 ----
    const bool hasData = (mode == 0);
    char bk[12];
    snprintf(bk, sizeof(bk), "%d|%u", hasData ? (int)d.co2 : -1,
             hasData ? (unsigned)d.level : 0u);
    if (layoutChanged || strcmp(bk, lastBarKey) != 0) {
      if (hasData) drawBar(d.co2, co2Style(d.level).color);
      else         drawBarTrack();
      strncpy(lastBarKey, bk, sizeof(lastBarKey) - 1);
      lastBarKey[sizeof(lastBarKey) - 1] = '\0';
    }
  } else if (layout == 1) {
    // ---- 校准中：进度条按「已收样本 / 需要样本」推进，稳定后满格 ----
    const uint8_t need = d.calNeed ? d.calNeed : 1;
    int pct;
    if (d.calStable || d.calState == CAL_ST_APPLY) {
      pct = 100;
    } else {
      pct = (int)d.calSamples * 100 / need;
      if (pct > 100) pct = 100;
    }

    char line[40];
    if (d.calStable || d.calState == CAL_ST_APPLY) {
      snprintf(line, sizeof(line), "已稳定，正在校准");
    } else {
      snprintf(line, sizeof(line), "等待稳定 %u/%u · 剩余 %02u:%02u",
               (unsigned)d.calSamples, (unsigned)need,
               (unsigned)(d.calRemainS / 60), (unsigned)(d.calRemainS % 60));
    }

    char key[48];
    snprintf(key, sizeof(key), "%d|%s", pct, line);
    if (layoutChanged || strcmp(key, lastCalKey) != 0) {
      drawCalBar(pct, C_INDIGO);
      // 先清这一行再画：样本数位数变化时不会留下半个旧字符
      lcd.fillRect(BAR_X, CAL_TXT_Y - 1, BAR_W, 13, T_CARD);
      drawText(lcd, line, SCR_W / 2, CAL_TXT_Y, T_DIM, T_CARD,
               &fonts::efontCN_12, lgfx::textdatum::top_center);
      strncpy(lastCalKey, key, sizeof(lastCalKey) - 1);
      lastCalKey[sizeof(lastCalKey) - 1] = '\0';
    }
  } else {
    // ---- 校准结果：两行小字，5 秒后自动回正常显示 ----
    // l1 要放得下最长的失败原因（中文 3 字节/字，「不稳定，请换通风处重试」= 33 字节）
    char l1[48], l2[40];
    if (d.calState == CAL_ST_DONE) {
      snprintf(l1, sizeof(l1), "参考 %uppm", (unsigned)d.calRefPpm);
      snprintf(l2, sizeof(l2), "校准前 %uppm", (unsigned)d.calPrevPpm);
    } else {
      snprintf(l1, sizeof(l1), "%s", d.calFailText ? d.calFailText : "校准失败");
      snprintf(l2, sizeof(l2), "长按 BOOT 可重试");
    }

    char key[96];
    snprintf(key, sizeof(key), "%s|%s", l1, l2);
    if (layoutChanged || strcmp(key, lastResKey) != 0) {
      drawText(lcd, l1, SCR_W / 2, CAL_RES_Y1,
               d.calState == CAL_ST_DONE ? C_FRESH : C_BAD, T_CARD,
               &fonts::efontCN_12, lgfx::textdatum::top_center);
      drawText(lcd, l2, SCR_W / 2, CAL_RES_Y2, T_DIM, T_CARD,
               &fonts::efontCN_12, lgfx::textdatum::top_center);
      strncpy(lastResKey, key, sizeof(lastResKey) - 1);
      lastResKey[sizeof(lastResKey) - 1] = '\0';
    }
  }

  // ---------------- 温度 ----------------
  const bool tempOk = d.sensorOk;  // 预热期也照常显示温湿度
  char tbuf[10];
  if (tempOk) snprintf(tbuf, sizeof(tbuf), "%.1f", d.temp);
  else        snprintf(tbuf, sizeof(tbuf), "--");

  if (!inited || !tempOk || !lastTempOk || strcmp(tbuf, lastTemp) != 0 ||
      (int)d.tempLevel != lastTLv) {
    const StatusStyle st = tempOk ? tempStyle(d.tempLevel)
                                  : StatusStyle{T_MUTED, "--"};
    drawSmallNumber(TC_X, tbuf, st.color);
    drawStatusRow(TC_X + 14, st.text, st.color);

    strncpy(lastTemp, tbuf, sizeof(lastTemp) - 1);
    lastTemp[sizeof(lastTemp) - 1] = '\0';
    lastTLv    = d.tempLevel;
    lastTempOk = tempOk;
  }

  // ---------------- 湿度 ----------------
  const bool humOk = d.sensorOk;
  char hbuf[10];
  if (humOk) snprintf(hbuf, sizeof(hbuf), "%.1f", d.hum);
  else       snprintf(hbuf, sizeof(hbuf), "--");

  if (!inited || !humOk || !lastHumOk || strcmp(hbuf, lastHum) != 0 ||
      (int)d.humLevel != lastHLv) {
    const StatusStyle st = humOk ? humStyle(d.humLevel)
                                 : StatusStyle{T_MUTED, "--"};
    drawSmallNumber(HC_X, hbuf, st.color);
    drawStatusRow(HC_X + 14, st.text, st.color);

    strncpy(lastHum, hbuf, sizeof(lastHum) - 1);
    lastHum[sizeof(lastHum) - 1] = '\0';
    lastHLv    = d.humLevel;
    lastHumOk  = humOk;
  }

  inited = true;
}

// ---------------------------------------------------------------------------
// 阶段2：传感器调试页（竖屏）
// ---------------------------------------------------------------------------
void uiDebugSensor(const UiData& d) {
  static bool inited = false;
  if (!inited) {
    lcd.fillScreen(T_BG);
    drawText(lcd, "SCD30 调试", SCR_W / 2, 14, T_TEXT, T_BG, &fonts::efontCN_16,
             lgfx::textdatum::middle_center);
    drawText(lcd, "CO2", C_IN_X, 44, T_DIM, T_BG, &fonts::efontCN_16);
    drawText(lcd, "温度", C_IN_X, 140, T_DIM, T_BG, &fonts::efontCN_16);
    drawText(lcd, "湿度", C_IN_X, 200, T_DIM, T_BG, &fonts::efontCN_16);
    inited = true;
  }

  if (!d.sensorOk) {
    drawText(lcd, "传感器未找到", SCR_W / 2, 100, T_MUTED, T_BG,
             &fonts::efontCN_24, lgfx::textdatum::middle_center);
    drawText(lcd, "SDA=GPIO4 SCL=GPIO5 VDD=5V", SCR_W / 2, 260, T_DIM, T_BG,
             &fonts::efontCN_12, lgfx::textdatum::middle_center);
    return;
  }

  char buf[24];
  lcd.fillRect(C_IN_X, 64, 200, 50, T_BG);
  snprintf(buf, sizeof(buf), "%u ppm", (unsigned)d.co2);
  drawText(lcd, buf, C_IN_X, 68, co2Style(d.level).color, T_BG,
           &fonts::FreeMono24pt7b);

  lcd.fillRect(C_IN_X, 160, 200, 32, T_BG);
  snprintf(buf, sizeof(buf), "%.1f°C", d.temp);
  drawText(lcd, buf, C_IN_X, 160, tempStyle(d.tempLevel).color, T_BG,
           &fonts::efontCN_24);

  lcd.fillRect(C_IN_X, 220, 200, 32, T_BG);
  snprintf(buf, sizeof(buf), "%.1f%%", d.hum);
  drawText(lcd, buf, C_IN_X, 220, humStyle(d.humLevel).color, T_BG,
           &fonts::efontCN_24);

  drawText(lcd, d.warming ? "预热中" : "读数正常", C_IN_X, 280,
           d.warming ? T_MUTED : C_FRESH, T_BG, &fonts::efontCN_16);
}

// ---------------------------------------------------------------------------
// 阶段3：WiFi / NTP 调试页（竖屏）
// ---------------------------------------------------------------------------
void uiDebugClock(const UiData& d) {
  static bool inited = false;
  if (!inited) {
    lcd.fillScreen(T_BG);
    drawText(lcd, "WiFi / NTP 调试", SCR_W / 2, 14, T_TEXT, T_BG,
             &fonts::efontCN_16, lgfx::textdatum::middle_center);
    inited = true;
  }

  char buf[20];
  if (d.clockValid) snprintf(buf, sizeof(buf), "%s %s", d.dateStr, d.timeStr);
  else              snprintf(buf, sizeof(buf), "---- -- -- --:--");

  lcd.fillRect(10, 60, 220, 40, T_BG);
  drawText(lcd, buf, SCR_W / 2, 80,
           d.clockValid ? clockColor(d.hour) : T_MUTED, T_BG,
           &fonts::FreeMono12pt7b, lgfx::textdatum::middle_center);

  const char* ws = (d.wifiState == 2) ? "WiFi 已连接"
                 : (d.wifiState == 1) ? "WiFi 连接中"
                                      : "WiFi 未连接";
  drawText(lcd, ws, 10, 150,
           (d.wifiState == 2) ? C_FRESH : C_WARN, T_BG, &fonts::efontCN_16);
  drawText(lcd, d.ntpSynced ? "NTP 已校时" : "NTP 未校时", 10, 190,
           d.ntpSynced ? C_FRESH : T_MUTED, T_BG, &fonts::efontCN_16);

  snprintf(buf, sizeof(buf), "RSSI %d dBm", (int)d.rssi);
  drawText(lcd, buf, 10, 230, T_DIM, T_BG, &fonts::efontCN_16);
}
