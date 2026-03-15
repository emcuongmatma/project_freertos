#define BLYNK_TEMPLATE_ID "TMPL69PK2eesb"
#define BLYNK_TEMPLATE_NAME "ESP32 CAM BIEN KHI GAS"
#define BLYNK_AUTH_TOKEN "3qNUmTkPd64TbZVmTIw4rNUa3vg9WFNb"

#define BLYNK_PRINT Serial

#include <WiFi.h>
#include <WiFiClient.h>
#include <BlynkSimpleEsp32.h>

// --- Thay đổi thông tin WiFi của bạn ---
char ssid[] = "WeChat";
char pass[] = "88888888";

// --- Cấu hình Serial2 giao tiếp với Arduino ---
#define RXD2 16
#define TXD2 17

// --- Các biến lưu trạng thái ---
int gasValue = 0;
int flameStatus = 1; // 1 = Bình thường, 0 = Có lửa
bool isFire = false;

// Chu kì cập nhật
unsigned long previousMillis = 0;
const long interval = 1000;

void setup() {
  // Debug console
  Serial.begin(115200);

  // Serial2 kết nối với Arduino (Baudrate 115200)
  Serial2.begin(9600, SERIAL_8N1, RXD2, TXD2);
  
  Serial.println("Starting ESP32 Gateway...");

  // 1. Kết nối WiFi
  Serial.print("Connecting to WiFi: ");
  Serial.println(ssid);
  
  WiFi.begin(ssid, pass);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.println("WiFi connected successfully!");
  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());

  // 2. Kết nối Blynk
  Serial.println("Connecting to Blynk Server...");
  Serial.println(BLYNK_AUTH_TOKEN);
  Blynk.config(BLYNK_AUTH_TOKEN);
  
  if (Blynk.connect()) {
    Serial.println("Blynk connected successfully!");
  } else {
    Serial.println("Blynk connection timeout. It will keep trying...");
  }
}

void loop() {
  Blynk.run();
  
  // Xử lý gửi/nhận UART không blocking
  handleUART();
}

void handleUART() {
  if (Serial2.available()) {
    // Đọc chuỗi UART từ Arduino, kết thúc bằng ký tự '\n'
    String data = Serial2.readStringUntil('\n');
    data.trim(); // Xóa khoảng trắng và ký tự xuống dòng dư thừa

    // Serial.print("Received from Arduino: ");
    // Serial.println(data);

    // Xử lý chuỗi "DATA:Gas,Flame,IsFire"
    if (data.startsWith("DATA:")) {
      String payload = data.substring(5); // Lấy phần sau "DATA:"
      
      int firstComma = payload.indexOf(',');
      int secondComma = payload.indexOf(',', firstComma + 1);

      if (firstComma > 0 && secondComma > 0) {
        String gasStr = payload.substring(0, firstComma);
        String flameStr = payload.substring(firstComma + 1, secondComma);
        String isFireStr = payload.substring(secondComma + 1);

        gasValue = gasStr.toInt();
        flameStatus = flameStr.toInt();
        isFire = (isFireStr.toInt() == 1);
        Serial.print("Gas: ");
        Serial.print(gasValue);
        Serial.print(" | Flame: ");
        Serial.print(flameStatus == LOW ? "DETECTED(0)" : "SAFE(1)");
        Serial.print(" | Alarm: ");
        Serial.println(isFire ? "ON" : "OFF");
        // Cập nhật lên Blynk
        updateBlynk();
      }
    }
  }
}

void updateBlynk() {
  // Gửi dữ liệu lên các Virtual Pin của Dashboard Blynk
  // V1: Gas Sensor Value
  Blynk.virtualWrite(V1, gasValue);
  
  // V2: Flame Sensor Status (1 = Bình thường, 0 = Lửa)
  // Trên Blynk App bạn có thể map giá trị hoặc đổi nhãn hiển thị tương ứng
  Blynk.virtualWrite(V2, flameStatus);

  // V3: Fire Alarm Status (Trạng thái có cháy hay không) - Dùng widget LED hoặc Label
  if (isFire) {
    Blynk.virtualWrite(V3, "ALARM! FIRE!");
  } else {
    Blynk.virtualWrite(V3, "SAFE");
  }
}

// Bắt sự kiện BLYNK bật tắt từ xa (Ví dụ V4 là công tắc Máy Bơm thủ công)
BLYNK_WRITE(V4) {
  int pinValue = param.asInt();
  if (pinValue == 1) {
    // Bật bơm
    Serial2.println("CMD:PUMP_ON");
    Serial.println("Send CMD: PUMP_ON to Arduino");
  } else {
    // Tắt bơm
    Serial2.println("CMD:PUMP_OFF");
    Serial.println("Send CMD: PUMP_OFF to Arduino");
  }
}
