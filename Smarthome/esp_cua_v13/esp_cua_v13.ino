// ============================================================
// ESP32 CỬA v14 — Nô lệ cho Nhà Thông Minh
//
// THAY ĐỔI v16: Cửa 4 CHUYỂN LẠI VỀ UNO (xung điện khi ở ESP32)
// Cửa 2, 3 vẫn ở ESP32, cắm thẳng nguồn UNO 5V (không qua relay)
//
//   Cửa 2 → ESP32 GPIO 12 (PWM), dây đỏ → UNO 5V thẳng
//   Cửa 3 → ESP32 GPIO 14 (PWM), dây đỏ → UNO 5V thẳng
//   Cửa 4 → UNO Pin 10 (qua Serial2, giống cửa chính)
//
// Nút vật lý:
//   Nút cửa 2 → GPIO 4   (giữ chỗ trống, không liên quan SRD)
//   Nút cửa 3 → GPIO 33  (giữ nguyên, chưa cắm dây thật)
//   Nút cửa 4 → GPIO 32  (giữ nguyên, chưa cắm dây thật)
//
// DHT11 nhiệt độ/độ ẩm:
//   Phòng 2 → GPIO 5
//   Phòng 4 → GPIO 19
//   Phòng 1, 3 → CHƯA CÓ CẢM BIẾN
//
// Endpoints (ESP chủ gọi):
//   /mo_cua_chinh   → UNO mở cửa chính (pin 3)
//   /dong_cua_chinh → UNO đóng cửa chính
//   /mo_phong?i=N   → mở cửa N (1=cua2, 2=cua3, 3=cua4)
//   /dong_phong?i=N → đóng cửa N
//   /state          → JSON trạng thái 3 cửa phòng
// ============================================================

#include <WiFi.h>
#include <WebServer.h>
#include <ESP32Servo.h>
#include <DHT.h>

const char* ssid     = "Tuan Yen";
const char* password = "0903232985";

// ─── GPIO DHT11 (chỉ Phòng 2 và Phòng 4) ─────────────────────
#define DHT_P2   5
#define DHT_P4  19
#define DHT_TYPE DHT11

DHT dht2(DHT_P2, DHT_TYPE);
DHT dht4(DHT_P4, DHT_TYPE);

struct DHTData {
  float temp;
  float humi;
  bool  valid;
};
DHTData dhtVal[4] = {{0,0,false},{0,0,false},{0,0,false},{0,0,false}};

unsigned long lastDHT    = 0;
unsigned long lastDHTUno = 0;
#define DHT_INTERVAL     2000
#define DHT_UNO_INTERVAL 4000

// DHT từ UNO (phòng 1, 3)
float unoT1=-1,unoH1=-1,unoT3=-1,unoH3=-1;
bool  unoV1=false,unoV3=false;

// ─── GPIO Servo (3 cửa: cua2, cua3, cua4) ────────────────────
#define SERVO2_PIN 18  // ← đổi từ GPIO12 (strapping pin) sang GPIO18
#define SERVO3_PIN 14

// ─── GPIO Nút vật lý (INPUT_PULLUP, nhấn = LOW) ──────────────
#define BTN_CUA2  4    // ← ĐỔI từ GPIO 25 sang GPIO 4
#define BTN_CUA3  33
#define BTN_CUA4  32

// ─── Góc servo ────────────────────────────────────────────────
int gocDong[2] = { 0,  0  };
int gocMo[2]   = { 90, 90 };

// ─── Trạng thái ───────────────────────────────────────────────
int servoPins[2]              = { SERVO2_PIN, SERVO3_PIN };  // chỉ còn cửa 2,3 (cửa 4 về UNO)
Servo servo[2];
bool ttServo[2]               = { false, false };
unsigned long servoStart[2]   = { 0, 0 };
bool servoMoving[2]           = { false, false };
#define SERVO_MOVE_MS 1000   // thời gian relay bật trước khi tắt (servo cần thời gian quay)

// ─── Debounce nút bấm ─────────────────────────────────────────
unsigned long lastBtn[3]  = { 0, 0, 0 };
bool lastBtnState[3]      = { HIGH, HIGH, HIGH };
#define DEBOUNCE_MS 200

WebServer server(80);

// ─── Điều khiển servo (non-blocking, không relay) ────────────
void motServo(int i, bool mo) {
  if (i < 0 || i > 1) return;  // chỉ cửa 2(i=0), cửa 3(i=1)

  servo[i].setPeriodHertz(50);
  servo[i].attach(servoPins[i], 500, 2400);
  servo[i].write(mo ? gocMo[i] : gocDong[i]);

  ttServo[i]     = mo;
  servoMoving[i] = true;
  servoStart[i]  = millis();
  Serial.printf("[ESP] Servo cua %d -> %s\n", i+2, mo?"MO":"DONG");
}

void checkServoDetach() {
  unsigned long now = millis();
  for (int i = 0; i < 2; i++) {
    if (servoMoving[i] && (now - servoStart[i] >= SERVO_MOVE_MS)) {
      servo[i].detach();
      servoMoving[i] = false;
    }
  }
}

// Forward declaration
void lenhUno(String lenh);

// ─── Hỏi UNO lấy DHT phòng 1, 3 ────────────────────────────
void requestUnoDHT() {
  unsigned long now = millis();
  if (now - lastDHTUno < DHT_UNO_INTERVAL) return;
  lastDHTUno = now;
  lenhUno("GET_DHT");
}

// ─── Parse DHT từ UNO khi nhận được ─────────────────────────
void parseDHTUno(String res) {
  // Format: DHT:t1,h1,t3,h3
  res = res.substring(4); // bỏ "DHT:"
  int idx=0;
  float vals[4];
  for (int i=0;i<4;i++) {
    int comma = res.indexOf(',', idx);
    String part = (comma<0) ? res.substring(idx) : res.substring(idx, comma);
    vals[i] = part.toFloat();
    idx = comma+1;
    if(comma<0) break;
  }
  unoT1=vals[0]; unoH1=vals[1]; unoT3=vals[2]; unoH3=vals[3];
  unoV1=(unoT1>0); unoV3=(unoT3>0);
  Serial.printf("[UNO DHT] P1:%.1f/%.1f P3:%.1f/%.1f\n",unoT1,unoH1,unoT3,unoH3);
}

// ─── Đọc DHT11 non-blocking (chỉ Phòng 2 và 4) ──────────────
void readDHT() {
  unsigned long now = millis();
  if (now - lastDHT < DHT_INTERVAL) return;
  lastDHT = now;

  float t2 = dht2.readTemperature();
  float h2 = dht2.readHumidity();
  Serial.printf("[DHT] Phong 2: t=%.1f h=%.1f\n", t2, h2);
  if (!isnan(t2) && !isnan(h2)) {
    dhtVal[1].temp = t2; dhtVal[1].humi = h2; dhtVal[1].valid = true;
  } else { dhtVal[1].valid = false; }

  float t4 = dht4.readTemperature();
  float h4 = dht4.readHumidity();
  Serial.printf("[DHT] Phong 4: t=%.1f h=%.1f\n", t4, h4);
  if (!isnan(t4) && !isnan(h4)) {
    dhtVal[3].temp = t4; dhtVal[3].humi = h4; dhtVal[3].valid = true;
  } else { dhtVal[3].valid = false; }
}

// Forward declarations (dùng trong checkButtons trước khi định nghĩa thật)
bool ttCua4 = false;

// ─── Nút vật lý toggle ───────────────────────────────────────
void checkButtons() {
  unsigned long now = millis();

  // Nút cửa 2 (GPIO 4 — đã đổi từ GPIO 25)
  bool b0 = digitalRead(BTN_CUA2);
  if (b0 == LOW && lastBtnState[0] == HIGH && now - lastBtn[0] > DEBOUNCE_MS) {
    lastBtn[0] = now;
    motServo(0, !ttServo[0]);
    Serial.println("[BTN] Nut cua 2");
  }
  lastBtnState[0] = b0;

  // Nút cửa 3 (GPIO 33)
  bool b1 = digitalRead(BTN_CUA3);
  if (b1 == LOW && lastBtnState[1] == HIGH && now - lastBtn[1] > DEBOUNCE_MS) {
    lastBtn[1] = now;
    motServo(1, !ttServo[1]);
    Serial.println("[BTN] Nut cua 3");
  }
  lastBtnState[1] = b1;

  // Nút cửa 4 (GPIO 32) — gửi lệnh Serial2 cho UNO (cửa 4 đã chuyển về UNO)
  bool b2 = digitalRead(BTN_CUA4);
  if (b2 == LOW && lastBtnState[2] == HIGH && now - lastBtn[2] > DEBOUNCE_MS) {
    lastBtn[2] = now;
    lenhUno(ttCua4 ? "DONG_CUA4" : "MO_CUA4");
    Serial.println("[BTN] Nut cua 4 -> UNO");
  }
  lastBtnState[2] = b2;
}

// ─── Handlers ─────────────────────────────────────────────────
void handleDHT() {
  // Merge P1/P3 tu UNO vao dhtVal
  dhtVal[0] = {unoT1, unoH1, unoV1};
  dhtVal[2] = {unoT3, unoH3, unoV3};
  String j = "[";
  for (int i = 0; i < 4; i++) {
    if (i > 0) j += ",";
    j += "{\"phong\":" + String(i+1);
    j += ",\"valid\":" + String(dhtVal[i].valid ? "true" : "false");
    j += ",\"temp\":" + String(dhtVal[i].temp, 1);
    j += ",\"humi\":" + String(dhtVal[i].humi, 1);
    j += "}";
  }
  j += "]";
  server.send(200, "application/json", j);
}

// ─── Cửa chính vẫn giao tiếp UNO qua Serial2 ─────────────────
void lenhUno(String lenh) {
  Serial2.println(lenh);
  Serial.printf("[UNO] Gui: %s\n", lenh.c_str());
}

bool ttUnoChinh = false;
void readUnoSerial() {
  while (Serial2.available()) {
    String res = Serial2.readStringUntil('\n');
    res.trim();
    if (res.startsWith("STATE:")) {
      ttUnoChinh = (res.charAt(6) == '1');
      int comma = res.indexOf(',');
      if (comma > 0 && res.length() > comma+1) {
        ttCua4 = (res.charAt(comma+1) == '1');
      }
      Serial.printf("[UNO] State: chinh=%d cua4=%d\n", ttUnoChinh, ttCua4);
    } else if (res.startsWith("DHT:")) {
      parseDHTUno(res);
    }
  }
}

void handleMoCuaChinh() {
  lenhUno("MO_CUA_CHINH");
  server.send(200, "text/plain", "ok");
}

void handleDongCuaChinh() {
  lenhUno("DONG_CUA_CHINH");
  server.send(200, "text/plain", "ok");
}

void handleMoPhong() {
  if (server.hasArg("i")) {
    int i = server.arg("i").toInt();
    if (i >= 1 && i <= 2) motServo(i-1, true);   // cửa 2,3 (ESP32 trực tiếp)
    else if (i == 3) lenhUno("MO_CUA4");          // cửa 4 (qua UNO)
  }
  server.send(200, "text/plain", "ok");
}

void handleDongPhong() {
  if (server.hasArg("i")) {
    int i = server.arg("i").toInt();
    if (i >= 1 && i <= 2) motServo(i-1, false);
    else if (i == 3) lenhUno("DONG_CUA4");
  }
  server.send(200, "text/plain", "ok");
}

void handleState() {
  // phong[0]=cua2(ESP32), [1]=cua3(ESP32), [2]=cua4(UNO qua Serial2)
  String j = "{\"cuaChinh\":" + String(ttUnoChinh?"true":"false") + ",\"phong\":[";
  j += ttServo[0] ? "true" : "false"; j += ",";
  j += ttServo[1] ? "true" : "false"; j += ",";
  j += ttCua4 ? "true" : "false";
  j += "]}";
  server.send(200, "application/json", j);
}

void handleDHTUno() {
  dhtVal[0] = {unoT1, unoH1, unoV1};
  dhtVal[2] = {unoT3, unoH3, unoV3};
  String j = "{\"p1\":{\"temp\":" + String(unoT1, 1) + ",\"humi\":" + String(unoH1, 1) + ",\"valid\":" + String(unoV1 ? "true" : "false") + "}";
  j += ",\"p3\":{\"temp\":" + String(unoT3, 1) + ",\"humi\":" + String(unoH3, 1) + ",\"valid\":" + String(unoV3 ? "true" : "false") + "}}";
  server.send(200, "application/json", j);
}

// ─── Setup ────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, 16, 17);   // RX=16, TX=17 → UNO (chỉ cửa chính)
  Serial.println("\n===== ESP32 CUA v14 =====");

  // Nút bấm
  pinMode(BTN_CUA2, INPUT_PULLUP);
  pinMode(BTN_CUA3, INPUT_PULLUP);
  pinMode(BTN_CUA4, INPUT_PULLUP);

  // Timer servo
  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);
  ESP32PWM::allocateTimer(2);

  // Khởi động cả 2 servo (cửa 2,3) về đóng — cửa 4 do UNO tự khởi động riêng
  for (int i = 0; i < 2; i++) {
    servo[i].setPeriodHertz(50);
    servo[i].attach(servoPins[i], 500, 2400);
    servo[i].write(gocDong[i]);
    delay(900);
    servo[i].detach();
    delay(150);
  }

  WiFi.begin(ssid, password);
  Serial.print("Ket noi WiFi");
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println();
  Serial.println("=========================");
  Serial.printf("  >> IP ESP CUA: %s\n", WiFi.localIP().toString().c_str());
  Serial.println("=========================\n");

  // Gửi IP sang ESP chính qua Serial2 (ESP chính đọc và lưu vào espCuaIP)
  delay(200);
  String ipMsg = "ESP_CUA_IP:" + WiFi.localIP().toString();
  Serial2.println(ipMsg);
  Serial.println("[OK] Da gui IP sang ESP chinh: " + ipMsg);

  dht2.begin(); dht4.begin();

  server.on("/mo_cua_chinh",   handleMoCuaChinh);
  server.on("/dong_cua_chinh", handleDongCuaChinh);
  server.on("/mo_phong",     handleMoPhong);
  server.on("/dong_phong",   handleDongPhong);
  server.on("/state",        handleState);
  server.on("/dht",          handleDHT);
  server.on("/dht_uno",      handleDHTUno);
  server.begin();
  Serial.println("Server san sang!");
}

// ─── Loop ─────────────────────────────────────────────────────
void loop() {
  server.handleClient();
  checkServoDetach();
  checkButtons();
  readUnoSerial();
  readDHT();
  requestUnoDHT();
}
