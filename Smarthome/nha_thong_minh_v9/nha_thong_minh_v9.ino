// ============================================================
//  NHÀ THÔNG MINH V9 — Tích hợp AI XH-S3E-AI (WebSocketMCP)
//  File cùng thư mục: WebSocketMCP.h, WebSocketMCP.cpp
//  Thư mục Arduino: nha_thong_minh_v9/
//    ├── nha_thong_minh_v9.ino   ← file này
//    ├── WebSocketMCP.h
//    └── WebSocketMCP.cpp
// ============================================================
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>   // ← lưu ngưỡng vào flash
#include <time.h>
#include "WebSocketMCP.h"

Preferences prefs;

// ============================================================
//  CẤU HÌNH — SỬA Ở ĐÂY
// ============================================================
const char* ssid     = "Tuan Yen";
const char* password = "0903232985";
const char* ESP_CUA_IP  = "192.168.1.221";
const char* TG_BOT_TOKEN = "8671557529:AAG34hDllm1ZAci0PbEDzu-Ol3JBY4uQas8";
const char* TG_CHAT_ID   = "7689211086";
// IP của module XH-S3E-AI — xem Serial của module để lấy IP
const char* AI_WS_URL = "wss://api.xiaozhi.me/mcp/?token=eyJhbGciOiJFUzI1NiIsInR5cCI6IkpXVCJ9.eyJ1c2VySWQiOjg2MDYwNSwiYWdlbnRJZCI6MTU3NzU0NSwiZW5kcG9pbnRJZCI6ImFnZW50XzE1Nzc1NDUiLCJwdXJwb3NlIjoibWNwLWVuZHBvaW50IiwiaWF0IjoxNzczNjU4MDc1LCJleHAiOjE4MDUyMTU2NzV9.jd3vMHlifD1seIzU3j4TzWTnNAu79Wfg_jXEKGG8xJZZSOvxKbJJTHy_uc3yzw3Nw7UD4DcBIr8s5gdIaS4U_g";

// ============================================================
//  PHẦN CỨNG
// ============================================================
WebServer server(80);
WebSocketMCP aiMCP;

const int LED[4]   = {32, 26, 27, 14};
const int IR[4]    = {23, 22, 21, 4};
const int TRIG_PIN = 18;
const int ECHO_PIN = 19;

// ============================================================
//  TRẠNG THÁI
// ============================================================
bool denBat[4]         = {false,false,false,false};
bool denDoAuto[4]      = {false,false,false,false};
unsigned long tgBat[4] = {0,0,0,0};
const unsigned long DELAY_TAT = 5000;

bool coGas     = false;
bool coAmThanh = false;
bool cheDoAuto = false;
bool aiConnected = false;

float khoangCach = -1;
int soLuotQua    = 0;
bool dangCoNguoi = false;
unsigned long thoiGianCoNguoi = 0;
const unsigned long DEBOUNCE_NGUOI = 800;
int soLanBat[4] = {0,0,0,0};
int nguongCua   = 80;   // sẽ được load từ flash trong setup()
int nguongMic   = 700;  // sẽ được load từ flash trong setup()

// Cảm biến chi tiết từ UNO Gas (Serial2)
int  micRaw     = 0;
bool gasRaw     = false;
bool ldrToi     = false;   // true = tối, false = sáng
bool ntpSynced  = false;
int  lastNtpDay = -1;

// Hẹn giờ theo giờ thực (NTP)
#define MAX_HEN_GIO_THUC 6
struct HenGioThuc {
  int gio, phut;
  String phong;      // "1","2","3","4","tat_ca"
  String hanhDong;   // "bat","tat"
  String lap;        // "mot_lan","hang_ngay"
  bool enabled;
  bool firedToday;
};
HenGioThuc henGioThuc[MAX_HEN_GIO_THUC];
int soHenGioThuc = 0;

#define MAX_LOG 20
struct LogEntry { char msg[48]; };
LogEntry alertLog[MAX_LOG];
int alertLogCount = 0;

// AI chủ động nói cảnh báo
bool aiDaNoi_Gas     = false;
bool aiDaNoi_Nguoi   = false;
unsigned long lastAiSpeak = 0;

// Chế độ vắng nhà
bool cheDoVangNha = false;

// Hẹn giờ tắt/bật đèn (ms, -1=không hẹn)
long henGioTat[4]        = {-1,-1,-1,-1};
unsigned long tgHenGio[4] = {0,0,0,0};
long henGioBat[4]        = {-1,-1,-1,-1};
unsigned long tgHenGioBat[4] = {0,0,0,0};

// ============================================================
//  HELPERS
// ============================================================
String getTime() {
  unsigned long s=millis()/1000;
  char buf[10];
  sprintf(buf,"%02d:%02d:%02d",(int)(s/3600)%24,(int)(s%3600)/60,(int)s%60);
  return String(buf);
}
void addAlertLog(const char* msg){
  if(alertLogCount>=MAX_LOG){for(int i=0;i<MAX_LOG-1;i++) alertLog[i]=alertLog[i+1];alertLogCount=MAX_LOG-1;}
  String e="["+getTime()+"] "+msg;
  e.toCharArray(alertLog[alertLogCount].msg,48);
  alertLogCount++;
}
void sendTelegram(String text){
  if(String(TG_BOT_TOKEN)=="YOUR_BOT_TOKEN_HERE") return;
  HTTPClient http;
  http.begin("https://api.telegram.org/bot"+String(TG_BOT_TOKEN)+"/sendMessage");
  http.addHeader("Content-Type","application/json");
  http.POST("{\"chat_id\":\""+String(TG_CHAT_ID)+"\",\"text\":\""+text+"\"}");
  http.end();
}
void goiESPCua(String path){
  HTTPClient http;
  http.begin("http://"+String(ESP_CUA_IP)+path);
  http.GET(); http.end();
}
String httpGetBody(String ip, String path){
  HTTPClient http;
  http.begin("http://"+ip+path);
  int code=http.GET();
  String body=(code==200)?http.getString():"";
  http.end();
  return body;
}
String layDHTAll(){
  return httpGetBody(String(ESP_CUA_IP), "/dht");
}
String layTrangThaiCua(){
  return httpGetBody(String(ESP_CUA_IP), "/state");
}
void syncNTP(){
  if(WiFi.status()!=WL_CONNECTED) return;
  configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  struct tm ti;
  for(int i=0;i<20;i++){
    if(getLocalTime(&ti, 500)){ ntpSynced=true; return; }
  }
}
void thucHienHenGioDen(int idx, bool laBat, String phong){
  if(phong=="tat_ca"){
    if(laBat) batHetDen(); else tatHetDenAll();
  } else {
    int pi=phong.toInt()-1;
    if(pi>=0&&pi<4){ if(laBat) batDen(pi); else tatDen(pi); }
  }
}
void xuLyHenGioThuc(){
  if(!ntpSynced) return;
  struct tm ti;
  if(!getLocalTime(&ti)) return;
  if(ti.tm_mday != lastNtpDay){
    lastNtpDay = ti.tm_mday;
    for(int i=0;i<soHenGioThuc;i++) henGioThuc[i].firedToday=false;
  }
  for(int i=0;i<soHenGioThuc;i++){
    HenGioThuc &h=henGioThuc[i];
    if(!h.enabled) continue;
    if(h.gio!=ti.tm_hour || h.phut!=ti.tm_min) continue;
    if(h.lap=="mot_lan" && h.firedToday) continue;
    bool laBat=(h.hanhDong=="bat");
    thucHienHenGioDen(i, laBat, h.phong);
    h.firedToday=true;
    if(h.lap=="mot_lan") h.enabled=false;
    String msg=String(laBat?"Bat":"Tat")+" den "+h.phong+" luc "+String(h.gio)+":"+String(h.phut);
    aiNoi(msg);
    sendTelegram("[HEN GIO] "+msg);
  }
}

// ============================================================
//  ĐÈN
// ============================================================
void batDen(int i){
  if(i<0||i>3) return;
  digitalWrite(LED[i],HIGH); denBat[i]=true; denDoAuto[i]=false;
  tgBat[i]=millis(); soLanBat[i]++;
}
void tatDen(int i){
  if(i<0||i>3) return;
  digitalWrite(LED[i],LOW); denBat[i]=false; denDoAuto[i]=false;
}
void batHetDen(){for(int i=0;i<4;i++){digitalWrite(LED[i],HIGH);denBat[i]=true;denDoAuto[i]=true;}}
void tatHetDen(){for(int i=0;i<4;i++){if(denDoAuto[i]){digitalWrite(LED[i],LOW);denBat[i]=false;denDoAuto[i]=false;}}}
void tatHetDenAll(){for(int i=0;i<4;i++){digitalWrite(LED[i],LOW);denBat[i]=false;denDoAuto[i]=false;}}

// ============================================================
//  HC-SR04
// ============================================================
float doKhoangCach(){
  float tong=0;int dem=0;
  for(int i=0;i<5;i++){
    digitalWrite(TRIG_PIN,LOW);delayMicroseconds(2);
    digitalWrite(TRIG_PIN,HIGH);delayMicroseconds(10);
    digitalWrite(TRIG_PIN,LOW);
    long dur=pulseIn(ECHO_PIN,HIGH,30000);
    if(dur>0){float d=dur*0.0343/2.0;if(d>=2&&d<=400){tong+=d;dem++;}}
    delay(5);
  }
  if(dem<2) return -1;
  return tong/dem;
}

// Gửi lệnh AI tự nói (XH-S3E nhận qua Serial và đọc to)
void aiNoi(String text){
  Serial.println("[AI-NOI] " + text);
  // XH-S3E nhận lệnh TTS qua Serial: format "TTS:<text>"
  Serial.println("TTS:" + text);
  lastAiSpeak = millis();
}

// AI chủ động cảnh báo theo sự kiện
void aiCanhBaoChiTieu(){
  unsigned long now = millis();
  if(now - lastAiSpeak < 8000) return; // tránh nói liên tục

  if(coGas && !aiDaNoi_Gas){
    aiNoi("Canh bao! Phat hien khi gas! Da tat het den!");
    aiDaNoi_Gas = true;
  }
  if(!coGas) aiDaNoi_Gas = false;

  if(khoangCach>0 && khoangCach<nguongCua && !aiDaNoi_Nguoi){
    aiNoi("Co nguoi o cua sau, khoang cach " + String((int)khoangCach) + " xen ti met!");
    aiDaNoi_Nguoi = true;
  }
  if(!(khoangCach>0 && khoangCach<nguongCua)) aiDaNoi_Nguoi = false;

  if(coAmThanh){
    aiNoi("Canh bao! Phat hien am thanh bat thuong trong nha!");
  }
}
void setupAITools(){

  // TOOL 1: Điều khiển đèn
  aiMCP.registerTool(
    "dieu_khien_den",
    "Bat hoac tat den cua phong. Vi du: bat den phong 1, tat tat ca den.",
    "{\"type\":\"object\",\"properties\":{"
      "\"phong\":{\"type\":\"string\",\"description\":\"1, 2, 3, 4 hoac tat_ca\"},"
      "\"hanh_dong\":{\"type\":\"string\",\"description\":\"bat hoac tat\"}"
    "},\"required\":[\"phong\",\"hanh_dong\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      WebSocketMCP::ToolParams p(args);
      String phong=p.get<String>("phong","tat_ca");
      bool laBat=(p.get<String>("hanh_dong","bat")=="bat");
      if(phong=="tat_ca"){
        if(laBat) batHetDen(); else tatHetDenAll();
        String msg=laBat?"Da bat tat ca 4 den!":"Da tat tat ca 4 den!";
        sendTelegram("[AI] "+msg);
        return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
      }
      int idx=phong.toInt()-1;
      if(idx<0||idx>3)
        return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Phong khong hop le (1-4 hoac tat_ca)\"}",true);
      if(laBat) batDen(idx); else tatDen(idx);
      String msg=(laBat?"Da bat":"Da tat")+String(" den Phong ")+phong;
      sendTelegram("[AI] "+msg);
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 2: Đọc trạng thái (đầy đủ)
  aiMCP.registerTool(
    "doc_trang_thai",
    "Lay trang thai day du: den, gas raw, mic raw, LDR sang/toi, khoang cach, cua, nhiet do.",
    "{\"type\":\"object\",\"properties\":{},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      String den="";
      for(int i=0;i<4;i++){den+="P"+(String)(i+1)+":"+(denBat[i]?"BAT":"TAT");if(i<3)den+=",";}
      String dht=layDHTAll();
      String cua=layTrangThaiCua();
      String st="{\"den\":\""+den+"\","
        "\"gas\":"+(String)(coGas?"true":"false")+","
        "\"gas_raw\":"+(String)(gasRaw?"1":"0")+","
        "\"am_thanh\":"+(String)(coAmThanh?"true":"false")+","
        "\"mic_raw\":"+String(micRaw)+","
        "\"anh_sang\":"+(String)(ldrToi?"\"toi\"":"\"sang\"")+","
        "\"khoang_cach\":"+String(khoangCach,1)+","
        "\"co_nguoi_cua_sau\":"+(String)(khoangCach>0&&khoangCach<nguongCua?"true":"false")+","
        "\"che_do_auto\":"+(String)(cheDoAuto?"true":"false")+","
        "\"vang_nha\":"+(String)(cheDoVangNha?"true":"false")+","
        "\"luot_qua_cua\":"+String(soLuotQua)+","
        "\"nhiet_do\":"+dht+","
        "\"cua\":"+cua+"}";
      return WebSocketMCP::ToolResponse(st,false);
    }
  );

  // TOOL 3: Chế độ tự động IR
  aiMCP.registerTool(
    "che_do_tu_dong",
    "Bat hoac tat che do tu dong IR cam bien chuyen dong.",
    "{\"type\":\"object\",\"properties\":{"
      "\"hanh_dong\":{\"type\":\"string\",\"description\":\"bat hoac tat\"}"
    "},\"required\":[\"hanh_dong\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      bool laBat=(WebSocketMCP::ToolParams(args).get<String>("hanh_dong","bat")=="bat");
      cheDoAuto=laBat;
      if(cheDoAuto) Serial2.println("AUTO_ON");
      else { Serial2.println("AUTO_OFF"); tatHetDenAll(); }
      String msg=cheDoAuto?"Da bat che do tu dong IR!":"Da tat che do tu dong!";
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 4: Điều khiển cửa
  aiMCP.registerTool(
    "dieu_khien_cua",
    "Mo hoac dong cua chinh, cua 2, cua 3, cua 4.",
    "{\"type\":\"object\",\"properties\":{"
      "\"cua\":{\"type\":\"string\",\"description\":\"cua_chinh, cua_2, cua_3, cua_4\"},"
      "\"hanh_dong\":{\"type\":\"string\",\"description\":\"mo hoac dong\"}"
    "},\"required\":[\"cua\",\"hanh_dong\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      WebSocketMCP::ToolParams p(args);
      String cua=p.get<String>("cua","cua_chinh");
      bool laMo=(p.get<String>("hanh_dong","mo")=="mo");
      String path="";
      if(cua=="cua_chinh") path=laMo?"/mo_cua_chinh":"/dong_cua_chinh";
      else if(cua=="cua_2") path=laMo?"/mo_phong?i=1":"/dong_phong?i=1";
      else if(cua=="cua_3") path=laMo?"/mo_phong?i=2":"/dong_phong?i=2";
      else if(cua=="cua_4") path=laMo?"/mo_phong?i=3":"/dong_phong?i=3";
      else return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Cua khong hop le\"}",true);
      goiESPCua(path);
      String msg=(laMo?"Da mo ":"Da dong ")+cua;
      sendTelegram("[AI] "+msg);
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 5: Tắt cảnh báo
  aiMCP.registerTool(
    "tat_canh_bao",
    "Tat canh bao khi gas hoac am thanh.",
    "{\"type\":\"object\",\"properties\":{},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      coAmThanh=false;
      if(coGas) Serial2.println("MUTE_GAS");
      else { coGas=false; Serial2.println("RESET"); }
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\"Da tat canh bao!\"}",false);
    }
  );

  // TOOL 6: Chỉnh ngưỡng
  aiMCP.registerTool(
    "chinh_nguong",
    "Chinh nguong cam bien cua sau (cm) va nguong am thanh mic (200-1023).",
    "{\"type\":\"object\",\"properties\":{"
      "\"nguong_cua\":{\"type\":\"integer\",\"description\":\"Nguong phat hien nguoi (cm)\"},"
      "\"nguong_mic\":{\"type\":\"integer\",\"description\":\"Nguong am thanh 200-1023\"}"
    "},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      WebSocketMCP::ToolParams p(args);
      String msg="Da cap nhat: ";
      if(p.contains("nguong_cua")){nguongCua=p.get<int>("nguong_cua",nguongCua);msg+="nguong_cua="+String(nguongCua)+"cm ";}
      if(p.contains("nguong_mic")){nguongMic=p.get<int>("nguong_mic",nguongMic);Serial2.println("MIC_NGUONG:"+String(nguongMic));msg+="nguong_mic="+String(nguongMic);}
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 7: Hỏi thống kê (+ nhiệt độ DHT)
  aiMCP.registerTool(
    "thong_ke",
    "Hoi so lan bat den, luot qua cua, nhiet do/ do am cac phong qua /dht_all.",
    "{\"type\":\"object\",\"properties\":{"
      "\"loai\":{\"type\":\"string\",\"description\":\"den, cua_sau, nhiet_do, tat_ca\"}"
    "},\"required\":[\"loai\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      WebSocketMCP::ToolParams p(args);
      String loai = p.get<String>("loai","tat_ca");
      String result = "{";
      if(loai=="den"||loai=="tat_ca"){
        result += "\"so_lan_bat\":{";
        for(int i=0;i<4;i++){
          result += "\"phong_"+String(i+1)+"\":"+String(soLanBat[i]);
          if(i<3) result+=",";
        }
        result += "},";
      }
      if(loai=="cua_sau"||loai=="tat_ca"){
        result += "\"luot_qua_cua_sau\":"+String(soLuotQua)+",";
        result += "\"khoang_cach_hien_tai\":"+String(khoangCach,1)+",";
      }
      if(loai=="nhiet_do"||loai=="tat_ca"){
        result += "\"dht\":"+layDHTAll()+",";
      }
      result += "\"uptime_giay\":"+String(millis()/1000)+"}";
      return WebSocketMCP::ToolResponse(result,false);
    }
  );

  // TOOL 8: Lệnh phức hợp "đi ngủ / ra ngoài / về nhà"
  aiMCP.registerTool(
    "lenh_phuc_hop",
    "Thuc hien nhieu hanh dong mot luc: di_ngu, ra_ngoai, ve_nha, bao_gio_sang.",
    "{\"type\":\"object\",\"properties\":{"
      "\"lenh\":{\"type\":\"string\",\"description\":\"di_ngu, ra_ngoai, ve_nha, bao_gio_sang\"}"
    "},\"required\":[\"lenh\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      String lenh = WebSocketMCP::ToolParams(args).get<String>("lenh","di_ngu");
      String msg = "";
      if(lenh=="di_ngu"){
        tatHetDenAll(); cheDoAuto=false; Serial2.println("AUTO_OFF");
        msg="Da tat het den va che do tu dong. Ngu ngon!";
        aiNoi("Chuc ngu ngon! Da tat het den.");
      }
      else if(lenh=="ra_ngoai"){
        tatHetDenAll(); cheDoVangNha=true; cheDoAuto=false;
        nguongMic=300; Serial2.println("MIC_NGUONG:300");
        Serial2.println("AUTO_OFF");
        msg="Da bat che do vang nha: tat den, tang do nhay mic, giam sat toan bo.";
        aiNoi("Da bat che do vang nha. Chuc di vui ve!");
        sendTelegram("Nha Thong Minh: Che do vang nha bat dau.");
      }
      else if(lenh=="ve_nha"){
        cheDoVangNha=false; cheDoAuto=true;
        nguongMic=700; Serial2.println("MIC_NGUONG:700");
        Serial2.println("AUTO_ON");
        msg="Da tat vang nha, bat tu dong IR, khoi phuc nguong mic binh thuong.";
        aiNoi("Chao mung ve nha! Da bat che do tu dong.");
        sendTelegram("Nha Thong Minh: Chu nha da ve, tat vang nha.");
      }
      else if(lenh=="bao_gio_sang"){
        batHetDen();
        msg="Da bat tat ca 4 den! Chao buoi sang!";
        aiNoi("Chao buoi sang! Da bat tat ca den.");
      }
      else msg="Lenh khong hop le. Dung: di_ngu, ra_ngoai, ve_nha, bao_gio_sang.";
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 9: Bật nhiều phòng trừ 1 phòng
  aiMCP.registerTool(
    "bat_tru_phong",
    "Bat het den tru mot phong cu the.",
    "{\"type\":\"object\",\"properties\":{"
      "\"tru_phong\":{\"type\":\"integer\",\"description\":\"So phong muon giu tat (1-4)\"}"
    "},\"required\":[\"tru_phong\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      int tru = WebSocketMCP::ToolParams(args).get<int>("tru_phong",0)-1;
      if(tru<0||tru>3)
        return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Phong khong hop le\"}",true);
      for(int i=0;i<4;i++) if(i!=tru) batDen(i);
      String msg="Da bat den 3 phong, tru Phong "+String(tru+1);
      aiNoi(msg);
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 10: Hẹn giờ tắt/bật đèn (sau X phút HOẶC giờ thực HH:MM)
  aiMCP.registerTool(
    "hen_gio_den",
    "Hen gio bat/tat den: sau_phut (X phut) HOAC gio (07:30) + lap (mot_lan/hang_ngay).",
    "{\"type\":\"object\",\"properties\":{"
      "\"phong\":{\"type\":\"string\",\"description\":\"1,2,3,4 hoac tat_ca\"},"
      "\"hanh_dong\":{\"type\":\"string\",\"description\":\"bat hoac tat\"},"
      "\"sau_phut\":{\"type\":\"integer\",\"description\":\"So phut sau do (neu khong dung gio)\"},"
      "\"gio\":{\"type\":\"string\",\"description\":\"Gio thuc HH:MM, vd 07:00\"},"
      "\"lap\":{\"type\":\"string\",\"description\":\"mot_lan hoac hang_ngay\"}"
    "},\"required\":[\"phong\",\"hanh_dong\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      WebSocketMCP::ToolParams p(args);
      String phong   = p.get<String>("phong","tat_ca");
      bool laTat     = (p.get<String>("hanh_dong","tat")=="tat");
      String gioStr  = p.get<String>("gio","");
      if(gioStr.length()>=4 && gioStr.indexOf(':')>0){
        if(soHenGioThuc>=MAX_HEN_GIO_THUC)
          return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Da day lich hen gio thuc\"}",true);
        int h=gioStr.substring(0,gioStr.indexOf(':')).toInt();
        int m=gioStr.substring(gioStr.indexOf(':')+1).toInt();
        HenGioThuc &hg=henGioThuc[soHenGioThuc++];
        hg.gio=h; hg.phut=m; hg.phong=phong;
        hg.hanhDong=laTat?"tat":"bat";
        hg.lap=p.get<String>("lap","mot_lan");
        hg.enabled=true; hg.firedToday=false;
        syncNTP();
        String msg=String(laTat?"Se tat":"Se bat")+" den "+phong+" luc "+gioStr;
        aiNoi(msg);
        return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
      }
      int phut       = p.get<int>("sau_phut",5);
      long ms        = (long)phut * 60000L;
      unsigned long now = millis();
      if(phong=="tat_ca"){
        for(int i=0;i<4;i++){
          if(laTat){henGioTat[i]=ms;tgHenGio[i]=now;}
          else{henGioBat[i]=ms;tgHenGioBat[i]=now;}
        }
      } else {
        int idx=phong.toInt()-1;
        if(idx>=0&&idx<4){
          if(laTat){henGioTat[idx]=ms;tgHenGio[idx]=now;}
          else{henGioBat[idx]=ms;tgHenGioBat[idx]=now;}
        }
      }
      String msg=String(laTat?"Se tat":"Se bat")+" den Phong "+phong+" sau "+String(phut)+" phut!";
      aiNoi(msg);
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\""+msg+"\"}",false);
    }
  );

  // TOOL 11: Trạng thái vắng nhà
  aiMCP.registerTool(
    "trang_thai_vang_nha",
    "Xem hoac thay doi trang thai vang nha.",
    "{\"type\":\"object\",\"properties\":{"
      "\"hanh_dong\":{\"type\":\"string\",\"description\":\"xem, bat, tat\"}"
    "},\"required\":[\"hanh_dong\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      String hd = WebSocketMCP::ToolParams(args).get<String>("hanh_dong","xem");
      if(hd=="bat"){ cheDoVangNha=true; nguongMic=300; Serial2.println("MIC_NGUONG:300"); }
      else if(hd=="tat"){ cheDoVangNha=false; nguongMic=700; Serial2.println("MIC_NGUONG:700"); }
      String msg="{\"vang_nha\":"+String(cheDoVangNha?"true":"false")
               +",\"nguong_mic\":"+String(nguongMic)+"}";
      return WebSocketMCP::ToolResponse(msg,false);
    }
  );

  // TOOL 12: Huỷ hẹn giờ
  aiMCP.registerTool(
    "huy_hen_gio",
    "Huy tat ca hen gio dang chay (ca phut va gio thuc).",
    "{\"type\":\"object\",\"properties\":{},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      for(int i=0;i<4;i++){henGioTat[i]=-1;henGioBat[i]=-1;}
      soHenGioThuc=0;
      aiNoi("Da huy tat ca hen gio!");
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\"Da huy tat ca hen gio!\"}",false);
    }
  );

  // TOOL 13: Xem trạng thái cửa
  aiMCP.registerTool(
    "doc_trang_thai_cua",
    "Xem cua chinh, cua 2, 3, 4 dang mo hay dong.",
    "{\"type\":\"object\",\"properties\":{},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      String cua=layTrangThaiCua();
      if(cua.length()==0)
        return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Khong ket noi ESP cua\"}",true);
      return WebSocketMCP::ToolResponse(cua,false);
    }
  );

  // TOOL 14: Đọc ánh sáng LDR + gas/mic raw
  aiMCP.registerTool(
    "doc_cam_bien_chi_tiet",
    "Doc anh sang LDR (toi/sang), gia tri gas raw, mic raw.",
    "{\"type\":\"object\",\"properties\":{},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      String st="{\"anh_sang\":"+(String)(ldrToi?"\"toi\"":"\"sang\"")
        +",\"gas_raw\":"+(String)(gasRaw?"1":"0")
        +",\"gas_canh_bao\":"+(String)(coGas?"true":"false")
        +",\"mic_raw\":"+String(micRaw)
        +",\"am_thanh_canh_bao\":"+(String)(coAmThanh?"true":"false")+"}";
      return WebSocketMCP::ToolResponse(st,false);
    }
  );

  // TOOL 15: Gửi Telegram tùy ý
  aiMCP.registerTool(
    "gui_telegram",
    "Gui thong bao Telegram tuy y cho chu nha.",
    "{\"type\":\"object\",\"properties\":{"
      "\"noi_dung\":{\"type\":\"string\",\"description\":\"Noi dung tin nhan\"}"
    "},\"required\":[\"noi_dung\"]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      String nd=WebSocketMCP::ToolParams(args).get<String>("noi_dung","");
      if(nd.length()==0)
        return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Thieu noi dung\"}",true);
      sendTelegram("[AI] "+nd);
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"msg\":\"Da gui Telegram\"}",false);
    }
  );

  // TOOL 16: Báo giờ hiện tại
  aiMCP.registerTool(
    "bao_gio",
    "Doc gio hien tai (NTP) cho nguoi dung.",
    "{\"type\":\"object\",\"properties\":{},\"required\":[]}",
    [](const String& args)->WebSocketMCP::ToolResponse{
      syncNTP();
      struct tm ti;
      if(!getLocalTime(&ti))
        return WebSocketMCP::ToolResponse("{\"ok\":false,\"msg\":\"Chua dong bo NTP\"}",true);
      char buf[32];
      strftime(buf,sizeof(buf),"%H:%M:%d/%m/%Y",&ti);
      String msg=String("Bay gio la ")+buf;
      aiNoi(msg);
      return WebSocketMCP::ToolResponse("{\"ok\":true,\"gio\":\""+String(buf)+"\"}",false);
    }
  );

  Serial.println("[AI] Da dang ky "+String(aiMCP.getToolCount())+" tools");
}

// ============================================================
//  SETUP
// ============================================================
void setup(){
  Serial.begin(115200);
  Serial2.begin(9600,SERIAL_8N1,16,17);
  for(int i=0;i<4;i++){pinMode(LED[i],OUTPUT);digitalWrite(LED[i],LOW);pinMode(IR[i],INPUT_PULLUP);}
  pinMode(TRIG_PIN,OUTPUT);
  pinMode(ECHO_PIN,INPUT);

  // ── Load ngưỡng đã lưu từ flash ──
  prefs.begin("nguong", false);
  nguongCua = prefs.getInt("cua", 80);   // mặc định 80 nếu chưa lưu
  nguongMic = prefs.getInt("mic", 700);  // mặc định 700 nếu chưa lưu
  prefs.end();
  Serial.println("[PREFS] Loaded nguongCua="+String(nguongCua)+" nguongMic="+String(nguongMic));

  WiFi.begin(ssid,password);
  Serial.print("Ket noi WiFi");
  while(WiFi.status()!=WL_CONNECTED){delay(500);Serial.print(".");}
  Serial.println("\nIP: "+WiFi.localIP().toString());
  syncNTP();

  server.on("/options",[](){
    server.sendHeader("Access-Control-Allow-Origin","*");
    server.sendHeader("Access-Control-Allow-Methods","GET,POST,OPTIONS");
    server.sendHeader("Access-Control-Allow-Headers","*");
    server.send(204);
  });
  server.enableCORS(true);

  server.on("/",[](){server.send(200,"text/plain","NHA THONG MINH V9 + AI OK");});

  server.on("/state",[](){
    String logArr="[";
    for(int i=alertLogCount-1;i>=0;i--){if(i<alertLogCount-1)logArr+=",";logArr+="\""+String(alertLog[i].msg)+"\"";}
    logArr+="]";
    String j="{\"rooms\":[";
    for(int i=0;i<4;i++){
      int s=0;
      if(denBat[i]&&!cheDoAuto){unsigned long da=millis()-tgBat[i];s=(DELAY_TAT>da)?(DELAY_TAT-da)/1000+1:0;}
      j+="{\"on\":"+String(denBat[i]?"true":"false")+",\"s\":"+String(s)+",\"count\":"+String(soLanBat[i])+"}";
      if(i<3)j+=",";
    }
    j+="],\"gas\":"+String(coGas?"true":"false")
      +",\"gasRaw\":"+(String)(gasRaw?"1":"0")
      +",\"sound\":"+String(coAmThanh?"true":"false")
      +",\"micRaw\":"+String(micRaw)
      +",\"ldrToi\":"+(String)(ldrToi?"true":"false")
      +",\"vangNha\":"+(String)(cheDoVangNha?"true":"false")
      +",\"auto\":"+String(cheDoAuto?"true":"false")
      +",\"dist\":"+String(khoangCach,1)
      +",\"sonarCount\":"+String(soLuotQua)
      +",\"nguongCua\":"+String(nguongCua)
      +",\"nguongMic\":"+String(nguongMic)
      +",\"aiConnected\":"+String(aiConnected?"true":"false")
      +",\"alertLog\":"+logArr+"}";
    server.send(200,"application/json",j);
  });

  server.on("/auto",[](){
    cheDoAuto=!cheDoAuto;
    if(cheDoAuto) Serial2.println("AUTO_ON");
    else{Serial2.println("AUTO_OFF");tatHetDenAll();}
    server.send(200,"text/plain","OK");
  });
  server.on("/reset",[](){
    coAmThanh=false;
    if(coGas) Serial2.println("MUTE_GAS");
    else{coGas=false;Serial2.println("RESET");}
    server.send(200,"text/plain","OK");
  });
  server.on("/led",[](){
    if(server.hasArg("i")&&server.hasArg("v")){
      int idx=server.arg("i").toInt(),val=server.arg("v").toInt();
      if(idx>=0&&idx<4){denBat[idx]=(val==1);denDoAuto[idx]=false;digitalWrite(LED[idx],val==1?HIGH:LOW);if(val==1)tgBat[idx]=millis();}
    }
    server.send(200,"text/plain","OK");
  });
  server.on("/nguong",[](){
    if(server.hasArg("cua")) nguongCua=server.arg("cua").toInt();
    if(server.hasArg("mic")){nguongMic=server.arg("mic").toInt();Serial2.println("MIC_NGUONG:"+String(nguongMic));}
    prefs.begin("nguong", false);
    prefs.putInt("cua", nguongCua);
    prefs.putInt("mic", nguongMic);
    prefs.end();
    server.send(200,"text/plain","OK");
  });
  server.on("/away",[](){
    if(server.hasArg("v")) cheDoVangNha=(server.arg("v").toInt()==1);
    if(cheDoVangNha){
      nguongMic=300;
      Serial2.println("MIC_NGUONG:300");
    } else {
      nguongMic=700;
      Serial2.println("MIC_NGUONG:700");
    }
    server.send(200,"text/plain",cheDoVangNha?"VANG_NHA":"OK");
  });
  server.on("/mo_cua_chinh",[](){goiESPCua("/mo_cua_chinh");server.send(200,"text/plain","OK");});
  server.on("/dong_cua_chinh",[](){goiESPCua("/dong_cua_chinh");server.send(200,"text/plain","OK");});
  server.on("/mo_phong",[](){goiESPCua("/mo_phong?i="+String(server.hasArg("i")?server.arg("i").toInt()+1:1));server.send(200,"text/plain","OK");});
  server.on("/dong_phong",[](){goiESPCua("/dong_phong?i="+String(server.hasArg("i")?server.arg("i").toInt()+1:1));server.send(200,"text/plain","OK");});
  server.on("/state_cua",[](){
    HTTPClient http;http.begin("http://"+String(ESP_CUA_IP)+"/state");
    int code=http.GET();
    server.send(200,"application/json",code==200?http.getString():"{\"cuaChinh\":false,\"phong\":[false,false,false]}");
    http.end();
  });
  server.on("/dht_all",[](){
    HTTPClient http;http.begin("http://"+String(ESP_CUA_IP)+"/dht");
    int code=http.GET();
    server.send(200,"application/json",code==200?http.getString():"[]");
    http.end();
  });
  server.begin();
  Serial.println("Web server san sang!");

  // Khởi động AI
  setupAITools();
  aiMCP.begin(AI_WS_URL,[](bool conn){
    aiConnected=conn;
    Serial.println(conn?"[AI] XH-S3E da ket noi!":"[AI] XH-S3E ngat ket noi!");
    if(conn) sendTelegram("Nha Thong Minh V9: AI da ket noi!");
  });
}

// ============================================================
//  LOOP
// ============================================================
unsigned long lastSonar=0;
unsigned long lastHenGioCheck=0;
void loop(){
  server.handleClient();
  aiMCP.loop();

  unsigned long now=millis();

  if(now-lastHenGioCheck>=1000){
    lastHenGioCheck=now;
    xuLyHenGioThuc();
  }

  // ── Xử lý hẹn giờ đèn ──
  for(int i=0;i<4;i++){
    if(henGioTat[i]>0 && (now-tgHenGio[i] >= (unsigned long)henGioTat[i])){
      tatDen(i); henGioTat[i]=-1;
      Serial.println("[HEN GIO] Tat den phong "+String(i+1));
      aiNoi("Da tat den Phong "+String(i+1)+" theo hen gio!");
    }
    if(henGioBat[i]>0 && (now-tgHenGioBat[i] >= (unsigned long)henGioBat[i])){
      batDen(i); henGioBat[i]=-1;
      Serial.println("[HEN GIO] Bat den phong "+String(i+1));
      aiNoi("Da bat den Phong "+String(i+1)+" theo hen gio!");
    }
  }

  // ── AI chủ động cảnh báo ──
  aiCanhBaoChiTieu();

  if(now-lastSonar>=500){
    lastSonar=now;
    khoangCach=doKhoangCach();
    if(khoangCach>0){
      bool coNguoi=(khoangCach<nguongCua);
      if(coNguoi&&!dangCoNguoi){dangCoNguoi=true;thoiGianCoNguoi=now;}
      else if(!coNguoi&&dangCoNguoi){
        if(now-thoiGianCoNguoi>=DEBOUNCE_NGUOI){soLuotQua++;sendTelegram("Co nguoi qua cua sau! (Luot "+String(soLuotQua)+")");}
        dangCoNguoi=false;
      }
    }
  }

  if(Serial2.available()){
    String lenh=Serial2.readStringUntil('\n');lenh.trim();
    if(lenh.startsWith("MIC_RAW:")){ micRaw=lenh.substring(8).toInt(); }
    else if(lenh.startsWith("GAS_RAW:")){ gasRaw=(lenh.substring(8).toInt()==1); }
    else if(lenh=="LDR:TOI"||lenh=="DARK"){ ldrToi=true; if(lenh=="DARK"&&cheDoAuto) batHetDen(); }
    else if(lenh=="LDR:SANG"||lenh=="BRIGHT"){ ldrToi=false; if(lenh=="BRIGHT"&&cheDoAuto) tatHetDen(); }
    else if(lenh=="GAS"){if(!coGas){coGas=true;addAlertLog("PHAT HIEN KHI GAS!");tatHetDen();sendTelegram("⚠ CANH BAO KHI GAS! Tat het den.");}}
    else if(lenh=="NOGAS") coGas=false;
    else if(lenh=="SOUND"){if(!coAmThanh){coAmThanh=true;addAlertLog("PHAT HIEN AM THANH!");sendTelegram("⚠ Am thanh bat thuong!");}}
    else if(lenh=="NOSOUND") coAmThanh=false;
  }

  if(!cheDoAuto&&!coGas){
    for(int i=0;i<4;i++){
      if(digitalRead(IR[i])==LOW){if(!denBat[i])soLanBat[i]++;denBat[i]=true;tgBat[i]=now;digitalWrite(LED[i],HIGH);}
      if(denBat[i]&&(now-tgBat[i]>=DELAY_TAT)){denBat[i]=false;digitalWrite(LED[i],LOW);}
    }
  }

  delay(10);
}
