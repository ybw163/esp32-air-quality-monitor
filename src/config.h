// =============================================================================
// config.h —— 全局配置（唯一需要你改的文件）
// -----------------------------------------------------------------------------
// 这里集中了：引脚、屏幕参数、CO2 分级阈值、温度补偿、亮度、时区、刷新周期。
// 想调什么就改这里，其它 .cpp 文件不用动。
// =============================================================================
#pragma once

#include <stdint.h>

// -----------------------------------------------------------------------------
// 0. 分阶段验证开关
//    通常由 platformio.ini 的 -DAPP_STAGE=x 覆盖，这里只是兜底默认值。
//    1 = 只测屏幕   2 = 只测传感器   3 = 只测 WiFi/NTP   4 = 完整界面
// -----------------------------------------------------------------------------
#ifndef APP_STAGE
#define APP_STAGE 4
#endif

// =============================================================================
// 1. 屏幕（ST7789 / SPI）—— 严格对应用户接线
// =============================================================================
#define PIN_LCD_SCLK   2    // SCL / SCK
#define PIN_LCD_MOSI   3    // SDA / MOSI
#define PIN_LCD_CS     7    // CS
#define PIN_LCD_DC     6    // AD（A0 / DC，命令/数据选择）
#define PIN_LCD_RST    11   // RST
#define PIN_LCD_BL     10   // BL 背光（PWM）

#define LCD_PANEL_W    240  // 面板物理宽度（竖屏）
#define LCD_PANEL_H    320  // 面板物理高度（竖屏）

// 旋转方向：0/2 = 竖屏 240x320，1/3 = 横屏 320x240
// 本设计是竖屏布局，必须是 0 或 2；
// 2026-12-11 应用户要求旋转 180°：0 -> 2（仍是竖屏 240x320，UI 坐标不变）
#define TFT_ROTATION   2

#define LCD_SPI_HZ     40000000UL  // SPI 写时钟 40MHz；花屏/白屏可降到 20000000
#define LCD_BL_PWM_HZ  5000        // 背光 PWM 频率
#define LCD_BL_CHANNEL 0           // LEDC 通道（C3 共 6 个，0~5 任选）

// ---- 颜色修正 ----
// ST7789 的 IPS 屏大多需要反色；如果开机后背景变白、文字变黑 -> 把 LCD_INVERT 改为 false
// 2026-12-11：实测本屏无需反色（true 时黑底//深卡片被翻成白底，怎么改颜色都是白的）-> 改 false
#define LCD_INVERT     false
// 如果红蓝色互换（该是红色却显示蓝色）-> 把 LCD_RGB_ORDER 改为 true
#define LCD_RGB_ORDER  false
// 少数面板（240x320 带边）需要平移，正常填 0
#define LCD_OFFSET_X   0
#define LCD_OFFSET_Y   0

// =============================================================================
// 2. 背光 + 夜间主题（按时间段自动切换）
// -----------------------------------------------------------------------------
//  08:00 - 21:00  白天模式：深色底 + 白字，亮度 BRIGHT_DAY
//  21:00 - 23:30  夜间模式：纯黑底 + 黄字，亮度 BRIGHT_EVENING
//  23:30 - 24:00  亮度从 BRIGHT_EVENING 线性降到 BRIGHT_MIN
//  00:00 - 08:00  夜间模式 + 最低亮度 BRIGHT_MIN
// =============================================================================
#define BRIGHT_DAY       200   // 白天亮度 0~255（中等偏亮）
#define BRIGHT_EVENING   120   // 21:00-23:30 夜间主题亮度
#define BRIGHT_MIN         0   // 00:00-08:00 亮度：0 = 完全关闭背光（熄屏）
                               //   想留一点微光就改 5~15
#define NIGHT_RAMP_MIN    30   // 23:30 起用多少分钟降到最低

// 夜间熄屏后，按一下板载 BOOT 键临时亮屏，方便半夜看时间
#define NIGHT_PEEK_ENABLE 1    // 0 = 关闭该功能
#define NIGHT_PEEK_MS     10000 // 亮屏时长（毫秒）
#define PIN_BTN_BOOT      9    // ESP32-C3 的 BOOT 键就是 GPIO9

#define NIGHT_START_HOUR  21   // 进入夜间主题（黑底黄字）
#define NIGHT_START_MIN    0
#define DIM_START_HOUR    23   // 开始逐渐降亮
#define DIM_START_MIN     30
#define DAY_START_HOUR     8   // 恢复白天模式

// 夜间主题配色（纯黑底 + 黄字）
#define C_NIGHT_BG    RGB565(  0,   0,   0)
#define C_NIGHT_CARD  RGB565(  0,   0,   0)
#define C_NIGHT_LINE  RGB565( 96,  80,  32)
#define C_NIGHT_TEXT  RGB565(255, 214,  74)
#define C_NIGHT_DIM   RGB565(176, 146,  52)

// 夜间 CO2 数字是否保留分级颜色：1=保留（一眼看出空气好坏）0=统一黄色
#define NIGHT_CO2_KEEP_COLOR 1

// =============================================================================
// 3. SCD30（I2C）
// =============================================================================
#define PIN_I2C_SDA    4     // SCD30 RX/SDA
#define PIN_I2C_SCL    5     // SCD30 TX/SCL
#define I2C_FREQ_HZ    100000UL  // SCD30 只支持 100kHz，不要改高
#define I2C_TIMEOUT_MS 500   // 放宽 SCL 时钟拉伸超时（SCD30 会长时间拉低 SCL）

#define SCD30_ADDRESS     0x61   // SCD30 固定地址
#define SCD30_INTERVAL_S  30     // 测量间隔（秒）：SCD30 允许 2~1800，默认 2
                                 //   30s 一次 = 每分钟 2 个点，省电、读数更稳
#define SCD30_ASC_ENABLE  true   // 自动基线校准 ASC（建议常开）
#define SCD30_TEMP_OFFSET 0.6f   // 温度偏移（°C）：传感器会从读数里减掉这个值
                                 // 校准方法：偏移 = 传感器原始读数 - 实际室温
                                 //   2026-12-11 标定：原始≈23.6℃、真实室温 23℃ -> 偏移 0.6
                                 //   （旧值 3.0 会让显示偏低约 2.4℃，已废弃）

#define HUM_OFFSET 6.0f          // 湿度软件修正（%RH）：SCD30 没有湿度偏移寄存器，
                                 // 只能在代码里加。校准时：偏移 = 实际湿度 - 传感器原始湿度
                                 //   2026-12-11 标定：实际 70%、原始 64% -> 偏移 6.0
                                 //   （旧值 19.0 会让显示偏高约 13%，已废弃）

#define SCD30_WARMUP_READS 1     // 前 N 次读数视为“预热中”（30s 间隔下 N=1 即 30 秒）
                                 //   想让界面一上电就显示读数可设 0
#define SCD30_POLL_MS      250   // 轮询 dataReady 的间隔（毫秒）

// =============================================================================
// 4. 配色（HEX -> RGB565）与状态阈值
// -----------------------------------------------------------------------------
// 深色卡片风：背景 #0B0F14，卡片 #151C24，1px 描边 #263240。
// 颜色一律用 RGB565(r,g,b) 从 HEX 直接换算，不手写 565 数值（手算极易错位）。
// =============================================================================
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

// ---- 基础色 ----
#define C_BG        RGB565(0x00, 0x00, 0x00)  // #000000 纯黑背景（2026-12-11 由 #0B0F14 改为纯黑）
#define C_CARD      RGB565(0x00, 0x00, 0x00)  // #000000 纯黑卡片（2026-12-11 由 #151C24 改纯黑；之前只改背景看不到效果，因为卡片铺满屏幕）
#define C_LINE      RGB565(0x26, 0x32, 0x40)  // #263240 卡片描边
#define C_TEXT      RGB565(0xF1, 0xF5, 0xF9)  // #F1F5F9 主文字
#define C_DIM       RGB565(0x8B, 0x9B, 0xB0)  // #8B9BB0 次文字
#define C_MUTED     RGB565(0x64, 0x74, 0x8B)  // #64748B 异常 / 预热

// ---- 状态色 ----
#define C_FRESH     RGB565(0x22, 0xC5, 0x5E)  // #22C55E 清新 / 舒适 / 适宜
#define C_NORMAL    RGB565(0x84, 0xCC, 0x16)  // #84CC16 CO2 一般
#define C_WARN      RGB565(0xF5, 0x9E, 0x0B)  // #F59E0B 偏高 / 偏热 / 干燥 / 清晨傍晚
#define C_BAD       RGB565(0xEF, 0x44, 0x44)  // #EF4444 闷热 / 过热
#define C_COOL      RGB565(0x38, 0xBD, 0xF8)  // #38BDF8 偏冷 / 偏潮 / 清晨
#define C_INDIGO    RGB565(0x81, 0x8C, 0xF8)  // #818CF8 潮湿 / 夜间

// ---- 时间卡按小时变色（保留备用；主界面时:分已改固定色，见 C_TIME_CLOCK）----
#define C_TIME_DAWN   C_COOL   // 06:00-10:59
#define C_TIME_DAY    C_TEXT   // 11:00-16:59
#define C_TIME_DUSK   C_WARN   // 17:00-20:59
#define C_TIME_NIGHT  C_INDIGO // 21:00-05:59

// ---- 时间卡「时:分」固定色（2026-12-11 应用户要求）----
//   原来按小时变色，傍晚那档 C_TIME_DUSK = C_WARN 与 CO2「偏高」浓度色完全一样，
//   视觉上容易和下面的 CO2 大数字混淆。改为固定靛紫，与 CO2 绿/黄绿/橙/红都不撞。
#define C_TIME_CLOCK  RGB565(0xA7, 0x8B, 0xFA)  // #A78BFA 靛紫

// ---- CO2 档位阈值（ppm）：升档阈值 / 降档阈值（迟滞）----
//   0 清新  < 800
//   1 一般  800 ~ 999
//   2 偏高  1000 ~ 1499
//   3 闷热  >= 1500
#define CO2_TH1_UP     800
#define CO2_TH1_DOWN   750
#define CO2_TH2_UP    1000
#define CO2_TH2_DOWN   950
#define CO2_TH3_UP    1500
#define CO2_TH3_DOWN  1450
#define CO2_BAR_MAX   2000    // 分段进度条满量程

// ---- 温度档位阈值（°C）：0 偏冷 / 1 舒适 / 2 偏热 / 3 过热 ----
#define TEMP_TH1_UP    18.0f   // 偏冷 -> 舒适
#define TEMP_TH1_DOWN  17.7f
#define TEMP_TH2_UP    26.1f   // 舒适 -> 偏热
#define TEMP_TH2_DOWN  25.8f
#define TEMP_TH3_UP    29.0f   // 偏热 -> 过热
#define TEMP_TH3_DOWN  28.7f

// ---- 湿度档位阈值（%RH）：0 干燥 / 1 适宜 / 2 偏潮 / 3 潮湿 ----
#define HUM_TH1_UP     30.0f   // 干燥 -> 适宜
#define HUM_TH1_DOWN   28.0f
#define HUM_TH2_UP     61.0f   // 适宜 -> 偏潮
#define HUM_TH2_DOWN   59.0f
#define HUM_TH3_UP     70.1f   // 偏潮 -> 潮湿
#define HUM_TH3_DOWN   69.0f

// =============================================================================
// 5. 时间 / 时区 / NTP
// =============================================================================
// POSIX TZ 字符串：CST-8 = 中国标准时间 UTC+8（注意符号是反的）
// 其它常用：JST-9 日本, KST-9 韩国, UTC0 零时区
#define TZ_INFO  "CST-8"

// 主用 + 备用 NTP 服务器（国内可达）
#define NTP_SERVER1  "ntp.aliyun.com"
#define NTP_SERVER2  "cn.pool.ntp.org"
#define NTP_SERVER3  "time.windows.com"

#define NTP_RESYNC_HOURS  6     // 每隔多少小时重新校时一次

// =============================================================================
// 6. 界面布局（240x320 竖屏，深色卡片风）
// -----------------------------------------------------------------------------
// 外边距 10，卡片间距 10，圆角 12，1px 描边。
// 三块卡片自上而下：时间卡 34 / CO2 主卡 136 / 底部双卡 110。
// =============================================================================
#define UI_W        240
#define UI_H        320
#define UI_MARGIN    10
#define UI_GAP       10
#define UI_RADIUS    12   // 卡片圆角
#define UI_PAD       10   // 卡片内边距

#define CARD_TIME_X   10
#define CARD_TIME_Y   10
#define CARD_TIME_W  220
#define CARD_TIME_H   68   // 2026-12-11 34→42→56→68：拆两行（日期小字+时间大字）

#define CARD_CO2_X    10
#define CARD_CO2_Y    88   // 10+68+10
#define CARD_CO2_W   220
#define CARD_CO2_H   102   // 136→128→114→102：继续缩小，底边仍是 190

#define CARD_T_Y     200   // 温度卡（左）
#define CARD_T_X      10
#define CARD_S_W     105
#define CARD_S_H     110
#define CARD_H_X     125   // 湿度卡（右）
#define CARD_H_W     105

// =============================================================================
// 7. 运行节拍（全部基于 millis 的非阻塞调度）
// =============================================================================
#define UI_REFRESH_MS     200   // 界面检查间隔（有变化才重绘）
#define WIFI_RETRY_MS     10000 // WiFi 断线重连间隔
#define WIFI_CONNECT_TIMEOUT_MS 15000 // 单次连接等待上限
#define SERIAL_BAUD       115200

// =============================================================================
// 8. 串口日志开关
// =============================================================================
#define LOG_ENABLE  1   // 0 = 关闭串口测量日志
