// =============================================================================
// 上拉/驱动 判定（区分「线没接通」和「接到带动脚的引脚」）
//   同一根线用三种模式读一遍：
//     1) INPUT            —— 内部全关。读到 1 = 外面有上拉电阻（模块在且已上电）
//                            读到 0 = 外面什么都没有（线没接通 / 模块没电）
//     2) INPUT_PULLUP     —— 内部 ~45k 上拉。读到 0 = 外面有下拉，且比 45k 强
//     3) INPUT_PULLDOWN   —— 内部 ~45k 下拉。读到 1 = 外面有强上拉或正在被驱动高
//   每 3 秒刷一次，方便插拔时观察。
// =============================================================================
#include <Arduino.h>

#define DBG Serial0   // 本板 USB 走 CH343 -> UART0(GPIO20/21)

static const uint8_t P_SDA = 4;
static const uint8_t P_SCL = 5;

static int readMode(uint8_t pin, uint8_t mode) {
  pinMode(pin, mode);
  delay(6);
  return digitalRead(pin);
}

static void report(const char* name, uint8_t pin) {
  int f  = readMode(pin, INPUT);           // 浮空
  int pu = readMode(pin, INPUT_PULLUP);    // 内部上拉
  int pd = readMode(pin, INPUT_PULLDOWN);  // 内部下拉
  pinMode(pin, INPUT_PULLUP);
  delay(4);

  DBG.printf("  %-10s 浮空=%d 内上拉=%d 内下拉=%d  ->  ", name, f, pu, pd);

  if (f == 1 && pu == 1 && pd == 1)      DBG.println("外部强上拉/被驱动高（模块有上拉且上电，线是通的）");
  else if (f == 1 && pu == 1 && pd == 0) DBG.println("外部有上拉电阻（模块上电、线通，正常空闲态）");
  else if (f == 0 && pu == 0 && pd == 0) DBG.println("外部强下拉（线接到 GND / 被别的芯片拉低）");
  else if (f == 0 && pu == 1 && pd == 0) DBG.println("外面什么都没有（线没接通 / 模块没电）");
  else                                   DBG.println("状态异常，看数值");
}

static void driveTest(const char* name, uint8_t pin) {
  int f  = readMode(pin, INPUT);           // 浮空
  int pu = readMode(pin, INPUT_PULLUP);    // 内部上拉

  pinMode(pin, OUTPUT);
  digitalWrite(pin, HIGH);
  delay(4);
  int hi = digitalRead(pin);               // 推挽强驱高，读回

  digitalWrite(pin, LOW);
  delay(4);
  int lo = digitalRead(pin);
  pinMode(pin, INPUT_PULLUP);
  delay(4);

  DBG.printf("  %-10s 浮空=%d 内上拉=%d  打高读回=%d 打低读回=%d  ->  ",
             name, f, pu, hi, lo);
  if (hi == 0)      DBG.println("【硬短地】这条线正接在 GND 上，或线被压破皮短路");
  else if (lo == 1) DBG.println("异常：打低还读 1，引脚可能已损坏");
  else              DBG.printf("线路正常；空闲被外部拉%s\n", pu ? "不低(高)" : "低");
}

void setup() {
  Serial.begin(115200);
  Serial0.begin(115200);
  delay(1200);
  DBG.println();
  DBG.println("######## 硬短地判定（每 3 秒刷新）########");
}

void loop() {
  driveTest("SDA/GPIO4", P_SDA);
  driveTest("SCL/GPIO5", P_SCL);
  DBG.println("---------------------------------------------");
  delay(3000);
}
