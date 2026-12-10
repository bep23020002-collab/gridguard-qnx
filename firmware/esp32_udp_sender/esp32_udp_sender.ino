// GridGuard sensor node: ESP32 + INA219 -> UDP "V,I\n" -> gridguardd -s udp
// Libraries: Adafruit INA219 (Arduino Library Manager).
// Wiring: INA219 SDA->GPIO21, SCL->GPIO22, VCC 3V3, GND.
// SPDX-License-Identifier: MIT
#include <WiFi.h>
#include <WiFiUdp.h>
#include <Wire.h>
#include <Adafruit_INA219.h>

const char *WIFI_SSID = "your-ssid";
const char *WIFI_PASS = "your-password";
const char *QNX_HOST  = "192.168.1.50";   // IP of the QNX target
const uint16_t QNX_PORT = 5005;
const uint32_t PERIOD_MS = 20;            // 50 Hz

Adafruit_INA219 ina;
WiFiUDP udp;

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  if (!ina.begin()) Serial.println("INA219 not found");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(200);
  Serial.printf("WiFi ok, sending to %s:%u\n", QNX_HOST, QNX_PORT);
}

void loop() {
  static uint32_t next = 0;
  if (millis() < next) return;
  next = millis() + PERIOD_MS;

  float v = ina.getBusVoltage_V() + ina.getShuntVoltage_mV() / 1000.0f;
  float i = ina.getCurrent_mA() / 1000.0f;

  char msg[32];
  int n = snprintf(msg, sizeof msg, "%.3f,%.4f\n", v, i);
  udp.beginPacket(QNX_HOST, QNX_PORT);
  udp.write((const uint8_t *)msg, n);
  udp.endPacket();
}
