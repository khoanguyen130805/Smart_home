const int MQ_PIN   = 3;
const int MIC_PIN  = A0;
const int LED_PIN  = 8;
const int BUZZ_PIN = 9;
const int LDR_PIN  = 5;

bool coGas      = false;
bool coAmThanh  = false;
bool cheDoAuto  = false;
bool muteGas    = false;   // tắt cảnh báo gas thực sự

unsigned long lastBlink   = 0;
unsigned long soundStart  = 0;
unsigned long lastSoundOK = 0;
unsigned long lastLDR     = 0;
unsigned long muteStart   = 0;
bool ledState = false;

// Thời gian khởi động MQ (bỏ qua cảnh báo trong 45s đầu)
#define MQ_WARMUP_MS 45000

// [9] Ngưỡng mic có thể thay đổi từ ESP32
int MIC_NGUONG = 700;

const unsigned long SOUND_TIMEOUT  = 6000;
const unsigned long SOUND_COOLDOWN = 8000;

void setup() {
  Serial.begin(9600);
  pinMode(MQ_PIN,   INPUT);
  pinMode(LDR_PIN,  INPUT);
  pinMode(LED_PIN,  OUTPUT);
  pinMode(BUZZ_PIN, OUTPUT);
  digitalWrite(LED_PIN,  LOW);
  digitalWrite(BUZZ_PIN, LOW);
}

void loop() {
  unsigned long now = millis();

  // Nhận lệnh từ ESP32
  if(Serial.available()) {
    String lenh = Serial.readStringUntil('\n');
    lenh.trim();

    if(lenh == "RESET") {
      coGas = false; coAmThanh = false;
      muteGas = false;
      ledState = false; soundStart = 0;
      digitalWrite(LED_PIN,  LOW);
      digitalWrite(BUZZ_PIN, LOW);
      Serial.println("DA_RESET");
    }
    if(lenh == "MUTE_GAS") {
      // Tắt cảnh báo gas thực sự — giữ cho đến khi gas hết
      muteGas   = true;
      muteStart = millis();
      digitalWrite(LED_PIN,  LOW);
      digitalWrite(BUZZ_PIN, LOW);
      ledState = false;
      Serial.println("DA_MUTE_GAS");
    }
    if(lenh == "AUTO_ON")  cheDoAuto = true;
    if(lenh == "AUTO_OFF") cheDoAuto = false;

    // [9] Cập nhật ngưỡng mic từ ESP32 (VD: "MIC_NGUONG:850")
    if(lenh.startsWith("MIC_NGUONG:")) {
      int val = lenh.substring(11).toInt();
      if(val >= 200 && val <= 1023) {
        MIC_NGUONG = val;
      }
    }
  }

  // --- Chế độ tự động theo ánh sáng + báo trạng thái LDR ---
  if(now - lastLDR >= 1000) {
    lastLDR = now;
    int ldrVal = digitalRead(LDR_PIN);
    if(ldrVal == HIGH) {
      Serial.println("LDR:TOI");
      if(cheDoAuto) Serial.println("DARK");
    } else {
      Serial.println("LDR:SANG");
      if(cheDoAuto) Serial.println("BRIGHT");
    }
  }

  // --- MQ Gas → LED + Loa + Web ---
  bool mqRaw = (digitalRead(MQ_PIN) == LOW);
  Serial.println("GAS_RAW:" + String(mqRaw ? 1 : 0));

  if(now < MQ_WARMUP_MS) mqRaw = false;

  if(muteGas && !mqRaw) {
    muteGas = false;
    coGas   = false;
    Serial.println("NOGAS");
  }

  if(mqRaw && !coGas && !muteGas) {
    coGas = true;
    Serial.println("GAS");
  } else if(!mqRaw && coGas && !muteGas) {
    coGas = false;
    digitalWrite(LED_PIN,  LOW);
    digitalWrite(BUZZ_PIN, LOW);
    Serial.println("NOGAS");
  }

  if(coGas && !muteGas) {
    if(now - lastBlink >= 300){
      lastBlink = now;
      ledState = !ledState;
      digitalWrite(LED_PIN, ledState);
    }
    unsigned long t = now % 1000;
    digitalWrite(BUZZ_PIN, (t < 50) ? HIGH : LOW);
  } else {
    digitalWrite(BUZZ_PIN, LOW);
    if(!coGas) { digitalWrite(LED_PIN, LOW); ledState = false; }
  }

  // --- Mic → gửi raw + cảnh báo web (dùng MIC_NGUONG động) ---
  int micVal = analogRead(MIC_PIN);
  Serial.println("MIC_RAW:" + String(micVal));
  if(micVal > MIC_NGUONG && !coAmThanh) {
    if(now - lastSoundOK >= SOUND_COOLDOWN) {
      coAmThanh   = true;
      soundStart  = now;
      lastSoundOK = now;
      Serial.println("SOUND");
    }
  }
  if(coAmThanh && (now - soundStart >= SOUND_TIMEOUT)) {
    coAmThanh = false;
    Serial.println("NOSOUND");
  }
}
