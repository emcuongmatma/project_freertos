#include <Arduino_FreeRTOS.h>
#include <semphr.h>
#include <queue.h>
#include <Servo.h>
#include <NeoSWSerial.h>

// --- Định nghĩa Cảm biến (Inputs) ---
#define MQ2_PIN A0
#define FLAME_PIN 2

// --- Định nghĩa Cơ cấu chấp hành (Outputs) ---
#define SERVO_PIN 9
#define RELAY_PUMP_PIN 10
#define RELAY_FAN_PIN 11
#define BUZZER_PIN 12

// --- Định nghĩa UART với ESP32 ---
#define RX_PIN 4
#define TX_PIN 5
NeoSWSerial espSerial(RX_PIN, TX_PIN);

// --- Đối tượng Servo ---
Servo doorServo;

// --- Dữ liệu hệ thống ---
struct SensorData {
  int gas;
  int flame;
  bool isFire;
};

SensorData currentData = { 0, 1, false };

// Ngưỡng phát hiện khí Gas
#define GAS_THRESHOLD 300

// --- FreeRTOS IPC (Inter-Process Communication) ---
// 1. Mutex để bảo vệ biến currentData khi nhiều task cùng đọc/ghi (Task 1 ghi, Task 3 đọc)
SemaphoreHandle_t sensorDataMutex;

// 2. Queue để truyền thông điệp cảnh báo từ Task 1 sang Task 2 (Event-driven)
// Task 2 sẽ không cần polling liên tục nữa mà sẽ block chờ Queue
QueueHandle_t alarmQueue;

// Danh sách trạng thái Alarm
enum AlarmCmd {
  ALARM_OFF = 0,
  ALARM_ON = 1
};

// --- Khai báo nguyên mẫu hàm (Function Prototypes) ---
void TaskReadSensors(void *pvParameters);
void TaskControlActuators(void *pvParameters);
void TaskUARTComm(void *pvParameters);

void setup() {
  Serial.begin(4800);
  espSerial.begin(9600);

  while (!Serial) { ; }
  Serial.println("Initialising Fire Alarm System with FreeRTOS IPC...");

  pinMode(MQ2_PIN, INPUT);
  pinMode(FLAME_PIN, INPUT);

  pinMode(RELAY_PUMP_PIN, OUTPUT);
  pinMode(RELAY_FAN_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  digitalWrite(RELAY_PUMP_PIN, LOW);
  digitalWrite(RELAY_FAN_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  doorServo.attach(SERVO_PIN);
  doorServo.write(00);
  // --- Khởi tạo FreeRTOS IPC ---
  sensorDataMutex = xSemaphoreCreateMutex();
  alarmQueue = xQueueCreate(5, sizeof(AlarmCmd));  // Hàng đợi chứa tối đa 5 lệnh

  if (sensorDataMutex != NULL && alarmQueue != NULL) {
    // 3. Tạo các Task trong FreeRTOS
    xTaskCreate(TaskReadSensors, "ReadSensors", 128, NULL, 3, NULL);
    xTaskCreate(TaskControlActuators, "ControlOutputs", 128, NULL, 2, NULL);
    xTaskCreate(TaskUARTComm, "UART", 128, NULL, 1, NULL);
  } else {
    Serial.println("Lỗi: Không thể khởi tạo Mutex hoặc Queue!");
  }
}

void loop() {}

// ============================================
// TASK 1: ĐỌC SENSOR (Priority 3 - Đọc liên tục)
// ============================================
void TaskReadSensors(void *pvParameters) {
  (void)pvParameters;
  bool lastFireState = false;

  for (;;) {
    int gasVal = analogRead(MQ2_PIN);
    int flameStat = digitalRead(FLAME_PIN);
    bool fireDetected = (gasVal > GAS_THRESHOLD || flameStat == LOW);

    // 1. Cập nhật vùng nhớ dùng chung với Mutex
    if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      currentData.gas = gasVal;
      currentData.flame = flameStat;
      currentData.isFire = fireDetected;
      xSemaphoreGive(sensorDataMutex);
    }

    // 2. Bắn Event vào Queue chỉ khi trạng thái thay đổi (Rising/Falling Edge)
    if (fireDetected != lastFireState) {
      AlarmCmd cmd = fireDetected ? ALARM_ON : ALARM_OFF;
      // Gửi vào đầu Queue, không đợi (0 ticks báo đầy)
      xQueueSend(alarmQueue, &cmd, 0);
      lastFireState = fireDetected;
    }

    vTaskDelay(pdMS_TO_TICKS(50));  // Chu kỳ quét 50ms (Rất nhanh)
  }
}

// ============================================
// TASK 2: ĐIỀU KHIỂN THIẾT BỊ (Priority 2 - Event Driven)
// ============================================
void TaskControlActuators(void *pvParameters) {
  (void)pvParameters;
  AlarmCmd receivedCmd;

  for (;;) {
    // Task này sẽ ở trạng thái BLOCKED hằng số (không tốn CPU) cho đến khi có dữ liệu trong Queue
    // Nếu có cháy (Task 1 bắn sự kiện), hàm xQueueReceive sẽ lập tức trả về pdTRUE.
    if (xQueueReceive(alarmQueue, &receivedCmd, portMAX_DELAY) == pdTRUE) {

      if (receivedCmd == ALARM_ON) {
        digitalWrite(RELAY_PUMP_PIN, HIGH);
        digitalWrite(RELAY_FAN_PIN, HIGH);
        digitalWrite(BUZZER_PIN, HIGH);
        doorServo.write(90);
        Serial.println(">> EVENT ALARM_ON TRIGGERED!");
      } else {
        digitalWrite(RELAY_PUMP_PIN, LOW);
        digitalWrite(RELAY_FAN_PIN, LOW);
        digitalWrite(BUZZER_PIN, LOW);
        doorServo.write(0);
        Serial.println(">> EVENT ALARM_OFF TRIGGERED!");
      }
    }
  }
}

// ============================================
// TASK 3: TRUYỀN NHẬN ESP32 (Priority 1)
// ============================================
void TaskUARTComm(void *pvParameters) {
  (void)pvParameters;
  SensorData localData;

  for (;;) {
    // 1. Đọc vùng nhớ an toàn bằng Mutex
    if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      localData = currentData;
      xSemaphoreGive(sensorDataMutex);
    }

    Serial.print("[LOG] Gas: ");
    Serial.print(localData.gas);
    Serial.print(" | Flame: ");
    Serial.print(localData.flame == LOW ? "DETECTED(0)" : "SAFE(1)");
    Serial.print(" | Alarm: ");
    Serial.println(localData.isFire ? "ON" : "OFF");

    espSerial.print("DATA:");
    espSerial.print(localData.gas);
    espSerial.print(",");
    espSerial.print(localData.flame);
    espSerial.print(",");
    espSerial.print(localData.isFire ? 1 : 0);
    espSerial.println();

   

    if (espSerial.available() > 0) {
      String cmd = espSerial.readStringUntil('\n');
      cmd.trim();
      // Code mở rộng: Nếu ESP32 ra lệnh bật bơm, mình có thể inject Event vào alarmQueue ở đây
      // xQueueSend(alarmQueue, &customCmd, 0);
    }

    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
