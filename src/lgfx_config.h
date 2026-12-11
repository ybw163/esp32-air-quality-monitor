// =============================================================================
// lgfx_config.h —— 屏幕驱动板级定义（LovyanGFX 自定义设备类）
// -----------------------------------------------------------------------------
// 作用：把 ST7789 的 SPI 引脚、背光 PWM、面板参数全部写死在代码里，
//       这样你**不需要**去改 LovyanGFX 库源码 / 也不需要 User_Setup.h。
//
// 如果屏幕出现反色、偏色、镜像，只改 config.h 里的
//   LCD_INVERT / LCD_RGB_ORDER / TFT_ROTATION / LCD_OFFSET_X / LCD_OFFSET_Y
// =============================================================================
#pragma once

#include <LovyanGFX.hpp>
#include "config.h"

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;   // 面板驱动型号
  lgfx::Bus_SPI      _bus;     // SPI 总线（主机模式）
  lgfx::Light_PWM    _light;   // 背光 PWM

 public:
  LGFX() {
    // ---------------- SPI 总线 ----------------
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;      // ESP32-C3 只有一路通用 SPI2（FSPI）
      cfg.spi_mode   = 0;              // ST7789 模式 0
      cfg.freq_write = LCD_SPI_HZ;
      cfg.freq_read  = 16000000;
      cfg.spi_3wire  = true;           // 只用 MOSI，无 MISO（本工程没接 MISO）
      cfg.use_lock   = true;
      cfg.pin_sclk   = PIN_LCD_SCLK;
      cfg.pin_mosi   = PIN_LCD_MOSI;
      cfg.pin_miso   = -1;             // 不接
      cfg.pin_dc     = PIN_LCD_DC;     // 丝印上的 AD / A0
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }

    // ---------------- 面板参数 ----------------
    {
      auto cfg = _panel.config();
      cfg.pin_cs      = PIN_LCD_CS;
      cfg.pin_rst     = PIN_LCD_RST;
      cfg.pin_busy    = -1;
      cfg.panel_width  = LCD_PANEL_W;
      cfg.panel_height = LCD_PANEL_H;
      cfg.memory_width  = LCD_PANEL_W;
      cfg.memory_height = LCD_PANEL_H;
      cfg.offset_x     = LCD_OFFSET_X;
      cfg.offset_y     = LCD_OFFSET_Y;
      cfg.offset_rotation = 0;
      cfg.readable    = false;         // 无 MISO，禁止回读
      cfg.invert      = LCD_INVERT;    // 颜色反了改 config.h
      cfg.rgb_order   = LCD_RGB_ORDER; // 红蓝互换改 config.h
      cfg.dlen_16bit  = false;
      cfg.bus_shared  = false;
      _panel.config(cfg);
    }

    // ---------------- 背光 PWM ----------------
    {
      auto cfg = _light.config();
      cfg.pin_bl      = PIN_LCD_BL;
      cfg.invert      = false;        // 若背光“越亮越暗”，改成 true
      cfg.freq        = LCD_BL_PWM_HZ;
      cfg.pwm_channel = LCD_BL_CHANNEL;
      _light.config(cfg);
      _panel.setLight(&_light);
    }

    setPanel(&_panel);
  }
};

// 全局唯一的屏幕对象（在 display.cpp 中定义）
extern LGFX lcd;
