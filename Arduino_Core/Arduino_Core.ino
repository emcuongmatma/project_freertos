#include <Arduino_FreeRTOS.h>
#include <semphr.h>
#include <queue.h>
#include <Servo.h>
#include <SoftwareSerial.h>

// --- Định nghĩa Cảm biến (Inputs) ---
#define MQ2_PIN A0
#define FLAME1_PIN 2
#define FLAME2_PIN 3
#define FLAME3_PIN 4

// --- Định nghĩa Đèn LED Báo Lối Ra ---
#define LED_EXIT1_PIN 5
#define LED_EXIT2_PIN 6
#define LED_EXIT3_PIN 7

// --- Định nghĩa Cơ cấu chấp hành (Outputs) ---
#define SERVO_PIN 9
#define RELAY_PUMP_PIN 10
#define RELAY_FAN_PIN 11
#define BUZZER_PIN 12

// --- Đối tượng Servo ---
Servo doorServo;

// --- Dữ liệu hệ thống ---
struct SensorData {
  int gas;
  int flame[3];
  uint8_t alarmState; // 0: Bình thường, 1: Gas, 2: Lửa, 3: Cả hai
};

// Khởi tạo giá trị mặc định cho cảm biến
SensorData currentData = { 0, {1, 1, 1}, 0 };

// Ngưỡng phát hiện khí Gas (Có thể thay đổi từ Blynk)
int gasThreshold = 300;
bool isAutoMode = true;  // Trạng thái hệ thống (từ ESP32)

// --- FreeRTOS IPC (Inter-Process Communication) ---
// 1. Mutex để bảo vệ biến currentData khi nhiều task cùng đọc/ghi (Task 1 ghi, Task 3 đọc)
SemaphoreHandle_t sensorDataMutex;

// 2. Queue để truyền thông điệp cảnh báo từ Task 1/3 sang Task 2 (Event-driven)
QueueHandle_t controlQueue;

// Danh sách trạng thái Lệnh điều khiển
enum SystemCmd {
  ALARM_OFF = 0,
  PUMP_ON = 1,
  PUMP_OFF = 2,
  FAN_ON = 3,
  FAN_OFF = 4,
  DOOR_OPEN = 5,
  DOOR_CLOSE = 6,
  ALARM_GAS = 7,  // Chỉ có khí gas
  ALARM_FIRE = 8, // Chỉ có lửa
  ALARM_BOTH = 9  // Có cả lửa và gas
};

// --- Khai báo nguyên mẫu hàm (Function Prototypes) ---
void TaskReadSensors(void *pvParameters);
void TaskControlActuators(void *pvParameters);
void TaskUARTComm(void *pvParameters);

void setup() {
  Serial.begin(115200);

  while (!Serial) { ; }
  Serial.println(F("Init Fire Alarm Sys..."));

  // Khởi tạo chân I/O
  pinMode(MQ2_PIN, INPUT);
  pinMode(FLAME1_PIN, INPUT);
  pinMode(FLAME2_PIN, INPUT);
  pinMode(FLAME3_PIN, INPUT);
  pinMode(LED_EXIT1_PIN, OUTPUT);
  pinMode(LED_EXIT2_PIN, OUTPUT);
  pinMode(LED_EXIT3_PIN, OUTPUT);
  pinMode(RELAY_PUMP_PIN, OUTPUT);
  pinMode(RELAY_FAN_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  // Khởi tạo trạng thái tắt an toàn ban đầu
  digitalWrite(RELAY_PUMP_PIN, LOW);
  digitalWrite(RELAY_FAN_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_EXIT1_PIN, LOW);
  digitalWrite(LED_EXIT2_PIN, LOW);
  digitalWrite(LED_EXIT3_PIN, LOW);

  doorServo.attach(SERVO_PIN);
  doorServo.write(90);

  sensorDataMutex = xSemaphoreCreateMutex();
  controlQueue = xQueueCreate(10, sizeof(SystemCmd));

  if (sensorDataMutex != NULL && controlQueue != NULL) {
  
    BaseType_t t1 = xTaskCreate(TaskReadSensors, "Sens", 100, NULL, 3, NULL);
    BaseType_t t2 = xTaskCreate(TaskControlActuators, "Ctrl", 100, NULL, 2, NULL);
    BaseType_t t3 = xTaskCreate(TaskUARTComm, "UART", 150, NULL, 1, NULL);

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
  uint8_t lastAlarmState = 0; // 0: Bình thường, 1: Gas, 2: Lửa, 3: Cả hai

  for (;;) {
    int gasVal = analogRead(MQ2_PIN);
    int f1 = digitalRead(FLAME1_PIN);
    int f2 = digitalRead(FLAME2_PIN);
    int f3 = digitalRead(FLAME3_PIN);
    
    int localThreshold = gasThreshold;
    
    bool gasDetected = (gasVal > localThreshold);
    // Có cháy báo động nếu bất kỳ phòng nào phát hiện
    bool fireDetected = (f1 == LOW || f2 == LOW || f3 == LOW);

    // Xác định trạng thái khẩn cấp hiện tại
    uint8_t currentAlarmState = 0;
    if (gasDetected && fireDetected) {
      currentAlarmState = 3;
    } else if (fireDetected) {
      currentAlarmState = 2;
    } else if (gasDetected) {
      currentAlarmState = 1;
    }

    bool isAnyAlarm = (currentAlarmState != 0);

    // 1. Cập nhật vùng nhớ dùng chung với Mutex (bảo vệ cả SensorData và Config)
    if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      currentData.gas = gasVal;
      currentData.flame[0] = f1;
      currentData.flame[1] = f2;
      currentData.flame[2] = f3;
      currentData.alarmState = currentAlarmState;
      
      // Đọc an toàn biến cấu hình
      bool autoModeLocal = isAutoMode;
      xSemaphoreGive(sensorDataMutex);

      // 2. Kích hoạt lệnh tự động chỉ khi trạng thái thay đổi
      if (autoModeLocal && currentAlarmState != lastAlarmState) {
        SystemCmd cmd;
        if (currentAlarmState == 3) cmd = ALARM_BOTH;
        else if (currentAlarmState == 2) cmd = ALARM_FIRE;
        else if (currentAlarmState == 1) cmd = ALARM_GAS;
        else cmd = ALARM_OFF;

        if (xQueueSend(controlQueue, &cmd, pdMS_TO_TICKS(10)) != pdPASS) {
           Serial.println(F("Err: Queue Full"));
        }
        lastAlarmState = currentAlarmState;
      } else if (!autoModeLocal && currentAlarmState != lastAlarmState) {
        lastAlarmState = currentAlarmState; // Cập nhật để theo dõi nhưng không gửi lệnh
      }
    }

    vTaskDelay(pdMS_TO_TICKS(100));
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

      // Đọc trạng thái từng phòng để bật/tắt đèn an toàn
      int f1 = 1, f2 = 1, f3 = 1;
      if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        f1 = currentData.flame[0];
        f2 = currentData.flame[1];
        f3 = currentData.flame[2];
        xSemaphoreGive(sensorDataMutex);
      }

      switch (receivedCmd) {
        case ALARM_GAS:
          digitalWrite(RELAY_PUMP_PIN, LOW); // Không bật máy bơm
          digitalWrite(RELAY_FAN_PIN, HIGH); // Bật quạt để tản khí gas
          digitalWrite(BUZZER_PIN, HIGH);    // Cảnh báo còi
          digitalWrite(LED_EXIT1_PIN, HIGH); // Gas lan tỏa -> Bật mọi đèn LED chỉ lối ra
          digitalWrite(LED_EXIT2_PIN, HIGH);
          digitalWrite(LED_EXIT3_PIN, HIGH);
          doorServo.write(0);                // Mở cửa thoát điểm
          Serial.println(F(">> SYSTEM: ALARM GAS! FAN=ON, DOOR=OPEN"));
          break;
        case ALARM_FIRE:
          digitalWrite(RELAY_PUMP_PIN, HIGH); // Bật bơm dập lửa
          digitalWrite(RELAY_FAN_PIN, LOW);   // Không bật quạt tránh cung cấp oxy cho ngọn lửa
          digitalWrite(BUZZER_PIN, HIGH);     // Cảnh báo còi
          // Tính toán lối thoát an toàn: TẮT đèn ở nơi cháy, BẬT đèn ở nơi không cháy
          digitalWrite(LED_EXIT1_PIN, f1 == LOW ? LOW : HIGH);
          digitalWrite(LED_EXIT2_PIN, f2 == LOW ? LOW : HIGH);
          digitalWrite(LED_EXIT3_PIN, f3 == LOW ? LOW : HIGH);
          doorServo.write(0);                 // Mở cửa
          Serial.println(F(">> SYSTEM: ALARM FIRE! PUMP=ON, DOOR=OPEN, SAFE-ROUTE ACTIVE"));
          break;
        case ALARM_BOTH:
          digitalWrite(RELAY_PUMP_PIN, HIGH);
          digitalWrite(RELAY_FAN_PIN, LOW);
          digitalWrite(BUZZER_PIN, HIGH);
          // Tính toán lối thoát an toàn
          digitalWrite(LED_EXIT1_PIN, f1 == LOW ? LOW : HIGH);
          digitalWrite(LED_EXIT2_PIN, f2 == LOW ? LOW : HIGH);
          digitalWrite(LED_EXIT3_PIN, f3 == LOW ? LOW : HIGH);
          doorServo.write(0);
          Serial.println(F(">> SYSTEM: EXTREME ALARM! PUMP=ON, FAN=OFF, DOOR=OPEN, SAFE-ROUTE ACTIVE"));
          break;
        case ALARM_OFF:
          digitalWrite(RELAY_PUMP_PIN, LOW);
          digitalWrite(RELAY_FAN_PIN, LOW);
          digitalWrite(BUZZER_PIN, LOW);
          digitalWrite(LED_EXIT1_PIN, LOW); // Tắt đèn khi an toàn
          digitalWrite(LED_EXIT2_PIN, LOW);
          digitalWrite(LED_EXIT3_PIN, LOW);
          doorServo.write(90);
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
          doorServo.write(0);
          Serial.println(F(">> DOOR OPEN"));
          break;
        case DOOR_CLOSE:
          doorServo.write(90);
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
  bool localMode;
  bool firstSync = true;

  for (;;) {
    // 1. Lấy dữ liệu cảm biến & config an toàn qua Mutex
    if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      localData = currentData;
      localMode = isAutoMode;
      xSemaphoreGive(sensorDataMutex);
    }

    // 2. Gửi đồng bộ ban đầu khi mới khởi động
    if (firstSync) {
      if (xSemaphoreTake(sensorDataMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        int th = gasThreshold;
        xSemaphoreGive(sensorDataMutex);
        Serial.print(F("GAS_TH:"));
        Serial.println(th);
        firstSync = false;
      }
    }
    
    // 3. Đọc lệnh từ ESP32
    if (Serial.available() > 0) {
      char buf[25]; // Tăng một chút phòng trường hợp nhận thiếu
      int len = Serial.readBytesUntil('\n', buf, sizeof(buf) - 1);
      
      // Loại bỏ ký tự '\r' dư thừa từ println của ESP32
      if (len > 0 && buf[len - 1] == '\r') {
        len--; 
      }
      buf[len] = '\0';
      
      // Xử lý các tập lệnh (Parser)
      if (strncmp(buf, "SET_GAS:", 8) == 0) {
        int newThreshold = atoi(&buf[8]);
        if (newThreshold >= 0 && newThreshold <= 1023) {
          xSemaphoreTake(sensorDataMutex, portMAX_DELAY);
          gasThreshold = newThreshold;
          xSemaphoreGive(sensorDataMutex);
          Serial.print(F("GAS_TH:")); Serial.println(gasThreshold);
        }
      } else if (strncmp(buf, "SET_MODE:", 9) == 0) {
        bool newMode = (strcmp(&buf[9], "AUTO") == 0);
        xSemaphoreTake(sensorDataMutex, portMAX_DELAY);
        isAutoMode = newMode;
        xSemaphoreGive(sensorDataMutex);
        Serial.print(F("Mode: ")); Serial.println(isAutoMode ? F("AUTO") : F("MAN"));
      } else if (strncmp(buf, "CMD:", 4) == 0) {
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
        
        // Đẩy lệnh nhận được vào Hàng đợi Queue để Task 2 thực thi (đợi 10ms nếu đầy)
        if (valid) xQueueSend(controlQueue, &sCmd, pdMS_TO_TICKS(10));
      }
    }

    // 4. Lấy trạng thái chân thực tế thời gian thực
    int pStat = digitalRead(RELAY_PUMP_PIN);
    int fStat = digitalRead(RELAY_FAN_PIN);
    int dStat = (doorServo.read() < 45) ? 1 : 0;

    // 5. Đóng gói và gửi DATA lên ESP32
    // Định dạng: DATA:Gas,Flame,IsFire,Pump,Fan,Door,Mode
    Serial.print(F("DATA:"));
    Serial.print(localData.gas);
    Serial.print(',');
    
    // Gộp trạng thái 3 cảm biến thành 1 để giữ tương thích với App ESP32 (Chỉ cần 1 cái = LOW là báo cháy)
    int mergedFlame = (localData.flame[0] == LOW || localData.flame[1] == LOW || localData.flame[2] == LOW) ? 0 : 1;
    Serial.print(mergedFlame);
    
    Serial.print(',');
    Serial.print(localData.alarmState);
    Serial.print(',');
    Serial.print(pStat);
    Serial.print(',');
    Serial.print(fStat);
    Serial.print(',');
    Serial.print(dStat);
    Serial.print(',');
    Serial.println(localMode ? 1 : 0);

    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
