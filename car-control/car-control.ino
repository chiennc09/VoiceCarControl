#define CUSTOM_SETTINGS
#define INCLUDE_TERMINAL_MODULE
#define INCLUDE_GAMEPAD_MODULE
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

// Định nghĩa UUID cho dịch vụ và đặc tính BLE
#define SERVICE_UUID        "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define TERMINAL_CHAR_UUID  "beb5483e-36e1-4688-b7f5-ea07361b26a8"
#define GAMEPAD_CHAR_UUID   "beb5483e-36e1-4688-b7f5-ea07361b26a9"

// Định nghĩa chân GPIO cho ESP32-CAM
struct MOTOR_PINS {
  int pinEn;  
  int pinIN1;
  int pinIN2;    
};

std::vector<MOTOR_PINS> motorPins = {
  {12, 13, 15},  // RIGHT_MOTOR Pins (EnA, IN1, IN2)
  {12, 14, 2},   // LEFT_MOTOR Pins (EnB, IN3, IN4)
};

#define RIGHT_MOTOR 0
#define LEFT_MOTOR 1
#define FORWARD 1
#define BACKWARD -1
#define STOP 0
#define MAX_MOTOR_SPEED 255
#define LIGHT_PIN 4  // Chân GPIO 4 cho đèn LED tích hợp trên ESP32-CAM
#define LEFT_TURN_SIGNAL_PIN 1
#define RIGHT_TURN_SIGNAL_PIN 3
#define BUZZER_PIN 16  // Chân GPIO 16 cho còi

const int PWMFreq = 1000; /* 1 KHz */
const int PWMResolution = 8;
const int rightMotorPWMSpeedChannel = 4;
const int leftMotorPWMSpeedChannel = 5;

// Biến toàn cục
volatile int motorSpeed = 250;  // Tốc độ chung cho cả voice và gamepad
volatile int carDirection = 0;  // Hướng xe: 1 (tiến), -1 (lùi), 0 (dừng)
volatile int controlSource = 0;  // 0: Không điều khiển, 1: Voice, 2: GamePad
volatile bool lightOn = false;  // Trạng thái đèn
volatile bool buzzerOn = false; // Trạng thái còi
volatile int rightMotorSpeed = 0;
volatile int leftMotorSpeed = 0;
volatile int requestedRightSpeed = 0;  // Tốc độ yêu cầu cho động cơ phải
volatile int requestedLeftSpeed = 0;   // Tốc độ yêu cầu cho động cơ trái
volatile int requestedNewSpeed = 0;    // Tốc độ mới yêu cầu
volatile bool motorCommandPending = false;  // Cờ báo có lệnh động cơ mới
volatile bool speedCommandPending = false;  // Cờ báo có lệnh tốc độ mới
volatile bool leftTurnSignalOn = false;
volatile bool rightTurnSignalOn = false;
SemaphoreHandle_t speedSemaphore;
SemaphoreHandle_t lightSemaphore; 
SemaphoreHandle_t buzzerSemaphore; 

// Biến toàn cục cho BLE
BLEServer* pServer = NULL;
BLECharacteristic* pTerminalCharacteristic = NULL;
BLECharacteristic* pGamepadCharacteristic = NULL;
volatile bool deviceConnected = false;
String terminalData = "";
volatile unsigned long lastTerminalCommandTime = 0;
String gamepadData = "";  // Lưu trữ dữ liệu từ đặc tính GamePad
volatile unsigned long lastGamepadCommandTime = 0;

// Lớp callback cho kết nối BLE
class MyServerCallbacks: public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) {
    deviceConnected = true;
  }

  void onDisconnect(BLEServer* pServer) {
    deviceConnected = false;
    BLEDevice::startAdvertising();
  }
};

// Lớp callback cho đặc tính Terminal
class TerminalCallbacks: public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* pCharacteristic) {
    std::string value = pCharacteristic->getValue();
    if (value.length() > 0) {
      terminalData = String(value.c_str());
      lastTerminalCommandTime = millis();
    }
  }
};

// Lớp callback cho đặc tính GamePad
class GamePadCallbacks: public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* pCharacteristic) {
    std::string value = pCharacteristic->getValue();
    if (value.length() > 0) {
      gamepadData = String(value.c_str());
      lastGamepadCommandTime = millis();
    }
  }
};

// Hàm điều khiển động cơ
void rotateMotor(int rightSpeed, int leftSpeed) {
  rightMotorSpeed = rightSpeed;
  leftMotorSpeed = leftSpeed;

  if (rightSpeed < 0) {
    digitalWrite(motorPins[RIGHT_MOTOR].pinIN1, LOW);
    digitalWrite(motorPins[RIGHT_MOTOR].pinIN2, HIGH);    
  } else if (rightSpeed > 0) {
    digitalWrite(motorPins[RIGHT_MOTOR].pinIN1, HIGH);
    digitalWrite(motorPins[RIGHT_MOTOR].pinIN2, LOW);      
  } else {
    digitalWrite(motorPins[RIGHT_MOTOR].pinIN1, LOW);
    digitalWrite(motorPins[RIGHT_MOTOR].pinIN2, LOW);      
  }
  
  if (leftSpeed < 0) {
    digitalWrite(motorPins[LEFT_MOTOR].pinIN1, LOW);
    digitalWrite(motorPins[LEFT_MOTOR].pinIN2, HIGH);    
  } else if (leftSpeed > 0) {
    digitalWrite(motorPins[LEFT_MOTOR].pinIN1, HIGH);
    digitalWrite(motorPins[LEFT_MOTOR].pinIN2, LOW);      
  } else {
    digitalWrite(motorPins[LEFT_MOTOR].pinIN1, LOW);
    digitalWrite(motorPins[LEFT_MOTOR].pinIN2, LOW);      
  }
  
  ledcWrite(rightMotorPWMSpeedChannel, abs(rightSpeed));
  ledcWrite(leftMotorPWMSpeedChannel, abs(leftSpeed));  
}

// Hàm xử lý dữ liệu GamePad
void controlWithGamePad(void *pvParameters) {
  while (1) {
    // Xử lý dữ liệu gamepad nếu có
    if (gamepadData != "") {
      controlSource = 2;
      String data = gamepadData;
      gamepadData = "";  // Xóa dữ liệu sau khi xử lý

      int rightSpeed = 0;
      int leftSpeed = 0;
      leftTurnSignalOn = false;
      rightTurnSignalOn = false;

      if (data == "F") {
        rightSpeed = -motorSpeed;
        leftSpeed = -motorSpeed;
        carDirection = 1;
      } else if (data == "B") {
        rightSpeed = motorSpeed;
        leftSpeed = motorSpeed;
        carDirection = -1;
      } else if (data == "R") {
        rightSpeed = motorSpeed;
        leftSpeed = -motorSpeed;
        rightTurnSignalOn = true;
      } else if (data == "L") {
        rightSpeed = -motorSpeed;
        leftSpeed = motorSpeed;
        leftTurnSignalOn = true;
      } else if (data == "G") {
        if (xSemaphoreTake(lightSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          lightOn = !lightOn;
          xSemaphoreGive(lightSemaphore);
        }
        vTaskDelay(pdMS_TO_TICKS(200));
      } else if (data == "H") {
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = !buzzerOn;
          xSemaphoreGive(buzzerSemaphore);
        }
        vTaskDelay(pdMS_TO_TICKS(200));
      } else if (data == "S") {
        rightSpeed = 0;
        leftSpeed = 0;
        carDirection = 0;
        controlSource = 0;
        leftTurnSignalOn = false;
        rightTurnSignalOn = false;
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = false;
          xSemaphoreGive(buzzerSemaphore);
        }
      } else if (data == "U") {
        leftTurnSignalOn = !leftTurnSignalOn;
        if (leftTurnSignalOn) rightTurnSignalOn = false;
      } else if (data == "I") {
        rightTurnSignalOn = !rightTurnSignalOn;
        if (rightTurnSignalOn) leftTurnSignalOn = false;
      } else {
        leftTurnSignalOn = false;
        rightTurnSignalOn = false;
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = false;
          xSemaphoreGive(buzzerSemaphore);
        }
        if (xSemaphoreTake(lightSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          lightOn = false;
          xSemaphoreGive(lightSemaphore);
        }
      }

      // Cập nhật tốc độ động cơ
      requestedRightSpeed = rightSpeed;
      requestedLeftSpeed = leftSpeed;
      motorCommandPending = true;
    }

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// Task xử lý lệnh giọng nói
// Task xử lý lệnh giọng nói
void controlWithVoice(void *pvParameters) {
  while (1) {
    if (controlSource == 1 && millis() - lastTerminalCommandTime > 3000) {
      carDirection = 0;
      requestedRightSpeed = 0;
      requestedLeftSpeed = 0;
      motorCommandPending = true;
      controlSource = 0;
      leftTurnSignalOn = false;
      rightTurnSignalOn = false;
      if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
        buzzerOn = false;
        xSemaphoreGive(buzzerSemaphore);
      }
    }

    if (terminalData != "") {
      controlSource = 1;
      String serialdata = terminalData;
      terminalData = "";
      serialdata.toLowerCase();

      leftTurnSignalOn = false;
      rightTurnSignalOn = false;

      if (serialdata.indexOf("backward") != -1 || serialdata == "reverse" || serialdata == "back") {
        carDirection = -1;      
        requestedRightSpeed = motorSpeed;
        requestedLeftSpeed = motorSpeed;
        motorCommandPending = true;
      } else if (serialdata.indexOf("forward") != -1) {
        carDirection = 1;
        requestedRightSpeed = -motorSpeed;
        requestedLeftSpeed = -motorSpeed;
        motorCommandPending = true;
      } else if (serialdata == "right" || serialdata == "turn right") {
        int turningSpeed = (carDirection == -1 ? -motorSpeed : motorSpeed);
        requestedRightSpeed = turningSpeed;
        requestedLeftSpeed = -turningSpeed;
        motorCommandPending = true;
        rightTurnSignalOn = true;
        vTaskDelay(pdMS_TO_TICKS(200)); 
        requestedRightSpeed = motorSpeed * carDirection;
        requestedLeftSpeed = motorSpeed * carDirection;
        motorCommandPending = true;
      } else if (serialdata == "left" || serialdata == "turn left") {
        int turningSpeed = (carDirection == -1 ? -motorSpeed : motorSpeed);
        requestedRightSpeed = -turningSpeed;
        requestedLeftSpeed = turningSpeed;
        motorCommandPending = true;
        leftTurnSignalOn = true;
        vTaskDelay(pdMS_TO_TICKS(200));
        requestedRightSpeed = motorSpeed * carDirection;
        requestedLeftSpeed = motorSpeed * carDirection;
        motorCommandPending = true;
      } else if (serialdata == "rotate right") {
        int turningSpeed = (carDirection == -1 ? -motorSpeed : motorSpeed);
        requestedRightSpeed = -turningSpeed;
        requestedLeftSpeed = turningSpeed;
        motorCommandPending = true;
        rightTurnSignalOn = true;
      } else if (serialdata == "rotate left") {
        int turningSpeed = (carDirection == -1 ? -motorSpeed : motorSpeed);
        requestedRightSpeed = turningSpeed;
        requestedLeftSpeed = -turningSpeed;
        motorCommandPending = true;
        leftTurnSignalOn = true;
      } else if (serialdata == "stop") {
        carDirection = 0;         
        requestedRightSpeed = 0;
        requestedLeftSpeed = 0;
        motorCommandPending = true;
        controlSource = 0;
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = false;
          xSemaphoreGive(buzzerSemaphore);
        }
      } else if (serialdata.indexOf("speed ") == 0) {
        serialdata.remove(0, 6);
        int newMotorSpeed = serialdata.toInt();
        if (newMotorSpeed != 0) {
          requestedNewSpeed = newMotorSpeed;
          speedCommandPending = true;
        }
      } else if (serialdata == "dance") {
        for (int i = 0; i < 5; i++) {
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200)); 
          requestedRightSpeed = -motorSpeed;
          requestedLeftSpeed = -motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(400)); 
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200)); 
          requestedRightSpeed = -motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          leftTurnSignalOn = true;
          vTaskDelay(pdMS_TO_TICKS(200)); 
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = -motorSpeed;
          motorCommandPending = true;
          leftTurnSignalOn = false;
          rightTurnSignalOn = true;
          vTaskDelay(pdMS_TO_TICKS(400));
          requestedRightSpeed = -motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(400)); 
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = -motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200));
          requestedRightSpeed = -motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(100)); 
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = -motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200));
          requestedRightSpeed = -motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200)); 
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = -motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200));
          requestedRightSpeed = -motorSpeed;
          requestedLeftSpeed = motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(200));         
          requestedRightSpeed = motorSpeed;
          requestedLeftSpeed = -motorSpeed;
          motorCommandPending = true;
          vTaskDelay(pdMS_TO_TICKS(100)); 
        }
        carDirection = 0;        
        requestedRightSpeed = 0;
        requestedLeftSpeed = 0;
        motorCommandPending = true;
        controlSource = 0;
        leftTurnSignalOn = false;
        rightTurnSignalOn = false;
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = false;
          xSemaphoreGive(buzzerSemaphore);
        }
      } else if (serialdata == "left turn signal") {
        leftTurnSignalOn = !leftTurnSignalOn;
        if (leftTurnSignalOn) rightTurnSignalOn = false;
      } else if (serialdata == "right turn signal") {
        rightTurnSignalOn = !rightTurnSignalOn;
        if (rightTurnSignalOn) leftTurnSignalOn = false;
      } else if (serialdata == "open light") {
        if (xSemaphoreTake(lightSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          lightOn = true;
          xSemaphoreGive(lightSemaphore);
        }
      } else if (serialdata == "close light") {
        if (xSemaphoreTake(lightSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          lightOn = false;
          xSemaphoreGive(lightSemaphore);
        }
      } else if (serialdata == "open horn") {
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = true;
          xSemaphoreGive(buzzerSemaphore);
        }
      } else if (serialdata == "close horn") {
        if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
          buzzerOn = false;
          xSemaphoreGive(buzzerSemaphore);
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// Task xử lý kết nối BLE
void bleConnectionTask(void *pvParameters) {
  while (1) {
    if (!deviceConnected) {
      requestedRightSpeed = 0;
      requestedLeftSpeed = 0;
      motorCommandPending = true;
      controlSource = 0;
      leftTurnSignalOn = false;
      rightTurnSignalOn = false;
      if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
        buzzerOn = false;
        xSemaphoreGive(buzzerSemaphore);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

// Task điều khiển động cơ
void motorControlTask(void *pvParameters) {
  while (1) {
    if (motorCommandPending) {
      rotateMotor(requestedRightSpeed, requestedLeftSpeed);
      motorCommandPending = false;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// Task thay đổi tốc độ
void speedControlTask(void *pvParameters) {
  while (1) {
    if (speedCommandPending) {
      if (xSemaphoreTake(speedSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
        motorSpeed = constrain(requestedNewSpeed, 0, 255);
        if (carDirection != 0) {
          requestedRightSpeed = motorSpeed * carDirection;
          requestedLeftSpeed = motorSpeed * carDirection;
          motorCommandPending = true;
        }
        speedCommandPending = false;
        xSemaphoreGive(speedSemaphore);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// Task đèn xi nhan
void turnSignalTask(void *pvParameters) {
  while (1) {
    if (leftTurnSignalOn) {
      digitalWrite(LEFT_TURN_SIGNAL_PIN, HIGH);
      vTaskDelay(pdMS_TO_TICKS(200));
      digitalWrite(LEFT_TURN_SIGNAL_PIN, LOW);
      vTaskDelay(pdMS_TO_TICKS(200));
    } else {
      digitalWrite(LEFT_TURN_SIGNAL_PIN, LOW);
    }
    if (rightTurnSignalOn) {
      digitalWrite(RIGHT_TURN_SIGNAL_PIN, HIGH);
      vTaskDelay(pdMS_TO_TICKS(200));
      digitalWrite(RIGHT_TURN_SIGNAL_PIN, LOW);
      vTaskDelay(pdMS_TO_TICKS(200));
    } else {
      digitalWrite(RIGHT_TURN_SIGNAL_PIN, LOW);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void lightTask(void *pvParameters) {
  while (1) {
    if (xSemaphoreTake(lightSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
      digitalWrite(LIGHT_PIN, lightOn ? HIGH : LOW);
      xSemaphoreGive(lightSemaphore);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

void buzzerTask(void *pvParameters) {
  while (1) {
    if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
      digitalWrite(BUZZER_PIN, buzzerOn ? HIGH : LOW);
      xSemaphoreGive(buzzerSemaphore);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// Task tự động dừng
void autoStop(void *pvParameters) {
  while (1) {
    static unsigned long lastCommandTime = 0;
    if (controlSource != 0) {
      lastCommandTime = millis();
    } else if (millis() - lastCommandTime > 3000 && carDirection != 0) {
      requestedRightSpeed = 0;
      requestedLeftSpeed = 0;
      motorCommandPending = true;
      carDirection = 0;
      controlSource = 0;
      leftTurnSignalOn = false;
      rightTurnSignalOn = false;
      if (xSemaphoreTake(buzzerSemaphore, pdMS_TO_TICKS(100)) == pdTRUE) {
        buzzerOn = false;
        xSemaphoreGive(buzzerSemaphore);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// Thiết lập chân và PWM
void setUpPinModes() {
  for (int i = 0; i < motorPins.size(); i++) {
    pinMode(motorPins[i].pinEn, OUTPUT);    
    pinMode(motorPins[i].pinIN1, OUTPUT);
    pinMode(motorPins[i].pinIN2, OUTPUT);  
  }

  ledcSetup(rightMotorPWMSpeedChannel, PWMFreq, PWMResolution);
  ledcSetup(leftMotorPWMSpeedChannel, PWMFreq, PWMResolution);  
  ledcAttachPin(motorPins[RIGHT_MOTOR].pinEn, rightMotorPWMSpeedChannel);
  ledcAttachPin(motorPins[LEFT_MOTOR].pinEn, leftMotorPWMSpeedChannel); 

  pinMode(LIGHT_PIN, OUTPUT);
  pinMode(LEFT_TURN_SIGNAL_PIN, OUTPUT);
  pinMode(RIGHT_TURN_SIGNAL_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(LIGHT_PIN, LOW);
  digitalWrite(LEFT_TURN_SIGNAL_PIN, LOW);
  digitalWrite(RIGHT_TURN_SIGNAL_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  requestedRightSpeed = 0;
  requestedLeftSpeed = 0;
  motorCommandPending = true;
}

// Thiết lập BLE
void setupBLE() {
  BLEDevice::init("MyVoiceCar");
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService* pService = pServer->createService(SERVICE_UUID);

  pTerminalCharacteristic = pService->createCharacteristic(
    TERMINAL_CHAR_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY
  );
  pTerminalCharacteristic->addDescriptor(new BLE2902());
  pTerminalCharacteristic->setCallbacks(new TerminalCallbacks());

  pGamepadCharacteristic = pService->createCharacteristic(
    GAMEPAD_CHAR_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY
  );
  pGamepadCharacteristic->addDescriptor(new BLE2902());
  pGamepadCharacteristic->setCallbacks(new GamePadCallbacks());

  pService->start();

  BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  BLEDevice::startAdvertising();
}

void setup() {
  setUpPinModes();
  setupBLE();

  speedSemaphore = xSemaphoreCreateMutex();
  lightSemaphore = xSemaphoreCreateMutex();
  buzzerSemaphore = xSemaphoreCreateMutex();

  xTaskCreatePinnedToCore(controlWithVoice, "Voice Control Task", 4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(controlWithGamePad, "GamePad Control Task", 4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(motorControlTask, "Motor Control Task", 8192, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(speedControlTask, "Speed Control Task", 2048, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(bleConnectionTask, "BLE Connection Task", 2048, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(turnSignalTask, "Turn Signal Task", 2048, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(lightTask, "Light Task", 2048, NULL, 1, NULL, 1); 
  xTaskCreatePinnedToCore(buzzerTask, "Buzzer Task", 2048, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(autoStop, "Auto Stop Task", 2048, NULL, 1, NULL, 1);
}

void loop() {
  vTaskDelete(NULL);
}