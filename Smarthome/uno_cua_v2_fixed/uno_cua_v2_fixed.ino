// ============================================================
// UNO CỬA v5 — Cửa Chính + Cửa 4 + DHT11 Phòng 1 & 3
//
// Servo:
//   Cửa Chính → Pin 3
//   Cửa 4     → Pin 10
//
// DHT11:
//   Phòng 1 → Pin 7
//   Phòng 3 → Pin 8
//
// Lệnh nhận từ ESP32 qua Serial (9600 baud):
//   MO_CUA_CHINH   → mở cửa chính
//   DONG_CUA_CHINH → đóng cửa chính
//   MO_CUA4        → mở cửa 4
//   DONG_CUA4      → đóng cửa 4
//   GET_STATE      → trả trạng thái cửa
//   GET_DHT        → trả dữ liệu DHT
//
// Trả về:
//   STATE:x,x         → [cuaChinh, cua4]
//   DHT:t1,h1,t3,h3   → nhiệt độ/độ ẩm phòng 1 và 3
// ============================================================

#include <Servo.h>
#include <DHT.h>

// ─── Servo ────────────────────────────────────────────────────
Servo servoChinh;
Servo servo4;
#define PIN_SERVO_CHINH  3
#define PIN_SERVO4       10
const int GOC_DONG = 0;
const int GOC_MO   = 90;
bool trangThaiChinh = false;
bool trangThai4     = false;

// ─── DHT11 ────────────────────────────────────────────────────
#define DHT_P1_PIN  6
#define DHT_P3_PIN  8
#define DHT_TYPE    DHT11
DHT dht1(DHT_P1_PIN, DHT_TYPE);
DHT dht3(DHT_P3_PIN, DHT_TYPE);

unsigned long lastDHT = 0;
#define DHT_INTERVAL 3000

float t1=0,h1=0,t3=0,h3=0;
bool v1=false,v3=false;

// ─── Hàm servo ────────────────────────────────────────────────
void moKhoa(Servo &s, int pin, bool &tt) {
  s.attach(pin); s.write(GOC_MO); tt=true;
  delay(1000); s.detach();
}
void dongKhoa(Servo &s, int pin, bool &tt) {
  s.attach(pin); s.write(GOC_DONG); tt=false;
  delay(1000); s.detach();
}

// ─── Gửi trạng thái ───────────────────────────────────────────
void guiTrangThai() {
  Serial.print("STATE:");
  Serial.print(trangThaiChinh ? "1" : "0");
  Serial.print(",");
  Serial.println(trangThai4 ? "1" : "0");
}

// ─── Đọc DHT định kỳ ──────────────────────────────────────────
void readDHT() {
  unsigned long now = millis();
  if (now - lastDHT < DHT_INTERVAL) return;
  lastDHT = now;

  float _t1 = dht1.readTemperature();
  float _h1 = dht1.readHumidity();
  if (!isnan(_t1) && !isnan(_h1)) { t1=_t1; h1=_h1; v1=true; }
  else { v1=false; }

  float _t3 = dht3.readTemperature();
  float _h3 = dht3.readHumidity();
  if (!isnan(_t3) && !isnan(_h3)) { t3=_t3; h3=_h3; v3=true; }
  else { v3=false; }
}

// ─── Gửi dữ liệu DHT ──────────────────────────────────────────
void guiDHT() {
  Serial.print("DHT:");
  Serial.print(v1 ? t1 : -1, 1); Serial.print(",");
  Serial.print(v1 ? h1 : -1, 1); Serial.print(",");
  Serial.print(v3 ? t3 : -1, 1); Serial.print(",");
  Serial.println(v3 ? h3 : -1, 1);
}

// ─── Setup ────────────────────────────────────────────────────
void setup() {
  Serial.begin(9600);
  dht1.begin();
  dht3.begin();
  dongKhoa(servoChinh, PIN_SERVO_CHINH, trangThaiChinh);
  dongKhoa(servo4,     PIN_SERVO4,      trangThai4);
  Serial.println("UNO_READY");
}

// ─── Loop ─────────────────────────────────────────────────────
void loop() {
  readDHT();

  if (Serial.available()) {
    String lenh = Serial.readStringUntil('\n');
    lenh.trim();

    if      (lenh == "MO_CUA_CHINH")   moKhoa(servoChinh, PIN_SERVO_CHINH, trangThaiChinh);
    else if (lenh == "DONG_CUA_CHINH") dongKhoa(servoChinh, PIN_SERVO_CHINH, trangThaiChinh);
    else if (lenh == "MO_CUA4")        moKhoa(servo4, PIN_SERVO4, trangThai4);
    else if (lenh == "DONG_CUA4")      dongKhoa(servo4, PIN_SERVO4, trangThai4);
    else if (lenh == "GET_DHT")        guiDHT();

    guiTrangThai();
  }
}
