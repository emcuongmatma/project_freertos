#define BLYNK_TEMPLATE_ID "TMPL69PK2eesb"
#define BLYNK_TEMPLATE_NAME "ESP32 CAM BIEN KHI GAS"
#define BLYNK_AUTH_TOKEN "3qNUmTkPd64TbZVmTIw4rNUa3vg9WFNb"

#define BLYNK_PRINT Serial

#include <WiFi.h>
#include <WiFiClient.h>
#include <BlynkSimpleEsp32.h>

char ssid[] = "WeChat";
char pass[] = "88888888";

#define RXD2 16
#define TXD2 17

int gasValue = 0;
int flameStatus = 1;
bool isFire = false;
int pumpState = 0;
int fanState = 0;
int doorState = 0;
bool isAutoMode = true;  // Biến cờ theo dõi chế độ hiện tại

void setup() {
  Serial.begin(115200);
  Serial2.begin(38400, SERIAL_8N1, RXD2, TXD2);
  Serial2.setTimeout(50);  // Timeout ngắn để hạn chế trễ

  Serial.println("Starting ESP32 Gateway...");

  WiFi.begin(ssid, pass);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected.");

  Blynk.config(BLYNK_AUTH_TOKEN);
  Blynk.connect();
}

void loop() {
  Blynk.run();

  if (Serial2.available()) {
    String data = Serial2.readStringUntil('\n');
    data.trim();

    if (data.startsWith("DATA:")) {
      String payload = data.substring(5);

      int idx1 = payload.indexOf(',');
      int idx2 = payload.indexOf(',', idx1 + 1);
      int idx3 = payload.indexOf(',', idx2 + 1);
      int idx4 = payload.indexOf(',', idx3 + 1);
      int idx5 = payload.indexOf(',', idx4 + 1);

      if (idx1 > 0 && idx5 > 0) {
        gasValue = payload.substring(0, idx1).toInt();
        flameStatus = payload.substring(idx1 + 1, idx2).toInt();
        isFire = (payload.substring(idx2 + 1, idx3).toInt() == 1);
        pumpState = payload.substring(idx3 + 1, idx4).toInt();
        fanState = payload.substring(idx4 + 1, idx5).toInt();
        doorState = payload.substring(idx5 + 1).toInt();

        updateBlynk();
      }
    } else if (data.startsWith("GAS_TH:")) {
      int th = data.substring(7).toInt();
      Blynk.virtualWrite(V3, th);
    }
  }
}

void updateBlynk() {
  Blynk.virtualWrite(V0, gasValue);
  Blynk.virtualWrite(V1, (flameStatus == 0) ? 255 : 0);

  if (isFire) {
    if (flameStatus == 0) Blynk.virtualWrite(V2, "CẢNH BÁO CHÁY!");
    else Blynk.virtualWrite(V2, "RÒ RỈ GAS!");
  } else {
    Blynk.virtualWrite(V2, "BÌNH THƯỜNG");
  }

  // Đồng bộ feedback với app thực tế (chỉ ghi đè khi ở Auto)
  if (isAutoMode) {
    Blynk.virtualWrite(V4, pumpState);
    Blynk.virtualWrite(V6, fanState);
    Blynk.virtualWrite(V7, doorState);
  }

  if (isFire) {
    static unsigned long lastNotify = 0;
    if (millis() - lastNotify > 30000) {
      Blynk.logEvent("fire_alert", "Cảnh báo! Phát hiện rò rỉ hoặc cháy!");
      lastNotify = millis();
    }
  }
}

// ==========================================
// ĐIỀU KHIỂN TỪ BLYNK XUỐNG
// ==========================================

BLYNK_WRITE(V10) {
  if (param.asInt()) {
    isAutoMode = true;
    Serial2.println("SET_MODE:AUTO");
  } else {
    isAutoMode = false;
    Serial2.println("SET_MODE:MANUAL");
  }
}

BLYNK_WRITE(V3) {
  int val = param.asInt();
  Serial2.print("SET_GAS:");
  Serial2.println(val);
}

BLYNK_WRITE(V4) {
  long val = param.asInt();
  isAutoMode = false;
  Blynk.virtualWrite(V10, isAutoMode);
  Serial2.println("SET_MODE:MANUAL"); // Đồng bộ xuống Arduino
  if (val) {
    Serial2.println("CMD:PUMP_ON");  
    pumpState = 1;                   
  } else {
    Serial2.println("CMD:PUMP_OFF");
    pumpState = 0;
  }
}

BLYNK_WRITE(V6) {
  long val = param.asInt();
  isAutoMode = false;
  Blynk.virtualWrite(V10, isAutoMode);
  Serial2.println("SET_MODE:MANUAL"); // Đồng bộ xuống Arduino
  if (val) {
    Serial2.println("CMD:FAN_ON");
    fanState = 1;
  } else {
    Serial2.println("CMD:FAN_OFF");
    fanState = 0;
  }
}

BLYNK_WRITE(V7) {
  long val = param.asInt();
  isAutoMode = false;
  Blynk.virtualWrite(V10, isAutoMode);
  Serial2.println("SET_MODE:MANUAL"); // Đồng bộ xuống Arduino
  if (val) {
    Serial2.println("CMD:DOOR_OPEN");
    doorState = 1;
  } else {
    Serial2.println("CMD:DOOR_CLOSE");
    doorState = 0;
  }
}
