// ==========================================
// THÔNG TIN BLYNK
// ==========================================
#define BLYNK_TEMPLATE_ID "TMPL69PK2eesb"
#define BLYNK_TEMPLATE_NAME "ESP32 CAM BIEN KHI GAS"
#define BLYNK_AUTH_TOKEN "3qNUmTkPd64TbZVmTIw4rNUa3vg9WFNb"

#define BLYNK_PRINT Serial

#include <WiFi.h>
#include <WiFiClient.h>
#include <BlynkSimpleEsp32.h>

// ==========================================
// CẤU HÌNH WIFI & PHẦN CỨNG
// ==========================================
char ssid[] = "WeChat";
char pass[] = "88888888";

#define RXD2 16
#define TXD2 17

// ==========================================
// BIẾN TOÀN CỤC GHI NHẬN TRẠNG THÁI
// ==========================================
int gasValue = 0;
int flameStatus = 1;
uint8_t currentAlarmState = 0;
int pumpState = 0;
int fanState = 0;
int doorState = 0;
bool isAutoMode = true;  // Biến cờ theo dõi chế độ hiện tại

void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, RXD2, TXD2);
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

// Đồng bộ trạng thái từ Blynk Server khi kết nối thành công
BLYNK_CONNECTED() {
  Serial.println("Blynk Connected, syncing states...");
  Blynk.syncVirtual(V10, V3); // Đồng bộ Chế độ và Ngưỡng Gas
}

void loop() {
  Blynk.run();

  // Đọc dữ liệu từ Arduino UART
  if (Serial2.available()) {
    String data = Serial2.readStringUntil('\n');
    data.trim();

    // Phân tích gói tin DATA:G,F,Fire,P,F,D
    if (data.startsWith("DATA:")) {
      String payload = data.substring(5);

      int idx1 = payload.indexOf(',');
      int idx2 = payload.indexOf(',', idx1 + 1);
      int idx3 = payload.indexOf(',', idx2 + 1);
      int idx4 = payload.indexOf(',', idx3 + 1);
      int idx5 = payload.indexOf(',', idx4 + 1);
      int idx6 = payload.indexOf(',', idx5 + 1);

      if (idx1 > 0 && idx6 > 0) {
        gasValue = payload.substring(0, idx1).toInt();
        flameStatus = payload.substring(idx1 + 1, idx2).toInt();
        currentAlarmState = payload.substring(idx2 + 1, idx3).toInt();
        pumpState = payload.substring(idx3 + 1, idx4).toInt();
        fanState = payload.substring(idx4 + 1, idx5).toInt();
        doorState = payload.substring(idx5 + 1, idx6).toInt();
        isAutoMode = (payload.substring(idx6 + 1).toInt() == 1);

        updateBlynk();  // Gọi hàm cập nhật Dashboard
      }
    } else if (data.startsWith("GAS_TH:")) {
      int th = data.substring(7).toInt();
      Blynk.virtualWrite(V3, th); // Đồng bộ thanh trượt ngưỡng Gas
    }
  }
}

void updateBlynk() {
  static unsigned long lastGasUpdate = 0;
  static int lastFlameStatus = -1;
  static uint8_t lastAlarmState = 255;
  static int lastPumpState = -1;
  static int lastFanState = -1;
  static int lastDoorState = -1;
  static int lastMode = -1;

  // 1. Cảm biến Analog (Gas) nhảy số liên tục -> Chỉ cập nhật 1 giây 1 lần để chống lag
  if (millis() - lastGasUpdate > 1000) {
    Blynk.virtualWrite(V0, gasValue);
    lastGasUpdate = millis();
  }

  // 2. Các trạng thái Boolean (Chỉ cập nhật NGAY LẬP TỨC khi có sự thay đổi)
  if (flameStatus != lastFlameStatus) {
    Blynk.virtualWrite(V1, (flameStatus == 0) ? 255 : 0);
    lastFlameStatus = flameStatus;
  }

  if (currentAlarmState != lastAlarmState) {
    if (currentAlarmState == 3) {
      Blynk.virtualWrite(V2, "CHÁY + RÒ RỈ GAS!");
    } else if (currentAlarmState == 2) {
      Blynk.virtualWrite(V2, "CẢNH BÁO CHÁY!");
    } else if (currentAlarmState == 1) {
      Blynk.virtualWrite(V2, "RÒ RỈ GAS!");
    } else {
      Blynk.virtualWrite(V2, "BÌNH THƯỜNG");
    }
    lastAlarmState = currentAlarmState;
  }

  // 3. Đồng bộ feedback thiết bị (chỉ ghi đè khi ở Auto)
  if (isAutoMode) {
    if (pumpState != lastPumpState) {
      Blynk.virtualWrite(V4, pumpState);
      lastPumpState = pumpState;
    }
    if (fanState != lastFanState) {
      Blynk.virtualWrite(V6, fanState);
      lastFanState = fanState;
    }
    if (doorState != lastDoorState) {
      Blynk.virtualWrite(V7, doorState);
      lastDoorState = doorState;
    }
  } else {
    // Nếu ở Manual, ta tự động cập nhật "last state"
    lastPumpState = pumpState;
    lastFanState = fanState;
    lastDoorState = doorState;
  }

  // 4. Đồng bộ nút nhấn Mode (V10) nếu Arduino báo thay đổi (do Reset hoặc chuyển mode)
  if (isAutoMode != lastMode) {
    Blynk.virtualWrite(V10, isAutoMode ? 1 : 0);
    lastMode = isAutoMode;
  }

  // 5. Gửi thông báo đẩy về điện thoại mỗi 30s nếu có sự cố
  if (currentAlarmState != 0) {
    static unsigned long lastNotify = 0;
    if (millis() - lastNotify > 30000) {
      if (currentAlarmState == 3) Blynk.logEvent("fire_alert", "NGUY HIỂM TỘT ĐỘ! Phát hiện CHÁY và RÒ RỈ GAS!");
      else if (currentAlarmState == 2) Blynk.logEvent("fire_alert", "Cảnh báo! Phát hiện CHÁY!");
      else Blynk.logEvent("fire_alert", "Cảnh báo! Phát hiện RÒ RỈ GAS!");
      lastNotify = millis();
    }
  }
}

// ==========================================
// ĐIỀU KHIỂN TỪ BLYNK XUỐNG ESP32 & ARDUINO
// ==========================================

// V10: Nút chuyển đổi chế độ Auto/Manual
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

// V4: Điều khiển Máy Bơm
BLYNK_WRITE(V4) {
  long val = param.asInt();
  
  // Khi người dùng bấm nút, ép hệ thống sang Manual ngay lập tức
  isAutoMode = false;
  Blynk.virtualWrite(V10, isAutoMode);
  Serial2.println("SET_MODE:MANUAL"); // Đồng bộ xuống Arduino
  
  // Xử lý lệnh
  if (val) {
    Serial2.println("CMD:PUMP_ON");  
    pumpState = 1;                   
  } else {
    Serial2.println("CMD:PUMP_OFF");
    pumpState = 0;
  }
}

// V6: Điều khiển Quạt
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

// V7: Điều khiển Cửa (Servo)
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
