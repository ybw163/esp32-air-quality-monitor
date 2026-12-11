// =============================================================================
// log.h —— 双通道串口日志
// -----------------------------------------------------------------------------
// 为什么要这样做：
//   ESP32-C3 的日志有两条路可以出来：
//     (A) 原生 USB-CDC  —— 板子 Type-C 直连芯片 USB 时走这条（platformio.ini 里
//                          的 ARDUINO_USB_CDC_ON_BOOT=1 就是让它当 Serial）
//     (B) UART0 -> USB 转串口芯片（CH343 / CP2102 等）—— 很多国产核心板走这条
//   不同批次的板子可能只有其中一条，所以这里把日志同时往两边写：
//   你用串口监视器打开哪个 COM 口，都能看到内容。
//
// 用法：把原来写 Serial.print / Serial.printf 的地方写成 LOG.print / LOG.printf
// =============================================================================
#pragma once

#include <Arduino.h>

class LogTee : public Print {
 public:
  void begin(unsigned long baud) {
    Serial.begin(baud);  // USB-CDC（若 ARDUINO_USB_CDC_ON_BOOT=0，这里就是 UART0）
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
    Serial0.begin(baud, SERIAL_8N1, 20, 21);  // UART0: RX=GPIO20 / TX=GPIO21
#endif
  }

  size_t write(uint8_t c) override { return write(&c, 1); }

  size_t write(const uint8_t* buf, size_t len) override {
    // 没插电脑时就不往 CDC 写，避免拖慢界面刷新
    if (Serial) Serial.write(buf, len);
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
    Serial0.write(buf, len);
#endif
    return len;
  }
};

extern LogTee LOG;
