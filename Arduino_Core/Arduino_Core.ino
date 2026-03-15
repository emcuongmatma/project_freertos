#include <Arduino_FreeRTOS.h>
#include <semphr.h>
#include <queue.h>
#include <Servo.h>
#include <SoftwareSerial.h>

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
SoftwareSerial espSerial(RX_PIN, TX_PIN);

// --- Đối tượng Servo ---
Servo doorServo;

// --- Dữ liệu hệ thống ---
struct SensorData {
  int gas;
  int flame;
  bool isFire;
};

SensorData currentData = { 0, 1, false };

// Ngưỡng phát hiện khí Gas (Có thể thay đổi từ Blynk)
int gasThreshold = 300;
bool isAutoMode = true;  // Trạng thái nút gạt Auto trên App
unsigned long manualOverrideMillis = 0; // Thời điểm cuối cùng có tác động tay
const unsigned long OVERRIDE_DURATION = 300000; // 5 phút (ms)

// --- FreeRTOS IPC (Inter-Process Communication) ---
// 1. Mutex để bảo vệ biến currentData khi nhiều task cùng đọc/ghi (Task 1 ghi, Task 3 đọc)
SemaphoreHandle_t sensorDataMutex;

// 2. Queue để truyền thông điệp cảnh báo từ Task 1/3 sang Task 2 (Event-driven)
QueueHandle_t controlQueue;

// Danh sách trạng thái Lệnh điều khiển
enum SystemCmd {
  ALARM_OFF = 0,
  ALARM_ON = 1,
  PUMP_ON = 2,
  PUMP_OFF = 3,
  FAN_ON = 4,
  FAN_OFF = 5,
  DOOR_OPEN = 6,
  DOOR_CLOSE = 7
};

// --- Khai báo nguyên mẫu hàm (Function Prototypes) ---
void TaskReadSensors(void *pvParameters);
void TaskControlActuators(void *pvParameters);
void TaskUARTComm(void *pvParameters);

void setup() {
  Serial.begin(9600);
  espSerial.begin(38400);  // 38400 là tốc độ ổn định nhất cho SoftwareSerial

  while (!Serial) { ; }
  Serial.println(F("Init Fire Alarm Sys..."));

  pinMode(MQ2_PIN, INPUT);
  pinMode(FLAME_PIN, INPUT);
  pinMode(RELAY_PUMP_PIN, OUTPUT);
  pinMode(RELAY_FAN_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  digitalWrite(RELAY_PUMP_PIN, LOW);
  digitalWrite(RELAY_FAN_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  doorServo.attach(SERVO_PIN);
  doorServo.write(0);

  sensorDataMutex = xSemaphoreCreateMutex();
  controlQueue = xQueueCreate(5, sizeof(SystemCmd)); // Giảm xuống 5 để tiết kiệm RAM

  if (sensorDataMutex != NULL && controlQueue != NULL) {
    // Tăng nhẹ stack để đảm bảo ổn định (Số word - 2 byte/word)
    BaseType_t t1 = xTaskCreate(TaskReadSensors, "Sens", 85, NULL, 3, NULL);
    BaseType_t t2 = xTaskCreate(TaskControlActuators, "Ctrl", 85, NULL, 2, NULL);
    BaseType_t t3 = xTaskCreate(TaskUARTComm, "UART", 120, NULL, 1, NULL);

    if (t1 != pdPASS || t2 != pdPASS || t3 != pdPASS) {
      Serial.println(F("Err: RAM Low!"));
    } else {
      Serial.println(F("System Ready!"));
    }
  } else {
    Serial.println(F("Err: IPC Init Fail!"));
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
    bool fireDetected = (gasVal > gasThreshold || flameStat == LOW);

    // 1. Cập nhật vùng nhớ dùng chung với Mutex
    if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      currentData.gas = gasVal;
      currentData.flame = flameStat;
      currentData.isFire = fireDetected;
      xSemaphoreGive(sensorDataMutex);
    }

    // 2. Bắn Event vào Queue chỉ khi trạng thái thay đổi VÀ đang ở chế độ AUTO (không bị ghi đè)
    if (fireDetected != lastFireState) {
      bool isTimedOut = (manualOverrideMillis == 0) ? true : (millis() - manualOverrideMillis > OVERRIDE_DURATION);
      
      if (isAutoMode && isTimedOut) {
        SystemCmd cmd = fireDetected ? ALARM_ON : ALARM_OFF;
        if (xQueueSend(controlQueue, &cmd, 0) != pdPASS) {
           Serial.println(F("Err: Queue Full"));
        }
      } else if (!isTimedOut) {
        Serial.println(F("Override: Waiting 5m..."));
      }
      lastFireState = fireDetected;
    }

    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

// ============================================
// TASK 2: ĐIỀU KHIỂN THIẾT BỊ (Priority 2 - Event Driven)
// ============================================
void TaskControlActuators(void *pvParameters) {
  (void)pvParameters;
  SystemCmd receivedCmd;

  for (;;) {
    if (xQueueReceive(controlQueue, &receivedCmd, portMAX_DELAY) == pdTRUE) {
      switch (receivedCmd) {
        case ALARM_ON:
          digitalWrite(RELAY_PUMP_PIN, HIGH);
          digitalWrite(RELAY_FAN_PIN, HIGH);
          digitalWrite(BUZZER_PIN, HIGH);
          doorServo.write(90);
          Serial.println(">> SYSTEM: ALARM ON!");
          break;
        case ALARM_OFF:
          digitalWrite(RELAY_PUMP_PIN, LOW);
          digitalWrite(RELAY_FAN_PIN, LOW);
          digitalWrite(BUZZER_PIN, LOW);
          doorServo.write(0);
          Serial.println(F(">> ALARM OFF"));
          break;
        case PUMP_ON:
          digitalWrite(RELAY_PUMP_PIN, HIGH);
          Serial.println(F(">> PUMP ON"));
          break;
        case PUMP_OFF:
          digitalWrite(RELAY_PUMP_PIN, LOW);
          Serial.println(F(">> PUMP OFF"));
          break;
        case FAN_ON:
          digitalWrite(RELAY_FAN_PIN, HIGH);
          Serial.println(F(">> FAN ON"));
          break;
        case FAN_OFF:
          digitalWrite(RELAY_FAN_PIN, LOW);
          Serial.println(F(">> FAN OFF"));
          break;
        case DOOR_OPEN:
          doorServo.write(90);
          Serial.println(F(">> DOOR OPEN"));
          break;
        case DOOR_CLOSE:
          doorServo.write(0);
          Serial.println(F(">> DOOR CLOSE"));
          break;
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
  bool firstSync = true;

  for (;;) {
    if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      localData = currentData;
      xSemaphoreGive(sensorDataMutex);
    }

    // Gửi đồng bộ ban đầu khi mới khởi động
    if (firstSync) {
      espSerial.print(F("GAS_TH:"));
      espSerial.println(gasThreshold);
      firstSync = false;
    }
    //đọc lệnh từ esp32
    if (espSerial.available() > 0) {
      char buf[25]; // Tăng một chút phòng trường hợp nhận thiếu
      int len = espSerial.readBytesUntil('\n', buf, sizeof(buf) - 1);
      if (len > 0 && buf[len - 1] == '\r') {
        len--; // Loại bỏ ký tự \r do dãy \r\n từ println của ESP32 tạo ra
      }
      buf[len] = '\0';
      
      // Xử lý lệnh thủ công không dùng String object nếu có thể, 
      // nhưng ở đây ta dùng if đơn giản
      if (strncmp(buf, "SET_GAS:", 8) == 0) {
        gasThreshold = atoi(&buf[8]);
        Serial.print(F("New TH: ")); Serial.println(gasThreshold);
        espSerial.print(F("GAS_TH:")); espSerial.println(gasThreshold);
      } else if (strncmp(buf, "SET_MODE:", 9) == 0) {
        isAutoMode = (strcmp(&buf[9], "AUTO") == 0);
        // Khi chuyển sang MANUAL cũng reset timer để chắc chắn
        if (!isAutoMode) manualOverrideMillis = millis(); 
        else manualOverrideMillis = 0;
        Serial.print(F("Mode: ")); Serial.println(isAutoMode ? F("AUTO") : F("MAN"));
      } else if (strncmp(buf, "CMD:", 4) == 0) {
        manualOverrideMillis = millis(); // Reset timer ghi đè khi có lệnh tay
        char* cmd = &buf[4];
        SystemCmd sCmd;
        bool valid = true;
        if (strcmp(cmd, "PUMP_ON") == 0) sCmd = PUMP_ON;
        else if (strcmp(cmd, "PUMP_OFF") == 0) sCmd = PUMP_OFF;
        else if (strcmp(cmd, "FAN_ON") == 0) sCmd = FAN_ON;
        else if (strcmp(cmd, "FAN_OFF") == 0) sCmd = FAN_OFF;
        else if (strcmp(cmd, "DOOR_OPEN") == 0) sCmd = DOOR_OPEN;
        else if (strcmp(cmd, "DOOR_CLOSE") == 0) sCmd = DOOR_CLOSE;
        else valid = false;
        if (valid) xQueueSend(controlQueue, &sCmd, 0);
      }
    }

    // Đọc trạng thái chân để gửi lên Blynk
    int pStat = digitalRead(RELAY_PUMP_PIN);
    int fStat = digitalRead(RELAY_FAN_PIN);
    int dStat = (doorServo.read() > 45) ? 1 : 0;

    // Gửi DATA mở rộng: Gas,Flame,IsFire,Pump,Fan,Door
    Serial.println(F("Send Task Run..."));
    espSerial.print(F("DATA:"));
    espSerial.print(localData.gas);
    espSerial.print(',');
    espSerial.print(localData.flame);
    espSerial.print(',');
    espSerial.print(localData.isFire ? 1 : 0);
    espSerial.print(',');
    espSerial.print(pStat);
    espSerial.print(',');
    espSerial.print(fStat);
    espSerial.print(',');
    espSerial.println(dStat);

    vTaskDelay(pdMS_TO_TICKS(500));
  }
}
