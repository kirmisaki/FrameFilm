/**
 * PN7160 临时验证 —— 卡模拟（T4T / NDEF）
 *
 * 接线（当前临时飞线）：
 *   PN7160 IRQ -> GPIO17
 *   PN7160 SCL -> GPIO18
 *   PN7160 SDA -> GPIO8
 *   PN7160 VEN -> GPIO1
 *   PN7160 DWL_REQ -> 低（正常启动；模块一般自带 10k 下拉）
 *   PN7160 供电 -> 3V3_C（GPIO9 拉高后上电）或 3V3
 *
 * 手机触碰后可读到一条 NDEF 文本记录。库：ElectronicCats（MIT），地址 0x28。
 */
#include <Arduino.h>

#include "Electroniccats_PN7150.h"
#include "T4T_NDEF_emu.h"

#define BOARD_3V3C_EN_PIN 9
#define PN7160_IRQ_PIN 17
#define PN7160_VEN_PIN 1
#define PN7160_I2C_SDA 8
#define PN7160_I2C_SCL 18
#define PN7160_I2C_ADDR 0x28

Electroniccats_PN7150 nfc(PN7160_IRQ_PIN, PN7160_VEN_PIN, PN7160_I2C_ADDR, PN7160);

/* 直接给 T4T 模拟喂一条现成的 NDEF 记录，绕开库里的 NdefMessage：
 * NdefRecord::getWellKnownContent() 只 new 了 payloadLength 字节，却写
 * 7 + payloadLength 字节，会当场把堆踩坏（tlsf assert）。
 *
 * 内容："FrameFilm PN7160 EMU"（TNF=Well Known Text, lang=en） */
static const unsigned char s_ndef_text[] = {
    0xD1, 0x01, 0x17, 0x54, 0x02, 0x65, 0x6E, 0x46, 0x72, 0x61, 0x6D, 0x65,
    0x46, 0x69, 0x6C, 0x6D, 0x20, 0x50, 0x4E, 0x37, 0x31, 0x36, 0x30, 0x20,
    0x45, 0x4D, 0x55};

static bool s_nfc_ready = false;

static bool nfc_start_emulation(void) {
  Serial.println("[NFC] begin() ...");
  if (nfc.begin()) {
    Serial.println("[NFC] 初始化失败：检查 VEN/DWL_REQ/供电/上拉/地址 0x28");
    return false;
  }

  Serial.println("[NFC] 切到卡模拟模式 ...");
  if (!nfc.setEmulationMode()) {
    Serial.println("[NFC] setEmulationMode 失败");
    return false;
  }

  Serial.println("[NFC] 卡模拟已启动，用手机/读卡器靠近天线");
  return true;
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== PN7160 EMULATION test / FrameFilmCommon ===");

  /* 3V3_C 受 GPIO9 控制；PN7160 若从该轨取电，必须先上电 */
  pinMode(BOARD_3V3C_EN_PIN, OUTPUT);
  digitalWrite(BOARD_3V3C_EN_PIN, HIGH);
  delay(100);

  /* 先占住 I2C 总线：库里 connectNCI() 的 Wire.begin() 检测到已初始化会直接返回，
     不会把引脚改回默认值 */
  Wire.begin(PN7160_I2C_SDA, PN7160_I2C_SCL, 100000);
  Wire.setClock(100000);
  Serial.printf("I2C SDA=%d SCL=%d @100kHz, IRQ=%d, VEN=%d, addr=0x%02X\n",
                PN7160_I2C_SDA, PN7160_I2C_SCL, PN7160_IRQ_PIN, PN7160_VEN_PIN,
                PN7160_I2C_ADDR);

  /* 模拟卡里的 NDEF 内容（手机读到的那条） */
  T4T_NDEF_EMU_SetMessage((unsigned char *)s_ndef_text, sizeof(s_ndef_text), NULL);

  s_nfc_ready = nfc_start_emulation();
}

void loop() {
  if (!s_nfc_ready) {
    delay(2000);
    s_nfc_ready = nfc_start_emulation();
    return;
  }

  /* isReaderDetected() 在收到 SELECT AID 时返回 true，随后把后续 APDU 交给
     T4T NDEF 模拟状态机处理 */
  if (nfc.isReaderDetected()) {
    Serial.println("[NFC] 读卡器已选中，发送 NDEF ...");
    nfc.sendMessage();
    Serial.println("[NFC] 本次交互结束，等待下一次");
    delay(300);
  } else {
    delay(20);
  }
}
