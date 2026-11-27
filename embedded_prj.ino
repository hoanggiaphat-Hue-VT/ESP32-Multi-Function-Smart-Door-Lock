/* Smart Lock ESP32 - Full feature (RFID + Fingerprint + Keypad + Servo + OLED)
   - Tối đa 20 user (slot 1..20).
   - Mỗi user có:
       + UID thẻ RFID (0..10 byte, uidLen = 0 nếu chưa có thẻ)
       + ID vân tay (0 = chưa có vân tay)
   - Lưu vĩnh viễn (MASTER_PIN, ADMIN_PIN, users[]) bằng Preferences của ESP32.

   MENU ADMIN qua keypad:
     - Nhấn A (ở trạng thái thường) -> nhập ADMIN PIN -> vào chế độ Admin
     - Trong Admin:
         A = Add user (chọn slot 01-20) -> A=Card, B=Finger
         B = Delete user (chọn slot 01-20) -> xóa all / card / FP
         C = Đổi MASTER PIN (nhập 2 lần để xác nhận)
         D = Đổi ADMIN PIN (nhập 2 lần để xác nhận)

   PHẦN CỨNG:
     - ESP32
     - OLED SSD1306 I2C (addr 0x3C)
     - Keypad I2C (PCF8574, addr 0x20)
     - RC522 RFID: SS=5, RST=4, SPI: SCK=18, MISO=19, MOSI=23
     - Cảm biến vân tay AS608: UART2 (RX=16, TX=17)
     - Servo SG90 điều khiển chốt cửa: SERVO_PIN = 13

   Watchdog Timer:
     - Dùng Task Watchdog của ESP32, timeout = 10 giây.
     - Mỗi vòng loop + các đoạn chờ lâu đều gọi esp_task_wdt_reset().

   Idle animation:
     - Khi hệ thống rảnh (không admin, không gõ PIN) sẽ vẽ thanh trắng chạy qua lại ở dòng dưới cùng.
*/

#include <Wire.h>                     // I2C (OLED, Keypad)
#include <I2CKeyPad.h>                // Keypad I2C (Rob Tillaart)
#include <Adafruit_GFX.h>             // Core đồ họa cho OLED
#include <Adafruit_SSD1306.h>         // Driver SSD1306
#include <SPI.h>                      // SPI (RFID)
#include <MFRC522.h>                  // RFID RC522
#include <Adafruit_Fingerprint.h>     // Cảm biến vân tay AS608
#include <Preferences.h>              // Lưu dữ liệu flash (ESP32)
#include <ESP32Servo.h>               // Servo cho ESP32
#include "esp_task_wdt.h"             // Task Watchdog cho ESP32

/* ============================= CẤU HÌNH WATCHDOG ============================= */
// Timeout 10 giây (tính bằng mili giây)
#define WDT_TIMEOUT_MS 10000

// Cấu hình Task WDT (API mới của ESP-IDF / Arduino core 3.x)
esp_task_wdt_config_t wdt_config = {
  .timeout_ms     = WDT_TIMEOUT_MS,  // thời gian timeout
  .idle_core_mask = 0,               // không theo dõi idle task core nào
  .trigger_panic  = true             // hết thời gian -> panic + reset
};

/* ============================= CẤU HÌNH CHÂN ============================= */

// I2C
#define I2C_SDA      21
#define I2C_SCL      22
#define KEYPAD_ADDR  0x20  // địa chỉ I2C keypad

// OLED
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64

// RFID RC522
#define RFID_SS_PIN   5
#define RFID_RST_PIN  4

// Cảm biến vân tay AS608 (UART2)
#define FP_RX 16
#define FP_TX 17

// Servo SG90
#define SERVO_PIN        13          // chân PWM điều khiển SG90
#define LOCK_ANGLE       100         // góc ĐÓNG chốt (tùy cơ khí)
#define UNLOCK_ANGLE     20          // góc MỞ chốt
#define LOCK_DURATION_MS 2500        // thời gian mở trước khi tự khóa (ms)

/* ============================= ĐỐI TƯỢNG PHẦN CỨNG ============================= */

Servo lockServo;  // Servo chốt cửa

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
I2CKeyPad keypad(KEYPAD_ADDR);
MFRC522 mfrc522(RFID_SS_PIN, RFID_RST_PIN);
HardwareSerial FingerSerial(2);
Adafruit_Fingerprint finger = Adafruit_Fingerprint(&FingerSerial);
Preferences prefs;

/* ============================= BIẾN TRẠNG THÁI HỆ THỐNG ============================= */

bool oledOk   = false;   // OLED khởi tạo OK?
bool keypadOk = false;   // Keypad khởi tạo OK?
bool rfidOk   = false;   // RFID khởi tạo OK?
bool fpOk     = false;   // Fingerprint khởi tạo OK?

// Quản lý thời gian hoạt động để auto reset màn hình
unsigned long lastActivity     = 0;
const unsigned long DISPLAY_TIMEOUT = 4000;  // 4 giây không hoạt động -> có thể đưa về "Ready"

// Chống dội phím keypad
unsigned long lastKeyTime = 0;
const unsigned long KEY_DELAY = 250; // ms

// PIN mặc định (có thể đổi trong Admin)
String MASTER_PIN = "123456";  // PIN mở khóa
String ADMIN_PIN  = "654321";  // PIN vào menu Admin

// Buffer nhập PIN thường (người dùng nhập để mở khóa)
String normalPinBuf = "";

/* ============================= QUẢN LÝ USER ============================= */

#define MAX_USERS 20   // 20 user: slot 0..19 tương ứng User 1..20

struct User {
  uint8_t uidLen;      // độ dài UID (0 = chưa có thẻ)
  uint8_t uid[10];     // tối đa 10 byte UID
  uint8_t fpID;        // ID vân tay (0 = chưa có vân tay)
};

User users[MAX_USERS]; // mảng lưu toàn bộ user

// Tên namespace cho Preferences
const char *NS = "smartlock_v2";

/* ============================= TRẠNG THÁI ADMIN ============================= */

bool adminPending = false;  // đã nhấn A, đang chờ nhập Admin PIN
bool adminActive  = false;  // đã vào menu Admin
char adminCmd     = '\0';   // lệnh admin đang chọn: A, B, C, D
String pinBuffer  = "";     // buffer nhập Admin PIN

// Quản lý timeout khi đang ở chế độ admin
unsigned long adminLastAction = 0;             // lần cuối có thao tác trong admin
const unsigned long ADMIN_TIMEOUT = 15000;     // 15s không bấm phím -> thoát admin

/* ============================= COOLDOWN VÂN TAY & RFID ============================= */

// Giới hạn spam mở khóa bằng vân tay
unsigned long lastFPGrant = 0;
const unsigned long FP_GRANT_COOLDOWN = 2000; // ms

// Cooldown khi từ chối (deny) vân tay / thẻ sai
unsigned long lastFPDeny   = 0;
const unsigned long FP_DENY_COOLDOWN   = 1500; // ms
unsigned long lastRFIDDeny = 0;
const unsigned long RFID_DENY_COOLDOWN = 800;  // ms

/* ============================= BẢN ĐỒ PHÍM KEYPAD ============================= */

const byte ROWS = 4;
const byte COLS = 4;
char KEYS[ROWS][COLS] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};

/* ============================= IDLE ANIMATION ============================= */
// Thanh trắng chạy qua lại ở dòng dưới cùng khi rảnh
uint8_t animX = 0;                          // vị trí ngang của thanh
bool animDir = true;                        // true = sang phải, false = sang trái
unsigned long lastAnimTime = 0;             // lần cuối update frame
const unsigned long ANIM_INTERVAL = 80;     // thời gian giữa 2 frame (ms)

/* ============================= HÀM HIỂN THỊ OLED ============================= */
// l1..l4 là tối đa 4 dòng text
void oled_show(const char* l1,
               const char* l2 = "",
               const char* l3 = "",
               const char* l4 = "") {
  if (!oledOk) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0,0);
  display.println(l1);
  if (strlen(l2)) display.println(l2);
  if (strlen(l3)) display.println(l3);
  if (strlen(l4)) display.println(l4);
  display.display();
  lastActivity = millis();  // cập nhật thời gian hoạt động gần nhất
}

// Vẽ thanh chạy qua lại ở dòng dưới cùng (không clear toàn bộ màn hình)
void drawIdleAnim() {
  if (!oledOk) return;

  // Giới hạn tốc độ animation
  if (millis() - lastAnimTime < ANIM_INTERVAL) return;
  lastAnimTime = millis();

  // Vùng animation: phần dưới cùng của màn hình (y ~ 56..63)
  // Xóa vùng cũ
  display.fillRect(0, 56, 128, 8, SSD1306_BLACK);

  // Vẽ 1 “cục” 16x6 trắng chạy qua lại
  display.fillRect(animX, 57, 16, 6, SSD1306_WHITE);
  display.display();

  // Cập nhật vị trí cho frame tiếp theo
  if (animDir) {
    if (animX < 128 - 16 - 4) {
      animX += 4;    // bước nhảy
    } else {
      animDir = false;
    }
  } else {
    if (animX > 4) {
      animX -= 4;
    } else {
      animDir = true;
    }
  }
}

/* ============================= HÀM PHỤ CHO SERVO ============================= */

// Khởi tạo servo, đưa về trạng thái khóa
void servoInit() {
  lockServo.attach(SERVO_PIN);
  delay(200);
  lockServo.write(LOCK_ANGLE); // chốt ở vị trí khóa
  delay(300);
}

// Mở chốt một thời gian rồi tự đóng lại (BLOCKING có reset WDT)
void servoUnlockAndAutoRelock() {
  lockServo.write(UNLOCK_ANGLE);   // mở chốt
  unsigned long t0 = millis();
  while (millis() - t0 < LOCK_DURATION_MS) {
    esp_task_wdt_reset();          // cho watchdog ăn trong lúc chờ
    delay(10);
  }
  lockServo.write(LOCK_ANGLE);     // đóng chốt lại
}

// Rung nhẹ servo để báo hiệu "từ chối truy cập"
void servoDenyPulse() {
  int a = LOCK_ANGLE;
  lockServo.write(a);
  delay(120);
  lockServo.write(a - 8); // rung nhẹ
  delay(120);
  lockServo.write(a);
}

/* ============================= LƯU / ĐỌC PREFERENCES ============================= */

// Lưu toàn bộ MASTER_PIN, ADMIN_PIN, users[] xuống flash
void saveAllPrefs() {
  prefs.begin(NS, false);   // false = read/write
  prefs.putString("master_pin", MASTER_PIN);
  prefs.putString("admin_pin",  ADMIN_PIN);
  prefs.putBytes("users", users, sizeof(users));
  prefs.end();
}

// Đọc dữ liệu từ flash, nếu chưa có thì khởi tạo mảng rỗng
void loadAllPrefs() {
  prefs.begin(NS, true);  // true = read-only
  MASTER_PIN = prefs.getString("master_pin", MASTER_PIN);
  ADMIN_PIN  = prefs.getString("admin_pin",  ADMIN_PIN);
  size_t sz = prefs.getBytesLength("users");
  if (sz == sizeof(users)) {
    // có dữ liệu đúng kích thước -> đọc users
    prefs.getBytes("users", users, sizeof(users));
  } else {
    // chưa có hoặc sai -> reset mảng users
    for (int i=0; i<MAX_USERS; i++) {
      users[i].uidLen = 0;
      users[i].fpID   = 0;
      memset(users[i].uid, 0, 10);
    }
    saveAllPrefs();
  }
  prefs.end();
}

/* ============================= XỬ LÝ UID RFID ============================= */

// So sánh 2 UID theo độ dài
bool uidEquals(const uint8_t *a, const uint8_t *b, uint8_t len) {
  for (uint8_t i=0; i<len; i++)
    if (a[i] != b[i]) return false;
  return true;
}

// Gán UID cho user index (0..MAX_USERS-1)
bool addUIDToUser(int userIndex, const uint8_t *uid, uint8_t len) {
  if (userIndex < 0 || userIndex >= MAX_USERS) return false;
  if (len > 10) return false;
  users[userIndex].uidLen = len;
  memcpy(users[userIndex].uid, uid, len);
  saveAllPrefs();
  return true;
}

// Xóa UID của user (coi như không còn thẻ)
bool deleteUIDOfUser(int userIndex) {
  if (userIndex < 0 || userIndex >= MAX_USERS) return false;
  users[userIndex].uidLen = 0;
  memset(users[userIndex].uid, 0, 10);
  saveAllPrefs();
  return true;
}

// Tìm user có UID trùng, trả về index (0..MAX_USERS-1) hoặc -1 nếu không có
int findUserByUID(const uint8_t *uid, uint8_t len) {
  for (int i=0; i<MAX_USERS; i++) {
    if (users[i].uidLen == len && uidEquals(users[i].uid, uid, len))
      return i;
  }
  return -1;
}

/* ============================= HỖ TRỢ VÂN TAY ============================= */

// Tìm ID vân tay trống để gán (1..127), 0 là invalid
int getNextFreeFPID() {
  bool used[128] = {0};
  for (int i=0; i<MAX_USERS; i++) {
    if (users[i].fpID > 0 && users[i].fpID < 128)
      used[users[i].fpID] = true;
  }
  for (int id=1; id<=127; id++) {
    if (!used[id]) return id;
  }
  return -1;  // full
}

// Xóa ID vân tay trong struct user, không đụng tới module
void deleteFPIDFromUser(int userIndex) {
  if (userIndex < 0 || userIndex >= MAX_USERS) return;
  users[userIndex].fpID = 0;
  saveAllPrefs();
}

// Enroll vân tay cho user (index), lưu vào AS608 và users[]
bool enrollFingerForUser(int userIndex) {
  if (!fpOk) {
    oled_show("FP not ready");
    Serial.println("FP not ready");
    return false;
  }
  int freeId = getNextFreeFPID();
  if (freeId < 1) {
    oled_show("No FP IDs");
    return false;
  }

  oled_show(("Registering U" + String(userIndex+1)).c_str(),
            ("FP ID: " + String(freeId)).c_str());
  Serial.printf("Enroll start user %d -> fpID %d\n", userIndex+1, freeId);

  uint8_t p = 0;

  // Lần 1
  oled_show(("User " + String(userIndex+1) + ": Place finger").c_str());
  while ((p = finger.getImage()) != FINGERPRINT_OK) {
    esp_task_wdt_reset();   // tránh WDT khi chờ người dùng
    if (p == FINGERPRINT_NOFINGER) {
      delay(120);
    } else {
      Serial.printf("getImage err %d\n", p);
      oled_show("Scan err");
      return false;
    }
  }
  if (finger.image2Tz(1) != FINGERPRINT_OK) {
    oled_show("Convert err");
    Serial.println("image2Tz(1) failed");
    return false;
  }

  // Nhấc tay
  oled_show(("User " + String(userIndex+1) + ": Remove").c_str());
  delay(1200);

  // Lần 2
  oled_show(("User " + String(userIndex+1) + ": Place again").c_str());
  while ((p = finger.getImage()) != FINGERPRINT_OK) {
    esp_task_wdt_reset();
    if (p == FINGERPRINT_NOFINGER) {
      delay(120);
    } else {
      Serial.printf("getImage err2 %d\n", p);
      oled_show("Scan err");
      return false;
    }
  }
  if (finger.image2Tz(2) != FINGERPRINT_OK) {
    oled_show("Convert err2");
    Serial.println("image2Tz(2) failed");
    return false;
  }

  // So khớp 2 lần
  if (finger.createModel() != FINGERPRINT_OK) {
    oled_show("No match");
    Serial.println("createModel failed");
    return false;
  }

  // Lưu mẫu vào flash AS608
  if (finger.storeModel(freeId) == FINGERPRINT_OK) {
    users[userIndex].fpID = freeId;
    saveAllPrefs();
    oled_show("Enroll success!");
    Serial.printf("Stored FP %d for user %d\n", freeId, userIndex+1);
    return true;
  } else {
    oled_show("Store failed");
    Serial.println("storeModel failed");
    return false;
  }
}

// Xóa vân tay của user (cả trong module và struct)
bool deleteFPForUser(int userIndex) {
  if (!fpOk) {
    oled_show("FP not ready");
    return false;
  }
  if (userIndex < 0 || userIndex >= MAX_USERS) return false;
  uint8_t id = users[userIndex].fpID;
  if (id == 0) {
    oled_show("No FP for user");
    return false;
  }
  uint8_t r = finger.deleteModel(id);
  if (r == FINGERPRINT_OK) {
    users[userIndex].fpID = 0;
    saveAllPrefs();
    oled_show("FP deleted");
    Serial.printf("Deleted FP id %d for user %d\n", id, userIndex+1);
    return true;
  } else {
    oled_show("Delete fail");
    Serial.printf("Delete error %d\n", r);
    return false;
  }
}

/* ============================= HÀM NHẬP SỐ USER TỪ KEYPAD ============================= */
// Chờ nhập digits chữ số (thường là 2), trả về index user (0..MAX_USERS-1) hoặc -1 nếu lỗi
int waitForUserNumber(int digits = 2) {
  String s = "";
  unsigned long start = millis();
  while ((int)s.length() < digits) {
    esp_task_wdt_reset();   // tránh watchdog khi chờ người dùng
    byte k = keypad.getKey();
    if (k != I2C_KEYPAD_NOKEY) {
      char c = KEYS[k/4][k%4];
      if (c >= '0' && c <= '9') {
        s += c;
        oled_show("Enter user", s.c_str());
        delay(200); // feedback
      }
      // bỏ qua phím khác
    }
    if (millis() - start > 15000) return -1; // timeout 15s
  }
  int val = s.toInt();
  if (val < 1 || val > MAX_USERS) return -1;
  return val - 1;
}

/* ============================= HÀM ĐỌC 1 PHÍM (DEBOUNCED) ============================= */
// Đọc một phím từ keypad, chờ nhả phím, có timeout (ms). Nếu hết thời gian -> trả '\0'
char waitKey(unsigned long timeoutMs = 0) {
  static byte prev = I2C_KEYPAD_NOKEY;
  unsigned long start = millis();

  while (true) {
    esp_task_wdt_reset();
    byte k = keypad.getKey();

    if (k != I2C_KEYPAD_NOKEY && k != prev) {
      if (millis() - lastKeyTime >= KEY_DELAY) {
        lastKeyTime = millis();
        prev = k;
        char c = KEYS[k/4][k%4];
        // Chờ nhả phím
        while (true) {
          esp_task_wdt_reset();
          if (keypad.getKey() == I2C_KEYPAD_NOKEY) break;
          delay(5);
        }
        prev = I2C_KEYPAD_NOKEY;
        return c;
      }
    }

    if (k == I2C_KEYPAD_NOKEY) {
      prev = I2C_KEYPAD_NOKEY;
    }

    if (timeoutMs > 0 && (millis() - start > timeoutMs)) return '\0';
    delay(5);
  }
}

/* ============================= HÀM NHẬP DÃY SỐ CÓ CHỐNG DỘI + BACKSPACE (*) ============================= */
// needed: số chữ số cần nhập
// promptLine1, promptLine2: nội dung gợi ý
String readDigitsDebounced(uint8_t needed,
                           const char* promptLine1,
                           const char* promptLine2 = "") {
  String s = "";
  oled_show(promptLine1, promptLine2, s.c_str());
  while (s.length() < needed) {
    esp_task_wdt_reset();
    char c = waitKey(0);   // chờ phím, không timeout
    if (c >= '0' && c <= '9') {
      s += c;
      oled_show(promptLine1, promptLine2, s.c_str());
    } else if (c == '*' && s.length() > 0) {
      // backspace
      s.remove(s.length() - 1);
      oled_show(promptLine1, promptLine2, s.c_str());
    }
    // các phím khác bỏ qua
  }
  return s;
}

/* ============================= KHAI BÁO TRƯỚC HÀM GRANT / DENY ============================= */

void accessGranted();
void accessDenied();

/* ============================= XỬ LÝ PHÍM TỪ KEYPAD ============================= */

void handleKeypad() {
  if (!keypadOk) return;

  byte k = keypad.getKey();
  if (k == I2C_KEYPAD_NOKEY) return;
  if (millis() - lastKeyTime < KEY_DELAY) return;   // chống dội cơ bản

  lastKeyTime = millis();

  char keyChar = KEYS[k/4][k%4];
  Serial.printf("Key pressed: %c\n", keyChar);

  // Bất kỳ phím nào được nhấn (khi đã vào Admin) đều reset adminLastAction
  if (adminPending || adminActive)
    adminLastAction = millis();

  /* ---------- 1. Nhấn A từ trạng thái thường -> chờ nhập ADMIN PIN ---------- */
  if (!adminPending && !adminActive && keyChar == 'A') {
    adminPending = true;
    pinBuffer = "";
    adminLastAction = millis();  // bắt đầu đếm thời gian cho admin
    oled_show("Admin pending", "Enter admin PIN");
    return;
  }

  /* ---------- 2. Đang chờ nhập Admin PIN ---------- */
  if (adminPending) {
    if (keyChar == '*') {
      // Xóa buffer
      pinBuffer = "";
      oled_show("Cleared");
      return;
    }
    if (keyChar == '#') {
      // Kết thúc nhập, so sánh với ADMIN_PIN
      if (pinBuffer == ADMIN_PIN) {
        adminActive = true;
        adminPending = false;
        adminCmd = '\0';
        adminLastAction = millis();
        oled_show("Admin Active", "A:Add B:Del", "C:Chg PIN D:Chg Admin");
      } else {
        oled_show("Wrong Admin PIN");
        adminPending = false;
        pinBuffer = "";
      }
      return;
    }
    if (keyChar >= '0' && keyChar <= '9') {
      if (pinBuffer.length() < 6)
        pinBuffer += keyChar;
      oled_show("Enter admin PIN", pinBuffer.c_str());
    }
    return;
  }

  /* ---------- 3. Đang ở trong Admin menu ---------- */
  if (adminActive) {
    // Chưa chọn lệnh chính (A/B/C/D)
    if (adminCmd == '\0') {
      if (keyChar == 'A' || keyChar == 'B' || keyChar == 'C' || keyChar == 'D') {
        adminCmd = keyChar;
        if (adminCmd == 'A') {
          oled_show("Add user", "Enter user (01-20)");
        } else if (adminCmd == 'B') {
          oled_show("Delete user", "Enter user (01-20)");
        } else if (adminCmd == 'C') {
          // Đổi MASTER PIN
          oled_show("Change MASTER PIN", "Enter new 6 digits");
          String p1 = readDigitsDebounced(6, "Change MASTER PIN", "New:");
          delay(300);
          oled_show("Confirm new PIN", "Enter again");
          String p2 = readDigitsDebounced(6, "Confirm PIN", "Again:");
          if (p1 == p2) {
            MASTER_PIN = p1;
            saveAllPrefs();
            oled_show("MASTER PIN set");
          } else {
            oled_show("PIN mismatch");
          }
          adminCmd = '\0';
          adminActive = false;
          return;
        } else if (adminCmd == 'D') {
          // Đổi ADMIN PIN
          oled_show("Change ADMIN PIN", "Enter new 6 digits");
          String a1 = readDigitsDebounced(6, "Change ADMIN PIN", "New:");
          delay(300);
          oled_show("Confirm Admin PIN", "Enter again");
          String a2 = readDigitsDebounced(6, "Confirm Admin", "Again:");
          if (a1 == a2) {
            ADMIN_PIN = a1;
            saveAllPrefs();
            oled_show("ADMIN PIN set");
          } else {
            oled_show("PIN mismatch");
          }
          adminCmd = '\0';
          adminActive = false;
          return;
        }
      }
      return;
    }

    // Nếu adminCmd là 'A' -> thêm user
    if (adminCmd == 'A') {
      int idx = waitForUserNumber(2);   // nhập 2 chữ số user
      if (idx < 0) {
        oled_show("Invalid user");
        adminCmd = '\0';
        adminActive = false;
        return;
      }
      oled_show(("User " + String(idx+1) + " selected").c_str(),
                "A=Card B=Finger");

      // Chờ chọn A/B
      char sub = '\0';
      unsigned long t0 = millis();
      while (millis() - t0 < 15000) {   // 15s
        esp_task_wdt_reset();
        byte kk = keypad.getKey();
        if (kk != I2C_KEYPAD_NOKEY) {
          char c = KEYS[kk/4][kk%4];
          if (c == 'A' || c == 'B') {
            sub = c;
            break;
          }
        }
        delay(50);
      }

      if (sub == 'A') {
        // Thêm thẻ RFID cho user
        oled_show("Add Card", ("Present card U" + String(idx+1)).c_str());
        bool got = false;
        unsigned long start = millis();
        while (millis() - start < 15000) { // 15s chờ quét thẻ
          esp_task_wdt_reset();
          if (mfrc522.PICC_IsNewCardPresent()) {
            if (!mfrc522.PICC_ReadCardSerial()) continue;
            uint8_t len = mfrc522.uid.size;
            uint8_t buf[10];
            for (uint8_t i=0; i<len; i++)
              buf[i] = mfrc522.uid.uidByte[i];
            addUIDToUser(idx, buf, len);
            oled_show("Card added", ("User " + String(idx+1)).c_str());
            Serial.printf("User %d card added\n", idx+1);
            mfrc522.PICC_HaltA();
            mfrc522.PCD_StopCrypto1();
            got = true;
            break;
          }
          delay(50);
        }
        if (!got) oled_show("Card add timeout");
      } else if (sub == 'B') {
        // Thêm vân tay cho user
        oled_show("Add Finger", ("Register U" + String(idx+1)).c_str());
        bool ok = enrollFingerForUser(idx);
        if (ok) oled_show("User added (FP)");
        else    oled_show("Enroll fail");
      } else {
        oled_show("No selection");
      }

      adminCmd = '\0';
      adminActive = false;
      return;
    }

    // Nếu adminCmd là 'B' -> xóa user / thẻ / vân tay
    if (adminCmd == 'B') {
      int idx = waitForUserNumber(2);
      if (idx < 0) {
        oled_show("Invalid user");
        adminCmd = '\0';
        adminActive = false;
        return;
      }

      String info = "User " + String(idx+1);
      if (users[idx].uidLen > 0) info += " Card";
      if (users[idx].fpID  > 0) info += " FP";

      oled_show(info.c_str(), "A:All B:Card C:FP");

      char choice = '\0';
      unsigned long t0 = millis();
      while (millis() - t0 < 15000) {
        esp_task_wdt_reset();
        byte kk = keypad.getKey();
        if (kk != I2C_KEYPAD_NOKEY) {
          char c = KEYS[kk/4][kk%4];
          if (c == 'A' || c == 'B' || c == 'C') {
            choice = c;
            break;
          }
        }
        delay(50);
      }

      if (choice == 'A') {
        deleteUIDOfUser(idx);
        if (users[idx].fpID > 0) {
          finger.deleteModel(users[idx].fpID);
          users[idx].fpID = 0;
        }
        saveAllPrefs();
        oled_show("User deleted", ("Slot " + String(idx+1)).c_str());
      } else if (choice == 'B') {
        deleteUIDOfUser(idx);
        oled_show("Card deleted", ("Slot " + String(idx+1)).c_str());
      } else if (choice == 'C') {
        if (users[idx].fpID > 0) {
          deleteFPForUser(idx);
        } else {
          oled_show("No FP for user");
        }
      } else {
        oled_show("No action");
      }

      adminCmd = '\0';
      adminActive = false;
      return;
    }

    // Các trường hợp khác đã xử lý ở trên
    return;
  }

  /* ---------- 4. Flow bình thường (không ở Admin) -> nhập PIN mở khóa ---------- */

  if (!adminActive) {
    if (keyChar == '*') {
      // Xóa buffer PIN
      normalPinBuf = "";
      oled_show("Cleared");
      return;
    }
    if (keyChar >= '0' && keyChar <= '9') {
      // Nhập PIN (tối đa 6 số)
      if (normalPinBuf.length() < 6)
        normalPinBuf += keyChar;
      oled_show("Enter PIN", normalPinBuf.c_str());
      return;
    }
    if (keyChar == '#') {
      // Kết thúc nhập PIN
      if (normalPinBuf == MASTER_PIN) {
        accessGranted();
      } else {
        accessDenied();
      }
      normalPinBuf = "";
      return;
    }
  }
}

/* ============================= XỬ LÝ RFID (MỞ KHÓA / DENY) ============================= */

void handleRFID() {
  if (!rfidOk) return;
  if (!mfrc522.PICC_IsNewCardPresent()) return;
  if (!mfrc522.PICC_ReadCardSerial())   return;

  uint8_t len = mfrc522.uid.size;
  uint8_t buf[10];
  for (uint8_t i=0; i<len; i++)
    buf[i] = mfrc522.uid.uidByte[i];

  Serial.print("Card scanned: ");
  for (uint8_t i=0; i<len; i++) Serial.printf("%02X ", buf[i]);
  Serial.println();

  int uidUser = findUserByUID(buf, len);
  if (uidUser >= 0) {
    Serial.printf("UID matches user %d\n", uidUser+1);
    accessGranted();
    mfrc522.PICC_HaltA();
    mfrc522.PCD_StopCrypto1();
    return;
  }

  // Thẻ không thuộc user nào -> từ chối (có cooldown để tránh spam)
  if (millis() - lastRFIDDeny > RFID_DENY_COOLDOWN) {
    Serial.println("Unknown card -> ACCESS DENIED");
    accessDenied();
    lastRFIDDeny = millis();
  }

  mfrc522.PICC_HaltA();
  mfrc522.PCD_StopCrypto1();
}

/* ============================= XỬ LÝ VÂN TAY ĐỂ MỞ KHÓA ============================= */

void handleFingerprintUnlock() {
  if (!fpOk) return;
  if (adminActive) return;   // đang admin thì không xử lý vân tay

  uint8_t p = finger.getImage();
  if (p == FINGERPRINT_NOFINGER) return;
  if (p != FINGERPRINT_OK) {
    Serial.printf("FP getImage err %d\n", p);
    return;
  }
  if (finger.image2Tz() != FINGERPRINT_OK) {
    Serial.println("image2Tz fail");
    return;
  }

  if (finger.fingerFastSearch() == FINGERPRINT_OK) {
    uint8_t fid = finger.fingerID;
    for (int i=0; i<MAX_USERS; i++) {
      if (users[i].fpID == fid) {
        if (millis() - lastFPGrant > FP_GRANT_COOLDOWN) {
          Serial.printf("FP user %d matched (id %d)\n", i+1, fid);
          accessGranted();
          lastFPGrant = millis();
          // Chờ nhấc tay khỏi cảm biến
          while (finger.getImage() != FINGERPRINT_NOFINGER) {
            esp_task_wdt_reset();
            delay(10);
          }
        }
        return;
      }
    }
    // Có mẫu trong module nhưng chưa gán cho user nào
    if (millis() - lastFPDeny > FP_DENY_COOLDOWN) {
      Serial.println("FP matched but not assigned -> ACCESS DENIED");
      accessDenied();
      lastFPDeny = millis();
    }
    while (finger.getImage() != FINGERPRINT_NOFINGER) {
      esp_task_wdt_reset();
      delay(10);
    }
    return;
  } else {
    // Không tìm thấy mẫu trùng
    if (millis() - lastFPDeny > FP_DENY_COOLDOWN) {
      Serial.println("No FP match -> ACCESS DENIED");
      accessDenied();
      lastFPDeny = millis();
    }
    while (finger.getImage() != FINGERPRINT_NOFINGER) {
      esp_task_wdt_reset();
      delay(10);
    }
    return;
  }
}

/* ============================= KHỞI TẠO TOÀN BỘ PHẦN CỨNG ============================= */

void initAll() {
  // OLED
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED init fail");
    oledOk = false;
  } else {
    oledOk = true;
    oled_show("OLED OK");
  }

  // Keypad I2C
  if (!keypad.begin()) {
    Serial.println("Keypad fail");
    keypadOk = false;
  } else {
    keypadOk = true;
    oled_show("Keypad OK");
  }

  // RFID RC522
  SPI.begin(18, 19, 23, RFID_SS_PIN);   // SCK=18, MISO=19, MOSI=23
  mfrc522.PCD_Init();
  rfidOk = true;
  oled_show("RFID OK");

  // Cảm biến vân tay AS608
  FingerSerial.begin(57600, SERIAL_8N1, FP_RX, FP_TX);
  finger.begin(57600);
  delay(100);
  if (finger.verifyPassword()) {
    fpOk = true;
    oled_show("AS608 OK");
    Serial.println("AS608 ok");
  } else {
    fpOk = false;
    oled_show("AS608 fail");
    Serial.println("AS608 fail");
  }
}

/* ============================= HÀM XỬ LÝ KHI ĐƯỢC CẤP QUYỀN ============================= */

void accessGranted() {
  Serial.println("ACCESS GRANTED");
  oled_show("ACCESS GRANTED");
  // Mở chốt bằng servo rồi tự khóa lại
  servoUnlockAndAutoRelock();
  delay(1500);
  oled_show("Ready");
}

/* ============================= HÀM XỬ LÝ KHI BỊ TỪ CHỐI ============================= */

void accessDenied() {
  Serial.println("ACCESS DENIED");
  oled_show("ACCESS DENIED");
  // Rung servo để báo
  servoDenyPulse();
  delay(1200);
  oled_show("Ready");
}

/* ============================= SETUP ============================= */

void setup() {
  Serial.begin(115200);
  Wire.begin(I2C_SDA, I2C_SCL);

  oled_show("System starting");
  initAll();
  loadAllPrefs();

  // Khởi tạo servo chốt
  servoInit();

  // ====== KHỞI ĐỘNG WATCHDOG TIMER (API mới) ======
  // Nếu TWDT đã được init mặc định, deinit trước rồi init lại theo config của mình
  esp_task_wdt_deinit();
  esp_task_wdt_init(&wdt_config);  // truyền &wdt_config, KHÔNG truyền số nguyên
  esp_task_wdt_add(NULL);          // đăng ký task hiện tại (loopTask) với WDT
  // =================================================

  oled_show("Ready", "Use Keypad/RFID/FP");
  Serial.println("System ready");
}

/* ============================= LOOP CHÍNH ============================= */

void loop() {
  // Cho watchdog ăn ngay đầu mỗi vòng lặp
  esp_task_wdt_reset();

  // Xử lý phím từ keypad (Admin + nhập PIN)
  handleKeypad();

  // Xử lý quét thẻ RFID
  handleRFID();

  // Xử lý vân tay để mở khóa
  handleFingerprintUnlock();

  // ================== AUTO THOÁT ADMIN NẾU KHÔNG HOẠT ĐỘNG ==================
  if ((adminPending || adminActive) &&
      (millis() - adminLastAction > ADMIN_TIMEOUT)) {
    // Hết thời gian trong chế độ admin -> thoát
    adminPending = false;
    adminActive  = false;
    adminCmd     = '\0';
    pinBuffer    = "";
    normalPinBuf = "";
    oled_show("Admin timeout", "Returning...");
    delay(1200);
    oled_show("Ready", "Use Keypad/RFID/FP");
  }

  // ================== AUTO RESET MÀN HÌNH VỀ "READY" KHI NHÀN RỖI ==================
  bool isTypingNormalPIN = (normalPinBuf.length() > 0);
  bool inSensitiveState  = adminPending || adminActive || isTypingNormalPIN;

  if (oledOk &&
      !inSensitiveState &&
      (millis() - lastActivity > DISPLAY_TIMEOUT)) {
    oled_show("Ready", "Use Keypad/RFID/FP");
  }

  // ================== HÌNH ĐỘNG KHI RẢNH ==================
  // Chỉ chạy animation khi không ở admin và không đang gõ PIN
  if (oledOk && !inSensitiveState) {
    drawIdleAnim();
  }

  delay(50);  // giảm tốc độ vòng lặp, tránh chiếm CPU 100%
}
