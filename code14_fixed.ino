#define BLYNK_TEMPLATE_ID   "TMPL6V3fPWt-r"
#define BLYNK_TEMPLATE_NAME "ESP32"
#define BLYNK_AUTH_TOKEN    "NzzK18wj3siKimgELyakKMV2uhOq5wOW"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <BlynkSimpleEsp32_SSL.h>
#include <Keypad.h>
#include <SPI.h>
#include <MFRC522.h>
#include <Preferences.h>
#include <ESP32Servo.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"

// ===== Khởi tạo LCD 16x2 I2C =====
LiquidCrystal_I2C lcd(0x27, 16, 2);

// ===== WiFi =====
char ssid[] = "esp32";
char pass[] = "12345678";

// ===== Servo =====
#define SERVO_GIAO_PIN 17
#define SERVO_LAY_PIN   4
#define SERVO_VACH_PIN 15
Servo servoGiao, servoLay, servoVach;
const int GOC_DONG = 0, GOC_MO = 90;

const int GOC_VACH_DONG = 90, GOC_VACH_MO = 0;

// ===== Keypad =====
const byte ROWS = 4, COLS = 4;
char keys[ROWS][COLS] = {
  {'1','2','3','A'},  
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
byte rowPins[ROWS] = {13, 16, 14, 27};
byte colPins[COLS] = {26, 25, 33, 32};
Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// ===== RFID =====
#define RST_PIN 2  
#define SS_PIN   5
MFRC522 mfrc522(SS_PIN, RST_PIN);

// ===== Preferences =====
Preferences prefs;

// ===== Lệnh Servo =====
typedef enum { CMD_MO_GIAO, CMD_MO_LAY, CMD_DONG_VACH, CMD_MO_VACH } ServoCmd;

struct SystemState {
  String        masterPass;
  String        savedCards;
  int           generatedOTP;
  String        inputBuffer;
  int           systemMode;
  bool          dangChoShipper;
  unsigned long thoiGianDongVach;
  String        pendingUID;
  String        pendingName;
  bool          nameReady;
  int           replaceIdx;
  int           failedAttempts;
  bool          isLockedOut;
  unsigned long lockoutStartTime;
  unsigned long lastInteractionTime;
  bool          blynkSendList;
  String        blynkV0Msg;
  bool          blynkV0Ready;
  int           blynkOTP;
  bool          blynkOTPReady;
  int           blynkSliderV7;
  int           blynkDeleteIdx;
  bool          blynkDeleteReady;
  unsigned long timeMoCua;
  unsigned long timeChoShipper;
  unsigned long timeIdle;
  bool          isFrozen;
};
SystemState state;

// ===== FreeRTOS =====
SemaphoreHandle_t xStateMutex;
SemaphoreHandle_t xSpiMutex;
SemaphoreHandle_t xServoMutex;
SemaphoreHandle_t xLcdMutex; 
QueueHandle_t     xKeyQueue;
QueueHandle_t     xServoQueue;

// ============================================================
//  KHAI BÁO NGUYÊN MẪU HÀM
// ============================================================
void printLCD(String line1, String line2);
int getCardCount(const String& cards);
String getEntryAt(const String& cards, int index);
String getUID(const String& entry);
String getName(const String& entry);
bool uidExists(const String& cards, const String& uid);
String removeByUID(const String& cards, const String& uid);
void blynkInDanhSachThe(const String& cards);
void blynkNotify(const String& msg);
void blynkRequestList();
void inMenuChinh();
void inMenuQuanLyThe();
void taskKeypad(void *pvParam);
void taskRFID(void *pvParam);
void taskLogic(void *pvParam);
void taskServo(void *pvParam);
void taskBlynkAndTimer(void *pvParam);

// ============================================================
//  HAM IN LCD AN TOÀN
// ============================================================
void printLCD(String line1, String line2) {
  if (xSemaphoreTake(xLcdMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(line1);
    lcd.setCursor(0, 1);
    lcd.print(line2);
    xSemaphoreGive(xLcdMutex);
  }
}

// ============================================================
//  HELPERS Quan ly the
// ============================================================
int getCardCount(const String& cards) {
  if (cards.length() == 0) return 0;
  int n = 0;
  for (unsigned int i = 0; i < cards.length(); i++)
    if (cards[i] == ',') n++;
  return n;
}

String getEntryAt(const String& cards, int index) {
  int cur = 0, start = 0;
  for (int i = 0; i <= (int)cards.length(); i++) {
    if (i == (int)cards.length() || cards[i] == ',') {
      if (cur == index) return cards.substring(start, i);
      cur++; start = i + 1;
    }
  }
  return "";
}

String getUID(const String& entry) {
  int p = entry.indexOf('|');
  return (p < 0) ? entry : entry.substring(0, p);
}

String getName(const String& entry) {
  int p = entry.indexOf('|');
  return (p < 0) ? "(khong ten)" : entry.substring(p + 1);
}

bool uidExists(const String& cards, const String& uid) {
  int n = getCardCount(cards);
  for (int i = 0; i < n; i++)
    if (getUID(getEntryAt(cards, i)) == uid) return true;
  return false;
}

String removeByUID(const String& cards, const String& uid) {
  int n = getCardCount(cards);
  String result = "";
  for (int i = 0; i < n; i++) {
    String e = getEntryAt(cards, i);
    if (getUID(e) != uid) result += e + ",";
  }
  return result;
}

// ============================================================
//  BLYNK HELPERS
// ============================================================
void blynkInDanhSachThe(const String& cards) {
  if (!Blynk.connected()) return;
  int n = getCardCount(cards);
  Blynk.virtualWrite(V1, "clr");
  String msg = "";
  msg.reserve(256);
  msg += "=== DANH SACH THE (" + String(n) + ") ===\n";
  if (n == 0) {
    msg += "(Chua co the nao)\n";
  } else {
    for (int i = 0; i < n; i++) {
      String entry = getEntryAt(cards, i);
      msg += "[" + String(i+1) + "] " + getName(entry) + " | " + getUID(entry) + "\n";
    }
  }
  msg += "========================\n";
  Blynk.virtualWrite(V1, msg);
}

void blynkNotify(const String& msg) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    state.blynkV0Msg  += msg + "\n";
    state.blynkV0Ready = true;
    xSemaphoreGive(xStateMutex);
  }
}

void blynkRequestList() {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
    state.blynkSendList = true;
    xSemaphoreGive(xStateMutex);
  }
}

void inMenuChinh() {
  Serial.println("\n--- MENU: [C]OTP | [A]PASS | [B]DOI MK | [D]QUAN LY THE ---");
  printLCD("C:OTP A:LayHang", "B:DoiMK D:QlyThe"); 
}

void inMenuQuanLyThe() {
  Serial.println("\n--- QUAN LY: Quet=Them/Xoa | [A]Xem | [B]Xoa STT | [C]Xoa cuoi | [D]Xoa tat ca | [#]Thay the | [*]Thoat ---");
  blynkNotify("MENU THE: Quet=them/xoa | A=Xem | B=Xoa STT | C=Xoa cuoi | D=Xoa tat ca | #=Thay the | *=Thoat");
  printLCD("Quan Ly The:", "Quet hoac an A-D");
}

// ============================================================
//  BLYNK CALLBACKS
// ============================================================
BLYNK_CONNECTED() {
  Blynk.syncVirtual(V11);
}

BLYNK_WRITE(V2) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    state.pendingName         = param.asString();
    state.lastInteractionTime = millis();
    xSemaphoreGive(xStateMutex);
  }
}

BLYNK_WRITE(V3) {
  if (param.asInt() == 1) {
    if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (state.systemMode == 7 && state.pendingUID.length() > 0) {
        state.nameReady = true;
        Serial.println(">>> [V3] Nhan nut luu ten the!");
      }
      state.lastInteractionTime = millis();
      xSemaphoreGive(xStateMutex);
    }
    Blynk.virtualWrite(V3, 0);
  }
}

BLYNK_WRITE(V4) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    state.timeMoCua = (unsigned long)param.asInt() * 1000UL;
    prefs.putULong("t_mocua", state.timeMoCua);
    xSemaphoreGive(xStateMutex);
  }
}

BLYNK_WRITE(V5) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    state.timeChoShipper = (unsigned long)param.asInt() * 1000UL;
    prefs.putULong("t_ship", state.timeChoShipper);
    xSemaphoreGive(xStateMutex);
  }
}

BLYNK_WRITE(V6) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    state.timeIdle = (unsigned long)param.asInt() * 1000UL;
    prefs.putULong("t_idle", state.timeIdle);
    xSemaphoreGive(xStateMutex);
  }
}

BLYNK_WRITE(V7) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    state.blynkSliderV7 = param.asInt(); 
    xSemaphoreGive(xStateMutex);
  }
}

BLYNK_WRITE(V8) {
  if (param.asInt() == 1) {
    if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      int idx = state.blynkSliderV7 - 1; 
      if (idx >= 0) {
        state.blynkDeleteIdx   = idx;
        state.blynkDeleteReady = true;
      }
      xSemaphoreGive(xStateMutex);
    }
    Blynk.virtualWrite(V8, 0); 
  }
}

BLYNK_WRITE(V11) {
  if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    state.isFrozen = (param.asInt() == 1);
    prefs.putBool("frozen", state.isFrozen);
    state.lastInteractionTime = millis();
    xSemaphoreGive(xStateMutex);

    if (state.isFrozen) {
      Serial.println(">>> [Blynk] HE THONG DA BI DONG BANG!");
      printLCD("HE THONG", "TAM KHOA");
      blynkNotify("!!! CANH BAO: Tu da bi dong bang tu xa.");
    } else {
      Serial.println(">>> [Blynk] MO KHOA HE THONG.");
      printLCD("DA MO KHOA", "San sang!");
      blynkNotify("[OK] He thong da mo lai binh thuong.");
      vTaskDelay(pdMS_TO_TICKS(1500));
      inMenuChinh();
    }
  }
}

// ============================================================
//  TASK 1: KEYPAD & SERIAL INPUT — Core 1
// ============================================================
void taskKeypad(void *pvParam) {
  for (;;) {
    char key = 0;
    
    // 1. Đọc từ bàn phím ma trận vật lý
    char keypadKey = keypad.getKey();
    if (keypadKey) key = keypadKey;
    
    // 2. Đọc từ Serial Monitor (Cho phép nhấn phím trên máy tính)
    if (Serial.available() > 0) {
      char serialKey = Serial.read();
      // Chỉ nhận các phím hợp lệ trong hệ thống: 0-9, A, B, C, D, *, #
      if (isDigit(serialKey) || (serialKey >= 'A' && serialKey <= 'D') || serialKey == '*' || serialKey == '#') {
        key = serialKey;
        Serial.print(">>> Serial Input: "); Serial.println(key);
      }
    }

    if (key) xQueueSend(xKeyQueue, &key, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ============================================================
//  TASK 2: RFID — Core 1
// ============================================================
void taskRFID(void *pvParam) {
  String lastUID        = "";
  unsigned long lastCardTime = 0;
  const unsigned long DEBOUNCE_MS = 2000;
  
  for (;;) {
    if (xSemaphoreTake(xSpiMutex, pdMS_TO_TICKS(200)) == pdTRUE) {
      bool hasCard = mfrc522.PICC_IsNewCardPresent();

      if (hasCard && mfrc522.PICC_ReadCardSerial()) {
        String cardUID = "";
        for (byte i = 0; i < mfrc522.uid.size; i++) {
          if (mfrc522.uid.uidByte[i] < 0x10) cardUID += "0";
          cardUID += String(mfrc522.uid.uidByte[i], HEX);
        }
        cardUID.toUpperCase();
        mfrc522.PICC_HaltA();
        mfrc522.PCD_StopCrypto1();
        xSemaphoreGive(xSpiMutex); 

        unsigned long now = millis();
        if (cardUID == lastUID && (now - lastCardTime) < DEBOUNCE_MS) {
          vTaskDelay(pdMS_TO_TICKS(100));
          continue;
        }
        lastUID      = cardUID;
        lastCardTime = now;

        if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
          
          if (state.isFrozen) {
            xSemaphoreGive(xStateMutex);
            Serial.println(">>> [RFID] Tu bi dong bang, tu choi the!");
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
          }

          state.lastInteractionTime = millis();
          int mode = state.systemMode;

          if (mode == 11) {
            int idx = state.replaceIdx;
            if (uidExists(state.savedCards, cardUID)) {
              xSemaphoreGive(xStateMutex);
              printLCD("The da dang ky!", "Quet the khac...");
              blynkNotify("[!] The nay da duoc dang ky!\nQue the khac de thay.");
              vTaskDelay(pdMS_TO_TICKS(1500));
              printLCD("Quet the MOI", "de thay the");
            } else {
              String oldEntry = getEntryAt(state.savedCards, idx);
              String oldUID   = getUID(oldEntry);
              String oldName  = getName(oldEntry);
              int total = getCardCount(state.savedCards);
              String newCards = "";
              for (int i = 0; i < total; i++) {
                String e = getEntryAt(state.savedCards, i);
                newCards += (i == idx) ? (cardUID + "|" + oldName + ",") : (e + ",");
              }
              state.savedCards = newCards;
              state.replaceIdx = -1;
              state.systemMode = 6;
              prefs.putString("cards2", state.savedCards);
              xSemaphoreGive(xStateMutex);
              printLCD("Thay the OK!", "UID: " + cardUID);
              blynkNotify("[>>] Da thay the [" + String(idx+1) + "]:\n  Cu: " + oldUID + "\n  Moi: " + cardUID + "\n  Ten: " + oldName);
              blynkRequestList();
              vTaskDelay(pdMS_TO_TICKS(1500));
              inMenuQuanLyThe();
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
          }

          if (mode == 6) {
            if (uidExists(state.savedCards, cardUID)) {
              String nameFound = "";
              int n = getCardCount(state.savedCards);
              for (int i = 0; i < n; i++) {
                String e = getEntryAt(state.savedCards, i);
                if (getUID(e) == cardUID) { nameFound = getName(e); break; }
              }
              state.savedCards = removeByUID(state.savedCards, cardUID);
              prefs.putString("cards2", state.savedCards);
              printLCD("Da XOA the:", nameFound);
              blynkNotify("[-] Da xoa the: " + nameFound + "\n    UID: " + cardUID);
              xSemaphoreGive(xStateMutex);
              blynkRequestList();
              vTaskDelay(pdMS_TO_TICKS(1500));
              inMenuQuanLyThe();
            } else {
              state.pendingUID  = cardUID;
              state.pendingName = "";
              state.nameReady   = false;
              state.systemMode  = 7;
              xSemaphoreGive(xStateMutex);
              printLCD("The moi: " + cardUID, "Nhap ten tren App");
              blynkNotify("[+] The moi phat hien: " + cardUID + "\nNhap TEN vao o V2 roi nhan nut 'Luu Ten'.");
              Blynk.virtualWrite(V2, ""); 
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
          }

          if (mode == 0 || mode == 2) { 
            if (uidExists(state.savedCards, cardUID)) {
              String name = "";
              int n = getCardCount(state.savedCards);
              for (int i = 0; i < n; i++) {
                String e = getEntryAt(state.savedCards, i);
                if (getUID(e) == cardUID) { name = getName(e); break; }
              }
              bool wasLockedOut = state.isLockedOut;
              state.failedAttempts = 0;
              state.isLockedOut    = false;
              state.systemMode     = 0;
              state.inputBuffer    = "";
              xSemaphoreGive(xStateMutex);
              if (wasLockedOut) {
                Serial.println(">>> [RFID] The hop le — Huy khoa, mo cua.");
                blynkNotify("[OK] The: " + name + " -> Huy trang thai khoa + Mo cua lay hang.");
                printLCD("Huy khoa OK!", "The: " + name);
                vTaskDelay(pdMS_TO_TICKS(1000));
              }
              printLCD("The: " + name, "Mo cua lay hang");
              ServoCmd cmd = CMD_MO_LAY;
              xQueueSend(xServoQueue, &cmd, 0);
              vTaskDelay(pdMS_TO_TICKS(2000));
            } else {
              if (state.isLockedOut) {
                xSemaphoreGive(xStateMutex);
                printLCD("HE THONG BI KHOA", "Vui long doi...");
                vTaskDelay(pdMS_TO_TICKS(1000));
              } else {
                xSemaphoreGive(xStateMutex);
                printLCD("The la (Tu choi)", "UID: " + cardUID);
                blynkNotify("[!] CANH BAO: The khong hop le (UID: " + cardUID + ")");
                vTaskDelay(pdMS_TO_TICKS(1500));
              }
            }
            inMenuChinh();
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
          }

          xSemaphoreGive(xStateMutex);
        }

      } else {
        xSemaphoreGive(xSpiMutex);
      }
    } 
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// ============================================================
//  TASK 3: LOGIC — Core 1
// ============================================================
void taskLogic(void *pvParam) {
  char key;
  for (;;) {

    if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      if (state.systemMode == 7 && state.nameReady) {
        String uid  = state.pendingUID;
        String name = (state.pendingName.length() > 0) ? state.pendingName : "(khong ten)";
        state.savedCards += uid + "|" + name + ",";
        prefs.putString("cards2", state.savedCards);
        int idx = getCardCount(state.savedCards);
        state.pendingUID  = "";
        state.pendingName = "";
        state.nameReady   = false;
        state.systemMode  = 6;
        xSemaphoreGive(xStateMutex);
        printLCD("Da luu the:", name);
        blynkNotify("[+] Da luu the [" + String(idx) + "]: " + name);
        blynkRequestList();
        vTaskDelay(pdMS_TO_TICKS(1500));
        inMenuQuanLyThe();
        continue;
      }
      xSemaphoreGive(xStateMutex);
    }

    if (xQueueReceive(xKeyQueue, &key, pdMS_TO_TICKS(30)) != pdTRUE) continue;
    if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(100)) != pdTRUE) continue;

    if (state.isFrozen) {
      xSemaphoreGive(xStateMutex);
      continue;
    }

    state.lastInteractionTime = millis();

    if (state.isLockedOut) {
      if (millis() - state.lockoutStartTime >= 180000UL) {
        state.isLockedOut    = false;
        state.failedAttempts = 0;
        printLCD("Mo khoa he thong", "San sang!");
        xSemaphoreGive(xStateMutex);
        vTaskDelay(pdMS_TO_TICKS(1000));
        inMenuChinh();
        continue;
      } else {
        unsigned long con = 180 - (millis() - state.lockoutStartTime) / 1000;
        printLCD("HE THONG BI KHOA", "Doi: " + String(con) + "s...");
        xSemaphoreGive(xStateMutex);
        continue;
      }
    }

    int  mode      = state.systemMode;
    bool resetMode = true;
    ServoCmd cmd;

    // ── [*] Backspace hoac huy ──
    if (key == '*') {
      if (state.inputBuffer.length() > 0 &&
          mode != 0 && mode != 6 && mode != 7 && mode != 11) {
        state.inputBuffer.remove(state.inputBuffer.length() - 1);
        Serial.print("\r                    \rNhap: ");
        for (unsigned int i = 0; i < state.inputBuffer.length(); i++) {
          Serial.print((mode == 1 || mode == 8 || mode == 10) ? String(state.inputBuffer[i]) : "*");
        }
        if (mode == 1 || mode == 8 || mode == 10) {
          printLCD("Nhap thong tin:", state.inputBuffer);
        } else {
          String stars = "";
          for(int i = 0; i < (int)state.inputBuffer.length(); i++) stars += "*";
          printLCD("Nhap mat khau:", stars);
        }
        xSemaphoreGive(xStateMutex);
        continue;
      }
      
      if (state.dangChoShipper) {
        cmd = CMD_MO_VACH;
        state.dangChoShipper = false;
        prefs.putBool("shipping", false);
        prefs.putInt("otp", 0);
        state.systemMode = 0;
        state.inputBuffer = "";
        xSemaphoreGive(xStateMutex);
        xQueueSend(xServoQueue, &cmd, 0);
        Blynk.virtualWrite(V10, "---");
        printLCD("Da huy thao tac", "Ve Menu Chinh");
        vTaskDelay(pdMS_TO_TICKS(1000));
        inMenuChinh();
        continue;
      }

      if (mode == 7) { state.pendingUID = ""; state.pendingName = ""; state.nameReady = false; blynkNotify("Da huy them the."); }
      if (mode == 11) { state.replaceIdx = -1; blynkNotify("Da huy thay the."); }
      state.systemMode = 0; state.inputBuffer = "";
      printLCD("Da huy thao tac", "Ve Menu Chinh");
      xSemaphoreGive(xStateMutex);
      vTaskDelay(pdMS_TO_TICKS(1000));
      inMenuChinh();
      continue;
    }

    // ── Phim so: cap nhat len lcd ──
    if (isDigit(key) && mode != 0 && mode != 6 && mode != 7 && mode != 11) {
      state.inputBuffer += key;
      if (mode == 1 || mode == 8 || mode == 10) {
        Serial.print(key);
        printLCD("Nhap thong tin:", state.inputBuffer);
      } else {
        Serial.print("*");
        String stars = "";
        for(int i = 0; i < (int)state.inputBuffer.length(); i++) stars += "*";
        printLCD("Nhap mat khau:", stars);
      }
      xSemaphoreGive(xStateMutex);
      continue;
    }

    // ── Menu chính (mode 0) ──
    if (mode == 0) {
      switch (key) {
        case 'C': {
          state.generatedOTP     = random(100000, 999999);
          state.blynkOTP         = state.generatedOTP;
          state.blynkOTPReady    = true;
          state.systemMode       = 1;
          state.inputBuffer      = "";
          state.thoiGianDongVach = millis();
          state.dangChoShipper   = true;
          prefs.putBool("shipping", true);
          prefs.putInt("otp", state.generatedOTP);
          prefs.putULong("t_vach", state.thoiGianDongVach);
          xSemaphoreGive(xStateMutex);
          printLCD("Da gui OTP", "Kiem tra App!");
          cmd = CMD_DONG_VACH;
          xQueueSend(xServoQueue, &cmd, 0);
          resetMode = false;
          continue; 
        }
        case 'A': 
          state.systemMode  = 2; state.inputBuffer = "";
          printLCD("Nhap MK lay hang:", "");
          resetMode = false; break;

        case 'B': 
          state.systemMode  = 3; state.inputBuffer = "";
          printLCD("Nhap MK cu:", "");
          resetMode = false; break;

        case 'D': 
          state.systemMode  = 5; state.inputBuffer = "";
          printLCD("Nhap MK quan ly:", "");
          resetMode = false; break;

        default: resetMode = false; break;
      }
    }

    // ── Menu quan ly the (mode 6) ──
    else if (mode == 6) {
      switch (key) {
        case 'A': { 
          xSemaphoreGive(xStateMutex);
          blynkRequestList();
          printLCD("Gui danh sach", "Kiem tra App!");
          vTaskDelay(pdMS_TO_TICKS(1000));
          inMenuQuanLyThe();
          continue;
        }
        case 'B': 
          printLCD("Nhap STT can xoa:", "");
          blynkNotify("Nhap STT the can xoa tren keypad roi nhan #");
          state.systemMode = 8; state.inputBuffer = ""; resetMode = false; break;

        case 'C': { 
          int total = getCardCount(state.savedCards);
          if (total == 0) {
            printLCD("LOI: Rong!", "Chua co the nao");
            blynkNotify("[!] Khong co the nao de xoa.");
            xSemaphoreGive(xStateMutex);
            vTaskDelay(pdMS_TO_TICKS(1500));
            inMenuQuanLyThe();
          } else {
            String entry = getEntryAt(state.savedCards, total - 1);
            String uid   = getUID(entry); String name = getName(entry);
            state.savedCards = removeByUID(state.savedCards, uid);
            prefs.putString("cards2", state.savedCards);
            printLCD("Da xoa the cuoi:", name);
            blynkNotify("[-] Da xoa the cuoi: " + name);
            xSemaphoreGive(xStateMutex);
            blynkRequestList(); 
            vTaskDelay(pdMS_TO_TICKS(1500));
            inMenuQuanLyThe();
          }
          continue;
        }
        case 'D': 
          printLCD("MK Xac nhan xoa", "Toan bo the:");
          blynkNotify("Nhap MK xac nhan xoa tat ca the roi nhan #");
          state.systemMode = 9; state.inputBuffer = ""; resetMode = false; break;

        case '#': { 
          int total = getCardCount(state.savedCards);
          if (total == 0) {
            printLCD("Khong the thay", "Chua co the nao");
            blynkNotify("[!] Chua co the nao de thay the.");
            xSemaphoreGive(xStateMutex);
            vTaskDelay(pdMS_TO_TICKS(1500));
            inMenuQuanLyThe();
          } else {
            blynkRequestList();
            blynkNotify("Nhap STT the can thay (1-" + String(total) + ") roi nhan #");
            printLCD("Nhap STT de thay:", "");
            state.systemMode = 10; state.inputBuffer = ""; state.replaceIdx = -1;
            xSemaphoreGive(xStateMutex);
          }
          continue;
        }
        default: resetMode = false; break;
      }
    }

    // ── ENTER (#) ──
    else if (key == '#' && state.inputBuffer.length() > 0) {
      Serial.println();
      String buf = state.inputBuffer;

      if (mode == 1) {
        if (buf.toInt() == state.generatedOTP) {
          state.dangChoShipper = false;
          state.systemMode     = 0;
          state.inputBuffer    = "";
          prefs.putBool("shipping", false);
          prefs.putInt("otp", 0);
          xSemaphoreGive(xStateMutex);
          printLCD("OTP Dung!", "Mo cua giao hang");
          blynkNotify("[OK] OTP hop le — Mo cua giao hang.");
          Blynk.virtualWrite(V10, "---");
          cmd = CMD_MO_GIAO; xQueueSend(xServoQueue, &cmd, 0);
          cmd = CMD_MO_VACH; xQueueSend(xServoQueue, &cmd, 0);
          vTaskDelay(pdMS_TO_TICKS(2000));
          inMenuChinh();
          continue;
        } else {
          printLCD("SAI OTP!", "Vui long thu lai");
          blynkNotify("[!] Sai OTP!");
          state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          vTaskDelay(pdMS_TO_TICKS(1500));
          printLCD("Nhap thong tin:", "");
          continue;
        }
      }

      else if (mode == 2) {
        if (buf.indexOf(state.masterPass) != -1) {
          state.failedAttempts = 0;
          state.systemMode     = 0;
          state.inputBuffer    = "";
          xSemaphoreGive(xStateMutex);
          printLCD("MK Dung!", "Mo cua lay hang");
          blynkNotify("[OK] Mat khau dung — Mo cua lay hang.");
          cmd = CMD_MO_LAY; xQueueSend(xServoQueue, &cmd, 0);
          vTaskDelay(pdMS_TO_TICKS(2000));
          inMenuChinh();
          continue;
        } else {
          state.failedAttempts++;
          int attempts = state.failedAttempts;
          if (state.failedAttempts >= 3) {
            state.isLockedOut      = true;
            state.lockoutStartTime = millis();
            state.inputBuffer      = "";
            xSemaphoreGive(xStateMutex);
            printLCD("SAI MAT KHAU!", "(" + String(attempts) + "/3)");
            blynkNotify("[!!!] He thong bi khoa 3 phut do nhap sai qua 3 lan!");
          } else {
            state.inputBuffer = "";
            xSemaphoreGive(xStateMutex);
            printLCD("SAI MAT KHAU!", "(" + String(attempts) + "/3)");
            blynkNotify("[!] CANH BAO: Sai mat khau lay hang! (" + String(attempts) + "/3)");
            vTaskDelay(pdMS_TO_TICKS(1500));
            printLCD("Nhap mat khau:", "");
          }
          continue;
        }
      }

      else if (mode == 3) {
        if (buf.indexOf(state.masterPass) != -1) {
          state.systemMode  = 4; state.inputBuffer = "";
          printLCD("Nhap MK moi:", "");
          xSemaphoreGive(xStateMutex);
          continue;
        } else {
          printLCD("SAI MAT KHAU!", "Vui long thu lai");
          state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          vTaskDelay(pdMS_TO_TICKS(1500));
          printLCD("Nhap MK cu:", "");
          continue;
        }
      }

      else if (mode == 4) {
        state.masterPass = buf;
        prefs.putString("master", buf);
        state.systemMode  = 0; state.inputBuffer = "";
        xSemaphoreGive(xStateMutex);
        printLCD("DOI MK OK!", "Mat khau da luu");
        blynkNotify("[OK] Da doi mat khau thanh cong.");
        vTaskDelay(pdMS_TO_TICKS(1500));
        inMenuChinh();
        continue;
      }

      else if (mode == 5) {
        if (buf.indexOf(state.masterPass) != -1) {
          state.systemMode  = 6; state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          inMenuQuanLyThe();
          continue;
        } else {
          printLCD("SAI MAT KHAU!", "Vui long thu lai");
          state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          vTaskDelay(pdMS_TO_TICKS(1500));
          printLCD("Nhap MK quan ly:", "");
          continue;
        }
      }

      else if (mode == 8) {
        int idx = buf.toInt() - 1;
        int total = getCardCount(state.savedCards);
        if (idx >= 0 && idx < total) {
          String entry = getEntryAt(state.savedCards, idx);
          String uid   = getUID(entry); String name = getName(entry);
          state.savedCards = removeByUID(state.savedCards, uid);
          prefs.putString("cards2", state.savedCards);
          state.systemMode = 6; state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          printLCD("Da xoa the:", name);
          blynkNotify("[-] Da xoa the [" + String(idx+1) + "]: " + name);
          blynkRequestList();
          vTaskDelay(pdMS_TO_TICKS(1500));
          inMenuQuanLyThe();
          continue;
        } else {
          printLCD("STT sai!", "Thu lai (1-" + String(total) + ")");
          state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          vTaskDelay(pdMS_TO_TICKS(1500));
          printLCD("Nhap STT can xoa:", "");
          continue;
        }
      }

      else if (mode == 9) {
        if (buf.indexOf(state.masterPass) != -1) {
          state.savedCards = "";
          prefs.putString("cards2", "");
          state.systemMode = 6; state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          printLCD("DA XOA TAT CA!", "Danh sach rong");
          blynkNotify("[---] Da xoa TOAN BO danh sach the.");
          blynkRequestList();
          vTaskDelay(pdMS_TO_TICKS(1500));
          inMenuQuanLyThe();
          continue;
        } else {
          printLCD("SAI MAT KHAU!", "Vui long thu lai");
          state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          vTaskDelay(pdMS_TO_TICKS(1500));
          printLCD("MK Xac nhan xoa:", "");
          continue;
        }
      }

      else if (mode == 10) {
        int idx = buf.toInt() - 1;
        int total = getCardCount(state.savedCards);
        if (idx >= 0 && idx < total) {
          state.replaceIdx = idx;
          state.systemMode = 11; state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          printLCD("Quet the MOI", "de thay the");
          blynkNotify("Quet the moi de thay the cho the STT " + String(idx+1));
          continue;
        } else {
          printLCD("STT sai!", "Thu lai (1-" + String(total) + ")");
          state.inputBuffer = "";
          xSemaphoreGive(xStateMutex);
          vTaskDelay(pdMS_TO_TICKS(1500));
          printLCD("Nhap STT de thay:", "");
          continue;
        }
      }
    }

    if (resetMode) {
      state.systemMode = 0; state.inputBuffer = "";
    }
    xSemaphoreGive(xStateMutex);
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ============================================================
//  TASK 4: SERVO — Core 0
// ============================================================
void taskServo(void *pvParam) {
  ServoCmd cmd;
  for (;;) {
    if (xQueueReceive(xServoQueue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE) {
      if (xSemaphoreTake(xServoMutex, pdMS_TO_TICKS(500)) == pdTRUE) {

        // Lấy timeMoCua từ state trước khi dùng
        unsigned long thoiGian = 5000UL; // mặc định 5s nếu không lấy được
        if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
          thoiGian = state.timeMoCua;
          xSemaphoreGive(xStateMutex);
        }

        switch (cmd) {
          case CMD_MO_GIAO:
            servoGiao.write(GOC_MO);
            vTaskDelay(pdMS_TO_TICKS(thoiGian)); 
            servoGiao.write(GOC_DONG);
            break;

          case CMD_MO_LAY:
            servoLay.write(GOC_MO);
            vTaskDelay(pdMS_TO_TICKS(thoiGian)); 
            servoLay.write(GOC_DONG);
            break;

          case CMD_DONG_VACH:
            servoVach.write(GOC_VACH_DONG);
            break;

          case CMD_MO_VACH:
            servoVach.write(GOC_VACH_MO);
            break;
        }
        xSemaphoreGive(xServoMutex);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// ============================================================
//  TASK 5: BLYNK & TIMER — Core 0
// ============================================================
void taskBlynkAndTimer(void *pvParam) {
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      Blynk.run();
    }

    if (xSemaphoreTake(xStateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (state.blynkOTPReady && Blynk.connected()) {
        Blynk.virtualWrite(V10, state.blynkOTP);
        state.blynkOTPReady = false;
        xSemaphoreGive(xStateMutex);
        goto next_cycle;
      }

      if (state.blynkV0Ready && Blynk.connected()) {
        String msg         = state.blynkV0Msg;
        state.blynkV0Ready = false;
        state.blynkV0Msg   = "";
        xSemaphoreGive(xStateMutex);
        Blynk.virtualWrite(V0, msg);
        goto next_cycle;
      }

      if (state.blynkSendList && Blynk.connected()) {
        String cards        = state.savedCards;
        state.blynkSendList = false;
        xSemaphoreGive(xStateMutex);
        blynkInDanhSachThe(cards);
        goto next_cycle;
      }

      if (state.blynkDeleteReady) {
        int idx = state.blynkDeleteIdx;
        state.blynkDeleteReady = false;
        int total = getCardCount(state.savedCards);
        if (idx >= 0 && idx < total) {
          String entry = getEntryAt(state.savedCards, idx);
          String uid   = getUID(entry); String name = getName(entry);
          state.savedCards = removeByUID(state.savedCards, uid);
          prefs.putString("cards2", state.savedCards);
          state.blynkSendList = true;
          state.blynkV0Msg   += "[-App] Da xoa the [" + String(idx+1) + "]: " + name + "\n";
          state.blynkV0Ready  = true;
        } else {
          state.blynkV0Msg  += "[!] STT khong hop le (1-" + String(total) + ")\n";
          state.blynkV0Ready = true;
        }
        xSemaphoreGive(xStateMutex);
        goto next_cycle;
      }

      if (state.dangChoShipper &&
          (millis() - state.thoiGianDongVach > state.timeChoShipper)) {
        state.dangChoShipper = false;
        state.systemMode     = 0;
        state.generatedOTP   = 0;
        state.blynkV0Msg    += "Het thoi gian cho shipper — Mo lai vach ngan.\n";
        state.blynkV0Ready   = true;
        prefs.putBool("shipping", false);
        prefs.putInt("otp", 0);
        xSemaphoreGive(xStateMutex);
        Blynk.virtualWrite(V10, "---");
        ServoCmd cmd = CMD_MO_VACH;
        xQueueSend(xServoQueue, &cmd, 0);
        inMenuChinh();
        goto next_cycle;
      }

      if (state.systemMode >= 2 && state.systemMode != 6 &&
          (millis() - state.lastInteractionTime > state.timeIdle)) {
        state.systemMode  = 0;
        state.inputBuffer = "";
        state.blynkV0Msg += "Tu dong thoat menu do khong hoat dong.\n";
        state.blynkV0Ready = true;
        xSemaphoreGive(xStateMutex);
        inMenuChinh();
        goto next_cycle;
      }

      xSemaphoreGive(xStateMutex);
    }

    next_cycle:
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// ============================================================
//  SETUP
// ============================================================
void setup() {
  Serial.begin(115200);
  delay(300);

  Wire.begin();
  lcd.init();
  lcd.backlight();
  xLcdMutex = xSemaphoreCreateMutex();
  printLCD("He thong Locker", "Dang khoi dong..");

  servoGiao.attach(SERVO_GIAO_PIN); servoGiao.write(GOC_DONG);
  servoLay.attach(SERVO_LAY_PIN);   servoLay.write(GOC_DONG);
  servoVach.attach(SERVO_VACH_PIN); servoVach.write(GOC_MO);

  WiFi.begin(ssid, pass);
  printLCD("Dang ket noi...", "WiFi: " + String(ssid));
  int wifiTry = 0;
  while (WiFi.status() != WL_CONNECTED && wifiTry < 20) {
    delay(500);
    wifiTry++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    printLCD("WiFi OK", WiFi.localIP().toString());
    delay(1000);
    Blynk.config(BLYNK_AUTH_TOKEN);
    Blynk.connect();
  } else {
    printLCD("Khong co WiFi", "Che do ngoai tuyen");
    delay(1500);
  }
  Blynk.virtualWrite(V10, "---"); 

  SPI.begin();
  mfrc522.PCD_Init();
  byte ver = mfrc522.PCD_ReadRegister(MFRC522::VersionReg);
  if (ver == 0x00 || ver == 0xFF) {
    printLCD("LOI PHAN CUNG", "Kiem tra RFID!");
    delay(2000);
  }

  prefs.begin("locker", false);
  state.masterPass       = prefs.getString("master", "123456");
  state.savedCards       = prefs.getString("cards2", "");
  state.timeMoCua        = prefs.getULong("t_mocua",  10000UL);
  state.timeChoShipper   = prefs.getULong("t_ship",   30000UL);
  state.timeIdle         = prefs.getULong("t_idle",   15000UL);

  state.systemMode          = 0;
  state.inputBuffer         = "";
  state.generatedOTP        = 0;
  state.dangChoShipper      = false;
  state.thoiGianDongVach    = 0;
  state.pendingUID          = "";
  state.pendingName         = "";
  state.nameReady           = false;
  state.replaceIdx          = -1;
  state.failedAttempts      = 0;
  state.isLockedOut         = false;
  state.lockoutStartTime    = 0;
  state.lastInteractionTime = millis();
  state.blynkSendList       = false;
  state.blynkV0Msg          = "";
  state.blynkV0Ready        = false;
  state.blynkOTP            = 0;
  state.blynkOTPReady       = false;
  state.blynkSliderV7       = 1;
  state.blynkDeleteIdx      = -1;
  state.blynkDeleteReady    = false;
  state.isFrozen            = false;

  bool wasShipping = prefs.getBool("shipping", false);
  bool wasFrozen   = prefs.getBool("frozen", false);
  if (wasFrozen) {
    state.isFrozen = true;
    printLCD("HE THONG", "TAM KHOA (KPhuc)");
    delay(1500);
  }
  if (wasShipping) {
    int savedOTP = prefs.getInt("otp", 0);
    if (savedOTP != 0) {
      state.generatedOTP     = savedOTP;
      state.blynkOTP         = savedOTP;
      state.blynkOTPReady    = true;
      state.dangChoShipper   = true;
      state.thoiGianDongVach = millis();
      state.systemMode       = 1;
      printLCD("Khoi phuc OTP", "Dang cho shipper");
      delay(1500);
    } else {
      prefs.putBool("shipping", false);
    }
  }

  xStateMutex = xSemaphoreCreateMutex();
  xSpiMutex   = xSemaphoreCreateMutex();
  xServoMutex = xSemaphoreCreateMutex();
  xKeyQueue   = xQueueCreate(10, sizeof(char));
  xServoQueue = xQueueCreate(10, sizeof(ServoCmd));

  xTaskCreatePinnedToCore(taskKeypad, "Keypad", 2048, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(taskRFID,   "RFID",   4096, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(taskLogic,  "Logic",  4096, NULL, 3, NULL, 1);
  xTaskCreatePinnedToCore(taskServo,         "Servo",     2048, NULL, 3, NULL, 0);
  xTaskCreatePinnedToCore(taskBlynkAndTimer, "BlynkTimer",8192, NULL, 1, NULL, 0);

  if (state.dangChoShipper) {
    delay(200);
    ServoCmd recoverCmd = CMD_DONG_VACH;
    xQueueSend(xServoQueue, &recoverCmd, 0);
  }

  inMenuChinh();
}

void loop() { 
  vTaskDelay(pdMS_TO_TICKS(1000));
}
